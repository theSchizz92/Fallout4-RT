# f4rhi 1.4: release notes

30 December 2026. For what the project is and how to build it, see [`README.md`](../../README.md). The notes of the versions before:
[1.3](RELEASE_NOTES_1.3.md), [1.2](RELEASE_NOTES_1.2.md), [1.0](RELEASE_NOTES_1.0.md). [`CHANGES.md`](../port/CHANGES.md) describes every
change in detail (section 1.6: what 1.4 added).

**Since 1.4.1 there is a download with a setup**, on the [releases page](https://github.com/theSchizz92/Fallout4-RT/releases). This tree itself is source
only, like the versions before: no game file, no executable, no third-party SDK file.

In short: 1.4 is the first version made for AMD cards as well. It adds AMD's Ray Regeneration, repairs the crash with sun shafts, repairs seven
animation bugs of the original game, and takes in four of StarMrGamer's pull requests. Everything 1.3 brought is in it; the list is [below](#what-13-brought).

## New in 1.4.3

### It works with the script extender (F4SE) and High FPS Physics Fix

- Started through F4SE with the mod High FPS Physics Fix installed, the renderer refused to start and `f4rhi.log` said "PresentBarrier was changed by something else". The mod
  changes two of the places in the game that the renderer needs. The renderer now starts, and leaves the game's timing to the mod. Thanks to Vo-cat for the log
  ([issue 21](https://github.com/theSchizz92/Fallout4-RT/issues/21)).
- **You don't need that mod for the right game speed.** Without it our own correction does that, as before. The mod corrects a few more things above 60 frames a second, such
  as the speed of the wind and of lock picking.
- Tested with the unchanged game at 3840 x 2160: F4SE 0.6.23 alone, with High FPS Physics Fix 0.8.23, and with that and Addictol 1.6.0. The game ran at the right speed, and
  the frame times were the same as without F4SE.
- Not tried: a start through Mod Organizer 2, Mod Configuration Menu, LooksMenu and Buffout 4.
- Start the game with `f4se_loader.exe`, as always with F4SE. The setup and its steps are the same.

### The setup says what is wrong with the shader file

- `Data\Fallout4 - Shaders.ba2` has to be the one of 1.10.163: **12,795,022 bytes**. Some downgrade tools leave the file of the newer game there (12,845,022 bytes in 1.11.240).
  The setup cannot use that one: it has other shaders. Its message now says so. Found with Vo-cat's help.
- The old message said "missing or damaged" and advised Steam's "Verify integrity of game files". **That advice was wrong**: Steam then installs the newest version of the game.
  If you followed it, get 1.10.163 again with the guide in the README.

Nothing else changed. If you don't use F4SE and your 1.4.2 runs, you don't need this version.

## New in 1.4.2

### The setup works from every drive

With 1.4.1 unpacked on drive D:, the setup stopped and said "Shaders.ba2 is missing or damaged". The file was fine: two of our scripts could not handle a setup folder
and a temporary folder on different drives. Repaired, and tested with the setup, the game and the temporary folder on different drives. Thanks to itsMarkH for the report
with the log ([issue 20](https://github.com/theSchizz92/Fallout4-RT/issues/20)); shiwng sent the same repair in pull request 23. If a shader step fails for another
reason, the setup now names its log instead of the game's file.

Nothing else changed. If your 1.4.1 is installed and runs, you don't need this version.

## New in 1.4.1

### A download with a setup

- You unpack a zip file, double-click `Install.cmd` and click "Install". It takes one to two minutes. "Remove" takes everything out again.
- It works with **version 1.10.163** of the game and no other. It looks for the game by itself (Steam, GOG, the old disc version) and says which version it
  found.
- **Your `Fallout4.exe` is not changed.** The renderer changes the running game in memory, at 109 places. That part comes from
  [Afterglow](https://github.com/local-ai-demon/afterglow) by local-ai-demon. The idea of a setup came from [jakeypiez](https://github.com/jakeypiez).
- The shaders are made on your PC, from your own copy of the game. Nothing is downloaded, and nothing of the game is in the zip file.
- Left out against an executable you build yourself: StarMrGamer's pull request 7, 0.1 to 0.25 ms a frame. "Grass distance" needs one more file
  (`devtools\build_grass.ps1`, as before).

### No stutter in new places

- A shader combination that a card has never seen has to be compiled, 15 to 60 ms each. Until now that happened in the middle of play, whenever something
  was seen for the first time.
- The setup now lists every combination your game and your mods can ask for, about 88,000. The first start prepares them behind a bar: 10 seconds on a Ryzen 7
  9800X3D with an RTX 5090. A Radeon takes longer. After 60 seconds the game starts in any case and the rest is done in the background.
- Later starts show the bar for less than a second. A new graphics driver makes the game prepare them once more. After adding many mods, click "Install" again.
- It takes about 0.8 GB in the game folder.
- `f4rhi.log` is now written in the background. Up to 1.8 ms went into single frames for it, every five seconds.

### Not tried yet

The download was tested on one PC: Windows 11, RTX 5090. Not tried: a Radeon or an Intel Arc in the game (the shaders were built with AMD's driver, but nothing was
played), the script extender (F4SE; it works since 1.4.3), and a copy of 1.10.163 that Steam itself keeps. Reports are welcome as an issue, with `f4rhi.log`.

## New in 1.4

### AMD's Ray Regeneration (Radeon RX 9000)

- Ray tracing gives a noisy picture that has to be cleaned. NVIDIA's cards have Ray Reconstruction for that. Now a Radeon RX 9000 can use
  **AMD's Ray Regeneration**. It cleans the sun shadows, the bounced light and, if you want, the lamps.
- The row "Ray Regeneration" on the page "Performance" has three choices: Off, Without lamps, All. It changes at once. It is **off at first**.
- "Without lamps" costs little at 2560 x 1440 and more at 3840 x 2160 (see "Measured"). "All" costs more still, and lamp light may pulse with it.
- This is a first version. A player with an RX 9070 XT tested six builds of it: metal looks much better than in the first one, and the ground no longer
  pulses. In the sixth, thin edges in front of the sky were dark with bright dots crawling along them. That is repaired in 1.4 and tested in the
  game with a stand-in for AMD's file that leaves such edges raw. **It has not been seen on a Radeon yet.** We have no such card ourselves. Work on it goes on in 1.4.x.
- What to expect: less grain in the bounced light, and slightly softer edges on the sun's shadows. If you like Off better, stay with it.
- Metal and grass are left to our own filter, because AMD's leaves blotches on metal and grain in grass.
- The first version, for the reflections, came from StarMrGamer ([pull request 9](https://github.com/theSchizz92/Fallout4-RT/pull/9)).
  How it works, and what to do if something looks wrong: [`fsr_rayregen.md`](../port/fsr_rayregen.md).

### Better on AMD cards, and on every card without Ray Reconstruction

- **Sun shafts no longer crash an AMD card** ([issue 14](https://github.com/theSchizz92/Fallout4-RT/issues/14),
  [issue 17](https://github.com/theSchizz92/Fallout4-RT/issues/17)). A Radeon RX 9070 XT stopped responding while a save was loading. The cause: in the first
  frames after loading, nothing is in the ray tracing scene yet, and we traced rays all the same, into a scene that did not exist. Now nothing is
  traced until there is something to trace. Two players with an RX 9070 XT confirm it. **If you turned the shafts off with `F4RHI_GODRAYS=0`, delete that line.**
- **Metal reflections no longer need an NVIDIA card.** Every pixel of metal gets its own ray, and our own filter cleans it. In 1.3 they
  speckled without Ray Reconstruction. On a slower card set "Metal reflection rays" to "1 in 4": on an RX 7800 XT it took a third of the time
  (2.5 ms against 7.5 ms in a hall at ArcJet) with the same flicker, measured by StarMrGamer
  ([pull request 15](https://github.com/theSchizz92/Fallout4-RT/pull/15)).
- **Grass and leaves are calmer.** Our filter did next to nothing there, so the raw rays glittered.
- **Fewer white spots in the bounced light.** Now and then one ray meets something very bright, and a white spot glittered in the shade. Such a ray's light is
  now shared out among the pixels around it, and none of it is lost. In our test scene the picture is closer to the exact one: 28 % less error after 8
  frames. The idea is from StarMrGamer ([pull request 13](https://github.com/theSchizz92/Fallout4-RT/pull/13)). About 0.03 ms on an RTX 5090. The
  environment variable `F4RHI_GI_SPOTS=0` turns it off.
- **Shade is no longer too dark.** Our filter lost light: about a seventh on open ground, up to half under trees.
- **The options window shows only what your card can use.** Ray Reconstruction has a row on cards that run it, Ray Regeneration on cards that
  run that one. If only a file or the driver is missing, the row stays and says so.

With Ray Reconstruction on, none of these change the picture.

### For every card

- **Ray tracing is cheaper:** 1 to 11 % shorter frames on an RTX 5090, the same picture. "Measured" has the figures.
- **Less waiting on the processor**, by StarMrGamer ([pull request 7](https://github.com/theSchizz92/Fallout4-RT/pull/7)). The game asked for Alt+Tab and
  for new controllers in every frame, waited for memory at each object it looked up, and tested moving objects only after all other shadow work. It no
  longer does. 0.1 to 0.25 ms a frame less on a Ryzen 7 9800X3D. **This one needs a new build of `Fallout4.exe`.** A controller you plug in while playing
  is noticed within a second.
- **Shorter frames in busy places**, by StarMrGamer ([pull request 10](https://github.com/theSchizz92/Fallout4-RT/pull/10)). Before each draw call our module
  changes a few of the game's numbers. It did that in the graphics card's memory, where reading is slow. Now it does it in ordinary memory and copies the
  result over once. Downtown, on a Ryzen 7 9800X3D with an RTX 5090, a frame takes about 0.3 ms less (7.1 to 6.8 ms in one place, 6.9 to 6.6 ms in
  another; faster in 13 of 14 pairs). StarMrGamer measured 0.45 ms with an RX 7800 XT.
- **Build and test on Linux**, by StarMrGamer ([pull request 8](https://github.com/theSchizz92/Fallout4-RT/pull/8)): scripts in `devtools/linux`. We have read them
  and have not run them.
- **Every version has a number now.** It stands in the first line of `f4rhi.log` and at the top of the options window.
- **The Reflections choice "On" is gone.** It sent one ray for four pixels to everything with some shine, also to surfaces that are meant to be matte, and
  the result was noisy. "Metal" is the one to use, and it takes the place of "On" where that was set. It needs "Metal surfaces".
- Sheet metal such as the bus stops is now recognised as metal by the filters. It looks as before.

### Animation bugs of the original game, repaired

These are the bugs of [issue 3](https://github.com/theSchizz92/Fallout4-RT/issues/3). All repairs are on. Together they cost about 0.001 ms a frame. Each one has a
switch: `F4RHI_RELOADFIX=0` in `f4rhi.ini`, for example, brings the old behaviour back.

| Bug | What happens now | Switch |
|---|---|---|
| Walking on the spot at a terminal or power armor, above 60 frames a second | After about a second the game notices and carries on | `F4RHI_STUCKFIX` |
| Third person: character keeps walking sideways or diagonally after aiming | character walks forward within half a second | `F4RHI_WALKFIX` |
| Third person: the reload starts again and again while he sneaks in short steps | The reload finishes | `F4RHI_RELOADFIX` |
| The view shakes in a first-person sprint over uneven ground | Smooth | `F4RHI_SPRINTCAM` |
| T-pose after a place has loaded | The animation starts as soon as its file is there | `F4RHI_TPOSEFIX` |
| Falling does not end after the landing | character lands after about a second | `F4RHI_LANDFIX` |
| Two kinds of grenade in the hand at once | One is taken off after a second | `F4RHI_TWICEFIX` |

The first four were seen in the game with and without the repair. The last three did not happen by themselves on our PC, so they were tested by forcing
the bug. No player has tested the seven yet. If one of them still happens to you, please write in issue 3.

## What 1.3 brought

All of it is in 1.4. The [notes of 1.3](RELEASE_NOTES_1.3.md) say more about each.

- **Metal looks like metal** (row "Metal surfaces", off at first). Bare steel, copper and brass reflect more strongly and in their own colour. Paint, rust and
  wood on the same object are told apart.
- **Ray-traced reflections on metal** (row "Reflections", choice "Metal", off at first), with a ray for every pixel.
- **A window for our settings**, on the left with the game visible beside it: F10, or Settings > Display. Every row says what it does and what it costs.
- **Upscale before effects** (off at first): a steadier picture, smoother skies, darker dark rooms.
- **A switch for HDR**, "HDR output" on the page "Picture".
- **A frame counter** in the top left corner (off at first).
- **Ray tracing on AMD cards two to three times as fast**, by StarMrGamer ([pull request 4](https://github.com/theSchizz92/Fallout4-RT/pull/4)).
- **The black patch over the Pip-Boy's screen** is gone ([issue 5](https://github.com/theSchizz92/Fallout4-RT/issues/5)).
- **The build finds the Windows SDK on any drive** ([issue 6](https://github.com/theSchizz92/Fallout4-RT/issues/6)).

## Measured

**Ray Regeneration on a Radeon RX 9070 XT**, from a player's log. The same walk past Faneuil Hall by day, 2560 x 1440, FSR Quality, metal and its reflections
on, sun shafts off. The time of all our passes on the card:

| Ray Regeneration | Middle value | Range |
|---|---|---|
| Off | 6.3 ms | 4.4 to 6.9 ms |
| Without lamps | 6.5 ms | 5.8 to 7.4 ms |

At 3840 x 2160, FSR Quality, in the same player's recording of the same walk: 51 to 56 frames a second with Off, 40 to 42 without lamps. That is
about 5 ms a frame, more than the figures above lead one to expect. We do not know why yet.

"All" was measured only in the first test build: 5.3 to 7.5 ms, against 4.6 to 5.8 ms with Off (different places mixed).

**Sun shafts on a Radeon RX 9070 XT**, from another player: the trace takes 0.12 to 0.16 ms a frame outdoors, at the same resolution.

**Cheaper ray tracing.** The top level of the ray scene is now built for fast tracing instead of for a fast build. RTX 5090, 3840 x 2160, SDR, DLSS Quality with Ray
Reconstruction, metal and its reflections on, both ways in turns within one launch:

| Place | Frame before | Frame now |
|---|---|---|
| Faneuil Hall | 8.93 ms | 8.81 ms |
| Diamond City, outside | 9.91 ms | 9.45 ms |
| Goodneighbor, outside | 8.77 ms | 8.41 ms |
| Mass Fusion, the lobby | 11.57 ms | 10.35 ms |

Not measured on AMD or Intel cards. `F4RHI_TLASTRACE=0` as an environment variable brings the old way back.

What metal reflections cost, and the frame times of the walk through Boston, are in the [notes of 1.3](RELEASE_NOTES_1.3.md#measured) and the README.

## Install

With the download: unpack it, double-click `Install.cmd`, click "Install". The README has the steps. If you used an executable of your own, put the original
`Fallout4.exe` back first. Your `f4rhi.ini` stays.

If you build it yourself: as the README says under "Build" and "Install what you built". The rest of this chapter is for that.

### Coming from 1.3

1. Build `f4rhi.dll` again and copy it over the old one. The shader package, the grass file and your `f4rhi.ini` stay.
2. Build `Fallout4.exe` again too if you want the "Less waiting on the processor" part. Everything else works with the executable you have.
3. The first line of `f4rhi.log` then says 1.4.3.
4. For a first run without stutter make the list of shader combinations once: `python -I devtools\pso_scan.py auto "<game>\Data" "<game>\f4rhi_pso_plan.bin"`.

### Coming from 1.2

The same. What is new starts at its default: metal, its reflections, Upscale before effects, Ray Regeneration and the frame counter are off.
The first run can stutter where something new is drawn for the first time.

### Coming from 1.0

Build both parts again, `f4rhi.dll` and `Fallout4.exe`, and read "Coming from 1.0" in the [notes of 1.2](RELEASE_NOTES_1.2.md):
an old `f4rhi.ini` keeps the look of 1.0.

### Switching metal on

On the page "Reflections" of the options window set "Metal surfaces" to On and "Reflections" to Metal, then start the game again.
Without the window, the same two settings are lines in `f4rhi.ini`, a text file beside `f4rhi.dll` (make it if there is none):

```
F4RHI_METAL=1
F4RHI_RTREFLECT=metal
```

### Switching Ray Regeneration on

You need a Radeon RX 9000 card. With the download, begin at step 3. If you build it yourself you also need AMD's FidelityFX SDK 2.4.0.

1. Build the module with the SDK: `rhi\build.ps1 -Fsr <SDK>\Kits\FidelityFX`, with your other folders as before.
2. Copy three more files from `rhi\out` to the game folder: `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll`,
   `amd_fidelityfx_denoiser_dx12.dll`.
3. In the game press F10. On the page "Performance" set Upscaler to AMD FSR and start the game again.
4. On the same page set Ray Regeneration to Without lamps. It changes at once.

If the row is missing, look for the line `denoisers for this card` in `f4rhi.log`: it says why.

## The options window

**Opening.** Settings > Display has three rows of ours below the game's own: "DLSS quality (restart)", "DLSS frame generation (restart)" and "Ray
tracing options". The third always reads "Open": change it to either side, as you would change any other choice there, and the window opens.
(The game's list has no buttons.) During play F10 opens the window too.

**While it is open.** It stands on the left. In play the pause menu closes, the world stands still and stays in view on the right. Most
changes show at once. Rows marked "restart" take effect at the next start, and the foot of the window counts how many wait. A row that needs
another setting is grey until that one is on.

**Keys.**

| | Keyboard and mouse | Controller |
|---|---|---|
| Choose a row, change its value | arrow keys, or the mouse | stick or D-pad |
| Next value | Enter | A |
| Next page | Tab | LB, RB |
| Reset the page to its defaults (press twice) | R | X |
| Close | Esc or F10 | B |

**Files.** Choices are saved in `f4rhi.ini` beside `f4rhi.dll`. Delete that file to return to the defaults.

**Doing without it.** Set the environment variable `F4RHI_OPTIONS_WINDOW=0` before the game starts. (It is not read from `f4rhi.ini`.) All
rows are then in Settings > Display again, as in 1.2. A text file named `start.bat` in the game's folder does it:

```bat
set F4RHI_OPTIONS_WINDOW=0
start "" Fallout4.exe
```

The same list comes back by itself when the window cannot start; `f4rhi.log` then says why.

## Every setting, page by page

A dash marks a row that belongs to the one above it. "restart": takes effect at the next start. Costs are for a frame at 3840 x 2160
on an RTX 5090, where a whole frame takes 7 to 8 ms.

### Ray tracing

| Row | Default | |
|---|---|---|
| Ray-traced sun shadows (restart) | On | the game's own shadow maps cost more than the rays do |
| - Soft sun shadows (restart) | On | softer with the distance from what casts them |
| - Off-screen shadow distance | 10000 | how far away things outside the picture still cast shadows; 70 units are about a metre |
| Contact shadows (restart) | On | small shadows where things touch |
| Indirect light (restart) | On | light that bounces into the shade |
| - Bounced light strength | 2.3 | sunlight that comes back from sunlit walls and ground outdoors; 1 is the measured amount |
| - Bounced light colour (%) | 55 | 100: true to the light, walls look redder and more orange; 0: the hues of the original game in the shade |
| - Indoor light bounces | One | One / Many / Many, brighter; lifts dark interiors, 0.4 to 0.8 ms |
| Ray-traced ambient occlusion (restart) | Off | darker corners; hard to see while Indirect light is on |

### Reflections

| Row | Default | |
|---|---|---|
| Metal surfaces (restart) | **Off** | bare metal is drawn as metal |
| Reflections (restart) | **Off** | Off / Lite / Metal. Metal is the one to use; it needs "Metal surfaces". The choice "On" of 1.3 is gone |
| - Metal reflection rays | Every pixel | Every pixel / 1 in 2 / 1 in 4; fewer is faster and leaves a little grain |

### Lamps

| Row | Default | |
|---|---|---|
| Lamp shadows (restart) | On | |
| - Fill light brightness | 0.5 | the game's invisible helper lights; lower is darker |
| - Lamp fitting shadow length | 40 | how far a lamp's own housing shades its light |
| Pip-Boy light | Shadows | Game's own / Shadows / Flashlight; see "Known issues" |

### Air and water

| Row | Default | |
|---|---|---|
| God rays (restart) | On | |
| - God ray strength | 20 | |
| - Fog and sunbeams | Soft beams | Soft beams / Clear air. Clear air is the look of 1.0: no ground fog; the rows Ground fog, Fog amount and Sunbeam colour then rest |
| - Ground fog | 0.25 | drifting fog near the ground, lit where the sun reaches it |
| - Sunbeam colour | Half amber | White / Half amber / Amber; the original's beams are amber toward the sun |
| Fog amount, Fog brightness | 0.04, 0.6 | the outdoor distance fog; 1 is the game's own |
| Water waves | On | waves that run in from the sea; needs the optional shader package |
| Grass distance | Game's own | Game's own / Far / Farthest; needs `f4rhi_grass.bin`, made once with `devtools\build_grass.ps1` |

### Performance

| Row | Default | |
|---|---|---|
| DLSS quality (restart) | Quality | Off / Quality / Balanced / Performance / Native. Called "Upscaler quality" when FSR or XeSS is chosen |
| - Upscaler (restart) | DLSS | DLSS / FSR / XeSS; one that cannot run is replaced by one that can |
| - Ray Reconstruction (restart) | On | NVIDIA's denoiser for the ray-traced light; needs DLSS. Only on cards that run it |
| - Ray Regeneration | **Off** | new in 1.4: AMD's denoiser. Off / Without lamps / All. Only on cards that run it (Radeon RX 9000) |
| - True colours in shade (%) | 60 | keeps yellow yellow and red from going deep where light is bounced; lower is more vivid |
| - Upscale before effects | **Off** | steadier picture, darker dark rooms, 0.1 to 0.4 ms; see the [notes of 1.3](RELEASE_NOTES_1.3.md#upscale-before-effects) |
| DLSS frame generation (restart) | Off | Off / 2x; needs `nvngx_dlssg.dll` beside the others. More pictures shown, about 10 ms more delay |
| Frame rate cap | Off | |
| NVIDIA Reflex (restart) | On | Off / On / On + Boost |
| Frame counter | Off | |

### Picture

| Row | Default | |
|---|---|---|
| First-person / Third-person / Hands and weapon FOV | the game's own | 70 to 130 degrees, each on its own |
| Classic view | Off | Fallout Classic; leave it off here |
| HDR output (restart) | On | On: HDR while Windows has it on for the display. Off: the normal picture |
| - HDR colour match (%) | 100 | how far highlights under HDR keep the colour they have without it |
| Distant colour strength | 1.25 | colour of sunlit surfaces far away; 1 is the game's own |
| Fast Pip-Boy (keeps DLSS scale) | Pip-Boy | this row and the three below repair screens while DLSS is on |
| Full-size VATS and screen effects | On | |
| Sun glare hidden by buildings | On | |
| Full-size loading screens | On | the main menu too |

Settings > Gameplay has five more rows, all for Fallout Classic: they do nothing while "Classic view" is off.

[`release_defaults.md`](../port/release_defaults.md) lists all defaults and
section 4 of `CHANGES.md` every switch. What is in the table of `rhi\options\options.h` can stand in `f4rhi.ini`; every other switch is an environment
variable only.

## Versions

| Version | | What changed |
|---|---|---|
| 1.4.4-test2 | 30 December 2026 | a test version: as 1.4.4-test1, and metal is free of dots with "Metal surfaces" off too |
| 1.4.4-test1 | 30 December 2026 | a test version on the branch `rayregen-test`: AMD's Ray Regeneration without bright dots and with steadier light |
| 1.4.3 | 30 December 2026 | works with the script extender (F4SE) and High FPS Physics Fix; the setup says when the shader file is from another version of the game |
| 1.4.2 | 30 December 2026 | the setup works from every drive |
| 1.4.1 | 30 December 2026 | a download with a setup, for the unchanged `Fallout4.exe`; all shader combinations prepared at the first start, so no stutter in new places; the log is written in the background |
| 1.4.0 | 30 December 2026 | AMD's Ray Regeneration; sun shafts no longer crash an AMD card; metal reflections without an NVIDIA card; seven animation bugs repaired; ray tracing is cheaper; the version stands in the log and in the options window |
| 1.3.3 | 28 December 2026 | upscale before effects, a switch for HDR |
| 1.3.2 | 28 December 2026 | the black patch over the Pip-Boy's screen; metal reflections with a ray for every pixel |
| 1.3.1 | 28 December 2026 | faster ray tracing on AMD cards; the build finds the Windows SDK on any drive |
| 1.3.0 | 28 December 2026 | the first upload of 1.3 |

A log without a number in its first line is from before 1.4.

## Known issues

New in 1.4:

- **Ray Regeneration is a first version** ("New in 1.4" says what is known). With "All", lamp light may pulse.
- **The seven animation repairs** have not been tried by a player yet.
- **Metal reflections without Ray Reconstruction** no longer speckle, but they are not as still as with it.
- `devtools/linux` has not been run by us.

From 1.3:

- **Upscale before effects** is off at first. The notes of 1.3 say where it has been tried and where not.
- **Metal is worked out, not known.** A material can be taken for metal that is not, or the other way round. Materials that mods bring are
  judged by the same rules; no mod has been checked for it.
- **Metal reflections with fewer rays** ("1 in 2", "1 in 4") leave a fine dark grain on bright metal. "Every pixel" does not.
- The choice "Lite" of Reflections is an old attempt and leaves specks on dark metal.

From 1.2:

- **Other makers' cards:** two AMD models are known to run it, a Radeon RX 7800 XT under Linux and the RX 9070 XT under Windows (two
  players), all with FSR. Nobody has reported an Intel card. We have only tried FSR 3.1 and XeSS on an NVIDIA card ourselves. FSR 3.1 can leave a short trail behind smoke,
  fire and leaves in the wind.
- **Dark surfaces under Ray Reconstruction**, dark metal indoors most of all, show single bright pixels for a frame
  and a slow warble. Known, not fixed.
- **Moving shadows from outside the view** move in steps of three frames (the shadow of somebody walking behind you).
- **Pip-Boy light: Shadows (the default) and Flashlight are lightly tested.** If the first-person hand comes out white,
  choose "Game's own".
- An access violation can be logged when the game is quit while someone is speaking. It is in the original game's
  own shutdown order and is left as it is.
- Two lines of the offline reflection test (`refl_test`) fail.
- The Pip-Boy, VATS, the pause menu, scopes and workbenches are checked by no automatic test.
- The fallbacks for other hardware (no Direct3D 12, no DXR 1.1, not an NVIDIA card, no HDR display, two adapters)
  are in the code and have not been run on such hardware.

Section 5 of `CHANGES.md` has the full list.

## Going back

- **To the game as it was:** put your original `Fallout4.exe` back and delete `f4rhi.dll`.
- **To the original renderer, keeping the rebuilt executable:** delete `f4rhi.dll`. The executable is then the game
  on Direct3D 11.
- **To 1.3 or 1.2:** the `f4rhi.dll` you built from it. It works with the new executable too.
- **To the defaults:** delete `f4rhi.ini`.
- `f4rhi.ini`, `f4rhi.log` and `f4rhi_pipelines.bin*` are the module's own files and can be deleted at any time.
