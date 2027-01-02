# Fallout Classic: Fallout 4 (PC 1.10.163) played like the first two Fallouts

**This is the branch `fallout-classic`.** It is version 1.2 of the renderer below plus one more mode, "Classic view": Fallout 4 from
above, houses that open where they hide you, a grid of hexagons, and fights in turns with action points. It is an early state with
known faults; the first page below lists them.

| | |
|---|---|
| [docs/classic/README.md](docs/classic/README.md) | what it is, what works, known issues |
| [docs/classic/PLAYING.md](docs/classic/PLAYING.md) | keys, fights, settings |
| [docs/classic/BUILDING.md](docs/classic/BUILDING.md) | how to build it: the steps below, and a shader package of its own |
| [docs/classic/DESIGN.md](docs/classic/DESIGN.md) | how it works, for programmers |

Everything from here on is the page of version 1.2, which this branch contains. Without "Classic view" the game plays and looks as
it does there.

---

# The renderer: Direct3D 12 with ray tracing

[![Fallout 4: original vs ray traced, side by side](https://img.youtube.com/vi/2eub1NyrI6o/maxresdefault.jpg)](https://www.youtube.com/watch?v=2eub1NyrI6o)


*Version 1.0 (left) and Version 1.2 with RT corrections, streaming improvements, and volumetrics (right), same walk, 4K. Click to watch.*

This tree is the [f4_decomp](https://github.com/momusdigital/f4_decomp) decompilation of Fallout 4 (at its commit
`00cee10bb6d00c76f442f3a86f49d6588ce77835`) with a new renderer back end. The game's Direct3D 11 calls are carried
out in Direct3D 12 by a module of our own (`f4rhi.dll`, source in `rhi\`), and on top of that:

- ray-traced sun shadows, lamp shadows, one bounce of indirect light and sun shafts (DXR 1.1 ray queries); metal
  reflections, which are off by default;
- DLSS Super Resolution with Ray Reconstruction, or AMD FSR or Intel XeSS in its place; NVIDIA Reflex, HDR10 output;
- GGX highlights in the deferred lights;
- work against hitches: pooled video memory and acceleration structures, scene work off the main thread, a pipeline
  cache, shorter loads;
- fixes for running above 60 frames a second and under a render scale (timer, loading screens, Pip-Boy, pause menu,
  VATS, sun glare);
- our settings as rows in the game's own Settings > Display menu.

## Versions

| Branch | What it is |
|---|---|
| [`f4rhi-2.0`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-2.0) | **the current version of the renderer.** Runs in Fallout 4 1.11.240 and 1.10.163. [Release notes](https://github.com/theSchizz92/Fallout4-RT/blob/f4rhi-2.0/docs/release/RELEASE_NOTES_2.0.md) |
| [`f4rhi-1.4`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.4) | **outdated, no more fixes.** Animation repairs, AMD FSR Ray Regeneration, fixes for AMD cards. [Release notes](https://github.com/theSchizz92/Fallout4-RT/blob/f4rhi-1.4/docs/release/RELEASE_NOTES_1.4.md) |
| [`f4rhi-1.3`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.3) | **outdated, no more fixes.** Metal drawn as metal, reflections on it, a window for the settings. [Release notes](https://github.com/theSchizz92/Fallout4-RT/blob/f4rhi-1.3/docs/release/RELEASE_NOTES_1.3.md) |
| [`f4rhi-1.2`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.2) | **version 1.2, which this branch is built on. Outdated by itself; this branch gets fixes of its own.** [Release notes](docs/release/RELEASE_NOTES_1.2.md) |
| [`fallout-classic`](https://github.com/theSchizz92/Fallout4-RT/tree/fallout-classic) | **this branch.** Fallout Classic: version 1.2 with a mode that plays Fallout 4 from above, like the first two Fallouts, with fights in turns. An early state with known faults |
| [`f4rhi-1.0`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.0) | the first version, kept as it was |

### New in 1.2

- **More even frames.** The slowest frames of the test walk are clearly shorter; the ray scene's work left the main thread.
- **AMD FSR and Intel XeSS** beside DLSS, for graphics cards of every maker.
- **Colours as in the original game.** Yellow no longer turns orange in the shade, red no longer goes deep.
- **Sunbeams in a thin ground fog**, without noise or flicker. One row switches back to the clear air of 1.0.
- Shadows that blinked no longer do (turrets, large buildings behind the camera), and the main menu fills the screen.

The [release notes](docs/release/RELEASE_NOTES_1.2.md) have the full list, and every row of the Display menu.

### How fast it is

One recorded walk of 81 seconds through downtown Boston at noon (Bunker Hill to Goodneighbor), played back three times on
the same PC: RTX 5090, Ryzen 7 9800X3D, 3840 x 2160, the same game settings, filmed, no frame generation.

| | Original renderer | 1.0 | 1.2 |
|---|---|---|---|
| Average frame | 14.5 ms (69 fps) | 7.5 ms (133 fps) | 7.4 ms (136 fps) |
| Average of the slowest 1 % | 42.2 ms (24 fps) | 12.4 ms (81 fps) | 10.4 ms (96 fps) |
| Longest frame | 45.7 ms | 20.3 ms | 15.0 ms |
| Frames over 15 ms | 1,108 of 5,603 | 12 of 10,816 | 0 of 11,009 |

One run each. This is what a player gets, not equal work: the original draws all 3840 x 2160 pixels with its own
anti-aliasing and vertical sync; ours draws 2560 x 1440 and DLSS (Quality) makes the 4K picture from it. A different PC
will give different figures: see the [system requirements](docs/port/system_requirements.md).

## Questions that come up

- **Is there a download?** No. This is source code. You build it yourself, from your own copy of the game ("Build" below).
- **Does it run on AMD or Intel cards?** It is meant to, but nobody has reported a run yet. Ray tracing needs DirectX
  Raytracing 1.1 (Radeon RX 6000 or newer, Intel Arc). FSR and XeSS stand in for DLSS since 1.2; they were tried on an
  NVIDIA card only. Reports are welcome as an issue, with `f4rhi.log`; read the log first, it contains folder names.
- **Do mods work?** Ordinary ones (models, textures, plugins) load as before; only a few have been tried. Script extenders and
  plugins that rely on addresses inside the executable are not expected to work, because the executable is rebuilt.

## About this tree

[`docs/port/CHANGES.md`](docs/port/CHANGES.md) describes every change: what, how and why. The
[release notes](docs/release/RELEASE_NOTES_1.2.md) are the short form: how to install, the Display rows, known issues, how to
go back.

**Source only.** There are no game files, no executables, no shader bytecode and no third-party SDK files here. You
need your own copy of the game, and you build your own executable from it. Read upstream's README
([`README_f4_decomp.md`](README_f4_decomp.md)) first: everything it says about what the decompilation is, and is not,
applies here too. Read [`LICENSE-f4rhi.md`](LICENSE-f4rhi.md) for what is licensed and what is not.

**State.** Developed and measured on one machine (RTX 5090, 3840 x 2160, Windows 11). The fallbacks for other
hardware described below are in the code but have not been run on such hardware.

## What changed against f4_decomp

| Part | What |
|---|---|
| `rhi\` | the renderer module and its offline tests (new) |
| `devtools\` | build, test and shader tools (new) |
| `docs\` | the write-up and the design documents (new) |
| `include\f4rhi_*.h` | small headers the game side uses to reach the module (new) |
| `src\` | files of the game edited: each edit looks an export of `f4rhi.dll` up and does what the game did when the module or the export is missing |
| `build\units\` | unit lists: the addresses of the names those edits refer to |
| `README.md`, `LICENSE-f4rhi.md`, `.gitignore` | ours; upstream's README is `README_f4_decomp.md`, upstream's `LICENSE` is untouched |
| `.github\workflows\match.yml` | removed: upstream's automatic check that a change alters no function of the game. This project alters some on purpose, so the check could only fail here |

With `f4rhi.dll` deleted from the game folder, the rebuilt executable is the game as it was, on Direct3D 11. The same
changes without the upstream source can be made as a change set (`devtools\make_patchset.ps1`; its `MANIFEST.txt`
lists every path).

## What you need

Nothing in this list is supplied here; each is obtained from its owner under its own licence.

| What | Where from | Where it goes |
|---|---|---|
| **Fallout 4 for PC**, legally owned, and its **1.10.163 executable with plain code** | your own copy, as upstream's README describes. This repository does not supply the executable, any part of it, or any way to produce it. | the image is read by the build (`-Image`); it is never changed |
| **Windows 10 or 11, 64-bit**; a graphics card with DXR 1.1 for ray tracing; an NVIDIA RTX card for DLSS, Ray Reconstruction and Reflex. Minimum and recommended systems: [`docs/port/system_requirements.md`](docs/port/system_requirements.md) | | |
| **Visual Studio 2022** with the C++ x64 tools and a Windows SDK that has `dxc.exe` and `fxc.exe` | Microsoft | installed |
| **Python 3.10+**, **7-Zip**, **Git** | | on the path |
| **Visual C++ 2012 Update 5** (and 2010, 2008, 2005 for a few files) | Microsoft's own packages, unpacked by upstream's `tools\get_vs2012.py` and its siblings | anywhere; set `F4_MSVC_ROOT`, `F4_MSVC2010_ROOT`, `F4_MSVC2008_ROOT`, `F4_MSVC2005_ROOT` |
| **f4_decomp_exe** at commit `c0adbd16c1ca681fd4d9cc7bfd938c6441591c36` (builds the executable; a separate project under its own terms) | `git clone https://github.com/momusdigital/f4_decomp_exe f4_decomp_exe-main` in the root of this tree, then `git -C f4_decomp_exe-main checkout c0adbd16c1ca681fd4d9cc7bfd938c6441591c36` | `f4_decomp_exe-main\` (ignored by git here; its `decomp` submodule is not needed) |
| **NVIDIA DLSS SDK**: headers and the `nvsdk_ngx` library for the build; `nvngx_dlss.dll` and `nvngx_dlssd.dll` to run | NVIDIA (github.com/NVIDIA/DLSS), under the DLSS SDK licence | SDK folder: `rhi\build.ps1 -Dlss <folder>`; the two DLLs: beside `Fallout4.exe` |
| **FidelityFX SDK 2.4.0** (optional, for FSR): headers for the build; `amd_fidelityfx_loader_dx12.dll` and `amd_fidelityfx_upscaler_dx12.dll` to run | AMD (github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), under its licence | SDK folder: `rhi\build.ps1 -Fsr <folder>\Kits\FidelityFX`; the two DLLs (in `signedbin`): beside `Fallout4.exe` |
| **XeSS SDK 3.0.2** (optional): headers for the build; `libxess.dll` to run | Intel (github.com/intel/xess), under its licence | SDK folder: `rhi\build.ps1 -Xess <folder>`; the DLL (in `bin`): beside `Fallout4.exe` |
| **NvAPI** (optional, for Reflex) | NVIDIA (github.com/NVIDIA/nvapi) | `rhi\build.ps1 -Nvapi <folder>`. Without it the module builds and reports Reflex unavailable. |
| **NRD** and **MathLib** (optional; an alternative denoiser that is off by default) | NVIDIA (github.com/NVIDIA-RTX) | `rhi\build.ps1 -Nrd -NrdSdk <folder> -NrdLib <folder>`; `rhi\rt\nrd\prepare.ps1` says how |
| **Direct3D 12 Agility SDK** | **not needed.** The renderer uses nothing newer than DXR 1.1, which Windows' own Direct3D 12 has. `devtools\add_d3d12_exports.py` exists only to load the debug layer from `<game folder>\D3D12\` on a development machine; do not run it on an executable you play with. | - |

RTXDI is not used by the build (the ReSTIR pass here is our own code).

## Build

All commands from the root of the tree, in PowerShell. Several scripts have defaults that are the paths of the
machine they were written on; pass the parameters shown. Windows does not run scripts unless told to. This allows them in the
PowerShell window you type it in, and nowhere else:

```powershell
Set-ExecutionPolicy -Scope Process Bypass
```

1. **The module.**

   ```powershell
   .\rhi\build.ps1 -Dlss <DLSS SDK folder> -Nvapi <NvAPI folder>     # -> rhi\out\f4rhi.dll
   ```

   Add `-Fsr <folder>\Kits\FidelityFX` and `-Xess <folder>` for AMD's and Intel's upscalers. The GGX step inside it
   (`rhi\lighting\make_table.ps1`) compiles our replacement shaders with `fxc` and needs no game files.

2. **The executable.**

   ```powershell
   powershell -File devtools\build_custom.ps1 -Image <your plain-code Fallout4.exe> -Worktree <a scratch folder that does not exist yet> -Base 00cee10bb6d00c76f442f3a86f49d6588ce77835
   ```

   `-Base` names the unedited upstream source the edits are measured against (in this tree: the upstream commit that our
   commits stand on). The scratch folder is reset and cleaned by the script every time: never point it at a folder with
   work in it. The result is `f4_decomp_exe-main\.local\Fallout4_custom.exe`. It contains the game's code: **never share it.**

3. **Optional: the DXIL shader package** (the game's shaders rebuilt with `dxc`, and the water; without it the game's own
   shaders are used and nothing else changes). One command, described in
   [`devtools/shaders/README.md`](devtools/shaders/README.md). Its output is made from your game data and stays on your machine.

   ```powershell
   powershell -ExecutionPolicy Bypass -File devtools\shaders\build_package.ps1 -Game "<your Fallout 4 folder>" -Work "<a new folder outside this tree>"
   ```

4. **Optional, after installing: the grass file** for the Display row "Grass distance" (without it the grass keeps the
   game's own distance and nothing else changes). Close the game and run, once:

   ```powershell
   powershell -File devtools\build_grass.ps1 -Folder <your Fallout 4 folder>
   ```

   It opens the game in the background, visits the whole Commonwealth, writes `f4rhi_grass.bin` beside the executable
   and closes the game: about 10 minutes, several hundred MB at most. It loads no save and makes none. One file serves
   every distance in the menu; make it again only after installing a mod that changes grass or landscape. It is made
   from your game data: do not share it.

## Install

**There is nothing to download here.** The files below are the ones you made in "Build" or got from their owner; none of
them is in this repository. Keep a copy of the original `Fallout4.exe`, then copy into your Fallout 4 folder:

| File | Where you have it from |
|---|---|
| `Fallout4.exe` | **not supplied: you build it yourself, from your own copy of the game** (build step 2). It is your `f4_decomp_exe-main\.local\Fallout4_custom.exe`, renamed. It contains the game's code: never pass it on, and do not take one from anybody else |
| `f4rhi.dll` | you build it (build step 1): `rhi\out\` |
| `nvngx_dlss.dll`, `nvngx_dlssd.dll` | the DLSS SDK (NVIDIA cards) |
| `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll` | the FidelityFX SDK, for FSR (any card) |
| `libxess.dll` | the XeSS SDK, for XeSS (any card with shader model 6.4) |
| `f4rhi_shaders.bin` | build step 3, if you made it |
| `f4rhi_grass.bin` | build step 4 writes it there |

To go back: put the original `Fallout4.exe` back and delete `f4rhi.dll`. Coming from 1.0: "Coming from 1.0" in the
[release notes](docs/release/RELEASE_NOTES_1.2.md).

## Run and settings

Start the game as usual (the launcher or `Fallout4.exe`). Nothing has to be set: the module starts in its play
configuration (native Direct3D 12, ray-traced shadows and lights, DLSS quality with Ray Reconstruction, HDR where the
display has it on, Reflex). Ray-traced reflections are off; the Display row "Reflections" switches them on.

- **Settings > Display** in the game shows our rows, the most noticeable first. Rows marked "(restart)" take effect at the
  next start. Choices are saved in `f4rhi.ini` beside `f4rhi.dll`; delete the file to return to the defaults.
- Every setting is also an environment variable of the same name (`F4RHI_DLSS=balanced`), which wins over the file.
  [`docs/port/release_defaults.md`](docs/port/release_defaults.md) lists the defaults;
  [`docs/port/integration_switches.md`](docs/port/integration_switches.md) and section 4 of
  [`docs/port/CHANGES.md`](docs/port/CHANGES.md) list every switch.
- `F4RHI_DEFAULTS=0` starts with everything off; `F4RHI_MODE=dx11` runs the original renderer through the module.
- The first run compiles pipelines as things are first seen and stutters for it; they are kept in
  `f4rhi_pipelines.bin*` beside the executable for the next run.
- Set the game itself to borderless at your display's resolution.

## When something is wrong

`f4rhi.log` beside `f4rhi.dll` is written anew at every start. Its first lines say which mode, adapter and options
are in effect, and every fallback says why in a sentence:

| Machine | What happens |
|---|---|
| No Direct3D 12 | one message box (shown once), then the original Direct3D 11 renderer; `native mode failed` in the log |
| Direct3D 12 without DXR 1.1 | the game's own shadows and lights; the log says the ray view could not be made |
| No DLSS (not an NVIDIA card, or the DLL missing) | XeSS on an Intel card, FSR on any other, if its file is there; otherwise full resolution with the game's own anti-aliasing; `upscaler: ...`, `DLSS: ...` |
| No Ray Reconstruction DLL | DLSS Super Resolution with our own denoisers |
| Display without HDR, or HDR off in Windows | SDR; `HDR output: off: ...` |

Only a person can check the Pip-Boy, VATS, the pause menu, scopes and workbenches; no test of ours sends input to the
game. Section 5 of [`docs/port/CHANGES.md`](docs/port/CHANGES.md) lists what is known and open.

## Tests

Offline, without the game: `rhi\test_native.ps1` (the Direct3D 11 layer), `rhi\rt\test\build.ps1 -Run` (the
ray-traced passes), `rhi\rt\test\build_rr.ps1 -Run` (Ray Reconstruction), and one script per feature folder. Several
need an NVIDIA card; some need files made from your game data in `.local\`.

## Licence

- Our work (`rhi\`, `devtools\`, `docs\`, `include\f4rhi_*.h`, our edits): MIT, [`LICENSE-f4rhi.md`](LICENSE-f4rhi.md). Read
  its NOTICE.
- The f4_decomp source and tools: CC0 1.0 ([`LICENSE`](LICENSE)), as upstream states and with the limits upstream states: CC0
  grants no rights in Fallout 4, its code, its data, the libraries linked into it, or any trademark.
- `third_party\zlib-1.2.7`: the zlib licence.
- The SDKs of NVIDIA, AMD and Intel, Microsoft's compilers and SDKs, f4_decomp_exe: not included; theirs.

Fallout, Fallout 4, Bethesda and ZeniMax are trademarks of ZeniMax Media Inc. This project is not affiliated with or
endorsed by them. Takedown requests for the decompiled source go to upstream's contact in `README_f4_decomp.md`; for
what this project added, open an issue on the repository this tree is published in.
