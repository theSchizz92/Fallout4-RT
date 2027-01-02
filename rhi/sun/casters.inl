// The caster feed (F4RHI_CASTERS=1; docs\port\CHANGES.md 3.3; dev notes main_thread_cost.md 9.11). Part of f4rhi.cpp: included there, just before
// RayViewBuild, which calls CasterFeed and CasterFeedLanded.
//
// What it is for. The ray tracing scene hears of a shadow caster when a view of the game registers it for drawing: the
// main view, or the sun's cascades. Leave the cascades' accumulation out (F4RHI_SUNCASCADES bit 2) and a caster that the
// camera has never seen is unknown: plan 15 therefore still accumulates every fourth frame. The feed tells the scene of
// those casters without any accumulation:
//   - the game calls F4RHI_GeometryLife when a BSGeometry is made and when it is destroyed (any thread; two hooks, in
//     BSGeometry::BSGeometry 0x141bb0b00 and BSGeometry::~BSGeometry 0x141bb0ca0);
//   - once a frame, on the frame thread, a bounded number of the live geometries are looked at (new ones first, the rest
//     in turn). One that is a caster by its kind and shader flags, hangs under the world's scene root, is not hidden and
//     is near the camera, and that the scene does not hold, is registered as a shadow view would register it;
//   - from then on the scene's own rule keeps it (RayViewBuild: an instance no view registers stays while it is still
//     there, unmoved, shown and near: within the feed's range for an instance the feed knows as a caster, 6000 units for
//     any other), so a static costs one registration, not one a frame. The feed also marks the instance as a caster,
//     which makes it a depth writer for the scene whatever the main view's own registrations of it say (without the
//     cascades nothing else says so: check P5, the plan 7 run);
//   - a destroyed geometry leaves the scene the frame its event is read.
// What still has to happen every frame is in the document: skinned casters in range that no view registers are
// registered again every third frame (that is what skins them), and the scan itself.
//
// All of it is off unless F4RHI_CASTERS=1; then the export queues events and CasterFeed runs. Nothing here has been run
// in the game: the log line "caster feed:" is how to judge it there (BASELINE_CHECKS.md, P5).

struct CasterEntry { const void* geometry; UINT64 born, fedAt; unsigned char kind, misses; bool close, confirmed, landed; };   // kind 0 not yet known, 1 never a caster, 2 static caster, 3 skinned caster
struct CasterFeedState {
    SRWLOCK lock = SRWLOCK_INIT; std::vector<std::pair<const void*, bool>> events; bool overflow = false;   // any thread, under the lock
    // the frame thread's alone
    std::vector<CasterEntry> live; std::unordered_map<const void*, UINT> index; std::vector<const void*> fresh, skinnedNear, fedNow;
    size_t cursor = 0; bool read = false; float range = 10000, skinRange = 10000; UINT scan = 4096, skinEvery = 3; UINT64 need = 1ull << 9, never = 3ull << 26;
    UINT64 frames = 0, born = 0, gone = 0, reborn = 0, fed = 0, fedSkinned = 0, looked = 0, gaveUp = 0, dropped = 0; double ms = 0;
    UINT64 why[5] = {}, whyType[16] = {};   // refused as "never a caster": 0 by its kind of geometry (whyType: which), 1 not the lighting shader, 2 without "cast shadows", 3 a decal, 4 distant LOD
};
static CasterFeedState cf;
static std::atomic<int> g_playerShadowAsk{ -1 };   // F4RHI_PLAYERSHADOW: -1 not read (or changed: read again), 0, 1
static bool CasterFeedOn() { static const bool on = EnvIs("F4RHI_CASTERS", "1"); return on; }
// True once the feed has what it needs to stand in for the cascades' accumulation: events are arriving (the game has
// the hooks) and it has been running for a while.
static bool CasterFeedActive() { return CasterFeedOn() && cf.born > 0 && cf.frames > 120 && !cf.overflow; }

// ---- hitch-s1b: no thread of ours reads a geometry the game is destroying ----------------------------------------------
// What happened (first game run of F4RHI_SMOOTH, a walk across cell borders): a helper thread of the read-ahead
// (CasterAheadChunk) was inside CasterRead when the game's main thread destroyed that geometry. The access violation
// was caught, but a destroyed object's memory usually stays mapped, and then the read does not fault: it returns
// whatever the allocator or the next owner has put there.
//
// THE INVARIANT. A thread of this DLL that is not a game thread registering the geometry it is handed reads a
// BSGeometry (its fields, its shape, its buffers' CPU data) only
//   (1) while it holds g_life.lock shared (LifeRead), and
//   (2) after it has seen, under that lock, that the geometry is not in g_life.dead (LifeDead).
// BSGeometry::~BSGeometry calls F4RHI_GeometryLife(geometry, 0) first thing, on whatever thread destroys it, and that
// call takes g_life.lock exclusive: it returns only when no reader is inside, and from then on the geometry is in
// g_life.dead. So the destructor's body, and the free after it, cannot overlap a read, whichever thread destroys and
// whenever (cell detach on the main thread, the model cache's purge, a loader thread letting a clone go). The dead
// set is emptied in the same critical section that takes the destruction events (LifeTake), by the thread that then
// removes those geometries from every table of ours (the instance table, the feed's list, the flattened shapes)
// before any reader runs again.
// What it does not cover, and what covers that instead:
//   - the NiNodes above a geometry (the parent walk of CasterRead) and a shape or buffer the game swaps under a live
//     geometry have no destruction hook. The game's main thread changes the scene graph in its update, not while it
//     renders: our reads are confined to the render part of the frame, between the frame's first registration and
//     its present (scenejobs::FeedArm now stops the feed's thread at the present and waits for it; before, a frame
//     without a scene build let the scan run on into the next update). A node destroyed with geometries still under
//     it cannot be freed before their destructors have come through the lock.
//   - the game's own threads registering a geometry (F4RHI_Geometry) take no lock: the game is drawing it.
// F4RHI_LIFEGUARD=0 turns the lock and the set off (the reads are then only caught when they fault, as before).
struct LifeDeath { unsigned long long at = 0; bool now = true; };   // at: the construction count when it was destroyed; now: nothing has been made at that address since. (Entries stay after a rebirth, until LifeTake: a registration noted before the death belongs to the old object)
struct GeometryLifeState { SRWLOCK lock = SRWLOCK_INIT; std::unordered_map<const void*, LifeDeath> dead; std::atomic<long> deadCount{ 0 }; bool overflow = false; std::atomic<long long> skipped{ 0 }, faults{ 0 }, waited{ 0 }; std::atomic<unsigned long long> seq{ 1 }; };   // seq: counts constructions; a table entry made for a geometry carries it, so that a destruction heard later is known to be an older object's at that address
static GeometryLifeState g_life;
static bool LifeGuardOn() { static const bool on = !EnvIs("F4RHI_LIFEGUARD", "0"); return on; }
struct LifeRead {   // never one inside another on the same thread (a waiting destructor would stand between them)
    bool on; LifeRead() : on(LifeGuardOn()) { if (on) AcquireSRWLockShared(&g_life.lock); } ~LifeRead() { if (on) ReleaseSRWLockShared(&g_life.lock); }
    void Breath() { if (on) { ReleaseSRWLockShared(&g_life.lock); AcquireSRWLockShared(&g_life.lock); } }   // lets a waiting destructor through
};
// Under LifeRead: has the game destroyed it since our tables last heard?
static inline bool LifeDead(const void* geometry)
{
    if (!g_life.deadCount.load(std::memory_order_relaxed)) return false;
    if (!g_life.overflow) { const auto it = g_life.dead.find(geometry); if (it == g_life.dead.end() || !it->second.now) return false; }
    g_life.skipped.fetch_add(1, std::memory_order_relaxed); return true;
}
// The loops that go over thousands of geometries a frame (FillChunk, RegChunk, CasterAheadChunk, CasterExamine) do not take g_life.lock: held over
// a run of entries it made every destruction wait, thousands of times behind a crossing (3 to 12 ms of the game's clean-up job). They say
// which ONE geometry they are about to read, then look whether it is dead; a destructor enters it in g_life.dead first and then waits only for
// a reader that names this very geometry. Either the reader sees the entry or the destructor sees the name (both sequentially consistent). They run
// on the thread that holds the instance table and the pool it waits for, so never beside LifeTake, which that same thread calls.
struct alignas(64) LifeSlot { std::atomic<const void*> at{ nullptr }; };
static LifeSlot g_lifeSlots[128]; static std::atomic<int> g_lifeSlotCount{ 0 }; static SRWLOCK g_lifeDeadLock = SRWLOCK_INIT;   // the lock: g_life.dead against these readers alone; short
struct LifeHot {   // one a loop, at most one a thread at a time; Dead(g) false: g may be read until the next Dead or the end
    bool on; LifeSlot* slot = nullptr;
    LifeHot() : on(LifeGuardOn()) { if (on) { static thread_local const int mine = g_lifeSlotCount.fetch_add(1); if (mine < (int)std::size(g_lifeSlots)) slot = &g_lifeSlots[mine]; } }
    ~LifeHot() { if (slot) slot->at.store(nullptr, std::memory_order_release); }
    bool Dead(const void* g, unsigned long long noted = ~0ull)   // noted: the construction count when somebody wrote this address down; dead as well if the object of that time is gone and another one stands there
    {
        if (!on) return LifeDead(g); if (!slot) return true;   // (more threads than slots: read nothing)
        slot->at.store(g, std::memory_order_seq_cst); if (!g_life.deadCount.load(std::memory_order_seq_cst)) return false;
        AcquireSRWLockShared(&g_lifeDeadLock); const auto it = g_life.dead.find(g); const bool dead = g_life.overflow || (it != g_life.dead.end() && (it->second.now || noted <= it->second.at)); ReleaseSRWLockShared(&g_lifeDeadLock);
        if (dead) { slot->at.store(nullptr, std::memory_order_release); g_life.skipped.fetch_add(1, std::memory_order_relaxed); } return dead;
    }
};
static void LifeWait(const void* geometry)   // the destructor, after the entry
{
    const int n = (std::min)(g_lifeSlotCount.load(std::memory_order_seq_cst), (int)std::size(g_lifeSlots)); bool said = false;
    for (int i = 0; i < n; ++i) for (int k = 0; g_lifeSlots[i].at.load(std::memory_order_seq_cst) == geometry; ++k) { if (!said) { said = true; g_life.waited.fetch_add(1, std::memory_order_relaxed); } if (k < 200) YieldProcessor(); else SwitchToThread(); }
}
static unsigned long long LifeSeq() { return g_life.seq.load(std::memory_order_acquire); }
static void LifeFault() { g_life.faults.fetch_add(1, std::memory_order_relaxed); }   // a guarded read of game memory faulted (called from the handlers)

extern "C" __declspec(dllexport) void __cdecl F4RHI_GeometryLife(void* geometry, int born)
{
    if (hitch::g_state.on) InterlockedIncrement64(born ? &hitch::g_state.geometryBorn : &hitch::g_state.geometryGone);   // hitch: what the world was doing in a long frame
    if (!geometry) return; if (!born) cutobj::Gone(geometry);
    const bool feed = CasterFeedOn();
    if (!born && LifeGuardOn() && scene.on.load(std::memory_order_relaxed)) {   // hitch-s1b: waits for the readers; dead from here on. The event goes in under the same lock (LifeTake takes both at once)
        if (!TryAcquireSRWLockExclusive(&g_life.lock)) { g_life.waited.fetch_add(1, std::memory_order_relaxed); AcquireSRWLockExclusive(&g_life.lock); }
        AcquireSRWLockExclusive(&g_lifeDeadLock); if (g_life.dead.size() < (8u << 20)) g_life.dead[geometry] = { g_life.seq.load(std::memory_order_relaxed), true }; else g_life.overflow = true;   // (nobody builds frames: every geometry counts as dead until one does)
        g_life.deadCount.store(1, std::memory_order_seq_cst); ReleaseSRWLockExclusive(&g_lifeDeadLock);
        if (feed) { AcquireSRWLockExclusive(&cf.lock); if (cf.events.size() < (8u << 20)) cf.events.push_back({ geometry, false }); else cf.overflow = true; ReleaseSRWLockExclusive(&cf.lock); }
        ReleaseSRWLockExclusive(&g_life.lock); LifeWait(geometry);
        return;
    }
    if (born && LifeGuardOn() && scene.on.load(std::memory_order_relaxed)) {   // hitch-s1b: an address the allocator hands out again is not dead any more; counted under the lock LifeTake holds
        AcquireSRWLockExclusive(&g_life.lock);
        g_life.seq.fetch_add(1, std::memory_order_release); if (g_life.deadCount.load(std::memory_order_relaxed)) { AcquireSRWLockExclusive(&g_lifeDeadLock); const auto it = g_life.dead.find(geometry); if (it != g_life.dead.end()) it->second.now = false; ReleaseSRWLockExclusive(&g_lifeDeadLock); }
        ReleaseSRWLockExclusive(&g_life.lock);
    }
    if (!feed) return;
    AcquireSRWLockExclusive(&cf.lock);
    if (cf.events.size() < (8u << 20)) cf.events.push_back({ geometry, born != 0 }); else cf.overflow = true;   // nobody is reading (no frames built): the feed is void from here on
    ReleaseSRWLockExclusive(&cf.lock);
}
// The thread that owns the instance table takes the events and the dead set in one step; it must then remove every
// geometry of `gone` from our tables before any reader runs (LifeForget does the tables the feed does not know).
// Returns the construction count at that moment: an entry of ours with a count above it belongs to a geometry made later.
// The registrations noted but not looked at yet (F4RHI_SCENEDEFER) are such a table too: RegDied gets every address with
// the count at its death, those that have been given out again included, because this empties the set RegChunk asks.
namespace scenejobs { static void RegDied(std::unordered_map<const void*, LifeDeath>& was); }   // hitch\scene_jobs.inl
static unsigned long long LifeTake(std::vector<std::pair<const void*, bool>>* events, std::vector<const void*>* gone)
{
    gone->clear(); unsigned long long seq = 0; static std::unordered_map<const void*, LifeDeath> was;   // (the caller holds the instance table: one thread at a time)
    if (!LifeGuardOn()) { if (events) { AcquireSRWLockExclusive(&cf.lock); events->swap(cf.events); ReleaseSRWLockExclusive(&cf.lock); } return 0; }
    AcquireSRWLockExclusive(&g_life.lock);
    if (events) { AcquireSRWLockExclusive(&cf.lock); events->swap(cf.events); ReleaseSRWLockExclusive(&cf.lock); }
    if (g_life.deadCount.load(std::memory_order_relaxed)) { AcquireSRWLockExclusive(&g_lifeDeadLock); g_life.dead.swap(was); g_life.overflow = false; g_life.deadCount.store(0, std::memory_order_seq_cst); ReleaseSRWLockExclusive(&g_lifeDeadLock); }
    seq = g_life.seq.load(std::memory_order_acquire);
    ReleaseSRWLockExclusive(&g_life.lock);
    if (!was.empty()) { for (const auto& e : was) if (e.second.now) gone->push_back(e.first); scenejobs::RegDied(was); was.clear(); }
    return seq;
}
static void LifeForget(const std::vector<const void*>& gone, unsigned long long seq, bool instances);   // f4rhi.cpp, after the tables

// Reads game memory that may have been freed. attached: the parent chain ends at the world's scene root (ShadowSceneNode,
// the pointer at 0x146721b70); hidden: the geometry or a node above it is culled by the game (NiAVObject flags bit 0);
// lighting: its shader property is a BSLightingShaderProperty.
// The player's body in first person (F4RHI_PLAYERSHADOW=1; off by default since 2026-12-25, the project's decision). PlayerCharacter::DoShow1stPerson (0x140ebb0d0)
// hides the third-person tree by the cull flag on its root node and shows the first-person arms; the game then draws
// no body into its shadow maps either. The tree stays attached and keeps being updated, so the scene can hold it: the
// feed overlooks the cull flag on exactly that node. Player singleton *(0x145aa4388); loaded data +0xf0, its 3D +8;
// first-person root +0xb78; +0xdfe bit 4: the third-person model is shown. Null when there is nothing to overlook
// (third person, no 3D, the two roots not under one parent). Read once a frame (CasterFeed).
static const char* g_playerBody = nullptr; static UINT64 g_playerBodyFrames = 0, g_playerBodyFed = 0;
// The geometries under that node: their instances get the mask bit rtp::MASK_PLAYERBODY alone, which rays from
// first-person pixels leave out (rt_common.hlsli). Emptied when the body is shown again. Frame thread only.
static std::unordered_set<const void*> g_playerGeoms;
static const char* PlayerBodyRead()
{
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const char* player = *reinterpret_cast<const char* const*>(exe + RVA(0x5aa4388)); if (!player) return nullptr;
        if (*(const unsigned char*)(player + 0xdfe) & 0x10) return nullptr;
        const char* loaded = *(const char* const*)(player + 0xf0); if (!loaded) return nullptr;
        const char* third = *(const char* const*)(loaded + 8); const char* first = *(const char* const*)(player + 0xb78);
        if (!third || !first || third == first || *(const char* const*)(third + 0x28) == nullptr || *(const char* const*)(third + 0x28) != *(const char* const*)(first + 0x28)) return nullptr;
        return (*(const UINT64*)(third + 0x108) & 1) ? third : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
struct CasterLook { bool attached, hidden, lighting, player; };
static bool CasterRead(const void* geometry, CasterLook* o)
{
    __try {
        static const char* const exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const char* root = *reinterpret_cast<const char* const*>(exe + RVA(0x6721b70));
        const bool indoors = *reinterpret_cast<const unsigned char*>(exe + RVA(0x6721bc4)) != 0; const char* const lodRoot = indoors ? *reinterpret_cast<const char* const*>(exe + RVA(0x5aa4168)) : nullptr;   // "LODRoot" (src\f4staging\f4blk_140d30000_7_f4.cpp:310)
        const char* n = static_cast<const char*>(geometry); o->attached = o->hidden = o->player = false;
        const char* prop = *(const char* const*)(n + 0x138); o->lighting = prop && *(const char* const*)prop == g_lightingPropertyVtable;
        for (int depth = 0; n && depth < 64; ++depth) {
            if (n == g_playerBody) o->player = true; else if (*(const UINT64*)(n + 0x108) & 1) o->hidden = true;
            else if (indoors && n == lodRoot) o->hidden = true;   // the distant land and buildings: indoors the game leaves this node out without marking it hidden
            if (n == root) { o->attached = true; break; }
            n = *(const char* const*)(n + 0x28);
        }
        return root != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { LifeFault(); return false; }
}
static void CasterNear(CasterEntry& e, bool close)
{
    if (e.close == close) return;
    e.close = close;
    if (close) cf.skinnedNear.push_back(e.geometry);
    else { auto it = std::find(cf.skinnedNear.begin(), cf.skinnedNear.end(), e.geometry); if (it != cf.skinnedNear.end()) { *it = cf.skinnedNear.back(); cf.skinnedNear.pop_back(); } }
}
// F4RHI_SKINFEED=0: as before 2026-12-26. The feed took its own registration for a view's: three frames after it had fed a
// skinned caster that no view shows, "claimed in the last three frames" was still true, so it was passed over and fed again
// only after six. The scene keeps a skinned mesh for four frames (RayViewBuild), so everything skinned outside the view -
// a turret on the wall behind the camera, a person beside it - was out of the ray scene for two frames in every six and its
// shadow in the picture blinked. Now a claim the feed made itself does not count as a view's, and neither does a view's own
// from more than a frame ago; a lost turn is made up (CasterSkinnedTurn).
static bool SkinFeedOn() { static const bool on = !EnvIs("F4RHI_SKINFEED", "0"); return on; }
// Marks a skinned caster the main view is registering anyway (its entry was claimed in the last frames) as a depth writer,
// which the main view's own registration does not say. False when no view registers it: it has to be registered here.
static bool CasterSkinnedInView(const void* geometry)
{
    bool inView = false;
    scene.skinLock.lock_shared();
    auto it = scene.skinned.find(geometry);
    if (it != scene.skinned.end()) { SkinnedEntry& s = it->second; AcquireSRWLockExclusive(&s.lock); if (s.claimed != ~0ull && s.claimed + 3 >= scene.frameNow && !(SkinFeedOn() && s.claimed == s.fed)) { s.hints |= 1u << 25; inView = !SkinFeedOn() || s.claimed + 1 >= scene.frameNow; /* a mesh that has just left the view is fed at once, not a turn later */ } ReleaseSRWLockExclusive(&s.lock); }
    scene.skinLock.unlock_shared();
    return inView;
}
// Is it this skinned caster's turn? A third of them has its turn in each frame. The feed's thread does not get to run in every
// frame, and a turn that fell on such a frame was lost until the next one, three frames on: a mesh outside the view aged out of
// the scene, and one in the view lost its depth-writer mark, which only the feed gives it. Now a lost turn is made up at once.
static bool CasterSkinnedTurn(const void* geometry, UINT64 frame, UINT every)
{
    const UINT64 since = (((size_t)geometry >> 4) + frame) % every; if (!SkinFeedOn()) return !since;
    bool turn = !since; scene.skinLock.lock_shared();
    auto it = scene.skinned.find(geometry);
    if (it != scene.skinned.end()) { SkinnedEntry& s = it->second; AcquireSRWLockExclusive(&s.lock); turn = s.looked + since < frame; if (turn) s.looked = frame; ReleaseSRWLockExclusive(&s.lock); }
    scene.skinLock.unlock_shared();
    return turn;
}
// F4RHI_FEEDLATE: noted, and posed only after this frame's build: the last pose holds until then. (One that had left the view just
// after its turn was four builds old by the next: it was out of the scene for one frame, and its shadow blinked.)
static void CasterSkinnedKeep(const void* geometry)
{
    scene.skinLock.lock_shared();
    auto it = scene.skinned.find(geometry);
    if (it != scene.skinned.end()) { SkinnedEntry& s = it->second; AcquireSRWLockExclusive(&s.lock); if (!s.world.empty() && s.lastSeen + 8 >= scene.frameNow && s.lastSeen < scene.frameNow) s.lastSeen = scene.frameNow; ReleaseSRWLockExclusive(&s.lock); }
    scene.skinLock.unlock_shared();
}
static void CasterSkinnedFed(const void* geometry)   // the claim just made was the feed's own
{
    scene.skinLock.lock_shared();
    auto it = scene.skinned.find(geometry);
    if (it != scene.skinned.end()) { SkinnedEntry& s = it->second; AcquireSRWLockExclusive(&s.lock); s.fed = s.claimed; ReleaseSRWLockExclusive(&s.lock); }
    scene.skinLock.unlock_shared();
}
// hitch: (F4RHI_RTWORKERS) what CasterExamine reads of the game's memory, read ahead for a run of entries by several threads;
// what is done with it stays on one thread, in the feed's order.
struct CasterPre { bool there; CasterLook look; GeomRead r; SceneInstance* held; };   // held: its instance in the scene's table (looked up while nothing writes the table)
static void CasterReadAhead(const CasterEntry& e, CasterPre* p, LifeHot& life)
{
    if (e.kind == 1 || life.Dead(e.geometry) /* hitch-s1b */) { p->there = false; p->held = nullptr; return; }
    auto held = scene.instances.find(e.geometry); p->held = held != scene.instances.end() ? &held->second : nullptr;
    p->there = CasterRead(e.geometry, &p->look) && p->look.attached && !p->look.hidden && ReadGeometry(static_cast<const char*>(e.geometry), &p->r);
}
struct CasterAhead { size_t from, count; CasterPre* pre; };
static void CasterAheadChunk(int c, void* p)
{
    const CasterAhead& j = *static_cast<const CasterAhead*>(p); LifeHot life;
    for (size_t k = (size_t)c * 256, to = k + 256 < j.count ? k + 256 : j.count; k < to; ++k) CasterReadAhead(cf.live[j.from + k], &j.pre[k], life);   // (what is read ahead is looked at again only after life.Dead, in CasterExamine)
}
static void CasterExamine(CasterEntry& e, const CasterPre* pre = nullptr)   // hitch: pre
{
    if (e.kind == 1) return;
    LifeHot life; if (life.Dead(e.geometry)) return;   // hitch-s1b: destroyed since the read-ahead, or since its event; named over every read below (SceneGeometry included)
    ++cf.looked;
    CasterPre here; if (!pre) { CasterReadAhead(e, &here, life); pre = &here; }   // hitch: was the two reads in place
    const CasterLook& look = pre->look; const GeomRead& r = pre->r; const bool there = pre->there; SceneInstance* const held = pre->held;   // (an element of the table stays where it is while others come and go)
    if (there && look.player) g_playerGeoms.insert(e.geometry);
    if (!there) {   // not in the world (yet, or any more), or hidden: looked at again on a later round
        if (e.kind == 3) CasterNear(e, false);
        // an instance the scene still keeps for it goes, unless a view of the game has just registered it (the scene's own
        // test for keeping looks at the geometry alone, not at a hidden or detached node above it)
        if (e.kind == 2 && held && held->lastSeen + 4 < scene.frame) { scene.instances.erase(e.geometry); ++cf.dropped; }
        return;
    }
    if (e.kind == 0) {
        // a caster by its kind: a triangle shape the scene can take, lit by the lighting shader, with "cast shadows" (shader
        // flag 9) and neither decal flag (26, 27; the shadow-map hook's own test is flag 26), and not distant LOD (33, 34)
        bool shape = r.type == 3 || r.type == 5 || r.type == 8 || (r.skinned && r.type == 4);
        if (!shape || !look.lighting || (r.flags & cf.need) != cf.need || (r.flags & cf.never) || (r.flags & (3ull << 33))) {
            if (!shape) { ++cf.why[0]; ++cf.whyType[r.type & 15]; } else ++cf.why[!look.lighting ? 1 : (r.flags & cf.need) != cf.need ? 2 : (r.flags & cf.never) ? 3 : 4];
            if (shape && !r.skinned && (r.flags & (3ull << 33)) && LodCastersMode()) { AcquireSRWLockExclusive(&g_lodFoundLock); if (g_lodFound.size() < 65536) g_lodFound.push_back(e.geometry); ReleaseSRWLockExclusive(&g_lodFoundLock); }   // F4RHI_LODCASTERS: never the feed's caster, but sun\lodcasters.inl looks at it from here on
            e.kind = 1; return; }
        e.kind = r.skinned ? 3 : 2;
    }
    const float d[3] = { r.xf[12] - g_cameraPos[0], r.xf[13] - g_cameraPos[1], r.xf[14] - g_cameraPos[2] }; const float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    if (e.kind == 3) { CasterNear(e, d2 < cf.skinRange * cf.skinRange); return; }
    if (d2 >= cf.range * cf.range) return;
    if (held) {
        held->caster = true;   // a depth writer whatever the main view's hints say, and kept out to the feed's range
        if (held->lastSeen != e.fedAt && held->lastSeen + 4 >= scene.frame) e.confirmed = true;   // (a view of the game registered it too)
        return;
    }
    if (e.misses >= 6) { e.kind = 1; ++cf.gaveUp; return; }   // the scene will not take it (no readable mesh, a layout it does not know)
    SceneGeometry(nullptr, e.geometry, nullptr, 16, -1, 1u << 25);   // as the shadow-map hook registers: a shadow view's render mode, kind not looked at, hint 25 (it writes depth)
    e.fedAt = scene.frameNow; e.landed = false; ++cf.fed; cf.fedNow.push_back(e.geometry);
}
// Frame thread, in RayViewBuild before the registrations are applied.
// more: (F4RHI_SCENEEARLY) this frame's scan goes on where the early walk of the scene cut it short; the events and the skinned ones were done then.
static UINT g_scanLeft = 0;   // what this frame's scan has not looked at
static bool g_scanLate = false; static const UINT kLateScan = 512;   // F4RHI_FEEDLATE (hitch\scene_jobs.inl): the frame thread scans, and only the short piece; set and cleared by it around the call
static void CasterFeed(bool more = false)
{
    if (more && !g_scanLeft) return;
    if (!CasterFeedOn() || !scene.on.load(std::memory_order_relaxed)) return;
    const double t0 = NowMs();
    if (!cf.read) {
        cf.read = true; char e[32];
        if (f4opt::Env("F4RHI_CASTER_RANGE", e, sizeof e)) cf.range = (float)atof(e); if (!(cf.range > 0) || cf.range > 40000) cf.range = 10000;
        cf.skinRange = cf.range; if (GetEnvironmentVariableA("F4RHI_CASTER_SKINRANGE", e, sizeof e)) cf.skinRange = (float)atof(e); if (!(cf.skinRange >= 0) || cf.skinRange > 40000) cf.skinRange = cf.range;
        if (GetEnvironmentVariableA("F4RHI_CASTER_SCAN", e, sizeof e)) cf.scan = (UINT)atoi(e); if (cf.scan < 64 || cf.scan > 1000000) cf.scan = 4096;
        if (GetEnvironmentVariableA("F4RHI_CASTER_NEED", e, sizeof e)) cf.need = _strtoui64(e, nullptr, 0);
        if (GetEnvironmentVariableA("F4RHI_CASTER_NOT", e, sizeof e)) cf.never = _strtoui64(e, nullptr, 0);
        Log("caster feed: on (F4RHI_CASTERS=1): statics within %.0f units, skinned within %.0f, %u geometries looked at a frame, shader flags needed 0x%llx, refused 0x%llx", cf.range, cf.skinRange, cf.scan, cf.need, cf.never);
    }
    if (!more) {   // (not set in: 1. and the settings read before it)
    ++cf.frames;
    { int ask = g_playerShadowAsk.load(std::memory_order_relaxed); if (ask < 0) { ask = EnvIs("F4RHI_PLAYERSHADOW", "1") ? 1 : 0; g_playerShadowAsk.store(ask, std::memory_order_relaxed); } const bool wanted = ask == 1;   /* read again after a change through the settings store (options\options_glue.inl) */ const char* body = wanted ? PlayerBodyRead() : nullptr; if (body != g_playerBody) { static int said = 0; if (said++ < 12) Log("caster feed: the player's body in first person: %s", body ? "hidden by the game, kept in the scene as a shadow caster (F4RHI_PLAYERSHADOW)" : "not hidden (third person, or no body)"); } g_playerBody = body; if (body) ++g_playerBodyFrames; else if (!g_playerGeoms.empty()) g_playerGeoms.clear(); }
    // 1. the geometries made and destroyed since the last frame, in the order it happened
    static std::vector<std::pair<const void*, bool>> taken; static std::vector<const void*> gone; taken.clear();
    const unsigned long long goneSeq = LifeTake(&taken, &gone);   // hitch-s1b: the events and the dead set together; every geometry of `gone` leaves our tables below, before anything is read again
    for (const auto& ev : taken) {
        auto it = cf.index.find(ev.first);
        if (ev.second) {
            ++cf.born;
            CasterEntry fresh = {}; fresh.geometry = ev.first; fresh.born = scene.frame;
            if (it == cf.index.end()) { cf.index[ev.first] = (UINT)cf.live.size(); cf.live.push_back(fresh); }
            else { ++cf.reborn; CasterNear(cf.live[it->second], false); cf.live[it->second] = fresh; scene.instances.erase(ev.first); }   // (its destruction was not heard)
            cf.fresh.push_back(ev.first);
        } else {
            ++cf.gone;
            if (it != cf.index.end()) {
                UINT at = it->second; CasterNear(cf.live[at], false); cf.index.erase(it);
                if (at + 1 != cf.live.size()) { cf.live[at] = cf.live.back(); cf.index[cf.live[at].geometry] = at; }
                cf.live.pop_back();
            }
            scene.instances.erase(ev.first);   // (the instance table is this thread's alone)
        }
    }
    LifeForget(gone, goneSeq, false);   // hitch-s1b: the flattened shapes and the flattening jobs of the destroyed ones (their instances went above)
    }
    // 2. a look at some of them: the new ones once they are two frames old (a geometry is announced from its constructor), then the rest in turn
    // hitch: (F4RHI_CASTER_THREAD) on the feed's own thread step 3 runs before step 2, which the scene build may cut
    // short (FeedBreath true: the rest of the scan waits for the next frame; the skinned casters are never left out)
    const bool ownThread = scenejobs::FeedOnOwnThread(); bool skinnedDone = more;
  skinnedFirst:
    if (!ownThread || skinnedDone) {   // hitch
    UINT budget = more ? g_scanLeft : g_scanLate && cf.scan > kLateScan ? kLateScan : cf.scan, back = 0; size_t kept = 0;
    for (size_t k = 0; k < cf.fresh.size(); ++k) {
        const void* p = cf.fresh[k]; auto it = cf.index.find(p); if (it == cf.index.end()) continue;
        CasterEntry& e = cf.live[it->second];
        if (budget && scenejobs::FeedBreath()) { back = budget; budget = 0; }   // hitch
        if (e.born + 2 > scene.frame || !budget) { cf.fresh[kept++] = p; continue; }
        --budget; CasterExamine(e);
    }
    cf.fresh.resize(kept);
    // hitch: with F4RHI_RTWORKERS the game-memory reads of a run of up to 2048 entries are made first, by the pool
    { static std::vector<CasterPre> pre; const bool ahead = scenejobs::Workers() > 0; bool cut = false;
      for (size_t n = cf.live.size() < budget ? cf.live.size() : budget; n && !cut; ) {
        if (cf.cursor >= cf.live.size()) cf.cursor = 0;
        size_t run = cf.live.size() - cf.cursor; if (run > n) run = n; if (ahead && run > (more ? 512u : 2048u)) run = more ? 512 : 2048;   // (512: the scene build is close, and cannot break into the pool's part)
        const bool usePre = ahead && run >= (g_scanLate ? 128u : 512u);
        if (usePre) { if (pre.size() < run) pre.resize(run); CasterAhead j = { cf.cursor, run, pre.data() }; scenejobs::ParallelFor((int)((run + 255) / 256), CasterAheadChunk, &j); }
        size_t k = 0; for (; k < run; ++k) { if (scenejobs::FeedBreath()) { cut = true; break; } CasterExamine(cf.live[cf.cursor + k], usePre ? &pre[k] : nullptr); }
        cf.cursor += k; n -= k; budget -= (UINT)k;
      }
      g_scanLeft = cut ? budget : back;   // (not cut: every live one was looked at)
      if (ahead && ownThread) scenejobs::PoolRest(); }   // (on the frame thread the walk of the instances is next: the helpers stay awake)
    }   // hitch
    // 3. skinned casters in range, a third of them a frame: one the main view registers anyway is only marked as a depth
    //    writer; one no view registers is registered here, which is what skins it and keeps its pose current
    const bool notes = !skinnedDone && scenejobs::LateOn();   // F4RHI_FEEDLATE: whose turn it is is noted here, the pool makes the poses after the build
    if (!skinnedDone) scenejobs::RegFedKeep(notes);
    if (!skinnedDone)   // hitch
    for (size_t k = 0; k < cf.skinnedNear.size(); ++k) {
        scenejobs::FeedBreath();   // hitch: the table handed over if the frame thread wants it
        if (notes && ownThread && scenejobs::FeedStopped()) break;   // the build is through and the game may move the bones again: the rest make up their turn in the next frame (CasterSkinnedTurn)
        const void* p = cf.skinnedNear[k]; CasterLook look = {}; LifeRead life; if (LifeDead(p)) continue;   // hitch-s1b
        if (!CasterSkinnedTurn(p, scene.frame, cf.skinEvery)) { if (!g_playerBody || !CasterRead(p, &look) || !look.player) continue; }   // the player's own body every frame: its shadow is in front of the camera
        else { if (CasterSkinnedInView(p)) continue; if (!CasterRead(p, &look)) continue; }
        if (!look.attached || look.hidden) continue;
        if (notes) { CasterSkinnedKeep(p); scenejobs::RegFed(p); } else { SceneGeometry(nullptr, p, nullptr, 16, -1, 1u << 25); CasterSkinnedFed(p); } ++cf.fedSkinned; if (look.player) { ++g_playerBodyFed; g_playerGeoms.insert(p); }
    }
    if (ownThread && !skinnedDone) { skinnedDone = true; goto skinnedFirst; }   // hitch
    cf.ms += NowMs() - t0;
}

// Frame thread, in RayViewBuild after the registrations are applied: did the scene take what was fed this frame? And, now
// and then, the line to judge the feed by.
static void CasterFeedLanded()
{
    if (!CasterFeedOn()) return;
    // hitch: a caster whose mesh is still on its way (a read-back queued or in flight, a shape being flattened) has not been
    // refused by the scene: no miss is counted while anything is. (Six misses made it "never a caster" for good: after a
    // cell change the read-backs, twelve a frame, take longer than six rounds of the scan, and such casters were lost.)
    const bool takingIn = scenejobs::TakingIn();
    for (const void* p : cf.fedNow) {
        auto it = cf.index.find(p); if (it == cf.index.end()) continue;
        CasterEntry& e = cf.live[it->second];
        auto held = scene.instances.find(p); if (held != scene.instances.end()) { held->second.caster = true; e.landed = true; e.misses = 0; } else if (e.misses < 255 && !takingIn /* hitch */) ++e.misses;
    }
    cf.fedNow.clear();
    if (cf.frames % 600 != 300) return;
    if (!SceneReports()) { cf.ms = 0; cf.looked = 0; return; }   // F4RHI_REPORTS: the counts below walk every live geometry twice: 5 to 13 ms in one frame of 600, a visible hitch every five seconds until 2026-12-27
    size_t kinds[4] = {}, confirmed = 0, landed = 0; for (const CasterEntry& e : cf.live) { ++kinds[e.kind & 3]; if (e.kind == 2 && e.landed) { ++landed; if (e.confirmed) ++confirmed; } }
    // the instances only a shadow view shows (not the main view): the ones the feed has to know of when the cascades are not accumulated
    size_t shadowOnly = 0, known = 0, refused = 0, unheard = 0;
    for (const auto& i : scene.instances) {
        if (!(i.second.hints & (3u << 25)) || i.second.mainSeen + 8 >= scene.frame) continue;
        ++shadowOnly; auto it = cf.index.find(i.first);
        if (it == cf.index.end()) ++unheard; else if (cf.live[it->second].kind >= 2) ++known; else if (cf.live[it->second].kind == 1) ++refused;
    }
    Log("caster feed: %zu geometries alive (made %llu, destroyed %llu, made again unheard %llu): %zu casters, %zu skinned casters (%zu near), %zu never, %zu not yet known, %zu new waiting; registered so far %llu (skinned, a registration each time, %llu), given up %llu, instances of hidden or detached casters dropped %llu; %.3f ms a frame, %.0f looked at a frame%s",
        cf.live.size(), cf.born, cf.gone, cf.reborn, kinds[2], kinds[3], cf.skinnedNear.size(), kinds[1], kinds[0], cf.fresh.size(), cf.fed, cf.fedSkinned, cf.gaveUp, cf.dropped, cf.ms / 600, cf.looked / 600.0, cf.overflow ? "; EVENT QUEUE OVERFLOWED, feed void" : "");
    Log("caster feed: instances only a shadow view shows: %zu; the feed knows %zu of them as casters, refuses %zu, has not heard of %zu (the rest not yet looked at). Statics the feed registered and the scene holds: %zu, of which a view of the game has registered %zu too",
        shadowOnly, known, refused, unheard, landed, confirmed);
    cf.ms = 0; cf.looked = 0;
    // The census (check P5, "what the scene holds"): every static caster the feed knows that is in the world, shown and
    // within the feed's range, and whether the scene holds an instance of it now. "Missing" is what casts no traced shadow
    // although it should: the number a walk must keep at (or near) nothing. By the object's origin and by the centre of its
    // world bound (+0xf0): a shape whose origin is far from its triangles is out of range by one and in range by the other.
    size_t inRange = 0, held = 0, missing = 0, missingBig = 0, farOrigin = 0, hiddenOrOut = 0, beyond = 0; float worst = 0; const void* worstAt = nullptr;
    if (LifeGuardOn()) AcquireSRWLockShared(&g_life.lock);   // hitch-s1b: over the whole census (this function has a __try of its own, so no LifeRead object); released after the two loops
    for (const CasterEntry& e : cf.live) {
        if (e.kind != 2) continue;
        if (LifeDead(e.geometry)) { ++hiddenOrOut; continue; }   // hitch-s1b
        CasterLook look = {}; GeomRead r = {}; float wb[4] = {};
        if (!CasterRead(e.geometry, &look) || !look.attached || look.hidden || !ReadGeometry(static_cast<const char*>(e.geometry), &r) || !ReadWorldBound(e.geometry, wb)) { ++hiddenOrOut; continue; }
        const float d[3] = { r.xf[12] - g_cameraPos[0], r.xf[13] - g_cameraPos[1], r.xf[14] - g_cameraPos[2] }, b[3] = { wb[0] - g_cameraPos[0], wb[1] - g_cameraPos[1], wb[2] - g_cameraPos[2] };
        const float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2], b2 = b[0] * b[0] + b[1] * b[1] + b[2] * b[2], r2 = cf.range * cf.range;
        if (d2 >= r2 && b2 < r2) ++farOrigin;
        if (d2 >= r2) { ++beyond; continue; }
        ++inRange;
        if (scene.instances.find(e.geometry) != scene.instances.end()) ++held;
        else { ++missing; if (wb[3] > 500) ++missingBig; if (wb[3] > worst) { worst = wb[3]; worstAt = e.geometry; } }
    }
    {   // the merge-instanced shapes (the cells' combined geometry): alive, of them flattened, of them in the scene; and how far a caster's origin is from its triangles
        const void* mv = g_mergeVtable.load(); size_t alive = 0, shown = 0, flat = 0, inScene = 0, never = 0, offOrigin = 0, offBeyond = 0; float offMost = 0; size_t hidSelf = 0, hidParent[4] = {}; char hidName[3][48] = { "", "", "" }; int hidNames = 0;
        for (const CasterEntry& e : cf.live) {
            if (LifeDead(e.geometry)) continue;   // hitch-s1b
            GeomRead r = {}; CasterLook look = {}; if (!ReadGeometry(static_cast<const char*>(e.geometry), &r) || !CasterRead(e.geometry, &look)) continue;
            if (e.kind == 2 && look.attached && look.hidden) {   // which node hides it
                __try { const char* nd = static_cast<const char*>(e.geometry); for (int depth = 0; nd && depth < 64; ++depth) { if (*(const UINT64*)(nd + 0x108) & 1) { if (depth == 0) ++hidSelf; else ++hidParent[depth > 4 ? 3 : depth - 1];
                            if (hidNames < 3 && ((size_t)e.geometry >> 4) % 97 == 0) ReadName(nd, hidName[hidNames++], 48); break; } nd = *(const char* const*)(nd + 0x28); } } __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
            if (e.kind == 2) { const float off = sqrtf(r.bound[0] * r.bound[0] + r.bound[1] * r.bound[1] + r.bound[2] * r.bound[2]) * (r.xf[15] > 0 ? r.xf[15] : 1); if (off > 1000) { ++offOrigin; if (off > offMost) offMost = off;
                    const float d[3] = { r.xf[12] - g_cameraPos[0], r.xf[13] - g_cameraPos[1], r.xf[14] - g_cameraPos[2] }; if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] >= cf.range * cf.range) ++offBeyond; } }
            if (!mv || r.vtable != mv) continue;
            ++alive; if (e.kind == 1) ++never; if (!look.attached || look.hidden) continue; ++shown;
            bool f; { scene.lock.lock_shared(); f = g_merged.find(e.geometry) != g_merged.end(); scene.lock.unlock_shared(); } if (f) ++flat;
            if (scene.instances.find(e.geometry) != scene.instances.end()) ++inScene;
        }
        Log("caster feed: census: merge-instanced shapes alive %zu (the feed calls %zu of them never a caster), attached and shown %zu, of those flattened %zu and in the scene %zu; static casters whose origin is over 1000 units from their triangles %zu (most %.0f units; %zu of them out of range by their origin); hidden casters by the node that hides them: itself %zu, parent %zu, grandparent %zu, third %zu, higher %zu (e.g. '%s' '%s' '%s')",
            alive, never, shown, flat, inScene, offOrigin, offMost, offBeyond, hidSelf, hidParent[0], hidParent[1], hidParent[2], hidParent[3], hidName[0], hidName[1], hidName[2]);
    }
    char name[64] = "?"; if (worstAt && !LifeDead(worstAt)) ReadName(static_cast<const char*>(worstAt), name, sizeof name);
    if (LifeGuardOn()) ReleaseSRWLockShared(&g_life.lock);   // hitch-s1b
    Log("geometry life guard (F4RHI_LIFEGUARD %d): reads left out because the game had destroyed the geometry %lld, destructors that waited for a reader %lld, guarded reads that faulted all the same %lld", (int)LifeGuardOn(), g_life.skipped.load(), g_life.waited.load(), g_life.faults.load());
    Log("caster feed: census: static casters shown and within %.0f units: %zu, in the scene %zu, MISSING %zu (%zu of them over 500 units in radius; the largest %.0f units, '%s'); beyond range %zu (%zu of those have their bound's centre in range); hidden, detached or unreadable %zu",
        cf.range, inRange, held, missing, missingBig, worst, name, beyond, farOrigin, hiddenOrOut);
    if (g_playerBodyFrames) Log("caster feed: the player's body in first person: hidden on %llu frames so far, %llu registrations of its meshes (%.1f a frame)", g_playerBodyFrames, g_playerBodyFed, (double)g_playerBodyFed / g_playerBodyFrames);
    Log("caster feed: refused as never a caster so far: %llu by kind of geometry (types 0-15: %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu), %llu not the lighting shader, %llu without the cast-shadows flag, %llu decals, %llu distant LOD; given up after 6 refusals by the scene %llu",
        cf.why[0], cf.whyType[0], cf.whyType[1], cf.whyType[2], cf.whyType[3], cf.whyType[4], cf.whyType[5], cf.whyType[6], cf.whyType[7], cf.whyType[8], cf.whyType[9], cf.whyType[10], cf.whyType[11], cf.whyType[12], cf.whyType[13], cf.whyType[14], cf.whyType[15],
        cf.why[1], cf.why[2], cf.why[3], cf.why[4], cf.gaveUp);
}
