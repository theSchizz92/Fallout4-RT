# How Fallout 1 and 2 look and play: reference for the classic mode

From public sources, read in December 2026. This file is about the two old games (sections 1 to 6) and a first proposal made from them
(section 7). Everything is told in our own words; numbers and rules are facts of the games. No code, text or picture of theirs is in this repository.

## 0. Sources and how far to trust them

| Tag | Source | What it is |
|---|---|---|
| [CE] | https://github.com/alexbatalov/fallout2-ce (folder `src`, read as raw text) | Rebuilt **Fallout 2** engine. Licence: Sustainable Use License 1.0 (non-commercial, no closed reuse). Rules described in our words; do not copy its code. It includes some community (sfall) fixes to the original. |
| [MAN] | https://cdn.akamai.steamstatic.com/steam/apps/38400/manuals/Fallout_manual_English.pdf | Official **Fallout 1** manual, chapters 4 and 5 |
| [FG] | https://github.com/falltergeist/falltergeist (`src/Game/Helper/EggHelper.cpp`) | Independent engine, GPL v3. Do not copy. |
| [FO] | https://github.com/cvet/fonline (`Source/Client/SpriteManager.cpp`, `MapView.cpp`) | Independent engine, MIT |
| [RE] | https://fodev.net/files/mirrors/fo2calg.pdf | 2009 write-up of the Fallout 2 critical rolls, from the executable |
| [BL] | https://fodev.net/forum/index.php/topic,29890.0.html | Modders matching Blender cameras to the original art |
| [OB] | https://forums.obsidian.net/topic/83310-camera-angle-in-poe-vs-bg2/page/2 | Forum calculation of the camera angle. Known from a search result only. |
| [DERIVED] | - | Worked out here from the numbers in [CE] |

Not read: the Fandom wikis, No Mutants Allowed and StrategyWiki. Numbers known only from search results are
marked (snippet). Engine numbers are Fallout 2's; Fallout 1 may differ in detail.

## 1. Projection

### 1.1 Raw numbers [CE] `tile.cc`
- The six hex neighbours lie on screen at (+16,-12), (+32,0), (+16,+12), (-16,+12), (-32,0), (-16,-12) pixels.
- A hex is 32 x 16 px, rows are 12 px apart. The map is 200 x 200 hexes.
- One floor tile covers 2 x 2 hexes. Its edges on screen are (48,-12) and (32,+24): bounding box 80 x 36, the known tile size.
- Roof tiles are drawn 96 px above the floor.
- Original map window 640 x 380; the interface bar takes the lower 100 px of 640 x 480.

### 1.2 The camera, worked out [DERIVED]
Let s = sin(elevation). Ground depth is squeezed by s on screen. For the hexes to be regular all six neighbours must be equally far:

    32^2 = 16^2 + (12/s)^2   ->  s^2 = 144/768 = 0.1875  ->  s = 0.4330  ->  elevation = 25.659 degrees

| Quantity | Value |
|---|---|
| Elevation above the horizon | **25.66 degrees** |
| Ground squeeze (sin) / height squeeze (cos) | 0.433 / 0.901 |
| Wall axis A on screen: rises to the right | 14.04 degrees; on the ground 30 degrees from screen-horizontal |
| Wall axis B on screen: falls to the right | 36.87 degrees; on the ground 60 degrees from screen-horizontal |
| Camera heading | 30 degrees off wall axis B, 60 degrees off wall axis A |

Checks, all consistent:
- A and B come out exactly 90 degrees apart on the ground (30 + 60).
- A regular hex 32 px across the flats is 36.95 px corner to corner; times 0.433 = 16.0 px high. Row spacing 3/4 x 16 = 12.
- [BL] found by eye elevation 25.54 (also 26.25 and 27 on single objects) and rotation -29.856, -29.765 and -30. [OB] says 25.7 (snippet).
- The walls at 30/60 degrees agree with a summary of a talk by Tim Cain, https://turbo-wiki.pages.dev/tim-cain/art/tiles-walking-and-projection (snippet; the page needs a login).

Oddity: a floor "square" is really 1.73 x 2.00 hexes on the ground (ratio 0.866), because hexes are regular and tiles are not.
Assuming square tiles gives contradictory angles, so 25.66 is the value to use.

The projection is **orthographic**: nothing gets smaller with distance. [BL] and other modding posts also use orthographic cameras.

### 1.3 Scale
- [MAN] p. 5-1: a hex is **one metre from side to side**. So 32 px = 1 m across the screen; 1 m of height = 28.8 px [DERIVED].
- Roof height 96 px = 3.33 m [DERIVED].
- A 1.83 m person at that scale is 53 px, 14 % of the 380 px view [DERIVED]. No measured sprite height was found. Floating text
  ends 60 px above the hex's top edge (68 px above its centre) = 2.36 m, which fits people drawn at or slightly above scale.

### 1.4 Visible area at 640 x 480 [DERIVED]
| View | Width | Ground depth | Hexes |
|---|---|---|---|
| 640 x 380 (bar visible) | 20.0 m | 27.4 m | about 20 across x 32 rows = 633 |
| 640 x 480 (no bar) | 20.0 m | 34.6 m | about 20 x 40 = 800 |

Scrolling: the view may not be centred further than 480 px sideways or 400 px up/down from the player [CE]: about 15 m and 29 m.

### 1.5 What a real 3D camera needs (70 units = 1 m = 1 hex)
Aim at the player's hex centre. V is the height of the picture plane at the player. V = 831 matches the original 380 px view;
V = 1050 matches the full 480 px and needs no room for a bar. Picture 16:9.

| Horizontal FOV | V | Distance | Height above ground | Horizontal offset | Width at player | Sees ahead / behind | Size at far / near edge |
|---|---|---|---|---|---|---|---|
| 15 | 831 | 5611 | 2430 | 5057 | 21.1 m | 16.2 / 11.9 m | 0.85 / 1.15 |
| 20 | 831 | 4189 | 1814 | 3776 | 21.1 m | 17.3 / 11.4 m | 0.79 / 1.21 |
| 15 | 1050 | 7089 | 3070 | 6390 | 26.7 m | 20.5 / 15.0 m | 0.85 / 1.15 |
| **20** | **1050** | **5293** | **2292** | **4771** | **26.7 m** | **21.8 / 14.4 m** | **0.79 / 1.21** |
| 25 | 1050 | 4210 | 1823 | 3795 | 26.7 m | 23.4 / 13.8 m | 0.74 / 1.26 |

Original for comparison: 1.00 / 1.00 at the edges. The upper picture edge still looks 20 degrees down at FOV 20, so no sky shows on flat ground.

## 2. Hiding roofs and walls

### 2.1 Roofs [CE] `object.cc`, `tile.cc`
- Each floor square has a separate roof square. When the player enters a square with a roof, a flood fill over the four side
  neighbours marks the **whole connected roof** as hidden. It is then not drawn at all: no fade, no hole.
- Leaving the roof restores that region. The test runs only when the player's square changes.
- A roof square can carry a "never hide" mark, which also stops the fill.
- Only the **player's position** counts, not the camera, the cursor or companions.
- Roofs that are not hidden still get the soft see-through hole of 2.2 where they cover the player (standing behind a house).
- A map has up to three elevations (count from general knowledge), and only the current one is drawn. Higher floors therefore never cover the player.

### 2.2 The "egg" around the player [CE] `object.cc`, confirmed by [FG] and [FO]
- An egg-shaped mask travels with the player, its bottom centre at the player's feet. Affected walls and scenery are blended inside
  it: clearest in the middle, solid at the rim. [FO] uses an ellipse with a clear core and a soft edge.
- Only **walls and scenery** take part, never people or items. Objects with their own see-through type (glass, steam, energy) are left out.
- Whether an object takes part depends on its orientation. In plain geometry: draw a line through the player's hex **parallel to the
  wall**; the wall is affected if it stands on the **camera side** of that line.

| Orientation mark | Line used | Affected when |
|---|---|---|
| Wall along axis A ("east-west", also "west corner") | parallel to A | on the camera side of A |
| Wall along axis B (default, "north-south") | parallel to B | on the camera side of B |
| "North corner" | both | on the camera side of A **or** B |
| "South corner" | both | on the camera side of A **and** B |

- End pieces of a wall run can carry a mark that keeps them solid when they are past the player on the other axis. That gives rooms clean ends.
- The mouse picks through the hole: a wall inside the egg does not catch the click.
- [CE], [FG] and [FO] agree on the four cases. The size of the original mask was not found (it is in the game's art file).

## 3. Movement

| Point | Rule | Source |
|---|---|---|
| Facing | six directions, clockwise NE, E, SE, SW, W, NW; turning is instant and free | [CE], [MAN] p. 4-10 |
| Path search | A*, 50 per hex, straight-line estimate on screen. **Outside combat each turn costs 10 more**, which gives straighter walks; in combat none. Up to 2000 nodes, 800 steps. Radioactive goo +400 (geckos +100) | [CE] `animation.cc` |
| Doors | the path goes through doors the walker can open, and opens them on the way | [CE] |
| Blocked on the way | the path is searched again from where the walker is; if none, the walk stops | [CE] |
| Cursor | hex outline snaps to the hex under the mouse (the caller and common description say red; the manual only calls it the hex cursor) | [MAN] p. 4-8, [CE] |
| Unreachable hex | after the mouse rests **250 ms**: a red X in the hex; a click there does nothing | [CE], [MAN] |
| Reachable, outside combat | nothing in the hex | [CE] |
| Reachable, in combat | the AP cost in white in the middle of the hex; red X when you cannot afford it | [CE] |
| Walk or run | click walks, Shift+click runs; the "always run" option swaps them; a second click on the same hex runs. Overloaded, sneaking or leg-crippled: walk only | [CE], [MAN] |
| Running in combat | no advantage and no penalty: 1 AP per hex | [MAN] p. 5-3 |
| New click while walking | outside combat the walk is dropped and restarts to the new hex | [CE], [MAN] |
| Reserve | Ctrl+click in combat keeps enough AP for the current weapon | [CE], [MAN] p. 5-3 |
| Crippled legs | one leg: 4 AP per hex; both: 8 AP | [CE] |

Outside combat everybody moves at the same time and freely, but always along hex centres. People mostly stand and "fidget": one random
visible standing character plays its idle about every 20/n seconds for n visible people (kept within 1 to 7 s, plus up to 3 s) [CE].
Wandering is done by each character's own map script telling it to walk to a hex: single short walks with pauses.
No common wander rule with numbers was found.

## 4. Combat

### 4.1 Derived numbers (whole-number division) [CE] `stat.cc`

    Action points    = 5 + Agility/2                     (manual: same)
    Overloaded       : minus (excess weight/40 + 1)
    Sequence         = 2 x Perception
    Armor Class      = Agility + armour + unused AP      (AP part only while it is somebody else's turn)
    Hit points       = 15 + Strength + 2 x Endurance
    Critical chance  = Luck %
    Melee damage     = max(1, Strength - 5)

All AP are refilled together at the start of a round. So a fighter who has not acted yet this round has the full AP on top of the AC.

### 4.2 AP costs

| Action | AP | Source |
|---|---|---|
| Move | 1 per hex | [MAN], [CE] |
| Punch, kick | 3 (better kicks 4, special moves 6 to 9) | [MAN], [CE] |
| Melee weapon | 4 | [MAN] |
| Ranged single | 5 | [MAN] |
| Burst | 6 | [MAN] |
| Aimed shot | +1; never with burst or explosive weapons | [MAN], [CE] |
| Reload | 2 (1 with the fast-reload weapon property) | [MAN], [CE] |
| Open inventory | 4, once, then do anything inside | [MAN] |
| Use item in hand, or on a target from the inventory | 2 | [CE] |
| Door, scenery, computer | 3 | [MAN], [CE] |
| Turn on the spot | 0 | [MAN] |

Sources differ on Quick Pockets: [CE] takes **2** off per rank (4 to 2). Fallout 1's rule may be another one; it was not checked.
Costs vary per weapon. Snippets from the Fallout wiki: 10mm SMG 5 single / 6 aimed / 6 burst, range 25 / 20, 10 rounds;
sniper rifle 6 / 7, range 50; combat shotgun range 22 / 18, 3 rounds. An attack never costs less than 1.

### 4.3 Hit chance [CE] `combat.cc`

    hit = skill
        + range term           (ranged and thrown only)
        - 10 x people standing in the line of fire (large creatures count twice)
        - 20 x (weapon's needed Strength - Strength), if positive
        + 20 if the weapon is "accurate"
        - target AC (changed by ammunition, never below 0)
        + body part penalty    (halved for melee and unarmed)
        + 15 if the target is a large creature
        + light term
        - 25 if the attacker is blind
        + 40 if the target is lying down or knocked out
        -/+ 20 for the player's enemies on easy / hard
    upper limit 95 %

Range term, with d = distance in hexes and P = Perception:

    e = d - m x (P - 2)  for the player;   e = d - m x P  for everybody else
    m = 2 normal, 4 "long range" weapon, 5 scoped
    scoped and d < 8: e = d + 8 instead (a penalty up close)
    e not below -2P
    term = -4 x e       (-12 x e if blind and e is positive)

A normal gun has no range penalty up to 2(P-2) hexes; each hex beyond costs 4 %, each hex nearer gives 4 %, at most +8P %.

Light on the **target**, only when the player attacks: up to 40 % light: -40; up to 60 %: -25; up to 80 %: -10; above: 0.

Body parts: torso 0, legs -20, arms -30, groin -30, head -40, eyes -60.

Where the manual disagrees with the engine:
- Manual: neutral range is exactly P metres. Engine: 2(P-2). At P 8 that is 8 against 12.
- Manual: darkness is -10 / -20 / -40 and applies to enemies too. Engine: -10 / -25 / -40, player only.
- Manual: cover gives graded penalties. Engine: people give -10 each; walls and scenery **block the shot completely** (red X).
The engine is what was played. The manual describes Fallout 1 as designed.

Shot not allowed (X at the cursor and a line in the log): out of ammo, out of range, too few AP, aim blocked, crippled arm(s), target dead.

### 4.4 The roll, criticals [CE] `random.cc`, [RE]

    r = random 1..100
    r <= hit : hit.   Critical if random 1..100 <= (hit - r)/10 + critical chance + body part penalty as a plus
    r >  hit : miss.  Critical miss if random 1..100 <= (r - hit)/10

- An eye shot thus adds 60 points to the critical chance. No criticals in the first game day; none of the player's critical misses
  take effect before day 6.
- Severity of a critical hit: random 1..100 (+ bonus) in steps 20 / 45 / 70 / 90 / 100 / above. It sets a damage multiplier and effects
  (knockdown, knockout, crippled limb, blind, armour bypass).
- Critical miss: random 1..100 - 5 x (Luck - 5), steps 20 / 50 / 75 / 95. For guns [RE]: nothing, lose the remaining ammo, drop the
  weapon, hit somebody else, weapon destroyed. Unarmed: lose the next turn, fall down, and so on.

Damage per round that hits: weapon roll x multiplier/2 (2 = normal), then ammunition, then minus Damage Threshold, then minus
Damage Resistance %. Armour bypass uses 20 % of both. Melee, unarmed and explosions push the target 1 hex per 10 damage.

A missed single shot is not lost: the line goes on past the target to maximum range. Another person on it is hit with a third of the
normal chance. A missed grenade lands 1 to d/2 hexes away in a random direction.

### 4.5 Burst [CE] `combat.cc`
N = rounds per burst, or what is left in the magazine.

    centre = N/3 (at least 1),  left = N/3,  right = the rest
    aimed  = centre/2 (at least 1)

1. One roll decides critical failure (the whole burst fails) or critical success (+20 to hit for all rounds).
2. Each "aimed" round rolls the normal hit chance against the target.
3. The centre rounds that did not hit then travel along the centre line to maximum range.
4. Left and right rounds travel along two lines through the hexes beside the target. If the target is **nearer than 4 hexes** the lines
   are aimed 3 hexes out, which narrows the cone. The manual says a very close target is "saturated"; that the side lines then
   mostly cross the target itself is inferred, not tested.
5. On a line, each person met takes rounds until one misses; the remaining rounds fly on to the next. A wall ends the line.
   At most 6 bystanders are hit. Each is rolled with its own hit chance, torso.

| N | aimed | centre | left | right |
|---|---|---|---|---|
| 3 | 1 | 0 more | 1 | 1 |
| 10 | 1 | 3 | 3 | 4 |
| 12 | 2 | 4 | 4 | 4 |
| 40 | 6 | 13 | 13 | 14 |

### 4.6 Start, order, joining, end [CE] `combat.cc`, `combat_ai.cc`, `scripts.cc`
- **Start**: the player attacks someone, or a character's script attacks (hostile and has noticed the player).
  The opening attack is carried out as the first act of the attacker's first turn.
- **First round**: attacker, then defender, then the player (if neither). Nobody else is in the list yet.
- **Joining**, at the end of each round: anyone on the same floor who was hurt last turn, was called in by a teammate that noticed,
  or has found an enemy. A joiner acts at once with full AP.
- **Later rounds**: sorted by Sequence, ties by Luck. Dead leave the list; knocked-out and withdrawing characters drop out for now.
- **Noticing**: sight 5 x P hexes with a clear view; otherwise hearing P hexes (2 x P during combat).
  Player in sneak mode: x 2/3; sneaking successfully: x 1/4.
- **Length**: one round = 5 seconds of game time.
- **The player's turn ends** with 0 AP, with the End Turn button or Space.
- **End Combat** (button or Enter) works only if no enemy still wants to fight; otherwise a log line refuses. An enemy stops wanting to
  fight when knocked out, fleeing, withdrawing, or when it has no enemy within noticing range.
- **Automatic end** after a round: one fighter left, or everybody left is on the player's team.
- Afterwards guns of survivors are reloaded, experience for the whole fight is given in one sum, and the cursor goes back to movement.

### 4.7 An enemy's turn [CE] `combat_ai.cc`
1. Too badly hurt, or below its courage limit in HP: run away from the enemy with all AP (run line overhead).
2. Use healing or drugs if needed.
3. Choose a target: usually whoever hit it last, else nearest / strongest / weakest by type.
4. Position by temperament: charge, keep near the leader (5 hexes), snipe (keep about 10 hexes), stay put.
5. Try to attack, repeating while AP last (at most 10 tries): no ammo - reload or search for some; out of range or view blocked - step
   closer; hit chance below its own minimum - walk just far enough to reach it; never possible - flee.
6. Burst instead of single by temperament (from "always" to "only at 95 %"). Aimed shots now and then, if Intelligence is high enough.
7. Leftover AP: position again. Nothing to do for a turn: withdraw from the fight.
It runs if it may spend at least half its AP on the move, otherwise it walks. Turns are played one after another, each finished before the next.

## 5. Text over heads and the message log

[CE] `text_object.cc`, `interpreter_extra.cc`, `combat_ai.cc`
- **Used for** short lines of people without a talking-head conversation, script remarks in passing, combat taunts (moving, running,
  attacking, hit in a certain body part, missed). The player never taunts. Taunts can be switched off.
- **Time on screen**: 3.5 s + 1.4 s per line. One line 4.9 s, two 6.3 s, three 7.7 s. A slider changes it.
- **Wrapping**: at 200 px width (6.25 hexes), at spaces, every line centred.
- **Position**: centred over the hex, bottom edge 60 px above the hex's top edge. If it would leave the screen: half a width left, then
  right, then lower beside the person. It is fixed to the **hex where the line began** and does not follow a walking speaker.
- **Outline**: 1 px black. No box behind it. No fade: it appears and disappears.
- **Several at once**: up to 20 in all; one per person (a new line replaces that person's old one). Different people may overlap.
  Taunts are only shown while no other text is up.

| Kind | Colour (8-bit RGB) |
|---|---|
| Normal | light yellow 255,255,90 |
| Warning (larger font, camera jumps to the player) | red 255,0,0 |
| Red / light red | 255,0,0 / 255,82,82 |
| Green / blue / white | 0,255,0 / 0,0,255 / 255,255,255 |
| Greys | 165, 123, 82, 66 (each equal in R, G, B) |

Taunts use a colour, outline and font from the character's behaviour type.

**Message log** (left of the bar): green 0,255,0, small font, 167 x 60 px, 100 lines kept, scrollable; each message starts with a bullet;
a short beep outside combat, at most every 0.5 s. It holds descriptions of things looked at, combat results
(who was hit where for how many points), refusals and experience.

**Sound** [CE] `game_sound.cc`: already judged from the **player**. Anything inside the view plays at full volume. Outside the view it is
full up to P hexes from the player, falls to a third at 2P, and stays there.

## 6. Interface worth echoing

- **Three cursors, right click changes**: movement (hex) - command (arrow) - targeting (red crosshair). Outside combat only the first
  two, unless a weapon was clicked [MAN] p. 4-8, 4-9.
- **Command cursor**: after 250 ms over an object an icon shows the default action, and the player's head turns to it. Hold the left
  button: a column of icons; move up/down 10 px per step; release to act. Contents [CE]:

| Object | Icons in order |
|---|---|
| Item | take/use, look, (container: inventory, skill), cancel |
| Person | talk (not in combat) or loot, push, look, use item on, use skill on, cancel |
| Player | turn, look, use item on, use skill on, cancel |
| Scenery | use, look, use item on, use skill on, cancel |

- **Targeting cursor**: after 250 ms the percentage beside the crosshair, or X. Enemy: white, X in red. Friend: orange 255,189,123, X in
  pale green 140,189,140. Object: grey.
- **Aimed shot window**: a wireframe of the target, each part with its percentage, "--" if impossible.
- **AP lights**: ten round lights over the weapon; green = AP left, yellow = free movement from a perk, all red in others' turns.
  More than ten are not shown.
- **Weapon button**: picture, mode name, AP cost lower left, bullseye lower right when aimed, ammo bar at the right. Right click changes the mode.
- **End Turn / End Combat**: a panel at the right end slides open with a sound when combat starts and shuts when it ends. Lights around it:
  green in your turn, red otherwise. Enter and Space are the keys.
- **Outlines in combat** (option): one colour for enemies and one for friends in clear view; people behind something within 5 x P hexes in
  a third colour; beyond that none. (Commonly red and green; the code only gives palette numbers, which were not decoded.) The person whose turn it is gets an outline while acting.
- **Wait cursor** while others act. The view may still be scrolled.

## 7. First proposal for Fallout 4

A design proposal from before the mode was built, kept for its reasons. The rules in force are in `rhi/classic/turns.h` and in
[DESIGN.md](DESIGN.md), section 6. The main differences: a step costs half a point; a burst is 3 rounds; an aimed shot gets 20 per cent more
before the part of the body is counted; the cutaway goes by whole objects, not by an ellipse.

### 7.1 Space and camera
- **Hex: 70 units across the flats** (1 m). Row spacing 60.6, side 40.4. A 128-unit person is 1.83 hexes tall, the same as 53 px on a
  32 px hex, so the old proportions hold without scaling. Make it a setting from 64 to 80; test doorways and stairs.
- **Grid**: one neighbour axis along world north. Then walls built north-south and east-west lie on the grid as in the originals.
  Add a height to every hex: several per column for floors and stairs.
- **Camera**: elevation 25.66, heading 30 degrees off north, FOV 20 horizontal, distance 5293, aimed at the player's hex.
  Turn in **90-degree steps**: walls keep the 30/60 look every time. Free turning on a held button.
  Zoom V from 830 to about 2100 by distance, FOV fixed.
- At 25.66 degrees a 3.3 m wall hides 6.9 m of ground behind it. Offer 35 and 45 degrees as well, and judge by eye.
- The camera stands about 68 m behind the player horizontally. Everything between (houses, hills, trees) must be opened,
  and detail levels, loading and streaming must follow the player, not the camera.

### 7.2 Opening up
1. **Floors above**: hide everything whose bottom is above the player's floor + about 180 units, for the connected building or interior the
   player is in. This is the roof rule and the "one elevation only" rule together. Follow the player's floor with some hysteresis on stairs.
2. **Walls**: take part when they stand on the camera side of a line through the player parallel to the wall. Fade inside an ellipse on
   screen round the player. Start with 4 hexes wide, 1.6 body heights high, clear core 60 %, soft rim; tune by eye.
3. Corners: "either side" for the far corner, "both" for the near one. Never fade people or items.
4. Outside, buildings between the camera and the player get the same ellipse, also through roofs.
5. In combat give the acting enemy a second ellipse. (The originals do not; [FO] has a second slot.)
6. Hidden parts should still cast shadows and block light for ray tracing, or interiors turn into daylight. Mouse picks ignore them.

### 7.3 Turn rules
- **AP = 5 + Agility/2**: AG 1: 5, 2-3: 6, 4-5: 7, 6-7: 8, 8-9: 9, 10-11: 10. Keep it as our own counter: FO4's own AP is a different, larger scale.
- **Sequence = 2 x Perception**, ties by Luck.
- **AC = Agility + min(30, ballistic resistance/10) + unused AP.** Small on purpose, since FO4 armour already cuts damage.
- **Start**: a hostile actor within 5 x P hexes with a clear view, or within P hexes without; or the player attacks. With FO4's own
  detection state as an extra condition. Upper limit setting, start with 25 hexes (1750 units), so that combat only runs when enemies are near.
- **End**: after a round with no hostile in noticing range, or by button if nobody wants to fight.
- Game time during turns: one round = 5 s.

| FO4 weapon | Single | Aimed | Burst/auto | Rounds in burst |
|---|---|---|---|---|
| Unarmed | 3 | 4 | - | - |
| Knife, baton, sword | 4 (3 light) | 5 | - | - |
| Sledge, super sledge | 5 | 6 | - | - |
| Pistol | 5 (4 light) | 6 | 6 | 6 |
| Rifle, laser/plasma rifle | 5 | 6 | 6 | 8 to 10 |
| Bolt action, gauss, scoped | 6 | 7 | - | - |
| Shotgun | 5 | 6 | 6 | 3 shells |
| Minigun, gatling laser | - | - | 6 | 25 to 40 |
| Flamer | - | - | 6 | continuous cone |
| Missile, Fat Man | 6 | - | - | - |
| Grenade, mine | 4 | - | - | - |

Move 1 per hex, reload 2, stimpak or item 2, Pip-Boy 4, door/terminal/container 3. Crippled leg 4 per hex, both 8.

### 7.4 Hit chance with FO4 data

    (which stat and perk goes with which weapon is from memory: check against the game's perk records)
    skill = 35 + 3 x stat + 10 x perk rank           (15 more for legendary or special bonuses, if wanted)
      stat / perk: rifles Perception / Rifleman; pistols Agility / Gunslinger; automatic Agility / Commando;
                   heavy Strength / Heavy Gunner; melee Strength / Big Leagues; unarmed Strength / Iron Fist;
                   thrown Perception / Demolition Expert
    e   = d - m x (P - 2),  not below -2P            (m = 2 normal, 3 long barrel or short scope, 4 long scope)
    hit = skill - 4e - AC - 10 x people in the line - light + body part
          + 40 if the target is down,  limits 5 .. 95
    d in hexes = distance / 70.  Beyond the weapon's own maximum range: no shot (X).
    light: use the game's light level on the target: 0 / -10 / -25 / -40

Examples, target AC 8, normal light:

| Shooter | Distance | skill | -4e | hit |
|---|---|---|---|---|
| stat 5, rank 0, P 5, rifle | 6 hexes | 50 | 0 | 42 % |
| same | 12 | 50 | -24 | 18 % |
| same | 2 | 50 | +16 | 58 % |
| stat 8, rank 3, P 8, rifle | 12 | 89 | 0 | 81 % |
| same with long scope (m 4) | 25 | 89 | -4 | 77 % |

A new character is weak, as in the old games. If that annoys, raise 35 to 45 and count P instead of P - 2.

Partial cover, which FO4 can see and the old engine could not: cast 5 rays (head, chest, both sides, legs). None free: no shot.
Otherwise -10 per blocked ray.

### 7.5 Playing an attack without VATS
- Roll first, then fire one real shot with the normal animation. On a hit aim at the body part; on a miss aim beside the silhouette, so the
  bullet flies on and can strike others. Damage must then come from our result, not from a second chance roll by the game.
- Burst: split rounds as in 4.5, aim each real round along its line. At 10 rounds a second a 10-round burst lasts one second.
- Pause about 0.4 to 0.6 s after each attack before the next command. Finish one actor completely before the next starts.
- Criticals: use the roll in 4.4 with FO4's critical damage; do not touch the VATS critical meter.

### 7.6 Text, sound, controls
- Text at 3.5 s + 1.4 s per line, or as long as the voice line if longer. Light yellow, black outline, no box, wrap at 6.25 hex widths
  (about 440 units at the player's distance), bottom edge about 25 units over the head. Unlike the originals, **follow the head**.
  One per person, 20 in all; push overlapping ones apart.
- Font height at least 1.4 % of the picture height for 4K (30 px).
- Sound: listener at the player's head, as the originals judged it. For left and right use the **camera's** heading, so that a sound on the
  right of the picture comes from the right.
- Keep: right click changes the cursor, 250 ms rest before numbers show, AP number in the hex, red X, Ctrl to reserve AP, Space ends the
  turn, Enter ends combat, hold-click icons, ten AP lights, the sliding panel. All art and sounds must be our own.

## 8. Open
- Size of the original egg mask, and measured sprite height of a person.
- Fallout 1's own values where they differ from Fallout 2 (Quick Pockets, skill start values, first-round order).
- A common wander rule with numbers; full weapon table.
- FO4 side: whether 70-unit hexes pass all doorways; real maximum ranges of FO4 weapons in units.
