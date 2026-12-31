# Fast location transitions (4-stage loading pipeline)

State: version 1.4.3+ (`f4rhi-1.4`).

## 1. What slows down transitions in Fallout 4 (1.10.163)

Profiling `TES::LoadInterior` (`0x1400f7d50`), `TES::LeaveInterior` (`0x1400f8250`), `IOManager::LoadQueuedPriority`
(`0x141ca3a10`) and `BSResource::Archive2::ReaderStream` (`0x141b70630`) shows four stacked bottlenecks:

1. **Artificially throttled loading loop and black fade.**
   - `IOManager::LoadQueuedPriority` sleeps 50 ms per poll while I/O tasks complete (`F4RHI_GAME_LOADPOLL` existed in
     `rhi\hitch\game_load.inl` but was off by default).
   - `IOManager::UpdateQueue` slices post-processing to `iPostProcessMillisecondsLoadingQueuedPriority = 20 ms`.
   - `fMinSecondsForLoadFadeIn` (`exe+0x36d4ab0`) holds the screen black for a fixed `1.5 s` after loading finishes.
   - `BSTextureDB::PurgeUnusedTextures(false)` is called up to three times per interior entry and again on exit,
     flushing textures that will be needed immediately on return.
2. **Single-threaded zlib decompression for non-texture BA2 archives and `.csg` precombines.**
   - `tex_ahead.inl` already parallelized texture chunks, while general `GNRL` archives (`Meshes.ba2`,
     `MeshesExtra.ba2`, `Animations.ba2`, `Materials.ba2`) and `Fallout4 - Geometry.csg` pages still inflated on the
     calling thread through stock `zlib`.
3. **Destroying the 5x5 outdoor cell grid on every interior visit.**
   - Even with `bPreemptivelyUnloadCells=0`, `TESObjectCELL::Detach` (`0x1403bfe60`) strips 3D from every outdoor
     reference (`DetachRefHelper`, `0x1403c3f79`) and tears down all 25 precombine sets (`DetachCombinedObjectArt`,
     `0x1403b42e0`), while the ray-tracing scene sweeps unused outdoor BLAS entries after 600 indoor frames. Leaving a
     building forces a full rebuild of 25 cells, ~1,800 `.csg` pages, and ~13,200 BLAS structures.
4. **Cold doors wait until activation.**
   - Bethesda's built-in `PlayerCharacter::PreloadLinkedAreas` (`0x140ebe2a0`) is disabled (`bPreloadLinkedAreas=0`)
     because it scans a 58 m radius every tick, calls `TES::PreloadWorld(..., false)` (which kills `pGridCellA`), and
     calls `TES::ClearOldestBufferedCell()` whenever no doors are found indoors—which would destroy cached outdoor
     cells.

## 2. The four stages

All code lives under `rhi\` and hooks the unchanged `Fallout4.exe 1.10.163.0` through `rhi\hooks\sites.txt` /
`sites.inc`. Every hook group disables itself cleanly if a site check does not match, and `F4RHI_DEFAULTS=0` leaves
every switch off for offline and A/B test harnesses.

### Stage 1 — Fast transition pump, shorter black fade, RAM-guarded texture keep (`F4RHI_FASTLOAD=1`)
- Files: `rhi\hitch\fast_transition.inl`, `rhi\hitch\ram_profile.inl`, hook group `fastload`.
- Raises `iPostProcessMillisecondsLoadingQueuedPriority` (`20 -> 100 ms`) during active transitions and restores it on
  exit.
- Enables `F4RHI_GAME_LOADPOLL=1`, `F4RHI_GAME_TEXSWAPS=256`, `F4RHI_LOAD=1`, and lowers `fMinSecondsForLoadFadeIn`
  from `1.5 s` to `0.15 s` (`F4RHI_LOADHOLD_BLACK`).
- Skips the five redundant `BSTextureDB::PurgeUnusedTextures` call sites (`0x1400f7dfa`, `0x1400f814c`, `0x1400f8204`,
  `0x1400f871a`, `0x1400f61a5`) while memory is within the active RAM profile budget; falls back to the game's purge
  under memory pressure.

### Stage 2 — Multi-threaded BA2 `fast_inflate`, `.csg` fast inflate, faster `LOADHOLD` (`F4RHI_BA2_THREADS=6`)
- Files: `rhi\hitch\ba2_ahead.inl`, `rhi\hitch\load_hold.inl`, `rhi\hitch\scene_jobs.inl`,
  `rhi\hitch\test\ba2_inflate_test.cpp`, hook group `ba2fast`.
- Hooks `BSResource::Archive2::ReaderStream` (`0x141b70490`..`0x141b70940`) to prefetch and decompress `GNRL` entries
  on a background worker pool (`F4RHI_BA2_THREADS`, default `6`) using `fast_inflate.h`, with automatic fallback to
  stock `zlib` on any mismatch or memory-cap hit.
- Hooks `BGSCombinedCellGeometryDB` `.csg` inflate (`0x141c8a62f`) with `fast_inflate.h`.
- Adapts `load_hold.inl` pump rate so small interiors release the loading screen promptly while heavy exterior BLAS
  builds finish faster.

### Stage 3 — 5x5 outdoor cell, precombine, and RT BLAS retention (`F4RHI_EXTCACHE=1`, `F4RHI_RAM_PROFILE=auto|16|32`)
- Files: `rhi\hitch\ext_cell_cache.inl`, `rhi\hitch\ram_profile.inl`, hook group `extcache`.
- Keeps 3D (`DetachRefKeep3D`, `0x1403c3f79`), combined geometry (`DetachCombinedArt`, `0x1403b42e0`), and ray-tracing
  BLAS entries resident while inside an interior, guarded by `ramprof::Profile`.
- Cleanly evicts cached cells on `UnloadCell` (`0x140113b30`), `PurgeBufferedCells` (`0x1400f70a0`, e.g. `pcb` or save
  load), `SetWorldSpace` (`0x1400f7a90`), or memory ceiling breach.
- **RAM guardrails (`ram_profile.inl`):** Windows Standby File Cache routinely pushes `GlobalMemoryStatusEx.dwMemoryLoad`
  to 96–98 % on 16 GB PCs even when gigabytes of reclaimable memory are free. Budgets therefore check process
  `WorkingSetSize`, `PrivateUsage` (commit), and `ullAvailPageFile` (`availCommit`):
  - **16 GB profile** (`F4RHI_RAM_PROFILE=16`, or `auto` under 24 GB physical RAM): working set <= 7.8 GB, commit <=
    12.6 GB, available commit >= 3.0 GB, max 1 preloaded door target.
  - **32 GB+ profile** (`F4RHI_RAM_PROFILE=32`, or `auto` with >= 24 GB physical RAM): working set <= 19.5–22.0 GB,
    commit <= 24.5–26.5 GB, available commit >= 4.0 GB, up to 2 preloaded door targets.

### Stage 4 — Predictive door pre-streaming (`F4RHI_DOORPRELOAD=1`, live option)
- Files: `rhi\hitch\door_preload.inl`, `rhi\options\options.h`, `rhi\options\options_glue.inl`,
  `rhi\options\options_window.inl`, hook group `doorpreload`.
- Hooks the single `CALL` site to `PlayerCharacter::PreloadLinkedAreas` (`0x140e9df4e`) on the main gameplay simulation
  thread, suppressing the destructive vanilla body.
- Every 200 ms, queries `BGSLoadedReferenceCollection::EnumTeleportDoorsCloseToPoint` (`0x14037a860`) and ranks
  enabled `ExtraTeleport` doors by distance and 2D player facing (`dist * (1.0f - 0.35f * dot)`).
- Preloads cold interiors via `TES::PreloadInterior` (`0x1400fc340`, `IO_TASK_PRIORITY_VERY_LOW`) and uncached exterior
  / child-WorldSpace gates via `TES::PreloadWorld(..., /*bufferSingleCell=*/true)` (`0x1400fc0d0`, isolated
  `PreloadedExtCellBufferA`), skipping doors already covered by Stage 3 `extcache`.
- Cancels still-pending (`state == 0`) tasks via `ExteriorCellLoader::TryCancelTaskByKey` (`0x140392ed0`) when walking
  beyond `cancelDist` (`950 u` / 13.5 m on 16 GB, `1150 u` / 16.4 m on 32 GB+).
- Exposed as a live toggle in `F10 -> Performance -> Loading -> Preload nearby doors`.

## 3. Measured results

Hardware: Intel Core i5-14600KF, NVIDIA RTX 5060 Ti 16 GB, 16 GB system RAM, Windows 11, Fallout 4 GOG `1.10.163.0`,
1920x1080, DLSS Quality + Ray Reconstruction, Reflex cap 138 FPS.

### 3.1 Four-leg Boston route (Stages 1–3 vs stock `1.4.3`)

| Transition | Stock `1.4.3` | + Stage 1 (`FASTLOAD`) | + Stage 2 (`BA2/CSG`) | + Stage 3 (`EXTCACHE`) | Gain vs Stock |
|---|---|---|---|---|---|
| 1. Cold Boston (`FaneuilHallExt`) | settle 16.3 s (screen 8.5 s, hold 2.32 s) | settle 15.1 s (screen 8.6 s, hold 2.22 s) | settle 13.1 s (screen 6.8 s, hold 1.24 s) | settle 14.1 s (screen 3.89 s, hold 1.26 s) | -2.2 s settle, -46% hold |
| 2. Enter `FaneuilHall01` | settle 7.4 s (screen 1.6 s, hold 0.20 s) | settle 6.7 s (screen 1.6 s, hold 0.18 s) | settle 6.5 s (screen 1.5 s, hold 0.13 s) | settle 6.7 s (screen 1.12 s, hold 0.12 s) | -0.7 s settle, -30% screen |
| 3. Exit to Boston (`FaneuilHallExt`) | settle 10.9 s (screen 4.5 s, hold 1.81 s, 13,234 BLAS) | settle 9.8 s (screen 3.9 s, hold 1.38 s, `LeaveInt` 1.89 s) | settle 8.9 s (screen 3.6 s, hold 0.74 s, `LeaveInt` 1.73 s) | **settle 7.6 s (screen 0.63 s, hold 0.00 s, `LeaveInt` 0.05 s, 2 BLAS, 0 `.csg`, 25/25 HIT)** | **-86% screen, 35x `LeaveInt`, 0.00 s hold** |
| 4. Enter `ConcordSpeakeasy` | settle 6.3 s (screen 1.1 s, hold 0.10 s) | settle 5.7 s (screen 1.1 s, hold 0.08 s) | settle 5.5 s (screen 1.1 s, hold 0.04 s) | settle 5.8 s (screen 0.84 s, hold 0.04 s) | -0.5 s settle, -24% screen |
| **Total `LOADHOLD` (4 legs)** | **4.43 s** | 3.86 s | 2.15 s | **1.42 s** | **-68.0%** |
| **Total route (4 legs, excl. fade)** | **58.0 s** | 50.0 s | 48.0 s | **42.3 s** | **-27.1%** (+ **-5.4 s** black fades) |

### 3.2 Stage 4 A/B door pre-streaming (`F4RHI_DOORPRELOAD=0` vs `1`, Stages 1–3 active in both)

| Scenario | `DOORPRELOAD=0` | `DOORPRELOAD=1` | Gain |
|---|---|---|---|
| Cold interior door (`0005884C`) | `LoadInterior` 0.15 s, screen 1.05 s, 409 MB I/O, 205 BA2, 408 `.csg` pages | `LoadInterior` **0.01 s**, screen **0.72 s**, 277 MB I/O, 2 BA2, **0** `.csg` pages | **15x** `LoadInterior`, **-31.4%** screen, **-32.3%** I/O |
| Cold cross-WorldSpace exit (`Commonwealth`) | `LeaveInterior` 1.22 s, screen 1.57 s, hold 0.33 s (2,180 BLAS), 1,732 BA2, settle 8.2 s | `LeaveInterior` **0.47 s**, screen **1.21 s**, hold **0.19 s** (1,354 BLAS), 651 BA2, settle **7.2 s** | **2.6x** `LeaveInterior`, **-22.9%** screen, **-42%** hold, **-62%** BA2 |
| Approach frame time (`Approach_Faneuil`, 422 `.csg` + 207 BA2 streaming) | avg 8.98 ms (111 FPS) | avg **8.98 ms** (111 FPS) | **0.00 ms** overhead |
| Approach frame time (`DiamondCityWorld`) | — | avg **8.23 ms** (121 FPS), 1% low **10.01 ms** (100 FPS), worst 10.41 ms, 0 frames > 1.5x median | Zero stutter |

### 3.3 7-leg + `pcb` stress test (16 GB RAM)

Seven consecutive transitions (`FaneuilHallExt <-> FaneuilHall01 <-> OldCornerBookstore01 <-> ConcordSpeakeasy` +
in-interior `pcb` + cold reload of downtown Boston): repeat exits hit `25/25` (`LeaveInterior` 0.04 s, screen 0.61 s,
hold 0.01 s, 2 BLAS), `pcb` cleanly evicted `25/25` cells, and memory stayed flat at `WorkingSet 5.1–5.5 GB`,
`Commit 10.9–11.8 GB` with zero crashes.
