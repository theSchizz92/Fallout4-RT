# Classic mode: opening floors, roofs and walls between a high camera and the player

Research notes from before the cutaway was built. Where this note and [DESIGN.md](DESIGN.md) differ, DESIGN.md is right: it describes what was built. Some of the documents named here belong to the renderer project and are not published.

Marks: **C** = confirmed (how is said), **I** = inferred,
**E** = estimate, **M** = measured earlier (source named). Addresses are for the 1.10.163 executable, base 0x140000000.

## 0. Recommendation

Both, with one common description of what is cut (the "cut volume"), worked out once a frame on the main thread:

1. **Per-pixel clip in our layer** (`rhi\native`): every world pipeline of the main view gets a second version whose
   pixel shader starts with one test of `SV_Position` against the cut volume. Same constants + same `SV_Position` in every
   pass = same answer in every pass.
2. **Whole-object removal** of what lies completely inside the volume, in the hook that already exists for occlusion
   culling (`F4RHI_CullBatch` / `F4RHI_CullEnd`). It is an optimisation of 1, never the only mechanism.
3. The ray tracing scene is left alone: the roof keeps shadowing and bouncing light.
4. The game's previs is switched off with its own toggle, all rooms are declared visible, authored occluders ignored,
   distance fades moved from the camera to the player.

## 1. Mechanism

### 1.1 What hiding whole objects can and cannot separate
- A precombined mesh is one `BSTriShape` / `BSMergeInstancedTriShape` under a `BSFadeNode` (C, `precombines_audit.md` 2.3).
  The engine's bounds are spheres (C, `native_culling.md` 3.1). One mesh can hold parts of several floors and of a
  neighbouring house, so hiding whole meshes either leaves pieces of the roof or takes walls of the player's floor away.
  But its index range does tell which placed copy a triangle belongs to (C): both builders (0x1428444a0, 0x142843460) write level by level, source shape by source shape, copy by copy, and `rhi/classic/cutobj.inl`
  walks the same input at load. 29,317 meshes laid out in one run: our sum of triangles was the game's own for every one of them.
  Which reference a copy was is not in the data; it is found by place (same file, `Match`).
- Turning precombines off to get separate objects: Faneuil Hall 11.6 -> 23.7 ms (M), and needs a
  cell reload. Rejected. Previs off alone: 11.62 -> 13.75 ms there, 6.69 -> 6.96 in Diamond City (M).

### 1.2 Where the clip goes in
All world geometry becomes a pipeline in one function: `Context::Pipeline()` (`rhi\native\n11_draw.h`:159). Packets
(`GeoDraw`, `GeoSnapshot`, `GeoCapture` in `n11_geo.h`) and plain calls (`PrepareDraw`) all call it (C, all four call sites read).
That covers depth pre-pass, G-buffer (motion vectors are one of its targets), decals, skinned, terrain, LOD, grass,
forward, effects, particles and water.

**The fact that makes it easy (C, all distinct shader blobs' signature chunks read with a script):** every pixel shader of
DFPrepass (295), Lighting (12), Effect (652), Water (38), Particle (4), BloodSplatter (2), DistantTree (2), Utility (42) and the
renderer's own depth shaders (Renderer1/3/5) already has `SV_Position` in its input signature at register v0, most of them
unused; vertex and domain shaders of these families put it in o0 (exception: 7 DFPrepass vertex shaders without it, which
feed the hull shader). So the signature does not change and no vertex shader has to be touched.

How each shader gets the test:
- **DXIL package** (play configuration): a scripted edit like `devtools\shaders\fwd.py` / `mv.py`: an include and one
  line at the start of `shader_body()`. About 1,050 pixel shaders. `package.py` stores them as a second blob beside the
  plain one (new `Entry` flag, `n11_dxil.h`), `ShaderCore` gets `dxilCut / dxilCutSize`.
- **Pipelines that stay DXBC** (tessellated DFPrepass: hull + domain are not in the package; a pipeline may not mix kinds): the same
  HLSL built with fxc as a third blob, or hull and domain added to the package together (`shaders_dxc.md`, failure class 1).
- **Opaque depth pre-pass has no pixel shader at all** (`DoZPrePass` 0x141d12980 calls `PSSetShader(0)`, C): the cut version gets a small
  one that only tests and discards.
- GGX replaces only light and composite shaders, which are never clipped.

Which pipelines are cut: depth target = the world's (DS index 1) AND the layer is inside the main view AND the pixel
shader is of a family above (or there is none and depth write is on). **Not** cut: DFLight (its volumes and stencil passes use the
same depth target; those with no pixel shader do not write depth), DFComposite, image space, Sky, shadow maps, menus,
Pip-Boy, local map. Family per shader: `Entry::family` exists in the package.
`PipelineKey` (`n11_context.h`:77) needs one more bit (free: bit 3 of `depthOff`); the disk cache key is made from the
bytes used, so it separates by itself.

Constants: one more root constant buffer, pixel stage, register space 1, b1. The root signature has 48 words, 54 with
`F4RHI_DXIL_RT=1`, limit 64 (C, `n11_device.h`:23). Not the existing b0 of space 1: that one is only valid from the sun pass on,
too late for the pre-pass. Fallback without the ray-query root: same parameter in both signatures.
Contents: matrix pixel -> scene (as `f4fwd_pixelToScene`), the cut-height map (1.4), up to 8 "holes", edge softness.

**G-buffer needs the test as well as the pre-pass**: it draws with LESS_EQUAL + write (mode 3, `renderer_layer.md` 3.2), and a roof pixel
that the pre-pass dropped would pass again (I: no EQUAL state found on this path; only debris instances set the mode there).

### 1.3 Alternatives judged
| Idea | Verdict |
|---|---|
| `SV_ClipDistance` in vertex shaders | Exact only for planes, and only the intersection of half-spaces survives; a hole in a building is the opposite. 260 vertex + 8 domain shaders to edit, some already use the register. No |
| Oblique / moved near plane | No shader change, no cost, works for DXBC too, but it cuts everything in view at one plane (neighbours, trees), and an oblique plane breaks every pass that linearises depth. Moving the plain near plane is a good **first-day prototype** only |
| Per-pixel minimum depth (render the volume's exit surface to a texture, reject nearer pixels) | Correct for one interval a pixel, but still needs a discard in every pixel shader plus an SRV, a pass at 4K, and gives stair-stepped edges with jitter. Same edit, more cost, less exact than testing the world position. No |
| Fixed-function: depth bounds test, stencil | Depth bounds tests the depth already stored, not the fragment. Stencil cannot reject by the fragment's depth. Not possible |
| Rewriting DXBC in memory in `MakeShader` | Possible (`probe.py` has checksum / rebuild; v0 exists) and would cover modded shaders; more fragile than building from HLSL. Keep as fallback |

### 1.4 The cut volume
- **Roof part: a cut-height map.** 64 x 64 cells of 64 units around the player (4,096 units, 58 m), 16 bits each = 8 KB
  in the constant buffer. A pixel is dropped when its height is above the map's value at its place. Uncovered cells
  hold "infinite". Interior cells: outside the flooded area the player's own value, so outer shells go too.
- **Wall part: holes.** A cone from the player (radius about 150 to 250 units at the body) toward the camera; a pixel is
  dropped when it is inside, nearer to the camera than the body, and more than a few units above the player's floor (the
  floor in front never opens). One hole each for the player and the fighters of a combat, 8 at most.
- Edge: ordered dither over 16 to 32 units with the frame index in it; DLSS turns it into a soft edge (I). Hard edge first.
- **Hollow walls.** Walls are thin one-sided shells; cut open, one looks into them. The cut version of a pipeline can draw
  both sides and paint back faces flat black (the look of Fallout 1's wall tops), but only within about 24 units below the cut,
  because kit rooms rely on one-sided walls being invisible from behind. Later step.

## 2. Lighting

- TLAS instances are written in `RayViewBuild` (`rhi\f4rhi.cpp`:3202 static, :3302 skinned) and, with the job pool, in
  `rhi\hitch\scene_jobs.inl`:336. **There is a mask per instance** (C): 01 opaque, 02 cut-out, 04 glass, 08 particle, 10 player's body,
  20 distant LOD, 40 player's own; ordinary instances carry 0xff. 0x80 has no meaning yet.
- **Keep the roof in the scene for every ray.** The room is lit by its own lamps, windows and bounce as before; no denoiser
  or cache change; exact consistency with first person. Primary visibility is raster, so nothing in rhi\rt has to know.
- Option for the brighter Fallout 1 look, menu choice, default off: end the sun's shadow ray where it leaves through the
  cut surface (a shorter tMax from the same constants). No instance mask can do it: the roof is part of merged meshes.
- Objects removed by mechanism 2 must stay in the scene: use the keep-alive that the occlusion culling has
  (`cullglue::keepKeys` -> `CullKeepApply`). The caster feed (`F4RHI_CASTERS=1`, range 10,000 units round the **camera**) covers casters.
- The game's shadow maps: the sun's cascades are left out (`F4RHI_SUNCASCADES=95`), so nothing to do; lamps' maps go through other
  accumulators and depth targets and are not clipped. `F4RHI_CullEnd` sets cleared bytes back before they are read (C).
- **God rays and fog**: `rhi\shaders\godrays.hlsl` marches from the eye to the surface, so sunlit air above the removed
  roof lies as haze over the room. Start the march where the view ray enters the cut volume. The game's distance fog also counts
  from the camera, 20 to 60 m farther than intended: `F4RHI_FOG_FAR` / an offset.
- **Radiance cache cell size grows with distance from the camera** (`rt_cache.hlsli`:66 `RcLevel`): at 2,000 to 4,000 units cells are 4 times as
  big and leak more through walls. Give it the player's place instead.

## 3. The game's culling

| What | Where | What to do | Known how |
|---|---|---|---|
| Previs (Umbra) | `QEnabled` 0x142809e30 = `DAT_146722288 && DAT_1438c7890 && !DAT_146722289` | call `0x142809e70(bool)` with false on entering, true on leaving | C: source; it is what the console toggle 0x14052cac0 calls; it also tells every light / land callback "visible" (0x14280aab0). Main thread, outside rendering |
| - who would switch it back | `PlayerCharacter::UpdateCamera` 0x140e9e4d0 | nothing: it returns early while 0x146722288 is 0 | C: source |
| - test switch | `F4RHI_NOPREVIS=1` | same effect, but at start only and by the ini value 0x1438c7890 | C: `f4rhi.cpp`:794 |
| Rooms and portals | 0x1400fe130 (TES, culling process): picks the room that holds the camera point (none, for a camera above the roof), then `UpdateRoomAndPortalVisibility` 0x142811e30(scene node, room, process, planes, first, simple) | in classic mode replace the room search: see "All rooms" below | C: source + call sites in the exe. Only caller: 0x140d39aff, in 0x140d39a60, called from 0x140d3950e before `Main::Swap`, main thread |
| Occlusion planes / boxes | `UpdateOcclusionPlaneVisibility` 0x1428128e0 (called at 0x140d39ad6); state at shape +0x50 | in classic mode set 2 (culled) on every shape, planes and boxes | C: source; readers 0x141cf1660 and 0x142812a50 use only states 0 and 1 |
| Actor pre-cull | `bPreCullActors`, value byte 0x14378ebd0 | 0 in classic mode | C: read each frame in `Main::Swap` 0x140d38700 (exe 0x140d3885f). What else the actor culler feeds (animation rate): not read |
| Bounding-volume occlusion | `bEnableBoundingVolumeOcclusion`, 0x14378eaf8 | 0 in classic mode | C: copied each frame at 0x140d388d4 |
| Distance fade | `BSFadeNode::ComputeFadeAmount` 0x1427d2710: distance from the camera; near and far multiplied by `DAT_1438c4e64` (1.0) | raise 0x1438c4e64 to about 1 + camera distance / near distance (3 to 4); or fading off, byte 0x1438c4e44 = 0 | C: source + image values. Keep and restore the old value; the game writes it too (0x1427d2460) |
| Shader / mesh LOD | same function: level = distance / 7200, forced by `DAT_146721974` when not -1 | write 0.0 there directly (setter 0x1427d25c0 turns 0 into -1) | C: source, disassembly. That mesh LOD follows it: I |
| Frustum test | `BSCullingGroup::Process` 0x141ccce70 | keep: it is right for any camera | C |
| Cells loaded | grid round the player, 5 x 5 | nothing: a camera 60 m up stays over them | I |
| Our own | `F4RHI_CULL` (off), caster feed and lamp ranges (8,000 / 10,000) round the camera | nothing at 20 to 60 m = 1,400 to 4,200 units | C ranges, I effect |

**All rooms.** In 0x1400fe130, after its two resets (0x141cbbfd0, 0x141cbbeb0), for each room of the portal graph (scene node +0x238;
array +0x40, count +0x50): `f = 0x141cf0930()`; `0x141cf12c0(f, camera)` (camera planes, no extra ones);
`0x141cbc1f0(entry, room, f)`; `0x141cbbf10(entry, room)` (adds once only); `0x141cf28f0(f)`. Then 0x142811e30 once with room 0, first = true,
simple = true for the outside. These are the calls 0x142811e30 itself makes for its first room (C, source read; the combination has
not been run). Do **not** simply call 0x142811e30 for every room with simple = true: it gives the neighbours it reaches a compound
frustum that never got the camera's planes; done in the order above, neighbours are already in the map and are left alone.
Entry = culling process +0x150, camera = culling process +0x18.

Precombined meshes stay on: they hang in the cell's scene graph and are found by the ordinary walk of `BuildSceneLists`
0x14284df50 when previs is off (M: the runs with previs off ran that way).

Whole-object removal: `DrawWorld::MainAccum` 0x14284f350 already shows every culler (sphere, geometry, 5 flag bytes) to
`F4RHI_CullBatch` and undoes the change after `AccumulatePasses` 0x141ccd520 (C). Entries marked "always render" ignore the byte: with
previs on that is all of them, one more reason for previs off. Only the path with `bCullingBatch` 0 (default) is hooked.

## 4. The player's floor and what is above it

Recommended: rays into our own ray tracing scene, one compute pass a frame after `RayViewBuild`, read back 2 to 3 frames later (the
ring of `f4cull_core.cpp` is the model; never waits).
1. For each cell of the 64 x 64 map one ray straight up from 100 units over the player's feet: distance to the first ceiling.
   Mask without glass and LOD; leave skinned shapes out by giving them 0x7f and tracing with 0x80.
2. CPU: flood from the player's cell over covered neighbours = the footprint of this building's storey. Not flooded = not cut.
   Houses that touch flow together; bounded by the map (accepted).
3. Cut height of the footprint = median ceiling - 4 units; cells of the player's own space with a higher ceiling (hall) keep theirs, limited.
4. **Stairs.** No timer: the height is a function of the player's head. The lowest slab whose underside is above the head within about
   3 m counts as "above". While the head goes from 40 units under that underside to the slab's top, the cut moves from this ceiling to
   the next with a smoothstep. Up and down give the same picture at the same place, so nothing flickers. A light damping (0.1 s) hides
   the read-back delay and steps.
5. Teleport, door, load: forget the map; until the first answer cut nothing indoors but the hole.

Others: game raycasts (few a frame, main thread; good **first version**: one up, eight around); navmesh height (says the floor under
the feet, not the ceiling; triangles missing on clutter); static bounds (spheres, merged meshes: useless here).

## 5. Cost (E unless marked) and build order

At 3840x2160 output, DLSS quality (2560x1440 rendered), RTX 5090:
- test in every world pixel shader: a draw with one texture read costs 0.008 ms a layer (M, `gpu_cost_4k.md` 5); 6 to 10 layers of
  pre-pass + G-buffer + forward: 0.05 to 0.1 ms, plus 0.1 to 0.4 ms because `discard` weakens early depth writes.
  On an 8 GB card 4 to 5 times that. If too much: only draws whose bound crosses the volume use the cut version
  (needs the geometry's address in the command blob, `native_culling.md` 3.3).
- rays up: 4,096, about 0.02 ms; map and flood on the CPU under 0.05 ms.
- previs off: +0.3 (Diamond City) to +2.1 ms (Faneuil Hall) of main thread at eye height (M). From above fewer objects are in the frustum:
  expected less, to be measured.
- removed roofs give some of it back.
Sum: about +0.5 to 1 ms in ordinary places, up to +2.5 downtown.

Steps, each testable alone:
1. `rhi\classic\visibility.inl`: previs toggle, fade scale, pre-cull bytes, restore on leaving. Test: camera 40 m up, nothing missing outdoors.
2. Game side: 0x1400fe130 and 0x1428128e0 ask the DLL whether classic mode is on. Test: interior with rooms (MassFusion01) from above.
3. `rhi\classic\cutaway.inl`: fixed plane by console number. Whole-object removal in `F4RHI_CullBatch` + keep-alive. Test: roofs that are single objects go, shadows stay.
4. Layer: root parameter, `PipelineKey` bit, main-view flag, null-pixel-shader version. Test: `rhi\test_native.ps1`, new scenario.
5. `devtools\shaders\cut.py` + `package.py --cut`: DFPrepass and depth shaders first, then Effect, Lighting, Water, the rest; harness with an "off" build bit-equal to the plain one.
6. Tessellated pipelines (DXBC blobs).
7. Hole for the player, then for fighters.
8. Rays up, flood, stairs.
9. God-ray start, cache centre, fog; black wall tops; dither; optional sun through the cut.

## 6. Not settled
- Whether `SV_Position.z` in the pixel shader contains the rasterizer's depth bias (decals, pre-pass bias modes): at most a hair's
  difference at the cut edge; look at it in step 4.
- Which geometry really uses the tessellated pipelines, and how often.
- Fade scale: who writes 0x1438c4e64 during play (one write is in the world object's set-up, near 0x1400f4968; setters 0x14010d410, 0x1427d2460).
- Whether declaring all rooms visible costs noticeable time in cells with many rooms.
- Lights: with previs off `LightUpdate` runs the per-light room test (0x142814ee0 region); expected right once all rooms are visible, not traced.
- How far a precombined mesh spans in height: worth a count over real cells before step 3 is trusted for anything.
- Sound: `PlayerCharacter::UpdateCamera` 0x140e9e4d0 sets the listener's place and direction from the camera
  each frame (calls on the object returned by 0x141ac9a70).
