// The game's program: the renderer runs in two versions of it, 1.10.163 and 1.11.240 (Steam's newest). The source names every place by its
// address in 1.10.163; game_table.inc has the same place in 1.11.240. A place that is missing there does not compile.
// From Afterglow (https://github.com/local-ai-demon/afterglow, rhi/game.h, 1 January 2027; MIT, LICENSE-f4rhi.md). Here the newer version is
// known by its time stamp, and whatever has the size of 1.10.163 counts as that (programs built from the source have a stamp of their own).
#pragma once
#include <windows.h>
#include <stdint.h>
struct GamePlace { uint32_t was, now; };
constexpr GamePlace kGamePlaces[] = {
#include "game_table.inc"
};
constexpr uint32_t GameNow(uint32_t was)
{
    unsigned lo = 0, hi = sizeof kGamePlaces / sizeof *kGamePlaces;
    while (lo < hi) { const unsigned m = (lo + hi) / 2; if (kGamePlaces[m].was < was) lo = m + 1; else hi = m; }
    return kGamePlaces[lo].was == was ? kGamePlaces[lo].now : throw "not in game_table.inc";
}
enum GameVersion { kGameNotAsked, kGameUnknown, kGame163, kGame240 };
inline GameVersion GameFind() noexcept
{
    const char* const exe = (const char*)GetModuleHandleW(nullptr); const auto* const nt = (const IMAGE_NT_HEADERS64*)(exe + ((const IMAGE_DOS_HEADER*)exe)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp == 0x6a727fcc && nt->OptionalHeader.SizeOfImage == 0x425a000) return kGame240;
    return nt->OptionalHeader.SizeOfImage >= 0x6737000 ? kGame163 : kGameUnknown;   // (unknown: the test programs, another version)
}
inline GameVersion g_game = kGameNotAsked;      // found at the first question: constants of other files are set before any order of theirs is certain
inline GameVersion GameIs() noexcept { if (g_game == kGameNotAsked) g_game = GameFind(); return g_game; }
inline bool GameNew() noexcept { return GameIs() == kGame240; }
inline bool GameKnown() noexcept { return GameIs() != kGameUnknown; }
#define RVA(was) (GameNew() ? []() noexcept { constexpr uint32_t v = GameNow(was); return (size_t)v; }() : (size_t)(was))
// How many of `size` pixels the game draws at one of its ratios. 1.11.240 makes the size a multiple of 8 and takes 0.00001 off the ratio, so its size x ratio ends just below the
// number of pixels its viewport covers; 1.10.163 keeps steps of 1/1024 and covers size x ratio rounded down.
inline unsigned Drawn(unsigned size, float ratio) noexcept { return (unsigned)((float)size * ratio + (GameNew() ? 0.06f : 0.0f)); }
inline float g_drawnSize[2] = { 0, 0 };      // what Drawn gives for the picture on a frame drawn at a ratio (0: at full size), for the viewports (native/n11_context.h)
#define VER(was, now) (GameNew() ? (now) : (was))      // a field, a register or a number that differs between the two
