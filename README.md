> **Version 1.3 is outdated and gets no more fixes.** The current version is [2.0](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-2.0). It runs in the newest Fallout 4 from Steam (1.11.240), so you don't have to downgrade the game any more.

## Versions

| Branch | What it is |
|---|---|
| [`f4rhi-2.0`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-2.0) | **the current version.** Runs in Fallout 4 1.11.240 and 1.10.163. [Release notes](https://github.com/theSchizz92/Fallout4-RT/blob/f4rhi-2.0/docs/release/RELEASE_NOTES_2.0.md) |
| [`f4rhi-1.4`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.4) | **outdated, no more fixes.** Animation repairs, AMD FSR Ray Regeneration, fixes for AMD cards. [Release notes](https://github.com/theSchizz92/Fallout4-RT/blob/f4rhi-1.4/docs/release/RELEASE_NOTES_1.4.md) |
| [`f4rhi-1.3`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.3) | **version 1.3, this page: outdated, no more fixes. Everything in it is in 1.4. Last updated 2200 PST 12/28/2026.** [Release notes](docs/release/RELEASE_NOTES_1.3.md) |
| [`f4rhi-1.2`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.2) | the version before: no metal, and all our settings as rows in the game's own list. [Release notes](docs/release/RELEASE_NOTES_1.2.md) |
| [`f4rhi-1.0`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.0) | the first version, kept as it was |

# Fallout 4 (PC 1.10.163) on Direct3D 12 with ray tracing
[![Fallout 4: original vs ray traced, side by side](https://img.youtube.com/vi/2eub1NyrI6o/maxresdefault.jpg)](https://www.youtube.com/watch?v=2eub1NyrI6o)


*Version 1.0 (left) and Version 1.2 with RT corrections, streaming improvements, and volumetrics (right), same walk, 4K. Click to watch.*

This tree is the [f4_decomp](https://github.com/momusdigital/f4_decomp) decompilation of Fallout 4 (at its commit
`00cee10bb6d00c76f442f3a86f49d6588ce77835`) with a new renderer back end. The game's Direct3D 11 calls are carried
out in Direct3D 12 by a module of our own (`f4rhi.dll`, source in `rhi\`), and on top of that:

- ray-traced sun shadows, lamp shadows, one bounce of indirect light and sun shafts (DXR 1.1 ray queries);
- metal drawn as metal, and ray-traced reflections on it; both are off by default;
- DLSS Super Resolution with Ray Reconstruction, or AMD FSR or Intel XeSS in its place; NVIDIA Reflex, HDR10 output;
- GGX highlights in the deferred lights;
- work against hitches: pooled video memory and acceleration structures, scene work off the main thread, a pipeline
  cache, shorter loads;
- fixes for running above 60 frames a second and under a render scale (timer, loading screens, Pip-Boy, pause menu,
  VATS, sun glare);
- our settings in a window of their own, opened from the game's Settings > Display or with F10.

### New in 1.3

- **Metal drawn as metal.** Bare steel, copper and brass reflect more strongly, in their own colour. Paint, rust and wood on
  the same object are told apart. This stays off until you switch it on.
- **Ray-traced reflections on metal**, without the speck pattern of an earlier attempt. Off until you switch it on. As of right now
  it only support Ray Reconstruction, so an NVIDIA RTX card is required. If you own an AMD card and want to test with Ray Regen hit me up.
- **A window for our settings**, with six pages and a few words beside every row: what each does and what it costs. It's new and has
  been tried in one short session of play; there is a switch that brings the old list back. Allows you to see the changes live in the game
- **Upscale before effects** (added 28 December). DLSS, FSR or XeSS can now work on the scene's own light, before bloom, the tone map
  and depth of field are laid over it. The picture is steadier, skies are smoother and black is really black, so dark rooms look darker.
  Off until you switch it on: page "Performance", and you see the change at once. It costs 0.1 to 0.4 ms a frame (4K, RTX 5090).
- **HDR has a switch** (added 28 December): "HDR output" on the page "Picture". It is on, and does something only while HDR is on in Windows.
- A frame counter for the top left corner. It's off; the window's page "Performance" has the switch.

The [release notes](docs/release/RELEASE_NOTES_1.3.md) have the details, and every row of the window. Version 1.2 brought
steadier frames, FSR and XeSS, the original's colours and sunbeams in ground fog: see
[its notes](docs/release/RELEASE_NOTES_1.2.md).

### How fast it is

One recorded walk of 81 seconds through downtown Boston at noon (Bunker Hill to Goodneighbor), played back three times on
the same PC: RTX 5090, Ryzen 7 9800X3D, 3840 x 2160, the same game settings, filmed, no frame generation. **These are the
figures of version 1.2.** 1.3 with metal and its reflections switched on, one ray for four pixels, took 7.9 ms (126 fps) on the same walk, the
slowest 1 % 10.1 and 10.7 ms (two laps, not filmed). A ray for every pixel is now the default. In three places measured on their own that
added 0.27 to 1.06 ms a frame, against 0.24 to 0.55 ms.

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
- **Does it run on AMD or Intel cards?** On AMD, yes: [StarMrGamer](https://github.com/theSchizz92/Fallout4-RT/pull/4) runs version 1.2 on a
  Radeon RX 7800 XT under Linux (Proton) with FSR 4, and wrote the change that makes the ray tracing two to three times as fast there. With it
  they measured 12 to 16 ms a frame at 2560 x 1440, FSR Quality. It is in this version. AMD under Windows and Intel cards: no report yet.
  Ray tracing needs DirectX Raytracing 1.1 (Radeon RX 6000 or newer, Intel Arc). Reports are welcome as an issue, with `f4rhi.log`;
  read the log first, it contains folder names.
- **Do mods work?** Ordinary ones (models, textures, plugins) load as before; only a few have been tried. Script extenders and
  plugins that rely on addresses inside the executable are not expected to work, because the executable is rebuilt.

## About this tree

[`docs/port/CHANGES.md`](docs/port/CHANGES.md) describes every change: what, how and why. The
[release notes](docs/release/RELEASE_NOTES_1.3.md) are the short form: how to install, every setting, known issues, how to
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
| `rhi\` | the renderer module and its offline tests (new). `rhi\classic\` is the code of Fallout Classic: it is built in and stays off here |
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
| **Visual Studio 2022** with the C++ x64 tools and a Windows SDK that has `dxc.exe` and `fxc.exe` | Microsoft | installed, on any drive: the scripts ask Windows where. If they do not find it, name the folder: `$env:F4_WINDOWS_SDK = 'E:\Windows Kits\10'` |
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

4. **Optional, after installing: the grass file** for the setting "Grass distance" (without it the grass keeps the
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

To go back: put the original `Fallout4.exe` back and delete `f4rhi.dll`. If you already play 1.2, only `f4rhi.dll` has to be
built again: "Coming from 1.2" in the [release notes](docs/release/RELEASE_NOTES_1.3.md), which also say what to do coming from 1.0.

## Run and settings

Start the game as usual (the launcher or `Fallout4.exe`). Nothing has to be set: the module starts in its play
configuration (native Direct3D 12, ray-traced shadows and lights, DLSS quality with Ray Reconstruction, HDR where the
display has it on, Reflex). Metal and its reflections are off; the options window has them on its page "Reflections".

- **Settings > Display** in the game has three rows of ours below the game's own: "DLSS quality", "DLSS frame generation" and
  "Ray tracing options". The third one reads "Open": change it to either side and our window opens. During play **F10** opens it too.
- **The options window** stands on the left, so that you see the game on the right. The pause menu goes away and the world stands
  still while the window is open, and most changes show at once. It has six pages: Ray tracing, Reflections, Lamps, Air and
  water, Performance, Picture. It is made for mouse, arrow keys and controller. Esc, F10 or B closes it.
- **This window is new.** It has been tried in one short session of play. F10, the mouse, a controller and the picture on an HDR
  display have not been confirmed yet. If it does not work for you, start the game from a text file named `start.bat` in the game's
  folder with these two lines. All our rows are then in Settings > Display again, as in 1.2:

  ```bat
  set F4RHI_OPTIONS_WINDOW=0
  start "" Fallout4.exe
  ```

- **Playing without HDR:** set "HDR output" on the page "Picture" to Off and start the game again. A line `F4RHI_HDR=0` in `f4rhi.ini`
  does the same. If HDR is off in Windows, the game is not in HDR either. We never change Windows' own setting.
- Rows marked "restart" take effect at the next start. Choices are saved in `f4rhi.ini` beside `f4rhi.dll`; delete the file to
  return to the defaults.
- Settings > Gameplay has five more rows, for Fallout Classic. They do nothing here. Leave "Classic view" on the page "Picture"
  off as well: that mode needs a shader package of its own and is described on
  [its branch](https://github.com/theSchizz92/Fallout4-RT/tree/fallout-classic).
- Every setting is also an environment variable (`F4RHI_DLSS=balanced`), which wins over the file.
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
