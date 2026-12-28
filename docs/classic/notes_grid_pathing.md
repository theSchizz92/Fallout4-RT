# Hex grid, pathing and moving actors: findings

Game version 1.10.163. Addresses use image base 0x140000000; run-time address = exe base + (address - 0x140000000).

How each item is known:

- **CONFIRMED (dis)**: read in the disassembly of the reference exe (its probe function hash matches `build\image_check.json`).
- **CONFIRMED (src)**: read in our decompiled source, not checked against the disassembly. Check the first bytes before calling or patching.
- **GUESS**: inferred. Test before relying on it.

This note was written before the mode was built, and nothing in it had been run then. What was built from it is in `rhi/classic/hexgrid.h`,
`hexpath.h` and `hexmove.inl`. How enemies find their way has major problems in the mode as it is; that is being worked on.
Where this note and [DESIGN.md](DESIGN.md) differ, DESIGN.md is right: it describes what was built. Some of the documents named here
belong to the renderer project and are not published.

## 1. Recommended design

1. Copy the navmesh triangles of the loaded cells into our own data. Lay a hex layer on them by walking from triangle to triangle, not by height alone. A hex is (q, r, floor), so several floors can share q, r.
2. Run our own A* on the hexes. The game's queries give smooth lines, not hexes, and cannot count action points. Use them only as a check.
3. Move NPCs by giving the game a ready-made ("static") path through the hex centres. The game's follower then does animation, turning, stairs and doors.
4. Move the player by filling in the controls output (one vtable slot), plus one guard on the player's output filter.
5. During turns, refuse movement goals from the game's AI at the arbiter's goal interface (two vtable slots).

Hex size is a design choice: actor radius is about 35 units (the default goal radius in the request), so start with 64 to 72 units across and test doorways and stairs.

## 2. Navmesh access

### Finding the meshes

| Item | Where | Status |
|---|---|---|
| TES* | [0x145aa4288] | CONFIRMED (dis) |
| Interior cell | TES+0x58 | CONFIRMED (dis) |
| Grid cell array | TES+0x18; dimension +0x10, cell pointers +0x18 | CONFIRMED (src) |
| Cell of the grid | 0x1401d2d00(grid, x, y) -> `TESObjectCELL**` or 0 | CONFIRMED (dis) |
| Exterior cell buffer | TES+0x68, count [0x1436d4888] | CONFIRMED (dis) |
| All loaded meshes (example to follow) | 0x1407683a0 | CONFIRMED (dis) |
| Current grid x / y | TES+0x48 / +0x4c | CONFIRMED (src) |
| Cell's mesh array | cell+0x68: array of `NavMesh*` {data +0, u32 size +0x10} | CONFIRMED (dis), 0x1403b1690 |
| Cell is interior | u16 cell+0x40, bit 0 | CONFIRMED (src) |
| Mesh lock | 0x145a05fd0; read lock 0x141b10930(lock), read unlock 0x141b10bf0(lock), write lock 0x141b109b0(lock) | CONFIRMED (dis) |
| Deleted form | flag 0x20 at form+0x10 | GUESS |

`NavMesh` is a form with the `BSNavmesh` at +0x28 (vtables 0x142cfe548 and 0x14302e560). The reference count is at BSNavmesh+8.

### BSNavmesh (size 0x208)

| Offset | Content | Status |
|---|---|---|
| +0x10 | vertices, 3 floats, stride 0xC | CONFIRMED (src) |
| +0x28 | triangles, stride 0x18; u32 size at +0x38 | CONFIRMED (dis) |
| +0x40 | extra edge info, stride 0xC; size at +0x50 | CONFIRMED (dis) |
| +0x58 | door portals, stride 0x10: {PathingDoor*, u16 triangle} | CONFIRMED (src) |
| +0x70 | closed doors | CONFIRMED (src) |
| +0x88 | cover array | CONFIRMED (src) |
| about +0xd0 | lookup grid | GUESS on the exact offset |
| +0x1e0 | pathing cell | CONFIRMED (src) |
| +0x1e8 | navmesh info | CONFIRMED (dis) |

Triangle (0x18 bytes): u16 vertex[3] at +0; u16 neighbour[3] at +6 (0xFFFF = none); float height at +0xC; u32 flags at +0x10; traversal byte at +0x14. Edge i runs from vertex[i] to vertex[(i+1)%3].

- Flags bits 0 to 2: edge i is an extra edge, and neighbour[i] is then an index into the extra edge info.
- Flags bit 5 (0x20): triangle disabled. CONFIRMED (dis).
- Flags bit 10 (0x400): door portal. CONFIRMED (src).
- Flags bits 13 to 15: object count. CONFIRMED (src).
- Traversal byte: bit 0 no large creatures (src). Bit 1 preferred, bit 2 ledge or deep water, bit 4 water: **GUESS**, the names conflict between sources. Show them as colours in a debug overlay beside real water before using them.
- The game's own test of actor flags against triangle flags: 0x140789170(actorFlags, triangleFlags). CONFIRMED (src).

Extra edge info: i32 type at +0 (-1 none, 0 portal, 1 ledge up, 2 ledge down), u32 other mesh form ID at +4, u16 triangle at +8, u8 edge at +0xA. CONFIRMED (dis).

### Functions

| Purpose | Address and signature | Status |
|---|---|---|
| Neighbour over any edge, across meshes and cells | 0x1424af190(mesh, u16 tri, int edge, BSNavmesh** out, u16* outTri, int* outEdge) -> bool | CONFIRMED (dis) for the first four, (src) for the rest |
| Triangle at a point, one mesh | 0x1424b2890(mesh, const NiPoint3*, u16* tri, bool* inside, float* zDiff or 0) -> bool | CONFIRMED (dis) |
| Height on a triangle | 0x1424b3360(mesh, u16 tri, const NiPoint3*, float* z) | CONFIRMED (src) |
| Triangle at a point, whole cell | 0x14074baa0(array, const NiPoint3*, NavMesh** smart pointer, u16* tri); takes the mesh read lock itself | CONFIRMED (dis) |

Do not use 0x140768c10 (FindPointOnNavMesh) to snap a point: it returns a random point in the radius.

### Moved objects and closed doors

The game's obstacle manager (update 0x140757d30, run by the job at 0x140cbdb80, own lock 0x145a06010) cuts obstacles and closed doors into a copy of the mesh, then swaps the pointer in the cell (0x140767020). CONFIRMED (src). Therefore:

- moved cars, crates and closed doors already appear in the mesh;
- take a reference on each mesh while copying;
- compare the cell's `NavMesh*` values each frame and rebuild that cell's hexes when one changes;
- actors are not in the mesh. Mark their hexes ourselves.

### Doors between cells

- 0x14047fc20(ref) -> teleport data: +8 u32 handle of the linked door, +0xC arrival place on the other side. CONFIRMED (dis).
- 0x14047fc40(ref) -> NiPoint3* place to stand on this side. CONFIRMED (dis).
- Handle to reference: 0x14000ab60 or 0x14000ac90(const u32*, NiPointer*). CONFIRMED (src).
- Inaccessible door: 0x1403f4ce0(ref). CONFIRMED (dis).
- Open state: 0x1401439b0(ref): 0 none, 1 open, 2 opening, 3 closed, 4 closing. Set: 0x140143720(ref, bool open, bool snap). CONFIRMED (src).
- Lock: 0x14047fee0(ref) -> lock data or 0 (it also looks at the linked door). Byte +0x10 bit 0 = locked, byte +0 = base level, +8 = key. CONFIRMED (dis) for the function, (src) for the locked bit. Lock level: 0x1400b7d40(lock, ref).
- PathingDoor field offsets conflict between sources: GUESS. Take doors from the cell's references instead.

A load door is a hex with a special link. The far side is not loaded, so a path ends at the door and starts again after loading.

### Stairs and ledges

Stairs are ordinary triangles. Link two hexes only if a walk over triangle edges joins their centres. This keeps floors apart without a height rule. Edge types 1 and 2 are one-way ledges: leave them out at first.

## 3. The game's path queries

Pathing* [0x1458cd038], BSPathing* [0x1458ceb18]. CONFIRMED (dis).

| Purpose | Address and signature | Status |
|---|---|---|
| Location from a point | 0x140768860(Pathing*, out[0x30], const NiPoint3*, cell, worldspace) | CONFIRMED (dis) |
| Location from an actor | 0x140768570(Pathing*, out[0x30], Actor*) | CONFIRMED (dis) |
| Destroy a location | 0x1424891c0 | CONFIRMED (src) |
| Worldspace of a reference | 0x14040f290(ref) | CONFIRMED (src) |
| Build a path now | 0x14248c870(BSPathing*, request**, solution**) -> bool | CONFIRMED (src) |
| Build a path later | 0x1424a4ab0(manager, &request, &queue, bool) | CONFIRMED (src); start of the code read only |
| Straight walkable line | 0x1410b4720(location*, const NiPoint3*) -> bool | CONFIRMED (src) |
| Approximate path length | 0x14248d2e0 | CONFIRMED (src) |
| Path over load doors | 0x14076ab60 | CONFIRMED (src) |

BSPathingLocation (0x30 bytes): point +0, mesh info +0x10, +0x18, cell +0x20, u16 triangle +0x28, flags +0x2a.

## 4. Collision rays

- 0x1400fbe70(TES*, bhkPickData*) -> NiAVObject* or 0. CONFIRMED (dis). One cell: 0x1403b4aa0(cell, data).
- 0x1400266c0(data, const NiPoint3* from, const NiPoint3* to) sets the ends and applies the Havok scale [0x1458ceab0]. CONFIRMED (dis).
- 0x140408580(NiAVObject*) -> reference. CONFIRMED (src).

bhkPickData: 0xE0 bytes, aligned to 16. Starting values read from 0x14001b430. CONFIRMED (dis).

| Offset | Value to set, or result |
|---|---|
| +0 | u64 0 |
| +8 | u16 0xFFFF |
| +0xC | u32 filter = (group << 16) \| layer |
| +0x10, +0x18 | u64 0, u8 0 |
| +0x20, +0x30, +0x40 | from, direction, inverse (set by 0x1400266c0) |
| +0x50 | u32 0 |
| +0x60, +0x70 | result: position, normal |
| +0x80 | result: fraction; start at 0x7f7fffee |
| +0x88, +0x8c, +0x90, +0x94, +0x98 | 0x7fffffff, u16 0xFFFF, 0xFFFFFFFF, 0, 0 |
| +0xa0, +0xa4, +0xa8 | 0x7fffffff, u16 0xFFFF, 0xFFFFFFFF |
| +0xac | result: filter of the hit body; layer = value & 0x7f |
| +0xb0, +0xb8 | 0, u64 0 |
| +0xc0 | world hit; the call takes a reference, release it afterwards |
| +0xc8, +0xd0 | u64 0, u64 0 |
| +0xd8 | u32 3 = closest hit |
| +0xdc | 1 |
| +0xdd | **0**. If 1, the pick may be refused by a per-frame time budget |
| +0xde | result: pick refused |

Release of +0xc0: the count is the low 16 bits at object+8. Count only if the u16 at object+0xA is not 0. At zero call vtable+0x18.

Hit point = from + fraction * (to - from), in game units.

Layers (list read from 0x14027a760): 1 static, 2 moving static, 3 transparent, 4 clutter, 8 biped, 9 trees, 10 props, 11 water, 13 terrain, 17 ground, 27 invisible wall, 29 large clutter, 30 character controller, 31 stair helper, 33 biped without controller, 40 item picker, 41 line of sight, 42 pathing pick.

- Line of sight: layer 41, as the game's own test uses.
- Mouse: cast from the camera through the pixel. When a hit belongs to a floor that is cut away, start again just past it. For the ground, 0x14074baa0 on the hit point gives the triangle, then the hex.
- Whether layer 41 hits actors, and which layer suits the mouse best: not settled. For actors a test of the ray against capsules from our own actor list is safer.
- Threads: takes the physics world's read lock and uses a Havok thread-local stream ([0x145b02f18]). Call from the game's threads only, best the main thread. Never from threads we create.
- Cost not measured.

## 5. Moving NPCs

Actor offsets, CONFIRMED (src): cell +0xb8, angles +0xc0, position +0xd0, state +0x128, AIProcess +0x300, mover +0x308, movement controller +0x318, race +0x418. Current mover: 0x140dadfb0(actor).

### Simple goals

| Purpose | Address and signature | Status |
|---|---|---|
| Go to a point | 0x140dae3f0(actor, const NiPoint3*, cell, worldspace, float radius, avoid = 0) | CONFIRMED (dis) |
| Go to a reference | 0x140dae490(actor, ref, float radius, 0) | CONFIRMED (src) |
| Stop | 0x140daeda0(actor, float deceleration); the console uses 3.0 | CONFIRMED (dis) |
| Turn on the spot | 0x140daeb70(actor, float angle, &request, float tolerance) | CONFIRMED (src) |

### Recommended: our hex path as a static path

The game's patrol procedure does the same at 0x1406efd40. CONFIRMED (dis).

1. Allocate 0x140 bytes with 0x141b0efd0(0x1438cc980, size, 0, 0). If [0x1438cce00] is not 2, first call 0x141b0f450(0x1438cc980, 0x1438cce00). Construct with 0x14077b570. Reference count at +8.
2. 0x140daf050(actor, &request, const NiPoint3* goal, cell, worldspace, float radius, 0, false) fills in the actor's radius, doors and avoidance. CONFIRMED (dis).
3. Set the static path bit: request+0xd8 |= 0x800. CONFIRMED (dis). Goal radius is at +0x88 (default 35): use a small value to stop on the hex centre.
4. Speed: movement parameters at request+0x100, floats +0x10 to +0x1c; 1.0 = walk, 2.0 = run. CONFIRMED (dis).
5. Make an array of locations (stride 0x30, at least 2, the first is the actor's place). Call 0x1424911e0([0x1458ceb18], array, solution** out). Array: {+0 heap, +8 data, +0x10 capacity, +0x18 u32 size}. CONFIRMED (dis). It only reads the array, so our own buffer works. Corners come out slightly rounded.
6. 0x140dae740(actor, &request, &solution, false) -> bool. CONFIRMED (dis): needs AIProcess (actor+0x300).
7. Finished: 0x140f20a70(mover, &request, bool* ok) -> bool. CONFIRMED (dis) for the three arguments, (src) for the meaning.

Solution: 0xB0 bytes, reference count at +0. To release: decrement; at zero 0x14249c4f0(p), then free 0x141b0f2e0(0x1438cc980, p, 0).

Keep our own references to the request and solution until the move ends.

### Refusing other goals during turns

The arbiter's goal interface has vtable 0x14302ffe8 (this = arbiter + 0x18; the actor's form ID is at this + 0x58).

| Slot address | Function | Signature |
|---|---|---|
| 0x14302fff0 | 0x1424ff5d0 | `bool setGoal(this, BSPathingRequest* const& request)` |
| 0x143030000 | 0x1424ffb50 | `void setPath(this, BSPathingSolution* const& solution, BSPathingRequest* const& request)` |

Slot contents CONFIRMED (dis). Hook both. Let through only our own request pointers for actors in combat turns. Combat code (0x1411dc340, 0x1411dc860, 0x1411de900) uses this interface directly, so a hook on the mover is not enough.

The hook does not remove the old goal: stop the actor (0x140daeda0) when a turn-based fight starts. Refused AI may ask again every frame, so the hook must be cheap.

Avoid 0x140d8c870 (switch AI off): the actor then does not move at all. 0x140d8a0d0(actor, bool) restrains an actor through a state change and also stops it; it is for scripted use.

### Doors on the way

The follower reports a closed door and 0x140db1240 opens it through the normal activation. CONFIRMED (src). In turns, end the path before the door and activate it ourselves, so that it can cost action points.

### Threads

Actor updates run as jobs on up to 6 threads (0x140f12530 -> 0x140f1b0e0 -> 0x140d7c740(actor, float dt)). CONFIRMED (src). Give goals from the main thread. The hooks above run on any of these threads: read published data only, no locks of ours.

Another way to freeze actors: the time multiplier per reference, 0x140fe3da0([0x1458e2a30], ref). CONFIRMED (src) that it scales dt; how to set it was not examined.

## 6. Moving the player

PlayerControls* [0x1459da218]. CONFIRMED (dis). Move vector +0x44 (x right, y forward), auto move +0x88, running +0x89. CONFIRMED (src).

### Hook 1: controls output

Vtable slot **0x142d49268** -> 0x140f44b50. CONFIRMED (dis).

`void (void* this /* PlayerControls + 0x30 */, u32 actorFormID, PlayerControlsMovementData* out)`

| Offset in out | Content |
|---|---|
| +0 | travel direction relative to the body (z; 0 = forward) |
| +0x10 | turning speed (z), normalized |
| +0x20 | speed: 0 stop, 1 walk, 2 run |
| +0x30 | wanted world angles (z = heading) |

Fill it as the game does at 0x140f45a90 (CONFIRMED (src)): heading = atan2(dx, dy); d = heading difference, wrapped, limited to 60 degrees, divided by 60 degrees; turning z = |d| * d * 4; travel direction 0. Speed 0 until roughly facing the way, then 1 or 2, and 1 near the last hex. The world heading does not depend on the camera.

The same hook can turn keys into world directions relative to our camera for free walking.

### Hook 2: the player's output filter

Vtable slot **0x142d44760** -> 0x140ec1700. CONFIRMED (dis). (this = player + 0x4c0, const previous*, inout*, float dt)

It sets turning to 0 when 0x14124e410 says the camera does not allow it (free rotation in third person). With a drawn weapon it turns the body toward the camera. While we drive, copy inout, call the original, then put our values back.

### Threads

The player update 0x140d39e40 runs directly after the control polling, in the same job (0x140cbe2c0, list built at 0x140cbe5a0). The main loop 0x140d38e60 also calls it when time is frozen. CONFIRMED (src). In play the main loop only wakes this list (0x140cbcf70 signals it), so the update runs on a **job thread**, at the same time as the main thread; when time is frozen it runs on the main thread. CONFIRMED (src). Use a published target and no locks.

### Fallback

0x140eb1dc0(player, bool) makes the player AI-driven; the NPC way then works in principle. Not preferred: input is cleared, and activation takes another route.

### Getting stuck

Our driver has no avoidance. If the player gets less than a few units closer in about half a second, search again from the current hex, then give up.

## 7. Speeds and activation

- 0x140d87060(actor) -> units per second for the current gait. CONFIRMED (src). Values come from game data and were not measured.
- 0x1424eb0e0(speed, table) normalizes; 0x1424eb130 does the reverse. 0 to 1 is up to walking, 1 to 2 walking to running.
- Any actor: 0x14040c750(ref, activator, object = 0, int count = 1, false, false, false) -> bool. CONFIRMED (dis) for the start of the code.
- Player: 0x140ead140(player, NiPointer<TESObjectREFR>*) -> bool. CONFIRMED (src). Handles furniture, power armour, load doors and messages. Preferred.
- Call both on the main thread, after the player has stopped and faces the object.

## 8. Risks

- The mesh pointer can be swapped or the cell unloaded while we copy: hold the mesh lock only for taking references, then copy.
- Off the main thread, the game's own navmesh users hold an expired-navmesh read lock. Copy on the main thread first and measure; spread cells over frames if it is slow.
- If an NPC is pushed off a static path, the follower may ask for an ordinary path to the same goal. Snap to the nearest hex at the end of each move.
- Packages may give new goals the moment a fight ends. Remove the refusal before giving actors back.
- Doors and stairs may be narrower than a hex. Allow links where the triangle walk succeeds even if the hex is only partly covered.

## 9. Open

1. Meaning of traversal bits 1, 2 and 4.
2. PathingDoor offsets.
3. Best pick layer for the mouse; whether layer 41 hits actors.
4. Cost of a pick and of copying the meshes.
5. Walk and run speeds in units per second.
6. What the follower does after a push during a static path.
