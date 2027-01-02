// The first-person camera on a door sill (F4RHI_DOORSTEP; docs\port\CHANGES.md 3.13). Part of f4rhi.cpp.
//
// In first person the camera trails a little behind the body, to take the edge off the bumps of the ground (FirstPersonState::Update,
// 0x141243220): about 22 units in a run. The game fades that out while the player stands on a moving object. But it asks whether
// the thing underfoot COULD move, not whether it does (Actor::IsOnMovingObject(false), 0x140d72ae0): the sill of a sliding door belongs to
// the door. So the view leaps forward on every such sill and falls back behind it. The fade is taken once a frame, so it is faster
// and harder at a high frame rate: in a run at 370 units a second the view goes 279 to 483 at 60 frames a second, 234 to 565 at 130.
// Here the camera's own question, and no other, is asked the way the game asks it for falls: does it move (more than 5 units a second).
// A lift or a vertibird under way is as before.
namespace doorstep {
using Fn = bool (*)(void* actor, bool moves); static Fn was = nullptr; static std::atomic<bool> on{ false };
static bool Asked(void* actor, bool moves) { return was(actor, moves || on.load(std::memory_order_relaxed)); }
static void Tick()   // every frame, on the game's main thread
{
    static UINT n = 0; static bool tried = false; if (n++ % 30 || !OnMainThread()) return; const bool want = EnvIs("F4RHI_DOORSTEP", "1");
    if (want && !tried) { tried = true; const bool in = detour::Call("the first-person camera on a door sill", RVA(0x124347b), RVA(0xd72ae0), (void*)Asked, (void**)&was); Log("door sills: %s", in ? "the first-person view does not leap on them (F4RHI_DOORSTEP=1)" : "left as the game has them"); }
    on = want && was;
}
}
