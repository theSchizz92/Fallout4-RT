# Classic mode: speech over heads, conversations, overlay drawing, HUD parts

Research notes. Sections 0 to 7 were written before anything was built; section 8 says what was found when it ran.
Where this note and [DESIGN.md](DESIGN.md) differ, DESIGN.md is right: it describes what was built. Some of the documents named here
belong to the renderer project and are not published.
Addresses are for the 1.10.163 executable, base 0x140000000 (in the DLL: `Exe() + (address - 0x140000000)`).

Marks: **C** = CONFIRMED: source read AND the executable's code disassembled, or a cross-reference found in it.
**S** = read in our source tree only (which was matched to the executable; not disassembled again here). **G** = GUESS.

"Value" of a setting = the address of the value itself (setting object + 8).

## 0. Recommendations in short

1. Speech: change three game functions (ShowSubtitle, HideSubtitle, KillSubtitles) to report to one new DLL export at
   their entry. ShowSubtitle's entry is before all tests of settings, distance and priority. In our mode it returns
   at once after the report, so the game's own subtitle never appears.
2. Heads: `GetLookingAtLocation` (virtual slot +0x3d8), sampled on the main thread before drawing starts, projected
   with our own unjittered view-projection matrix.
3. Conversations: dialogue camera off through one byte (0x143796150), dialogue zoom function 0x140eb91e0 made to answer
   "done" (**otherwise conversations may hang**, see 3.3), and the "looking at" result written by us.
4. Drawing: one overlay in the layer with two passes inside `F4RHI_FgHudless`: ground lines before the HUD-less copy,
   text and panels after it.
5. HUD: push our own mode name on the HUD's mode stack. Parts that do not know the name hide themselves; no saved
   setting is touched.

## 1. Subtitles

### 1.1 Data (C)
- SubtitleManager pointer: `0x1458d0ae0`. +0x08 array of SubtitleInfo (data +0x08, count +0x18), +0x20 current speaker
  handle, +0x28 event source of the HUD's subtitle event. Lock (read/write) `0x145adc4b8`: lock for write 0x141b109b0,
  unlock 0x141b10c00.
- SubtitleInfo, 0x20 bytes: +0 speaker handle, +8 text (fixed string), +0x10 TESTopicInfo*, +0x18 priority, +0x1c
  squared distance.
- Fixed string to `const char*`: `0x141b41fe0 (rcx = address of the string) -> char*` (0x141b42900 is identical).

### 1.2 Functions (C)

| Function | Address | Signature |
|---|---|---|
| ShowSubtitle | 0x1412b2f70 | rcx manager, rdx TESObjectREFR* speaker, r8 const fixed string& text, r9 TESTopicInfo* (may be null), [rsp+28] bool spoken to player |
| HideSubtitle | 0x1412b3220 | rcx manager, rdx speaker |
| KillSubtitles | 0x1412b3310 | rcx manager |
| UpdateSubtitles | 0x1412b33e0 | rcx manager; from PlayerCharacter::Update at 0x140e9da67 (main thread) |
| ApplyDistanceCheck / DisplayNextSubtitle | 0x1412b3750 / 0x1412b3530 | internal |

ShowSubtitle first returns for a null speaker or blank text, THEN tests the subtitle settings (value bytes: dialogue
0x143809e40 when the dialogue menu is open, general 0x143809e28 otherwise) and the speaker in a dialogue.
**A report placed at its entry gets every line whatever the settings say.**

Callers of ShowSubtitle (call instructions, C):

| Call | In | Covers |
|---|---|---|
| 0x140d93ac6 | Actor sound callback 0x140d92c60 | main path: greetings, barks, scenes, answers; when the voice is ready |
| 0x140d92c23 | Actor::VoiceSoundFunctionEx 0x140d928f0 | lines without a sound to wait for |
| 0x140da9c7d | Actor::UpdateVoiceTimer 0x140da9af0 | late show for long player lines |
| 0x1403ee9a9 | TESObjectREFR::VoiceSoundFunction 0x1403ee470 | speakers that are not actors |
| 0x1403ef082 | SayForceGoodbyeGreetingToPlayer 0x1403eef10 | forced greeting / goodbye |

HideSubtitle has 14 call sites: voice timer run out, line stopped or faded (0x140da8ed0, 0x1403f8220, 0x1403f8390),
death (0x140d98580). KillSubtitles: loading menu 0x1400fb180, 0x140da8ed0, player 0x140ebd5d0.

### 1.3 Start, length, end
- Actor +0x38c = seconds left (-1 = nothing), +0x390 = total length (C). Written from the sound's length (ms x 0.001,
  `0x141ac8600 (handle*)`) BEFORE ShowSubtitle runs, so both can be read inside our report. Without a sound the length
  is max(20, characters) x fSubtitleSpeechDelay (value 0x14371b1e0).
- Non-actor speaker: extra data "say to topic info" +0x48 = seconds left (S).
- End = HideSubtitle for that speaker, or our own clock (total + about 0.5 s) if it does not come.
- Order of trust: HideSubtitle, then our clock, then speaker unloaded.

### 1.4 Distance and camera
- Vanilla shows only ONE line at a time: priority 3, or the PLAYER within fMaxSubtitleDistance (value 0x143809e58, 1500)
  of the speaker. The distance uses the player's position (0x145aa4388), never the camera (C).
- No reference to PlayerCamera (0x1458ceb28) in the speech decision functions, except 0x140d928f0, which only asks
  "first person?" for the kind of sound (C). A high camera does not stop lines from being said.
- Our mode needs its own limit for the overhead text: distance to the player, loaded, on a shown floor.

### 1.5 What does not reach ShowSubtitle
- The player's generic answers, topic subtypes 0x71 to 0x74 (S).
- Radio lines while a radio scene runs (S; radio path 0x140cc2340 / 0x140cc1e00). Vanilla has no radio subtitles either.
- Holotape scenes are spoken by the player's own Actor (S): the text would hang over the player. That is acceptable.
- Fallback for polling: text of an actor's current line `0x140e3a0f0 (process) -> const fixed string&`, is talking
  `0x140e3b300 (process)`; process = Actor +0x300 (C).

### 1.6 Change to make
Sources: ShowSubtitle in `src\f4staging\f4blk_1412b0000_2_f4.cpp`; HideSubtitle and KillSubtitles in
`src\f4staging\f4blk_1412b0000_3_f4.cpp`. Look the export up once, the way `F4RHI_FgHudless` is looked up in
`f4blk_140d30000_c_f4.cpp`. Proposed:

    extern "C" int F4RHI_ClassicLine(int stage /*0 show, 1 hide, 2 all gone*/, void* speaker,
                                     const char* text, void* info, int toPlayer);   // 1 = mode is on, game returns

- On entering the mode call KillSubtitles once. HideSubtitle may still run its own body (its list is empty).
- The export copies into its own locked queue (handle, form ID, text, start, length, to-player flag) and returns. It
  must not keep the pointers, wait, or call game functions that take the subtitle lock.
- Thread: not proven to be one thread. Calls come from actor updates and the player's update, and the game itself locks.
- Text encoding not checked: accept as UTF-8 if it is valid, else Windows-1252 (G).

## 2. Heads and projection

- `NiPoint3* GetLookingAtLocation(rcx this, rdx NiPoint3* out)`: virtual slot 123 (+0x3d8). TESObjectREFR 0x140401df0,
  Actor 0x140d97fe0, PlayerCharacter 0x140eb5c30 (C, from the vtables). Head part, then head node, then body, then
  position + about 0.9 x height; it also works without a 3D model. Call it through the vtable. Add about 20 to 25 units.
- Head node: `0x140e78520 (rcx = process) -> NiAVObject*` or null; world position +0xa0 / +0xa4 / +0xa8 (C).
- Loaded: virtual +0x460 Get3D() (null = not loaded) (C).
- Fields of a reference (C): flags +0x10 (bit 11 disabled, bit 5 deleted), form ID +0x14, type +0x1a (0x41 actor),
  reference count +0x28, cell +0xb8, angle +0xc0, position +0xd0.
- vtables (C): TESObjectREFR 0x142c87ae8, Actor 0x142d3f3b8, PlayerCharacter 0x142d438e8.
- Keep handles, never pointers, between frames. Get handle `0x140411410 (rcx ref, rdx uint32* out)`. Resolve
  `0x14000ac90 (rcx uint32* handle, rdx ref** set to 0 beforehand) -> bool`, which takes a reference; give it back with
  `lock dec [ref+0x28]`, and if the low 10 bits are then 0 call entry 1 of the vtable at ref+0x20. Null handle value is
  stored at 0x1438cce04, the player's handle at 0x145aa4390 (C).
- Projection: use our own matrices, `ReadCameraCache()` / `ClipToWorld()` in `rhi\f4rhi.cpp` (about 3795-3850, 3462):
  subtract the position offset, multiply, reject w <= 0. They match the picture that was drawn.
- The game's own: NiCamera::WorldPtToScreenPt3 0x141badab0 (camera, point, x, y, z, tolerance) (C). It uses |w|, so
  points behind the camera look valid. Not recommended.
- When: main thread, simulation finished, drawing not begun: the `F4RHI_ReflexMark(2)` call in Main::OnIdle 0x140d38e60.
  The DLL returns early there when Reflex and frame generation are off, so put our call before that test. At
  `F4RHI_Frame` the nodes may already belong to the next frame.
- Hidden heads: do not hide text behind walls; hide it when the speaker is on a floor that is cut away.

## 3. Conversations

### 3.1 Data (C)
MenuTopicManager pointer `0x1458ceb30`: +0x14 speaker handle, +0x18 last speaker, +0x3c centre point, +0x4c menu open,
+0x4d shut menu, +0x4e can skip, +0x55 allow input, +0x56 third-person camera ready. UpdateSpeaker 0x140ca32e0 (called
from RunActorUpdates 0x140f0c0d0), Initialize 0x140ca29a0, SpeakerShutMenu 0x140ca3f50.

### 3.2 Dialogue camera (C)
PlayerCharacter::TryDialogueCamera 0x140ea3060 is the only caller of PlayerCamera::StartDialogueMode 0x14124ac60 and
returns false at once when the value byte **0x143796150** (bDialogueCameraEnable) is 0. Write 0 while the mode is on.
It is a saved option of the player's (option screens 0x140bc2040, 0x140bc3910): put the old value back on leaving the mode and
while the pause menu is open. If a dialogue camera is already running on entry, call StopDialogueMode 0x14124ad90
(camera, bool to first person). Camera state 12 = dialogue; test 0x14124e7f0 (camera, state).

### 3.3 Dialogue zoom: may hang a conversation
`bool PlayerCharacter::UpdateDialogueMenuFOV(rcx player, dl close)` 0x140eb91e0 (C) moves the world field of view
(PlayerCamera +0x168) a step per call and returns true only when the target is reached exactly.
- BGSSceneActionDialogue::UpdateAction 0x1405997e0 calls it with close = 0 (0x140599e45, 0x140599f66; calls C). In the
  branch for a player's action that found no line to say (it only turns to a target), a status bit of the action (+0x14,
  value 2) is set only if the dialogue camera is running OR **this function returns true** (S). That the bit means
  "finished", so that the scene waits for it, is inferred, not followed further. The call for a line being spoken
  ignores the result.
- PlayerCharacter::Update calls it with close = 1 (0x140e9d59f) every frame while the dialogue menu is shut. Only when
  the default value is reached does it set "shut menu" (+0x4d).
- So: a camera of ours that writes +0x168 every frame with another value keeps this function from ever finishing: the scene may hang and the menu manager is never told to shut.
- Fix: in our mode return true at the top without touching +0x168; for close = 1 also do what the normal end does (reset
  the change rate, set +0x4d). Source: `src\f4staging\f4blk_140eb0000_9_f2.cpp`, about line 134. The camera work should
  do the same, or take its field of view from somewhere other than +0x168.

### 3.4 Answers need "looking at the speaker" (C)
- Buttons are enabled when camera state is 12, or the picker's dialogue reference is valid. Then
  0x1412b9da0 (bool) -> SetIsLookingAtSpeaker 0x14126bc80 -> input context, HUD mode, menu enabled.
- Showing them (0x1412ba0f0; hide 0x1412ba200) also needs `0x140daa4c0 (player, speaker, 3)`. It reads a result cached
  for some time in the two actors' knowledge of each other; no camera is involved. That it means line of sight between
  the two is a GUESS.
- With a high camera the picker finds the ground, so we write its result ourselves, right after the game's
  PlayerCharacter::UpdatePickRef 0x140eb3980 (call at 0x140e9e0ed in PlayerCharacter::Update, main thread):
  `0x1409de0b0 (rcx caster, rdx data*, r8 NiPoint3*)`, caster pointer at 0x1458e2b30.
- Data, 0x28 bytes: +0 activate handle, +4 magnetism, +8 telekinesis, +0xc dialogue handle, +0x10 object, +0x18 object
  of the shape cast, +0x20 collision group.
- Conversation open: activate = dialogue = speaker's handle (manager +0x14). Otherwise: the thing under the mouse.
- 0x1409de0b0 has no caller in the executable (inlined elsewhere), but its body is there (disassembled).
- Two more jumps to 0x140eb3980 come from 0x140cbd710. Safest is a change at the end of the function itself.

### 3.5 Leaving, answers, turning
- A conversation ends by the PLAYER's distance to the scene centre (0x140d91410; settings 0x14371b550, 0x14371b558,
  0x14371b598) and resumes only if the activate handle is the speaker (S). Not the camera.
- Answer: `0x140ca3160 (rcx manager, int 0..3)` (C), main thread. The game's four-way menu keeps working, so leave it in
  the first version; our own list of four can call this later. Skip a line: 0x140ca2e30.
- The player's body turns to the speaker by itself (0x140ea2360 start, 0x140ea2710 update). Keep it; our camera must not
  follow the player's yaw.
- The menu's own cursor look (0x14126b8c0, setting value 0x143805f68) turns the camera at screen edges: set 0.
- Combat: hold a conversation back while our combat is on.

## 4. Drawing

### 4.1 What we have
Line numbers in `rhi\f4rhi.cpp` have moved since; search by name.

| Part | Where | Useful? |
|---|---|---|
| Options menu | `rhi\options\options_menu.inl` | no: a separate window on top, not in screenshots or exclusive full screen |
| Frame counter | `campath::Counter`, `rhi\camera\path.inl` (called at `rhi\f4rhi.cpp:4257`) | example of GDI into a texture; an opaque box, off under HDR |
| HDR output pass | `rhi\hdr\hdr_out.inl` (HdrOutReady, HdrOutDraw) | the pattern to copy: compile, draw with `g.device11` / `g.context11` under `ContextState11` (`f4rhi.cpp:6447`) |
| Before the menus | `F4RHI_FgHudless(int background)`, `rhi\f4rhi.cpp:7103` | the place to draw |

`F4RHI_FgHudless` is called by Main::DrawWorld_And_UI 0x140d3cbe0 (`src\f4staging\f4blk_140d30000_c_f4.cpp:317`) after
the world, DLSS / ray reconstruction, tone mapping, colour tables and anti-aliasing, just before the menus and HUD
(0x142043a80).

### 4.2 Design
New `rhi\classic\overlay.inl` plus a shader header, using the layer's D3D11-style interface like HdrOutDraw. No separate
DX12 queue or pipeline code.

**Pass A, ground (before HdrOutBeforeMenus and the frame generation copy).** It belongs to the world, so it must be in
the picture that frame generation moves.
- Bounded full-screen pass. Rebuild the world position from saved depth, find the hex cell from world x/y, draw lines
  analytically with derivatives (sharp at any resolution, no geometry).
- Draw only where the pixel's height is within a tolerance of that cell's floor height (small table from the grid) and
  the surface faces up. Walls, other floors, furniture and characters are then left out; stairs and slopes follow.
- Path, reachable area, target hex: a state per cell in the same table.

**Pass B, text and panels (after those copies, before the menus).** Frame generation then treats it as interface, and
the game's menus stay on top.
- Glyph atlas made at start from a system font (GDI is already linked), as a distance field, so one atlas serves every
  size; outline in the pixel shader; one dynamic vertex buffer; premultiplied alpha; one or two draws for everything.
- 20 heads x about 80 characters = 1,600 quads: small. No cost was measured.
- Speech, AP cost at the path's end, hit chance at the cursor, AP bar, combat log and turn order use the same batch.
- Push overlapping texts apart vertically, nearest to the player last. Wrap at about 30 characters.

### 4.3 Details that matter
- After DLSS and ray reconstruction: no ghosting, output-size sharpness.
- HDR: the back buffer is a 16-bit float picture in a 2.2-power signal where 1.0 = interface white. Ordinary colours
  work in both cases; no branch needed.
- Depth: main depth target 1 is at render size with DLSS. Interface models may clear it before the menus
  (`frame_generation.md` 4.2). So **copy depth and matrices** at the point where FgTake already does (`f4rhi.cpp:6856`,
  DlssHdrUpscale stage 0), also when frame generation is off. Pass A reads the copy with the unjittered matrix plus the
  frame's jitter.
- The cutaway changes depth: pixels opened by the clip must have the depth of the floor below, or the hexes stay on the
  removed roof. With the per-pixel clip this follows if the depth pass is clipped too.
- Skip when `background != 0`, while loading, and in full-screen menus. Menu test: `0x142042160 (UI*, const fixed
  string&) -> bool`, UI pointer 0x1458d0898 (C).
- Thread: main thread when `background == 0`. Game data (heads, names, AP) come from the snapshot of section 2, not from
  live objects.

## 5. HUD

### 5.1 The switch (C)
- Mode stack: push `0x140ae1ff0 (const fixed string*)`, pop `0x140ae2030 (same)`, set/clear `0x140ae2070 (same, bool)`.
  They send a UI message, handled in HUDMenu 0x141279160. Fixed string constructor 0x141b41d40 (string*, const char*).
- The LAST mode decides. A part shows only if its own list has that name (0x140a4f390). Our own name, for example
  "ClassicMode", is in no list: every part hides. When the game puts its own mode on top, that one applies as usual.
- HUDMenu: parts +0xF0 (inline from +0xF8), mode stack +0x200 (count +0x210). It is rebuilt after loading: test each
  frame that our name is there and push it again. Main thread. Pop it on leaving.
- Keep a part: add our name to its list. Lists are static {pointer, count, rule}; each is filled on first use, so
  enlarge it before the HUD is built, or call `0x140a4eff0 (part + 0xC8, {pointer, count, rule}*)` on a live part (S;
  no callers in the executable). Copy the old names and add ours.

### 5.2 Part, list and advice
List functions return the static {pointer, count, rule}. Assignment C = the call was seen in the part's constructor.

| Part | List function | Count | In our mode |
|---|---|---|---|
| Crosshair | 0x140a4f6e0 (C) | | hide |
| Activate prompt, quick container | 0x140a4fb10 (C) | | hide; our own label at the mouse |
| Compass | 0x140a4f650 (C) | 4 | hide |
| Enemy health bar (top) | 0x140a4f7a0 (C) | | hide; hit chance and health at the cursor |
| Action points | 0x140a4f570 (C; the fatigue warning uses it too) | 7 | hide in combat; ours |
| Player health | 0x140a4f520 (C) | 8 | keep |
| Radiation | 0x140a4fac0 (C) | | keep |
| Ammunition | 0x140a4f600 (C) | | keep |
| Explosives, power armour battery warning | 0x140a4f860 (C) | | keep |
| Active effects | 0x140a4f5c0 (C) | | keep |
| Experience | 0x140a4f7e0 (C) | | keep |
| Messages / objective updates | 0x140a4f9b0 / 0x140a4fa40 (C) | | keep |
| Floating quest markers | 0x140a4f8a0 (C) | | optional; that they project with our camera is a GUESS |
| Directional hits | 0x140a4f760 (C) | | hide |
| Hit indicator | 0x140a4f930 (C) | | hide |
| Subtitle | 0x140a4fb90 (C) | | hidden, and empty anyway |

- Power armour has its own HUD menu with its own compass (0x140a4f9f0, C). How it reacts to our name was not traced.
- Single switches exist as value bytes, but they are saved preferences, so not recommended: crosshair 0x143782760,
  compass 0x14375f3c0, floating markers 0x1437825b0 (C); quest markers 0x143782598, messages 0x1437664c8 (G).
- Do not use the console's menu toggle for play: it also hides the dialogue menu.

## 6. Not settled
- Which threads call ShowSubtitle (assume several). Text encoding.
- What 0x140daa4c0 needs in play (section 3.4): the answers may stay hidden when it is false.
- Radio lines and the player's generic answers have no text hook.
- Effect of an unknown HUD mode name in power armour.
- Real cost of the overlay. Nothing here has been tried in the game.

## 7. First tests
1. Log only: export with stage, form ID, length. Walk through a settlement with subtitles off in the options: lines must
   still arrive, and each must end.
2. Conversation with byte 0x143796150 = 0 and the zoom change: line starts, answers can be picked, menu shuts, the field
   of view stays ours.
3. Same conversation, camera far away and turned; then behind a wall.
4. Push the mode, load a save, open the Pip-Boy, enter power armour, leave the mode: the HUD must come back complete.
5. Overlay with HDR on and off, DLSS on and off, frame generation on: text sharp, no trails, hexes not on walls.

## 8. Built and tried (`rhi\classic\floattext.inl`)
What the sections above left open, answered in the game:
- ShowSubtitle, HideSubtitle and KillSubtitles are hooked at their entry (`detour::Entry`). Lines arrive on several job threads, with the dialogue
  and general subtitle settings on or off. HideSubtitle also comes for people who said nothing (some 20 times at a load): it only ends a line that is there.
- A conversation from above works: greeting, four answers, answer, reply, end. The answers need the picker's result: the call at 0x140eb3ab4 is
  replaced and names the speaker while the menu is open or the two are in one scene (`floattext::TalkPick`). Whoever puts a mouse ray in that
  place must ask `TalkPick` first.
- The answers stay hidden when the two cannot see each other (seen once, the player set down in the scenery): 0x140daa4c0, as section 3.4 says.
- 0x140eb91e0 (dialogue lens) was never called in the conversations tried; its hook is there and untested.
- UI +0x1e0 stays 0 in a conversation and is 1 in the pause menu and the Pip-Boy: "no text while it is above 0" is enough.
- HUD parts: 0x140a4f390 (HUDModes, `this` = part + 0xc8, result byte +0x1c) is hooked and answers "not visible" for the parts we name by their
  function table. Pushing and popping a mode name of ours makes every part ask again. No saved setting is written.

| Part | Function table | Bit of F4RHI_CLASSIC_HIDE |
|---|---|---|
| Crosshair | 0x142d150f8 | 1 (default) |
| Compass | 0x142d14528 | 2 |
| Directional hits | 0x142d1d608 | 4 |
| Hit marker | 0x142d1d348 | 8 |
| Enemy health | 0x142d15478 | 16 |
| Activation prompt, quick container | 0x142d185a8, 0x142d192c8 | 32 |
| Floating quest markers | 0x142d15cd8 | 64 |

Only bit 1 was looked at in the game.
