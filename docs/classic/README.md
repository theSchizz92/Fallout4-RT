# Fallout Classic

A mode of the renderer module in this repository. It plays Fallout 4 from above, in the manner of Fallout 1 and 2: a camera
high over the street, houses that open where they hide you, a grid of hexagons, and fights in turns with action points. The
world, the quests and the people are the game's own; its data files are not changed.

It is unfinished. Please read "Known issues" before you build it.

It needs Fallout 4 1.10.163, the rebuilt executable and version 1.2 of the renderer, of which this branch is a copy with the
mode added. It has been run on one machine only (Windows 11, GeForce RTX 5090).

## Documents

| | |
|---|---|
| [BUILDING.md](BUILDING.md) | how to build the module and the shader package |
| [PLAYING.md](PLAYING.md) | keys, fights, settings |
| [DESIGN.md](DESIGN.md) | how it works, for programmers: the parts, their limits, what was tried and dropped |

## Switching it on

Settings > Display > "Classic view", at once and at any time. Or start the game with the environment variable
`F4RHI_CLASSIC=1`. Off again, the game is played as usual.

Houses open only with the classic shader package. You make it from your own copy of the game (BUILDING.md, step 3). It contains
game data, so do not share it.

## What works

These have been used in the game:

- The camera: turn, tilt, zoom, and a view that can be moved away from the player.
- Walking and running along hexagons by mouse click, or freely with the keys.
- Using things, doors, terminals and people by click. What can be used lights up and shows its name.
- Rooms behind a loading screen open from above. The light in them stays that of the closed room.
- Outdoors, what hides the player fades. The present rule for this is new; see below.
- Fights in turns with action points, shots and aimed shots at parts of the body. Enemies and companions find their way round each
  other, and a companion in your way steps aside.
- With a weapon in hand a right click switches between attacking (red crosshair) and walking (yellow).
- What people say stands over their heads. Conversations are seen from above.
- A bar at the lower edge with health, armour, action points, weapon and messages.
- The Pip-Boy lights up by itself indoors.
- A frame counter in the top left corner, on until you switch it off in Settings > Display.

## Known issues

- **How enemies move in fights, when a fight begins, and what is cut away outdoors and in interiors were all rewritten shortly before
  this version.** They were checked without the game and in short runs in it, not in long play.
- Flying and very large creatures have slow turns: bloodbugs 5 to 9 seconds, a deathclaw with a long run 7 to 9. Bystanders can
  wander about during a fight.
- Here and there something can still hang in the air where the wall or house it was fixed to has been cut away.
- While others have their turns you cannot move. The red lamps on the bar show it, and over its right end stands whose turn it is.
- The ground, or the underside of what was cut, is black at some building fronts, for example at the Museum of Freedom in
  Concord. The cause is not known. What is left standing of a cut building is nearly black.
- Two places are known where the cut is wrong: a trailer near the start of the game, and an elevated road by a church. There
  will be more. In the Museum of Freedom a pale plate can show outside the east wall, and a low wall by the entrance can cover your
  legs. DESIGN.md, section 12, has the positions.
- For about a third of a second before a lock is picked, the game's own camera shows.

## Not tested

- A blow at a place instead of at somebody. A single shot at a place works.
- A longer run by clicks with the weapon in hand; a short walk was tried.
- A fight that stops by itself because nobody can hit or reach anybody.
- Bursts, beam weapons and blows are built in, but no test of them in the game with this build is on record.
- Power armour, mounted guns, grenades and mines, very large creatures.
- Saving and loading in the middle of a fight. Save before or after.
- Quest scenes that force their own behaviour during a fight.
- Other graphics cards, and mods.

Cover in fights is planned and not begun.

## What it costs

Measured at 3840x2160 with ray tracing and DLSS on a GeForce RTX 5090:

- A run through Concord (`ConcordExt03`, 18 seconds): 7.2 ms a frame on average, 1 % low 8.5 ms.
- The hall of the Museum of Freedom: 8.3 ms a frame standing, 9.7 ms walking, 1 % low 14.0 ms.
- A crowd in Goodneighbor (`GoodneighborExt02`): 6.7 ms a frame on average, 1 % low 8.5 ms.
- The map round the player: 0.04 ms a frame in quiet places, 0.15 to 0.29 ms in the middle of downtown, on the game's thread.
- Choosing what is cut away runs on threads of its own. Fading it takes 0.1 to 0.3 ms on the game's thread.

More figures are in DESIGN.md, section 9. Slower cards have not been measured.

## For programmers

The mode is in `rhi/classic/`; `rhi/classic/test.ps1` builds and runs the tests that need no game. All of
them pass with this version; `objsrc_test` only runs when it is given the game's plugin files, and was not. `devtools/shaders/cut.py`
makes the shaders that can be cut open. Good places to help: the turns of flying and very large creatures, the black ground, and trying what is
listed under "Not tested".

The notes hold what was found out about the game's code, with addresses for 1.10.163. They were written while the mode was made.
Where they differ from DESIGN.md, DESIGN.md is right.

| | |
|---|---|
| [notes_camera_input_audio.md](notes_camera_input_audio.md) | camera, input, sound |
| [notes_cutaway.md](notes_cutaway.md) | what the game hides, and cutting houses open |
| [notes_grid_pathing.md](notes_grid_pathing.md) | navigation meshes, hexagons, movement |
| [notes_combat.md](notes_combat.md) | fights in turns |
| [notes_aimed.md](notes_aimed.md) | aimed shots |
| [notes_speech_ui.md](notes_speech_ui.md) | speech, display, bar |
| [fallout12_reference.md](fallout12_reference.md) | the rules and numbers of Fallout 1 and 2 |
