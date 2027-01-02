# HDR display output (`F4RHI_HDR`)

Branch `w3-hdrout`. Check **HO1** in `BASELINE_CHECKS.md`. State: built, checked offline (section 7), **not run in the
game**. Native mode only (`F4RHI_MODE=native`). No change to the executable.

**Switching it off:** the row "HDR output" on the page Picture of the options window (from the next start; since 28 December
2026), or `F4RHI_HDR=0` in `f4rhi.ini` beside the DLL, or HDR off in Windows. Windows' own setting is never changed.

With `F4RHI_HDR` unset nothing in the DLL or the layer behaves differently: the swap chain, the back buffer, the
shaders the game creates and Present are as before (the layer suite passes 112 of 112, section 7.3).

## 1. Where the game leaves scene-linear light (audit)

Frame order (from `docs\port\dlss_hdr.md`, `docs\render_targets.md` and the recovered shaders; shader text is game
data and stays under `.local\`):

| Step | Target | Encoding of what is written |
|---|---|---|
| World, lighting, sky, effects | RT 1, R11G11B10 float | linear scene light, unbounded |
| `F4RHI_DLSS_HDR=1`: DLSS at the end of `DrawWorld::Render_PreUI` | RT 1 | the same, at output size |
| Image-space effects 0 to 13: bloom downsample and blur, eye adaptation (a 1x1 target), then **the tone map** (effect 3/4, `HDRTonemapBlendCinematic` or `...Fade`) | RT 1 / RT 2, R11G11B10 float | **from here on linear, display-referred**: 1.0 is the display's white, values above 1 are written but meant to clip |
| 3D interface "before anti-aliasing" (the Pip-Boy on the arm is part of the world; this is markers and the like) | the same | linear, display-referred |
| Effects 15 to 21: colour tables (15, `GammaCorrectLUT`), FXAA (17), TAA (18, the slot DLSS uses with `F4RHI_DLSS_HDR=0`), depth of field / bokeh (20) | effect 15 writes the **display encoding**: a 2.2 power, then the four 16x16x16 colour tables | 8-bit signal values |
| Last effect | back buffer, R8G8B8A8 | 8-bit signal |
| 3D interface after anti-aliasing, `F4RHI_FgHudless`, Scaleform menus (HUD, Pip-Boy screen, pause, terminal, loading screen, main menu video) | back buffer | 8-bit signal, blended in signal space |
| Present | | |

**The tone map** (pixel shader constants row 0 to 4, set by `ImageSpaceEffectHDR::UpdateParams` 0x142869a60 from the
image space the cell or weather names):

    exposure = clamp(row0.z / (adapted + 0.001), row0.y, row0.x)
    c        = (scene + bloom) * exposure
    F(x)     = (x (0.15 x + 0.05) + 0.2 E) / (x (0.15 x + 0.5) + 0.06) - E / 0.3        E = row0.w
    tone     = F(2 c) / F(11.2)                       per channel, not clamped

(the Hable "Uncharted 2" curve with a white point of 5.6 in units of c; `UpdateParams` writes 0.02 for E when the
image space's value is above 1). After the curve, in the same shader: luminance (0.2125, 0.7154, 0.0721), saturation
(row1.x), tint (row2, amount row2.w), brightness (row1.w), contrast about the adapted luminance (row1.z), and in the
`Fade` variant a blend to a colour (row4.xyz by row4.w: the fade to black or white of loads, deaths, flashes). Pixels
whose mask says "already display-referred" (mask value 4) pass through.

**After the tone map**, all in display-referred values: the 3D interface, the colour tables (which contain the
weather's and the image-space modifiers' grading; night vision, radiation, chems and the VATS tint arrive as tint,
cinematic values and table weights), FXAA or TAA (history RT 58/59, R8G8B8A8), depth of field, the freeze-frame copy
behind full-screen menus (RT 15, R8G8B8A8), the blurred background of the pause menu (RT 54, R8G8B8A8, shown through
`GammaCorrect`: a 2.2 power only), film grain where a mod adds it (the game has none in this path), and the menus.

**The swap chain** is made by the layer in `SwapChain::Create` (`rhi\native\n11_device.h`): a flip-model DXGI swap
chain of its own on the Direct3D 12 queue, and a "back buffer" texture the game draws into, copied to the real buffer
in `Present`. The game makes its views of the back buffer with null descriptions, so the texture's format is the
layer's to choose. Frame generation, when on, takes the pictures at the present hook instead.

**`F4RHI_DLSS_HDR=1`** moves DLSS in front of the image-space effects, so tone map, tables and everything after run
at output size and no anti-aliasing pass touches display-referred values any more. That is the configuration HDR
output is built for first.

## 2. HDR10 or scRGB

| | HDR10 | scRGB |
|---|---|---|
| Swap chain | R10G10B10A2, `DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020` | R16G16B16A16 float, `DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709` |
| Memory of the real buffers at 3840x2160 | as SDR (4 bytes a pixel) | twice that |
| Precision | 10-bit PQ: steps of at most 1.93 % from 1 nit up (measured, 7.1) | far finer |
| Who converts for the display | nobody: this is the signal | the desktop compositor, every frame |
| DLSS Frame Generation | the format NVIDIA lists for HDR | accepted, costlier |
| Direct flip / G-Sync in a borderless window | yes | yes, with the conversion on the way |

**Recommended and default: HDR10** (`F4RHI_HDR=1`). scRGB costs one branch in the encoding shader, so it is there
too (`F4RHI_HDR=scrgb`) for comparison and for capture tools that want it; it is checked offline the same way.

## 3. Design

### 3.1 Detection and fallback

Only DXGI is asked, and nothing is set outside the swap chain: the output the window is mostly on is found among the
adapters' outputs, `IDXGIOutput6::GetDesc1` gives its colour space, bit depth and luminances, and HDR counts as
active when the colour space is `RGB_FULL_G2084_NONE_P2020` (12). Then the swap chain is made in the HDR format,
`IDXGISwapChain3::CheckColorSpaceSupport` is asked and `SetColorSpace1` called. If the display does not report HDR,
or the system refuses the colour space, the swap chain is (or is put back to) what the game asked for and the log
says so:

    HDR output: the display \\.\DISPLAY1 reports colour space 0 (sRGB: HDR is not active), ...
    HDR output: off: HDR is not active on this display. The game runs as without F4RHI_HDR ...

Windows' HDR setting is never changed. Switching HDR in Windows while the game runs is not followed: the decision is
made when the swap chain is created (a restart of the game picks it up).

### 3.2 The game-facing back buffer

When HDR is on, the texture the game takes for its back buffer is **R16G16B16A16 float holding the game's own
display encoding (the 2.2-power signal), with 1.0 = interface white, not clipped at 1**. This choice is what keeps the
rest simple:

- Everything the game draws after its tone map (3D interface, menus, HUD, fades drawn as quads) uses the game's own
  blend states on signal values, exactly the arithmetic of the 8-bit back buffer. A half-transparent HUD panel over
  the world therefore looks as in SDR; no interface shader is touched. Measured: within 0.91 of an 8-bit level
  (7.2).
- Scene highlights are signal values above 1; a float target keeps them.
- At Present one pass ("the encoding pass", `rhi\hdr\hdr_shaders.h` `kHdrEncode`) decodes the signal (2.2 power, or
  sRGB with `F4RHI_HDR_GAMMA=srgb`), multiplies by interface white in nits, clamps at the display's peak, converts
  BT.709 to BT.2020 and applies the ST.2084 curve (HDR10), or divides by 80 (scRGB), into a second texture in the
  swap chain's format, which the layer copies to the real buffer in place of the back buffer.

### 3.3 The tone map: same up to a shoulder, then on to the display's peak

The game's two tone-map shaders are recognised by a hash of their bytecode when the game creates them and replaced
by `kHdrTonemap`, which is the game's shader with one change: the curve.

- Let s be the shoulder (`F4RHI_HDR_SHOULDER`, default 0.5 of paper white, linear; about 73 % signal) and P the
  display's peak over paper white. For inputs whose game result is at most s the game's curve is used as it is:
  **the same instructions, so the same bits** (7.2: difference 0).
- Above, the game's own curve is continued, enlarged about the point where it reaches s by k = (P - s) / (1 - s):
  `tone = s + k (game(c_s + (c - c_s) / k) - s)`, c_s being the input the game maps to s (solved in the shader
  from the constants). Enlarging by the same k in both directions keeps the game's slope at the join. Value and
  slope are continuous at the shoulder, the curve is monotonic, and it reaches P where the enlarged game curve
  reaches its white. With P at most 1 the replacement is the game's curve everywhere.
- The cinematic operations (saturation, tint, brightness, contrast, fade) follow unchanged on the result, as in the
  game, now on values that may exceed 1.

What changes compared with SDR, deliberately: mid-tones and shadows (everything under the shoulder) are identical;
between the shoulder and white the picture is brighter than SDR (at the default, an input the game maps to 0.84
becomes 1.05 on a 1000-nit display with paper white 200), which is where the extra range comes from. The table in
7.1 gives the numbers. A higher shoulder keeps more of the SDR picture and makes the highlights steeper.

**The colour of highlights** (`F4RHI_HDR_COLOUR`, 100). The game's curve flattens the channels towards each other and its
picture clips at 1: a bright orange is shown yellow, a bright red paler. The enlarged curve does neither, so under HDR
amber and orange lights leaned to orange (up to 41 degrees of hue) and reds were up to three times as saturated as in
SDR. So where a channel is over the shoulder the picture the game would have shown gives the colour and the enlarged
curve the luminance; the switch (percent, live) says how much of that is done. 0 is the older picture. The value comes
to the shader in pixel constant slot b11, which no shader of the game declares (`N11_SetTuning`, `rhi/native/n11_draw.h`).

Per channel, like the game: bright saturated lights keep the game's hue shifts towards white (fire goes yellow to
white as it does in SDR, only later).

### 3.4 Colour tables (effect 15)

The game's `GammaCorrectLUT` is replaced by `kHdrLut`: the pixel is divided by `level = max(max(r, g, b), 1)`, the
result (within 0 to 1) goes through the game's encoding and its four tables exactly as before, and the graded signal
is multiplied by `level^(1/2.2)` (and by the scene's level relative to the interface's when the two whites differ).
Pixels at or under white are **bit-identical** to the game's output; a highlight is graded as the table grades its
hue at full brightness and keeps its level. A table that darkens or tints white does the same to highlights.

### 3.5 Gamut

BT.709 colours are placed in the BT.2020 container unchanged (matrix checked against the primaries, 7.1): no added
saturation. `F4RHI_HDR_GAMUT=<0..1>` (default 0) reads that share of the colour as BT.2020 instead, a mild expansion
for those who want it; 0.2 to 0.3 is the sensible range, and it is not what the artists saw.

### 3.6 Interface

Interface white is `F4RHI_HDR_UI` nits (default: paper white). The scene is scaled against it inside the colour-table
replacement, so the interface never needs a pass of its own. `F4RHI_HDR_UICLAMP` (default 1): the back buffer is
copied when the game calls `F4RHI_FgHudless` (just before the menus), and the encoding pass holds each pixel to
`max(before, 1)`: an additive HUD element over a bright window ends at interface white, as it does in the 8-bit
picture, instead of adding to the highlight. Without the executable's `F4RHI_FgHudless` call the clamp (and debug
view 3) does nothing and the rest works.

### 3.7 What each later step gets

| Step | Runs on | Why / consequence |
|---|---|---|
| Bloom, eye adaptation | linear scene light, untouched | before the tone map; identical to SDR |
| Tone map + cinematic + fade | replaced (3.3) | SDR range identical; highlights extended |
| 3D interface before AA | linear display-referred float (RT 1/RT 2 are float already) | drawn in the SDR range: unchanged, at paper white |
| Colour tables | replaced (3.4) | SDR range identical, highlights keep their level |
| FXAA (17) | signal values, may exceed 1 | its shader was not checked for clamps: a saturate there would clip highlights to white where FXAA is on. Unknown until seen; not in the play configuration (DLSS replaces it) |
| TAA (18), game's | signal values; history RT 58/59 is 8-bit | **highlights clip to paper white** through the history. Use DLSS/DLAA with `F4RHI_DLSS_HDR=1` |
| DLSS in the AA slot (`F4RHI_DLSS_HDR=0`), also DLAA | signal values above 1 into an LDR-mode feature | not built for; expect clipped or dimmed highlights. Stated as unsupported for HDR output; SDR range fine |
| DLSS / DLAA with `F4RHI_DLSS_HDR=1` | linear scene light before everything | the intended path: nothing between tone map and display touches the picture but the tables |
| Ray Reconstruction (`F4RHI_DLSS_RR=1`, other branch) | design only: it replaces DLSS at the same point (scene-linear, before the image-space effects) and outputs to RT 1 | nothing here depends on which of the two ran; needs `F4RHI_DLSS_HDR=1` for the same reason |
| Depth of field / bokeh (20) | signal values in float | highlights keep their level through the blur if the shader does not clamp (not checked) |
| Freeze-frame behind full-screen menus (RT 15), pause-menu blur (RT 54) | 8-bit copies | the world behind a menu loses its highlights (clipped at paper white), as SDR. The pause path's `GammaCorrect` is not replaced: with `F4RHI_HDR_UI` different from paper white the paused world is shown at interface white |
| Menus, HUD, Pip-Boy screen, terminal, loading screen, main-menu video | signal values in the float back buffer | SDR look at interface white (3.2, 3.6) |
| Copies between the back buffer and 8-bit textures (the game's own screenshot key, save-game thumbnails, a numpad debug view of the layer's) | refused by the layer when the formats differ | they come out empty/black instead of crashing; `f4rhi_shots` is the screenshot route |

How single things should come out (expected from the frame order, not seen): **3D Pip-Boy**: arm and case are world geometry (lit, tone-mapped, highlights
extended); the screen's contents are interface, at interface white. **Scope**: the scene through the tone map as
everywhere; the reticle and black surround are interface. **VATS**: the tint and slow-motion are tone-map
constants and table weights (identical in the SDR range); the target boxes are interface. **Fades**: the `Fade`
variant blends towards its colour after the curve, so a fade to white ends at paper white (1.0), not at the peak.

### 3.8 Screenshots

`f4rhi_shots` (the console's `shot`, and `dlssdump`'s back-buffer pictures) save the 8-bit picture an SDR display
would have shown: the float back buffer clipped at interface white, within half an 8-bit level (7.2).
`F4RHI_HDR_SHOTFLOAT=1` also saves `NAME_nn.pfm`, linear BT.709 in nits, and logs the mean and highest luminance.
Captures of the debug views are not possible this way (the views exist only in the encoded picture).

### 3.9 Frame generation

`F4RHI_FG` with HDR is wired and **never run**: the feature is created with `colorBuffersHDR`, and the picture without
the HUD is given in the swap chain's encoding. Treat as untested.

## 4. Switches

| Switch | Default | Meaning |
|---|---|---|
| `F4RHI_HDR` | unset (off) | `1` / `hdr10`: HDR10 when the display reports HDR active, else SDR as before. `scrgb`: the same with scRGB. `force`, `forcescrgb`: tests, the display's report is ignored |
| `F4RHI_HDR_PAPERWHITE` | 200 | nits of the game's white (40 to 1000) |
| `F4RHI_HDR_BRIGHTNESS` | 100 | percent of it, 50 to 250; live, the row "HDR brightness (%)" |
| `F4RHI_HDR_PEAK` | the display's reported peak (1000 if it reports none) | nits the highlights extend to |
| `F4RHI_HDR_UI` | paper white | nits of interface white |
| `F4RHI_HDR_SHOULDER` | 0.5 | output level (linear, of paper white) up to which the game's curve is kept, 0.05 to 0.95 |
| `F4RHI_HDR_COLOUR` | 100 | percent: how far a highlight keeps the hue and saturation of the SDR picture (3.3); live |
| `F4RHI_HDR_GAMUT` | 0 | 0 to 1: share of the colour read as BT.2020 |
| `F4RHI_HDR_GAMMA` | 2.2 power | `srgb`: decode with the sRGB curve (what Windows does to SDR windows on an HDR desktop: lifted shadows) |
| `F4RHI_HDR_TONEMAP` | 1 | `0`: no shader is replaced: the SDR picture in the HDR signal at paper white |
| `F4RHI_HDR_UICLAMP` | 1 | `0`: menus' additive drawing is not held to interface white (saves the copy) |
| `F4RHI_HDR_DEBUG` | 0 | view 1 to 4, below; `hdrdebug N` in the `F4RHI_CONSOLE` list changes it while running |
| `F4RHI_HDR_SHOTFLOAT` | 0 | `1`: screenshots also as `.pfm` in nits |
| `F4RHI_HDR_PRETEND` | unset | `sdr`: tests, the display is taken as SDR (the fallback path) |

**SDR in the HDR container** (the comparison that says the plumbing is right): `F4RHI_HDR_PEAK` equal to
`F4RHI_HDR_PAPERWHITE` (or `F4RHI_HDR_TONEMAP=0`) gives the game's SDR picture; offline the replacement shaders then
equal the game's bytecode exactly (7.2). Against an SDR run on the same display it should match closely when paper
white is set to what the display shows SDR white at (Windows' "SDR content brightness").

**Debug views.** 1: luminance in steps: under 0.1 nit black, under 1 dark blue, under 10 blue, under 50 teal,
under 100 green, under paper white yellow-green, under twice paper white yellow, under 1000 orange, under 2000 red,
under 4000 magenta, above white. 2: the picture in grey, everything above paper white orange, everything at the
display's peak magenta. 3: the interface only (needs the `F4RHI_FgHudless` call). 4: the picture with nothing above
white (the SDR picture, for A/B with 0).

Log lines to look for: `HDR output: the display ... reports ...`, `HDR output: on, HDR10 ...`,
`HDR output: 3 of 3 replacement shaders compiled`, `the game's HDRTonemapBlendCinematic pixel shader is replaced`
(one for each of the three as the game creates them), and every 6000 presents a count line.

## 5. Files

- `rhi\native\n11_hdr.h`, `n11_device.h`, `n11.cpp`, `n11_objects.h`, `n11_draw.h`: the display report, the HDR swap
  chain and colour space, the float back buffer and the encoded texture, the call of the encoding pass in Present,
  refusal of copies between the float back buffer and textures of another format.
- `rhi\hdr\hdr_math.h` (curves and matrices, shared with the test), `hdr_shaders.h` (the three shaders and the
  hashes of the game's), `hdr_out.inl` (included into `rhi\f4rhi.cpp`: switches, shader replacement at
  `ID3D11Device::CreatePixelShader`, the pass, screenshots, console).
- `rhi\f4rhi.cpp`: six marked hunks. `rhi\fg\f4fg.{h,cpp}`: the HDR flag of the frame-generation feature.
- `rhi\hdr\test\hdr_test.cpp`, `build.ps1`: the offline checks (`-Run`, `-Blobs <folder of the game's shader blobs>`,
  `-Gpu`).

## 6. Known limits and risks

1. Not run in the game. The hashes match the 1.10.163 shaders in the recovered set; whether the game uses exactly
   these three for every weather, interior and menu state is seen only from the "replaced" log lines and the picture.
2. With `F4RHI_DXIL=1` (the DXIL shader package, the play configuration) the replacement wins for the three shaders.
   Settled at the merge into `integ3` by reading `rhi\native\n11_dxil.h` and `n11_draw.h`, not by a run with a
   package: the package finds its entries by a hash of the bytecode the layer's `CreatePixelShader` is given
   (`DeviceCom::ShaderId`, checked again against the original's size and checksum); the HDR hook sits in front of
   that call, so the layer is given the replacement, has no entry for it, and `Context::Pipeline` makes those
   pipelines from DXBC (DXIL is used only when every stage of a pipeline has an entry; the periodic log line counts
   them under "on the originals because a stage had none"). The game's vertex shader of those passes then also runs
   as DXBC. Still to be seen in the game: the three "is replaced" lines and debug view 2 with the package on.
3. The device's `CreatePixelShader` entry is also patched by the GGX hook. The hook is in `rhi\hdr\hdr_hook.h` since
   the merge and `rhi\hdr\test\chain_test.exe` (built and run by `build.ps1`, 16 checks an order, no graphics card)
   runs it with `rhi\lighting\ggx_hook.cpp` on one function table in both orders of installation: each shader
   reaches the device once, replaced by the hook that knows it. Two faults were found and closed there: either
   hook, asked to install a second time after the other had been put on top of it, patched the entry again (the
   GGX hook then cut the HDR hook out of the chain; the HDR hook would have stored the GGX hook as "the real
   function", an endless loop). Both now patch an entry once.
4. The tone-map constant E at run time is whatever the image space gives (0.02 in what was read); the join is
   computed in the shader from the constants, so any value works, but only three sets were checked.
5. FXAA, bokeh and any shader between effect 15 and the back buffer were not read for clamps.
6. TAA, and DLSS with `F4RHI_DLSS_HDR=0`: see 3.7. Recommended configuration: `F4RHI_DLSS_HDR=1`. In that order the three
   replaced shaders also end in `max(0, x)`, because the 16-bit targets behind the upscaler no longer cut values below 0
   (`docs/port/dlss_hdr.md`, section 11).
7. The game's own screenshot key and save thumbnails are expected to be black with HDR on.
8. Frame generation with HDR: never run.
9. Windows' Auto HDR must be off for the game (it only acts on SDR swap chains, so it should not engage; noted).
10. Overlays (Steam, driver) that draw into the swap chain draw into the PQ picture; whether they do it right is
    theirs.

## 7. Offline checks

`rhi\hdr\test\build.ps1 -Run -Blobs <blobs>` : parts 1 to 4 on the processor and WARP; `-Gpu` adds part 5 on the real
adapter with a hidden window (no display setting is read other than through DXGI, none is written).

### 7.1 Curves and matrices (part 1)

- ST.2084 against published values (100, 203, 1000, 4000 nits: 0.5081, 0.5807, 0.7518, 0.9026): largest difference
  2.8e-5; encode then decode over 1e-4 to 10000 nits: 1.25e-13 relative. A 10-bit step is at most 1.93 % from 1 nit.
- BT.709 to BT.2020 and back against matrices derived from the primaries and D65: 4.8e-11; white stays white.
- Extended curve (E 0.02 and two other sets; peaks 1, 2, 5, 7.5 times paper white): below the shoulder the
  difference from the game's curve is 0; with peak = paper white 0 everywhere; step at the join 3.3e-8, slope
  difference at the join 3.8e-3 relative; monotonic above the shoulder; largest step between neighbouring samples
  0.63 % ; reaches the peak and stays there.

  | c (exposed input) | game | peak 2x | peak 5x | peak 7.5x |
  |---|---|---|---|---|
  | 1 | 0.493 | 0.493 | 0.493 | 0.493 |
  | 2 | 0.713 | 0.760 | 0.781 | 0.785 |
  | 3 | 0.838 | 0.973 | 1.046 | 1.062 |
  | 5.6 | 1.000 | 1.367 | 1.648 | 1.719 |
  | 10 | 1 | 1.757 | 2.449 | 2.661 |
  | 20 | 1 | 2.000 | 3.653 | 4.250 |
  | 40 | 1 | 2 | 4.909 | 6.169 |
  | 80 | 1 | 2 | 5 | 7.5 |

  (outputs in units of paper white; "game" clipped at 1 as the 8-bit target does.)

### 7.2 Shaders against the game's bytecode (parts 2 to 4, WARP, 256x256 pictures of test values)

- The three hashes match the game's blobs.
- Replacement tone map, both variants, three constant sets, **peak = paper white: 0.0 difference from the game's
  shader on all 65,536 pixels**. Peak 5x: pixels under the shoulder 0 difference; all pixels within 5.0e-6 relative
  of the processor's arithmetic; masked pixels pass through exactly.
- Replacement colour-table shader: 0 difference from the game's with peak = paper white (clipping included) and for
  all inputs at or under 1 with peak 5x; inputs above 1 within 1.5e-7 of the stated rule; alpha exact; interface 300
  over paper white 200: scale within 1.5e-7.
- Encoding pass: HDR10 within 0.96 % of the reference from 1 nit to the peak (the 10-bit step) and 0.009 nits below
  1 nit; scRGB within 0.1 %; the 8-bit screenshot picture within 0.50 levels; peak clamp 598.3 of 600 nits; view 4
  199.2 of 200.
- **Interface compositing** (alphas 0, 0.25, 0.5, 0.75, 1; over black, mid grey, white and a 4x highlight; result
  compared in the BT.2020 container on the 8-bit scale with the 8-bit back buffer's result): alpha-over within 0.91
  levels, additive 0.91 (224.8 without `F4RHI_HDR_UICLAMP`, which is why it is on), multiply 0.75. Half-transparent
  over a highlight: within 9.8e-4 of the blend of the two signals.

57 checks, 57 pass.

### 7.3 Real adapter (part 5), the layer suite, cost

Run 2026-12-24 on the RTX 5090 (driver 621.47) while a game instance of another test was running (timings shared).

- **What the display reported** (`IDXGIOutput6::GetDesc1`, read only): `\\.\DISPLAY1`, colour space 12
  (`RGB_FULL_G2084_NONE_P2020`: **HDR is active in Windows**), 12 bits a colour, luminance 0.000 to **1480 nits**,
  1480 nits full frame. So `F4RHI_HDR=1` will switch on here as the machine stands, with a peak of 1480 unless
  `F4RHI_HDR_PEAK` says otherwise (7.4 times the default paper white).
- `F4RHI_HDR=1` as the game asks (8-bit format, one buffer, views without descriptions): the real swap chain is
  R10G10B10A2 with colour space 12 set, the swap chain still describes itself with the caller's 8-bit format, the
  back buffer is a float texture, render-target, shader-resource and unordered-access views are made, four presents
  succeed with the encoding pass run four times, a copy from the back buffer into an 8-bit texture is left out and
  the device lives, `ResizeBuffers` with the caller's 8-bit format keeps the HDR buffers.
- Display taken as SDR (`F4RHI_HDR_PRETEND=sdr`) and switch off: real format and back buffer R8G8B8A8, the encoding
  pass never runs: the path of before.
- scRGB: R16G16B16A16 float with colour space 1 (`RGB_FULL_G10_NONE_P709`) set, the same checks pass.
- 85 checks (57 of parts 1 to 4, 28 here), 85 pass.
- **Video memory** at 3840x2160 (DXGI's count for the test's process): 251 MB with HDR10 against 187 MB with the
  switch off: **+64 MB** (the back buffer as 16-bit floats instead of 8 bits, +33; the encoded picture, +33). In
  the game `F4RHI_HDR_UICLAMP` (default on) adds one more float picture, +66 MB: **about +130 MB in all**, and with
  frame generation the picture without the HUD is 10-bit instead of 8-bit (no change in size). scRGB adds another
  33 MB a real buffer (three buffers: +100 MB). Against the project's 16 GB limit with 9 to 10.6 GB in use this is
  small; to be confirmed in the game.
- **GPU time** at 3840x2160, one full-screen pass, wall clock for 60 passes less an empty round, best of three,
  shared GPU: tone map 0.031 ms the game's, 0.036 ms the replacement; colour tables 0.031 to 0.075 ms the game's,
  0.072 to 0.089 ms the replacement (into 16-bit floats); the encoding pass 0.035 ms; a copy of a 16-bit float
  picture (the interface clamp's) 0.048 ms. Added a frame: about **0.1 to 0.15 ms**, most of it the encoding pass
  and the copy. The spread between like passes (0.03 to 0.09 ms) is the sharing, not the shaders; the figure to
  trust is the frame time in the game with and without the switch.
- **Layer suite** (`rhi\test_native.ps1`, switch unset): 112 PASS, 0 FAIL with workers off and with 2 workers.
- `rhi\build.ps1`: `f4rhi.dll` builds. The executable is untouched (no `build_custom.ps1` run was needed).

## 8. To be judged in the game

By the tester (log and captures): the log lines of section 4; `F4RHI_HDR=1` on this display in both states of
Windows' HDR setting (as found; nobody changes it for a test); `shot` pictures with HDR on against HDR off at the
same spot (the 8-bit pictures should agree in everything under white); `F4RHI_HDR_SHOTFLOAT=1` luminance figures at
noon and at night (highest value near the peak only on the sun, fire, lamps); frame time and video memory at
3840x2160 in the play configuration with and without the switch; no device loss over menu, load, world, cell change,
pause, resize and minimise.

By a person, on the HDR display (nothing here can be judged from 8-bit captures). Compare each with SDR
(`F4RHI_HDR` unset) and note anything brighter, darker, more or less saturated than expected:

1. **HUD**: compass, crosshair, ammunition, health bar over dark and over bright sky: same transparency and colour
   as SDR, no glow, not dimmer than the Windows desktop's white.
2. **Pip-Boy** (3D, on the arm): screen text at interface brightness, readable, the case lit like the world; the
   screen's glow effect not blown out.
3. **Pause menu**: background blur present, not brighter or darker than the game was a moment before (highlights
   may flatten: expected).
4. **Terminal**: green text level and the scan-line effect as SDR.
5. **VATS**: tint, target boxes, the slow-motion kill camera; no flash in brightness entering or leaving.
6. **Scope**: scene through the scope as bright as without, reticle crisp, black surround black.
7. **Loading screen**: model and text as SDR, black background black (not grey), no flash at the fade in or out.
8. **Night interior**: shadows as dark as SDR (not lifted, not crushed); lamps and bulbs clearly brighter than SDR
   without halos changing size.
9. **Noon exterior**: sky and sunlit concrete not washed out; mid-tones as SDR; the sun's disc and speculars the
   brightest things; clouds keep detail (try `F4RHI_HDR_SHOULDER=0.7` if the picture looks too bright overall).
10. **Fire** (and explosions, muzzle flash, laser): bright with colour, going yellow to white only at the core; no
    banding, no hard outline where the extension starts.

Then, if anything looks wrong: `hdrdebug 2` (what is above paper white should be only light sources, sky near the
sun and speculars) and `hdrdebug 1` (interface white should sit in the yellow-green/yellow boundary at 200).
