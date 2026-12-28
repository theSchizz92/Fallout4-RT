# The aimed shot: VATS's body parts, chances and highlight without the VATS mode

Exe 1.10.163, addresses with image base 0x140000000. "C" = read in our source and/or the exe's code. "RUN" = used in the game by rhi\classic\aimed.inl.
Names such as a01 or e08 are test runs.

## 1. The parts of a target

| What | Address / offset | State |
|---|---|---|
| body part data of an actor | 0x140d6fdc0 `BGSBodyPartData* (Actor*)` (the race's; null for things without) | RUN |
| its parts | +0x58: 26 pointers `BGSBodyPart*`, indexed by the limb number | RUN |
| BGSBodyPart (0x150 bytes) | +0x08 bone name (BSFixedString), +0x40 shown name (BGSLocalizedString), +0x100 ActorValueInfo* of its condition, +0x115 limb number, +0x117 base chance (0..255), +0x120 segment number in the skin | RUN |
| shown name as text | 0x1401b2e10 `const char* (BGSLocalizedString*)` | RUN |
| bone by name | 0x141c93980 `NiAVObject* (NiAVObject* root, BSFixedString*, bool, bool)` | RUN |
| limb cut off | 0x1404099d0 `bool (TESObjectREFR*, int limb)` | RUN |
| what VATS lists | VatsMenuObj::CollectTargetableParts 0x140bda7e0, its lambda 0x140bdef50 | C |

Limb numbers: 0 torso, 1 and 5 head, 2 eye, 6/7 left arm, 8/9 right arm, 10-12 left leg, 13-15 right leg, 16 brain, 17 weapon, 20 pelvis (the 16 that VATS allows: table of ints at 0x143782bd0).
VATS takes a part if the limb is in that table, it has a bone name, its actor value is of type 5 (`[value+0x170] == 5`, a limb's condition), and it is not cut off. Parts with the same shown name are ONE entry (upper and lower arm); the first gives chance and aim point, all light up. A target without part data is one entry, "the whole". Keyword 0x1459dc4b0 on the target = one entry only.

## 2. The chance

`float CombatFormulas::GetVATSChanceToHit(TESObjectREFR* target, BGSObjectInstanceT<TESObjectWEAP> weapon /* a copy by address; the callee releases it */, BGSBodyPart*, float visiblePart)` 0x140660e70. 0..1. Reads the player itself. No camera, no VATS state: it can be called at any time.

    visible = clamp(visiblePart / fVATSChancePartVisibilityMax)            0.8
    arm     = max(0, 1 - crippled limbs / 2) * fVATSChanceArmConditionMult + fVATSChanceArmConditionBase     0.8, 0.2
    far     = clamp(1 - distance / (max range * fVATSChanceWeaponDistanceMultiplier), fVATSChanceDistanceTermMin, 1)     distance between the two places at the feet
    near    = (1 - clamp(aim model +0x24 / fVATSChanceConeDistanceMaxDegrees)) * fVATSChanceConeDistanceMult + fVATSChanceConeDistanceOffset
    far    += fVATSChanceConeDistanceBonus * clamp(1 - distance / near)
    chance  = (fVATSChancePerceptionMultiplier * perception + fVATSChanceWeaponBaseMultiplier * accuracy + fVATSChanceWeaponPerceptionOffset)
              * arm * visible * (fVATSChanceBodyPartMultiplier * base chance of the part + fVATSChanceBodyPartOffset)
              * (fVATSChanceDistanceMultiplier * far + fVATSChanceDistanceOffset) + fVATSChanceOffset
    then the perk entry points 122 (head only) and 123; melee: the accuracy itself within fVATSMeleeMaxDistance, else 0

accuracy = CalcWeaponAccuracy 0x14065f6d0 `float (instance*, Actor*)`. Setting objects (value at +8): 0x143729ac0 VisibilityMultiplier (not used by the function), ad8 WeaponBase, af0 BodyPart, b08 Perception, b20 Distance, b38 PartVisibilityMax, b50 WeaponPerceptionOffset, b68 BodyPartOffset, b80 DistanceOffset, b98 WeaponDistance, bb0 DistanceTermMin, bc8 ConeBonus, be0 ConeOffset, bf8 ConeMult, c10 ConeMaxDegrees, c28 ArmBase, c40 ArmMult, c58 Offset, c70 NonActor; 0x143728b18 MeleeMaxDistance.

What the VATS menu adds (VatsMenuObj::PreDisplay 0x140bd6ed0), C, and what we do with it:
- `visiblePart` = pixels of the part that pass the depth test / all its pixels, from two occlusion queries drawn with the VATS camera. OURS: rays from the shooter.
- out of the projectile's range (projectile +0xcc): 0. OURS: the same.
- perk entry points 0x69 (shots that go through cover: a least visible part), 0x6d (Concentrated Fire, only for queued attacks), 0x6f (a held victim). NOT taken over.

Where a round is aimed (VATS::SetProjectileLaunchData 0x140fe4140): the centre of the bone's collision body, plus its velocity. Collision object of a bone 0x141d7f370 `(NiAVObject*)`; its box 0x141d810c0 `bool (object*, float box[8])` in Havok units (times [0x145ad7110]).

## 3. The highlight

The surface of the part itself takes on colour, in the g-buffer: no outline, no image-space effect. Green (60,255,75, the green of the
old games' screens) for the chosen part, strong and with a slow pulse; the same green, faint, for the others; grey for a part that cannot be hit from here.

**Which pixel belongs to which part.** The meshes carry the division themselves. Bodies, clothes, armour, hands and heads are `BSSubIndexTriShape` or
`BSDynamicTriShape` with segments, the ones limbs come off by: the index buffer is sorted by segment, and the segment's number is the byte
`BGSBodyPart +0x120`. So the number of the triangle (`SV_PrimitiveID`) says which part it is: exact, with one line between arm and torso, and it cannot
colour a weapon in the hand or somebody else in the way. (Capsules round the bones were the other way; they would have needed guessing at every seam.)

| what | where |
|---|---|
| segment data of a BSGeometry | virtual `0x1d8`, null: none |
| BSGeometrySegmentData | shared data +0x10, segments +0x18, numbers of draws +0x28, of segments +0x2c, with sub-segments +0x30 |
| shared data | first entry of each top segment, `uint32*`, +0x18 (no shared data: entry i is segment i) |
| an entry, 0x14 bytes | first index, triangles, parent, children, enabled |
| BSGeometry | skin +0x140, shape +0x148 (index buffer +0x10: ID3D11Buffer* +0, bytes into the shared heap +0x48), type +0x158, triangles +0x160 |

A mesh without segments (machines, some hair) belongs whole to the part whose bone it hangs under, or else to the nearest bone within 40 units. What hangs
under a node named "weapon..." is left out.
A machine may draw one mesh several times (the three eyes of a Mr Handy): there the nearest of the parts' middles decides, up to four.

**How it is drawn** (`tint.inl`, `tint.hlsli`). The package has a third set of the 295 g-buffer pixel shaders (`cut.py`, key xor `TINT`). While a target is lit
the layer asks at each draw into the world's depth, by index buffer and first byte, whether it is one of the target's meshes; for those it takes the third
set and binds the constants at b2 of space 1 (root parameter `kRootTint`): the runs of triangles with their colours and the box the target stands in, because
somebody else may use the same mesh. Every other draw keeps its shader. Both roads of the layer ask, the ordinary calls and the draw packets; while a
target is lit packets are not handed to worker threads.
- Two halves, because one alone is lost somewhere: paint and light. The albedo goes over to the colour (a share w counts 1 - (1 - w)^2), which is what shows
  in the sun; the emissive output (o4) is raised by the colour times w^1.7, which is what shows in the dark. The light follows how much the surface faces
  the eye and its own brightness, so folds and texture stay. It is in the g-buffer: DLSS and Ray Reconstruction treat it as part of the surface.
- The emissive light is divided by the exposure, read at the game's own tone-map draw (its texture t2, 1 x 1 R11G11B10, and row 1 of b2: most, least, key;
  exposure = key / (light + 0.001) between those), four frames old. With HDR output on, the replaced tone map is marked for the same (`N11_MarkExposure`).

## 4. The game's own highlight (not used; for whoever wants one)

`VatsEffectControl`: a mask pass into render target 15 and the image-space effect `ImageSpaceEffectVatsTarget`: a bright outline and moving lines.
Neither asks whether VATS is on, so it works alone, on any NiAVObject (run a01, 0.6 ms of processor time a frame for two passes).

| what | exe + |
|---|---|
| new target: memory, constructor (target, NiAVObject* or 0) | `0x30d0` (0xa8 bytes), `0x1e7d70` |
| `HighlightPart(target, segment)`; the segment is the byte BGSBodyPart +0x120 | `0x54f280` |
| `AddTargetObject(target, NiPointer&)`; destructor; free | `0x1e7f40`; `0x1e7e60`; `0x1b0f2e0` |
| `AddTarget`, `RemoveTarget`, `ClearTargets` | `0x1e83e0`, `0x1e85a0`, `0x1e8650` |
| `AddEffectOccluder(NiPointer&)` | `0xb30580` |
| `Enable(debug, mode)`, `Disable(clear)` | `0x1e8220`, `0x1e82a0` |
| `RenderQueriesAndMask`; its call of `RenderMask(NiCamera*)` is at `0x1e8ffa` | `0x1e87f0`; `0x1e9080` |
| list of targets: data, size; list of occluders; the lock | `0x58df4c8`, `0x58df4d8`; `0x58df510`; `0x58df5c0` |
| colour (3 floats, linear); its setter | `0x38c8338`; `0x2834070` |

`VatsEffectTarget`: count of references +0, objects +8 (their number +0x30), flags of parts +0x38, saved segments +0x70, two queries +0x88, their
results +0x98, `bPartiallyLit` +0xa0.

- The mask is drawn at the render size with the frame's jitter and with a depth of its own: what is lit shows through walls, so a cut-away wall
  changes nothing. The effect is applied to the picture after DLSS; `dlss_hdr.inl` already stretches target 15. Nothing of it enters DLSS's history.
- The effect reads the mask's alpha as coverage. It sums a 5x5 neighbourhood: the outline is brightest where the sum is 12.5, the lines inside begin
  above 12.5. So alpha under a half gives an even faint tint and no lines.
- One mesh cannot be lit in two strengths by one pass: the segment flags are set per target before drawing, and the last target's stay for both. So for
  "whole target faint, chosen part strong" the call at `0x1e8ffa` can go to a function of ours that runs the pass twice, with the list cut to one target
  each time, and lays the first mask under the second with alpha x 0.16 (run a02).

## 5. The choice, and what the others call

`namespace aimed` (head of `aimed.inl`), all on the main thread: `Open`, `Close`, `IsOpen`, `Part`, `Point`, `Chance`, `Name`, `Limb`, `Pick`, `Hover`, `Key`.
The one who owns the pointer calls `Hover(x, y)`, 0..1 of the picture: true means a part or its words are there and it is chosen now; over the interface
bar it is false. The number keys go through the camera's key handler to `Key`. The choice closes by itself when the target dies or is gone.

- **How much of a part can be seen** comes from rays between the shooter and the parts' places, never from the camera, about 1.5 a frame in turn. Rays
  stop at the capsule the target walks in, whatever limb is behind it, so what of its own body is in the way inside that is worked out from the bones.
- **At most 95 %**, shown and returned: the turns throw for no more than that.
- **The words**: chosen green 60,255,75 and larger, the others a darker green, grey with 0 % for what cannot be hit; each tied to its part by dots.

Limits:
- Perks change VATS's chance through entry points 0x69, 0x6d and 0x6f. For the player the game's own function has them; the formula for other shooters has not.
- Visibility is by a few rays a part, so a part seen through a narrow gap can count as hidden.
- The first time a kind of surface is lit its pipeline is still being made: it takes the colour a few frames late.
- The DLL and the shader package belong together. With a package from before the third set nothing is shaded
  and nobody gets the red line (section 6); the words and the chances still work.
- While a target is lit, draw packets are recorded without worker threads.
- Glowing creatures are green by themselves (a Glowing Mole Rat: flanks, teeth, eyes; runs g01, g05, no choice opened): that is the game's texture.
- Not tried: number keys pressed by hand, HDR output.

## 6. The red line round those who are being fought

`outline.inl`; `aimed::Outline(void* const* actors, int n, unsigned seen = ~0u)`. Main thread, each frame or on a change; `n` 0: nobody; sixteen at
most. `seen`, a bit a person: with it the line goes round the whole of them whatever stands before them, without it only where they themselves show in the
picture. The dead, and people on a floor that is cut away, get no line by themselves.

Our own mask, not the game's (section 4): that one has the render size and the frame's jitter, so a thin line from it would tremble, and one colour.

1. While somebody has a line, every draw into the world's g-buffer is asked for (`N11_SetMask`): index buffer and first byte say which mesh, and the first
   bone of its constants (or its world matrix) says whose, for two people can wear the same coat. The constants are in world units and agree with the
   game's own `BSSkin::Instance` to 0.001, a machine's to 0.6.
2. That draw is written down (`Context::MaskDraw`) and made once more, together with the others, when the g-buffer is left
   (`MaskReplay`), into a D24S8 target of the picture's full size, 32 MB at 3840 x 2160, with the game's own shaders, so that what is transparent in a net or in hair is transparent here; the stencil is the person's number, and the viewport is moved against the jitter.
   Its pipelines come from two worker threads the first time; until then that mesh is missing in the mask for a few frames.
3. After DLSS, the tone map and the effects, before frame generation's copy and the words, one rectangle a person: a pixel outside the shape gets the
   colour (255,60,40) by its distance to the nearest pixel inside, 2.5 lines wide at 2160. Holes smaller than about 40 pixels get no line.
4. The player is in the mask as well, without a line: who stands behind the player has no line across the player.

`classic outline N [SEEN]`: the N nearest hostile people; -N: whoever they are; `classic outline width W`.

Cost at 3840 x 2160 in the play configuration (run e08, against the same scene without it just before): one person +0.03 ms a frame, six +0.15 ms.
Changing the target for each draw instead of collecting them cost 0.41 and 0.75 ms.

With `seen`, what is sunk in the ground gets its line too, as it does behind a wall.

What it cannot do: who is left out by the game's own culling (behind a wall for the previs data) is not drawn at all, so there is nothing to go round.
