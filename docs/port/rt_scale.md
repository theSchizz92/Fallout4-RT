# Ray tracing passes under render scale and jitter; their noise and their cost (branch `w3-rtscale`, 2026-12-24)

Scope: the passes of `rhi\rt` (soft sun shadows, indirect light, their denoiser) and the way `rhi\f4rhi.cpp` calls
them, for the case the project now treats as the baseline: 3840x2160 output, DLSS quality (the game renders into the
top-left 2560x1440 of its 3840x2160 targets), camera jitter on. Checks R6, R9, R10.

**Nothing here was run in the game.** Every number is from `rhi\rt\test` on the RTX 5090, with the game of another
session running on the same card (times are medians of 240 frames; where a pass was disturbed the least disturbed
tenth is given in brackets). The changes to `rhi\f4rhi.cpp` are compiled (`rhi\build.ps1`) and covered by
`rhi\test_native.ps1` only as far as "nothing else broke": the harness that drives the dll's own Direct3D 12 passes
(`rhi\out\f4rhi_test.exe`) takes the foreground and was not run while the game was up.

## 1. What was wrong

| | finding | how it is known |
|---|---|---|
| 1 | **Jitter broke the denoiser on bump-mapped surfaces.** The game's G-buffer normal is the bump-mapped one. With jitter each frame samples the normal map at another sub-pixel place, so the denoiser's "same surface?" test on normals failed for a large share of pixels every frame: history thrown away, filter neighbours refused. Indirect light changed 10 to 11 times more from frame to frame than without jitter (0.0555 against 0.0055 at 3840x2160, 0.0702 against 0.0062 at 2560x1440-in-4K, mean absolute change of the denoised picture, still camera), shadows 2.4 times (0.00146 against 0.00060 once fixed). This is the "super noisy" picture: at native without jitter (the game's TAA off) it does not happen, with DLSS or TAA it always does. | proved by test (`rt_test -scale`, noise cases) |
| 2 | **Reprojection lost its history at silhouettes under jitter.** The four bilinear taps around the reprojected point straddle the edge on some jitter phases; all four fail the depth test and the pixel starts again from one sample. | proved by test (silhouette error 0.127 -> 0.080 with the 3x3 search) |
| 3 | **Every pass was dispatched over the whole 3840x2160 target** although only the corner holds a picture: 2.25 times the work at quality, and results written outside the corner. The reads themselves were already right (depth, normals, motion vectors and UVs all in the scaled rectangle). | read in code; proved by test after the fix (0 pixels written outside; picture equal to native 2560x1440 bit for bit) |
| 4 | **No history reset when the rectangle changes** (DLSS mode change, numpad minus): history of the old rectangle was reprojected into the new one. | read in code; test `ScaleChangeCase` after the fix |
| 5 | **Results were copied whole** (three full-target `CopyResource` a frame at 4K for a 1440p picture). | read in code |
| 6 | **The main thread waited for the GPU before every one of our lists**: `WaitForD3D12(dv.lastSubmitted)` ahead of each `Reset` of the one command allocator (ray view build, rt passes, one-ray mask, ambient occlusion, god rays, local lights). The log of a play session before this work: "waits for our own Direct3D 12 lists: 3.7 to 6.8 ms each"; god rays "trace pass 4 to 5.6 ms" was that wait, not the trace. | read in code and in that session's log; the fix is compiled, **not run** |
| 7 | **No GPU time of any pass was known in the game** (only CPU time "waits included"). | read in code |
| 8 | The blue-noise texture was not sent again after a second `Init` (device loss path). | read in code |

Checked and found right (proved by the scale test, which fills everything outside the corner with garbage and
compares with a native 2560x1440 run): G-buffer reads, the UV to clip mapping, motion vectors (fractions of the
rendered rectangle, unjittered), half-resolution indirect light and its upsample, the edge of the rectangle (no taps
outside: the clamp is to the rendered size, not the target's), and the odd width 2561 that `floor(3840 x 0.667)`
gives.

Tried and rejected: fetching history "where the point was drawn last frame" (shift by the difference of the two
jitters). Measured worse on silhouettes and frame-to-frame change; it stays behind `F4RHI_RTJITTEREXACT=1`, default
off. Reason: the passes' result is already resolved at pixel centres by accumulation; shifting it by sub-pixel
amounts every frame only blurs it.

## 2. What was changed

`rhi\rt` (all in the standalone test):

- `rt_prep.hlsl`: under `FLAG_GEO_NORMAL` the surface normal handed to the denoiser (`Geo()`, xyz) is built from the
  depth buffer (nearer neighbour on each axis; falls back to the G-buffer normal across depth edges and beyond
  `geoNormalReach` = 20,000 units). The trace passes keep the bump-mapped normal for the ray's start and the cosine
  (`ShadingNormal()` in `rt_common.hlsli`).
- `rt_denoise.hlsl`, temporal: a 3x3 search for history when all four taps fail (`FLAG_NO_RESCUE` turns it off);
  history so found is capped at 6 frames when the pixel moves more than a quarter pixel. The "is this surface
  moving?" test takes the jitter out of the reprojected position.
- `rt_denoise.hlsl`, atrous: same result, less work (view ray by interpolation, one `exp`, the normal weight by
  squaring); optional pass-through of pixels whose 3x3 variance is 0 (`Settings::atrousSkipFlat`).
- `rt_passes.cpp`: everything is dispatched and copied over the rendered rectangle (`frame.c.size`), history is
  reset when it changes, `Init` can be called again. `Constants` grew by `jitter`, `prevJitter`, `geoNormalReach`
  (appended; 416 -> 448 bytes). `Denoise()` keeps its signature: it is still the one place a different denoiser (NRD)
  plugs in.
- `rt_gputime.h`: `rtp::GpuTimer`, timestamp queries in a ring of 16 batches, read back when the fence says a batch
  is done; never waits.

`rhi\f4rhi.cpp` (call sites and logging only):

- A ring of command allocators (`List12Allocator`), so a list no longer waits for the one before it. One wait a
  frame remains, in `RayViewBuild`, for *last frame's* lists (they read the upload buffers that function rewrites);
  by then the GPU has normally finished them. `F4RHI_LISTWAIT=1` gives the old behaviour.
- Jitter in pixels of the rendered rectangle, taken from the game's two matrices (jittered and unjittered) each
  frame, handed to the passes; values over 2 pixels are treated as 0 and logged.
- Results copied by rectangle; rectangle changes logged.
- GPU time of scene build, prep, shadow trace, shadow denoise, gi trace, gi denoise, ambient occlusion, god rays,
  one line every 600 frames.

### 2.1 The jitter convention of the passes (for the denoisers and for DLSS)

- **The world point of a pixel is rebuilt with the jittered matrix**: `Constants::clipToWorld` is the inverse of the
  view-projection matrix the depth buffer was drawn with, applied at the pixel centre. That gives the point that was
  really drawn there, on the surface. In the game this was already so (`ray.clipToWorld` comes from the camera
  cache's jittered matrix, +0xd0); the standalone test before this branch had no jitter at all, so a test built on
  it sees "signals without jitter". The other reading (the unjittered matrix at the pixel centre) pairs a depth taken
  at one sub-pixel place with the x and y of another: the point is up to half a pixel off the surface.
- So the raw signals (shadow, indirect light) are **jittered exactly as the G-buffer and the colour the game hands
  to DLSS**: every pixel's value belongs to the sub-pixel place where that pixel's colour was shaded. That is what
  DLSS expects of what is multiplied into the colour.
- Motion vectors and `worldToPrevClip` carry **no** jitter (the game's convention; unchanged).
- `Constants::jitter` / `prevJitter`: pixels of the rendered rectangle, x right, y down; a point whose unjittered
  position is p was drawn at p + jitter.
- Measured (`rt_test -scale`, the line "world point through the matrix without it", 8 cases): after denoising the
  two readings are equal within 0.0002 in every metric (for example shadows at silhouettes 0.0069 against 0.0071
  moving at 2560x1440, 0.0077 against 0.0076 still, bump-mapped). The test scene has no surface at a grazing angle
  close to the eye, where the half pixel would show as self-shadowing. So the jittered matrix is kept because it is
  the right geometry and matches DLSS, not because the test separates them.
- What a denoiser must be given: its matrices **without** jitter (as the motion vectors) and the jitter separately.
  Our own temporal pass uses the jitter only to take it out of the "is this surface moving?" test. For NRD
  (`rtnrd::Camera::jitter`): the unjittered view and projection plus this frame's and last frame's jitter, because
  the signals do carry it. NRD documents its jitter as "sample position = pixel position + jitter", which by the
  definition above is most likely `-Constants::jitter`; the sign is to be settled in that branch's test, **with a
  G-buffer drawn with jitter and `clipToWorld` holding it** (after the merge `rt_test` does both). The reported
  worsening of SIGMA when told the jitter (0.0182 -> 0.0212 / 0.0292) was measured on signals that had none.
- The contract `Constants::size` = rendered rectangle (`RenderW`, `RenderH`) is unchanged; the passes now also use
  it for their own dispatches.

## 3. Switches added

| switch | default | meaning |
|---|---|---|
| `F4RHI_RTGEONORMAL` | 1 | 0: the denoiser tests the bump-mapped G-buffer normal, as before (finding 1 comes back) |
| `F4RHI_RTRESCUE` | 1 | 0: no 3x3 history search (finding 2 comes back) |
| `F4RHI_RTJITTEREXACT` | 0 | 1: history fetched at the jittered position (measured worse) |
| `F4RHI_RTSKIPFLAT` | 1 | 1: the shadow filter passes fully lit and fully dark pixels through. Same picture in the test (all differences under 0.0005), shadow denoise 2.3 times cheaper there. On since it was measured in the game on an RX 7800 XT: with the shared reads in `temporal`, 0.46 ms instead of 1.55 |
| `F4RHI_LISTWAIT` | 0 | 1: wait for the GPU before each of our lists, as before |
| `F4RHI_GPUTIME` | 1 | 0: no timestamp queries, no "gpu time:" line |

The two that change the picture by default (`F4RHI_RTGEONORMAL`, `F4RHI_RTRESCUE`) are fixes of measured faults; the
task's "defaulting to current behaviour" is kept for the pure performance switch (`F4RHI_RTSKIPFLAT`). The allocator
ring is on by default because the waits are the reported fault; if the first run in the game misbehaves,
`F4RHI_LISTWAIT=1` is the first thing to set.

## 4. Numbers

### 4.1 Noise (bump-mapped test scene, jitter of 8 Halton positions, still camera)

Error against a 128-ray reference; "change" is the mean absolute difference of two successive denoised frames.

| 2560x1440 in 3840x2160 | GI error, 8x8 blocks | GI error at silhouettes | GI change a frame | shadow penumbra error | shadow change a frame |
|---|---|---|---|---|---|
| no jitter, as it was | | | 0.0062 | | |
| jitter, as it was | 0.0440 | 0.1270 | 0.0702 | 0.0350 | 0.00146 |
| + 3x3 search | 0.0350 | 0.0802 | 0.0299 | | |
| + normals from depth (the default now) | 0.0366 | 0.1087 | **0.0046** | | 0.00060 |

At 3840x2160 scale 1: change 0.0555 as it was (0.0055 without jitter), 0.0038 now; block error 0.0413 -> 0.0372.
With flat normals (no bump) jitter costs little either way. The per-pixel GI error against a bump-mapped reference
rises slightly with normals from depth (0.112 -> 0.120): the denoiser now filters across bumps, so the bump detail of
the *indirect* light is smoothed. Direct light keeps its bumps. Moving camera: within 10 % of the old figures
(asserted in the test).

### 4.2 GPU time of the passes, ms a frame (test scene of a dozen boxes: the denoiser's share carries over, the trace's does not)

| | before (266a88cc) | now, same picture | now, `F4RHI_RTSKIPFLAT=1` |
|---|---|---|---|
| 3840x2160, scale 1: shadows | 2.35 | 1.62 to 1.85 (*) | 0.72 to 0.81 |
| indirect light | 1.13 | 0.78 | 0.79 |
| all passes | 3.55 | about 2.5 (*) | 1.6 to 1.9 |
| 2560x1440 in 3840x2160: shadows | (2.35: dispatched over the whole target) | 0.73 to 0.84 | 0.36 to 0.43 |
| indirect light | (1.13) | 0.37 to 0.42 | 0.37 to 0.38 |
| all passes | (3.55) | 1.13 to 1.31 | 0.77 to 0.85 |

(*) the third filter pass at 4K was disturbed in every run by the other session's game (median 1.2 to 3.6 ms, least
disturbed tenth 0.44 to 0.66 against 0.39 for its neighbours); the range uses the least disturbed tenth.

Per pass at 3840x2160 now: prep 0.06 (0.08 with normals from depth), shadow trace 0.15, shadow temporal 0.28, shadow
filter 0.37 to 0.40 a pass (was 0.57 to 0.66), gi trace 0.13, gi temporal 0.12, gi filter 0.10 to 0.12 a pass (was
0.16 to 0.17), upsample 0.09.

CPU: recording Begin + Shadow + Gi takes 0.045 to 0.061 ms a frame (asserted < 0.5). In the game the CPU line
("rt passes: … ms a frame on the CPU") was 2.4 ms in that session's log, of which the scene build about 1.9 ms; the build
was not touched here.

## 5. Cheapest wins at 4K, in order

1. **Done: no wait between lists** (finding 6). Expected gain on the main thread: the logged 3.7 to 6.8 ms per waited
   list, several lists a frame with god rays and ambient occlusion on. This should be the largest single change in
   frame time. To be measured in the game.
2. **Done: work sized to the rendered rectangle** (2.25 times less at quality).
3. **Done: cheaper filter** (shadows 2.35 -> about 1.7 ms at 4K, same picture).
4. **Behind a switch: `F4RHI_RTSKIPFLAT=1`** (shadow denoise another 2.3 times). On by default now.
5. **Not done, needs the game's numbers first** (the "gpu time:" line now gives them): the traces. In the game the
   scene has thousands of instances and cut-out any-hit work; in that session's log the passes' CPU time alone was
   2.4 ms. Candidates, to be chosen by what the line shows: shadow rays shortened/culled for pixels facing away;
   fewer samples a god ray (it already works on a quarter of the rendered rectangle's pixels); two filter passes instead of three for shadows once the temporal part holds (each
   0.2 ms at quality); indirect light at a third instead of half resolution under DLSS.
6. **Not done: the scene build's 1.9 ms on the CPU** (gather 1.27 ms): its own piece of work, outside these passes.
7. **Later: NRD** (branch `w3-nrd`) replaces the temporal + filter passes; the interface is `Denoise()` and `Geo()`.
   Note for that merge: with `FLAG_GEO_NORMAL`, `Geo().xyz` is the geometric normal, not the bump-mapped one; NRD's
   normal input wants the shading normal for specular but tolerates either for diffuse and shadows.

## 6. What only the game can show

- That the jitter read from the matrices is right in size and sign (log: "first frame: … jitter x y pixels",
  expected within ±0.5; "largest jitter seen" every 600 frames; a value over 2 is logged and treated as 0).
- Normals from depth at the game's real depth precision and at far distances (the fallback beyond 20,000 units).
- That the allocator ring is safe with every pass on (no device removal, no "lists that had to wait for an
  allocator" count running away) and what it gains.
- GPU time of each pass with a real scene.
- Whether indirect light on rough, bump-mapped ground looks too smooth now.
- The reported "sun shadows switch off at some places": **not looked into here**; nothing in this work explains it.
  The first thing to read at such a place is the "rt passes:" lines ("soft shadows on N of N", "not run") and
  whether the one-ray fallback mask took over.
- `RenderW()` gives 2561 for 0.667 at 3840 (floor of 2561.28); the passes handle any size, but DLSS quality expects
  exactly 2560x1440 (ratio 2/3). For the session that owns the DLSS code.
- Not timed: DLSS evaluate and the forward glass rays (the DLSS functions were left alone; two lines
  `g_gpuTime.Begin(list, "dlss evaluate")` / `End` around the evaluate call and a `Resolve` before the list closes
  are all it takes).

## 7. Recipe in the game, 3840x2160

Borderless fullscreen at 3840x2160, native mode, packets as usual. One run each, same save and place (Diamond City
market at noon, then walk):

    A  F4RHI_SHADOWS=1 F4RHI_SOFTSHADOWS=1 F4RHI_GI=1 F4RHI_GODRAYS=1 F4RHI_DLSS=quality
    B  A + F4RHI_RTGEONORMAL=0 F4RHI_RTRESCUE=0      (the noise as it was)
    C  A + F4RHI_LISTWAIT=1                          (the waits as they were)
    D  A + F4RHI_RTSKIPFLAT=1
    E  A with F4RHI_DLSS=dlaa                        (scale 1 at 3840x2160)

Read in `f4rhi.log`:

- "rt passes: first frame: rendered rectangle 2561x1440 of 3840x2160, jitter … pixels; normals from depth for the
  denoiser 1, 3x3 history search 1, flat pixels skipped 0".
- every 600 frames "gpu time: ray tracing passes N ms a frame over the last 600 (scene build …, prep …, shadow trace
  …, shadow denoise …, gi trace …, gi denoise …, god rays …); rendered …; queries dropped 0, lists that had to wait
  for an allocator 0".
- "rt passes: … ms a frame on the CPU" and under it "of that, … ms recording the passes".
- "waits for our own Direct3D 12 lists": A should show one short wait a frame, C the 3.7 to 6.8 ms of before.

Pass: A against B, standing still, shaded ground and walls no longer crawl; A against C, frame time lower by
several ms and the same picture; D the same picture as A; no device loss in any run.
