// The reload that starts again and again in third person (F4RHI_RELOADFIX; docs\port\CHANGES.md 3.13). Part of f4rhi.cpp.
//
// In third person all states of a reload (standing, walking, turning, sneaking, sprinting) share one node that plays it, ReloadLoopSM. What
// becomes of it when one state changes to another is up to the transition: CONTINUE goes on with it, BLEND starts it from the
// beginning. In WeaponBehavior.hkx nearly all of them say CONTINUE. Two say BLEND, setting off and stopping while sneaking, and so do the ones into and
// out of a sprint. Every step that follows the last one within the quarter of a second of the blend then starts it anew, and it
// never ends for somebody who goes on in short steps, or changes from one key to another. Here these go on with the reload too (hkbTransitionEffect::applySelfTransitionMode, 0x1419bdfa0). A new reload is not
// touched: it comes by another transition.
namespace reload {
using Fn = void (*)(char* effect, const void* context, char* generator, int mode); static Fn was = nullptr; static std::atomic<bool> on{ false }; static std::atomic<unsigned> kept{ 0 };
static void (*heard)(const char* effect, const char* from, const char* to, int mode, bool kept) = nullptr;   // (the test's log)
static const char* NameOf(const char* node) { if (!node) return ""; const char* const s = reinterpret_cast<const char*>(*reinterpret_cast<const uintptr_t*>(node + 0x38) & ~uintptr_t(1)); return s ? s : ""; }
static bool Reloading(const char* context)   // is the node of the reload playing in this character's graph?
{
    const char* root = *reinterpret_cast<const char* const*>(context + 8); if (!root) root = *reinterpret_cast<const char* const*>(*reinterpret_cast<const char* const*>(context) + 0x80); if (!root) return false;
    const char* const active = *reinterpret_cast<const char* const*>(root + 0xe0); if (!active) return false; const char* const* const list = *reinterpret_cast<const char* const* const*>(active); const int n = *reinterpret_cast<const int*>(active + 8); if (!list || n < 1 || n > 20000) return false;
    for (int i = 0; i < n; ++i) { const char* const node = list[i] ? *reinterpret_cast<const char* const*>(list[i]) : nullptr; if (node && !strcmp(NameOf(node), "ReloadLoopSM")) return true; } return false;
}
static void Self(char* effect, const void* context, char* generator, int mode)
{
    bool keep = false; const int kind = mode & 0x7f;
    if (kind == 2 || kind == 3) {
        const char* const from = NameOf(*reinterpret_cast<char**>(effect + 0x98)), * const to = NameOf(generator);
        const bool sneak = !strcmp(to, "RifleSneakReload Locomotion Blend") || !strcmp(to, "RifleSneakReloadIdleSM");
        const bool sprint = (!strcmp(to, "ModifierGenerator_Sprinting") && !strcmp(from, "RifleDrawnDefault_MG")) || (!strcmp(from, "ModifierGenerator_Sprinting") && !strcmp(to, "RifleDrawnDefault_MG"));
        keep = on.load(std::memory_order_relaxed) && (sneak || (sprint && Reloading(static_cast<const char*>(context)))); if (keep) kept.fetch_add(1, std::memory_order_relaxed);
        if (heard) heard(NameOf(effect), from, to, mode, keep);
    }
    was(effect, context, generator, keep ? 1 : mode);
}
static void Tick()   // every frame, on the game's main thread; the animations run on others
{
    static UINT n = 0; static bool asked = false; if (n++ % 30 || !OnMainThread()) return; const bool want = EnvIs("F4RHI_RELOADFIX", "1");
    if (want && !asked) { asked = true; static const unsigned char first[] = { 0x48, 0x89, 0x5c, 0x24, 0x10 }; if (!detour::Entry("what a change of state does to a running animation", RVA(0x19bdfa0), first, sizeof first, (void*)Self, (void**)&was)) was = nullptr; Log("reload: %s", was ? "goes on when the character moves, sneaks or sprints (F4RHI_RELOADFIX=1)" : "left as the game has it"); }
    on = want && was;
}
}
