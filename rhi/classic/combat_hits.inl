// The classic mode's turn-based combat: what a hit does to the body (part 3; needs combat_engine.inl and turns.h). Part of f4rhi.cpp.
//
// The motions are the game's. Actor::DoHitMe (exe+0xe01630) sees to them once a hit is counted. Where the hit asks for a stagger (hit+0xac, 1 to 4),
// Actor::Stagger (exe+0xda6a40) plays one, and picks it by the part that was struck (exe+0xda6c90, body part data +0x115): a hit in the leg looks other than one in the arm.
// Ordinary rounds ask for none, so here every hit asks for one of 1 to 3, for the fights we hold, nowhere else. How hard it is, is our rule: turns::Reaction.
// The bending of the back (variables SpineXTwist and so on, further down in DoHitMe) shows nothing at all, even at 45 degrees: left alone.
extern "C++" {
namespace fight {
static struct { std::atomic<void*> who{ nullptr }; std::atomic<double> at{ 0 }; int kind = 0, limb = 0; float from[3] = {}, moved = 0; bool told = true, staggered = false; } struck;   // the last one that was hit
static bool Reeling(void* a) { return struck.who.load() == a && NowMs() - struck.at.load() < 700; }
static bool Staggering(void* a) { return (At<unsigned>(a, 0x134) >> 9) & 1; }
static int Knocked(void* a) { return (At<unsigned>(a, 0x130) >> 21) & 15; }   // 0: on its feet
static bool PartAt(void* a, int limb, float out[3])   // where a part of the body is now (BGSBodyPartDefs: 0 torso, 1 head, 6 7 left arm, 8 9 right arm, 10..12 left leg, 13..15 right leg)
{
    void* const data = Fn<void*>(0xd6fdc0, a), *const part = data ? Fn<void*>(0x55f600, data, limb) : nullptr; void* const root = (*reinterpret_cast<void* (__fastcall***)(void*, bool)>(a))[0x458 / 8](a, false); if (!part || !root) return false;
    char* const n = Fn<char*>(0x1c93980, root, part, 1u, 1u); if (!n) return false; memcpy(out, &At<float>(n, 0xa0), 12); return true;
}
using HitMeFn = void (__fastcall*)(void* actor, void* hit); static HitMeFn hitMeWas = nullptr; static std::atomic<bool> reactions{ true };
static void __fastcall HookHitMe(void* a, void* hit)   // in the task the hit was handed over with: on the thread that found the hit
{
    int kind = -1; float share = 0;
    __try {
        if (governed.load() && reactions.load() && a && hit && At<float>(hit, 0x90) > 0 && Ours(a) && !Down(a)) {
            const float whole = max(1.f, BaseValue(a, kHealth)); share = At<float>(hit, 0x90) / whole; kind = turns::Reaction(share, (At<unsigned>(hit, 0x40) == HandleOf(leave.shooter.load()) || !leave.shooter.load()) && leave.scale.load() > 1);
            if (const int level = min(3, kind + 1); At<int>(hit, 0xac) < level) At<int>(hit, 0xac) = level;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { kind = -1; }
    hitMeWas(a, hit); if (kind < 0) return;
    __try {
        void* const by = Resolve(At<unsigned>(hit, 0x40)); const float* p = Place(a); struck.kind = kind; struck.limb = At<int>(hit, 0xd0); memcpy(struck.from, p, 12); struck.moved = 0; struck.told = struck.staggered = false; struck.at = NowMs(); struck.who = a;
        if (kind >= 3 && !Down(a)) { const float* b = by ? Place(by) : p; float at[4] = { b[0], b[1], b[2], 0 }; Fn<void>(0xe73f40, At<void*>(a, 0x300), a, static_cast<float*>(at), 6.f); }
        Log("combat: %08x is struck in part %d for %.0f %% of its health: %s; staggered %d, knocked %d", FormId(a), struck.limb, share * 100, kind == 0 ? "a flinch" : kind < 3 ? "a stagger" : "knocked down", Staggering(a), Knocked(a)); if (by) Release(by);
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("combat: a hit's motion failed"); }
}
static bool Bring(void* a, const float* v); static bool Bring(void* a, const float* v, int axes);   // combat.inl: puts somebody at a place
static bool Struck()   // main thread, every frame: false once the last one that was hit is itself again (or 1.2 s have gone)
{
    void* const a = struck.who.load(); if (!a) return false; const double t = NowMs() - struck.at.load(); if (a != Player() && !Find(a)) { struck.who = nullptr; return false; }
    const float d = Dist(struck.from, Place(a)); if (d > struck.moved) struck.moved = d; if (Staggering(a)) struck.staggered = true;
    static double put = 0; if (d > 26 && struck.kind < 3 && !Knocked(a) && NowMs() - put > 15) { put = NowMs(); const float* p = Place(a); const float k = 24 / d, to[3] = { struck.from[0] + (p[0] - struck.from[0]) * k, struck.from[1] + (p[1] - struck.from[1]) * k, p[2] }; Bring(a, to); }   // a stagger takes nobody out of his hex
    const bool busy = Staggering(a) || (Knocked(a) != 0 && !Down(a)) || t < 450; if (busy && t < 6000) return t < 1200;
    if (!struck.told) { struck.told = true; Log("combat: %08x is itself again %.0f ms after the hit%s; it was moved %.0f units at most, stands %.0f from where it was", FormId(a), t, struck.staggered ? " (it staggered)" : "", struck.moved, d); } struck.who = nullptr; return false;
}
static bool HookHits()
{
    if (!detour::Call("what a hit does to the body", 0xd60d61, 0xe01630, (void*)HookHitMe, (void**)&hitMeWas)) return false;
    return true;
}
}   // namespace fight
}
