// The fall that does not end (F4RHI_LANDFIX; docs\port\CHANGES.md 3.13). Part of f4rhi.cpp.
//
// When a character's feet touch the ground the game sends his animations the landing, once, and does not look at what became of
// it (Actor::ProcessEvent of the character controller's change of state, 0x140dbe7b0). The animation graph can refuse it: while it is still blending
// into the fall (a quarter of a second), while it is being linked again after a change of cell or equipment, while the Pip-Boy
// is open. The character then stands on the ground and slides about in the pose of the fall until he jumps or falls again. Here
// it is sent again to whoever has fallen, has stood on the ground for more than a second since and has animations that are still in the air
// (bInJumpState), by the game's own function, three times at most. Whoever has not fallen is left alone: ghouls that lie in
// ambush have that value set for as long as they wait.
namespace landed {
static char* Exe() { return reinterpret_cast<char*>(GetModuleHandleA(nullptr)); }
struct Who { UINT handle; double since; int sent; }; static std::vector<Who> late; static unsigned total = 0; static bool watchOnly = false;   // (a test: said, not sent)
// Who has fallen: noted where the game is told of it (in the physics step, any thread), forgotten once he stands with animations that do too.
struct Fell { void* actor; double at; }; static std::vector<Fell> fell; static SRWLOCK lock = SRWLOCK_INIT;
using ChangeFn = int (*)(char* sink, const UINT* change, void* source); static ChangeFn was = nullptr;
static int Change(char* sink, const UINT* change, void* source)   // the sink is the actor + 0x160; change: from, to (0 ground, 1 jumping, 2 in the air)
{
    if (change[1] == 1 || change[1] == 2 || change[0] == 1 || change[0] == 2) { void* const a = sink - 0x160; const double now = NowMs(); AcquireSRWLockExclusive(&lock); size_t k = 0; while (k < fell.size() && fell[k].actor != a) ++k; if (k < fell.size()) fell[k].at = now; else if (fell.size() < 256) fell.push_back({ a, now }); ReleaseSRWLockExclusive(&lock); }
    return was(sink, change, source);
}
static bool HasFallen(void* a, double now) { bool is = false; AcquireSRWLockShared(&lock); for (const Fell& f : fell) if (f.actor == a && now - f.at < 60000) is = true; ReleaseSRWLockShared(&lock); return is; }
static void Forget(void* a, double now) { AcquireSRWLockExclusive(&lock); for (size_t k = fell.size(); k-- > 0; ) if ((fell[k].actor == a && now - fell[k].at > 1000) || now - fell[k].at > 60000) fell.erase(fell.begin() + k); ReleaseSRWLockExclusive(&lock); }
static void* name = nullptr;   // BSFixedString "bInJumpState"
// 1: on the ground, the animations in the air. 0: all is well, or not one to look at.
static int Late(char* a)
{
    __try {
        char* const process = *reinterpret_cast<char**>(a + 0x300); if (!process || !*reinterpret_cast<void**>(a + 0xb8)) return 0; const UINT bits = *reinterpret_cast<UINT*>(a + 0x130); if ((bits >> 17 & 15) || (bits >> 21 & 15)) return 0;   // dead or dying; knocked down or getting up
        char* const c = reinterpret_cast<char* (*)(void*)>(Exe() + RVA(0xe72d50))(process); if (!c || *reinterpret_cast<int*>(c + 0x2c0) != 0 || *reinterpret_cast<int*>(c + 0x304) != 0xb || !(*reinterpret_cast<UINT*>(c + 0x300) & 0x100)) return 0;   // on the ground, nothing else asked for, something under the feet
        bool air = false; void* const h = a + 0x48; if (!(*reinterpret_cast<bool (***)(void*, void*, bool*)>(h))[21](h, &name, &air)) return 0; return air ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static bool Standing(char* a) { __try { char* const c = reinterpret_cast<char* (*)(void*)>(Exe() + RVA(0xe72d50))(*reinterpret_cast<char**>(a + 0x300)); return c && *reinterpret_cast<int*>(c + 0x2c0) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return true; } }
static bool Send(char* a) { const UINT change[2] = { 2, 0 }; __try { was(a + 0x160, change, nullptr); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }   // from the air to the ground
static void Look(char* a, UINT handle, double now)
{
    size_t k = 0; while (k < late.size() && late[k].handle != handle) ++k; if (k == late.size() && !HasFallen(a, now)) return; const bool is = Late(a) != 0;
    if (!is) { if (k == late.size()) { if (Standing(a)) Forget(a, now); } else { if (late[k].sent && total <= 20) Log("landing: %08x has landed after all, %.1f s late", *reinterpret_cast<UINT*>(a + 0x14), (now - late[k].since) / 1000); late.erase(late.begin() + k); } return; }
    if (k == late.size()) { if (late.size() < 64) late.push_back({ handle, now, 0 }); return; }
    if (late[k].sent < 3 && now - late[k].since > 1200.0 * (late[k].sent + 1)) { ++late[k].sent; if (watchOnly) Log("landing: %08x stands on the ground, still falling after %.1f s", *reinterpret_cast<UINT*>(a + 0x14), (now - late[k].since) / 1000); else if (Send(a) && ++total <= 20) Log("landing: %08x stands on the ground and his animations are still falling: the landing is sent again (%d)", *reinterpret_cast<UINT*>(a + 0x14), late[k].sent); }
}
static int Handles(UINT* out, int most) { __try { char* const lists = *reinterpret_cast<char**>(Exe() + RVA(0x58cee98)); if (!lists) return 0; const UINT* const h = *reinterpret_cast<UINT**>(lists + 0x40); const UINT n = *reinterpret_cast<UINT*>(lists + 0x50); if (!h || n > 4096) return 0; const int m = (int)std::min<UINT>(n, (UINT)most); memcpy(out, h, m * sizeof *h); return m; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static void Tick()   // every frame, on the game's main thread
{
    static double at = 0; if (!OnMainThread()) return; const double now = NowMs(); if (now - at < 100) return; at = now; static bool asked = false; if (!EnvIs("F4RHI_LANDFIX", "1") && !watchOnly) { late.clear(); return; }
    if (!asked) { asked = true; static const unsigned char first[] = { 0x48, 0x89, 0x5c, 0x24, 0x18 }, first2[] = { 0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x5b, 0x10 }; if (!detour::Entry("a character's change from ground to air and back", RVA(0xdbe7b0), VER(first, first2), VER(sizeof first, sizeof first2), (void*)Change, (void**)&was)) was = nullptr; Log("landing: %s", was ? "sent again to whoever has missed it (F4RHI_LANDFIX=1)" : "left as the game has it"); } if (!was) return;
    char* const player = [] { __try { return *reinterpret_cast<char**>(Exe() + RVA(0x5aa4388)); } __except (EXCEPTION_EXECUTE_HANDLER) { return (char*)nullptr; } }(); if (!player) return;
    if (!name) { __try { reinterpret_cast<void* (*)(void**, const char*)>(Exe() + RVA(0x1b41d40))(&name, "bInJumpState"); } __except (EXCEPTION_EXECUTE_HANDLER) { return; } } if (!name) return;
    Look(player, 0, now); static UINT h[256]; const int n = Handles(h, 256);
    for (size_t k = late.size(); k-- > 0; ) if (late[k].handle && std::find(h, h + n, late[k].handle) == h + n) late.erase(late.begin() + k);   // gone from here
    for (int i = 0; i < n; ++i) { char* const a = hexmove::Held(h[i]); if (!a) continue; if (a != player) Look(a, h[i], now); hexmove::Drop(a); }
}
}
