// Whether the player is inside a building of the open world, by the game's own word (docs\classic\DESIGN.md, section 3). Inside namespace world.
// The game puts boxes of sound ("acoustic spaces", 757 of them in Fallout4.esm, over a dozen at Bunker Hill) where a building of the open world has an inside. They are looked for
// among the references of the loaded cells round him, a few a frame, and kept with their place, size and turn. (The game's listener has a list of those it is in, exe+0x378a750,
// but it was empty while he stood in one: the listener is not where the player is.) Only read, on the main thread, nothing of the game's is called or written.
struct Box { UINT form = 0; float at[3] = {}, half[3] = {}, turn = 0; };   // its middle, half its size, turned about the upright
static std::vector<Box> allBoxes; static Box boxes[8]; static int boxN = 0;   // allBoxes: round here; boxes: those he is in now
static bool InBox(const Box& b, float x, float y, float more) { const float dx = x - b.at[0], dy = y - b.at[1], c = cosf(b.turn), s = sinf(b.turn); return fabsf(dx * c - dy * s) < b.half[0] + more && fabsf(dx * s + dy * c) < b.half[1] + more; }
static int BoxCells(char** out, int most) { int n = 0; __try { char* tes = static_cast<char*>(Global(0x5aa4288)); if (!tes || At<char*>(tes, 0x58)) return 0; char* const g_ = At<char*>(tes, 0x18); if (!g_) return 0; const int len = At<int>(g_, 0x10); char** cells_ = At<char**>(g_, 0x18); if (len < 1 || len > 32 || !cells_) return 0; for (int i = 0; i < len * len && n < most; ++i) if (cells_[i] && abs(i / len - len / 2) <= 1 && abs(i % len - len / 2) <= 1) out[n++] = cells_[i]; } __except (EXCEPTION_EXECUTE_HANDLER) { n = 0; } return n; }
static Box roofBox;   // where there is no box of the game: round the covered floors about him (for objects.inl)
static int boxSeen[4];   // tests: references, sound spaces, with more data, with a size
static int BoxesRaw(char* cell, UINT from, UINT to, Box* out, int most, UINT* size)
{
    int n = 0; *size = 0; __try { char** const refs = At<char**>(cell, 0x70); const UINT count = At<UINT>(cell, 0x80); if (!refs || count > 200000) return 0; *size = count;
        for (UINT i = from; i < to && i < count && n < most; ++i) {
            char* const r = refs[i]; char* const base = r ? At<char*>(r, 0xe0) : nullptr; ++boxSeen[0]; if (!base || base[0x1a] != 0x13) continue; ++boxSeen[1]; char* const extra = At<char*>(r, 0x100); if (!extra) continue; ++boxSeen[2];   // 0x13: an acoustic space
            char* e = At<char*>(extra, 8); for (int k = 0; e && k < 64 && At<unsigned char>(e, 0x12) != 0x67; ++k) e = At<char*>(e, 8); char* const shape = e && At<unsigned char>(e, 0x12) == 0x67 ? At<char*>(e, 0x18) : nullptr; if (!shape) continue; ++boxSeen[3];   // 0x67: the size of what is only a shape
            Box b; b.form = At<UINT>(r, 0x14); memcpy(b.at, r + 0xd0, 12); memcpy(b.half, shape + 0xc, 12); b.turn = At<float>(r, 0xc8); bool sane = true; for (float v : b.half) sane = sane && v > 8 && v < 20000; if (sane) out[n++] = b; } } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("classic: boxes: a cell's references could not be read (%u to %u of %u)", from, to, *size); }
    return n;
}
static void BoxScan()   // outdoors, every frame: 150 references; all of them again after five seconds, or at once in other cells
{
    static char* cells_[16]; static int count = 0, cell = 0; static UINT at = 0; static double rest = 0; static std::vector<Box> found; char* here[16]; const double t = NowMs(); if (count && t < rest && cell >= count) { static double looked = 0; if (t - looked < 250) return; looked = t; }
    const int n = BoxCells(here, 16); if (n != count || memcmp(here, cells_, n * sizeof *here) || (cell >= count && t >= rest)) { count = n; memcpy(cells_, here, sizeof cells_); cell = 0; at = 0; found.clear(); } if (cell >= count) return;
    Box b[16]; UINT size = 0; const int k = BoxesRaw(cells_[cell], at, at + 150, b, 16, &size); found.insert(found.end(), b, b + k); at += 150; if (at < size) return; at = 0; if (++cell < count) return; rest = t + 5000; { static int told = 0; if (told++ < 3) Log("classic: boxes: %d cells, %d references, %d of them sound spaces, %d with more data, %d with a size", count, boxSeen[0], boxSeen[1], boxSeen[2], boxSeen[3]); memset(boxSeen, 0, sizeof boxSeen); } const bool other = found.size() != allBoxes.size(); allBoxes = found; if (other) { lookAgain = true; static int said = 0; if (said++ < 40) Log("classic: %zu of the game's boxes of a building's inside round here", allBoxes.size()); }
}
static bool Boxes(const float* feet, bool was)
{
    boxN = 0; const float more = was ? 60.f : 0.f; for (const Box& b : allBoxes) if (boxN < 8 && InBox(b, feet[0], feet[1], more) && fabsf(feet[2] + 60 - b.at[2]) < b.half[2] + 60 + more) boxes[boxN++] = b; return boxN > 0;
}
// Without a box (settlements, other people's houses): walls on most sides of him. A porch, an awning, a gangway, a scaffold have them on one or two
static bool Enclosed(const float* feet, bool was, float far_ = 1100)
{
    int n = 0; for (int k = 0; k < 12; ++k) { const float w = k * 0.5235988f, a[3] = { feet[0], feet[1], feet[2] + 100 }, b[3] = { feet[0] + cosf(w) * far_, feet[1] + sinf(w) * far_, feet[2] + 100 }; n += Pick(a, b, 41) <= 1; } return n >= (was ? 7 : 9);
}
