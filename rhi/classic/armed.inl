// The weapon in hand while one walks (docs\classic\DESIGN.md 5). Part of hexmove.inl, inside its namespace.
//
// With a weapon drawn the game goes over to the way of a shooter seen from behind: the body looks where the camera looks, and the keys make it
// step sideways and backwards. Seen from above that is wrong: he looks where he goes, and at the target for the shot alone. Two questions of the
// game's are answered differently for the player, while the view from above has the camera; everything else about his movement stays the game's:
//   Actor::UseScreenSpaceMovement (0x140db0240): do the keys mean directions of the picture, and does the body turn into them? "Yes" with a weapon drawn too.
//   Actor::ShouldPivotToFaceCamera (entry 0x2d44190 of the player's table): is he turned to the camera (while he draws, and for a while after a shot)? "No".
//   console: classic facing 1|0 : where he looks and where he goes, four times a second (tests)
using AskFn = bool (__fastcall*)(void* actor); static AskFn screenWas = nullptr, pivotWas = nullptr;
static bool FromAbove(void* actor) { return actor && actor == Player() && classic::Hears(); }
static bool __fastcall HookScreen(void* actor)
{
    if (screenWas(actor)) return true; if (!FromAbove(actor)) return false;
    __try { const UINT d = At<UINT>(actor, 0x134) >> 1 & 7; return d >= 2 && d <= 5 && At<char>(Exe(), 0x3792958) && !reinterpret_cast<bool (*)(void*)>(Exe() + 0x124b0f0)(Global(classic::kCamera)); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }   // what the game asks besides: its own setting, and not in a piece of furniture
}
static bool __fastcall HookPivot(void* actor) { return !FromAbove(actor) && pivotWas(actor); }
static void HookArmed()
{
    static const unsigned char first[] = { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20 }; if (!detour::Entry("the player's movement with a weapon drawn", 0xdb0240, first, sizeof first, (void*)HookScreen, (void**)&screenWas)) screenWas = nullptr;
    const bool pivot = Slot("turning to the camera", 0x2d44190, 0xeb2030, (void*)HookPivot, (void**)&pivotWas); Log("hexmove: with a weapon drawn he looks where he goes: %s%s", screenWas ? "yes" : "NO", pivot ? "" : "; the game may turn him to the camera");
}
static bool facingLog = false; static void FacingLog()
{
    static double at = 0; static float was[3]; const double t = NowMs(); if (!facingLog || t - at < 250) return; float p[3]; if (!Place(Player(), p)) return; const float d = Away(p, was), v = d / (float)(t - at) * 1000, look_ = view::Turn(At<float>(Player(), 0xc8) / view::kRad), way = view::Turn(atan2f(p[0] - was[0], p[1] - was[1]) / view::kRad); const bool fresh = t - at > 600; at = t; memcpy(was, p, 12); if (fresh) return;
    const UINT s = At<UINT>(Player(), 0x134); if (d < 6) Log("facing: stands at %.0f %.0f %.0f, looks to %.0f; camera %.0f; weapon state %u, gun %u", p[0], p[1], p[2], look_, classic::heading.now, s >> 1 & 7, s >> 14 & 15); else Log("facing: goes to %.0f at %.0f units a second, looks to %.0f: %.0f degrees off; camera %.0f; weapon state %u, gun %u", way, v, look_, fabsf(view::Between(way, look_)), classic::heading.now, s >> 1 & 7, s >> 14 & 15);
}
