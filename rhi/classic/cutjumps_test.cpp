// cutjumps.h: does it count what jumps, and nothing else? Exit code: what is wrong.
#include <cstdio>
#include <cmath>
#include "cutjumps.h"
static int bad = 0; static CutJumps j; static void Is(bool ok, const char* what) { printf("%s    %s\n", ok ? "ok" : "FAIL", what); bad += !ok; }
static const auto yes = [](float, float) { return true; }; static const auto no = [](float, float) { return false; };
int main()
{
    const float dt = 1 / 60.f; const float lo = -260, hi = 1100;
    // the program's own speeds: down at 3500, up at 5000 a second, at 30, 60 and 144 frames
    const float rates[] = { 30, 60, 144 }; for (float f : rates) { j.Start(1); float h = 900; for (int i = 0; i < 400; ++i) { j.Frame(1 / f, 0); for (int k = 0; k < 20; ++k) j.Put(k, 3, h, lo, hi, 1 / f, 0, yes); h = h > 0 ? std::fmax(0.f, h - 3500 / f) : 0; } Is(j.jumps == 0 && j.backs == 0 && j.changed == 20, "a height that comes down at 3500 a second does not jump"); }
    j.Start(1); { float h = 0; for (int i = 0; i < 100; ++i) { j.Frame(dt, 0); j.Put(5, 5, h, lo, hi, dt, 0, yes); h += 5000 * dt; } } Is(j.jumps == 0 && j.backs == 0, "nor one that goes up at 5000 a second");
    j.Start(2); for (int i = 0; i < 100; ++i) { j.Frame(dt, 7); for (int k = 0; k < 3; ++k) j.Put(-40 + k, -9, i < 50 ? 190.f : 0.f, lo, hi, dt, 7, [k](float, float) { return k == 0; }); } Is(j.jumps == 3 && j.jumpFrames == 1 && j.jumpsShown == 1 && j.changed == 3 && j.worstN == 3 && j.backs == 0, "three cells at once from 190 to 0: three jumps in one frame, one with something there"); Is(j.worst[0].from == 190 && j.worst[0].to == 0 && j.worst[0].x == -40 && j.worst[0].y == -9 && j.worst[0].z == 7, "and it says where, from what to what, and where he was");
    j.Start(3); for (int i = 0; i < 100; ++i) { j.Frame(dt, 0); j.Put(1, 1, i & 1 ? 1e9f : 5000.f, lo, hi, dt, 0, yes); j.Put(2, 1, i & 1 ? -40000.f : -300.f, lo, hi, dt, 0, yes); } Is(j.jumps == 0 && j.changed == 0, "over the highest and under the lowest height nothing counts");
    j.Start(4); { float h = 0; for (int i = 0; i < 240; ++i) { j.Frame(dt, 0); h = i < 30 ? i * 4.f : i < 60 ? 240 - i * 4.f : 0; j.Put(1, 1, h, lo, hi, dt, 0, yes); } } Is(j.jumps == 0 && j.backs == 1 && j.backsShown == 1 && j.backN == 1 && j.back[0].shown, "up by 120 and down again within a second: once there and back");
    j.Start(5); { for (int i = 0; i < 400; ++i) { j.Frame(dt, 0); const float h = i < 30 ? i * 4.f : i < 250 ? 120 : i < 280 ? 120 - (i - 250) * 4.f : 0; j.Put(1, 1, h, lo, hi, dt, 0, yes); } } Is(j.jumps == 0 && j.backs == 0, "up by 120 and down again four seconds later: no flicker");
    j.Start(6); for (int i = 0; i < 300; ++i) { j.Frame(dt, 0); j.Put(1, 1, 100 + 30 * std::sin(i * 0.2f), lo, hi, dt, 0, yes); } Is(j.jumps == 0 && j.backs == 0, "a wobble of less than 40 to each side of where it began is neither");
    j.Start(7); for (int i = 0; i < 40; ++i) { j.Frame(dt, 0); j.Put(i * 128, 1, i & 1 ? 0.f : 500.f, lo, hi, dt, 0, yes); } Is(j.jumps == 0 && j.changed == 0, "another cell in the same place is not compared with the one before");
    j.Start(8); for (int i = 0; i < 2; ++i) { j.Frame(dt, 0); for (int k = 0; k < 40; ++k) j.Put(k, 2, i ? 0.f : 200.f + k, lo, hi, dt, 0, k == 5 ? +yes : +no); } { bool small = false, big = false; for (int i = 0; i < j.worstN; ++i) { small = small || (j.worst[i].x == 5 && j.worst[i].shown); big = big || j.worst[i].x == 39; } Is(j.jumps == 40 && j.worstN == 8 && small && big, "of forty jumps the eight worst are kept, those with something there before all others"); }
    j.Start(9); for (int i = 0; i < 600; ++i) { j.Frame(dt, 0); j.Plane(i < 60 ? 190.f : i < 120 ? 150.f : i < 180 ? 190.f : i < 400 ? 150.f : 190.f); } Is(j.turns == 2, "the height of the room: down, up and down again within 2 s each are two turns, up after four seconds is none");
    j.Start(10); for (int i = 0; i < 600; ++i) { j.Frame(dt, 0); j.Plane(190 + 3.9f * std::sin(i * 0.3f) + (i > 300 ? 256.f : 0.f)); } Is(j.turns == 0, "a wobble under 8 and another storey are none");
    printf(bad ? "%d WRONG\n" : "all right\n", bad); return bad;
}
