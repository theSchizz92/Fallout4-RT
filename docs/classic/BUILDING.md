# Building Fallout Classic

This branch is version 1.2 of the renderer plus the classic mode. What you need and how to build in general is in the
[README of the repository](../../README.md); this page says what is different here. Everything below was built and run on one
machine only (Windows 11, an NVIDIA RTX 5090).

You make four files. Two of them hold parts of the game: **never share the executable or the shader packages.**

| File | From | Beside `Fallout4.exe` as |
|---|---|---|
| the module | step 1, `rhi\out\f4rhi.dll` | `f4rhi.dll` |
| the executable | step 2 | `Fallout4.exe` (keep a copy of the original) |
| the classic shader package | step 3, `f4rhi_shaders_classic.bin` | `f4rhi_shaders.bin` |
| the renderer's shader package | step 3, `f4rhi_shaders.bin` | not needed for Classic; keep it for going back |

Use a second copy of the game folder if you can: then the normal game stays as it is. The DLLs of DLSS, FSR and XeSS go
beside `Fallout4.exe` as the README of the repository says.

## 1. The module

From the root of the repository, on this branch:

    powershell -ExecutionPolicy Bypass -File rhi\build.ps1 -Dlss "<DLSS SDK folder>" -Nvapi "<NvAPI folder>"

The renderer's module does not have the classic mode: it has to be built from this branch.

## 2. The executable

The same as the renderer's. This branch changes no file of `src`, `include` or `build` against version 1.2, so an executable you
have built for version 1.2 serves. Otherwise build it as the README of the repository says.

## 3. The shader packages

The classic mode opens houses by a test at the start of the game's own pixel shaders. For that they are rebuilt from your copy
of the game (1.10.163):

    powershell -ExecutionPolicy Bypass -File devtools\shaders\build_package.ps1 -Game "<your Fallout 4 folder>" -Work "<a new folder outside the repository>" -Classic

- Needs: Python 3.10 or newer, and the Windows SDK with `fxc.exe`, `dxc.exe` and `dxil.dll`; more in
  [devtools/shaders/README.md](../../devtools/shaders/README.md). No graphics card, no download.
- Time: about two minutes (measured: 1.7 minutes with `-Jobs 4` at idle priority on a processor with 16 threads).
- Size: `f4rhi_shaders.bin` 17.7 MB, `f4rhi_shaders_classic.bin` 55.6 MB; the work folder about 800 MB, which can be deleted
  afterwards.
- What comes out: 2,500 shaders. They are the 2,013 of the renderer's package, 1,048 of them with the test, and 487 more versions
  of some (192 with solid tops, 295 with lit parts for the aimed shot).
- With dxc 1.9.2602.17 (SDK 10.0.26100) the check at the end says `content 883dbb0730d7526e`, and that is the package the classic mode
  was tested with. Another dxc may give other bytes; that has not been tried.

Copy `f4rhi_shaders_classic.bin` beside `Fallout4.exe` and **name it `f4rhi_shaders.bin`**: the module looks for that name only. (Or
leave it anywhere and set the environment variable `F4RHI_DXIL_PACKAGE` to its full path.)

Make the package again when `devtools\shaders\cut.py`, `rhi\classic\cut.hlsli`, `rhi\classic\tint.hlsli` or `rhi\fwd` have changed, in a new
work folder.

## 4. Switch it on

In the game: Settings > Display > "Classic view". It takes effect at once, both ways, and is remembered in `f4rhi.ini`. Or start the
game with the environment variable `F4RHI_CLASSIC=1`, for example from a batch file beside `Fallout4.exe`:

    @echo off
    cd /d "%~dp0"
    set F4RHI_CLASSIC=1
    start "" Fallout4.exe

How to play: [PLAYING.md](PLAYING.md).

`f4rhi.log` beside the module says whether everything is in place:

| Line | Means |
|---|---|
| `native: shader package <path>: 2500 entries, ...` | the classic package is in use |
| the same with `2013 entries` | that is the renderer's package: the camera works, but nothing is cut away |
| `cut: this shader package has nothing that can be cut open ...` | the wrong package, or a graphics card without DXR 1.1 |
| `classic: on` | the mode is on |

The first start with another package compiles pipelines anew and stutters for it.

## 5. Go back

- To the normal view: the row "Classic view" off. The package and the module can stay.
- To the renderer without Classic: its own `f4rhi.dll` and its own `f4rhi_shaders.bin` (the one with 2,013 shaders) back in place. Change
  both together: the renderer's module refuses the classic package, says so in the log, and draws with the game's own shaders.
- To the original game: the original `Fallout4.exe` back, `f4rhi.dll` deleted.
