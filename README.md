> **Version 1.0 is outdated and gets no more fixes.** The current version is [2.0](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-2.0). It runs in the newest Fallout 4 from Steam (1.11.240), so you don't have to downgrade the game any more.

# Fallout 4 (PC 1.10.163) on Direct3D 12 with ray tracing

[![Fallout 4: original vs ray traced, side by side](https://img.youtube.com/vi/HeRGV1puz4U/maxresdefault.jpg)](https://youtu.be/HeRGV1puz4U)


*Original (left) and ray traced with DLSS Quality (right), same walk, 4K. Click to watch.*

This tree is the [f4_decomp](https://github.com/momusdigital/f4_decomp) decompilation of Fallout 4 (at its commit
`00cee10bb6d00c76f442f3a86f49d6588ce77835`) with a new renderer back end. The game's Direct3D 11 calls are carried
out in Direct3D 12 by a module of our own (`f4rhi.dll`, source in `rhi\`), and on top of that:

- ray-traced sun shadows, lamp shadows, one bounce of indirect light and sun shafts (DXR 1.1 ray queries); metal
  reflections, which are off by default;
- DLSS Super Resolution and Ray Reconstruction, NVIDIA Reflex, HDR10 output;
- GGX highlights in the deferred lights;
- work against hitches: pooled video memory and acceleration structures, scene work off the main thread, a pipeline
  cache, shorter loads;
- fixes for running above 60 frames a second and under a render scale (timer, loading screens, Pip-Boy, pause menu,
  VATS, sun glare);
- our settings as rows in the game's own Settings > Display menu.

`docs\port\CHANGES.md` describes every change: what, how and why. `docs\release\RELEASE_NOTES_1.0.md` is the short
form: what 1.0 is, how to install it, the Display rows, known issues, how to go back.

**Source only.** There are no game files, no executables, no shader bytecode and no third-party SDK files here. You
need your own copy of the game, and you build your own executable from it. Read upstream's README
(`README_f4_decomp.md`) first: everything it says about what the decompilation is, and is not, applies here too.
Read `LICENSE-f4rhi.md` for what is licensed and what is not.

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

With `f4rhi.dll` deleted from the game folder, the rebuilt executable is the game as it was, on Direct3D 11. The same
changes without the upstream source exist as a change set (made by `devtools\make_patchset.ps1`; its `MANIFEST.txt`
lists every path).

## What you need

Nothing in this list is supplied here; each is obtained from its owner under its own licence.

| What | Where from | Where it goes |
|---|---|---|
| **Fallout 4 for PC**, legally owned, and its **1.10.163 executable with plain code** | your own copy, as upstream's README describes. This repository does not supply the executable, any part of it, or any way to produce it. | the image is read by the build (`-Image`); it is never changed |
| **Windows 10 or 11, 64-bit**; a graphics card with DXR 1.1 for ray tracing; an NVIDIA RTX card for DLSS, Ray Reconstruction and Reflex. Minimum and recommended systems: `docs\port\system_requirements.md` | | |
| **Visual Studio 2022** with the C++ x64 tools and a Windows SDK that has `dxc.exe` and `fxc.exe` | Microsoft | installed |
| **Python 3.10+**, **7-Zip**, **Git** | | on the path |
| **Visual C++ 2012 Update 5** (and 2010, 2008, 2005 for a few files) | Microsoft's own packages, unpacked by upstream's `tools\get_vs2012.py` and its siblings | anywhere; set `F4_MSVC_ROOT`, `F4_MSVC2010_ROOT`, `F4_MSVC2008_ROOT`, `F4_MSVC2005_ROOT` |
| **f4_decomp_exe** at commit `c0adbd16c1ca681fd4d9cc7bfd938c6441591c36` (builds the executable; a separate project under its own terms) | `git clone https://github.com/momusdigital/f4_decomp_exe f4_decomp_exe-main` in the root of this tree, then `git -C f4_decomp_exe-main checkout c0adbd16c1ca681fd4d9cc7bfd938c6441591c36` | `f4_decomp_exe-main\` (ignored by git here; its `decomp` submodule is not needed) |
| **NVIDIA DLSS SDK**: headers and the `nvsdk_ngx` library for the build; `nvngx_dlss.dll` and `nvngx_dlssd.dll` to run | NVIDIA (github.com/NVIDIA/DLSS), under the DLSS SDK licence | SDK folder: `rhi\build.ps1 -Dlss <folder>`; the two DLLs: beside `Fallout4.exe` |
| **NvAPI** (optional, for Reflex) | NVIDIA (github.com/NVIDIA/nvapi) | `rhi\build.ps1 -Nvapi <folder>`. Without it the module builds and reports Reflex unavailable. |
| **NRD** and **MathLib** (optional; an alternative denoiser that is off by default) | NVIDIA (github.com/NVIDIA-RTX) | `rhi\build.ps1 -Nrd -NrdSdk <folder> -NrdLib <folder>`; `rhi\rt\nrd\prepare.ps1` says how |
| **Direct3D 12 Agility SDK** | **not needed.** The renderer uses nothing newer than DXR 1.1, which Windows' own Direct3D 12 has. `devtools\add_d3d12_exports.py` exists only to load the debug layer from `<game folder>\D3D12\` on a development machine; do not run it on an executable you play with. | - |

RTXDI is not used by the build (the ReSTIR pass here is our own code).

## Build

All commands from the root of the tree, in PowerShell. Several scripts have defaults that are the paths of the
machine they were written on; pass the parameters shown.

1. **The module.**

   ```powershell
   .\rhi\build.ps1 -Dlss <DLSS SDK folder> -Nvapi <NvAPI folder>     # -> rhi\out\f4rhi.dll
   ```

   The GGX step inside it (`rhi\lighting\make_table.ps1`) compiles our replacement shaders with `fxc` and needs no
   game files.

2. **The executable.**

   ```powershell
   powershell -File devtools\build_custom.ps1 -Image <your plain-code Fallout4.exe> -Worktree <a scratch folder that does not exist yet> -Base 00cee10bb6d00c76f442f3a86f49d6588ce77835
   ```

   `-Base` names the unedited upstream source the edits are measured against (in this tree: the upstream commit, the
   parent of the one commit that added our work). The scratch folder is reset and cleaned by the script every time:
   never point it at a folder with work in it. The result is `f4_decomp_exe-main\.local\Fallout4_custom.exe`. It
   contains the game's code: **never share it.**

3. **Optional: the DXIL shader package** (the game's shaders rebuilt with `dxc`; without it the game's own shaders are
   used and nothing else changes): `devtools\shaders\README.md`. Its output is made from your game data and stays on
   your machine.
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

Copy into your Fallout 4 folder (keep a copy of the original `Fallout4.exe`):

| File | From |
|---|---|
| `Fallout4.exe` | `f4_decomp_exe-main\.local\Fallout4_custom.exe`, renamed |
| `f4rhi.dll` | `rhi\out\` |
| `nvngx_dlss.dll`, `nvngx_dlssd.dll` | the DLSS SDK (NVIDIA cards) |
| `f4rhi_shaders.bin` | step 3, if you made it |
| `f4rhi_grass.bin` | step 4 writes it there |

To go back: put the original `Fallout4.exe` back and delete `f4rhi.dll`.

## Run and settings

Start the game as usual (the launcher or `Fallout4.exe`). Nothing has to be set: the module starts in its play
configuration (native Direct3D 12, ray-traced shadows and lights, DLSS quality with Ray Reconstruction, HDR where the
display has it on, Reflex). Ray-traced reflections are off; the Display row "Reflections" switches them on.

- **Settings > Display** in the game shows our rows. Rows marked "(restart)" take effect at the next start. Choices
  are saved in `f4rhi.ini` beside `f4rhi.dll`; delete the file to return to the defaults.
- Every setting is also an environment variable of the same name (`F4RHI_DLSS=balanced`), which wins over the file.
  `docs\port\release_defaults.md` lists the defaults; `docs\port\integration_switches.md` and section 4 of
  `docs\port\CHANGES.md` list every switch.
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
| No DLSS (not an NVIDIA card, or the DLL missing) | full resolution with the game's own anti-aliasing; `DLSS: ...` |
| No Ray Reconstruction DLL | DLSS Super Resolution with our own denoisers |
| Display without HDR, or HDR off in Windows | SDR; `HDR output: off: ...` |

Only a person can check the Pip-Boy, VATS, the pause menu, scopes and workbenches; no test of ours sends input to the
game. Section 5 of `docs\port\CHANGES.md` lists what is known and open.

## Tests

Offline, without the game: `rhi\test_native.ps1` (the Direct3D 11 layer), `rhi\rt\test\build.ps1 -Run` (the
ray-traced passes), `rhi\rt\test\build_rr.ps1 -Run` (Ray Reconstruction), and one script per feature folder. Several
need an NVIDIA card; some need files made from your game data in `.local\`.

## Licence

- Our work (`rhi\`, `devtools\`, `docs\`, `include\f4rhi_*.h`, our edits): MIT, `LICENSE-f4rhi.md`. Read its NOTICE.
- The f4_decomp source and tools: CC0 1.0 (`LICENSE`), as upstream states and with the limits upstream states: CC0
  grants no rights in Fallout 4, its code, its data, the libraries linked into it, or any trademark.
- `third_party\zlib-1.2.7`: the zlib licence.
- NVIDIA's SDKs, Microsoft's compilers and SDKs, f4_decomp_exe: not included; theirs.

Fallout, Fallout 4, Bethesda and ZeniMax are trademarks of ZeniMax Media Inc. This project is not affiliated with or
endorsed by them. Takedown requests for the decompiled source go to upstream's contact in `README_f4_decomp.md`; for
what this project added, open an issue on the repository this tree is published in.
