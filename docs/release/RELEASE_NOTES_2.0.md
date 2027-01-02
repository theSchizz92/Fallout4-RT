# f4rhi 2.0: release notes

2.0.1 and 2.0.0: January 2027. What the project is and how to build it: [`README.md`](../../README.md). The notes before this one: [1.4](RELEASE_NOTES_1.4.md), with every row of the
options window. [`CHANGES.md`](../port/CHANGES.md) describes every change in detail.

**You don't have to downgrade Fallout 4 any more.** 2.0.0 runs in version 1.11.240, as Steam installs it today. It runs in version 1.10.163 as well, with the same download. It has
everything 1.4.5 has.

It was played and measured on one PC (RTX 5090, Ryzen 7 9800X3D, Windows 11). If something is wrong on yours, please open an
[issue](https://github.com/theSchizz92/Fallout4-RT/issues) and attach `f4rhi.log`.

## 2.0.1: fixes

Everybody who has 2.0.0 should update. Run `Install.cmd` again over the old version; settings and saves stay.

| Issue | Result | Applies to | Confidence |
|---|---|---|---|
| The game closed when the options window was opened at the main menu ([issue 48](https://github.com/theSchizz92/Fallout4-RT/issues/48)) | It opens | 1.11.240 | **High.** Happened every time before, gone in every test since |
| DLSS, FSR and XeSS did nothing when anti-aliasing was off or FXAA in the game's settings: the picture was drawn small and only stretched ([issue 49](https://github.com/theSchizz92/Fallout4-RT/issues/49)) | The chosen upscaler runs whatever the game's setting says. The setting itself is not changed | Both | **High.** Reproduced and fixed, in both versions |
| FSR 4 was not offered on Windows 10, only FSR 3.1 (issue 49) | On Windows 10 the setup adds the newer Direct3D 12 runtime from Microsoft that FSR 4 needs. It is used with AMD cards only; deleting the folder `D3D12` in the game folder switches it off. The first start after the update prepares the shaders again | Both, Windows 10 with an AMD card | **Medium.** The new part works on our PC, but that is Windows 11. Please tell us if FSR 4 runs on yours |
| Squares and dots on dark walls with FSR or XeSS, or DLSS without Ray Reconstruction ([issue 37](https://github.com/theSchizz92/Fallout4-RT/issues/37)) | Gone. The noise left in the indirect light is 17 to 31 % lower. 0.06 ms a frame more at 3840 x 2160 (RTX 5090, full resolution) | Both | **High.** Reproduced and fixed at the same place |
| Black speckles over the whole picture with "Sharpening" on, under Linux ([issue 46](https://github.com/theSchizz92/Fallout4-RT/issues/46)) | The shaders come ready-made now, so Proton no longer compiles them itself. Nothing changes on Windows | Both | **Medium.** Not tested on Linux |
| A game that stops showing new pictures left no trace in `f4rhi.log` ([issue 47](https://github.com/theSchizz92/Fallout4-RT/issues/47)) | After 10 seconds the log says what the game was waiting for. This does not cure the stop; it lets us find the cause | Both | The report itself: **high** |

## New in 2.0

| Change | Result | Confidence |
|---|---|---|
| Runs in Fallout 4 1.11.240 | Saves, interiors, workbench, pause menu, Pip-Boy, the three story add-ons and the high-resolution texture pack load and look like 1.10.163 | **High on our PC.** Nine places compared side by side, and played. Not tried on other PCs yet |
| The setup knows both versions | It makes the shaders for the version it finds, and refuses every other one before it changes anything | **High.** Installed and removed in both versions |
| A word when Steam has updated the game | The game says that the setup has to run again | **High** |
| Works with F4SE 0.7.9 (1.11.240) and 0.6.23 (1.10.163) | Ten plugins tried, listed [below](#script-extender-plugins) | **High for the listed plugins** |
| The grass file for "Grass distance" | The button "Build" works in 1.11.240. A file made in 1.10.163 goes on working | **High.** Whole map built in 1.11.240: 4,550 areas, 217 MB, about 10 minutes. About 0.1 ms a frame with "Farthest" in Sanctuary |

### Speed

| 3840 x 2160, DLSS Quality, Ray Reconstruction, no frame generation, RTX 5090 | 1.10.163 | 1.11.240 |
|---|---|---|
| Average of nine places | 8.46 ms (118 fps) | 8.59 ms (116 fps) |

The newest version of the game is about 1.5 % slower with our renderer.

## Fixes since 1.4.5

| Issue | Result | Applies to | Confidence |
|---|---|---|---|
| Distance fog and reflections changed with the DLSS, FSR or XeSS mode. The original shaders read the wrong direction below full resolution | The same in every mode. Brightness of a distant pillar in fog, 0 to 255: 57 at full resolution, 76 at Balanced and 81 at Performance before; now 57 in all three. No change in frame time | 1.10.163 (1.11.240 has it right) | **High.** Cause found, measured, compared with the original shaders |
| Heat above fires lay up and to the left of the fire with "Upscale before effects" on. Cloaked characters use the same layer | In its place. 0.06 ms a frame, only while something shimmers | Both | **High for fires**, seen in both versions. Cloaked characters were not looked at |
| Speckled, stair-stepped world behind workbenches and the pause menu | The upscaler and the light filter go on working there. A workbench costs 7.1 instead of 6.4 ms a frame | Both | **High.** Weapons workbench and pause menu seen. The other benches were not |
| The interface was part of the picture that frame generation works from | Frame generation now gets the picture without the interface, which it needs to keep text and crosshair clean in the generated frames | Both | **Medium.** The data is right; generated frames cannot be captured |
| The game stood still while it loaded a save with torn-off limbs near the player | Loads | Seen in 1.11.240 only | **High.** Cause found, and covered by a test of its own |
| The game did not start, with "entry point D3D11On12CreateDevice not found", when another graphics mod (ENB, for example) has its own `d3d11.dll` in the game folder ([issue 40](https://github.com/theSchizz92/Fallout4-RT/issues/40)) | It starts. The other mod has no effect then, because the picture no longer comes from Direct3D 11. `f4rhi.log` names the file | Both | **High for this cause.** Reproduced and fixed with a stand-in file; not tried with ENB itself |
| No message when Windows could not load our file: the game ran without ray tracing, F10 did nothing and there was no log | A message says so | Both | **High** |
| With "Grass distance" on, the game saved our larger fade distance in the player's own `Fallout4Prefs.ini` (`fGrassStartFadeDistance`) | The setting is left alone. A file that has our number in it gets 7000 back, the game's value at its highest quality, the next time the game saves its settings | Both | **High.** Checked in the saved file |
| "Shaders.ba2 is missing or damaged" when the chosen folder held only a part of the game | The setup says that the folder is not complete | Both | **High** |

## New option

**HDR brightness (%)**, options window (F10), page "Picture": 50 to 250, 100 at first. It makes the picture and the menus brighter or darker while you play. The brightest highlights stay within
what the display can show. No cost. It needs HDR.

## Script extender plugins

Tried in 1.11.240 with F4SE 0.7.9: High FPS Physics Fix 0.8.23, Addictol, Mod Configuration Menu, Bullet Counted Reload, Classic Holstered Weapons, Crafting Highlight Fix, Sprint
Stuttering Fix, Sprint Speed Controller, Motion Vector Fixes, True First Person.

- **"Upscaling" (`Upscaling.dll`) cannot run together with this renderer**: both change the resolution the game is drawn at. A message says so and the game starts without ray tracing.
  DLSS, FSR and XeSS are built in here, so the mod is not needed.
- "AAA Frame Generation" does no harm and has no effect. Frame generation is built in (F10, page "Performance").
- Not tried: Buffout 4, LooksMenu, and starting the game through Mod Organizer 2.

## Install

1. Download `Fallout4-RT-2.0.1.zip` from the [releases page](https://github.com/theSchizz92/Fallout4-RT/releases/tag/v2.0.1) and unpack it.
2. Close Fallout 4 and double-click `Install.cmd`.
3. Check the game folder and click "Install". It takes one to two minutes.
4. Start the game like usual. The first start shows a bar for up to a minute. **F10** opens the options.

- **Coming from 1.4.5 or older:** the same steps. Your settings stay.
- **Coming from a downgraded game:** let Steam install the newest version, then run the setup. F4SE and its plugins have to be the ones for 1.11.240.
- **Steam has updated your game:** run the setup again.
- **A mod list with its own copy of the game** (many Wabbajack lists): choose the folder of that copy, not the one in Steam.
- **Back to 1.4.5** (1.10.163 only): run the setup of 1.4.5 and click "Install".

## Known issues

- **Not tested by us:** a Radeon or Intel card in 1.11.240. Their settings (FSR, our own light filter, no Reflex) were run on an RTX 5090.
- **Not tested by us:** the version of the game from other shops than Steam.
- **Fallout Classic** stays on 1.10.163.
- If you build your own executable from this source, that still needs 1.10.163. The module `f4rhi.dll` is the same for both versions.
- Everything under "Known issues" in the [notes of 1.4](RELEASE_NOTES_1.4.md#known-issues) still applies.

## Versions

| Version | Date | What |
|---|---|---|
| 2.0.1 | January 2027 | Options window at the main menu, upscalers with any anti-aliasing setting, FSR 4 on Windows 10, clean dark walls without Ray Reconstruction |
| 2.0.0 | January 2027 | Runs in Fallout 4 1.11.240 and 1.10.163; fog, reflections and heat in their place in every upscaler mode; HDR brightness |
| 1.4.5 | 1 January 2027 | See the [notes of 1.4](RELEASE_NOTES_1.4.md) |
