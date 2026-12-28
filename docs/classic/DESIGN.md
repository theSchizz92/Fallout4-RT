# The classic mode: how it works

Fallout 4 played from above, in the manner of Fallout and Fallout 2: a fixed oblique camera that can be turned, buildings that
open where they hide the player, hexes, fights in turns with action points, and speech over people's heads. The renderer is the
one of the normal game (ray traced light and shadows, DLSS). The mode is a layer over the unmodified game code.

On: "Classic view" in Settings > Display (at once, either way), or `F4RHI_CLASSIC=1`. It needs the shader package that
`devtools/shaders/cut.py` makes from an installed game ([BUILDING.md](BUILDING.md)). Without it the camera works and nothing is
cut away.

State words: **works** means it was seen working in the game, in the places that were tried; it is no promise for every place.
**not tried** and **planned** mean what they say. What is known to be wrong is listed in section 12 and in the
[README](README.md).

Units are the game's: 70 units are one metre and one hexagon. All addresses are for the 1.10.163 executable; `0x14...` includes
the image base.

## 1. Rules of the build

- No byte of the executable's file changes. Entries of the game's function tables are replaced at run time, and a few functions
  are entered through a detour (`rhi/hitch/detour.h`). Before anything is replaced, the bytes or pointers there are compared
  with those of the 1.10.163 executable. If they differ, that part stays off and says so in the log.
- The game goes on believing it is in third person. Menus, terminals and saves are the game's own.
- What the mode needs to know about a place comes from the game's data (navigation meshes, collision, placed objects), not from
  hand-made lists. So it applies to every place, and to places added by mods as far as they have navigation meshes.

## 2. Camera, input, ears: `camera.inl`, `view.h` (works)

Trimetric as in the originals: 25.66 degrees below the horizon, turned 30 degrees from north, field of view 20 degrees from far
away, about 1,870 units side to side. `view::Place` turns these numbers into a camera. The update functions of the third-person
states are replaced and write it into the camera's node, on the game's own update thread, after the player has moved.

- Middle mouse button held: turn, and tilt between 20 and 75 degrees. Q and E held: turn. G and H, or comma and full stop: a
  quarter turn. Wheel: 900 to 4,200 units side to side.
- `F4RHI_CLASSIC_WASD=1`: the walking keys move the view, up to 2,400 units from the player (`MoveView`). It stays there while
  the player walks; Home brings it back.
- First person is left at once.
- The game listens at the player's head, with left and right as on the screen.
- Distance fog and sun shafts are left out of this view.
- The picture begins 250 units before the camera, not 15 as in the game (`Near` in `visibility.inl`; `classic near N`, 0 for the
  game's own). The camera is some 5,300 units away, further zoomed out, and the depth buffer has 24 bits: with 15 one step of it is
  0.11 units there, and 0.4 to 0.5 zoomed out. Rubbish and the ground under it lie closer together than that, took turns as one
  walked, and textures flickered. With 250 a step is 0.007 and 0.03 units. It costs nothing (7.19 ms a frame both ways). Whatever
  stands so near the camera has been cut away already.

## 3. What hides the player is cut away (works, with known faults)

Files: `world.inl` (the map), `objplan.h`, `objpieces.h`, `objects.inl` (which objects go), `cutobj.inl`, `singles.inl` (what
the objects are), `objects_gpu.inl`, `cutaway.inl`, `cut.hlsli` (down to the pixels), `inplan.h`, `inside.inl`, `inthings.h`,
`roomthings.inl` (true interiors).

### 3.1 Which rule applies where

| Where the player is | What decides |
|---|---|
| Outdoors, and inside a building of the open world that has no loading screen | the choice in Settings > Gameplay > "Buildings in the way" |
| A true interior (its own cell, behind a loading screen) | the map of heights and the rule for single things (3.4), whatever is chosen |

"Buildings in the way" is `F4RHI_CLASSIC_SECTIONS`, live, kept in `f4rhi.ini`: 6 "Whole objects" (the standard), 4 "Whole
pieces", 3 "Soft oval". The values 0 to 2 and 5 are for tests only. The console word `classic cut N` switches in a running game.

### 3.2 Outdoors: whole objects (`classic cut 6`)

**The rule** (`Planner::Strict`; `classic objstrict 1`, `classic objonly 1`, both standard). Only what stands between the camera
and the player and hides them goes. Nothing else does, whatever another step has proposed.

- 24 lines run from the player's body to the camera. A thing goes when at least two of them meet its triangles.
- What hangs together with such a thing goes only when it too is on the camera's side of the player and lies over the player's
  own place in the picture: 72 units to each side, and 150 units over the middle of the body.
- It is decided from the player's feet, never from the middle of the view. A view moved away with the walking keys opens nothing
  where it looks. When the player is not in the picture, nothing goes.
- Nothing behind the player is cut. Of a thing that goes, only the part on the camera's side of an upright plane through the
  player is taken (24 units before their middle, square to the camera). To the shader that plane is one endless wall that stays.
  It is set up from the camera of the very pixels, so it does not lag. A front that is one single object keeps its wall behind
  the player.
- The map of heights cuts nothing outdoors with this rule. What has no object number (decals, effects, far stand-ins) stays.
- What reaches down more than 100 units under the player's floor keeps what is under that floor.
- How soon: a plan is asked for every 0.1 s or 48 units and takes 3 to 20 ms on its own thread. So that nobody sees those steps,
  what will hide the player in 0.15, 0.3 or 0.45 s at their present pace goes now. It is gone in 0.1 s (`classic objfade`).
- Calm: what has gone stays gone while it hides the player from up to 40 units beside where they are, or from where they will be
  0.4, 0.8, 1.3 and 1.8 seconds later at their present pace. What comes back waits half a second and takes a quarter. While the
  player runs, nothing comes back that would hide them within 300 units round them; on stairs nothing at all. What is more than
  half gone when a plan takes it back goes all the way first.
- What hung on a thing that goes, goes in the same plan (`Hung`, `Loose`): signs, vents, windows, the storey over a wall, what lies
  on it. A wire goes with what holds one of its ends, where that end lies before the player. A stain, a window put on or a flat
  piece on a wall carries nothing and goes with that wall (`Skin`). The stairs in a house made in one piece, and what is on its
  roof, go with its walls. Rubbish spread over two floors goes with the one that carries most of it.

Measured without the game on seven recorded walks (116 s, `flash_walk`): the player is hidden for 1.7 s in all, 18.8 s before the
last two points were made so; longer than 0.1 s seven times, 60 before. In 212 pictures 2 things hang in the air, 159 before
(`rulecheck`, `hang`). `classic objhang 0`, `classic objahead 0` and `classic objfade 250` together are close to the way before.

Offline, over 53 places with 4 headings each, the rule brought the number of things gone in a view from 42.4 to 6.2; of the
player's body 94.6 % is seen, 94.7 % without it. On five recorded walks 11 things came back within half a second, 17 without it.
These numbers are worked out from the plan, not read from the picture.

**How things are proposed.** The rule has the last word over a longer plan. The plan is what decides how low the rest of a wall
stands and what belongs together.

1. *The map.* Round the player lies a map of 128 x 128 cells of 32 units (64 x 64 of 64 for floors), fixed to the world. A
   worker thread reads floors from the navigation meshes. Rays through the game's collision find ceilings and the tops of
   buildings, a few hundred a frame; when all cells are known, six a frame measure them again in turn. The plan of the "whole
   pieces" (3.6) is made from it, on a thread of its own, at most ten times a second.
2. *From heights to objects* (`objpieces.h`). Every object is asked how much of it stands over the height the plan wants at its
   place. A part of a building of which over 60 % does ends there, or goes whole when less than 24 units would be left; one with
   under 25 % stays whole. Once gone, the limits are 45 and 15 %. What is no building (trees, furniture, cars) and frames go
   whole or stay, never in slices.
3. *What holds what* (`objplan.h`). When the objects of a cell arrive, a thread works out what touches and carries what. A thing
   that nothing holds any more goes with what held it. What stands on the ground stays, though a slab it leans on goes. Low
   things that can be walked over stay.
4. *Rests.* What is left of a wall ends 56 units over the player's floor, or at 128 where it hides neither the player nor the
   ground right round them (`classic objrest N`). These heights are held: they move only when the floor is another one by 24
   units, or when a rest has come to lie 16 under or 32 over what it should be (`Planner::line`, `Planner::stand`). A stretch of
   wall keeps its height while the new one is less than 24 away. So a wall may end up to 24 units off.
5. *Walls one by one* (`wallline.h`, `wallrows.h`, `WallRule`; `classic objwalls 1`). The house the player is in is often one
   single model. Its walls are found once for each model from its triangles (direction, ends, thickness, height). With the
   strict rule they only save something: the far walls of the player's house stay, and the wall beside them. A table of 800 rows
   at the end of the constant block carries the walls to the pixels. What finds no room there ends at its rest.
6. After three seconds of standing the plan is made afresh for the place alone (`kStill`).

**What an object is** (`cutobj.inl`). Every placed thing has a number while it is loaded. The game merges many placed things
into one mesh. Both of its builders (0x1428444a0, 0x142843460) write level by level, source shape by source shape, copy by copy.
The same input is walked at load, so each stretch of triangles is known to belong to one copy; which reference that was is found
by its place. In one run 29,317 meshes were laid out this way and every sum of triangles was the game's own.

**The shape of what is not merged** (`singles.h`, `singles.inl`). Trees, buses, doors and some whole houses are single
references. Their triangles are copied out of the game's memory on its thread, at most 0.25 ms a frame. Until that is done a
thing counts as its full box. What cannot be read keeps its box, and the log names the model and the reason once. Triangles
whose picture has holes (leaves, wire mesh) are kept apart: a line through them alone counts half.

**Down to the pixels** (`objects_gpu.inl`). An object's number has a share: 0 stays, 255 is gone, between them is a fade (a
noise that changes each frame, which the upscaler turns into a half-clear surface). The layer (`Context::ObjPieces`) draws a
merged mesh in pieces, neighbours that do the same as one, and gives each piece its state in one number of the root signature
(`f4obj_state` in `cut.hlsli`). What is wholly gone is not drawn. Depth, g-buffer and forward passes ask the same question and
get the same answer. The game draws the depth of merged meshes by plain calls and their colours by packets; both have to get the
same number, or a black silhouette stays. The log counts meshes for which they differ. Draws with geometry shaders or instances
have no number.

**Wires** (`wires.h`, `objects.inl`). The game knows only a ball round a hanging wire, so the plan does not judge wires. Their
ends come from the plugin files. A wire goes when what one end is fastened to has gone, or when it crosses the picture right
before the player.

**The ground under what is gone** (`objcut::Ground`, `F4Ground`). It lies in the shadow of the building, which stays in the ray
tracing scene, and would be close to black. It is drawn as a grey that keeps its grain (`classic objdark 2`, standard; 1 very
dark; 0 as it is) and gets a little light (3.7). Where a removed building has no floor at all there is nothing to draw, and the
picture is black there. The undersides of what is cut outdoors are left out (`F4CutObject`; `classic objunder 1` draws them
again). That works in offline pictures, but had no effect at the places in the game it was made for.

**The pointer** asks the game's collision, which does not know what is cut away. So what a ray has met is asked for its object
as well (`cutpoint.h`, `byobjects::TakenAway`), for the ground, for things and for people. What is drawn can be clicked.

### 3.3 Inside a building of the open world: `inside_` in `world.inl`, `fakeroom.inl`

The mode has to know that the player is inside: for the ceiling, the light and the Pip-Boy lamp.

- The game's sound designers put boxes ("acoustic spaces", 757 in `Fallout4.esm`) where a building outdoors has an inside. They
  are looked for among the references of the loaded cells (`BoxScan`; the game's own list of those the listener is in,
  exe+0x378a750, was empty in this view). The size of a box is in the extra data of type 0x67. The player's place is tried
  against the box itself, turned as it is, and there must be a roof over them.
- Without a box (settlements, mods) these are asked for: at least 40 roofed cells, walls in 9 of 12 directions, and a roof over
  68 of 100 parts of the ground that can be walked to within 320 units. A shed of 12 to 39 cells counts as well if 90 of 100 are
  roofed and the walls are within 450 units. A porch, an awning or a scaffold is no inside.
- In or out counts only after 0.4 s, and it takes less to stay in than to get in. What hangs more than 700 units over the ground
  is a bridge and no roof. Test word: `classic cutinside 0|1`.

With "whole objects" the rule of 3.2 holds here too: the roof and the walls that hide the player go, the rest of the house
stays. With the two other ways the room opens as an interior does: from the player the roofed cells are followed until the roof
ends, everything in them is cut at one height, and the walls on the camera's side go down as the player comes near.

### 3.4 True interiors: `inplan.h`, `inside.inl`, `inthings.h`, `roomthings.inl`

**One height for the room.** Everything higher than a little under the ceiling goes. The ceiling is found by the rays: the
lowest height at which at least 8 % of the player's storey has something overhead (a shelf or a beam does not count), less 18
units for boards and lamps, between 150 and 210 over the feet. Where a room hangs lower, the cut goes down with it
(`RoomHeight`). Walls on the camera's side near the player go down to 56 units.

**Halls.** Only what stands before the player is limited to that height (`Walls`, `Rise`, `Tall`). In a hall (ground that hangs
together, 96 cells of 64 or more, under ceilings 280 and more over the storey) what is farther from the camera than the player
goes up to its own ceiling. A wall beside the player that runs towards the camera comes down in a slope of 1.3 units a unit. A
free-standing pillar before the player keeps its height when the line of sight passes over its top (`Posts`; no more than 20
cells of 32, with ground all round).

**Where floors of different height meet.** A room on one level gets exactly the height above, bit for bit (`inplan_test same`).
Else three things are corrected:

- The edge of a wall beside a flight of stairs follows the ground of the navigation mesh in a straight slope.
- On a floor above another, the walls of the floor below stand up to the ceiling of their own room, or to the player's floor and
  a low wall over it.
- On a flight all heights stay those of one storey. It changes once, 20 units past the middle, over 0.3 s. Large flights that
  lead on past the player stay open to 220 units from their own.

Four safeguards lie over these corrections, and act only within six cells of ground of another height. *The floor above:* where
the next floor hangs between the player and the camera, everything ends 40 units under it. *Nothing under the player's floor* is
lowered that stood before. *Heaps:* what is broad on top (three cells by three) is no wall and stays whole, unless it hides the
player. *Clear:* in a strip 112 units wide, what stands between the camera and the player ends low. Test word: `classic cutrooms
0|1`.

**Nothing jumps.** A place that was on the map a frame ago changes by 5,000 units a second at most (`Glide`, `classic cutglide
0|1`). `classic cutjumps N` ... `classic cutjumps 0` counts what jumps.

**At rest nothing moves** (`inside.inl`). Once the player and the view stand still, no wall top may change, and while they walk only
for a reason that can be seen. Several things kept walls going up and down before:

- *What all is measured from* is the floor of the storey (`RoomsFloor`), the height that half of the level ground round the player is
  no higher than. The player's feet go up and down by some ten units over whatever lies about.
- *The height of the room* is held where it is in the world (`RoomsHold`, `classic cuthold 0|1`), walking and standing. A new one
  counts when it differs by more than 32 and still does after 250 units of way; at once when something it would remove hides the
  player, on another storey, or when it is less than 134 or more than 226 over the floor. After a door it begins with the measured
  height, so the tops can be up to 32 apart depending on the way one came.
- *Another navigation mesh.* A door that opens or a thing that is pushed makes the game change it, in a fight about once a second.
  Only for one who has just arrived does everything begin anew (`placeAnew`). Otherwise all is asked again in turn, and what was
  known holds until the answer.
- *The top of a wall.* A wall goes low by whole pieces of up to 256 units (`RoomsPieces`, `classic cutpieces 0|1`), not cell by cell.
  What hangs together under ceilings that differ by no more than 48 ends at one height (`RoomsFlat`, `classic cutflat 0|1`).
- *Arriving.* All heights are there half a second after the player, 0.85 s in the largest places, most of it behind the black
  picture. Two interiors can lie on the same cells, so nothing known of the last one counts, and all is asked again after one second
  and after three. Whether the player is under a roof takes five roofed cells of nine and 0.4 s.

In the game the heights at rest were written out twice, some seconds apart, at ten places in two interiors: no difference.

**The backs of walls** (`F4CutBack`). The walls of the interior kits have one side. A low rest (less than 72 units over its
floor) is drawn down to the floor in its own colour times 0.35, black in the top 6 units. A higher one has a black top only
where something that faces the camera is drawn right before it, which is asked of the ray tracing scene of the frame before.
Without such a scene, as in the first pictures after a load: no top. `classic cutback N` (4 is built in).

**Single things.** The heights open a room; they do not know what a thing is. Two kinds of things go besides, by their object
numbers.

- *What hides the player* on their own level (a door leaf, a partition, a cage, a shelf): when more than half of them is hidden,
  the thing that hides the most goes, and only that, until half is seen. A part of the building leaves a rest of 56 units. It
  comes back when no more than 38 % would be hidden, for a second.
- *What hangs in the air:* a lamp, a fan, a pipe or a sign whose ceiling or wall is cut away goes with it. Every triangle of the
  interior is laid once on a grid of 8 units; two things in the same or in neighbouring places touch. What is not joined through
  touches under the cut to ground somebody can walk on hangs. In doubt a thing stays: what is nearer than 24 units to something
  that stays, and what is as large as a room.

What touches what is worked out on up to four quiet threads when the things of the interior have come (one interior of 2,665
things: 0.7 s, measured without the game). Until then nothing goes. Test words: `classic cutthings 0|1`, `classic cutsides 0|1`;
`classic cutthings N` from 2 on writes what is gone, and why, to a file.

Measured without the game over 332 interiors (6,974 places, 27,896 views; the base game and add-ons), one height for all against
the corrected heights: of the player 83.5 against 92.4 % is seen; under half in 2,094 against 393 views; of their own floor 63.5
against 66.5 %. The new heights are better in 37.0 % of the views and worse by more than two points in 8 views. What still hides
more than half: walls and partitions 146 views, doors 109, furniture and machines 40, low walls and things under 56 units 54,
others 44. These count shapes without their textures: a wire fence counts as a wall.

### 3.5 People: whole or not at all (`persons.h`, `persons.inl`)

- The floor under somebody's feet decides whether they are in the picture. An answer holds 0.3 s before it counts, then they
  fade in 0.2 s, with all they wear and carry. Their outline, words, name and the pointer ask the same. Their shadow stays.
  `classic persons whole 0|1`.
- Guns, hats, stiff parts of armour and the muzzle flash have no bones, so the layer asks at every such draw whose the shape is
  (`N11_SetPersons`): the parents of the shape are followed to the top, and a reference of form type 0x41 (a person or creature)
  or 0x42 to 0x48 (something in flight) makes it theirs. Casings, smoke that has left the gun and explosions belong to the room.

### 3.6 The other ways outdoors: `cutplan.h`, `sections.inl`, `softcut.inl`

Both open only while something hides the player (or somebody else in a fight, or the place under the pointer while aiming).
Whether the player is hidden is read from the map of the highest things: of four lines from the body to the camera, two at least
are blocked. What stands behind the player stays.

- **Soft oval** (`classic cut 3`), as the first two games thinned out their walls: an oval in the picture round the player, 720
  units to each side and 0.61 of that up and down, soft over the outer 30 %. Others in a fight get a small one (230).
- **Whole pieces** (`classic cut 4`): every piece of a house that is seen before a smaller oval (440 units to each side) fades
  as a whole. A piece is what hangs together in the map at about the same height of roof (steps under 110 units). It is cut 32
  units over the street or its own ground floor, in one height, so no floor is cut. Everything the map does not know of goes
  over the street from 480 units up. A piece stays away until it has not been in the way for 0.4 s. Beyond the map a coarser one
  (cells of 128 units) tells what stands there.

**Gates and fences** are too thin for the rays from above. Seventeen rays across the player, four a frame, go towards the
camera; what stops three neighbours is a wall and not a post, and that stretch goes down to 56 units (`Thin`). With "whole
objects" they are judged like everything else.

### 3.7 What all ways share

**The test in the shaders.** Each world pixel shader starts with one test of the pixel's place (`cut.hlsli`; put in front by
`cut.py`, 1,048 shaders). Depth-only draws get a small shader with the same test. Same numbers, same position, same answer in
every pass. The constants are filled at the first draw after the game sets a camera, from the matrix that the draw uses. The
ground of the landscape is never cut (`F4LAND`).

**Solid tops.** Walls are hollow in the game's models. The g-buffer shaders are in the package a second time: with them the
backs of one-sided surfaces are drawn as well, and kept only within 24 units under the cut, black. Outdoors the backs of walls
that stay are drawn as plaster (`classic cutplain 0|1`).

**Water** the player is in is never cut. Where it lies over their head it is drawn thin (`F4RHI_CUT_WATER`, 0.35).

**Light.** What is cut away stays in the ray tracing scene and in the shadow maps: a room with its roof cut away is lit as a
closed room, and no light is added to it. A room opened in a sunny street is therefore dark, because the eye is set for the
street. Two things do get light: bare ground where a whole building has been taken away (`F4Fill`, `kGround`: 0.55 of the
brightness the eye is used to), and people (0.22 of it). `classic outline light R P` changes both for tests.
`F4RHI_CLASSIC_BOUNCES` (0 one bounce, the standard; 1 every bounce; 2 the further ones times 3) lets light that comes in
through windows and doors bounce on, with the radiance cache of the true interiors, asked only where something is overhead
(`covered.h`). It is hardly to be seen, so no menu offers it.

**Bright windows and lamps in a true interior** (`meter.h`, `meter.inl`; `F4RHI_CLASSIC_EYE`, on). A dark room is exposed 15
times. A floor right under a lamp then lies up to twenty times over what the picture shows as nearly white, a window fifty
times. What is about as bright round a point is brought down (above 0.8 only 0.3 of every doubling is left), and the point keeps
0.8 of its distance from that, so its drawing stays. What is darker does not change. This comes before the game's bloom and
before DLSS. The exposure still goes with a lamp that swings. Test words: `classic eye 0|1|2`, `classic eye bright KNEE SLOPE
DETAIL`, `classic meter NAME SECONDS`.

**The Pip-Boy lights up by itself** (`armlight.inl`; `F4RHI_CLASSIC_PIPLIGHT`, Settings > Gameplay: beam, the standard; all
round; off) in every interior and inside buildings of the open world. On after half a second inside, off after a second and a
half outside. It is a light of the renderer with traced shadows; the player's own body throws none in it. The game knows nothing
of it, so nobody sees the player better by it. When the game's own light is switched on, this one goes out for that stay. In
power armour it is meant to sit on the helmet. Where the game has no lamp of its own to draw, the lamp pass is run after the
ambient light (`GameLamps` in `f4rhi.cpp`).

**Outlines** (`outline.inl`). A yellow line runs round the player, also through what stands in front (`F4RHI_CLASSIC_SELF`, on).
Enemies in a fight have a red one. A person under the pointer, and the nearest eight while the key is held, is drawn into the
same mask and lit up from it.

### 3.8 Words for looking into it

| Word | What it does |
|---|---|
| `classic objgone N` | writes what is gone now, and why, to `f4rhi_gone_N.txt` |
| `classic objcheck N` | into the log: what is drawn otherwise than the plan says |
| `classic cutlog NAME 2` | writes what every object near the picture does while the player walks, and what stands between them and the camera |
| `classic cutdump N` | writes a plan's input, from which `cutplan_test` draws the map and `objpieces_test` draws the ways side by side |
| `classic seen !off`, `!on` | nothing is cut away at all, and again as before |
| `classic pan RIGHT AHEAD` | moves the view away from the player |
| `measure& NAME SECONDS` | frame times and the cost of the cutaway, for comparing two settings at one place; the frame limit has to be off |

Runs differ a lot from one another. Only large differences count.

### 3.9 Tried and dropped

| What | Why not |
|---|---|
| Whole houses (`classic cut 0`): every house in the way comes down to one storey | takes far more than hides the player; loose slivers of roof and single pillars stayed |
| Sections (`classic cut 1`, `2`): only the part of a house that hides the ground round the player, cut in level steps or along the line of sight | replaced by the ways that fade; most houses are empty shells, so the openings were black inside |
| Objects without the plan of heights (`classic cut 5`) | took too much: low steps and terraces that hide only the legs |
| Objects without the strict rule (`classic objstrict 0`) | also took what hid only the ground, and what lay behind the player: 42.4 things in a view instead of 6.2 |
| Deciding by the middle of the view (`classic objonly 0`) | a view that was moved away opened houses far from the player |
| Opening every house straight before the player, wall by wall (`classic objwalls 2`, `3`) | not needed: with the strict rule the walls only save what is to stay |
| Drawing a house up to the ground line of its nearest wall (`classic objline 1`, `housecut.h`, `crop.h`) | no inside, no bare ground and no dark edge to be seen, but the line looks artificial and goes from wall to wall while the player walks |
| Waiting a fixed time before a rest rises again | made flashes of its own: a height came up just before it went down again. It goes by the player's place now |
| Hiding whole meshes instead of testing pixels | the game's merged meshes run over several houses and storeys |
| Finding the object with `SV_PrimitiveID` and two look-ups in the shader | works in every kind of draw, but costs 0.2 ms at 4K whatever is removed |
| Even light in opened rooms (`classic outline light 0.55 0.22`) | opened rooms are meant to keep the light they have |
| No roof over the holes of a hall's ceiling | a slice of the back wall went with it |

## 4. What the game leaves out by itself: `visibility.inl` (works)

The game hides rooms its own camera could not see. Precomputed visibility, room and portal tests and hiding planes are off in
this mode; fade distances are four times as long. Depth of field and radial blur are off.

## 5. Hexes and movement: `hexgrid.h`, `hexpath.h`, `hexmove.inl`

One hex is 70 units (one metre) across, laid over the walkable surfaces of the navigation mesh, several storeys at a place. The
ground is known to about 2,300 units round the player. Ways are searched along hexes and handed to the game's own movement. This
works for the player and, since this version much better, for everybody else in a fight (section 6, "The ways of the others").

**Walk or run.** A way of 5 hexagons or more the player runs, to its end; a shorter one they walk. Counted are the hexagons of
the way, not the straight distance. A second click: run, however near it is. `F4RHI_CLASSIC_RUNFROM` (5; 1: always run),
`classic runfrom N`. Everybody's walking and running speed is 125 % of the game's (`F4RHI_CLASSIC_PACE`, in per cent); no saved
value is changed.

**The clean step** (`cleanstep.inl`; `F4RHI_CLASSIC_CLEANSTEP`, "Clean steps" in Settings > Gameplay, on, live). The player
turns at once (a half turn in 0.09 s), runs at full speed from the first frame, keeps to the line and stops on the hexagon's
middle. At 0 they move as Fallout 4 moves them.

- The game's own agent for the player's movement asks three things: may animations of starting, stopping and turning carry the
  body, does the speed rise and fall slowly, is a slow start held back. While the player is driven, and for a second after, the
  answer is no.
- Every step of the body goes through one entry of the player's table (0x140dbcb30) to the character controller. There the step
  keeps the length the game gives it (sneaking, overloaded, wounded) and gets the direction of the way; the last one ends on its
  end. Walls, stairs, slopes, falling and water stay the controller's.
- The physics moves a body in ticks of 1/60 s, and in between the game shows it where its speed of the moment would have brought
  it since the last tick. So the step is asked from where the body was at the last tick (`hexpath::Speed`). Without this every
  correction counts twice at 115 frames a second, and the player swings 6 to 16 units from side to side.
- Left to the game: knocked down, staggering, in furniture, and every animation that has the body to itself.
- Between two places of a way the player goes straight where the ground hangs together, no wall is nearer than a shoulder and
  nobody stands. Not in their turn of a fight: there every hexagon costs.
- No position is written and no value of anybody's changed.

**Everybody else** (`cleanothers.inl`, the same setting; `classic cleanothers 0|1`). They go the ways of the game's own AI. One
agent of the game (0x142551650) lets speed, direction and facing change only so much a second; for the length of its call those
limits are set very high, so the run-up, the arc and the gliding on are gone. Left alone: animals and other creatures (all but
feral ghouls), who flies, swims, lies, staggers, sits or rides, and every animation that has the body to itself. This changes
only how a body follows its way, not how the way is found.

`classic steptrace FILE`, `classic stepmark WORDS` and `classic crowdtrace FILE` write figures for each frame.

**With a weapon in hand** (`armed.inl`; `Crosshair`, `Hand` and `Opening` in `combat.inl`; works). Drawn outside a fight, the
crosshair is red wherever it is, and every left click attacks: whoever is under it, friend or not, else that place. A right click
makes it yellow (`armed.calm`): clicks then walk, run, talk and use as without a weapon, which stays in hand. Another one makes it
red again, and so does drawing the weapon anew. The button held for half a second puts the weapon away; in a fight it switches the
hexagon under the pointer. Whether the weapon is out is asked of the game every frame, so it does not matter who drew it. During a
shot an order to walk waits until the round has left (`hexmove::rooted`). With a weapon drawn the game would turn the body to the
camera and make the keys step sideways: two of its questions, `Actor::UseScreenSpaceMovement` and
`Actor::ShouldPivotToFaceCamera`, are answered for the player as if the weapon were away. The gun is kept in the game's relaxed
pose (`gunLow`).

**Using things** (`use.inl`; works): a click walks there and uses it on arrival. A terminal is used from its own marker, facing
it; where a chair stands on that place the game leads the player onto it. The game's own camera shows the screen, and the lock
to be picked.

## 6. Fights in turns: `turns.h`, `combat*.inl`

The turns, the player's actions and the aimed shot work in the game. How enemies move to where they want to go was rewritten for
this version and is much better in the test fights; flying and very large creatures still have slow turns.

A fight begins when an enemy who goes for the player, or for somebody on the player's side within 12 hexes on the same floor, is
within reach of the player's Perception (5 x Perception hexes, at most 25). From another floor it begins only when their way to the
player is no longer than 20 hexes; that they see the player is not enough. It begins at once, from any floor, when they fire at the
player and can hit (within 33 hexes), and after the player's own first attack, which is free (`Opening`). The rules are `Begins` in
`turns.h`. Other people's fights go on in real time. Enemies on another floor who are after somebody there stand still during a
fight and take no turns; attacked, they are in it. Action points are 5 + Agility / 2, the order goes by Perception, then Agility. In
the first round whoever began the fight acts first, then the player.

| Action | Action points |
|---|---|
| a step | 1/2; 2 with one crippled leg, 4 with both |
| single shot / aimed / burst of 3 rounds | 5 / 6 / 6 |
| a blow / aimed | 4 / 5 |
| reload | 2 |
| use a thing | 3, and the way |

The chance to hit goes by skill, distance, armour, cover (five rays), light, people in the line and the part of the body,
between 5 and 95 % (`turns::HitChance`). A shot is played as the game plays it, at its own speed, by the game's own weapon and
projectile; then the weapon goes down again. A hit is seen on the body.

**One at a time** (`combat_still.inl`). The next one begins only when everybody in the fight has been still for 0.2 s: no step,
shot, reload, stagger, fall or getting up, and the gun is down. After 1 second of mere moving, 1.2 to 3 of anything else (`Patience`; 14
when somebody was knocked down), the turn passes on all the same and the log says who still moved. Nobody near takes a goal of the game's own during a fight, and who
stands is kept on the spot. `classic combat report` gives the seconds of movement or attacks outside the own turn.

**No waiting for nothing** (`turns.h`; `Carry` in `combat_engine.inl`, `Pause` in `combat.inl`).

- An action the game refuses is asked for again for 0.4 s, 1.5 s while somebody staggers, gets up or loads; then the turn passes on.
  A reload is not played, the magazine is filled by the function the game's own reload ends with (`Fill`).
- A way that takes a friend more than two turns, or an enemy more than three, is not begun while everybody waits. An enemy then comes
  nearer only where nobody sees them go.
- When a whole round has passed in which nobody attacked or came nearer, or nobody has a shot or a way when it is the player's turn,
  the fight stops by itself and the player walks on. It begins again when somebody can do something. The stopping has not been seen in
  a test in the game.

**The ways of the others** (`goways.h`, tested without the game by `goways_test.cpp`; `Walk` in `combat.inl`, `Others` in
`hexmove.inl`).

- Where a turn ends: of the free hexagons within the points, the one from which the way that is left is shortest, by the way and
  not as the crow flies. Who shoots prefers one they can hit from. Nobody ends in a doorway if there is as good a place outside it.
  Where others shut the only way, they come as near as they can or stay, and the turn is over at once.
- Everybody's hexagon is closed for everybody else's way, the player's too, and in a gap everything beside them that is too narrow
  to pass. Kinds that open no doors go through no closed one. Large ones keep off ground marked as too small for them, unless
  nothing else leads there.
- Held up is who gets no nearer along the way for half a second (0.6 s for setting off, an animal 1.3 s). They get another way at
  once, three times; then the walk is over and the place is avoided for a minute. Time in menus does not count (`PlayMs`).
- What hovers is moved along its way by the module (`Fly`): the game's follower let bloodbugs hang on the spot for seconds.
- A walk nobody would see from its first to its last hexagon is not played: they are there.
- A friend in the player's only way, or where the way round them is more than six hexagons longer, walks out of it first
  (`RoomFirst`), then the player goes. Who cannot walk just then, or has not gone after 1.2 s, is put beside the way.
- A deathclaw told to stand in its run goes on sideways, 74 units a second, a feral ghoul 20. So in the others' turns everybody is
  held in every frame (`Keep`). The ghoul's part of this was not seen in a test in the game.
- Over the right end of the bar stands whose turn it is.

Test fights before and after: in the Museum of Freedom the median turn of the others went from 4.8 to 1.8 s and the longest from
24.6 to 7.0 s; on an open road from 6.5 to 3.0 s and from 23.2 to 11.5 s. In a fight in Concord with this version: 25 turns, 1.7 s
on average, 4.3 s the longest, nobody blocked. A fight of ten with the rules above: 8 rounds in 75 s, 5.0 s the longest
turn (a deathclaw).

**Everybody on a hexagon** (`combat_settle.inl`). One fighter, one hexagon. At the beginning everybody takes the nearest free
one if it is no farther than one hexagon; farther is the first move of the own turn. Who was hit or knocked over goes back onto
one before the next turn. It costs no action points. Turrets and people in furniture keep their place. Each turn logs a line "on
hexagons: n of m, worst x units".

**Aimed shots** (`aimed.inl`): the body parts and chances of V.A.T.S., without its camera, slow motion or kill shots. The parts
show as soon as an enemy is pointed at; one click fires. That one click is newer than the last test in the game. Details:
[notes_aimed.md](notes_aimed.md).

No test of bursts, beam weapons and blows in the game is on record for this build. Not tried: saving and loading in the middle
of a fight, power armour, mounted guns, grenades and mines, very large and flying
creatures, quest scenes that force their own behaviour. `F4RHI_CLASSIC_COMBAT=0` leaves the game's own combat.

## 7. Speech and small lines: `floattext.inl`, `floattext_rules.h` (works)

What people say stands over their heads, 3.5 seconds and 1.4 more for each line. In a conversation the speaker is looked at from
above; the choice of answers is the game's own. Small lines at the lower left take the fight's messages.

## 8. The interface bar: `bar_paint.h`, `bar.inl` (works)

One plate in the middle of the lower edge, drawn by our own code (no picture file, nothing from the old games): worn metal, a
green screen with the last messages, number tubes for health and armour, ten lamps for action points (green on the player's
turn, red on the others'), the weapon with its name, rounds and way of attack, and keys.

- The picture is painted by a thread of its own only when a number or a line has changed (about 0.3 s the first time, 20 to 29
  ms after that); a frame only draws one textured rectangle.
- What the game would write in a corner goes to the green screen. The game's own meters that the bar replaces are off meanwhile
  (sum of bits in `floattext.inl`, `F4RHI_CLASSIC_HIDE`); switching the mode off brings them back.
- The camera is moved so that the player stands in the middle of the part of the picture that is left free.
- For the other parts of the mode: `bar::Log`, `bar::Fight`, `bar::Weapon`, `bar::Armour`; `bar::Point(x, y, pressed)` must be
  asked before a click is taken for the ground; `bar::fightPress` is called for end of turn, end of fight and next way of
  attack.
- INV, MAP, CHA and PIP open the Pip-Boy on things, map, state and tasks.
- Not there yet: a picture of the weapon.

The rows in Settings > Gameplay are put there at run time (`gamemenu.inl`): the page's own function fills the list, then ours
are added.

## 9. Cost

Measured at 3840x2160 with ray tracing and DLSS on a GeForce RTX 5090. The numbers were taken with different builds and are not
to be added up.

| What | Cost |
|---|---|
| the map, on the game's thread | 0.04 ms a frame in quiet places, 0.15 to 0.29 in the middle of downtown and at Bunker Hill; at most 1.3 in one frame, and up to 3.4 in one just after a place has been loaded |
| the plan of heights, on a thread of its own | 0.7 ms without the game, 1 to 2.5 in it, only when something has changed |
| choosing by objects, on a thread of its own | 7 to 14 ms a plan (offline), about ten plans a second; 1 to 4 ms of it are the strict rule |
| the g-buffer pass on the card, Bunker Hill | 0.21 ms with nothing cut, 0.26 with cutting by objects on, 0.27 to 0.29 while things fade |
| shares and answers of the objects, on the game's thread | 0.1 to 0.3 ms, more while many things fade at once |
| text | about 0.02 ms |
| the red outlines | 0.03 ms for one person, 0.15 for six |
| whole frame, a crowd in Goodneighbor (`GoodneighborExt02`) | 6.7 ms on average, 1 % low 8.5 ms |
| whole frame, Faneuil Hall, the ways outdoors compared before "whole objects" was made | 6.5 to 6.8 ms for all of them |

With the strict rule more is left standing and has to be drawn. What that costs has not been measured by itself.

## 10. Files, switches, tests

| | |
|---|---|
| `rhi/classic/` | the mode. `test.ps1` builds and runs the tests that need no game (`objsrc_test` needs a plugin file as input) |
| `rhi/classic/objid/` | `build.ps1`, `build_pieces.ps1`, `build_rows.ps1`, `build_backs.ps1`: tests of the pixel side; they need a graphics card, or `warp` as last word |
| `devtools/shaders/cut.py` | makes the shader package that can be cut open, from an installed game; its output is game data and must not be shared |
| `rhi/classic/objplan_data.py`, `objplan_mesh.py` | take the placed objects and models round a place from an installed game, for the longer tests; what they write is game data too |
| `notes_*.md` | what was found out about the game's code, with addresses |
| `fallout12_reference.md` | the numbers of the two old games |

| Switch | |
|---|---|
| `F4RHI_CLASSIC_VIEW=heading,down,width` | the first view |
| `F4RHI_CLASSIC_TEXT`, `F4RHI_CLASSIC_BAR` | the size of letters; the size of the bar (0: none) |
| `F4RHI_CLASSIC_HIDE` | parts of the game's display to leave out ([notes_speech_ui.md](notes_speech_ui.md), section 8) |
| `F4RHI_CLASSIC_HAZE=1` | keeps the fog |
| `F4RHI_CLASSIC_GRID` | 0 the hexagon under the pointer, 1 and the way, 2 and all hexagons near the player |
| `F4RHI_CLASSIC_LOOKKEY`, `F4RHI_CLASSIC_TURNKEYS` | other keys for showing what can be used, and for the quarter turns (virtual key codes) |

Test words for `F4RHI_CONSOLE`: `classic heading|down|width|fov|on|walls|level N`, and those named above.

## 11. Planned

- **Slow turns of flying and very large creatures** (bloodbugs 5 to 9 s, a deathclaw with a long run 7 to 9 s), and bystanders who
  wander about during a fight.
- **Cover in fights.** People and super mutants have animations for standing and kneeling cover, for pistols and rifles; the
  game's own combat behaviour finds, holds and leaves cover, and the navigation meshes have cover edges. Idea: an opponent
  spends its last action points on getting behind a wall, stays in the cover pose during the player's turn and is harder to hit;
  low cover hides the legs from aimed shots; the player can do the same. Nothing of it has been tried.

## 12. Known faults of the cutaway

- The rule for outdoors (3.2) is new. It was checked without the game and in short test runs, not in long play. A few things can
  still hang in the air, and what hides a running player can still show for a moment.
- Black ground or a black sheet at some building fronts, for example at the steps of the Museum of Freedom in Concord. The cause
  is not known.
- Two places where the cut is wrong: a trailer near 11102 17174, seen at heading 283 (its floor), and the elevated road by a
  church, near 4266 18770 at heading 193: three seconds after the player has stopped, the road can come back over them.
- What is left standing of a cut building is nearly black.
- Going into a true interior through a real door has not been tried with the present build. Outdoors, an interior and outdoors
  again was tried with the console's `coc` only.
- In the Museum of Freedom a pale plate can show outside the east wall at headings 180 and 225, and by the entrance a low wall can
  cover the player's legs.
