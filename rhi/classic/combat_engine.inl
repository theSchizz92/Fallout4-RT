// The classic mode's turn-based combat, part 1: what it needs of the game (facts: docs\classic\notes_combat.md). Part of f4rhi.cpp.
//
// Nobody is switched off. One entry of the actors' function table, Actor::UpdateCombat, is replaced: an actor whose turn it is not
// is not asked what it wants to do, so it stands there, weapon drawn, breathing. The same replacement is where an actor does what
// it was told ("fire once at him"), because the game is then in that very actor's own update. The shot itself is the game's: its
// action, its animation, its projectile, its sound. Only its direction is ours: the one call that works it out is wrapped, and the
// same place refuses every round that nobody was allowed to fire.
#include "turns.h"
extern "C++" {
namespace fight {
using classic::Exe; using classic::At; using classic::Global;
static double NowMs() { return hexmove::PlayMs(); }   // the time that is played: in all of the combat no limit runs out while a menu is open or no picture comes. (::NowMs: the clock on the wall, for what our own work costs)
struct P3 { float x, y, z; };
template <class T> static T min(T a, T b) { return b < a ? b : a; } template <class T> static T max(T a, T b) { return a < b ? b : a; }
template <class R, class... A> static R Fn(size_t rva, A... a) { return reinterpret_cast<R (__fastcall*)(A...)>(Exe() + rva)(a...); }
enum : size_t { kProcessLists = 0x58cee98, kTaskQueue = 0x5ac64f0, kControls = 0x59da218, kUpdateCombatSlot = 0x2d3fbb0, kUpdateCombat = 0xdff330 };
enum : size_t { kPerception = 0x170, kAgility = 0x18, kLuck = 0x140, kStrength = 0x248, kHealth = 0xd8, kConfidence = 0x98, kActionPoints = 0x08 };
static const int kFire = 113, kFireCharge = 114, kFireAuto = 116, kReload = 108, kMelee = 37, kLetGo = 39;
static bool Automatic(int action) { return action == kFireAuto || action == kFireCharge; }

static float* Place(void* a) { return &At<float>(a, 0xd0); }
static int Life(void* a) { return (At<unsigned>(a, 0x130) >> 17) & 15; }                    // 0 alive, 1 dying, 2 dead, 7 essential down, 8 bleeding out
static bool Down(void* a) { const int l = Life(a); return l == 1 || l == 2 || l == 3 || l == 5 || l == 7 || l == 8; }
static bool Dead(void* a) { const int l = Life(a); return l == 1 || l == 2 || l == 5; }
static int Drawn(void* a) { return (At<unsigned>(a, 0x134) >> 1) & 7; }                     // 0 sheathed, 2 drawing, 3 drawn
static void* Player() { return Global(classic::kPlayer); }
static unsigned FormId(void* a) { return At<unsigned>(a, 0x14); }
static float Dist(const float* a, const float* b) { const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return sqrtf(x * x + y * y + z * z); }
static float Value(void* a, size_t av) { char* t = Fn<char*>(0x6b1f0); void* info = t ? At<void*>(t, av) : nullptr; return info ? Fn<float>(0xdf6c50, static_cast<void*>(static_cast<char*>(a) + 0x58), info) : 0; }
static float BaseValue(void* a, size_t av) { char* t = Fn<char*>(0x6b1f0); void* info = t ? At<void*>(t, av) : nullptr; return info ? Fn<float>(0xdf6dd0, static_cast<void*>(static_cast<char*>(a) + 0x58), info) : 0; }
static bool Hostile(void* a, void* b) { return Fn<bool>(0xd91080, a, b); }
static bool InCombat(void* a) { return Fn<bool>(0xdff2b0, a); }
static int Attacking(void* a) { return Fn<int>(0xe007c0, a, 0u); }                          // 0 none, 15 fire, 16 firing (automatic), 17 fired
static unsigned Magazine(void* a) { return Fn<unsigned>(0xd8ea40, a, 0u); }
static void* Action(int i) { char* m = Fn<char*>(0x6b2a0); return m ? At<void*>(m, 0x20 + 8 * (size_t)i) : nullptr; }
static const char* Name(void* a) { const char* n = Fn<const char*>(0x40b760, a); return n && *n ? n : "somebody"; }   // TESObjectREFR::GetDisplayFullName
static P3 AimPoint(void* target) { P3 p{ 0, 0, 0 }; Fn<P3*>(0x10aed90, &p, target, 3); return p; }   // CombatUtilities::GetTargetAttackLocation: the chest
static void Release(void* ref) { if (!((InterlockedDecrement(reinterpret_cast<volatile long*>(static_cast<char*>(ref) + 0x28))) & 0x3ff)) { void* o = static_cast<char*>(ref) + 0x20; (*reinterpret_cast<void (__fastcall***)(void*)>(o))[1](o); } }
static void* Resolve(unsigned handle) { void* a = nullptr; Fn<bool>(0x23870, (const unsigned*)&handle, &a); return a; }   // adds a reference
static unsigned HandleOf(void* a) { unsigned h = 0; Fn<unsigned*>(0x411410, a, &h); return h; }
// The weapon in hand as numbers.
struct Weapon { unsigned form = 0; int type = 9; bool automatic = false, melee = false, charges = false; unsigned magazine = 0; float range = 0, minRange = 0, damage = 0; int pellets = 1; void* projectile = nullptr; float speed = 0; };
static Weapon InHand(void* a)
{
    Weapon w; void* inst[2] = {}; Fn<void*>(0xdffd00, a, static_cast<void*>(inst), 0u); char* f = static_cast<char*>(inst[0]); if (!f) { w.type = -1; w.melee = true; return w; }
    char* d = inst[1] ? static_cast<char*>(inst[1]) : f + 0x198; w.form = FormId(f); w.type = At<signed char>(d, 0x137); w.melee = w.type >= -1 && w.type <= 6; w.automatic = (At<unsigned>(d, 0x110) >> 15) & 1; w.charges = (At<unsigned>(d, 0x110) >> 9) & 1; w.magazine = At<unsigned short>(d, 0x130); w.damage = At<unsigned short>(d, 0x132); w.range = At<float>(d, 0xd4); w.minRange = At<float>(d, 0xd0);
    if (char* r = At<char*>(d, 0x98)) w.pellets = (int)At<unsigned>(r, 0x2c);
    if (!w.melee) if (void* p = Fn<void*>(0x34c870, static_cast<void*>(f), At<void*>(d, 0x68), static_cast<void*>(d))) { w.projectile = p; w.speed = At<float>(p, 0xc8); }
    if (inst[1] && !InterlockedDecrement(reinterpret_cast<volatile long*>(static_cast<char*>(inst[1]) + 8))) (*reinterpret_cast<void (__fastcall***)(void*, int)>(inst[1]))[0](inst[1], 1);
    return w;
}

// How the game starts a gun (exe+0xca5c10). A "charging attack" weapon that is an automatic (minigun, Gatling laser) has to spin up: for the
// player its graph (WeaponChargeSM in WeaponBehavior.hkx) leaves the firing state by "attackReleaseCharge", which is all that action 39 sends
// for him, and only if it was started by action 114. Started by 116 it fired on whatever we did. The others are sent the plain events both ways.
static int FireAction(const Weapon& w, bool player) { return w.melee ? kMelee : !w.automatic ? kFire : player && w.charges ? kFireCharge : kFireAuto; }
static void Event(void* a, const char* name)   // an event for its animation graph, past the actions
{
    __try { void* s = nullptr; Fn<void*>(0x1b41d40, &s, name); void* const h = static_cast<char*>(a) + 0x48; reinterpret_cast<bool (__fastcall*)(void*, void* const*)>((*reinterpret_cast<void***>(h))[1])(h, &s); Fn<void>(0x1b41e60, &s); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---- the gun goes up for a shot and comes down after it ----
// Actor::ChangeGunState does it, by the actions the game's own AI uses. What the graph says is read as that function reads it.
static std::atomic<int> gunLow{ 1 }; static std::atomic<bool> gunEarly{ true };   // gunLow: 1 relaxed (the barrel really goes down), 2 "gun down" (after a shot the graph only says so: the barrel stays up), 0 leave the guns alone; gunEarly: ask from the shot on (the graph still ends the recoil and the bolt's way first), not from the end of the attack
static int GunState(void* a)   // 6 sighted, 2 down, 1 relaxed, 3 alert, 5 ready
{
    const int s = (At<unsigned>(a, 0x134) >> 14) & 15; if (s == 6 || s == 8) return 6; void* const h = static_cast<char*>(a) + 0x48; const auto get = reinterpret_cast<bool (__fastcall*)(void*, unsigned, int*)>((*reinterpret_cast<void***>(h))[0x90 / 8]);
    int down = 0, ready_ = 0; if (get(h, 0x18, &down) && down) return 2; const bool ok = get(h, 0x19, &ready_); return ok && ready_ == 2 ? 1 : ready_ == 1 ? 3 : 5;
}
static const double kGunHoldMs = 500; static double gunHold = kGunHoldMs;   // so long the gun stays up after the last round has left (F4RHI_CLASSIC_GUNHOLD: other milliseconds); a shot within that time finds it up
static bool GunIsLow(int s) { return s == 2 || s == 1; }
static bool Barrel(void* a, float* to, float* from = nullptr)   // where the gun's muzzle node points and is
{
    __try { char* n = Fn<char*>(0xd979b0, a, 0u); if (!n) return false; memcpy(to, &At<float>(n, 0x80), 12); if (from) memcpy(from, &At<float>(n, 0xa0), 12); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static float Rise(void* a) { float r[3]; return Barrel(a, r) ? asinf(max(-1.f, min(1.f, r[2]))) / view::kRad : 0; }   // degrees over the level
static bool Spot(void* a, P3& to);   // a shot at a place, not at somebody: which
static float Off(void* a, void* target)   // degrees between the barrel and the line to the target; -1: not known
{
    float r[3], p[3]; P3 t; if ((!target && !Spot(a, t)) || !Barrel(a, r, p)) return -1; if (target) t = AimPoint(target); const float d[3] = { t.x - p[0], t.y - p[1], t.z - p[2] }, l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 0.01f; return acosf(max(-1.f, min(1.f, (r[0] * d[0] + r[1] * d[1] + r[2] * d[2]) / l))) / view::kRad;
}
struct Gun { std::atomic<double> shotAt{ 0 }; double asked = 0, first = 0, looked = 0, seenLow = 0; int asks = 0; bool gun = false, told = true; float aim[3] = {}; double order = 0, still = 0; float off = -1; };   // one an actor; only its own thread writes, but for shotAt
static bool Reeling(void* a), Staggering(void* a); static int Knocked(void* a);   // hit a moment ago; out of step; off its feet (combat_hits.inl)
static bool Loads(void* a) { return ((At<unsigned>(a, 0x134) >> 14) & 15) == 4; }   // the reload is being played
static bool Lower(Gun& g, void* a)   // every update while it has nothing to do; true: it is down
{
    const int low = gunLow.load(); if (!low || Drawn(a) != 3) return true; const double now = NowMs(); if (now - g.looked > 400) { g.looked = now; g.gun = InHand(a).type == 9; } if (!g.gun) return true; if (Reeling(a)) return false;
    const int s = GunState(a); const double shot = g.shotAt.load(); if (shot && now - shot < gunHold) return false;
    if (GunIsLow(s)) {
        if (g.told) return true; const double t = shot ? now - shot : 0; if (!g.seenLow) { g.seenLow = now; Log("combat: %08x: the gun may go down %.0f ms after the shot (asked %d times, first after %.0f ms); gun state %d", FormId(a), t, g.asks, shot ? g.first - shot : 0, s); }
        const float r = Rise(a); float b[3] = {}; Barrel(a, b); const float off = acosf(max(-1.f, min(1.f, b[0] * g.aim[0] + b[1] * g.aim[1] + b[2] * g.aim[2]))) / view::kRad; if (r < -12 && (!shot || off > 20)) { Log("combat: %08x: the gun is down %.0f ms after the shot: the barrel points %.0f degrees under the level, %.0f degrees off where it fired", FormId(a), t, -r, shot ? off : 0); g.told = true; g.shotAt = 0; }
        else if (now - g.seenLow > 2500) { g.seenLow = now; if (g.asks++ > 4) { Log("combat: %08x: the gun stays up: barrel %.0f degrees over the level", FormId(a), r); g.told = true; g.shotAt = 0; } else Fn<bool>(0xe04fb0, a, Action(low == 1 ? 145 : 144), static_cast<void*>(nullptr)); } return g.told;   // the graph says it is low and it is not: the action again
    }
    if (g.told) { g.told = false; g.asks = 0; g.seenLow = 0; } if (now - g.asked < 30) return false; g.asked = now; if (!g.asks++) g.first = now; const bool ok = Fn<bool>(0xe05100, a, low); static std::atomic<int> said{ 0 }; if (g.asks == 100 && said++ < 10) Log("combat: %08x: the gun does not go down: state %d, attack state %d, the last answer %s", FormId(a), s, Attacking(a), ok ? "yes" : "no"); if (g.asks > 100) g.asked = now + 1000; return false;
}
static bool Raise(Gun& g, void* a, void* target, double since)   // before a shot; true: it is up
{
    if (!gunLow.load()) return true; const double now = NowMs(); const int s = GunState(a); if (g.told || g.seenLow) { g.told = true; g.seenLow = 0; } if (GunIsLow(s) && now - g.asked > 30) { g.asked = now; Fn<bool>(0xe05100, a, s == 2 ? 0 : 5); return false; }
    if (GunIsLow(s)) return now - since > 1000; const float off = Off(a, target); if (off < 10 || now - since > 1200) return true;
    if (g.order != since) { g.order = since; g.still = now; g.off = off; } else if (fabsf(off - g.off) > 1.5f) { g.still = now; g.off = off; } return now - since > 250 && now - g.still > 120 && off < 60;   // very near the muzzle stands beside the line and never points at him: up is where it stops moving
}
static Gun playerGun; static std::atomic<int> moment{ 0 }; static std::atomic<void*> pictureOf{ nullptr };   // tests' pictures: 1 the gun is up, 2 the shot has left

// ---- who is in it ----
// A unit's orders are given by the main thread and carried out in the actor's own update, which may run on another thread.
enum Order { kNone, kAttack, kReloading, kWalk };
struct Unit {
    std::atomic<void*> actor{ nullptr }; unsigned handle = 0;
    std::atomic<bool> held{ false }, entered{ false };      // held: asked for; entered: its controller is paused and it was stopped
    std::atomic<int> order{ kNone }, phase{ 0 }, result{ 0 };   // phase: 0 to begin, 1 turning, 2 firing, 3 done, 4 its own brain strikes, 5 its own brain draws the weapon; result: 1 done, -1 the game refused, -2 took too long
    std::atomic<void*> target{ nullptr }; std::atomic<int> action{ kFire }; double since = 0, busy = 0; int tries = 0; unsigned stateSeen = 0; bool raised = false;
    std::atomic<bool> fill{ false }; bool filled = false, undrawn = false; double refusedAt = 0, turnedAt = 0; float heading = 0;   // fill: the main thread is to load the weapon (Fill), nothing goes on before that; filled: it was, in this act; refusedAt: since when the game says no to the action; turnedAt: when it last turned; undrawn: its weapon did not come out the last time, so it is not waited for long again
    std::atomic<bool> endRun{ false };   // its way is over: the action that ends a run (95, ActionMoveStop) is asked for once, on its own thread
    Gun gun; float stood[3] = {}; float drift = 0;                   // how far it got while it was held
};
static Unit units[64]; static std::atomic<int> unitCount{ 0 };
static std::atomic<bool> holdAll{ false }, governed{ false };   // governed: no round leaves a gun without leave
static Unit* Find(void* a) { const int n = unitCount.load(std::memory_order_acquire); for (int i = 0; i < n; ++i) if (units[i].actor.load(std::memory_order_relaxed) == a) return &units[i]; return nullptr; }
static Unit* Add(void* a)   // main thread
{
    if (Unit* u = Find(a)) return u; int n = unitCount.load(), i = 0; while (i < n && units[i].actor.load()) ++i; if (i == (int)std::size(units)) return nullptr;
    Unit& u = units[i]; u.handle = HandleOf(a); void* r = Resolve(u.handle); if (r != a) { if (r) Release(r); return nullptr; }   // the reference is kept until Drop
    u.held = false; u.entered = false; u.order = kNone; u.phase = 0; u.result = 0; u.target = nullptr; u.stateSeen = 0; u.drift = 0; u.fill = u.filled = u.undrawn = false; u.gun.shotAt = 0; u.gun.told = true; u.gun.looked = 0; u.actor.store(a, std::memory_order_release); if (i == n) unitCount.store(n + 1, std::memory_order_release); return &u;
}
static bool Fill(void* a)   // main thread: the weapon in hand is loaded, by what the game itself does at the end of a reload (Actor::ReloadWeapon: ammunition is taken from whoever uses it up)
{
    __try {
        void* inst[2] = {}; Fn<void*>(0xdffd00, a, static_cast<void*>(inst), 0u); if (!inst[0]) return false; Fn<bool>(0xdfd310, a, static_cast<void*>(inst), 0u); if (inst[1] && !InterlockedDecrement(reinterpret_cast<volatile long*>(static_cast<char*>(inst[1]) + 8))) (*reinterpret_cast<void (__fastcall***)(void*, int)>(inst[1]))[0](inst[1], 1);
        if (!Magazine(a) && a != Player() && Hostile(a, Player())) { const unsigned n = InHand(a).magazine; Fn<void>(0xd8eb40, a, 0u, n ? n : 8u); }   // (an enemy never runs out)
        const unsigned now = Magazine(a); Log("combat: %08x: its weapon is filled without the animation: %u in the magazine", FormId(a), now); return now > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("combat: a weapon could not be filled"); return false; }
}
static void Unpause(void* a) { if (char* cc = At<char*>(a, 0x328)) if (At<char>(cc, 0x18b)) Fn<void>(0x89ffb0, static_cast<void*>(cc)); }

// ---- the leave to fire ----
static struct { std::atomic<void*> shooter{ nullptr }, target{ nullptr }; std::atomic<int> rounds{ 0 }, hits{ 0 }; std::atomic<unsigned> hitBits{ 0 }; std::atomic<float> scale{ 1 }; std::atomic<float> times{ 1 }; std::atomic<bool> pointed{ false }; std::atomic<float> x{ 0 }, y{ 0 }, z{ 0 }; std::atomic<int> spared{ 0 }, over{ 0 }; std::atomic<double> first{ 0 }, last{ 0 }, fell{ 0 }; } leave;   // spared: rounds of a burst that were not fired because the target fell; over: asked for beyond the leave; the times of the first and the last round and of the fall
// pointed: at x y z, not at the chest; hitBits: bit i = round i hits
static std::atomic<bool> fighting{ false }; static std::atomic<unsigned> shotAtUs{ 0 };   // shotAtUs: who fired at the player or his while no fight was on (that round was refused): the fight begins at once
static std::atomic<int> refusalsTold{ 0 };
static bool Beside(void* a) { return turns::Beside(turns::Hexes(Dist(Place(a), Place(Player()))), Place(a)[2] - Place(Player())[2]); }   // near the player and on his floor
static void* TargetOf(void* a) { const unsigned h = At<unsigned>(a, 0x380); void* const t = h ? Resolve(h) : nullptr; if (t) Release(t); return t; }   // whom he is after just now
static bool Ours(void* a)   // does this one need leave? The player, everybody in a fight in turns and near it; while there is none, only who goes for the player, or as an enemy for somebody beside him. Other people's fights are theirs, those of people who were in the last one too.
{
    if (!a || a == Player()) return true; const bool on = fighting.load(std::memory_order_relaxed); if (Unit* const u = Find(a)) if (on || u->held.load() || u->order.load() != kNone) return true;
    if (on && Dist(Place(a), Place(Player())) < 6000) return true; if (At<unsigned char>(a, 0x1a) != 0x41) return false;
    void* const t = TargetOf(a); return t && (t == Player() || (on ? Find(t) != nullptr : Beside(t) && Hostile(a, Player()) && !Hostile(t, Player())));
}
static std::atomic<int> shots{ 0 }, refused{ 0 }, blows{ 0 }; static std::atomic<float> hurt{ 0 };
static bool Spot(void* a, P3& to) { if (!leave.pointed.load() || leave.shooter.load() != a) return false; to = P3{ leave.x.load(), leave.y.load(), leave.z.load() }; return true; }
static void PointAt(const float* p) { leave.pointed = false; if (!p) return; leave.x = p[0]; leave.y = p[1]; leave.z = p[2]; leave.pointed = true; }
static void Permit(void* shooter, void* target, int rounds, unsigned hitBits, float scale = 1) { leave.rounds = 0; leave.pointed = false; leave.times = 1; leave.scale = scale; leave.shooter = shooter; leave.target = target; leave.hits = 0; leave.hitBits = hitBits; leave.spared = 0; leave.over = 0; leave.first = 0; leave.last = 0; leave.fell = 0; shots = 0; blows = 0; hurt = 0; MemoryBarrier(); leave.rounds = rounds; }
static bool Spare()   // a burst ends with its target: what has not left the gun stays in it, and nothing flies on into whoever stands behind. true: it has
{
    void* const t = leave.target.load(); if (!t || !Down(t)) return false; double none = 0; leave.fell.compare_exchange_strong(none, NowMs()); const int n = leave.rounds.exchange(0); if (n > 0) leave.spared.fetch_add(n); return true;
}
static void Forbid() { leave.rounds = 0; leave.shooter = nullptr; leave.target = nullptr; }
static void Point(char* d, void* target, bool hit, int round)
{
    const P3 to = leave.pointed.load() ? P3{ leave.x.load(), leave.y.load(), leave.z.load() } : AimPoint(target); P3 v{ to.x - At<float>(d, 0), to.y - At<float>(d, 4), to.z - At<float>(d, 8) }; const float l = sqrtf(v.x * v.x + v.y * v.y) + 0.01f;
    if (!hit) { const float side = ((round * 7 + (int)(NowMs())) & 1) ? 1.f : -1.f, off = 45.f + 12.f * (round % 4), x = v.x; v.x += side * off * v.y / l; v.y -= side * off * x / l; v.z += 8.f * (round % 3) - 4.f; }   // beside the body
    Fn<void>(0x10b8990, (const float*)&v.x, &At<float>(d, 0x4c), &At<float>(d, 0x50)); if (!target) return;   // a shot at a place: the way it flies is all there is to say
    At<char>(d, 0x94) = hit; At<char>(d, 0x9a) = 0; At<char>(d, 0x9b) = !hit; At<void*>(d, 0x58) = target; At<char>(d, 0x96) = 0;
}
using AimFn = bool (__fastcall*)(void*); static AimFn aimWas = nullptr, beamWas = nullptr;
static bool __fastcall HookAim(void* d)   // in TESObjectWEAP::Fire, once a round
{
    const bool was = aimWas(d); if (!governed.load(std::memory_order_acquire)) return was;
    __try {
        void* const shooter = At<void*>(d, 0x20), *const target = leave.target.load(); const bool mine = shooter && shooter == leave.shooter.load(); if (mine && shots.load() && leave.rounds.load() > 0 && Spare()) return false; int left = mine ? leave.rounds.fetch_sub(1) : 0; if (!mine && !Ours(shooter)) return was;
        if (left <= 0) { if (mine) { leave.rounds.store(0); if (shots.load()) leave.over.fetch_add(1); } refused.fetch_add(1); if (!mine && shooter && shooter != Player() && !fighting.load(std::memory_order_relaxed)) shotAtUs = FormId(shooter); if (refusalsTold++ < 40) Log("combat: a round of %08x was refused%s", shooter ? FormId(shooter) : 0, mine ? " (it had fired its number)" : ": it has no leave to fire"); return false; }
        const int round = shots.fetch_add(1); { const double now = NowMs(); if (!round) leave.first = now; leave.last = now; } const bool hit = (leave.hitBits.load() >> (round & 31)) & 1; if (target || leave.pointed.load()) Point(static_cast<char*>(d), target, hit, round);
        Log("combat: round %d of %08x at %08x, meant to %s; from %.0f %.0f %.0f, heading %.1f, pitch %.1f; the game had%s aimed it; thread %lu", round + 1, FormId(shooter), target ? FormId(target) : 0, hit ? "hit" : "miss", At<float>(d, 0), At<float>(d, 4), At<float>(d, 8), At<float>(d, 0x4c) / view::kRad, At<float>(d, 0x50) / view::kRad, was ? "" : " NOT", GetCurrentThreadId());
        { Gun* g = shooter == Player() ? &playerGun : nullptr; if (!g) if (Unit* u = Find(shooter)) g = &u->gun; if (g) { if (!Barrel(shooter, g->aim)) g->aim[0] = g->aim[1] = g->aim[2] = 0; g->shotAt = NowMs(); } if (!pictureOf.load() || pictureOf.load() == shooter) moment = 2; }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("combat: a round could not be aimed"); return was; }
}
static bool __fastcall HookBeam(void* d)   // a beam works its direction out a second time
{
    const float z = At<float>(d, 0x4c), x = At<float>(d, 0x50); const bool was = beamWas(d); if (!governed.load(std::memory_order_acquire)) return was;
    __try { if (At<void*>(d, 0x20) && At<void*>(d, 0x20) == leave.shooter.load()) { At<float>(d, 0x4c) = z; At<float>(d, 0x50) = x; return true; } } __except (EXCEPTION_EXECUTE_HANDLER) {} return was;
}
using HitFn = void (__fastcall*)(void*, void*, void*); static HitFn hitWas = nullptr;
static void __fastcall HookHit(void* queue, void* target, void* hit)   // Actor::CombatHit hands the finished hit on
{
    __try { if (governed.load() && target && hit) { blows.fetch_add(1); if (leave.times.load() != 1) { At<float>(hit, 0x90) *= leave.times.load(); At<float>(hit, 0x9c) *= leave.times.load(); } if (leave.scale.load() != 1 && At<unsigned>(hit, 0x40) == HandleOf(leave.shooter.load())) { const float k = leave.scale.load(); At<float>(hit, 0x90) *= k; At<float>(hit, 0x9c) *= k; At<unsigned>(hit, 0xc4) &= ~0x1e0u; Fn<void>(0xfc17e0, hit); Log("combat: a critical hit"); } const float h = At<float>(hit, 0x90); hurt.store(hurt.load() + h); void* a = Resolve(At<unsigned>(hit, 0x40)); Log("combat: %08x is hit by %08x for %.1f (health %.0f before), limb %d, flags 0x%x", FormId(target), a ? FormId(a) : 0, h, Value(target, kHealth), At<int>(hit, 0xd0), At<unsigned>(hit, 0xc4)); if (a) Release(a); } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    hitWas(queue, target, hit);
}
// A blow with the hand, a claw or a blade that has landed: here the dice are kept to, and nobody is hit without leave.
using BlowFn = void (__fastcall*)(void* attacker, void* target, unsigned index, void* projectile); static BlowFn blowWas = nullptr;
static void __fastcall HookBlow(void* attacker, void* target, unsigned index, void* projectile)
{
    if (governed.load(std::memory_order_acquire)) {
        const bool mine = attacker && attacker == leave.shooter.load(); if (!mine && !Ours(attacker)) { blowWas(attacker, target, index, projectile); return; } if (!mine || leave.rounds.fetch_sub(1) <= 0) { if (mine) leave.rounds.store(0); refused.fetch_add(1); if (!mine && attacker && attacker != Player() && !fighting.load(std::memory_order_relaxed)) shotAtUs = FormId(attacker); if (refusalsTold++ < 40) Log("combat: a blow of %08x was refused", attacker ? FormId(attacker) : 0); return; }
        const int round = shots.fetch_add(1); if (!((leave.hitBits.load() >> (round & 31)) & 1)) { Log("combat: a blow of %08x misses", FormId(attacker)); return; } if (void* t = leave.target.load()) target = t; Log("combat: a blow of %08x lands", FormId(attacker));
    }
    blowWas(attacker, target, index, projectile);
}

// ---- an actor's own update ----
using CombatFn = void (__fastcall*)(void*); static CombatFn combatWas = nullptr; static std::atomic<unsigned long long> heldUpdates{ 0 }; static std::atomic<unsigned> lastThread{ 0 };
static void Firing(void* a, double now)   // told after every attack with a gun: how it ended
{
    if (!shots.load()) return; const double last = leave.last.load(), fell = leave.fell.load(); char dead[120] = ""; if (fell) sprintf_s(dead, "; the target fell %.0f ms %s the last round, %d round(s) not fired", fabs(fell - last), fell >= last ? "after" : "before", leave.spared.load());
    Log("combat: %08x: %d round(s) within %.0f ms, the gun was still %.0f ms after the last; %d asked for beyond that%s; %u in the magazine", FormId(a), shots.load(), last - leave.first.load(), now - last, leave.over.load(), dead, Magazine(a));
}
static std::atomic<unsigned> brainOnly[32];   // races whose blows only their own brain chooses: asked once, not a second again before each blow
static unsigned RaceOf(void* a) { char* const r = At<char*>(a, 0x418); return r ? At<unsigned>(r, 0x14) : 0; }
static void Finish(Unit& u, int result) { u.result = result; u.phase = 3; u.order.store(kNone, std::memory_order_release); }
static void Carry(Unit& u, void* a)   // what it was told, one step an update
{
    const int order = u.order.load(std::memory_order_acquire); if (order != kAttack && order != kReloading) return; const double now = NowMs(); void* const target = u.target.load(); void* const process = At<void*>(a, 0x300);
    if (u.phase == 0) { u.since = u.turnedAt = now; u.phase = 1; u.tries = 0; u.stateSeen = 0; u.raised = u.filled = false; u.refusedAt = 0; u.heading = At<float>(a, 0xc8); }
    if (u.fill.load(std::memory_order_acquire)) return; if (order == kReloading && u.filled) { Finish(u, Magazine(a) > 0 ? 1 : -1); return; }
    const auto fill = [&] { u.filled = true; u.refusedAt = 0; u.fill.store(true, std::memory_order_release); };
    if (u.phase == 1) {
        if (Drawn(a) == 3) u.undrawn = false; else { if (Drawn(a) == 0) (*reinterpret_cast<void (__fastcall***)(void*, bool)>(a))[0x648 / 8](a, true); if (now - u.since > 700) { if (order == kReloading) { fill(); return; } if (u.undrawn) { Finish(u, -1); return; } Log("combat: %08x: its weapon is not coming out (state %d): its own brain sees to it", FormId(a), Drawn(a)); u.phase = 5; u.since = now; Unpause(a); u.entered = false; } return; }   // it sits or leans somewhere
        const bool up = order != kAttack || u.action == kMelee || u.raised || Raise(u.gun, a, target, u.since);   // up while it turns
        if (const float z = At<float>(a, 0xc8); fabsf(z - u.heading) > 0.01f) { u.heading = z; u.turnedAt = now; }
        if (order == kAttack && target && process && !Fn<bool>(0xe46aa0, process, a, target, false, 0.12f, 3) && now - u.since < 1500 && now - u.turnedAt < 500) return;   // AIProcess::AimAtTarget: it turns, a little each update; who does not turn any more is not waited for
        if (order == kAttack && target && At<char*>(a, 0x328)) { const unsigned h = HandleOf(target); if (At<unsigned>(a, 0x380) != h) Fn<void>(0x89e440, static_cast<void*>(At<char*>(a, 0x328)), target); }   // whom it looks at and strikes at: CombatController::SetTarget
        if (order == kAttack && u.action != kMelee) { if (!u.raised) { if (!up) return; u.raised = true; if (!pictureOf.load() || pictureOf.load() == a) moment = 1; Log("combat: %08x: the gun is up %.0f ms after the order, barrel %.0f degrees off the target, gun state %d", FormId(a), now - u.since, Off(a, target), GunState(a)); } }
        if (u.action == kMelee && order == kAttack && a != Player() && leave.shooter.load() == a) if (const unsigned r = RaceOf(a); r && brainOnly[(r ^ r >> 5) & 31].load() == r) { u.phase = 4; u.since = u.busy = now; Unpause(a); u.entered = false; return; }
        const bool ok = Fn<bool>(0xe04fb0, a, Action(order == kReloading ? kReload : u.action.load()), order == kReloading ? nullptr : target);
        const bool busy = Staggering(a) || Knocked(a) || Loads(a) || (At<unsigned>(a, 0x134) >> 18 & 3); if (!ok && !u.refusedAt) u.refusedAt = now; const double no = ok ? 0 : now - u.refusedAt;
        if (!ok && u.action == kMelee && order == kAttack && a != Player() && leave.shooter.load() == a) if (no < (busy ? turns::kRefusedBusy : 700)) return; else { Log("combat: %08x: the game refuses action 37 for it: its own brain strikes, once", FormId(a)); u.phase = 4; u.since = u.busy = now; if (const unsigned r = RaceOf(a)) brainOnly[(r ^ r >> 5) & 31] = r; Unpause(a); u.entered = false; return; }   // creatures whose attacks are chosen by their brain alone
        if (!ok) { ++u.tries; const turns::Next next = turns::Refused(no, order == kReloading, order == kAttack && u.action != kMelee && !Magazine(a), u.filled, busy); if (next == turns::kFillNow) fill(); else if (next == turns::kPassOn) Finish(u, -1); return; }
        Log("combat: %08x: action %d taken after %.0f ms (%d tries), attack state %d, thread %lu", FormId(a), order == kReloading ? kReload : u.action.load(), now - u.since, u.tries, Attacking(a), GetCurrentThreadId());
        u.phase = 2; u.since = now; return;
    }
    if (u.phase == 2) {
        const int s = Attacking(a); u.stateSeen |= 1u << (s & 31); const double t = now - u.since; if (order == kAttack && target && process && s) Fn<bool>(0xe46aa0, process, a, target, false, 0.12f, 3);
        if (order == kReloading) { const turns::Next next = turns::Loading(t, Magazine(a) > 0 && !s, Loads(a)); if (next == turns::kPassOn) Finish(u, 1); else if (next == turns::kFillNow) fill(); return; }
        if (Automatic(u.action) && leave.shooter.load() == a) { if (shots.load() && leave.rounds.load() > 0) Spare(); if (leave.rounds.load() <= 0 && s >= 15 && s <= 17) Fn<void>(0xe01170, a, 0u); }   // its number is fired, or whom it fires at has fallen: the trigger is let go
        if (gunEarly.load() && u.action != kMelee && leave.rounds.load() <= 0 && shots.load()) Lower(u.gun, a);
        if (t > (u.action == kMelee ? 900 : 250) && !s) {
            if (u.action == kMelee && blowWas && leave.shooter.load() == a && leave.rounds.load() > 0) { Log("combat: %08x: the swing touched nobody: the dice decide", FormId(a)); HookBlow(a, target, 0, nullptr); }   // the animation reached too short: what was thrown counts
            Log("combat: %08x: the attack is over after %.0f ms; attack states seen 0x%x", FormId(a), t, u.stateSeen); if (leave.shooter.load() == a) Firing(a, now); Finish(u, 1); }
        else if (t > 6000 || (leave.shooter.load() == a && (shots.load() ? u.action != kMelee && leave.rounds.load() <= 0 && now - leave.last.load() > 2500 : t > 3500))) { Log("combat: %08x: the attack does not end (state %d, %.0f ms, %d rounds): it is ended", FormId(a), s, t, shots.load()); Fn<void>(0xe01170, a, 0u); Finish(u, shots.load() ? 1 : -2); }
    }
}
static bool OwnWay(Unit& u, void* a)   // true: its own brain runs this update. One blow of it is let through; what was thrown decides whether it lands. Nothing within its time: the dice alone.
{
    const double t = NowMs() - u.since; const int s = Attacking(a); u.stateSeen |= 1u << (s & 31); const bool struck = leave.rounds.load() <= 0; if (s) u.busy = NowMs(); const bool swung = (u.stateSeen & ~1u) != 0, over = swung ? !s && t > 900 && NowMs() - u.busy > 250 : t > 1400; if ((!struck && t < 2600 && !over) || (struck && s && t < 5000)) return true;   // over: it has struck and touched nobody, or it does not begin
    if (!struck) { void* const target = u.target.load(); Log("combat: %08x: no blow of its own in %.0f ms: the dice decide", FormId(a), t); if (leave.shooter.load() == a) HookBlow(a, target, 0, nullptr); if (s) Fn<void>(0xe01170, a, 0u); }   // (the latest blow of its own ever seen came after 2.4 s; and the turn does not wait for a swing that hits nobody any more)
    Log("combat: %08x: its own attack is over after %.0f ms; attack states seen 0x%x", FormId(a), t, u.stateSeen); Finish(u, 1); return false;
}
static bool Drawing(Unit& u, void* a)   // true: its own brain runs this update, until its weapon is in its hand
{
    const double t = NowMs() - u.since; const bool busy = Drawn(a) || Staggering(a) || Knocked(a) || (At<unsigned>(a, 0x134) >> 18 & 3); if (Drawn(a) != 3 && t < (busy ? 4000 : 1800)) return true;   /* busy: it comes out, or he gets up first */ Log("combat: %08x: its weapon is %s after %.0f ms more (state %d)", FormId(a), Drawn(a) == 3 ? "out" : "NOT out", t, Drawn(a)); if (Drawn(a) != 3) { u.undrawn = true; Finish(u, -2); } else u.phase = 0; return false;
}
static void Hold(Unit& u, void* a)
{
    if (!u.entered.load()) {
        if (Attacking(a) >= 8) Fn<void>(0xe01170, a, 0u); if (char* cc = At<char*>(a, 0x328)) if (!At<char>(cc, 0x18b)) Fn<void>(0x89ff80, static_cast<void*>(cc));
        Fn<void>(0xdaeec0, a); Fn<void>(0xdaeda0, a, 1.0f); memcpy(u.stood, Place(a), 12); u.drift = 0; u.entered = true;
    } else { const float d = Dist(u.stood, Place(a)); if (d > u.drift) u.drift = d; if (char* cc = At<char*>(a, 0x328)) if (!At<char>(cc, 0x18b)) Fn<void>(0x89ff80, static_cast<void*>(cc)); }   // (combat begun while it was held)
    if (u.endRun.exchange(false) && !Attacking(a)) Fn<bool>(0xe04fb0, a, Action(95), static_cast<void*>(nullptr));
    if (u.order.load() == kNone && !Attacking(a)) Lower(u.gun, a); heldUpdates.fetch_add(1, std::memory_order_relaxed);
}
static bool OwnUpdate(void* a)
{
    __try {
        if (!governed.load(std::memory_order_acquire) && !unitCount.load()) return false; Unit* u = Find(a); if (!u) return false;
        if (Down(a)) { if (u->entered.exchange(false)) Unpause(a); if (u->order.load() != kNone) Finish(*u, -1); return false; }   // the game sees to its dead
        if (!u->held.load() && !holdAll.load()) { if (u->entered.exchange(false)) Unpause(a); return false; }
        if (u->order.load() == kAttack && ((u->phase == 4 && OwnWay(*u, a)) || (u->phase == 5 && Drawing(*u, a)))) return false; lastThread = GetCurrentThreadId(); Hold(*u, a); Carry(*u, a); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 5) Log("combat: the update of an actor failed"); return false; }
}
static void __fastcall HookCombat(void* a) { if (!OwnUpdate(a)) combatWas(a); }

using GunFn = bool (__fastcall*)(void*, int); static GunFn gunWas = nullptr;
static bool __fastcall HookGun(void* a, int state)   // the game's own look whether there is room for the gun: it does not raise what we keep down
{
    if (governed.load() && gunLow.load() && state != 2) { Unit* u = Find(a); if (u && (u->held.load() || holdAll.load())) return false; } return gunWas(a, state);
}
static bool HookHits();   // combat_hits.inl
static bool ready = false, hookTried = false;
static bool Hook()   // main thread
{
    if (hookTried) return ready; hookTried = true; { char e[16]; if (GetEnvironmentVariableA("F4RHI_CLASSIC_GUNHOLD", e, sizeof e)) gunHold = atof(e); } void** const s = reinterpret_cast<void**>(Exe() + kUpdateCombatSlot); if (*s != Exe() + kUpdateCombat) { Log("combat: the actors' table holds %p where UpdateCombat was expected: no turn-based combat", *s); return false; }
    if (!detour::Call("a round's direction", 0x34d656, 0xfcada0, (void*)HookAim, (void**)&aimWas)) return false; const bool beam = detour::Call("a beam's direction", 0xfa4d7b, 0xfcada0, (void*)HookBeam, (void**)&beamWas), hit = detour::Call("a finished hit", 0xe05dc3, 0xd58e50, (void*)HookHit, (void**)&hitWas), blow = detour::Call("a blow", 0xe03aad, 0xe05a30, (void*)HookBlow, (void**)&blowWas);
    if (!detour::Call("the gun's own way up", 0xe498b8, 0xe05100, (void*)HookGun, (void**)&gunWas)) Log("combat: the game may raise guns by itself"); HookHits(); combatWas = reinterpret_cast<CombatFn>(*s); DWORD old; if (!VirtualProtect(s, 8, PAGE_READWRITE, &old)) return false; InterlockedExchangePointer(s, (void*)HookCombat); VirtualProtect(s, 8, old, &old);
    Log("combat: the actors' combat update and the rounds' direction are ours; beams: %s; hits: %s; blows: %s", beam ? "yes" : "NO", hit ? "yes" : "NO", blow ? "yes" : "NO"); return ready = true;
}
}   // namespace fight
}
