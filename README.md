# You don't have to downgrade Fallout 4 any more

**Version 2.0.1 runs in the newest Fallout 4 from Steam (version 1.11.240), just as Steam installs it.** Ray tracing, DLSS, FSR, XeSS, HDR and the script extender (F4SE) all
work there. You need no older version of the game and no downgrade tool. The same download runs in version 1.10.163 as well.

## Download and install

You need Fallout 4 for PC from Steam: **version 1.11.240**, which Steam installs today, **or version 1.10.163**. No other version works. The setup shows which one you have. For ray tracing you need a GeForce RTX, a Radeon RX 6000 or newer, or an Intel Arc GPU.

1. Open the [newest release](https://github.com/theSchizz92/Fallout4-RT/releases/latest) and download `Fallout4-RT-2.0.1.zip`.
2. Unpack the zip file (right-click, "Extract All").
3. Close Fallout 4 and double-click `Install.cmd` in the unpacked folder.
4. Check the game folder and click "Install". It takes one to two minutes.
5. Start the game like usual. The first start shows a bar for up to a minute, while your card compiles shaders. **F10** opens the options.

To take it out again, double-click `Install.cmd` and click "Remove".

- **Coming from 2.0.0, 1.4.5 or older:** start the new `Install.cmd` and click "Install". Your settings stay.
- **Steam has updated your game?** Start `Install.cmd` again and click "Install": the shaders have to be made for the new version. The game tells you when that is needed.
- **You start the game from a mod manager or a mod list that has its own copy of the game?** Choose the folder of that copy in the setup, not the one in Steam.

Your `Fallout4.exe`, your saves and the game's settings are not changed. The download has nothing of the game in it: the shaders are made
on your PC, from your own copy.

**2.0 is new.** We played and measured it on one PC with a GeForce RTX 5090. If something is wrong on yours, open an [issue](https://github.com/theSchizz92/Fallout4-RT/issues) and attach `f4rhi.log` from the
game folder. In 1.10.163 you can go back to [1.4.5](https://github.com/theSchizz92/Fallout4-RT/releases/tag/v1.4.5) at any time.

### If you stay on 1.10.163

Some mods still need the older version, and it goes on working here. Steam's console can download it:
[this guide](https://forums.nexusmods.com/topic/13494967-downgrading-fallout-4-from-1109840-to-1101630-steam/) shows how. Put all the downloaded parts together in one game folder.

Did you use a downgrade tool? Then look at `Data\Fallout4 - Shaders.ba2`: right-click, Properties, "Size". It has to be **12,795,022 bytes**. Some tools leave
the newer file there, and the setup cannot use it; take that one file from the 1.10.163 download of the guide. Don't use Steam's "Verify integrity of game files": it installs the
newest version of the game again.

## Versions

| Branch | What it is |
|---|---|
| [`f4rhi-2.0`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-2.0) | **the current version, this page: 2.0.1, January 2027.** Runs in Fallout 4 1.11.240 and 1.10.163. New fixes go here. [Release notes](https://github.com/theSchizz92/Fallout4-RT/blob/f4rhi-2.0/docs/release/RELEASE_NOTES_2.0.md) |
| [`f4rhi-1.4`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.4) | **outdated, no more fixes.** Everything in it is in 2.0. Its last version is 1.4.5, for 1.10.163 only. [Release notes](docs/release/RELEASE_NOTES_1.4.md) |
| [`f4rhi-1.3`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.3) | **outdated, no more fixes.** Everything in it is in 1.4. [Release notes](docs/release/RELEASE_NOTES_1.3.md) |
| [`fallout-classic`](https://github.com/theSchizz92/Fallout4-RT/tree/fallout-classic) | Fallout 4 played like the first two Fallouts, on top of version 1.2. It gets fixes of its own |
| [`f4rhi-1.2`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.2) | **outdated, no more fixes.** No metal, and all our settings as rows in the game's own list. [Release notes](docs/release/RELEASE_NOTES_1.2.md) |
| [`f4rhi-1.0`](https://github.com/theSchizz92/Fallout4-RT/tree/f4rhi-1.0) | **outdated, no more fixes.** The first version, kept as it was |

Which one do you have? The first line of `f4rhi.log` in the game folder says it, and so does the top of the options window (F10).
No number there means older than 1.4.

# Fallout 4 on Direct3D 12 with ray tracing
[![Fallout 4: original vs ray traced, side by side](https://img.youtube.com/vi/oBPw-cGcO2I/maxresdefault.jpg)](https://youtu.be/oBPw-cGcO2I)


*Version 1.0 (left) and Version 1.3 with RT corrections, streaming improvements, and volumetrics (right), same walk, 4K. Click to watch.*

This tree is the [f4_decomp](https://github.com/momusdigital/f4_decomp) decompilation of Fallout 4 (at its commit
`00cee10bb6d00c76f442f3a86f49d6588ce77835`) with a new renderer back end. The game's Direct3D 11 calls are carried
out in Direct3D 12 by a module of our own (`f4rhi.dll`, source in `rhi\`), and on top of that:

- ray-traced sun shadows, lamp shadows, one bounce of indirect light and sun shafts (DXR 1.1 ray queries);
- metal drawn as metal, and ray-traced reflections on it; both are off by default;
- DLSS Super Resolution with Ray Reconstruction, or AMD FSR (with Ray Regeneration on a Radeon RX 9000) or Intel XeSS in its place;
  NVIDIA Reflex, HDR10 output;
- GGX highlights in the deferred lights;
- work against hitches: pooled video memory and acceleration structures, scene work off the main thread, a pipeline
  cache, shorter loads;
- fixes for running above 60 frames a second and under a render scale (timer, loading screens, Pip-Boy, pause menu,
  VATS, sun glare);
- our settings in a window of their own, opened from the game's Settings > Display or with F10.

### Fixed in 2.0.1

- **The options window opens at the main menu** of the newest game. In 2.0.0 the game closed there.
- **DLSS, FSR and XeSS work with every anti-aliasing setting of the game.** With anti-aliasing off or FXAA the picture was only stretched before.
- **FSR 4 on Windows 10**, with a Radeon card that can run it. New and not tested on Windows 10 by us.
- **No squares and dots on dark walls** with FSR, XeSS, or DLSS without Ray Reconstruction.

### New in 2.0.0

- **Runs in the newest Fallout 4 from Steam (1.11.240).** No downgrade.
- **Works with the newest script extender, F4SE 0.7.9**, and with F4SE 0.6.23 for 1.10.163. Ten F4SE plugins are tried. The mod "Upscaling" cannot run together with ours; a message says so.
- **Reflections and distance fog look the same in every DLSS, FSR and XeSS mode.** In 1.10.163, fog became brighter and puddles mirrored the wrong part of the sky at lower modes.
- **Heat above fires stays above the fire** with "Upscale before effects" on.
- **No speckles behind workbenches and the pause menu.**
- **HDR has a brightness slider**, in percent, and it works while you play.
- **The game starts when another graphics mod, such as ENB, has its own `d3d11.dll` in the game folder.** Before, Windows stopped with an error.

Every change with its figures, how sure we are of each, and what is not tested yet: [release notes](https://github.com/theSchizz92/Fallout4-RT/blob/f4rhi-2.0/docs/release/RELEASE_NOTES_2.0.md).

### New in 1.4.5

- **Much lower input latency.** From reading the mouse to drawing the frame: 13.4 ms before, 0.6 ms now. The gain is largest with frame generation. Always on, no setting needed.
- **DLSS mode, upscaler, Ray Reconstruction and frame generation change without a restart.**
- **A sharper image with DLSS, FSR and XeSS**: 45 % more fine detail standing still, for 0.07 ms a frame. Two new sliders, "Texture sharpness" and "Sharpening".
- **A faster light filter for Radeon and Intel cards**, and for GeForce without Ray Reconstruction: 45 % less time, and fewer bright dots in dark rooms. By StarMrGamer and us.
- **The crash at the character creator** with a changed face texture is fixed.
- **Distant trees and buildings cast sun shadows**, and you choose how far. The flashlight has a size slider and no longer lights the whole room.

Every change with its figures, and how sure we are of each fix: [release notes](docs/release/RELEASE_NOTES_1.4.md#new-in-145).

### New in 1.4.4

- **Metal weapons are no longer too white.** With "Metal surfaces" on, every gun reflected like bare steel. Now each weapon reflects as strongly as its own textures say.
- **The grass file has a button.** Options window (F10) > "Air and water" > "Grass file" > "Build". It takes about 10 minutes. After that "Grass distance" shows grass farther out.
- **More than 60 frames a second without changing a setting.** The original game holds itself to 60 or less, also on a 120 or 144 Hz display. The cause is confirmed, and this is a high-confidence fix. Reported by DS922 and Harze2k.
- **No jerk in the first-person view when you run through a sliding door.**
- **AMD's Ray Regeneration (Radeon RX 9000) without bright dots, and with steadier light.** A player with an RX 9070 XT confirms that the dots are gone.
- **A crash less.** The game sometimes asks for a texture in a way that ended in "device lost". Found and repaired by warny.
- **The setup opens again if Steam lists a library on a drive that no longer exists.** Found by corestudiosgames.

### New in 1.4.3

- **It works with the script extender (F4SE) and High FPS Physics Fix.** With that mod installed the renderer refused to start. Now both run together. Start the game with
  `f4se_loader.exe` as always.
- **The setup says what is wrong with the shader file.** When `Fallout4 - Shaders.ba2` comes from a newer version of the game it says so. The old message advised Steam's "Verify
  integrity of game files", which was wrong: that installs the newest version.
- If you don't use F4SE and your 1.4.2 runs, you don't need this version.

### New in 1.4.2

- **The setup works from every drive.** 1.4.1's setup stopped with "Shaders.ba2 is missing or damaged" when it was unpacked on another drive than Windows' temporary folder,
  on D: for example. Found by itsMarkH. If your 1.4.1 is installed and runs, you don't need this version.

### New in 1.4.1

- **A download with a setup.** Nobody has to build anything any more. The renderer now starts in the unchanged `Fallout4.exe`.
- **No stutter in new places.** The first start prepares about 88,000 shader combinations behind a bar. In our tests no frame had to wait for a shader after that.

### New in 1.4

- **AMD's Ray Regeneration** for Radeon RX 9000 cards: AMD's own denoiser cleans the ray-traced light, as Ray Reconstruction does on NVIDIA cards.
  Page "Performance", off at first. It is a first version, tested by one player so far.
- **Sun shafts no longer crash an AMD card.** If you turned them off with `F4RHI_GODRAYS=0`, delete that line.
- **Metal reflections work without an NVIDIA card**, with our own filter.
- **Calmer grass, fewer white spots and lighter shade** on every card without Ray Reconstruction.
- **Seven animation bugs of the original game repaired**: walking on the spot at a terminal, the reload that starts again and again, the T-pose after
  loading, the shaking view in a sprint, and three more.
- **Ray tracing is cheaper**: 1 to 11 % shorter frames on an RTX 5090. A new build of the executable also takes 0.1 to 0.25 ms off the processor's work.
- **Every version has a number**, in the first line of `f4rhi.log` and at the top of the options window.

Much of this is by [StarMrGamer](https://github.com/StarMrGamer), who sent pull requests 7, 8, 9, 10 and 13. Thanks also to the players who tested builds
on their Radeon cards and sent logs and videos.

### New in 1.3, and in 1.4 as well

- **Metal drawn as metal.** Bare steel, copper and brass reflect more strongly, in their own colour. Paint, rust and wood on
  the same object are told apart. This stays off until you switch it on.
- **Ray-traced reflections on metal**, without the speck pattern of an earlier attempt. Off until you switch it on.
- **A window for our settings**, with six pages and a few words beside every row: what each does and what it costs. You see the changes live in
  the game. There is a switch that brings the old list back.
- **Upscale before effects.** DLSS, FSR or XeSS can work on the scene's own light, before bloom, the tone map and depth of field are laid over it.
  The picture is steadier, skies are smoother and black is really black, so dark rooms look darker. Off until you switch it on: page
  "Performance", and you see the change at once. It costs 0.1 to 0.4 ms a frame (4K, RTX 5090).
- **HDR has a switch**: "HDR output" on the page "Picture". It is on, and does something only while HDR is on in Windows.
- A frame counter for the top left corner. It's off; the window's page "Performance" has the switch.

The release notes have the details: [2.0](https://github.com/theSchizz92/Fallout4-RT/blob/f4rhi-2.0/docs/release/RELEASE_NOTES_2.0.md), [1.4](docs/release/RELEASE_NOTES_1.4.md), with every row of the window, and [1.3](docs/release/RELEASE_NOTES_1.3.md).
Version 1.2 brought steadier frames, FSR and XeSS, the original's colours and sunbeams in ground fog: see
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

- **Is there a download?** Yes, since 1.4.1: see "Download and install" above. You can still build it yourself ("Build" below).
- **Does it work with the newest Fallout 4 from Steam?** Yes, since 2.0.0: version 1.11.240, without a downgrade. 1.10.163 works as well. Every other version is refused by the setup, which tells you the version it found and changes nothing.
- **Will it still run after the next update of the game?** Not by itself. Each version of the game has to be added by hand; until then the game starts without ray tracing and says so. Set Fallout 4 in Steam to "Only update this game when I launch it", and look here before you start it after an update.
- **Does it run on AMD or Intel cards?** On AMD, yes: [StarMrGamer](https://github.com/theSchizz92/Fallout4-RT/pull/4) runs version 1.2 on a
  Radeon RX 7800 XT under Linux (Proton) with FSR 4, and wrote the change that makes the ray tracing two to three times as fast there. With it
  they measured 12 to 16 ms a frame at 2560 x 1440, FSR Quality. It is in this version. Under Windows two players run it on a
  Radeon RX 9070 XT with FSR ([issue 14](https://github.com/theSchizz92/Fallout4-RT/issues/14),
  [issue 17](https://github.com/theSchizz92/Fallout4-RT/issues/17)). Intel cards: no report yet.
  What to set on a Radeon: Upscaler "AMD FSR". On an RX 9000 try Ray Regeneration "Without lamps". On a slower card set "Metal reflection rays" to
  "1 in 4" if you use metal reflections. Ray tracing needs DirectX Raytracing 1.1 (Radeon RX 6000 or newer, Intel Arc). Reports are welcome as an issue, with `f4rhi.log`;
  read the log first, it contains folder names.
- **Do mods work?** Ordinary ones (models, textures, plugins) load as before; only a few have been tried. The script extender (F4SE) works
  with the download: F4SE 0.7.9 in version 1.11.240, F4SE 0.6.23 in 1.10.163. Start the game with `f4se_loader.exe`. The mod "Upscaling" cannot run together with this one. With an executable you built yourself it is not expected to work, because that one is a different program.

## About this tree

[`docs/port/CHANGES.md`](docs/port/CHANGES.md) describes every change: what, how and why. The
[release notes](docs/release/RELEASE_NOTES_1.4.md) are the short form: how to install, every setting, known issues, how to
go back.

**This tree is source only.** There are no game files, no executables, no shader bytecode and no third-party SDK files in it. The
download on the releases page has our own module and the upscaler files of NVIDIA, AMD and Intel, with their licences, and nothing of the
game. If you build from this tree you need your own copy of the game, and you build your own executable from it. Read upstream's README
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

## What you need to build it yourself

To play, use the download at the top. Building your own executable works with 1.10.163 only; the module by itself (`f4rhi.dll`) is the same for both versions. Nothing in this list is in this tree; each is obtained from its owner under its own licence.

| What | Where from | Where it goes |
|---|---|---|
| **Fallout 4 for PC**, legally owned, and its **1.10.163 executable with plain code** | your own copy, as upstream's README describes. This repository does not supply the executable, any part of it, or any way to produce it. | the image is read by the build (`-Image`); it is never changed |
| **Windows 10 or 11, 64-bit**; a graphics card with DXR 1.1 for ray tracing; an NVIDIA RTX card for DLSS, Ray Reconstruction and Reflex. Minimum and recommended systems: [`docs/port/system_requirements.md`](docs/port/system_requirements.md) | | |
| **Visual Studio 2022** with the C++ x64 tools and a Windows SDK that has `dxc.exe` and `fxc.exe` | Microsoft | installed, on any drive: the scripts ask Windows where. If they do not find it, name the folder: `$env:F4_WINDOWS_SDK = 'E:\Windows Kits\10'` |
| **Python 3.10+**, **7-Zip**, **Git** | | on the path |
| **Visual C++ 2012 Update 5** (and 2010, 2008, 2005 for a few files) | Microsoft's own packages, unpacked by upstream's `tools\get_vs2012.py` and its siblings | anywhere; set `F4_MSVC_ROOT`, `F4_MSVC2010_ROOT`, `F4_MSVC2008_ROOT`, `F4_MSVC2005_ROOT` |
| **f4_decomp_exe** at commit `c0adbd16c1ca681fd4d9cc7bfd938c6441591c36` (builds the executable; a separate project under its own terms) | `git clone https://github.com/momusdigital/f4_decomp_exe f4_decomp_exe-main` in the root of this tree, then `git -C f4_decomp_exe-main checkout c0adbd16c1ca681fd4d9cc7bfd938c6441591c36` | `f4_decomp_exe-main\` (ignored by git here; its `decomp` submodule is not needed) |
| **NVIDIA DLSS SDK**: headers and the `nvsdk_ngx` library for the build; `nvngx_dlss.dll` and `nvngx_dlssd.dll` to run | NVIDIA (github.com/NVIDIA/DLSS), under the DLSS SDK licence | SDK folder: `rhi\build.ps1 -Dlss <folder>`; the two DLLs: beside `Fallout4.exe` |
| **FidelityFX SDK 2.4.0** (optional, for FSR and Ray Regeneration): headers for the build; `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll` and, for Ray Regeneration, `amd_fidelityfx_denoiser_dx12.dll` to run | AMD (github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), under its licence | SDK folder: `rhi\build.ps1 -Fsr <folder>\Kits\FidelityFX`; the DLLs (in `signedbin`; the build copies them to `rhi\out`): beside `Fallout4.exe` |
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
   game's own distance and nothing else changes). The button "Build" on the page "Air and water" of the options window makes it. From outside the game: close the game and run, once:

   ```powershell
   powershell -File devtools\build_grass.ps1 -Folder <your Fallout 4 folder>
   ```

   It opens the game in the background, visits the whole Commonwealth, writes `f4rhi_grass.bin` beside the executable
   and closes the game: about 10 minutes, several hundred MB at most. It loads no save and makes none. One file serves
   every distance in the menu; make it again only after installing a mod that changes grass or landscape. It is made
   from your game data: do not share it.

## Install what you built

For the download see the top of this page. The files below are the ones you made in "Build" or got from their owner; none of
them is in this repository. Keep a copy of the original `Fallout4.exe`, then copy into your Fallout 4 folder:

| File | Where you have it from |
|---|---|
| `Fallout4.exe` | **not supplied: you build it yourself, from your own copy of the game** (build step 2). It is your `f4_decomp_exe-main\.local\Fallout4_custom.exe`, renamed. It contains the game's code: never pass it on, and do not take one from anybody else |
| `f4rhi.dll` | you build it (build step 1): `rhi\out\` |
| `nvngx_dlss.dll`, `nvngx_dlssd.dll` | the DLSS SDK (NVIDIA cards) |
| `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll` | the FidelityFX SDK, for FSR (any card) |
| `amd_fidelityfx_denoiser_dx12.dll` | the FidelityFX SDK, for Ray Regeneration (Radeon RX 9000) |
| `libxess.dll` | the XeSS SDK, for XeSS (any card with shader model 6.4) |
| `f4rhi_shaders.bin` | build step 3, if you made it |
| `f4rhi_grass.bin` | build step 4 writes it there |

To go back: put the original `Fallout4.exe` back and delete `f4rhi.dll`. If you already play 1.3 or 1.2, only `f4rhi.dll` has to be
built again; a new executable is a little faster. See "Install" in the [release notes](docs/release/RELEASE_NOTES_1.4.md), which also say what to do coming from 1.0.

## Run and settings

Start the game as usual (the launcher or `Fallout4.exe`). Nothing has to be set: the module starts in its play
configuration (native Direct3D 12, ray-traced shadows and lights, DLSS quality with Ray Reconstruction, HDR where the
display has it on, Reflex). Metal and its reflections are off; the options window has them on its page "Reflections".

- **Settings > Display** in the game has three rows of ours below the game's own: "DLSS quality", "DLSS frame generation" and
  "Ray tracing options". The third one reads "Open": change it to either side and our window opens. During play **F10** opens it too.
- **The options window** stands on the left, so that you see the game on the right. The pause menu goes away and the world stands
  still while the window is open, and most changes show at once. It has six pages: Ray tracing, Reflections, Lamps, Air and
  water, Performance, Picture. It is made for mouse, arrow keys and controller. Esc, F10 or B closes it.
- If the window does not work for you, start the game from a text file named `start.bat` in the game's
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
- The setup makes a list of the shader combinations your game and mods can ask for, and the first start prepares them. If you built it yourself, make
  the list once: `python -I devtools\pso_scan.py auto "<game>\Data" "<game>\f4rhi_pso_plan.bin"`. Without it the first run stutters where something is
  seen for the first time. What was prepared is kept in `f4rhi_pipelines.bin*` beside the executable, about 0.8 GB with the list.
- Set the game itself to borderless at your display's resolution.

## When something is wrong

`f4rhi.log` beside `f4rhi.dll` is written anew at every start. Its first line says which version it is, the next ones which mode, adapter
and options are in effect, and every fallback says why in a sentence:

| Machine | What happens |
|---|---|
| No Direct3D 12 | one message box (shown once), then the original Direct3D 11 renderer; `native mode failed` in the log |
| Direct3D 12 without DXR 1.1 | the game's own shadows and lights; the log says the ray view could not be made |
| No DLSS (not an NVIDIA card, or the DLL missing) | XeSS on an Intel card, FSR on any other, if its file is there; otherwise full resolution with the game's own anti-aliasing; `upscaler: ...`, `DLSS: ...` |
| No Ray Reconstruction DLL | DLSS Super Resolution with our own denoisers |
| No row "Ray Regeneration" on a Radeon RX 9000 | the line `denoisers for this card` says what is missing |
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
- `rhi\hooks\` is from [Afterglow](https://github.com/local-ai-demon/afterglow) by local-ai-demon, who turned this project's changes to the game's source into
  changes of the running game (MIT). Afterglow was also first to run on the newest version of the game, and its work for 1.11.240 (the table of addresses, the
  places of the hooks, the layout of the lighting constants) is the base of this project's. The idea of a setup program came from [jakeypiez](https://github.com/jakeypiez).
- In the download: NVIDIA's DLSS files, AMD's FidelityFX files, Intel's XeSS file, Python and Microsoft's shader compiler, each under its owner's licence
  (`LICENCES.txt` in the zip file). (C) NVIDIA Corporation; (C) Advanced Micro Devices, Inc.; (C) Intel Corporation. NVIDIA, GeForce RTX and NVIDIA DLSS are trademarks of NVIDIA Corporation.
- The SDKs of NVIDIA, AMD and Intel, Microsoft's compilers and SDKs, f4_decomp_exe: not in this tree; theirs.

Fallout, Fallout 4, Bethesda and ZeniMax are trademarks of ZeniMax Media Inc. This project is not affiliated with or
endorsed by them. Takedown requests for the decompiled source go to upstream's contact in `README_f4_decomp.md`; for
what this project added, open an issue on the repository this tree is published in.
