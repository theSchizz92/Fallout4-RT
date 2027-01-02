// Two grenades in the hand at once (F4RHI_TWICEFIX; docs\port\CHANGES.md 3.13). Part of f4rhi.cpp.
//
// What the player has equipped is a list with one weapon for each slot; every grenade and mine shares one slot. When the character's
// model is loaded the game goes through the inventory and adds each weapon that is marked as worn, unless it is the one it finds in
// that slot (0x14041f340). Two marked ones both go in, and one of them again with every further load. The animations are chosen by the
// keywords of everything in the list, so that the wrong ones run whenever a weapon is drawn: the character stutters at walking
// speed. Taking the grenades off and putting one on again cures it, and that is what is done here, with the game's own functions, once two
// weapons have shared the grenade slot for a second. The one the game was using stays.
namespace twice {
struct Item { char* object; char* instance; void* slot; uint64_t index; void* data; };   // EquippedItem, 0x28 bytes
static char* Exe() { return reinterpret_cast<char*>(GetModuleHandleA(nullptr)); }
static constexpr unsigned kGrenadeSlot = 0x46aac; static constexpr unsigned char kWeapon = 0x2b;
static char* Player() { char* const p = *reinterpret_cast<char**>(Exe() + RVA(0x5aa4388)); return p && *reinterpret_cast<char**>(p + 0x300) && *reinterpret_cast<char**>(*reinterpret_cast<char**>(p + 0x300) + 8) ? p : nullptr; }
// The grenades in the player's list: how many, and the first, which is the one the game uses. Only this thread changes the list of the player.
static int Grenades(Item* first)
{
    int found = 0;
    __try {
        char* const p = Player(); if (!p) return 0; char* const m = *reinterpret_cast<char**>(*reinterpret_cast<char**>(p + 0x300) + 8);
        const Item* const list = *reinterpret_cast<Item**>(m + 0x288); const unsigned size = *reinterpret_cast<unsigned*>(m + 0x298); if (!list || size > 64) return 0;
        for (unsigned i = 0; i < size; ++i) if (list[i].object && list[i].slot && (unsigned char)list[i].object[0x1a] == kWeapon && *reinterpret_cast<unsigned*>(static_cast<char*>(list[i].slot) + 0x14) == kGrenadeSlot && !found++) *first = list[i];
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return found;
}
static bool Again(const Item& keep)
{
    using OffFn = bool (*)(void* manager, void* actor, const void* slot, bool queue, bool force); using OnFn = bool (*)(void* manager, void* actor, const void* item, unsigned stack, unsigned number, const void* slot, bool queue, bool force, bool sounds, bool now, bool locked);
    __try {
        void* const manager = *reinterpret_cast<void**>(Exe() + RVA(0x59d75c8)); char* const p = Player(); if (!manager || !p) return false;
        struct { char* object; char* instance; } item = { keep.object, nullptr };   // (a grenade has no instance of its own; the game looks it up)
        if (!reinterpret_cast<OffFn>(Exe() + RVA(0xe1c390))(manager, p, keep.slot, false, true)) return false;
        reinterpret_cast<OnFn>(Exe() + RVA(0xe1bcd0))(manager, p, &item, 0, 1, keep.slot, false, false, false, true, false); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void Tick()   // every frame, on the game's main thread
{
    static double at = 0, since = 0; static int tries = 0; if (tries > 4 || !OnMainThread()) return; const double now = NowMs(); if (now - at < 250) return; at = now;
    if (!EnvIs("F4RHI_TWICEFIX", "1")) return; Item first; const int n = Grenades(&first); if (n < 2) { since = 0; return; }
    if (!since) since = now; if (now - since < 1000) return; since = 0; const unsigned form = *reinterpret_cast<unsigned*>(first.object + 0x14); const bool did = Again(first); Item left; const int after = Grenades(&left); tries = after > 1 ? tries + 1 : 0;
    Log("two grenades: %d shared the grenade slot; %s, %d left (%08x)%s", n, did ? "taken off and one put on again" : "could not be taken off", after, form, tries > 4 ? "; not tried again" : "");
}
}
