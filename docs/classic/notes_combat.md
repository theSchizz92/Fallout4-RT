# Turn-based combat with action points: what the engine offers

Exe 1.10.163, addresses with image base 0x140000000. "C" = CONFIRMED: read in our source and/or in the exe's code.
"C-dis" = the exact offset or argument was read in the disassembly. "GUESS" = not proven. Sections 1 to 9 were written before anything ran; what running it showed is in section 10.
Where this note and [DESIGN.md](DESIGN.md) differ, DESIGN.md is right: it describes what was built. Some of the documents named here
belong to the renderer project and are not published.

## 0. Recommended design

1. Let the game start combat as usual (or start it ourselves). Combat stays on for the whole fight; we only decide who may act.
2. HOLD NPCs by replacing one vtable entry, `Actor::UpdateCombat` (slot 0x7F8, at 0x142d3fbb0). Not the actor's turn: return without calling the original.
   On entering the hold, once: pause the combat controller (0x14089ff80) and stop the movement (0x140daeda0).
3. On its turn, OUR small AI moves the actor by hexes and attacks with `Actor::PerformAction` (0x140e04fb0): the normal attack animation at normal speed.
4. The dice are made true at ONE place: the call of `Projectile::SetOriginAndDirection` inside `TESObjectWEAP::Fire` (0x14034d656). Our wrapper points the shot
   at the chosen target or limb, or past it, and counts the rounds.
5. The damage number and critical are set at the call of `QueueActorHitMe` in `Actor::CombatHit` (0x140e05dc3). The game does the rest (limbs, blood, death, experience).

## 1. Actors, hostility, combat state

| What | Address / offset | State |
|---|---|---|
| ProcessLists* | [0x1458cee98]; high actor handles: BSTArray<u32 handle> at +0x40 | C |
| handle -> referenced actor | 0x140023870 `(const u32* handle, Actor** out)`; out must be 0 before; adds a reference | C |
| actor -> handle | 0x140411410 `u32* (Actor*, u32* out)` | C |
| drop a reference | `lock dec [ref+0x28]`; if (result & 0x3ff)==0 call vtable slot 1 of the object at ref+0x20 | C-dis |
| hostile actors near the player | 0x140f0e900 `bool (ProcessLists*, BSScrapArray<u32>* or 0)`; pass 0 for yes/no only. Uses the game's own distances (indoors/outdoors) | C |
| hostile | 0x140d91080 `bool (Actor* self, Actor* other)` (what the script word IsHostileToActor calls) | C |
| would attack | 0x140d906e0 `bool (Actor* self, Actor* other, char attacked=-1)` | C |
| in combat with | 0x140dff960 `bool (Actor* self, Actor* other)` | C |
| in combat at all | 0x140dff2b0 `bool (Actor*)` = virtual 0x7F0 and not "ignoring combat" | C-dis |
| detection level | 0x140daa580 `int (Actor* self, Actor* target, int priority)`; > 0 = detected, -1000 = unknown. A request: the value is the last one computed | C; which priority value to pass: GUESS |
| dead | virtual 0x600 `bool (Actor*, bool notEssential)`; life states 1, 2, 5 (and 7 with false) | C |
| life state | ([actor+0x130] >> 17) & 15: 0 alive, 1 dying, 2 dead, 3 unconscious, 5 recycle, 6 restrained, 7 essential down, 8 bleeding out | C |
| essential / protected | 0x140d71fa0 `bool (Actor*, bool alsoProtected)`: bits 18 / 19 of [actor+0x43c] | C-dis |
| weapon state | ([actor+0x134] >> 1) & 7: 0 sheathed, 2 drawing, 3 drawn, 5 sheathing | C (0/2/3/5), rest GUESS |
| pointers in the actor | +0x300 AIProcess, +0x308 ActorMover, +0x328 CombatController, +0x380 combat target handle, +0xB8 cell | C |

CombatController: +0x40 CombatGroup, +0x48 CombatState, +0x60 behaviour controller, +0x68 attacker handle, +0x6c target handle, +0x188 first update done,
+0x189 stop combat, +0x18a stopping, +0x18b paused, +0x18c inactive (C-dis for 0x189..0x18c). Its lock is at +0x30.
CombatManager* is [0x1459d9dc8]. CombatGroup of any actor, the player included: virtual 0x790.

Start (what the console word StartCombat does, 0x1404f4220): 0x140e3b430 `AIProcess::EnterCombat(AIProcess*, Actor* self, Actor* target, 0)`, then
0x1408a0000 `CombatController::SetInactive(cc, false)`. The queue's task 97 (0x61) does the same: data[1] = actor handle, data[2] = target handle, data[3] = preferred target only. C.
Main thread only. If the player shoots an NPC, the game enters combat by itself (0x140e05300 AttackedBy).
Stop: 0x140d59d60 `QueueActorStopCombat(TaskQueueInterface* = [0x145ac64f0], Actor*)`. From any thread. C-dis. Or set cc+0x189 = 1, but that needs UpdateCombat to run (release the hold first).
Never call virtual 0x800 (StopCombat) from another thread: it deletes the controller.
Because a held actor skips UpdateCombat, "target lost" never ends its combat: the end of a fight is our decision, and we must queue StopCombat for each one or release them.

## 2. Holding an actor

| Way | What it does | Breaks |
|---|---|---|
| **UpdateCombat slot 0x7F8** (recommended) | no decisions, no shots, combat stays on, weapon stays drawn, animation goes on | combat timers and the target do not refresh while held |
| cc paused: 0x14089ff80 `(cc)` / resume 0x14089ffb0 `(cc)` | the game's own pause for "ignore combat": aborts the running behaviour threads, resume builds the tree again | aborting in the middle of a burst: call 0x140e01170 StopAttack first |
| SetRestrained: 0x140d8a0d0 `(Actor*, bool)` + 0x140daeec0 `(Actor*)` ClearPath | life state 6 and StopMoving; UpdateCombat itself skips restrained actors | also a life state: bleedout, death and scripts look at it. For the PLAYER it blocks all controls (the input gate wants life state 0) |
| tcai: byte [0x1437559f0] | 0 = every CombatController::CheckShouldUpdate (0x14089d230) fails | all or nothing; good as a first test |
| SetActorsAI / `tai` on an actor: 0x140d8c870 `SetProcessMe(Actor*, bool on, bool stopVoice)` | flag bit 1 of [actor+0x2d0], character controller immobile, speed 0 | the whole of Actor::Process stops: no packages, speech timers, magic; not wanted |
| `tai` without actor: 0x140f070f0 `(ProcessLists*)` | all AI, byte +0x214 | everything |
| SetUnconscious: 0x140d89f50 `(Actor*, bool)` | STOPS combat, plays the falling-over action, clears detection | wrong tool |
| Animation time per actor: slot 0x4F8 `Actor::UpdateAnimation(Actor*, float dt)` at 0x142d3f8b0 | pass dt * factor: 0 is a statue, also stops the breathing | only for special effects; the game's own per-actor multiplier (0x140fe3da0) works only while VATS runs |
| "SetDontMove" | not a console word in this exe (no such string in the table) | - |

StopMoving: 0x140daeda0 `(Actor*, float decelerationMult = 1.0f)`. C.
An actor in combat that is held can still finish a path it was given: always StopMoving / ClearPath when the hold begins.
NOT READ: whether the combat package run by AIProcess::Update moves the actor without the combat controller. Test this first.

The player: byte PlayerControls+0x251 (PlayerControls* = [0x1459da218]) blocks the player's input handlers (gate 0x140f445b0, C-dis; it lets input through while one certain
menu is open). It leaves menus and our own keys alone. The player's vtable (0x142d438e8) has an empty UpdateCombat: there is nothing to hold.

## 3. Attack on demand

`bool Actor::PerformAction(Actor*, BGSAction*, TESObjectREFR* target or 0)` 0x140e04fb0. C-dis. It builds a TESActionData with priority 2 and data 0 (equip index 0) and runs it (0x140f1e880).
Actions: `BGSDefaultObjectManager* m = 0x14006b2a0()`; action = *(void**)(m + 0x20 + index*8). C-dis. Indexes, read from the exe's name table at 0x1436ebc50 (32 bytes each):

37 RightAttack (melee), 39 RightRelease, 40 RightInterrupt, 56 Draw, 57 Sheath, 59 Right Power Attack, 108 Reload, 109 Bolt Charge, 110 Sighted, 111 Sighted Release,
112 Melee (gun bash), 113 Fire Single, 114 Fire Charge, 115 Fire Charge Hold, 116 Fire Auto, 117 Fire Empty, 118 Throw, 119/120 Enter/Exit Cover, 144..147 Gun Down/Relaxed/Alert/Ready.

- The right attack action for the weapon in hand: 0x140ca5b80 `int (Actor*)`: melee 37, gun 113, charge 114, hold 115, automatic 116. C. Used by the player's own attack key (0x140f48d00).
- NPC gun AI does the same: actions 113/114/116 to start, 39 to stop (CombatBehaviorContextGun::StartFiring 0x14088f360, StopFiring 0x14088f500). C. So one road serves the player and NPCs.
- One shot: action 113, nothing to release. Automatic: action 116, then stop with 0x140e01170 `StopAttack(Actor*, u32 equipIndex)`, which sends 39 for the firing states and 40 for the drawing states.
- Player: `PlayerControls::DoAction(PlayerControls*, int index, int priority=2)` 0x140f42fe0 also handles empty magazine and the events of a key press. C. Main thread. Use this one for the player.
- May this actor fire now: 0x140e00f60 `CanRangedAttack(Actor*, u32 equipIndex)`; melee 0x140e00ee0; thrown 0x140e00fb0.
- State of the attack: 0x140e007c0 `int GetAttackState(Actor*, u32 equipIndex)`: 0 none, 8..10 drawing a bow, 15 fire, 16 firing (automatic), 17 fired. The attack is over when it is 0 again. C (15..17), 0 = none C.
- Draw / holster: virtual 0x648 `void (Actor*, bool draw)`: 0x140d74260 for NPCs, 0x140efb9d0 for the player. C.
- Reload: action 108; the magazine is filled by the animation's end through 0x140dfd310. Rounds in the magazine: 0x140d8ea40 `u32 (Actor*, u32 equipIndex)`.
- Melee: action 37 or 59. The blow lands at the animation's hit event: 0x140e03700 (DoMeleeAttack) looks for the target itself with 0x140e014e0/0x140e060a0. For an NPC it must be its combat
  target ([actor+0x380]). A planned miss: change the CombatHit call at 0x140e03aad.
- Grenades: action 118, equip index 2 for thrown weapons is a GUESS (ask 0x140dffdd0 `GetWeaponEquipIndex(Actor*, u32* out, instance*)`). The arc must be solved for the angle: 0x1410b8990 gives only straight angles;
  the game uses FindAngleOfProjectile 0x1410afb10 `float (float vec[3], float speed, float gravity, bool)` (called at 0x140fe4cc0, C-dis: result in xmm0, NEGATED into launch data 0x50; last argument false;
  it overwrites vec[2]). Speed = [projectile+0xc8], gravity = [projectile+0xc4], as read at 0x140fe4c60..0x140fe4c98.
- Turning to the target: 0x140fe0090 `(Actor*, NiPointer<NiAVObject>*, bool melee)`: heading and pitch at once, as VATS does it, works outside VATS (static, C-dis). Heading only: 0x140d720c0 `(Actor*, float)`.
  Smooth for NPCs, called each frame until true: 0x140e46aa0 `bool AIProcess::AimAtTarget(AIProcess*, Actor*, TESObjectREFR* target, bool highArc, float tolerance, int losLocation)`. C.

### The shot itself
Animation event -> 0x140f6e370 WeaponFireHandler -> 0x14034d490 `TESObjectWEAP::Fire(instance*, TESObjectREFR* shooter, u32 equipIndex, TESAmmo*, AlchemyItem*)` once per round.
Fire fills ProjectileLaunchData, calls SetOriginAndDirection (0x140fcada0) at **0x14034d656 (bytes E8 45 D7 C7 00)**, adds the weapon's spread, launches (0x140fca260), sends the event, takes the ammunition.

ProjectileLaunchData (C-dis where marked *): 0x00 origin (3 floats)*, 0x18 projectile*, 0x20 shooter*, 0x28 combat controller*, 0x30 weapon + 0x38 instance*, 0x40 ammo*, 0x48 equip index*,
0x4C heading*, 0x50 pitch (down is positive)*, 0x54 roll, 0x58 target reference*, 0x60 cell*, 0x68 spell*, 0x78 poison*, 0x84 power, 0x88 scale*, 0x8C spread multiplier*, 0x90 target limb,
0x94 always hit*, 0x95 no damage outside combat*, 0x96 auto aim*, 0x98 deferred*, 0x99 tracer*, 0x9A force the spread*, 0x9B intentional miss*, 0x9C allow 3D*, 0x9D penetrates*, 0x9E ignore near collisions*.

Where the direction comes from today:
- player: the point at player+0x720 (3 floats, C-dis), if the camera looks that way, else the camera's own direction. With our high camera both are wrong: hence the hook.
- NPC in combat: normally CombatController::GetAimLocation (0x1408a0240) from its aim controllers; if none is active the function returns FALSE and Fire does nothing.
  If the NPC is fleeing (0x140d97220 `bool IsFleeing(Actor*)`), the direction of the gun itself (fire node) is used instead. C.
  A paused NPC probably has no active aim controller (GUESS), so our wrapper must return true whatever the original returned: the origin is already filled in by then (C: it is set before the aim test).

Wrapper at 0x14034d656, `bool (ProjectileLaunchData*)`, calls the original, then, if the shooter is the one whose turn it is:
- rounds used up: return false. Fire then ends without a bullet, sound or ammunition: EXACTLY N rounds, however late the release comes.
- hit: angles from origin to the target's body part with 0x1410b8990 `(const float vec[3], float* heading, float* pitch)`; 0x94 = 1 and 0x9A = 0 (no spread); 0x58 = target; 0x90 = limb.
  For shotguns set 0x9A = 1 and a small 0x8C, as VATS does.
- miss: 0x9B = 1 and 0x58 = target: Projectile::IsValidImpact (0x140fd3be0) then never counts a hit on that target, the bullet passes. Also aim beside it, so that it looks right. The bullet can still hit
  somebody else behind: as in the old games.
- 0x58 without an added reference is what the game does too (it drops its own one again); the target must live until Fire returns.
0x140fe4140 (VATS::SetProjectileLaunchData) is the model for all of it, including the miss beside the outline and the arc for falling projectiles.
Thread: Fire may run on a worker (it is called from animation events; the game's own queueing is written for that). GUESS as to which: the wrapper must only read a small state block guarded by atomics.
Not covered by that one call site: BeamProjectile's constructor calls the same function at 0x140fa4d7b, and a living flame at 0x140fb74c3 (it re-aims each update; the enclosing function has no name in our list).
Wrap those two as well, or change 0x140fcada0 itself in source; then exclude its other callers 0x14026876a (launch data constructor) and 0x140fe9027 (attack prediction), which are not shots and must not be counted. C (list of direct callers).
Obstacles stay real: "always hit" does not go through walls. Before the attack ask 0x1410b0dc0 `bool CalculateProjectileLOS(Actor*, BGSProjectile*, float speed, const float start[3], const float end[3], float* hitAt, TESObjectREFR** hitWhat, float* fraction)`.
QueueWeaponFire (0x140d585d0; console word FireWeapon) fires without any animation: only an emergency exit.
UseWeapon (0x140d80050 `InitiateUseWeaponPackage`; count, always hit, no damage, hold fire) is a package: it needs no combat and re-plans the whole AI. Slow to start; not for turns.

## 4. Numbers for the rules

ActorValue table: `av = 0x14006b1f0()` (object 0x1458cfff0); ActorValueInfo* at av + offset. All offsets C-dis from the registration code 0x14069b3a0:
Strength 0x248, Perception 0x170, Endurance 0xc0, Charisma 0x88, Intelligence 0x100, Agility 0x18, Luck 0x140, Health 0xd8, Sneak 0x228, Lockpicking 0x138, CritChance 0xa0, MeleeDamage 0x150, UnarmedDamage 0x260,
CarryWeight 0x80, SpeedMult 0x238, DamageResist 0xa8, EnergyResist 0x318, RadResistExposure 0x308, Rads 0x1d0, Aggression 0x10, Confidence 0x98, Assistance 0x40, Morality 0x158, Experience 0xd0,
PerceptionCondition 0x178, EnduranceCondition 0xc8, LeftAttackCondition 0x118, RightAttackCondition 0x1f8, LeftMobilityCondition 0x128, RightMobilityCondition 0x208, BrainCondition 0x78,
IgnoreCrippledLimbs 0xf8, ActionPointsRate 0x2a8. **ActionPoints 0x08** C-dis ("ActionPoints" created at 0x14069b87f, stored at 0x14069b88c).

- Read: 0x140df6c50 `float (ActorValueOwner* = actor+0x58, ActorValueInfo*)`. C-dis: **the first argument is actor+0x58, not the actor.** Permanent 0x140df6dd0, base 0x140df6ef0, same arguments.
- Change: 0x140df7140 `void (Actor* (NOT +0x58), int modifier: 0 permanent, 1 temporary, 2 damage, ActorValueInfo*, float amount, Actor* source)`. C-dis. Main thread.
- Our action points should be OUR number per actor (5 + Agility/2 as in the old games), not the game's value: the game drains and refills its own for sprinting and power attacks.
  Show ours; keep the engine's full.
- Crippled: 0x140df7870 `bool (Actor*, ActorValueInfo* limb condition)`; both legs at once 0x140df76c0 `u8 (Actor*)` = number of crippled legs, 0..2 (C).
- Light on an actor: 0x140dac2e0 `float (Actor*)`, higher is brighter. Armour rating: 0x140d97050 `float (Actor*)`; cached at [actor+0x47c], negative = to be computed again. C.
- The game's own hit chance: 0x140660e70 `CombatFormulas::GetVATSChanceToHit(TESObjectREFR* target, instance*, bodyPart*, float visiblePart)`. Player only (it reads the player itself). For NPCs we need our own formula anyway: write one for both.
- Skills: none in the game. Take e.g. small guns = 5 + 4*Agility + 15 per rank of the matching weapon perk.

Weapon in hand: 0x140dffd00 `instance* (Actor*, instance* out, u32 equipIndex)`; instance = {TESObjectWEAP*, InstanceData*}; release the InstanceData (dec [data+8], at 0 vtable slot 0 with 1).
Use InstanceData if not 0, else form+0x198 (same layout): 0x68 ammo, 0x98 ranged data (0x00 override projectile, 0x2C projectiles per shot, C-dis), 0xC0 attack seconds, 0xC4 reload speed, 0xC8 speed, 0xCC reach, 0xD0 min range,
0xD4 max range, 0xE0 damage out of range, 0xEC weight, 0xF4 action point cost (of VATS), 0x104 critical damage, 0x110 flags (bit 15 automatic, 9 charging, 11 hold to power), 0x130 magazine, 0x132 damage,
0x136 accuracy, 0x137 type (-1..6 melee, 7 bow, 8 staff, 9 gun, 10 grenade, 11 mine).
Projectile of weapon + ammo: 0x14034c870 `(weapon, ammo, instanceData)` (C). The range of values in +0xF4 was not looked up in the game data: the scale to old-style 3..7 points must be tuned.

## 5. Damage, death, events

Bullet hits -> Projectile::Update -> 0x140fd2f30 -> 0x140e05a30 `Actor::CombatHit(attacker, target, u32 equipIndex, Projectile* or 0)` -> builds HitData (0x140fbea70 bullets, 0x140fbe300 melee)
-> 0x140d58e50 `QueueActorHitMe(TaskQueueInterface*, Actor* target, HitData*)` -> main thread: 0x140e01630 DoHitMe -> 0x140d79eb0 `DoDamage(Actor* target, float, Actor* source)` -> death.

HitData: 0x40 attacker handle, 0x44 target handle, 0x48 source, 0x58 weapon, 0x90 health damage, 0x94 total, 0x98 physical, 0x9c limb damage, 0xac stagger, 0xc0 critical multiplier, 0xc4 flags, 0xd0 limb.
Flags: 0x08 critical (C-dis), 0x20 fatal, 0x40 dismember, 0x80 explode, 0x100 cripple (C); 0x4000 = "outcome is not to be computed".

Our numbers: replace the call at **0x140e05dc3 (bytes E8 88 30 F5 FF)**; second caller 0x140fccedf in Projectile::Update (bytes E8 6C BF D8 FF; continuous damage, GUESS). Write 0x90, 0x9c and 0xd0, clear 0x1E0, call 0x140fc17e0
`HitData::DetermineOutcome(HitData*)` again (it sets fatal / dismember / cripple from the new numbers), then the original. DoDamage still multiplies by the difficulty for or against the player: divide by it or set the difficulty to 1:1.
Kill outright: 0x140d78330 `Actor::Kill(Actor*, Actor* killer, float damage, bool sendEvent, bool ragdollNow)`: it queues itself, any thread. C.
Damage without a weapon (poison, fire): 0x140d79eb0, main thread.

Event sinks: an object whose vtable is {destructor, `int ProcessEvent(this, const event*, source*)`}; return 0 to let the others see it. All register functions take the sink only:

| Event | Register | Unregister | Content |
|---|---|---|---|
| weapon fired (once per round, melee too) | 0x14034a970 | 0x14034a990 | {instance* weapon, TESObjectREFR* shooter, array of projectiles*} C-dis |
| hit | 0x140436010 | 0x140436040 | TESHitEvent = copy of HitData first, names after; rest GUESS |
| dying / dead | 0x1404356e0 | 0x140435710 | {NiPointer dying, NiPointer killer, bool dead} C |
| combat state | 0x140435020 | 0x140435050 | {NiPointer actor, NiPointer target, u32 state: 0 none, 1 combat (C-dis: 1 writes 2.0 into the CombatState value), 2 searching} |

Weapon fired and hit: register / unregister C (the called bodies add to / remove from the list). Death and combat state: the same (C).
The sources lock themselves; a sink may be called on a worker thread. Sinks must live for ever: we never unload.

## 6. Whose brain

Own AI for the turns. The game's behaviour trees are continuous (timers in real seconds, several threads per actor, suppression, cover moves without a price) and cannot be asked "what would you do for 8 points".
Reuse of the game's parts, which are all plain functions:
- who is in the fight and whom it hates: the game's combat groups, hostility, detection.
- target choice: keep cc+0x6c; if it is dead or gone, nearest visible hostile. Changing: 0x14089e440 `CombatController::SetTarget(cc, Actor* or 0)` (C), only from inside that actor's own update.
- fight style: 0x140dfcb30 `TESCombatStyle* GetCombatStyle(Actor*)`: melee/ranged preference; Confidence decides on fleeing (0 always .. 4 never).
- line of fire: 0x1410b0dc0. In range: 0x1410b8420 `bool IsInAttackRange(Actor*, TESObjectREFR* target, float extra)`.
- best weapon: 0x140d8e290 `void EquipBestWeapon(Actor*)` (C).
Turn of an NPC: (1) health under a quarter and low Confidence: walk away with all points; (2) has a stimpak and under a third: use it (2 points, by 0x140df7140 on Health and removing the item, or Actor::DrinkPotion road);
(3) magazine empty: reload (2); (4) can fire from here with a chance over ~25 %: fire while points last, a burst if the weapon is automatic and the target is near; (5) else step towards the nearest hex with
line of fire (prefer hexes beside cover), then again from (4); (6) nothing possible: end the turn. Cap each step at 5 s of real time, else end the turn.
Later, optionally: for creatures with odd attacks (deathclaw, sentry bot, mirelurk queen) release the hold for a fixed time (2..4 s) and let the game's AI act: "real-time turn". This needs no new code but the timer.

Followers count as combatants of the player's side with the same AI. Turrets: Actors too; no movement.
Sequence = 2 * Perception, ties by Agility, as in the old games. The attacker of an unprovoked attack goes first.

## 7. Threads

- Actors are processed in job lists (functions named in the table at 0x143788ec0..), so UpdateCombat, animation events, Fire and CombatHit may run on a worker while our frame function does not.
- Main thread id: [0x145ac64e8]. The queue (TaskQueueInterface* [0x145ac64f0]) is emptied by the main thread in Main::OnIdle; its Queue... functions run the task AT ONCE when called on the main thread
  (path.inl puts the task in by hand for that reason: do the same for StopCombat, EnterCombat (task 97)).
- PerformAction / DoAction: called by the game both on the main thread (keys) and from combat jobs, one actor at a time.
- Pausing a controller aborts its threads: only inside our UpdateCombat replacement for that same actor (the game is then in that actor's own update), never from our frame function.
  The same place is right for StopMoving and for starting the attack of an NPC. So the UpdateCombat replacement is the NPC's "turn step"; the frame function only advances the turn state.

## 8. Order of tests

1. tcai + own hostile NPC: does it stand still, drawn, breathing? Does its combat package walk on? 2. The UpdateCombat slot with a hold flag for all. 3. PerformAction(113) from the replacement on one NPC: one shot? Which attack states follow?
4. The Fire wrapper: aim, miss flag, N rounds of an automatic weapon. 5. Player with DoAction and the high camera. 6. The hit wrapper. 7. Stop of combat and save/load during a held fight (the hold is ours and not in the save).

## 9. Open

- Replaced UpdateCombat also skips its last step UpdateCombatData and the "stop combat" of a DEAD actor: call the original for dead, dying and bleeding actors.
- Whether an NPC that is held keeps its gun raised (gun states 144..147 are set by behaviours we stop), and whether Fire Single works from the lowered state without "Gun Ready" first.
- Detection priorities, thrown weapon equip index.
- The exact threads (worker or main) of UpdateCombat and Fire. The recipe above does not depend on it.
- Power armour, mounted guns, scenes and quest fights that force packages: not looked at.

## 10. As built, and what running it showed

Files in rhi/classic: `combat_engine.inl` (hold, orders, guns, hooks), `turns.h` (the rules, no game in it; `turns_test.cpp`), `combat_hits.inl` (reactions), `combat_show.inl` (everything that is shown), `combat.inl`
(the turns, the player, keys, console words). `combat_move_stub.inl` is empty as soon as `hexmove.inl` lies beside it; `combat_aimed_stub.inl` went when aimed.inl came. The combat files must be included after those and after `floattext.inl` and `bar.inl`.

For others to call, main thread only:
- `fight::FireAt(void* shooter, void* target, const float at[3])`: one shot of anybody at a point of the world. `fight::FireBusy()`: not over yet (combat::Frame asks it every frame). `fight::FireHits()`: the hits it had.
- `fight::Press(1 end the turn | 2 end the fight | 3 next way to attack)`: `bar::fightPress`.
- `aimed::Chance` returns per cent; under 0 the turns' own figure counts. `aimed::Outline(actors, n)` is told whenever the list of living enemies the player can see changes, n = 0 when there is none.

Held actors
- The replaced UpdateCombat holds everybody with a combat controller; the update runs on worker threads. Orders are carried out in the actor's own update.
- The game drops hits on whoever is not among the targets of one's combat group: EnterCombat (0x140e3b430) first.
- A creature whose attacks its brain chooses (mole rat) refuses action 37: its own brain runs until it has struck once. Somebody who sits or leans does not get the weapon out while held: its own brain runs until it is out.

Guns
- `Actor::ChangeGunState(a, state)` 0x140e05100. State 2 ("gun down") after a shot is only said by the graph, the barrel stays up. State 1 (relaxed) brings it down. Raising: state 0 from "down", 5 from relaxed.
- The game raises guns by itself in AIProcess::UpdateGunState (call at 0x140e498b8): refused for those we hold.
- The gun stays up 500 ms after the last round (`kGunHoldMs`; `F4RHI_CLASSIC_GUNHOLD` in ms to try others), then goes down; recoil and bolt play out. The next shot waits until the barrel is within 10 degrees of the target, 1.2 s at most.
- Where the barrel points: `GetFireNode` 0x140d979b0, node +0x80 direction, +0xa0 place.

Hits (Actor::DoHitMe 0x140e01630, called at 0x140d60d61, on the thread that found the hit)
- hit+0xac (0..4) asks for a stagger: Actor::Stagger 0x140da6a40(actor, level, action, hit) picks the motion by the struck part (0x140da6c90: body part data +0x115). Ordinary rounds carry 0. We ask for 1 to 3 by `turns::Reaction`
  (share of the whole health, critical or not); 60 % at once, or 30 % by a critical hit, knocks down (KnockExplosion 0x140e73f40).
- The bending of the back in the same function (action 001abc86 and the variables SpineXTwist, SpineYTwist, SpineZTwist) shows nothing, even at 45 degrees on each axis, gun drawn or not, although the action is taken. Not used.
- A stagger would carry people 40 to 78 units. They are put back to within 24 units of where they stood (console's SetPos task) while it plays. Who is knocked down keeps the place where he lies.
- Staggered: bit 9 of actor+0x134. Knocked down: bits 21 to 24 of actor+0x130.
- The others' next act waits until the one who was hit is itself again, 1.2 s at most; the player's own input does not wait.
- Limbs: 0 torso, 1 head, 6 7 left arm, 8 9 right arm, 10..12 left leg, 13..15 right leg.

The crosshair (`combat_cross.inl`, its picture `cross_paint.h`)
- In the player's own turn over a living enemy of the fight, and outside a fight, with the weapon in hand, wherever the pointer is; not over the bar and not while the body parts are chosen: a shaded red ring with four short points, four dark ticks and a dot inside, 49 pixels at 2160 lines, and over somebody the chance that the shot will use, or an X. The reason for the X goes to the message screen once, at the click.
- It is drawn from `combat::Draw`, called in floattext's AtEnd. While it is there `hexmove::aiming` is true: no hex, no arrow, and the left click is an attack. In a fight a click elsewhere walks; outside one, with the weapon in hand, it attacks the place.
- Painting it takes 0.4 to 0.7 ms (cross_paint_test.cpp, without the game), only when the number changes; the first one (8 ms) comes with the beginning of the fight.
- `hexmove::Cost` gets the price of the way under the arrow. `hexmove::use::fightPoints` and `fightSpend` are set: using things is paid for.
- An enemy has the outline when at least one of five rays from the player reaches it; one enemy is looked at anew every 80 ms.

Who flees: under a quarter of the health and with a Confidence under 3; as far as the points last, over the hexes, else led by its own brain.

Shader package: a game folder with a package older than "walls that are cut have solid tops" shows white patches and a player cut in half. Take the current `f4rhi_shaders.bin`.

Known: how enemies find their way has major problems and is being worked on.

Not looked at: saving and loading during a fight, power armour, mounted guns, grenades and mines, quest scenes that force packages, perks of the others.
