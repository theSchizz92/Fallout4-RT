# Classic mode: camera, input, audio listener

Reference: Fallout4.exe 1.10.163, image base 0x140000000. Run time address = exe base + (address - 0x140000000).

**How each address is known**
- **C** = confirmed: the disassembly of the reference exe and/or the decompiled function at that address was read.
- **CS** = confirmed slot: the 8 bytes at that address in the reference exe were read and hold the function named.
- **G** = guess or reasoning. Do not call or patch without checking.
- This note was written before the mode was built: all of it is reading. What was built from it is in `rhi/classic/camera.inl`;
  hooks 1 to 5 (but for the horse camera, 1e) are in use there.
- Where this note and [DESIGN.md](DESIGN.md) differ, DESIGN.md is right: it describes what was built. Some of the documents named here
  belong to the renderer project and are not published.
- The executable may be a modified build. Before patching a slot, compare its content with the address below, log a mismatch, and
  chain to whatever is there.

## 1. Recommended hooks (summary)

| # | What | Where | Original | Thread |
|---|---|---|---|---|
| 1a | camera update, ThirdPerson (8) and Animated (7) | slot 0x142d07a90 CS | 0x141251020 | serving thread |
| 1b | same, Dialogue (12) | slot 0x142d07b50 CS | 0x140839530 | serving |
| 1c | same, Furniture (9) | slot 0x142d84360 CS | 0x1412461e0 | serving |
| 1d | same, Bleedout (11) | slot 0x142d844b0 CS | 0x1412426c0 | serving |
| 1e | same, Horse (10), unused in this game | slot 0x142d83d10 CS | 0x141251020 | serving |
| 2 | SetFreeRotationMode, no-op while on | 0x142d07ad0, 0x142d07b90, 0x142d843a0, 0x142d844f0 CS | 0x1412520f0 | serving |
| 3 | player input | slot 0x142d491f0 CS | 0x140f443b0 | serving in play, main in menus |
| 4 | listener position | slot 0x142e09d68 CS | 0x141af55f0 | audio |
| 5 | listener orientation | slot 0x142e09d70 CS | 0x141af56e0 | audio |
| 6 | activation pick (optional) | call at 0x140eb3ab4 C | 0x1409de450 | serving |

Signatures (x64 calling convention, `this` in rcx):
```
void Update(TESCameraState* state, BSTSmartPointer<TESCameraState>& nextState);      // 1
void SetFreeRotationMode(ThirdPersonState* state, bool on, bool modifyRotation);     // 2
void PerformInputProcessing(PlayerControls* self, const InputEvent* queueHead);      // 3
void SetPosition(BSXAudio2AudioListener* self, const NiPoint3* position);            // 4
void SetOrientation(BSXAudio2AudioListener* self, const NiPoint3* front, const NiPoint3* top); // 5
void UpdatePickRef(ViewCaster*, bhkWorld*, const NiPoint3& origin, const NiPoint3& dir, unsigned group); // 6
```
Hooks 1 to 5 are plain vtable slots: no code bytes change. The module already patches slots (rhi\f4rhi.cpp,
rhi\lighting\ggx_hook.cpp). Hook 6 is an E8 call and needs a target within 2 GB, or a rebuilt function.

Data writes while the mode is on: PlayerCamera+0x1a4 = 0 each frame; int 0x143796150 = 0 (dialogue camera off; restore on
leaving); PlayerCamera+0x168 = our lens; SceneGraph custom near (section 4). Calls: RegisterCursor / Unregister (section 6).

## 2. Globals (all C, pointers unless noted)

PlayerCamera 0x1458ceb28; player 0x145aa4388; second player pointer used by the camera code 0x1459d6fd0; TES 0x145aa4288;
world SceneGraph 0x145aa4358 (+0x140 = world NiCamera*); Main 0x145aa4278; UI 0x1458d0898; UIMessageQueue 0x1458d0ac8;
PlayerControls 0x1459da218; MenuControls 0x1458d0ad8; MenuCursor 0x145a67210; ControlMap 0x1459da210;
BSInputEventQueue 0x145a5fa60; BSInputDeviceManager 0x145a5f668; ViewCaster 0x1458e2b30; VATS 0x1458e2a30;
frame delta floats 0x145b5b6d0 (scaled), 0x145b5b6d4 (real); screen w/h 0x146541f70 / 0x146541f74.
Player: +0xc0 angles (radians; z = heading), +0xd0 position. Eye height above the feet:
`float 0x14124a040(PlayerCamera*)` C (120 units when it has no better value).

## 3. Camera

### Order in a frame (C)
In play the player, the input and the camera run on the JobListManager **serving thread**, not on the main thread.
1. Main::OnIdle 0x140d38e60 (main) wakes it (0x140cbcf70).
2. Job 0x140cbe2c0: actors → OnIdle_PollControls 0x140d39d50 (devices 0x141b2be30, events handed out 0x141b2d300) →
   OnIdle_UpdatePlayer 0x140d39e40 → player Update 0x140e9d530 (player vtable +0x678) → PlayerCharacter::UpdateCamera
   0x140e9e4d0 → PlayerCamera::UpdateCamera 0x141249690 → TESCamera::Update 0x14082e820 (direct call at 0x14124987d) →
   **current state's vtable +0x58**.
3. Still in UpdateCamera: heading 0x14124a090, camera body, position buffer 0x141249d70, listener messages, previs test,
   visibility query 0x140d3c120.
4. Later jobs: 0x140cbd2e0 (MenuControls, cursor, UI), 0x140cbd710 (auto-aim 0x140efd420, pick 0x140eb3980).

- Pausing menu: input is polled on the main thread, the camera update is skipped, the camera stands still.
- Loading screen: serving thread, 0x140cbfe30.
- UpdateCamera also runs from FinishLoadGame 0x140eabaa0, PositionPlayer 0x140ebc6c0, and when the player is AI-driven or
  dead 0x140ebd5d0. The last one matters: our camera keeps following when the player is moved by AI packages.
- The player has already moved when the state update runs, so following has no lag.
- With F4RHI_UmbraEarly the previs query uses last frame's camera: one late frame at a cut.

### Where the transform is written (C)
The state's Update writes the camera's root node, PlayerCamera+0x20: local rotation rows +0x30/+0x40/+0x50 (16 bytes each),
local translation +0x60, then `NiAVObject::Update 0x141ba3be0(NiAVObject*, NiUpdateData*)`; NiUpdateData is 0x20 zeroed bytes.
Root rows = (right, forward, up). World rotation +0x70, world translation +0xa0.
The NiCamera child (world camera) has world rows +0x70 forward, +0x80 up, +0x90 right, +0xa0 position.

### PlayerCamera fields (C)
+0x20 root; +0x28 current state; +0x38 input receiver; +0x64 target handle; +0xe0 state pointers [13]; +0x168 world FOV;
+0x16c first person FOV; +0x170/174/178 FOV adjust now/target/per second; +0x17c animation FOV adjust; +0x180 collision
percent; +0x184 player-visible timer; +0x188 buffered position; +0x194 heading; +0x1a4 allow vanity; +0x1a5 bow zoom;
+0x1a6 free rotation ready; +0x1a9 apply FOV adjust.

States: 0 First, 1 AutoVanity, 2 VATS, 3 Free, 4 IronSights, 5 Transition, 6 Tween (Pip-Boy), 7 Animated, 8 ThirdPerson,
9 Furniture, 10 Horse, 11 Bleedout, 12 Dialogue.
State object: +8 enabled, +0x18 camera, +0x20 id.
ThirdPersonState: +0x28 rotation quaternion, +0x48 translation, +0xc0/+0xc4 free rotation x/y, +0xe8/+0xec target/current
zoom, +0xf0/+0xf4 target/current yaw, +0x120 collided actor, +0x128 free rotation enabled, +0x12a show third person model,
+0x12c animator mode, +0x130 iron sights.
State vtable: +0x40 button, +0x48 Begin, +0x50 End, +0x58 Update, +0x60 GetRotation, +0x68 GetTranslation; third person
family adds +0x90 GetFreeRotationMode, +0x98 SetFreeRotationMode, +0xa0 UpdateRotation, +0xa8 HandleLookInput.

Update slots to leave alone (CS): FirstPerson 0x142d84570 → 0x141243220; AutoVanity 0x142d841b0 → 0x141241c90; Free
0x142d84240 → 0x1412453d0; IronSights 0x142d842d0 → 0x141248500; Transition 0x142d84420 → 0x1412506c0; Tween 0x142d84e90 →
0x141255de0; VATS 0x142d850e0 → 0x1412565e0.
Note: Horse has its own +0x90/+0x98 functions (0x1412477c0, and an empty one 0x1412477f0), so no slot 2 patch there.

### What the replacement Update does (instead of the original)
1. If state+0x12a is set: `Show1stPerson 0x140ea0cc0(player, false)` (queues a task, safe from this thread), clear the byte.
2. PlayerCamera+0x168 = our FOV.
3. Fill state +0x28 quaternion, +0x48 translation, +0xf0/+0xf4 yaw, +0xc0, and +0x128 = 1.
4. Write the root's local transform, call 0x141ba3be0.
5. Leave nextState as it is.

Set +0xc0 so the heading (+0x194) comes out as the camera yaw: camera yaw minus the player's heading, or camera yaw itself
while Actor::UseScreenSpaceMovement 0x140db0240 is true.
Skipping the original avoids camera collision and 0x14124c5d0, which fades out actors close to the camera, the player
included. On entering, set +0x184 = 1 and fade the player back in with 0x140d96fc0(actor).
Enter with `PlayerCamera::Force3rdPerson 0x14124a520(camera)`. Test with `bool 0x14124e7f0(camera, unsigned id)`.
The state stays 8, so saves and every "third person?" question behave as usual.

Alternative single place for all states: replace the direct call at 0x14124987d, or add a line in the source of 0x141249690.

## 4. Lens, near and far

- `BSShaderUtil::SetCameraFOV 0x1428201f0(SceneGraph*, float fov, bool force, NiCamera* or null, bool setLOD)` C. Called from
  0x140d3c120 and from OnIdle (main). Does nothing when fov equals SceneGraph+0x15c and force is false.
- World FOV is read by 0x14124d1e0(camera) = +0x168 plus the adjusts. ThirdPersonState::Update resets +0x168 each frame from
  0x14384e978 (default 70). rhi\camera\fov.inl writes only the defaults and +0x16c: no conflict with our +0x168.
- FOV is horizontal at 16:9. LOD multiplier NiCamera+0x194 = fov / 80, so a long lens keeps detail far away on its own.
- Near: SceneGraph vtable +0x220 → 0x140d55e40: custom value +0x160 if byte +0x168, else setting 0x14384e948 (15).
  Far: +0x218 → 0x140d55e60: custom +0x164 if byte +0x169, else 353840 with distant land, 10240 without; interiors by cell.
  A changed near needs a forced SetCameraFOV (set SceneGraph+0x15c = -1).
- NiCamera: +0x120 world-to-clip matrix; frustum +0x160 left, 164 right, 168 top, 16c bottom, 170 near, 174 far,
  **178 orthographic byte**; +0x17c minimum near; +0x180 maximum far/near; port +0x184..+0x190.

**Recommendation: perspective, 15 to 25 degrees, 2000 to 6000 units away.** Raise the near distance to about half the distance
to the player: better depth precision. Keep it in front of the cutaway planes.

True orthographic (G, reasoned, not tested): the matrix builder 0x141badc90 supports it, but SetCameraFOV always clears the
byte, and depth linearising, position rebuild, fog, ray origins, upscaler/frame generation matrices and distance LOD all
assume perspective.

Our own temporal code treats a move over 400 units or a turn dot below 0.5 in a frame as a cut and drops its history. At
2000+ units a fast orbit can reach 400 per frame: limit the speed or ease it.

World to screen: `bool 0x141bad780(NiCamera*, const NiPoint3&, float& x, float& y, float tol)` C, 0..1, y up.
Mouse ray: `0x141bacba0(NiCamera*, long x, long y, NiPoint3& origin, NiPoint3& dir, float w, float h)` C.

## 5. Detached third person

- **Body visible:** follows from third person (step 1 above).
- **Turning:** GetControllerOutput 0x140f44b50 uses 0x140f45a90 (move relative to the camera heading +0x194) when screen space
  movement is on (setting 0x143792958, default on, weapon sheathed), else 0x140f458c0, which turns the player by look input.
  With mouse look swallowed (section 6) nothing turns the player. Movement by path/AI does not use this.
- **Free rotation:** 0x1412520f0 runs each frame for states 8 to 12 before Update, resets the free rotation and can turn the
  player by the free rotation angle (second argument true, while moving). That is why hook 2 exists.
- **Head tracking: no hook needed.** Player vtable slot 0x142d44250 → ProcessTracking 0x140dc15f0 (C). For the player it only
  sets a look target in the dialogue camera (12), in a scene, or in the face menu; otherwise it clears it. It does not read
  the camera.
- **Pick:** UpdatePickRef 0x140eb3980 casts from the world camera's position along its forward. Range is max(180, player range)
  plus the camera offset, so from far above it finds nothing useful. Either hook 6 with a start point on the mouse ray close to
  the target, or our own pick and `TESObjectREFR::ActivateRef 0x14040c750` / `PlayerCharacter::ActivatePickRef 0x140eacf30`.
- **Player's shots (trap for combat):** 0x140fcada0. With `0x14124a670(camera)` true (state >= 8 and free rotation on) the shot
  goes along the muzzle's forward. Otherwise it goes to the auto-aim point (player+0x720) only if that lies in the camera's
  forward half, else along the camera's forward. So free rotation must be on (+0x128 = 1), or the launch angles set by us.
- **Vanity:** PlayerCamera+0x1a4 = 0 each frame; `setini "bDisableAutoVanityMode:Camera" 1` as rhi's path.inl does.
- **Dialogue camera:** TryDialogueCamera 0x140ea3060 runs every update; int setting 0x143796150 = 0 stops it.
  Hook 1b covers it if it starts anyway.
- **Furniture, power armour, scripted animation, bleedout:** hooks 1a, 1c, 1d.
- **Terminals, scopes, first person scripts:** they go to state 0. Let them run, then call Force3rdPerson.
- **VATS camera and killcam:** not hooked; avoid them by not entering VATS.
- **Interiors:** the room holding the camera decides what is drawn. See notes_cutaway.md.
- The loaded grid follows the player, not the camera (0x1400f57c0). Distant land follows the camera (0x1407c1800).

## 6. Input and cursor

Path (C): window procedure 0x140d40190 → raw mouse 0x141b2f500, cursor position 0x141b2f5a0 → poll 0x141b2f380 → event queue →
PlayerControls and, in a later job, MenuControls (slot 0x142d8b8d0 → 0x1412a7e90) with the same events.

InputEvent: +8 device (1 = mouse C; 0 keyboard, 2 gamepad G), +0x10 type (0 button, 1 mouse move, 2 cursor move, 3 character,
4 thumbstick, 5 connect, 6 kinect), +0x18 next, +0x24 handled (**2 = stop**).
Button: +0x28 user event name, +0x30 id code, +0x38 float value, +0x3c seconds held. Mouse buttons 0 to 4 (0 left, 1 right,
2 middle); wheel 0x800 up, 0x900 down (a press and a release per notch; the press has the wheel's own number, so
down is negative: count value != 0, 0x141b2f409).
Mouse move: +0x38 int dx, +0x3c int dy. Cursor move: +0x38, +0x3c int x, y.

**Hook 3:** when the mode is on and no menu is open, walk the list, take mouse moves, buttons, wheel and our keys, set
handled = 2 on those, then always call the original (it also clears the move and look vectors +0x44, +0x4c). This also stops
the camera's own wheel zoom, which respects the same flag. Do not swallow Esc, Tab, console, quick save, or type 2 events:
MenuControls reads the same objects afterwards.
Do not read the raw mouse device: the poll clears it (+0x74/+0x78 dx, dy).
Player in control: `bool 0x140f445b0(PlayerControls*)` C, no further arguments: false with a pausing menu, saving, loading,
fading, a paused player and similar.

**Menus:** u32 UI+0x1e0 > 0 = a pausing menu is open. `bool GetMenuOpen 0x142042160(UI*, const BSFixedString*)`. Name getters
(no arguments, return BSFixedString*): Console 0x14204aad0, Dialogue 0x14204af50, Loading 0x14204b6d0, Main 0x14204b970, Pause
0x14204bc10, Pipboy 0x14204bd30, Container 0x14204ab90, Barter 0x14204a830, Workshop 0x14204ca50, Terminal 0x14204c570,
SleepWait 0x14204c2d0, LevelUp 0x14204b670, Looks 0x14204b8b0, VATS 0x14204c870, Fader 0x14204b1f0, MessageBox 0x14204ba90, Book
0x14204a890, Lockpicking 0x14204b7f0, Examine 0x14204b130, Cooking 0x14204abf0, HUD 0x14204b4f0, SPECIAL 0x14204c3f0,
Favorites 0x14204b250, Scope 0x14204c1b0, PowerArmorMod 0x14204beb0, MultiActivate 0x14204baf0, Cursor 0x14204ad70.

**Cursor:** the message loop 0x140d38b40 holds the system cursor in the middle of the window while MenuCursor+0x50 is 0.
`RegisterCursor 0x142113fc0(MenuCursor*)` on entering, `Unregister 0x142114030(MenuCursor*)` on leaving, strictly paired. Then
MenuCursor +0x24/+0x28 (int x, y) follow the mouse. SetCursorPos 0x1421140d0(MenuCursor*, int, int).
Draw our own cursor there: the game closes its cursor menu again (0x1420443b0) while only the HUD is open.

## 7. Audio listener

- UpdateCamera sends the camera's place each frame: PositionListener 0x141acce10 (call 0x140e9e576) and OrientListener
  0x141acce40 (call 0x140e9e5d8); PositionPlayer does so too (0x140ebc90a, 0x140ebc947). These are queued with copied values
  and handled on the audio thread (0x141ace260).
- Hooks 4 and 5 sit on the listener itself, so every sender is covered. Publish from hook 1 (serving thread) in one consistent
  step (sequence counter or similar): position = player position + eye height; front = camera forward made horizontal and
  normalised; top = (0, 0, 1). Left on screen is then left in the ears.
- Pass the originals through when the mode is off, in state 0 and before the first published value (main menu, loading).
- Listener fields: +8 position, +0x14 front, +0x20 top. The original derives velocity from successive positions.
- Code that measures by the listener (0x141acceb0 position, 0x141accf70 distance squared) follows on its own: voices, region and
  water sounds, bullet fly-by, combat lines, looping sounds.
- Not by the listener: first person flag for voices 0x140d6e790 (right in state 8); dialogue camera changes the voice mix (off).

## 8. Open

1. Power armour was not tried.
2. The audio thread's call through slots +8/+0x10 was not seen directly; the slot contents and signatures were.
3. Reverb and occlusion were not followed beyond the listener's position.
4. Orthographic side effects are reasoning only.
5. Keyboard/gamepad device numbers are guesses; log them once.
6. Cost of streaming/distant land with the camera 6000 units away was not looked at.
