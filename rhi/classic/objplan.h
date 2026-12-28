// Which placed objects go, so that the player is seen from the classic mode's camera (docs\classic\DESIGN.md, section 3; `classic cut 5`).
// No Windows, no game: tested by objplan_test.cpp.
//
// Two steps, each on a thread of its own (Cutter, at the end, runs them; the game's thread hands things in and reads answers, and waits for neither):
//   1. Linker: what touches what, what holds what, which pieces make one building. Once for each cell when its objects arrive: they among themselves and at the seams with what is there.
//      The outcome is a Links: a finished picture of all cells that never changes again. A cell that is unloaded is dropped from the next one.
//   2. Planner: what goes now. Reads the newest Links, at most ten times a second.
//
// An object goes whole or stays whole. One goes for one of five reasons:
//   kWay      it stands before the player (or somebody he fights): lines from his body and from the ground round him to the camera meet it.
//   kOver     it hangs together with such a piece, lies over the line of sight and inside the gap that piece leaves: the storeys over a removed wall, the roof over them.
//   kRoof     he is inside, and it is a floor, a roof or a wall of a storey over his room.
//   kRoom     he is inside, and it stands between the camera and the room (any part of the room, not only his own place) without being one of the room's own walls.
//   kHung     nothing that stays holds it any more.
// What stands behind him, and floors at his height or lower, never go.
//
// Calm: what is gone is looked for with a wider net (kSlack to every side of him) than what stays, and comes back only when that has met nothing for kHold seconds.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <emmintrin.h>
#include "cutform.h"
#include "planclock.h"
#include "wallrows.h"
#include "crop.h"
#include "houseline.h"
#if __has_include("cutobj.h")
#include "cutobj.h"
#include "housecut.h"
#else
struct CutObj { float mid[3], axis[3][3], half[3]; unsigned ref, base, mesh; unsigned short flags; };   // the same as in cutobj.h
#endif
#ifdef OBJPLAN_TIME
#define OBJPLAN_T(k) { const double now_ = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); spent[k] += now_ - since_; since_ = now_; }
#else
#define OBJPLAN_T(k)
#endif
namespace objplan {
enum Flag { kMerged = 1, kNoTouch = 2, kMoves = 4, kLand = 8 /* its model lies under Landscape\: only what lies flat on the ground of that is ground, a tree or a rock goes like anything else */, kNever = 16, kLight = 32, kFrame = 64, kBuild = 128, kLeaf = 256 /* a tree, a hedge, a bush */, kRock = 512 /* a rock, a cliff, a mound */, kHangs = 1024 /* a vine on a wall */, kRides = 2048 /* loose: clutter, a weapon; with kNever */ };   // kFrame: a part of a scaffold (its model's path holds "scaff"): goes with all of its scaffold, or not at all. kBuild: a part of a building (its model lies under Architecture\): only those have a footprint and leave a base
enum Why : unsigned char { kStays, kWay, kOver, kRoof, kRoom, kHung, kWhys };
enum { kMost = 65536 };
static const float kNone = 1e9f, kBare = -1e30f;
static const float kWide = 340, kDeep = 300;       // outdoors so much of the ground round him that he can walk to is to be seen, to either side and towards the camera ...
static const float kWideIn = 320, kDeepIn = 120;   // ... and in a room, whose walls are to come back soon behind him
static const float kNear = 0.4f;     // outdoors and in: what is nearer to the camera than this part of the way goes when it is in the picture
static const float kGroundLess = 0.15f;   // with In::given: what is gone for the ground stays gone down to so much of it
static const float kHall = 1100, kHallPart = 0.1f, kHallLess = 0.05f, kHallOne = 0.125f, kHallBack = 0.025f, kHallOff = 160;   // with In::given: when he is in a room of the open world, all of its floor that he sees within kHall counts, for whatever is large or tall and hides so much of it; what is gone stays gone down to kHallLess. A single thing: kHallOne, for its shape in 8 x 8 x 8 cells is wider than it is (a rail car in a garage: 7 places of 63, by its triangles 6), and it comes back kHallBack under that. It does not hide the floor it stands on, kHallOff along the line to the camera
static const float kOverHim = 200;   // what begins so high over his feet belongs to the storeys over him
static const float kGroundOne = 0.3f, kGroundAll = 0.3f, kGroundPart = 0.1f;   // what hides nothing of him goes only when it hides so much of that ground by itself; and of several that hide more than kGroundAll together the worst go, as long as one still hides kGroundPart
static const float kSlice = 0.6f, kFrayed = 0.4f, kLone = 0.6f, kSingle = 420, kSliceMore = 0.15f;   // when so much of a building's front in the picture goes, the rest of it goes too, and comes back when kSliceMore less does: no slices
static const float kSlack = 80;      // more than a step of 64 there and back
static const float kHold = 1.0f;     // seconds that a thing must have been out of the way before it comes back (0.4: four times as many things that go or come for less than a second on a walk)
static const float kFloor = 48;      // what does not reach higher than this over his feet can be walked on or stepped over
static const float kLow = 104;        // LOW stays, whatever would take it: what ends under this over his feet (his chest) ...
static const float kWalk = 152;      // ... and what ends under this, a terrace, stairs, a fence, as long as the upper half of him is seen over it
static const float kLowMore = 12;    // both more by this for what is there, so that nothing blinks while he goes up steps
// Only what is TALL and LARGE may start a removal: clearly higher than he is; in the picture, seen from the camera, so many times as large as he is; and no pole: of eight slices across its length three are so wide. The walls and floors of a building and a whole scaffold count as large; everything smaller goes only with what it is attached to
static const float kTall = 144, kTallLess = 16;      // over his feet (he is 128 high); what is gone stays gone down to so much less
static const float kLargeSize = 6, kLargeLess = 0.8f, kSlim = 64;   // his own silhouette is 1; what is gone stays gone down to so much of it. kSlim: units
static const int kHalfHim = 10;      // twentieths of him: what hides so much of him by itself needs not be large, only to reach over kTall
static const float kHoldFar = 4, kHoldHigh = 8, kAwayFrom = 450, kSlackWide = 150;   // with In::given: what hides nothing any more, not even were he so much to one side, comes back after so many seconds when he is kAwayFrom the place where it last did; near that place, where he may be again at once, only after kHoldHigh ...
static const float kHigh = 400;      // ... and what begins so high over his feet always after kHoldHigh: nobody misses it there. Of that nothing is left to the map either: it goes whole or stays
static const float kWideSeen = 400, kDeepSeen = 400, kRightBy = 120;   // ... and so much of the ground round him, as far as he sees it, is to be seen, to either side and towards the camera. That counts for buildings and scaffolds; anything else (a wreck, a tree, a rock) goes only for him, for those he fights, for the ground kRightBy round him, or when it alone hides kGroundOne of all that ground
static const float kSmallHouse = 640, kOneStorey = 480, kScrap = 200, kPanel = 260;   // a house no larger than that goes as one. Of a larger one what is left lower or narrower than kScrap, with gone neighbours on two sides, goes too; and a panel (kPanel) between two that go
static const float kBeside = 300;     // ... and what lies so far outside the picture stays
static const float kHideMost = 0.25f, kHideWas = 0.15f, kHideLeast = 0.1f, kHideOne = 0.07f, kHideRock = 0.5f;   // with In::given, the last word: when things that reach over kBase over his feet still hide more than kHideMost of him together, they go, the worst first, until they hide no more than kHideLeast, or none hides kHideOne any more; what went for that stays gone down to kHideWas. Rocks: only for kHideRock
static const float kHideAlone = 0.3f, kHideAloneWas = 0.2f, kRightBeside = 100;   // ... or when one thing alone, a bush right before him, is in the way of so many of the lines to him, be it with leaves
static const float kHideTall = 0.15f, kHideTallWas = 0.1f;   // ... and what reaches over his head goes when such things hide more than this of him
static const float kStill = 3;        // so long he has to stand until the plan forgets how he came there
static const float kJump = 1500, kArrives = 10;   // so far from one plan to the next nobody runs: he was put there; for so many seconds the world round him is still being loaded
static const float kReturn = 0.4f;   // what a plan brings back at once (lower than his floor now) it has to want for so long
static const float kSoonFoot = 224;  // what he can step on within so far is his footing already: the stairs before him do not go just before he is on them
static const float kOffFoot = 144;   // what he stood on is still his footing so far from it
static const float kRiseRound = 400;   // with In::given: what is left of a thing comes up only when it would not hide him within so much of where he is either: he runs that in less than a second
static const float kLeastGone = 1.5f;   // ... and whatever went stays gone so long, but for what he stands on
static const float kStep = 64, kBaseNear = 28;   // ... and when what is left of the walls cut within kStep of him still hides more than kHideMost of him, that ends kBaseNear over his floor instead of kBase, the worst first
static const float kFront = 0.1f, kFrontWas = 0.07f;   // left to the map, of a building that is opened: what stands before him and covers so much of the picture down to his floor is cut too
static const float kUnderFoot = 64;  // with In::given: nothing under his floor goes. What begins more than this under it ends kBase over it
static const float kTouch = 10;      // gaps up to this still count as touching
static const float kBase = 56;       // so high over the street the lowest ring of a removed building stays
static const float kSameLine = 24;     // his floor has to be another one by so much before what ends over it ends elsewhere
static const float kStandLess = 16, kStandMore = 32;   // what he stands on ends kBase over his feet; that height moves only when he has come so near to it from below, or it lies so much too high
static const float kStrictHold = 2.f, kStrictSlack = 40, kStrictWide = 72, kStrictHigh = 150;   // Planner::Strict: seconds; units he may have moved; and so far to the side of his middle and over it, as large as they are at his place in the picture, what hangs together with something that hides him goes too
static const float kOnlyFrom = 24;   // his plane, for "classic objonly": so far before his middle, towards the camera
static const float kAskMs = 100, kAskWay = 48;   // a plan is asked for so often, and sooner when he has gone so far (objects.inl)
static const float kStrictAhead[3] = { 0.15f, 0.3f, 0.45f };   // ... and what will hide him that many seconds on goes now: asking, planning and fading take a fifth of a second together
static const float kStrictRound = 300, kStrictLong = 8;   // ... and while he runs nothing comes back that would hide him so far to any side of where he is, for so many seconds at the most: he is there in half a second, and it would be seen for a moment only
static const float kStrictSoon[4] = { 0.4f, 0.8f, 1.3f, 1.8f };   // ... and what is gone stays gone when it hides him that many seconds on, at the pace he has: he runs past a row of walls, and what hangs on two of them must not come up between them
static const float kArm = 60;        // ... and for a small thing that touches nothing at all, up to this

struct V3 { float x, y, z; };
inline V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V3 operator*(V3 a, float f) { return { a.x * f, a.y * f, a.z * f }; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Of(const float* p) { return { p[0], p[1], p[2] }; }

struct Shape   // finer than a box: which of 8 x 8 x 8 equal cells of an object's box hold any of its triangles
{
    uint64_t bit[8];   // bit[z], bit y * 8 + x; x along axis[0]
    const CutForm* form = nullptr;   // the triangles themselves, for lines, for what touches and for how high it is where; null: only the cells are known
    static Shape Of(const CutForm* f) { Shape s; if (!f) return Full(); static_assert(sizeof s.bit == sizeof f->bit, "cells"); memcpy(s.bit, f->bit, sizeof s.bit); s.form = f; return s; }
    static Shape Full() { Shape s; for (uint64_t& b : s.bit) b = ~0ull; return s; }
    bool At(int x, int y, int z) const { return bit[z] >> (y * 8 + x) & 1; }
    // As a full area: what lies between two filled cells of a row, a column or a pile is filled as well. A frame of bars disturbs like a wall, though one sees through between them
    Shape Whole() const
    {
        Shape s = *this; s.form = nullptr; for (uint64_t& b : s.bit) { uint64_t up = b; for (int k = 0; k < 7; ++k) up |= up << 1 & 0xfefefefefefefefeull; uint64_t down = b; for (int k = 0; k < 7; ++k) down |= down >> 1 & 0x7f7f7f7f7f7f7f7full; b = up & down; up = down = b; for (int k = 0; k < 7; ++k) { up |= up << 8; down |= down >> 8; } b = up & down; }
        uint64_t under[8], over[8]; under[0] = s.bit[0]; over[7] = s.bit[7]; for (int k = 1; k < 8; ++k) { under[k] = under[k - 1] | s.bit[k]; over[7 - k] = over[8 - k] | s.bit[7 - k]; } for (int k = 0; k < 8; ++k) s.bit[k] = under[k] & over[k]; return s;
    }
};
struct Land { int x = 0, y = 0; float h[33][33]; };   // the landscape under one cell: its place in cells of 4096 units, heights 128 units apart ([north][east])
struct Inside { float mid[3], half[3], turn; };       // a box of the open world's insides (fakeroom.inl), turned about the upright the game's way round

struct Tile { enum { kSide = 128 }; unsigned char wall[kSide * kSide], roof[kSide * kSide]; bool land; float h[33][33];   // h: the landscape there, if it is known (Land)
    float Ground(float x, float y) const { const float u = std::clamp(x / 128, 0.f, 31.99f), v = std::clamp(y / 128, 0.f, 31.99f); const int i = (int)u, j = (int)v; const float s = u - i, t = v - j; return (h[j][i] * (1 - s) + h[j][i + 1] * s) * (1 - t) + (h[j + 1][i] * (1 - s) + h[j + 1][i + 1] * s) * t; } };   // of 4096 x 4096 units, cells of 32: where walls of buildings stand on the ground (2: of a piece with a room in it, up to a whole house), and where any part of a building is overhead
struct Raster   // an object seen from above, on cells of 32 units
{
    const CutObj& o; int a, b; uint64_t column, stands; bool thick;   // stands: columns that begin low and are a third filled: walls. thick: not a wall by itself
    float ha, hb, rx, ry;
    Raster(const CutObj& o_, const Shape& s) : o(o_), column(0), stands(0) { int u = 0; for (int k = 1; k < 3; ++k) if (std::fabs(o.axis[k][2]) > std::fabs(o.axis[u][2])) u = k; a = u == 0 ? 1 : 0; b = u == 2 ? 1 : 2; for (int z = 0; z < 8; ++z) for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) if (s.At(x, y, z)) { const int c[3] = { x, y, z }; column |= 1ull << (c[b] * 8 + c[a]); } const bool down = o.axis[u][2] < 0; for (int j = 0; j < 8; ++j) for (int i = 0; i < 8; ++i) { int n = 0; bool low = false; for (int h = 0; h < 8; ++h) { int c[3]; c[a] = i; c[b] = j; c[u] = down ? 7 - h : h; if (s.At(c[0], c[1], c[2])) { ++n; low = low || h < 2; } } if (low && n >= 3) stands |= 1ull << (j * 8 + i); } thick = std::min(o.half[a], o.half[b]) > 60; ha = o.half[a]; hb = o.half[b]; const float ga = std::max(ha, 17.f), gb = std::max(hb, 17.f); rx = ga * std::fabs(o.axis[a][0]) + gb * std::fabs(o.axis[b][0]); ry = ga * std::fabs(o.axis[a][1]) + gb * std::fabs(o.axis[b][1]); }
    bool At(float x, float y, uint64_t column) const { const float dx = x - o.mid[0], dy = y - o.mid[1], p = dx * o.axis[a][0] + dy * o.axis[a][1], q = dx * o.axis[b][0] + dy * o.axis[b][1]; if (std::fabs(p) > std::max(ha, 17.f) || std::fabs(q) > std::max(hb, 17.f)) return false; const int i = std::clamp((int)((p + ha) * 4 / ha), 0, 7), j = std::clamp((int)((q + hb) * 4 / hb), 0, 7); if (ha < 20) return (column >> (j * 8) & 255) != 0; if (hb < 20) return (column & 0x0101010101010101ull << i) != 0; return column >> (j * 8 + i) & 1; }
    template <class F> void Each(float x0, float y0, int side, const F& f) const { Each(x0, y0, side, column, f); }
    template <class F> void Each(float x0, float y0, int side, uint64_t column, const F& f) const { const int u0 = std::max(0, (int)std::floor((o.mid[0] - rx - x0) / 32)), u1 = std::min(side - 1, (int)std::floor((o.mid[0] + rx - x0) / 32)), v0 = std::max(0, (int)std::floor((o.mid[1] - ry - y0) / 32)), v1 = std::min(side - 1, (int)std::floor((o.mid[1] + ry - y0) / 32)); for (int v = v0; v <= v1; ++v) for (int u = u0; u <= u1; ++u) if (At(x0 + u * 32 + 16, y0 + v * 32 + 16, column)) f(v * side + u); }
};

struct Links   // step 1's finished picture: never changed once it is made
{
    enum : unsigned char { kHere = 1, kPiece = 2, kGround = 4, kFlat = 8, kHeld = 16, kStill = 32, kWith = 64, kRooted = 128 };   // kPiece: big enough to hold others from the side; kGround: stands on the landscape; kFlat: a floor or a roof; kHeld: something holds it; kStill: may never go; kWith: goes with another by hand; kRooted: through ties it hangs together with the ground
    struct Ball { V3 mid; float r; }; struct Span { float low, high; };
    std::vector<int> live;                        // the things there are, each by the lowest of its numbers: numbers with the same reference are one thing (a placed object drawn by several meshes)
    struct Same { int number, thing; }; std::vector<Same> same;   // the other numbers
    std::vector<CutObj> obj; std::vector<Shape> shape; std::vector<const CutForm*> fine; /* the triangles, also where shape asks the cells alone (large): for the last word, whether it really hides him */ std::vector<Ball> ball; std::vector<Span> span; std::vector<unsigned char> is; std::vector<unsigned> born, cast;   // by object number; born: another one each time the number is given to something; cast: another one each time its shape is another as well (it comes later than the thing): what is worked out from the shape goes by that
    std::vector<int> first, holds, near1, nears;   // holds[first[i]..first[i + 1]]: what i holds; nears: the pieces that the piece i touches
    std::vector<std::pair<int, int>> twins;        // two big things in one place (a heap and the slabs on it): both go or none
    std::vector<int> first2, beside;               // of a column, a trim, a door: the pieces it is let into; it goes when all of them do
    std::vector<int> other, tied;                  // a wire, a pipe: what holds its second end (0: nothing special); it goes when either end is loose. tied: what holds its first end then
    std::vector<int> kin1, kin;                    // of a part of a scaffold: the parts it touches, small ones too (a foot, a plank); of a door: what it is hung in, the gate or the walls beside it
    std::vector<int> of1, of;                      // of a small part of a building, or of a collection (one reference with many parts): the bigger parts of it that it touches
    std::vector<int> firstF, frames, frameOf;      // the scaffolds: frames[firstF[k]..firstF[k + 1]] are the parts of number k; frameOf: by object number, -1: none
    std::vector<int> load1, load, post1, posts;    // of a column: the pieces on its top; it goes when all of them do (not when only the roof over his room does). posts: the other way round
    std::vector<int> kid1, kids, by1, bys, let1, let, end1, ends; std::vector<int> from1, from; /* from: what is tied to i and so may keep it (ties, backwards) */   // the same the other way round, for a quick answer when something goes: kids: what stands on i by the shortest way to the ground; bys: all that hold i; let: what is let into i; ends: the wires whose second end is on i
    std::vector<unsigned char> soft;               // by contact in ties: 1: it touches only, and there are others that carry it. When one of those goes this one does not keep it
    std::vector<int> tie1, ties;                   // every contact by which one thing may keep another from hanging in the air: ties[tie1[i]..tie1[i + 1]]: what i may keep
    std::vector<int> riders, ride1, ride;          // the loose things (kRides), the lowest first, and what each lies on where it is now: ride[ride1[k]..ride1[k + 1]] for riders[k]; 0: the ground; none: nothing was found under it
    std::vector<int> house;                        // which building a piece belongs to (the number of one of its pieces; 0: none)
    std::vector<float> soil, top;                  // by object number: the landscape's height under it; its own top, from its shape (a slab that leans has a box that reaches far higher)
    std::unordered_map<uint64_t, std::shared_ptr<const Tile>> tiles;   // by place (Linker::Key)
    std::vector<float> bx, by, bz, br;             // the balls once more, in the order of live, filled up to a multiple of four
    int n = 0; unsigned number = 0; double ms = 0; std::vector<unsigned> life;   // life: by number, the count its giver keeps of how often it was given (cutobj.inl); 0: not said
    bool Is(int i, const unsigned* now = nullptr) const { return i < n && is[i] & kHere && (!now || life[i] == now[i]); }   // there is something with this number, and (now: the giver's counts as they are) it is still the same one
    size_t Bytes() const { return soft.capacity() + (riders.capacity() + ride.capacity() + ride1.capacity()) * 4 + (life.capacity() + cast.capacity()) * 4 + live.capacity() * 4 + bx.capacity() * 16 + soil.capacity() * 8 + tiles.size() * (sizeof(Tile) + 64) + same.capacity() * sizeof(Same) + obj.capacity() * sizeof(CutObj) + shape.capacity() * sizeof(Shape) + ball.capacity() * sizeof(Ball) + span.capacity() * sizeof(Span) + is.capacity() + (tie1.capacity() + ties.capacity() + load1.capacity() + load.capacity() + post1.capacity() + posts.capacity() + kid1.capacity() + kids.capacity() + by1.capacity() + bys.capacity() + let1.capacity() + let.capacity() + end1.capacity() + ends.capacity() + born.capacity() + first.capacity() + holds.capacity() + near1.capacity() + nears.capacity() + (other.capacity() + tied.capacity()) + house.capacity() + first2.capacity() + beside.capacity() + kin1.capacity() + kin.capacity() + of1.capacity() + of.capacity() + firstF.capacity() + frames.capacity() + frameOf.capacity()) * 4; }
};
// EVERYTHING that is kept by number from one moment to the next is forgotten when the number goes and when it is something else: whoever keeps something has ONE function Fresh(i) that sets all it keeps of number i back to
// what it is at the start, and calls it by See, for each new picture. Who adds something kept by number adds it there. (tall: debris that ended in the air at the height of a wall in Bunker Hill, whose number it had got.
// The walk in objpieces_test.cpp ends at a hundred places like a fresh start does; it fails when something is forgotten to be forgotten)
struct Lives
{
    std::vector<unsigned> born;   // 0: nothing is there
    template<class F> void See(const Links& l, const F& fresh, const unsigned* now = nullptr) { if ((int)born.size() < l.n) born.resize(l.n, 0); for (int i = 1; i < (int)born.size(); ++i) { const unsigned b = l.Is(i, now) ? l.born[i] : 0; if (born[i] != b) { born[i] = b; fresh(i); } } }
    void Gone(int i) { if (i < (int)born.size()) born[i] = 0; }   // it has gone already, before any picture says so
    bool Is(int i, unsigned b) const { return i < (int)born.size() && b && born[i] == b; }
};
inline float Reach(const CutObj& o, V3 d) { float r = 0; for (int k = 0; k < 3; ++k) r += o.half[k] * std::fabs(Dot(Of(o.axis[k]), d)); return r; }   // half its size along d

// Step 1's outcome for one cell, as it can be kept in a file: no pointers, things by name. A block is Head, then `cells` Beside, `things` Thing, `foreign` names (things of neighbours that the edges speak of), `edges` Edge.
// It is only used when the cell and all its neighbours that are loaded hold bit for bit what they held when it was made (key); otherwise the cell is worked out anew.
struct Block
{
    struct Head { char magic[4]; unsigned version, cell, cells, things, foreign, edges, pad; uint64_t key; };
    struct Beside { uint64_t key; unsigned cell, pad; };
    struct Thing { uint64_t name; unsigned short house, holder; unsigned char is; signed char storey; unsigned short pad; };   // the tree: building (the place of its first piece in this list), storey (256 units each), piece, what hangs on it (holder: 0xffff none, 0x8000 + n: the foreign name n)
    struct Edge { unsigned short by, what, score; signed char at; unsigned char kind; };   // by, what: places in the list of things, or 0x8000 + place in the foreign names. kind: 1 let in beside, 2 two parts of a scaffold, 4 two things in one place, 8 a column and what lies on it, 16 a door and what it is hung in
    enum { kVersion = 2 }; std::vector<unsigned char> data;
};
struct Fix { unsigned ref, part; enum Kind : unsigned { kBelongs, kNeverCut, kGoesWith } kind; unsigned other, otherPart; };   // a correction by hand: ref belongs to the building of other; is never cut; goes when other goes, and only then hangs in the air

struct Linker
{
    std::vector<std::pair<int, int>> carries;         // a column, and a piece that lies on its top
    std::vector<std::pair<int, int>> hung;            // a door, and what it is hung in
    std::vector<std::pair<int, int>> framed, twins;   // parts of scaffolds that touch each other; two big things in one place, that go together
    struct Touch { int by, what; float score, at; bool beside, arm = false; };   // score > 0: `by` may hold the small thing `what`, touching it at `at` (-1..1 along its longest side). score 0: two pieces; at: 1 `by` is under `what`, -1 the other way round, 0 side by side. arm: they do not touch, it is only the nearest that could hold it
    Links all; std::vector<Touch> touch; std::unordered_map<uint64_t, std::vector<int>> grid; std::unordered_map<uint64_t, float> low; std::unordered_map<uint64_t, Land> land; struct Cell_ { std::vector<int> things; std::vector<Links::Same> same; uint64_t key = 0; }; std::unordered_map<unsigned, Cell_> cells; unsigned births = 0; double ms = 0;
    std::vector<uint64_t> name; std::vector<unsigned> cellOf; std::unordered_map<uint64_t, int> byName; std::vector<Fix> fixes; bool fromFile = false;   // fromFile: the last Add found its connections in the block. name: reference and part, or for a thing without a reference a number made of its place

    static inline float large = 512;   // half as long as this along one side, and lines, contacts and heights ask the triangles of a thing; what is smaller goes by its cells, none of which is wider than 128. 0: everything asks them
    static uint64_t Key(int x, int y) { return (uint64_t)(unsigned)x << 32 | (unsigned)y; }
    static int Cell(float v, float size) { return (int)std::floor(v / size); }
    template <class F> void Columns(int i, float more, const F& f) { const CutObj& o = all.obj[i]; const float x = Reach(o, { 1, 0, 0 }) + more, y = Reach(o, { 0, 1, 0 }) + more; for (int v = Cell(o.mid[1] - y, 256); v <= Cell(o.mid[1] + y, 256); ++v) for (int u = Cell(o.mid[0] - x, 256); u <= Cell(o.mid[0] + x, 256); ++u) f(u, v); }
    float GroundAt(float x, float y) const
    {
        const int cx = Cell(x, 4096), cy = Cell(y, 4096); const auto l = land.find(Key(cx, cy)); if (l == land.end()) { const auto b = low.find(Key(Cell(x, 512), Cell(y, 512))); return b == low.end() ? kNone : b->second + 40; }
        const float u = (x - cx * 4096.f) / 128, v = (y - cy * 4096.f) / 128; const int i = std::min(31, (int)u), j = std::min(31, (int)v); const float a = u - i, b = v - j; const auto& h = l->second.h; return (h[j][i] * (1 - a) + h[j][i + 1] * a) * (1 - b) + (h[j + 1][i] * (1 - a) + h[j + 1][i + 1] * a) * b;
    }
    static bool Apart(const CutObj& a, const CutObj& b, float gap)
    {
        const V3 d = Of(b.mid) - Of(a.mid);
        for (int k = 0; k < 3; ++k) { V3 x = Of(a.axis[k]); if (std::fabs(Dot(d, x)) > a.half[k] + Reach(b, x) + gap) return true; x = Of(b.axis[k]); if (std::fabs(Dot(d, x)) > b.half[k] + Reach(a, x) + gap) return true; }
        return false;
    }
    // Is there a triangle of o in a box with this middle and these half edges, turned like `as`, and `gap` round it
    static bool Has(const CutObj& o, const CutForm& f, const CutObj& as, V3 mid, V3 half, float gap)
    {
        const V3 w = mid - Of(o.mid); float lo[3], hi[3]; for (int q = 0; q < 3; ++q) { const V3 x = Of(o.axis[q]); const float r = half.x * std::fabs(Dot(Of(as.axis[0]), x)) + half.y * std::fabs(Dot(Of(as.axis[1]), x)) + half.z * std::fabs(Dot(Of(as.axis[2]), x)) + gap, m = Dot(w, x), to = CutForm::kOne / o.half[q]; lo[q] = (m - r) * to; hi[q] = (m + r) * to; } return f.In(lo, hi);
    }
    // The same for the triangles themselves: a cell of the smaller one is halved until its parts are kFine wide, and one counts that holds something of the smaller one with something of the bigger one in it or within the gap
    static constexpr float kFine = 12, kPatch = 32;   // half as wide; from kPatch down the first such place is enough
    static bool Closer(const CutObj& a, const CutForm& fa, const CutObj& b, const CutForm& fb, V3 mid, V3 half, float gap, V3& sum, int& n)
    {
        if (!Has(a, fa, b, mid, half, gap) || !Has(b, fb, b, mid, half, 0)) return false; const float most = std::max({ half.x, half.y, half.z }); if (most <= kFine) { sum = sum + mid; ++n; return true; }
        const int k = half.x == most ? 0 : half.y == most ? 1 : 2; (k == 0 ? half.x : k == 1 ? half.y : half.z) = most / 2; const V3 d = Of(b.axis[k]) * (most / 2); const bool one = Closer(a, fa, b, fb, mid - d, half, gap, sum, n); if (one && most <= kPatch) return true; return Closer(a, fa, b, fb, mid + d, half, gap, sum, n) || one;
    }
    // Where two things really meet: the filled cells of the smaller one that lie in or beside filled cells of the bigger one
    struct Meet { float share = 0; V3 mid = { 0, 0, 0 }; }; Meet MeetOf(int big, int small, float gap) const
    {
        const CutObj& a = all.obj[big], &b = all.obj[small]; const Shape& s = all.shape[big], &t = all.shape[small]; int cells_ = 0; for (uint64_t w : t.bit) for (; w; w &= w - 1) ++cells_; const int stride = 1 + cells_ / 96; int seen = 0, hit = 0, k = 0; V3 sum = { 0, 0, 0 }; float f[3], g[3]; for (int q = 0; q < 3; ++q) { f[q] = 4 / a.half[q]; g[q] = gap + Reach(b, Of(a.axis[q])) / 8; }
        const V3 o = Of(b.mid) - Of(a.mid), ex = Of(b.axis[0]) * (b.half[0] / 4), ey = Of(b.axis[1]) * (b.half[1] / 4), ez = Of(b.axis[2]) * (b.half[2] / 4);
        const V3 he = { b.half[0] / 8, b.half[1] / 8, b.half[2] / 8 }; int spots = 0;   // (the triangles of the bigger one are asked with the cells of the smaller one, when only the bigger one asks its own)
        for (int z = 0; z < 8; ++z) for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) if (t.At(x, y, z) && k++ % stride == 0) {
            const V3 p = o + ex * (x - 3.5f) + ey * (y - 3.5f) + ez * (z - 3.5f); int lo[3], hi[3]; bool in = true; ++seen; for (int q = 0; q < 3 && in; ++q) { const float v = Dot(p, Of(a.axis[q])) + a.half[q]; lo[q] = (int)std::floor((v - g[q]) * f[q]); hi[q] = (int)std::floor((v + g[q]) * f[q]); in = lo[q] < 8 && hi[q] >= 0; lo[q] = std::max(lo[q], 0); hi[q] = std::min(hi[q], 7); }
            if (!in) continue; in = false; const uint64_t row = ((2ull << (hi[0] - lo[0])) - 1) << lo[0]; for (int w = lo[2]; w <= hi[2] && !in; ++w) for (int v = lo[1]; v <= hi[1] && !in; ++v) in = (s.bit[w] >> (v * 8) & row) != 0; if (in && s.form && t.form) in = Closer(a, *s.form, b, *t.form, p + Of(a.mid), he, gap, sum, spots); else if (in && s.form && !Has(a, *s.form, b, p + Of(a.mid), he, gap)) in = false; else if (in) { ++spots; sum = sum + p + Of(a.mid); } if (in) ++hit; }
        Meet m; if (hit) { m.share = (float)hit / seen; m.mid = sum * (1.f / spots); } return m;
    }
    // Do they meet where both are still there: ends(which of the two, x, y) is the height up to which it is
    template<class F> static bool CloserBelow(const CutObj& a, const CutForm& fa, const CutObj& b, const CutForm& fb, V3 mid, V3 half, float gap, const F& ends)
    {
        if (!Has(a, fa, b, mid, half, gap) || !Has(b, fb, b, mid, half, 0)) return false; const float most = std::max({ half.x, half.y, half.z }); if (most <= kFine) return mid.z <= ends(0, mid.x, mid.y) && mid.z <= ends(1, mid.x, mid.y);
        const int k = half.x == most ? 0 : half.y == most ? 1 : 2; (k == 0 ? half.x : k == 1 ? half.y : half.z) = most / 2; const V3 d = Of(b.axis[k]) * (most / 2); return CloserBelow(a, fa, b, fb, mid - d, half, gap, ends) || CloserBelow(a, fa, b, fb, mid + d, half, gap, ends);
    }
    template<class F> static bool MeetsBelow(const CutObj& a, const Shape& s, const CutObj& b, const Shape& t, float gap, const F& ends)
    {
        float f[3], g[3]; for (int q = 0; q < 3; ++q) { f[q] = 4 / a.half[q]; g[q] = gap + Reach(b, Of(a.axis[q])) / 8; } const float up = Reach(a, { 0, 0, 1 }), tall = Reach(b, { 0, 0, 1 }) / 8, low = a.mid[2] - up, high = a.mid[2] + up; const V3 o = Of(b.mid) - Of(a.mid), ex = Of(b.axis[0]) * (b.half[0] / 4), ey = Of(b.axis[1]) * (b.half[1] / 4), ez = Of(b.axis[2]) * (b.half[2] / 4); const bool fine = s.form && t.form; const V3 he = { b.half[0] / 8, b.half[1] / 8, b.half[2] / 8 };
        for (int z = 0; z < 8; ++z) for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) if (t.At(x, y, z)) {
            const V3 p = o + ex * (x - 3.5f) + ey * (y - 3.5f) + ez * (z - 3.5f), w = p + Of(a.mid); if (!fine) { const float at = (std::clamp(w.z - tall, low, high) + std::clamp(w.z + tall, low, high)) / 2; if (at > ends(0, w.x, w.y) || at > ends(1, w.x, w.y)) continue; }
            int lo[3], hi[3]; bool in = true; for (int q = 0; q < 3 && in; ++q) { const float v = Dot(p, Of(a.axis[q])) + a.half[q]; lo[q] = (int)std::floor((v - g[q]) * f[q]); hi[q] = (int)std::floor((v + g[q]) * f[q]); in = lo[q] < 8 && hi[q] >= 0; lo[q] = std::max(lo[q], 0); hi[q] = std::min(hi[q], 7); }
            if (!in) continue; in = false; const uint64_t row = ((2ull << (hi[0] - lo[0])) - 1) << lo[0]; for (int k = lo[2]; k <= hi[2] && !in; ++k) for (int v = lo[1]; v <= hi[1] && !in; ++v) in = (s.bit[k] >> (v * 8) & row) != 0; if (in && (fine ? CloserBelow(a, *s.form, b, *t.form, w, he, gap, ends) : !s.form || Has(a, *s.form, b, w, he, gap))) return true; }
        return false;
    }
    // ... and what part of the places at which b touches a is still there (b: the smaller one)
    template<class F> static float Kept(const CutObj& a, const Shape& s, const CutObj& b, const Shape& t, float gap, const F& ends)
    {
        int all_ = 0, left = 0; const auto any = [](int, float, float) { return kNone; };
        for (int z = 0; z < 8; ++z) for (int c = 0; c < 64; ++c) if (t.bit[z] >> c & 1) { Shape one = t; memset(one.bit, 0, sizeof one.bit); one.bit[z] = 1ull << c; if (!MeetsBelow(a, s, b, one, gap, any)) continue; ++all_; left += MeetsBelow(a, s, b, one, gap, ends); }
        return all_ ? (float)left / all_ : 0;
    }
    // ... the filled cells of b, every so many, that meet a: f(which, its middle)
    template<class F> static void Spots(const CutObj& a, const Shape& s, const CutObj& b, const Shape& t, float gap, const F& f)
    {
        int cells_ = 0; for (uint64_t w : t.bit) for (; w; w &= w - 1) ++cells_; const int stride = 1 + cells_ / 128; int k = 0; const auto any = [](int, float, float) { return kNone; };
        for (int z = 0; z < 8; ++z) for (int c = 0; c < 64; ++c) if (t.bit[z] >> c & 1 && k++ % stride == 0) { const V3 at = Of(b.mid) + Of(b.axis[0]) * (b.half[0] / 4 * ((c & 7) - 3.5f)) + Of(b.axis[1]) * (b.half[1] / 4 * ((c >> 3) - 3.5f)) + Of(b.axis[2]) * (b.half[2] / 4 * (z - 3.5f)); const V3 p = at - Of(a.mid); bool in = true; for (int q = 0; q < 3 && in; ++q) in = std::fabs(Dot(p, Of(a.axis[q]))) <= a.half[q] + gap + Reach(b, Of(a.axis[q])) / 8; if (!in) continue; Shape one = t; memset(one.bit, 0, sizeof one.bit); one.bit[z] = 1ull << c; if (MeetsBelow(a, s, b, one, gap, any)) f(z * 64 + c, at); }
    }
    static int Longest(const CutObj& o) { return o.half[0] >= o.half[1] ? (o.half[0] >= o.half[2] ? 0 : 2) : (o.half[1] >= o.half[2] ? 1 : 2); }
    static bool Slender(const CutObj& o) { if (o.flags & kMoves) return true; const float up = Reach(o, { 0, 0, 1 }), wide = std::max(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })); return up > 50 && up > 3 * wide; }
    static bool Strip(const CutObj& o) { float h[3] = { o.half[0], o.half[1], o.half[2] }; std::sort(h, h + 3); return h[0] <= 40 && h[1] < 0.4f * h[2] && std::fabs(o.axis[Longest(o)][2]) < 0.3f; }   // a cornice, a parapet: long, narrow and lying; it holds no floor, and the next one holds it only when nothing else does
    static bool Post(const CutObj& o) { return !(o.flags & (kMoves | kFrame)) && Slender(o) && Reach(o, { 0, 0, 1 }) > 80; }
    void Carry(int post, int piece, const V3& at) { const Links::Span& p = all.span[post]; const float h = p.high - p.low; if (Post(all.obj[post]) && at.z > p.low + 0.85f * h && all.span[piece].low > p.low + 0.7f * h) carries.push_back({ post, piece }); }
    static bool Board(const CutObj& o) { float h[3] = { o.half[0], o.half[1], o.half[2] }; std::sort(h, h + 3); return h[1] < 56 && std::fabs(o.axis[Longest(o)][2]) > 0.8f; }   // set upright: a pilaster, a trim turned on its end. When it stands on another piece (not on the ground), it goes with the walls beside it as a column does   // a column, a trim, a pipe going up; and a door: goes with the walls it is let into, though it stands on the floor
    static bool Thin(const CutObj& o) { float h[3] = { o.half[0], o.half[1], o.half[2] }; std::sort(h, h + 3); return h[2] > 60 && h[1] < h[2] * 0.3f && std::fabs(o.axis[Longest(o)][2]) < 0.8f; }   // lies along something, or hangs between two
    static bool Line(const CutObj& o) { return o.flags & kNoTouch && Thin(o); }   // a string of lamps or flags between two hooks (CutHangs): any hook holds it, however small

    bool Leaf(int i) const { const CutObj& o = all.obj[i]; float h[3] = { o.half[0], o.half[1], o.half[2] }; std::sort(h, h + 3); return o.flags & kMoves && !(o.flags & kFrame) && h[0] < 0.3f * h[2] && all.span[i].high - all.span[i].low > 100; }   // a door, a gate, a leaf of one
    bool HungIn(int door, int in) const   // in: a bigger moving thing (the gate of a leaf), or a wall beside it, from its foot up
    {
        if (!Leaf(door)) return false; const auto& d = all.span[door], &w = all.span[in]; if (w.low > d.low + 48 || w.high < d.low + 0.6f * (d.high - d.low)) return false;
        return all.obj[in].flags & kMoves ? all.ball[in].r > 1.2f * all.ball[door].r && Leaf(in) : (all.is[in] & Links::kPiece) && !(all.is[in] & Links::kFlat) && !(all.obj[in].flags & (kFrame | kLand));
    }
    void Pair(int i, int j, float gap)
    {
        const unsigned char a = all.is[i], b = all.is[j]; const auto& p = all.span[i], &q = all.span[j]; if (p.low > q.high + gap || q.low > p.high + gap) return; const V3 d = all.ball[i].mid - all.ball[j].mid; const float r = all.ball[i].r + all.ball[j].r + gap; if (Dot(d, d) > r * r || Apart(all.obj[i], all.obj[j], gap)) return;
        if (all.obj[i].flags & all.obj[j].flags & kFrame && gap <= kTouch) framed.push_back({ i, j }); if (gap <= kTouch) { if (HungIn(i, j)) hung.push_back({ i, j }); if (HungIn(j, i)) hung.push_back({ j, i }); }
        if (all.ball[i].r < all.ball[j].r || (all.ball[i].r == all.ball[j].r && i > j)) std::swap(i, j);   // i: the bigger one
        if (a & b & Links::kPiece) { const Meet m = MeetOf(i, j, gap); if (m.share <= 0) return; Carry(i, j, m.mid); Carry(j, i, m.mid);
            const auto& big = all.span[i], &small = all.span[j]; const float tb = big.high - big.low, ts = small.high - small.low, ub = (m.mid.z - big.low) / tb, us = (m.mid.z - small.low) / ts; float at = 0; if (ub > 0.75f && us < 0.4f && small.low > big.low + 0.4f * tb) at = 1; else if (ub < 0.25f && us > 0.6f && big.low > small.low + 0.4f * ts) at = -1;
            bool in = false; if (all.ball[i].r > 1.5f * all.ball[j].r && small.high - small.low > 200) { const CutObj& a_ = all.obj[i], &b_ = all.obj[j]; in = std::min({ b_.half[0], b_.half[1], b_.half[2] }) < 24; for (int k = 0; k < 3 && in; ++k) { const V3 x = Of(a_.axis[k]); in = std::fabs(Dot(Of(b_.mid) - Of(a_.mid), x)) + 0.6f * Reach(b_, x) < a_.half[k] + 8 || std::fabs(x.z) > 0.7f; } }   // a gate let into a gatehouse
            touch.push_back({ i, j, 0, at, in });
            if (!in) { const CutObj& a_ = all.obj[i], &b_ = all.obj[j]; bool same = std::min(all.ball[i].r, all.ball[j].r) > 200 && all.ball[i].r < 1.5f * all.ball[j].r && !((all.is[i] | all.is[j]) & Links::kFlat); for (int k = 0; k < 3 && same; ++k) same = std::fabs(Dot(Of(b_.mid) - Of(a_.mid), Of(a_.axis[k]))) < 0.3f * a_.half[k] + 8 && Reach(b_, Of(a_.axis[k])) > 0.5f * a_.half[k]; if (same) twins.push_back({ i, j }); }   // a heap and the slabs on it: two things in one place
            return; }
        for (int k = 0; k < 2; ++k, std::swap(i, j)) {   // may i hold the small thing j?
            if (all.is[j] & Links::kPiece) continue; const auto& up = all.span[i], &on = all.span[j]; if (!Line(all.obj[j]) && !(all.is[i] & Links::kPiece) && all.ball[i].r < all.ball[j].r * 0.7f && up.high > on.low + 12) { touch.push_back({ i, j, 0.001f, 0, false }); continue; }   // a book does not hold the shelf (unless nothing else does)
            const Meet m = MeetOf(i, j, gap); if (m.share <= 0) continue; if (Line(all.obj[i])) { const CutObj& w = all.obj[i]; const int l = Longest(w); if (std::fabs(Dot(m.mid - Of(w.mid), Of(w.axis[l]))) > 0.75f * w.half[l]) continue; }   /* the hook at its end holds the wire, not the other way round */ if (all.is[i] & Links::kPiece && gap <= kTouch) Carry(j, i, m.mid); const CutObj& o = all.obj[j]; const float height = on.high - on.low, u = (m.mid.z - on.low) / height; const bool under = m.mid.z - on.low < std::max(gap + 4, 0.2f * height) || (u < 0.35f && all.ball[i].mid.z < on.low);
            float s = m.share + (under ? 1.f : 0.f) + (all.is[i] & Links::kPiece ? 0.35f : 0.f); if (!(all.is[i] & Links::kPiece) && !under && all.ball[i].r < all.ball[j].r) s *= 0.5f; if (gap > kTouch) s *= 0.05f; const int l = Longest(o); s = std::max(1.f, std::floor(s * 20000 + 0.5f)) / 20000; touch.push_back({ i, j, s, std::clamp(std::floor(Dot(m.mid - Of(o.mid), Of(o.axis[l])) / o.half[l] * 100 + 0.5f), -120.f, 120.f) / 100, all.is[i] & Links::kPiece && u > 0.15f && u < 0.85f && gap <= kTouch && (Slender(o) || (Board(o) && !(all.is[j] & Links::kGround))) }); }
    }
    // ... and their triangles in that box: once for each model, whatever its place, turn and size
    static const CutForm* Together(const std::vector<int>& k, const CutObj* obj, const Shape* shape, const CutObj& o)
    {
        if (!shape) return nullptr; struct One { uint64_t name; float at[3], turn[3][3]; }; std::vector<One> v; v.reserve(k.size());
        for (int i : k) { if (!shape[i].form) return nullptr; One e; e.name = shape[i].form->name; const V3 d = Of(obj[i].mid) - Of(o.mid); for (int q = 0; q < 3; ++q) { e.at[q] = Dot(d, Of(o.axis[q])) / o.half[q]; for (int c = 0; c < 3; ++c) e.turn[q][c] = Dot(Of(obj[i].axis[c]), Of(o.axis[q])) * obj[i].half[c] / o.half[q]; } v.push_back(e); }
        std::vector<uint64_t> part; for (const One& e : v) { int w[12]; for (int q = 0; q < 3; ++q) { w[q] = (int)std::lround(e.at[q] * 500); for (int c = 0; c < 3; ++c) w[3 + q * 3 + c] = (int)std::lround(e.turn[q][c] * 500); } part.push_back(CutForm::Mix(e.name, w, sizeof w)); } std::sort(part.begin(), part.end());
        const uint64_t key = CutForm::Mix(0x70637, part.data(), part.size() * 8); if (const CutForm* const f = CutForms::All().Find(key)) return f;
        auto f = std::make_unique<CutForm>(); for (int q = 0; q < 3; ++q) f->half[q] = o.half[q]; std::vector<unsigned char> leaf; bool told = true; for (size_t i = 0; i < v.size(); ++i) { float at[3]; for (int q = 0; q < 3; ++q) at[q] = v[i].at[q] * CutForm::kOne; const CutForm& e = *shape[k[i]].form; e.Into(f->tri, at, v[i].turn); told = told && e.told; for (int t = 0; t < (int)e.tri.size(); ++t) leaf.push_back(e.Soft(t)); } return CutForms::All().Keep(key, CutForm::Finish(std::move(f), told ? &leaf : nullptr));   // (crown and trunk of a tree are drawn by two meshes)
    }
    // Several numbers of one reference: one box round them all, turned like the biggest of them, and in it the cells that they fill
    static void Join(const std::vector<int>& k, const CutObj* obj, const Shape* shape, CutObj& o, Shape& s)
    {
        int big = k[0]; const auto size = [&](int i) { return obj[i].half[0] * obj[i].half[1] * obj[i].half[2]; }; for (int i : k) if (size(i) > size(big)) big = i; o = obj[big]; float lo[3], hi[3]; for (int a = 0; a < 3; ++a) { lo[a] = kNone; hi[a] = -kNone; for (int i : k) { const float m = Dot(Of(obj[i].mid) - Of(obj[big].mid), Of(o.axis[a])), r = Reach(obj[i], Of(o.axis[a])); lo[a] = std::min(lo[a], m - r); hi[a] = std::max(hi[a], m + r); } }
        V3 m = Of(o.mid); for (int a = 0; a < 3; ++a) { m = m + Of(o.axis[a]) * ((lo[a] + hi[a]) / 2); o.half[a] = std::max(1.5f, (hi[a] - lo[a]) / 2); } o.mid[0] = m.x; o.mid[1] = m.y; o.mid[2] = m.z; for (int i : k) o.flags |= obj[i].flags & (kNever | kMoves); if (const CutForm* const f = Together(k, obj, shape, o)) { s = Shape::Of(f); return; } s = Shape(); memset(s.bit, 0, sizeof s.bit);
        for (int i : k) { const CutObj& e = obj[i]; const Shape t = shape ? shape[i] : Shape::Full(); for (int z = 0; z < 8; ++z) for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) if (t.At(x, y, z)) { const V3 q = Of(e.mid) + Of(e.axis[0]) * ((x - 3.5f) / 4 * e.half[0]) + Of(e.axis[1]) * ((y - 3.5f) / 4 * e.half[1]) + Of(e.axis[2]) * ((z - 3.5f) / 4 * e.half[2]) - m; int c[3]; for (int a = 0; a < 3; ++a) c[a] = std::clamp((int)std::floor((Dot(q, Of(o.axis[a])) + o.half[a]) * 4 / o.half[a]), 0, 7); s.bit[c[2]] |= 1ull << (c[1] * 8 + c[0]); } }
    }
    // A cell's objects have arrived, or arrive again with more known about them. num: their numbers; shape may be null, or hold one for each (a full one: only the box is known); ground: the landscape under it, or null;
    // part: which part of its reference each belongs to (a static collection is one reference with many parts, each a thing of its own), or null: then the numbers of a reference with several bases count as one part when they have the base in common and their boxes run into each other
    void Add(unsigned cell, const int* num, const CutObj* obj, const Shape* shape, int count, const Land* ground, const unsigned* part = nullptr, const Block* saved = nullptr, const unsigned* life = nullptr)   // life: how often each number has been given, see Links::life
    {
        const auto again = [&](int k) { const int e = num[k]; if (!life || all.life[e] == life[k]) return false; all.life[e] = life[k]; return true; };
        Drop(cell); for (int k = 0; k < count; ++k) if (const int i = num[k]; i > 0 && i < all.n && all.is[i] & Links::kHere) { const unsigned other = cellOf[i]; if (other != cell && cells.count(other)) Leave(other, num, count); }   // (a number given again before its old area said so)
        ++births; Cell_& here = cells[cell]; std::vector<int>& mine = here.things; if (ground) { land[Key(ground->x, ground->y)] = *ground; stale.push_back(Key(ground->x, ground->y)); } int most = all.n; for (int k = 0; k < count; ++k) if (num[k] < kMost) most = std::max(most, num[k] + 1); if (most > all.n) { all.n = most; all.obj.resize(most); all.shape.resize(most, Shape::Full()); all.fine.resize(most, nullptr); all.ball.resize(most); all.span.resize(most); all.is.resize(most, 0); all.born.resize(most, 0); all.cast.resize(most, 0); all.life.resize(most, 0); name.resize(most, 0); cellOf.resize(most, 0); all.soil.resize(most, 0.f); all.top.resize(most, 0.f); guess.resize(most, 0); lone.resize(most, 0); pend.resize(most, 0); }
        std::unordered_map<unsigned, unsigned> bases; if (!part) for (int k = 0; k < count; ++k) if (obj[k].ref) { const auto e = bases.emplace(obj[k].ref, obj[k].base); if (!e.second && e.first->second != obj[k].base) e.first->second = ~0u; }   // ~0: a collection
        std::unordered_map<uint64_t, std::vector<int>> known; std::vector<std::vector<int>> things; for (int k = 0; k < count; ++k) { if (num[k] <= 0 || num[k] >= kMost || !(obj[k].half[0] + obj[k].half[1] + obj[k].half[2] > 0)) continue; int in = -1; if (obj[k].ref) { const bool mixed = !part && bases[obj[k].ref] == ~0u; auto& v = known[(uint64_t)obj[k].ref << 32 | (part ? part[k] : mixed ? obj[k].base : 0)]; for (int t : v) { if (mixed && std::none_of(things[t].begin(), things[t].end(), [&](int q) { return !Apart(obj[q], obj[k], -2); })) continue; if (in < 0) in = t; else { things[in].insert(things[in].end(), things[t].begin(), things[t].end()); things[t].clear(); } } if (in < 0) v.push_back((int)things.size()); } if (in < 0) things.push_back({ k }); else things[in].push_back(k); }
        things.erase(std::remove_if(things.begin(), things.end(), [](const std::vector<int>& t) { return t.empty(); }), things.end());
        for (const auto& t : things) {
            int i = num[t[0]]; for (int k : t) i = std::min(i, num[k]); CutObj o; Shape form; bool anew = false; if (t.size() > 1) { Join(t, obj, shape, o, form); for (int k : t) { const int e = num[k]; const bool new_ = again(k); all.is[e] = Links::kHere; cellOf[e] = cell; if (e == i) { anew = anew || new_; continue; } const uint64_t nm = Mix(((uint64_t)obj[k].ref << 32 | (part ? part[k] : 0u)) + 1, obj[k].mid, 60) | 1; if (new_ || name[e] != nm || !all.born[e]) all.born[e] = ++births; name[e] = nm; here.same.push_back({ e, i }); } } else { o = obj[t[0]]; form = shape ? shape[t[0]] : Shape::Full(); anew = again(t[0]); }
            if (!form.form && Round(o)) o.flags |= kNever; const CutForm* const fine = form.form; if ((std::max({ o.half[0], o.half[1], o.half[2] }) < large && !(o.flags & kLeaf && form.form && form.form->told)) || o.flags & kFrame) form.form = nullptr; for (float& h : o.half) h = std::max(h, 1.5f);   // (many of the game's walls are flat: no thickness at all)
            mine.push_back(i); cellOf[i] = cell; const uint64_t wasName = name[i]; const CutObj wasObj = all.obj[i]; const Shape wasForm = all.shape[i]; const bool sure = o.ref && (part || bases[o.ref] != ~0u); name[i] = o.ref ? (uint64_t)o.ref << 32 | (sure ? (part ? part[t[0]] : 0u) : (unsigned)Mix(7, o.mid, 12) | 0x80000000u) : Mix(o.base + ((uint64_t)cell << 32), o.mid, 60) | 1ull << 63; while (!byName.emplace(name[i], i).second) ++name[i]; all.obj[i] = o; all.shape[i] = form; all.fine[i] = fine; if (anew || wasName != name[i] || !all.born[i] || memcmp(&wasObj, &o, 60)) all.born[i] = all.cast[i] = ++births; else if (memcmp(&wasForm, &form, sizeof form)) all.cast[i] = ++births;   // (a cell that comes again, with one thing more in it: the others go on as they were)
            const float up = Reach(o, { 0, 0, 1 }); all.ball[i] = { Of(o.mid), std::sqrt(o.half[0] * o.half[0] + o.half[1] * o.half[1] + o.half[2] * o.half[2]) }; all.span[i] = { o.mid[2] - up, o.mid[2] + up };
            all.is[i] = Kind(o);
            for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) { auto e = low.emplace(Key(Cell(o.mid[0], 512) + x, Cell(o.mid[1], 512) + y), all.span[i].low); e.first->second = std::min(e.first->second, all.span[i].low); } }
        for (int i : mine) Ground(i);
        if (ground) { std::vector<int> late; const uint64_t at = Key(ground->x, ground->y); for (const auto& c : cells) if (c.first != cell) for (int i : c.second.things) if (guess[i] && Key(Cell(all.ball[i].mid.x, 4096), Cell(all.ball[i].mid.y, 4096)) == at) late.push_back(i); std::sort(late.begin(), late.end()); Again(late); }
        here.key = KeyOf(mine); fromFile = saved && Load(cell, here, *saved); if (!fromFile) Tie(mine);
    }
    // What a thing is by its box alone
    static unsigned char Kind(const CutObj& o)
    {
        const float up = Reach(o, { 0, 0, 1 }), wide = std::min(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })); float h[3] = { o.half[0], o.half[1], o.half[2] }; std::sort(h, h + 3); unsigned char is = Links::kHere;
        if (up <= 56 && wide >= 48 && up < wide * 0.6f) is |= Links::kFlat; if (o.flags & kNever) is |= Links::kStill; else if (h[2] >= 90 && h[1] >= 56 && !(o.flags & (kNoTouch | kMoves))) is |= Links::kPiece; return is;
    }
    std::vector<unsigned char> guess, lone, pend;   // by number: the ground under it is not known yet, only guessed; nothing touches it that could hold it; it is to be looked at for that
    // The ground under it, and what it is by that
    void Ground(int i)
    {
        const V3 m = all.ball[i].mid; guess[i] = !land.count(Key(Cell(m.x, 4096), Cell(m.y, 4096))); const float g = GroundAt(m.x, m.y); all.soil[i] = g; all.top[i] = Top(i); if (Building(i)) Stale(i); if (all.span[i].low <= g + 20 && !(all.obj[i].flags & kHangs)) all.is[i] |= Links::kGround;
        if (all.obj[i].flags & kLand && all.is[i] & Links::kFlat && all.span[i].high <= g + 60) all.is[i] = Links::kHere | Links::kFlat | Links::kGround | Links::kStill;   // the pavement; the same slabs in a garden on a roof are not
    }
    // The landscape under these has come after them (a building can reach over the edge of its area): all that rested on the guess is worked out again
    void Again(const std::vector<int>& v)
    {
        if (v.empty()) return; std::vector<unsigned char> out(all.n, 0); for (int i : v) { out[i] = 1; Off(i); } Part(out); for (int i : v) { all.is[i] = Kind(all.obj[i]); Ground(i); all.cast[i] = ++births; } Tie(v); regrounded += (int)v.size();
    }
    int regrounded = 0;
    void Tie(const std::vector<int>& mine)   // what each of these touches
    {
        for (int i : mine) if (!(all.obj[i].flags & kNever)) {   // against all that are there, itself just added last
            int cx = 0, cy = 0; Columns(i, kTouch, [&](int x, int y) { std::vector<int>& c = grid[Key(x, y)]; for (int j : c) { const CutObj& o = all.obj[j]; cx = std::max(Cell(o.mid[0] - Reach(o, { 1, 0, 0 }) - kTouch, 256), Cell(all.obj[i].mid[0] - Reach(all.obj[i], { 1, 0, 0 }) - kTouch, 256)); cy = std::max(Cell(o.mid[1] - Reach(o, { 0, 1, 0 }) - kTouch, 256), Cell(all.obj[i].mid[1] - Reach(all.obj[i], { 0, 1, 0 }) - kTouch, 256)); if (cx == x && cy == y) Pair(i, j, kTouch); } c.push_back(i); }); }
        for (int i : mine) { pend[i] = 1; if (!(all.obj[i].flags & kNever)) Columns(i, kArm, [&](int x, int y) { const auto c = grid.find(Key(x, y)); if (c != grid.end()) for (int j : c->second) if (lone[j]) pend[j] = 1; }); }
    }
    // What nothing touches that could hold it: the nearest within an arm's length, or what is right over it. Asked again when something near it comes or goes, so the order in which the areas come does not matter
    void Arms()
    {
        if (std::none_of(pend.begin(), pend.end(), [](unsigned char v) { return v != 0; })) return; std::vector<unsigned char> found(all.n, 0); for (const Touch& t : touch) if (t.score > 0 && !t.arm) found[t.what] = 1; touch.erase(std::remove_if(touch.begin(), touch.end(), [&](const Touch& t) { return t.arm && (pend[t.what] || found[t.what]); }), touch.end());
        for (int i = 1; i < all.n; ++i) { if (!pend[i]) continue; pend[i] = lone[i] = 0; if (!(all.is[i] & Links::kHere) || all.is[i] & (Links::kStill | Links::kPiece | Links::kGround) || found[i]) continue; lone[i] = 1;
            std::vector<int> near_; Columns(i, kArm, [&](int x, int y) { const auto c = grid.find(Key(x, y)); if (c != grid.end()) near_.insert(near_.end(), c->second.begin(), c->second.end()); }); std::sort(near_.begin(), near_.end()); near_.erase(std::unique(near_.begin(), near_.end()), near_.end()); const size_t was = touch.size(); for (int j : near_) if (j != i) Pair(i, j, kArm); touch.erase(std::remove_if(touch.begin() + was, touch.end(), [&](const Touch& t) { return t.what != i || t.score <= 0; }), touch.end()); for (size_t k = was; k < touch.size(); ++k) touch[k].arm = true;
            if (touch.size() > was) continue; int over = 0; float least = 700; const auto& b = all.ball[i]; for (int j : near_) if (all.is[j] & (Links::kPiece | Links::kFlat)) { const CutObj& o = all.obj[j]; const float gap = all.span[j].low - all.span[i].high; if (gap > -20 && gap < least && std::fabs(b.mid.x - o.mid[0]) < Reach(o, { 1, 0, 0 }) && std::fabs(b.mid.y - o.mid[1]) < Reach(o, { 0, 1, 0 })) { least = gap; over = j; } } if (over) touch.push_back({ over, i, 0.01f, 0, false, true }); }
    }
    // These numbers are something in another area now: what this one had under them has gone
    void Leave(unsigned cell, const int* num, int count)
    {
        Cell_& c = cells[cell]; Cell_ stay, go; std::unordered_set<int> n(num, num + count); for (const auto& e : c.same) if (n.count(e.number)) n.insert(e.thing); for (int i : c.things) (n.count(i) ? go : stay).things.push_back(i); for (const auto& e : c.same) (n.count(e.thing) ? go : stay).same.push_back(e);
        c = std::move(go); Drop(cell); if (!stay.things.empty()) { stay.key = KeyOf(stay.things); cells[cell] = std::move(stay); }
    }
    void Drop(unsigned cell)
    {
        const auto c = cells.find(cell); if (c == cells.end()) return; std::vector<unsigned char> out(all.n, 0); for (const auto& e : c->second.same) all.is[e.number] = 0; for (int i : c->second.things) { out[i] = 1; Off(i); all.is[i] = 0; const auto b = byName.find(name[i]); if (b != byName.end() && b->second == i) byName.erase(b); }
        for (int i : c->second.things) if (Building(i)) Stale(i);
        Part(out); cells.erase(c);
    }
    void Off(int i) { if (!(all.obj[i].flags & kNever)) Columns(i, kTouch, [&](int x, int y) { const auto g = grid.find(Key(x, y)); if (g == grid.end()) return; auto& v = g->second; v.erase(std::remove(v.begin(), v.end(), i), v.end()); if (v.empty()) grid.erase(g); }); }   // out of the grid
    void Part(const std::vector<unsigned char>& out)   // these touch nothing any more
    {
        for (const Touch& t : touch) if (out[t.by] && !out[t.what] && t.score > 0) pend[t.what] = 1;
        touch.erase(std::remove_if(touch.begin(), touch.end(), [&](const Touch& t) { return out[t.by] || out[t.what]; }), touch.end()); carries.erase(std::remove_if(carries.begin(), carries.end(), [&](const std::pair<int, int>& t) { return out[t.first] || out[t.second]; }), carries.end()); framed.erase(std::remove_if(framed.begin(), framed.end(), [&](const std::pair<int, int>& t) { return out[t.first] || out[t.second]; }), framed.end()); hung.erase(std::remove_if(hung.begin(), hung.end(), [&](const std::pair<int, int>& t) { return out[t.first] || out[t.second]; }), hung.end()); twins.erase(std::remove_if(twins.begin(), twins.end(), [&](const std::pair<int, int>& t) { return out[t.first] || out[t.second]; }), twins.end());
    }
    static uint64_t Mix(uint64_t h, const void* p, size_t n) { const unsigned char* b = (const unsigned char*)p; for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001b3ull; h ^= h >> 29; return h * 0xbf58476d1ce4e5b9ull; }
    uint64_t KeyOf(const std::vector<int>& things) const   // whatever went in: names, places, turns, sizes (so scales), kinds. What is switched off is not in the list at all
    {
        std::vector<std::pair<uint64_t, int>> v; for (int i : things) v.push_back({ name[i], i }); std::sort(v.begin(), v.end()); uint64_t h = Block::kVersion; for (const auto& e : v) { const CutObj& o = all.obj[e.second]; const unsigned f = o.flags & ~kMerged; h = Mix(h, &e.first, 8); h = Mix(h, o.mid, 60); h = Mix(h, &f, 4); } return h;
    }
    std::vector<unsigned> Round(const std::vector<int>& things, unsigned self)   // the other cells with things so near that they may touch these
    {
        std::vector<unsigned> r; for (int i : things) if (!(all.obj[i].flags & kNever)) Columns(i, kTouch, [&](int x, int y) { const auto g = grid.find(Key(x, y)); if (g != grid.end()) for (int j : g->second) if (cellOf[j] != self && (r.empty() || r.back() != cellOf[j]) && std::find(r.begin(), r.end(), cellOf[j]) == r.end()) r.push_back(cellOf[j]); }); std::sort(r.begin(), r.end()); return r;
    }
    Block Save(unsigned cell, const Links& l)   // l: of this moment, from Make. Best when all its neighbours are there
    {
        Block b; const auto c = cells.find(cell); if (c == cells.end() || c->second.things.size() > 0x7fff) return b; std::vector<std::pair<uint64_t, int>> v; for (int i : c->second.things) v.push_back({ name[i], i }); std::sort(v.begin(), v.end()); for (size_t k = 1; k < v.size(); ++k) if (v[k].first == v[k - 1].first) return b;   // two of one name: not to be told apart
        std::vector<Block::Thing> things; std::vector<Block::Edge> edges; std::vector<uint64_t> foreign; std::unordered_map<int, unsigned short> at; for (size_t k = 0; k < v.size(); ++k) at[v[k].second] = (unsigned short)k; const auto to = [&](int i) { const auto e = at.find(i); if (e != at.end()) return e->second; const unsigned short n = (unsigned short)(0x8000 | foreign.size()); foreign.push_back(name[i]); at[i] = n; return n; };
        const auto ours = [&](int i, int j) { return cellOf[i] == cell || cellOf[j] == cell; }; std::unordered_map<int, int> by; std::unordered_map<int, float> best, low_; std::unordered_map<int, unsigned short> first;
        for (const Touch& t : touch) if (ours(t.by, t.what)) { edges.push_back({ to(t.by), to(t.what), (unsigned short)(t.score * 20000 + 0.5f), (signed char)std::floor(t.at * 100 + 0.5f), (unsigned char)(t.beside ? 1 : 0) }); if (t.score > best[t.what]) { best[t.what] = t.score; by[t.what] = t.by; } } for (const auto& t : framed) if (ours(t.first, t.second)) edges.push_back({ to(t.first), to(t.second), 0, 0, 2 }); for (const auto& t : twins) if (ours(t.first, t.second)) edges.push_back({ to(t.first), to(t.second), 0, 0, 4 }); for (const auto& t : carries) if (ours(t.first, t.second)) edges.push_back({ to(t.first), to(t.second), 0, 0, 8 }); for (const auto& t : hung) if (ours(t.first, t.second)) edges.push_back({ to(t.first), to(t.second), 0, 0, 16 });
        for (const auto& e : v) if (const int h = l.house[e.second]) { first.emplace(h, at[e.second]); auto q = low_.emplace(h, all.span[e.second].low); q.first->second = std::min(q.first->second, all.span[e.second].low); }
        for (const auto& e : v) { const int i = e.second, h = l.house[i]; Block::Thing t = {}; t.name = e.first; t.is = l.is[i]; t.house = h ? first[h] : 0xffff; t.storey = h ? (signed char)std::clamp((int)std::floor((all.span[i].low - low_[h] + 32) / 256), 0, 127) : -1; const auto q = by.find(i); t.holder = q == by.end() ? 0xffff : to(q->second); things.push_back(t); }
        std::vector<Block::Beside> beside; for (unsigned id : Round(c->second.things, cell)) beside.push_back({ cells[id].key, id, 0 }); Block::Head h = { { 'O', 'B', 'J', 'L' }, Block::kVersion, cell, (unsigned)beside.size(), (unsigned)things.size(), (unsigned)foreign.size(), (unsigned)edges.size(), 0, c->second.key };
        const auto put = [&](const void* p, size_t n) { const unsigned char* q = (const unsigned char*)p; b.data.insert(b.data.end(), q, q + n); }; put(&h, sizeof h); put(beside.data(), beside.size() * sizeof beside[0]); put(things.data(), things.size() * sizeof things[0]); put(foreign.data(), foreign.size() * 8); put(edges.data(), edges.size() * sizeof edges[0]); return b;
    }
    bool Load(unsigned cell, Cell_& here, const Block& b)   // false: nothing is changed, work it out
    {
        Block::Head h; if (b.data.size() < sizeof h) return false; const unsigned char* p = b.data.data(); memcpy(&h, p, sizeof h); if (memcmp(h.magic, "OBJL", 4) || h.version != Block::kVersion || h.key != here.key || h.things != here.things.size() || h.things > 0x7fff || h.foreign > 0x7fff || h.cells > 4096 || h.edges > 1u << 24 || b.data.size() != sizeof h + h.cells * sizeof(Block::Beside) + h.things * sizeof(Block::Thing) + h.foreign * 8ull + h.edges * sizeof(Block::Edge)) return false; p += sizeof h;
        std::unordered_map<unsigned, uint64_t> known; for (unsigned k = 0; k < h.cells; ++k, p += sizeof(Block::Beside)) { Block::Beside e; memcpy(&e, p, sizeof e); known[e.cell] = e.key; } for (unsigned id : Round(here.things, cell)) { const auto e = known.find(id); if (e == known.end() || e->second != cells[id].key) return false; }
        std::vector<int> in(h.things), out(h.foreign, 0); for (unsigned k = 0; k < h.things; ++k, p += sizeof(Block::Thing)) { Block::Thing t; memcpy(&t, p, sizeof t); const auto e = byName.find(t.name); if (e == byName.end() || cellOf[e->second] != cell) return false; in[k] = e->second; } for (unsigned k = 0; k < h.foreign; ++k, p += 8) { uint64_t n; memcpy(&n, p, 8); const auto e = byName.find(n); if (e != byName.end()) out[k] = e->second; }
        std::vector<Block::Edge> edges(h.edges); if (h.edges) memcpy(edges.data(), p, h.edges * sizeof(Block::Edge)); const auto of = [&](unsigned short v) { return v & 0x8000 ? (v & 0x7fffu) < h.foreign ? out[v & 0x7fff] : -1 : v < h.things ? in[v] : -1; }; for (const auto& e : edges) if (of(e.by) < 0 || of(e.what) < 0) return false;
        for (const auto& e : edges) { const int by = of(e.by), what = of(e.what); if (!by || !what) continue; if (e.kind & 2) framed.push_back({ by, what }); else if (e.kind & 4) twins.push_back({ by, what }); else if (e.kind & 8) carries.push_back({ by, what }); else if (e.kind & 16) hung.push_back({ by, what }); else touch.push_back({ by, what, e.score / 20000.f, e.at / 100.f, (e.kind & 1) != 0 }); }   // (0: a thing of a neighbour that is not there yet: it brings the same edge along)
        for (int i : here.things) if (!(all.obj[i].flags & kNever)) Columns(i, kTouch, [&](int x, int y) { grid[Key(x, y)].push_back(i); }); return true;
    }
    bool Building(int i) const { const CutObj& o = all.obj[i]; return o.flags & kBuild && !(o.flags & (kFrame | kMoves | kNever)); }
    float Top(int i) const { const CutObj& o = all.obj[i]; const Shape& s = all.shape[i]; if (s.form) { const float d[3] = { o.axis[0][2] * o.half[0] / CutForm::kOne, o.axis[1][2] * o.half[1] / CutForm::kOne, o.axis[2][2] * o.half[2] / CutForm::kOne }; return o.mid[2] + s.form->Far(d); } const float ex = o.axis[0][2] * o.half[0] / 4, ey = o.axis[1][2] * o.half[1] / 4, ez = o.axis[2][2] * o.half[2] / 4, more = (std::fabs(ex) + std::fabs(ey) + std::fabs(ez)) / 2; float t = -1e30f; for (int z = 0; z < 8; ++z) if (s.bit[z]) for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) if (s.At(x, y, z)) t = std::max(t, (x - 3.5f) * ex + (y - 3.5f) * ey + (z - 3.5f) * ez); return t < -1e29f ? all.span[i].high : o.mid[2] + t + more; }
    static bool Round(const CutObj& o) { return !(o.flags & kMerged) && o.half[0] > 100 && std::fabs(o.half[0] - o.half[1]) < 0.01f && std::fabs(o.half[0] - o.half[2]) < 0.01f; }   // a ball for bounds: a wire (BNDS), of which nothing else is known. It hides nothing and holds nothing
    bool Upright(int i) const { const CutObj& o = all.obj[i]; return Wall(o) && all.span[i].low <= all.soil[i] + 300 && all.span[i].high >= all.soil[i] + 100; }
    static bool Wall(const CutObj& o) { return Reach(o, { 0, 0, 1 }) > 50 && std::max({ o.half[0], o.half[1], o.half[2] }) >= 60 && ((!Strip(o) && !Slender(o)) || std::min({ o.half[0], o.half[1], o.half[2] }) > 100); }   // (or a tower)
    std::vector<uint64_t> stale; void Stale(int i) { const CutObj& o = all.obj[i]; const float x = Reach(o, { 1, 0, 0 }) + 32, y = Reach(o, { 0, 1, 0 }) + 32; for (int v = Cell(o.mid[1] - y, 4096); v <= Cell(o.mid[1] + y, 4096); ++v) for (int u = Cell(o.mid[0] - x, 4096); u <= Cell(o.mid[0] + x, 4096); ++u) if (stale.empty() || stale.back() != Key(u, v)) stale.push_back(Key(u, v)); }
    void Tiles()   // the maps of walls and roofs, anew where something came or went
    {
        std::sort(stale.begin(), stale.end()); stale.erase(std::unique(stale.begin(), stale.end()), stale.end()); std::vector<int> v; for (uint64_t k : stale) { const int cx = (int)(unsigned)(k >> 32), cy = (int)(unsigned)k; v.clear(); for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) { const auto g = grid.find(Key(cx * 16 + x, cy * 16 + y)); if (g != grid.end()) for (int i : g->second) if (Building(i)) v.push_back(i); } std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end()); if (v.empty() && !land.count(k)) { all.tiles.erase(k); continue; }
            auto t = std::make_shared<Tile>(); memset(t.get(), 0, sizeof(Tile)); const auto e = land.find(k); if (e != land.end()) { t->land = true; memcpy(t->h, e->second.h, sizeof t->h); } for (int i : v) { if (all.span[i].high < all.soil[i] + 100) continue; const Raster r(all.obj[i], all.shape[i]); r.Each(cx * 4096.f, cy * 4096.f, Tile::kSide, [&](int c) { t->roof[c] = 1; }); if (Upright(i)) r.Each(cx * 4096.f, cy * 4096.f, Tile::kSide, r.thick ? r.stands : r.column, [&](int c) { t->wall[c] = std::max<unsigned char>(t->wall[c], r.thick ? 2 : 1); }); } all.tiles[k] = t; }
        stale.clear();
    }
    void Riders(Links& l);   // below Planner
    static bool Under(const Links& l, int i, int j, float down);   // j is right under i: no more than so much under its lowest, below its middle or one of four places round that
    std::shared_ptr<const Links> Make()   // the finished picture of all cells there are
    {
        Arms();
        Tiles(); auto l = std::make_shared<Links>(all); const int n = l->n; l->number = births; l->live.clear(); l->same.clear(); for (const auto& c : cells) { l->live.insert(l->live.end(), c.second.things.begin(), c.second.things.end()); l->same.insert(l->same.end(), c.second.same.begin(), c.second.same.end()); } std::sort(l->live.begin(), l->live.end());
        struct Best { int by = 0, end[2] = {}; float s = 0, e[2] = {}; }; std::vector<Best> best(n); for (const Touch& t : touch) if (t.score > 0) { Best& b = best[t.what]; const bool gnd = l->is[t.what] & Links::kGround; if (gnd) continue; if (t.score > b.s) { b.s = t.score; b.by = t.by; } if (std::fabs(t.at) > 0.45f) { const int e = t.at > 0; if (t.score > b.e[e]) { b.e[e] = t.score; b.end[e] = t.by; } } }
        struct Two { int by, what; }; std::vector<Two> hold, near_, let; for (const Touch& t : touch) if (t.beside) let.push_back({ t.what, t.by }); for (const auto& t : twins) { l->twins.push_back(t); } std::vector<int> up(n); for (int i = 0; i < n; ++i) up[i] = i; const auto root = [&](int i) { while (up[i] != i) i = up[i] = up[up[i]]; return i; };
        std::vector<unsigned char> strip(n, 0); for (int i : l->live) if (l->is[i] & Links::kPiece && Strip(l->obj[i])) strip[i] = 1; for (const Touch& t : touch) if (t.score == 0 && !strip[t.by] != !strip[t.what]) strip[strip[t.by] ? t.by : t.what] = 2;   // 2: something else than its like touches it
        for (const Touch& t : touch) if (t.score == 0) { near_.push_back({ t.by, t.what }); near_.push_back({ t.what, t.by }); const bool a = strip[t.by] != 0, b = strip[t.what] != 0; if (a == b ? t.at >= 0 && strip[t.what] < 2 : b) hold.push_back({ t.by, t.what }); if (a == b ? t.at <= 0 && strip[t.by] < 2 : a) hold.push_back({ t.what, t.by }); if (!((l->is[t.by] | l->is[t.what]) & Links::kFlat && (l->is[t.by] | l->is[t.what]) & Links::kGround)) up[root(t.by)] = root(t.what); }
        std::unordered_map<int, int> with; const auto named = [&](unsigned ref, unsigned part) { const auto e = byName.find((uint64_t)ref << 32 | part); return e == byName.end() ? 0 : e->second; };
        for (const Fix& x : fixes) { const int i = named(x.ref, x.part), j = named(x.other, x.otherPart); if (!i) continue; if (x.kind == Fix::kNeverCut) l->is[i] |= Links::kStill; if (!j || i == j) continue; if (x.kind == Fix::kBelongs) { up[root(i)] = root(j); near_.push_back({ i, j }); near_.push_back({ j, i }); hold.push_back({ j, i }); } if (x.kind == Fix::kGoesWith) { with[i] = j; l->is[i] |= Links::kWith; } }
        if (!with.empty()) { let.erase(std::remove_if(let.begin(), let.end(), [&](const Two& t) { return with.count(t.by) != 0; }), let.end()); for (const auto& e : with) { let.push_back({ e.first, e.second }); hold.push_back({ e.second, e.first }); } }
        l->other.assign(n, 0); l->tied.assign(n, 0); l->house.assign(n, 0);
        for (int i : l->live) { Best& b = best[i]; if (Thin(l->obj[i]) && b.end[0] && b.end[1]) { b.by = b.end[0]; if (b.end[1] != b.by) { l->other[i] = b.end[1]; l->tied[i] = b.by; } } if (b.by) hold.push_back({ b.by, i }); if (l->is[i] & Links::kPiece) l->house[i] = root(i); }
        std::vector<int> f(n); for (int i = 0; i < n; ++i) f[i] = i; const auto top = [&](int i) { while (f[i] != i) i = f[i] = f[f[i]]; return i; }; for (const auto& t : framed) f[top(t.first)] = top(t.second); l->frameOf.assign(n, -1); l->firstF.assign(1, 0); { std::vector<Two> v; for (int i : l->live) if (l->obj[i].flags & kFrame) v.push_back({ top(i), i }); std::sort(v.begin(), v.end(), [](const Two& a, const Two& b) { return a.by != b.by ? a.by < b.by : a.what < b.what; }); for (size_t k = 0; k < v.size(); ++k) { if (k && v[k].by != v[k - 1].by) l->firstF.push_back((int)k); l->frames.push_back(v[k].what); l->frameOf[v[k].what] = (int)l->firstF.size() - 1; } if (!v.empty()) l->firstF.push_back((int)v.size()); }
        const auto pack = [&](const std::vector<Two>& v, std::vector<int>& head, std::vector<int>& list) { head.assign(n + 1, 0); for (const Two& p : v) ++head[p.by + 1]; for (int i = 0; i < n; ++i) head[i + 1] += head[i]; list.resize(v.size()); std::vector<int> w(head.begin(), head.end() - 1); for (const Two& p : v) list[w[p.by]++] = p.what; };
        const auto flood = [&](std::vector<int>& q) { for (size_t k = 0; k < q.size(); ++k) for (int e = l->first[q[k]]; e < l->first[q[k] + 1]; ++e) if (!(l->is[l->holds[e]] & Links::kHeld)) { l->is[l->holds[e]] |= Links::kHeld; q.push_back(l->holds[e]); } };
        pack(hold, l->first, l->holds); pack(near_, l->near1, l->nears); pack(let, l->first2, l->beside); { std::vector<Two> on, under; for (const auto& t : carries) { on.push_back({ t.first, t.second }); under.push_back({ t.second, t.first }); } pack(on, l->load1, l->load); pack(under, l->post1, l->posts); std::vector<Two> kin; for (const auto& t : framed) { kin.push_back({ t.first, t.second }); kin.push_back({ t.second, t.first }); } for (const auto& t : hung) kin.push_back({ t.first, t.second }); std::sort(kin.begin(), kin.end(), [](const Two& a, const Two& b) { return a.by != b.by ? a.by < b.by : a.what < b.what; }); kin.erase(std::unique(kin.begin(), kin.end(), [](const Two& a, const Two& b) { return a.by == b.by && a.what == b.what; }), kin.end()); pack(kin, l->kin1, l->kin); std::vector<Two> of; for (const Touch& t : touch) if (t.score > 0 && l->is[t.by] & Links::kPiece && ((l->obj[t.by].flags & l->obj[t.what].flags & kBuild && !(l->obj[t.what].flags & kMoves)) || (l->obj[t.by].ref && l->obj[t.by].ref == l->obj[t.what].ref))) of.push_back({ t.what, t.by }); pack(of, l->of1, l->of); } std::vector<int> q; for (int i : l->live) if (l->is[i] & (Links::kGround | Links::kStill)) { l->is[i] |= Links::kHeld; q.push_back(i); }
        flood(q); bool more = false; for (const Touch& t : touch) { if (!(l->is[t.what] & Links::kHeld)) { hold.push_back({ t.by, t.what }); more = true; } if (!(l->is[t.by] & Links::kHeld)) { hold.push_back({ t.what, t.by }); more = true; } } if (more) { pack(hold, l->first, l->holds); q.clear(); for (int i : l->live) if (l->is[i] & Links::kHeld) q.push_back(i); flood(q); }   // what by the rules nothing holds is held by whatever it touches
        {   // ties: pieces keep each other, but for strips, which keep nothing but strips; a small thing is kept by what it touches best, or nearly as well, not the other way round. What nothing keeps by that is kept by all it touches
            std::vector<Two> tie; const auto fixed = [&](int i) { return !with.empty() && with.count(i); }; bool all_ = false; const auto put = [&](int a, int b) { if (!fixed(b) && (all_ || !(l->obj[b].flags & kBuild) || l->obj[a].flags & kBuild || l->ball[a].r > 0.5f * l->ball[b].r)) tie.push_back({ a, b }); };   // (a bush keeps no wall)
            for (const Touch& t : touch) { if (t.score > 0) { if (t.score > 0.0015f && t.score >= 0.4f * best[t.what].s) put(t.by, t.what); continue; } const bool a = strip[t.by] != 0, b = strip[t.what] != 0; if (a == b ? strip[t.what] < 2 : b) put(t.by, t.what); if (a == b ? strip[t.by] < 2 : a) put(t.what, t.by); }
            for (const auto& t : framed) { put(t.first, t.second); put(t.second, t.first); } for (const auto& e : with) tie.push_back({ e.second, e.first }); for (const Fix& x : fixes) if (x.kind == Fix::kBelongs) if (const int i = named(x.ref, x.part), j = named(x.other, x.otherPart); i && j && i != j) { put(i, j); put(j, i); }
            const auto grow = [&] { std::sort(tie.begin(), tie.end(), [](const Two& a, const Two& b) { return a.by != b.by ? a.by < b.by : a.what < b.what; }); tie.erase(std::unique(tie.begin(), tie.end(), [](const Two& a, const Two& b) { return a.by == b.by && a.what == b.what; }), tie.end()); pack(tie, l->tie1, l->ties); q.clear(); for (int i : l->live) if (l->is[i] & (Links::kGround | Links::kStill | Links::kRooted)) { l->is[i] |= Links::kRooted; q.push_back(i); } for (size_t k = 0; k < q.size(); ++k) for (int e = l->tie1[q[k]]; e < l->tie1[q[k] + 1]; ++e) if (const int j = l->ties[e]; !(l->is[j] & Links::kRooted)) { l->is[j] |= Links::kRooted; q.push_back(j); } };
            grow(); all_ = true; const size_t was = tie.size(); for (const Touch& t : touch) { if (!(l->is[t.what] & Links::kRooted)) put(t.by, t.what); if (!(l->is[t.by] & Links::kRooted)) put(t.what, t.by); } if (tie.size() > was) grow();
            // who really carries a thing: what lies has it under it; what hangs or leans, and a part of a building, a building, a scaffold or a rock. The others only touch it
            std::vector<Two> ask, real; for (const Touch& t : touch) { ask.push_back({ t.what, t.by }); ask.push_back({ t.by, t.what }); } std::vector<int> at, all2; pack(ask, at, all2); const auto firm = [&](int i) { return (l->obj[i].flags & (kBuild | kFrame | kRock)) != 0; };
            for (int i : l->live) { const CutObj& o = l->obj[i]; if (l->is[i] & (Links::kGround | Links::kStill | Links::kWith) || o.flags & (kRides | kNever) || l->other[i] || at[i + 1] - at[i] < 2) continue; const size_t from = real.size(); const float r = l->ball[i].r; const bool leans = o.flags & (kLeaf | kHangs) || (std::min({ o.half[0], o.half[1], o.half[2] }) < 12 && l->span[i].high - l->span[i].low > 40 && !Slender(o));
                if (!firm(i) && !leans) for (int e = at[i]; e < at[i + 1]; ++e) if (const int j = all2[e]; !(l->obj[j].flags & (kNever | kLeaf)) && (firm(j) || l->ball[j].r > 0.4f * r) && Under(*l, i, j, 24)) real.push_back({ j, i });
                if (real.size() == from) for (int e = at[i]; e < at[i + 1]; ++e) if (const int j = all2[e]; firm(j) ? firm(i) || l->ball[j].r > 0.5f * r : firm(i) && l->ball[j].r > 0.5f * r && !(l->obj[j].flags & (kNever | kLeaf)) && Under(*l, i, j, 24)) real.push_back({ j, i }); }
            for (const Fix& x : fixes) if (x.kind == Fix::kBelongs) if (const int i = named(x.ref, x.part), j = named(x.other, x.otherPart); i && j && i != j) { real.push_back({ i, j }); real.push_back({ j, i }); }
            if (!real.empty()) { tie.insert(tie.end(), real.begin(), real.end()); grow(); std::vector<unsigned char> has(n, 0); for (const Two& t : real) has[t.what] = 1; std::sort(real.begin(), real.end(), [](const Two& a, const Two& b) { return a.by != b.by ? a.by < b.by : a.what < b.what; }); l->soft.assign(l->ties.size(), 0); size_t k = 0; for (int i = 0; i < n; ++i) for (int e = l->tie1[i]; e < l->tie1[i + 1]; ++e) { const int b = l->ties[e]; while (k < real.size() && (real[k].by < i || (real[k].by == i && real[k].what < b))) ++k; l->soft[e] = has[b] && !(k < real.size() && real[k].by == i && real[k].what == b); } } else l->soft.assign(l->ties.size(), 0);
            for (Two& t : tie) std::swap(t.by, t.what); pack(tie, l->from1, l->from);
        }
        {   // the way to the ground, and all lists backwards
            std::vector<int> on(n, -1); q.clear(); for (int i : l->live) if (l->is[i] & (Links::kGround | Links::kStill) || !(l->is[i] & Links::kHeld)) { on[i] = 0; q.push_back(i); } for (size_t k = 0; k < q.size(); ++k) for (int e = l->first[q[k]]; e < l->first[q[k] + 1]; ++e) if (on[l->holds[e]] < 0) { on[l->holds[e]] = q[k]; q.push_back(l->holds[e]); }
            std::vector<Two> kid, by, in, end; for (int i : l->live) { if (on[i] > 0) kid.push_back({ on[i], i }); if (l->other[i]) { end.push_back({ l->other[i], i }); end.push_back({ l->tied[i], i }); } for (int e = l->first[i]; e < l->first[i + 1]; ++e) by.push_back({ l->holds[e], i }); for (int e = l->first2[i]; e < l->first2[i + 1]; ++e) in.push_back({ l->beside[e], i }); } pack(kid, l->kid1, l->kids); pack(by, l->by1, l->bys); pack(in, l->let1, l->let); pack(end, l->end1, l->ends); }
        Riders(*l);
        { const size_t m = (l->live.size() + 3) & ~(size_t)3; l->bx.assign(m, 1e9f); l->by.assign(m, 1e9f); l->bz.assign(m, 1e9f); l->br.assign(m, 0.f); for (size_t k = 0; k < l->live.size(); ++k) { const Links::Ball& b = l->ball[l->live[k]]; l->bx[k] = b.mid.x; l->by[k] = b.mid.y; l->bz[k] = b.mid.z; l->br[k] = b.r; } }
        l->ms = ms; return l;
    }
    size_t Bytes() const { size_t b = all.Bytes() + touch.capacity() * sizeof(Touch) + land.size() * sizeof(Land) + low.size() * 40; for (auto& g : grid) b += 48 + g.second.capacity() * 4; for (auto& c : cells) b += c.second.things.capacity() * 4 + c.second.same.capacity() * 8; return b; }
};

struct CutMap   // the plan as it is to be seen now, turned as cutplan.h turns it: cell (a, b) lies at (a0 + a, b0 + b) cells of 32 across and along `e`, which points from him to the camera
{
    enum { M = 128 }; float e[2] = { 0, 1 }; int a0 = 0, b0 = 0; float level[M * M], beyond = kNone, low = kBare;   // low: nothing ends lower than this, his own floor and a low wall: the floors below him stay whole (kBare: 56 over his feet). kNone: nothing goes there. beyond: the same for all that lies off the map on the camera's side (nothing is known of the houses out there)
    float feet[2] = {};
    bool Asks() const { if (beyond < kNone) return true; for (float v : level) if (v < kNone) return true; return false; }   // does it want anything to be cut
    float At(float x, float y) const { const int a = (int)std::floor((x * e[1] - y * e[0]) / 32) - a0, b = (int)std::floor((x * e[0] + y * e[1]) / 32) - b0; return a >= 0 && b >= 0 && a < M && b < M ? level[b * M + a] : (x - feet[0]) * e[0] + (y - feet[1]) * e[1] > 0 ? beyond : kNone; }
};
// The upper edge of walls that end at a height: each wall gets one level edge, or a straight slope beside a stair, or runs of those that change only where two panels meet
struct Edge { float z = kBare, gx = 0, gy = 0; };   // ends at z + gx * (x - mid x) + gy * (y - mid y), mid: the panel's own middle; gx = gy = 0: level
struct Walls
{
    static constexpr float kEven = 48, kFit = 32, kAbove = 24, kSteep = 1.2f;   // wishes so close together make a level edge; a slope may miss them by so much; an edge is nowhere higher than wished by more than kAbove
    struct Piece { int of; float from, to, want, z = 0, up = 0; float Mid() const { return (from + to) / 2; } };   // of one wall: where it begins and ends along it, the height wished for it; result: the height at its middle and how much it rises a unit
    static bool Line(const std::vector<Piece>& v, size_t a, size_t b, float& z, float& up)   // a straight line through the wishes of a..b, z: at the place 0
    {
        float w = 0, t = 0, h = 0, tt = 0, th = 0; for (size_t k = a; k <= b; ++k) { const float g = v[k].to - v[k].from; w += g; t += g * v[k].Mid(); h += g * v[k].want; } t /= w; h /= w; for (size_t k = a; k <= b; ++k) { const float g = v[k].to - v[k].from, d = v[k].Mid() - t; tt += g * d * d; th += g * d * (v[k].want - h); }
        if (tt < 1) return false; up = th / tt; z = h - up * t; if (std::fabs(up) > kSteep) return false; float over = 0; for (size_t k = a; k <= b; ++k) { const float d = z + up * v[k].Mid() - v[k].want; if (std::fabs(d) > kFit) return false; over = std::max(over, d); } z -= std::max(0.f, over - kAbove); return true;
    }
    static void Runs(std::vector<Piece>& v)   // one wall; also for cells along a wall, each a piece of its own
    {
        std::sort(v.begin(), v.end(), [](const Piece& a, const Piece& b) { return a.Mid() < b.Mid(); }); const size_t n = v.size(); struct Best { float cost = 1e9f; size_t from = 0; bool slope = false; float z = 0, up = 0; }; std::vector<Best> best(n + 1); best[0].cost = 0;
        for (size_t a = 0; a < n; ++a) { float low = 1e9f, high = -1e9f; std::vector<std::pair<float, float>> h; for (size_t b = a; b < n && b < a + 64; ++b) { low = std::min(low, v[b].want); high = std::max(high, v[b].want); h.push_back({ v[b].want, v[b].to - v[b].from }); Best c; c.from = a; bool ok = high - low <= kEven; if (ok) { std::sort(h.begin(), h.end()); float all = 0, at = 0; for (auto& e : h) all += e.second; for (auto& e : h) if ((at += e.second) * 2 >= all) { c.z = e.first; break; } c.z = std::min(c.z, low + kAbove); c.cost = best[a].cost + 1; } else if (b >= a + 2 && Line(v, a, b, c.z, c.up)) { ok = c.slope = true; c.cost = best[a].cost + 1.5f; } if (ok) for (size_t q = a; q <= b; ++q) { const float d = std::fabs(c.z + c.up * v[q].Mid() - v[q].want); c.cost += c.slope ? d * d * 0.0005f : d * 0.002f; } if (ok && a) { const Best& p = best[a]; c.cost += 0.75f * std::min(1.f, std::fabs(c.z + c.up * v[a].from - p.z - p.up * v[a - 1].to) / 64); } if (ok && c.cost < best[b + 1].cost - 1e-4f) best[b + 1] = c; } }   // as few runs as can be, without steps between them, close to what was wished
        std::vector<std::pair<size_t, Best>> run; for (size_t b = n; b > 0; b = best[b].from) run.push_back({ b, best[b] }); std::reverse(run.begin(), run.end());
        for (size_t k = 0; k < run.size(); ++k) { Best& r = run[k].second; if (!r.slope) continue;   // a slope between two level edges begins and ends at them, as far as that fits
            const size_t a = r.from, b = run[k].first - 1; float z0 = r.z + r.up * v[a].from, z1 = r.z + r.up * v[b].to; if (k && !run[k - 1].second.slope && std::fabs(run[k - 1].second.z - z0) < 80) z0 = run[k - 1].second.z; if (k + 1 < run.size() && !run[k + 1].second.slope && std::fabs(run[k + 1].second.z - z1) < 80) z1 = run[k + 1].second.z; const float up = (z1 - z0) / std::max(1.f, v[b].to - v[a].from), z = z0 - up * v[a].from; bool fits = std::fabs(up) <= kSteep; for (size_t q = a; q <= b; ++q) fits = fits && z + up * v[q].Mid() < v[q].want + kFit; if (fits) { r.up = up; r.z = z; } }
        for (const auto& e : run) for (size_t q = e.second.from; q < e.first; ++q) { v[q].up = e.second.up; v[q].z = e.second.z + e.second.up * v[q].Mid(); }
    }
    // panels: numbers of walls that shall end at a height; want: the height each of them would get alone, in the same order. edge: the same order
    // held: how they end now, in the same order (kBare: not at all yet), or nothing. A stretch of a wall keeps the height it has while the new one is less than kSame away: which panels count for it changes with every few steps he makes, and the whole wall would go up and down by a hand
    static constexpr float kSame = 24;
    static void Hold(std::vector<Piece>& v, const std::vector<Edge>& held, V3 along)
    {
        for (size_t a = 0, b; a < v.size(); a = b) { for (b = a + 1; b < v.size() && std::fabs(v[b].up - v[a].up) < 1e-4f && std::fabs(v[b].z - v[a].z - v[a].up * (v[b].Mid() - v[a].Mid())) < 0.5f; ++b) {}   // a..b: one line
            const auto had = [&](size_t k, float& z, float& up) { const Edge& e = held[v[k].of]; if (e.z <= kBare) return false; up = e.gx * along.x + e.gy * along.y; z = e.z; return true; }; float best = 0, z = 0, up = 0, bz = 0, bup = 0;
            for (size_t k = a; k < b; ++k) { if (!had(k, z, up)) continue; float n = 0, u, w; bool fits = true; for (size_t q = a; q < b && fits; ++q) { const float h = z + up * (v[q].Mid() - v[k].Mid()); fits = std::fabs(h - v[q].z) < kSame; if (had(q, w, u) && std::fabs(w - h) < 1) n += v[q].to - v[q].from; } if (fits && n > best + 0.5f) { best = n; bz = z - up * v[k].Mid(); bup = up; } }   // the line that most of it has
            if (best > 0) for (size_t q = a; q < b; ++q) { v[q].up = bup; v[q].z = bz + bup * v[q].Mid(); } }
    }
    static void Lines(const std::vector<CutObj>& obj, const std::vector<int>& panels, const std::vector<float>& want, std::vector<Edge>& edge, const std::vector<Edge>* held = nullptr)
    {
        const int n = (int)panels.size(); edge.assign(n, Edge()); struct Flat { V3 along, out; float at, from, to, thick; }; std::vector<Flat> f(n); std::vector<int> up(n), order(n);
        for (int i = 0; i < n; ++i) { const CutObj& o = obj[panels[i]]; int u = 0; for (int k = 1; k < 3; ++k) if (std::fabs(o.axis[k][2]) > std::fabs(o.axis[u][2])) u = k; int a = u == 0 ? 1 : 0, b = u == 2 ? 1 : 2; if (o.half[a] > o.half[b]) std::swap(a, b); V3 out = Of(o.axis[a]); out.z = 0; const float l = std::sqrt(Dot(out, out)); out = l > 0.01f ? out * (1 / l) : V3{ 1, 0, 0 }; if (out.x < -0.01f || (std::fabs(out.x) <= 0.01f && out.y < 0)) out = out * -1; const V3 along = { -out.y, out.x, 0 }, m = Of(o.mid); const float t = Dot(m, along), r = o.half[b]; f[i] = { along, out, Dot(m, out), t - r, t + r, o.half[a] }; up[i] = order[i] = i; }
        const auto root = [&](int i) { while (up[i] != i) i = up[i] = up[up[i]]; return i; }; std::sort(order.begin(), order.end(), [&](int a, int b) { return obj[panels[a]].mid[0] < obj[panels[b]].mid[0]; });
        for (int p = 0; p < n; ++p) for (int q = p + 1; q < n; ++q) { const int i = order[p], j = order[q]; const CutObj &a = obj[panels[i]], &b = obj[panels[j]]; if (b.mid[0] - a.mid[0] > 900) break; if (std::fabs(Dot(f[i].out, f[j].along)) > 0.14f) continue; const V3 d = Of(b.mid) - Of(a.mid); const float side = std::fabs(Dot(d, f[i].out)), on = std::fabs(Dot(d, f[i].along)); if (side > std::max(24.f, f[i].thick + f[j].thick) || on > (f[i].to - f[i].from + f[j].to - f[j].from) / 2 + 24) continue; up[root(i)] = root(j); }
        std::unordered_map<int, std::vector<Piece>> wall; for (int i = 0; i < n; ++i) { const Flat& r = f[root(i)]; const float t = Dot(Of(obj[panels[i]].mid), r.along), h = (f[i].to - f[i].from) / 2; wall[root(i)].push_back({ i, t - h, t + h, want[i] }); }   // all of a wall on one ruler
        for (auto& e : wall) { Runs(e.second); const V3 a = f[e.first].along; if (held) Hold(e.second, *held, a); for (const Piece& q : e.second) edge[q.of] = { q.z, q.up * a.x, q.up * a.y }; }
    }
};

struct In   // what the game's thread hands in for one plan
{
    float feet[3] = {}, camera[3] = {};                // the player; the camera's place (all lines of sight end there)
    float look[3] = {}, wide = 0, tall = 0;            // where the camera looks (one long), and half its picture as tangents; look 0 0 0: not known, then he counts as in the picture
    float others[24][3] = {}; int otherN = 0;          // those he fights, and the place under the pointer while aiming
    bool within = false;   /* he is in a house by its walls (WallRule, of the plan before this one), though the game may call it outside: there is a room to be seen, and what hides it is asked as in a room of the game's */ bool inside = false; Inside room[8] = {}; int roomN = 0;   // inside a building: the boxes he is in now
    float dt = 0.1f;                                   // seconds since the last plan
    enum { kFloors = 32 }; bool hasFloor = false; float floorX = 0, floorY = 0; float floor[kFloors * kFloors];   // the floors round him, cells of 64 units (floorX, floorY: the outer corner of the first), kNone where one cannot walk: of world.inl's map the middle part. Without it all ground round him counts
    enum { kFeet = 128 }; bool dark = false, base = false, deep = false;   // deep: the caller hands Under::high on to objcut::Ground; then ground that lies lower than the street gets dark under the edge of the pavement as well. The two switches: the ground of a removed building dark; its lowest ring stays
    bool fresh = false;                                // forget all that went before: the plan from where he stands alone (Thinker)
    std::shared_ptr<const CutMap> map;                 // set: choice is asked for what goes (objpieces.h)
    float footX = 0, footY = 0; unsigned char foot[kFeet * kFeet];   // for both: where one can walk, cells of 32 units round him (all of world.inl's walk), (footX, footY) its outer corner, a multiple of 64
    // Somebody else has chosen what goes (cut 6: the map of heights). Then nothing is chosen here, only finished: what hangs in the air, single pieces left between, rests, the dark ground.
    // By object number: 0 stays, or goes by what is finished here; 1 goes; 2 goes down to givenStump, a height of the world (1 and 2: but for what is low, Planner::Low, and what may never go); 3 is cut pixel by pixel: stays, holds what it held; 4 stays for certain
    const unsigned char* given = nullptr; const float* givenStump = nullptr; int givenN = 0; const float* givenSoon = nullptr;   // givenSoon: the height the choice wants by now where it holds on to another one for a moment; kNone: the same
    const float* level = nullptr;                      // with it, for the dark ground: kFeet x kFeet cells as foot, the height of the world over which that choice takes everything there, kNone: nothing. Then the pieces of kind 3 count as well, and only what is cut near the street gets dark
};
static const float kNearStreet = 130;   // what is cut so high over the street or lower shows the ground
static const int kUnder = 16;           // the dark ground goes on so many cells of 32 units under a floor that lies above it
static const float kWayUp = 256;        // a plank or a ramp of a scaffold so near him stays, whatever else of it goes
static const float kDarkAhead = 600;    // the window of the dark ground: its middle lies so far on the camera's side of him, where the picture shows 1,700 units of ground
static const int kBareGround = 128;    // with it (the highest bit of a cell): the building's own place, not the edge of the ground under a floor beside it (cut.hlsli, F4Ground)
static const int kDarkMost = 125;      // the dark ground is a very dark grey in which its structure is still seen. 190 was nearly black in the game (6 % of its light left, Faneuil Hall, launch 6); 125 is meant to leave 30 %
inline std::atomic<int> behindStays{ 1 }; inline std::atomic<float> restHigh{ 128 }; inline std::atomic<int> wallLines{ 1 };   // "classic objbehind": what is farther from the camera than he is stays; "classic objrest": so high over his floor ends a wall that hides neither him nor the ground right round him; "classic objwalls": 1: the building he is in is judged wall by wall when it is one piece (wallline.h), 3: and every other one is opened straight before him only, 2: that, and those of many parts wall by wall too, 0: none
static const float kFarWall = 2400, kNextFar = 150, kHouses = 800, kThroughAt = -8, kBehindMore = 24, kBehindSide = 0.2f, kClear = 200, kMoment = 2, kBothSides = 160, kNextTo = 120;   // kHouses: so near him the houses say how his plane is turned. kThroughAt: where a thing that is cut through is cut: a little behind him, so that nothing of it hides him. kBehindMore: what reaches no farther before him than this stays whole, and to the side the farther before him the farther off; what reaches less than kBothSides either way along the view is on the side its middle is on; the ground right round him
static const float kLeanUp = 200;   // the far side of a house in one piece that he is in stays so much higher
inline thread_local std::vector<float> choiceSoon;   // In::givenSoon, filled by the choice on the thread that makes the plan
// Walls that stay although their object is cut through there, up to kWalls of them; the card tests them by the pixel (cut.hlsli, F4CutWalls). to: level, one long, towards the camera; at: along to, of the world, where the slab begins on his side: thick behind that; from, end: along (-to[1], to[0]), of the world; high: so much higher than the rest of the thing
struct WallStays { enum { kWalls = 8 }; float to[2] = {}, at = 0, thick = 1e9f, from = -1e9f, end = 1e9f, high = 0, spare = 0; bool In(float x, float y) const { const float d = at - x * to[0] - y * to[1], s = y * to[0] - x * to[1]; return d >= 0 && d <= thick && s >= from && s <= end; } };
struct Answer { enum { kDark = 64 }; std::vector<int> footing; /* what carries him: that comes back without waiting (kBackWait) */ std::vector<float> stump; std::vector<int> based, leans; int basedOwn = 0; float leanX = 0, leanY = 0, leanSteep = 1.5f, leanHigh = kLeanUp, leanTo[2] = {}; /* leanTo: level, one long: from that place to the side that is cut; 0 0: towards the camera */ std::vector<WallStays> walls; std::vector<int> crops; std::vector<housecut::Side> sides; /* crops: outside, the things that stay besides under the lines of these walls (CropRows), by object number; both empty: none */ std::vector<int> fars; /* fars: the things the slabs count for; the first slab is the other far wall (Planner::Far) */ std::vector<unsigned char> dark; float darkX = 0, darkY = 0, darkHigh = 40;   // stump: up to this height of the world it stays, though it goes (kBare: nothing stays); based: those with one, first basedOwn that got it here, then those of In::givenStump. leans: of those the ones that he stands in, a tower in one piece: what of them lies farther from the camera than the place (leanX, leanY) of the world stays higher, by the distance behind it, kLeanUp at most. dark: 0..255, kDark x kDark cells of 32 units, [north][east], from (darkX, darkY): a removed building stood there. Empty: switched off
    std::vector<unsigned char> stays; float line = kBare;   // with In::given. stays: 1: it was chosen, but stays whole, and the map is not to cut it either (kind 3). line: nothing may be cut lower than this height of the world: kBase over his floor
    std::vector<unsigned char> want, why, byMap; /* byMap: 1: left to the map of heights; empty: nothing is */ std::shared_ptr<const Links> links; double ms = 0; unsigned number = 0; /* every answer has another one */ int floating = 0; /* loose things with nothing known under them */ std::vector<unsigned char> cells; float e[2] = {}; int a0 = 0, b0 = 0; bool off = false, within = false; /* within: he is in a house by its walls (WallRule::Enter), though the game may call the place outside. cells: CellsOf (objpieces.h): on the grid of the map of heights: 1 something goes there, 2 near by, 0 nothing; empty: not asked. off: something goes beyond that grid */ bool Known(int i) const { return links && i < links->n && links->is[i] & Links::kHere; }
    std::vector<int> walled, wallAt; std::vector<wallline::Answer> wallOf; wallline::Valley valley; wallline::Valley bay; /* the same before it was made as wide as his room */ wallline::Counts walls_; float wallMs = 0, wallMade = 0; int wallsKnown = 0; size_t wallModels = 0;   // walled: the things whose walls are judged one by one (WallRule), the nearest first, wallOf: what of each; wallAt: by object number: its place in them + 1, 0: none. valley: opened straight before him in the houses he is not in
    float Ends(int i, float x, float y) const   // how high a thing that goes still stands at a place (but for what leans); kBare: not at all
    {
        const float rest = i < (int)stump.size() ? stump[i] : kBare; const int k = i < (int)wallAt.size() ? wallAt[i] : 0; if (!k) return rest; const wallline::Answer& w = wallOf[k - 1]; return wallline::Top(w.line.data(), (int)w.line.size(), x, y, w.valley ? std::max(rest, valley.At(x, y)) : rest);
    } };   // by object number; one that is not Known yet is to be drawn as number 0

// For the feet and the eye of a frame, also with an older answer: how many planes. A place of a thing in crops stays when what the plan says keeps it or when for every row z - eye.z <= row[0] + row[1] * (x - eye.x) + row[2] * (y - eye.y). None: only what the plan says
inline int CropRows(const Answer& a, const float feet[3], const float eye[3], float row[4][3])
{
    housecut::Row w[housecut::kRows]; const int n = a.crops.empty() ? 0 : housecut::Rows(a.sides, feet, eye, w); for (int k = 0; k < n; ++k) { row[k][0] = 0; row[k][1] = w[k].x; row[k][2] = w[k].y; } return n;
}
inline std::atomic<int> only{ 1 };   // "classic objonly": outdoors, with strict: nothing but what Strict names is ever cut (the map of heights and the rule of walls say nothing), and of that only what lies on the camera's side of him (objcut::Only). 0: as in the build before
inline std::atomic<int> strict{ 1 };   // "classic objstrict": the last word, Planner::Strict: only what stands between the camera and him and hides him goes. 0: as before
#define OBJPLAN_AHEAD
inline std::atomic<int> ahead{ 1 };   // "classic objahead": outdoors, with strict: what will hide him within half a second goes now, and what hides him now goes whatever the plan above has made of it. 0: only what that plan had chosen, once it hides him
inline std::atomic<int> hangGoes{ 1 };   // "classic objhang": what hung on something that went goes with it, in the same plan, wherever it is in the picture (Planner::Hung). 0: it stayed in the air unless it was over him
inline std::atomic<int> groundLine{ 0 };   // "classic objline": outside, a house that hides him is drawn up to the ground line of the wall nearest to him (housecut.h). 0: it goes as before

struct Planner
{
    std::vector<unsigned char> want, why, mark, held; std::vector<float> rest; Lives lives; std::vector<int> gone, before, base, wasBase, queue, hung, some; std::shared_ptr<const Links> links; int flips = 0;   // rest: seconds that a gone one has not been in the way

    struct Net   // up to 64 places from which lines go to the camera: the first kBody on his body, the others on the ground round him
    {
        V3 p[64]; int body = 0, n = 0; V3 mid = { 0, 0, 0 }; float r = 0; void Add(V3 v) { if (n < 64) p[n++] = v; } void Close() { for (int i = 0; i < n; ++i) mid = mid + p[i] * (1.f / n); for (int i = 0; i < n; ++i) { const V3 d = p[i] - mid; r = std::max(r, std::sqrt(Dot(d, d))); } }
        uint64_t Body() const { return (1ull << body) - 1; }
    };
    // Each place where the line meets the triangles of a thing, as a part of its way, until say(part) answers true. The line is cut to the thing's box first
    template <class F> static bool Lines(const CutObj& o, const CutForm& f, const float* p, const float* d, float t0, float t1, const F& say, int what = 3)   // what: 1 its solid triangles, 2 those with holes, 3 all
    {
        const float more = (t1 - t0) * 0.002f + 1e-5f; t0 = std::max(0.f, t0 - more); t1 = std::min(1.f, t1 + more); float a[3], b[3]; for (int k = 0; k < 3; ++k) { const float to = CutForm::kOne / o.half[k]; a[k] = (p[k] + d[k] * t0) * to; b[k] = (p[k] + d[k] * t1) * to; } return f.Meets(a, b, [&](float t) { return say(t0 + (t1 - t0) * t); }, what);
    }
    static bool Blocks(const CutObj& o, const Shape& s, V3 from, V3 to, int what = 3)   // does the line meet it (what: for one whose triangles are known, see Lines)
    {
        const V3 w = from - Of(o.mid), v = to - from; float t0 = 0, t1 = 1, p[3], d[3];
        for (int k = 0; k < 3; ++k) { p[k] = Dot(w, Of(o.axis[k])); d[k] = Dot(v, Of(o.axis[k])); const float h = o.half[k]; if (std::fabs(d[k]) < 1e-4f) { if (std::fabs(p[k]) > h) return false; continue; } float a = (-h - p[k]) / d[k], b = (h - p[k]) / d[k]; if (a > b) std::swap(a, b); t0 = std::max(t0, a); t1 = std::min(t1, b); if (t0 > t1) return false; }
        if (s.form) return Lines(o, *s.form, p, d, t0, t1, [](float) { return true; }, what); const Shape all = o.flags & kFrame ? s.Whole() : s;
        int c[3], end[3], step[3]; float next[3], add[3]; for (int k = 0; k < 3; ++k) { const float f = 4 / o.half[k], a = (p[k] + d[k] * t0 + o.half[k]) * f, g = d[k] * f; c[k] = std::clamp((int)std::floor(a), 0, 7); step[k] = g > 0 ? 1 : -1; end[k] = g > 0 ? 8 : -1; add[k] = std::fabs(g) > 1e-6f ? 1 / std::fabs(g) : 1e9f; next[k] = std::fabs(g) > 1e-6f ? t0 + ((g > 0 ? c[k] + 1 - a : a - c[k])) * add[k] : 1e9f; }
        for (;;) { if (all.At(c[0], c[1], c[2])) return true; const int k = next[0] < next[1] ? (next[0] < next[2] ? 0 : 2) : (next[1] < next[2] ? 1 : 2); if (next[k] > t1) return false; c[k] += step[k]; if (c[k] == end[k]) return false; next[k] += add[k]; }
    }
    static int Bits(uint64_t v) { int n = 0; for (; v; v &= v - 1) ++n; return n; }
    enum { kBodyLow = 8, kBody = 24 }; static int Of20(int lines) { return lines * 20 / kBody; }   // so many of the lines to him, in twentieths of him
    static Net BodyOf(V3 feet, V3 r) { Net k; for (int z = 0; z < 8; ++z) for (int x = -1; x <= 1; ++x) k.Add(feet + r * (x * 22.f) + V3{ 0, 0, (float)kBodyLow + z * 16 }); k.body = k.n; return k; }   // three across and eight up: each row stands for an eighth of his height
    // The ground round him that he can walk to without a long way round: the cells of the floors that hang together with his
    void Around(const In& in, V3 feet, float reach)
    {
        around.clear(); if (!in.hasFloor) { for (int y = -6; y <= 6; ++y) for (int x = -6; x <= 6; ++x) around.push_back(feet + V3{ x * 64.f, y * 64.f, 12 }); return; }
        enum { F = In::kFloors }; const int x0 = (int)std::floor((feet.x - in.floorX) / 64), y0 = (int)std::floor((feet.y - in.floorY) / 64); unsigned char seen[F * F] = {}; int q[F * F], n = 0; const auto at = [&](int x, int y) { return in.floor[y * F + x]; };
        for (int d = 0; d < 10 && !n; ++d) { const int x = x0 + (d ? (d - 1) % 3 - 1 : 0), y = y0 + (d ? (d - 1) / 3 - 1 : 0); if (x >= 0 && y >= 0 && x < F && y < F && std::fabs(at(x, y) - feet.z) < 60) { seen[y * F + x] = 1; q[n++] = y * F + x; } }
        for (int k = 0; k < n; ++k) { const int x = q[k] % F, y = q[k] / F; const V3 p = { in.floorX + x * 64 + 32, in.floorY + y * 64 + 32, at(x, y) + 12 }; around.push_back(p); for (int d = 0; d < 4; ++d) { const int u = x + (d == 0) - (d == 1), v = y + (d == 2) - (d == 3); if (u < 0 || v < 0 || u >= F || v >= F || seen[v * F + u] || std::fabs(at(u, v) - at(x, y)) > 50 || std::hypot(in.floorX + u * 64 + 32 - feet.x, in.floorY + v * 64 + 32 - feet.y) > reach) continue; seen[v * F + u] = 1; q[n++] = v * F + u; } }
    }
    // ... and of that, with In::given, what lies on his own floor and what he sees: ground behind a wall is no reason to open the wall. From his eyes to 50 over the ground there
    void Seen(const Links& l, V3 feet)
    {
        const V3 eye = feet + V3{ 0, 0, 60 }; front.clear(); for (size_t k = 0; k < l.live.size(); ++k) { const float x = l.bx[k] - feet.x, y = l.by[k] - feet.y, b = l.br[k] + kWideSeen + kSlackWide; if (x * x + y * y > b * b) continue; const int i = l.live[k]; if (l.is[i] & Links::kPiece && !(l.is[i] & Links::kFlat) && l.span[i].high > feet.z + 60 && l.span[i].low < feet.z + 60) front.push_back(i); }
        around.erase(std::remove_if(around.begin(), around.end(), [&](const V3& p) { if (std::hypot(p.x - feet.x, p.y - feet.y) < 60) return false; if (std::fabs(p.z - 12 - own) > 64) return true; for (int i : front) if (Blocks(l.obj[i], l.shape[i], eye, p + V3{ 0, 0, 38 })) return true; return false; }), around.end());
    }
    // In a room of the open world, with In::given: up to 64 places all over its floor, as far as he sees it. After Seen, whose front it uses
    void RoomOf(const Links& l, const In& in, V3 feet)
    {
        hall = Net(); if (!in.inside || !in.hasFloor) return; const V3 eye = feet + V3{ 0, 0, 60 }; enum { F = In::kFloors }; std::vector<V3>& v = hallAt; v.clear(); for (int y = 0; y < F; ++y) for (int x = 0; x < F; ++x) { const float h = in.floor[y * F + x]; const V3 p = { in.floorX + x * 64 + 32, in.floorY + y * 64 + 32, h + 12 }; const float d = std::hypot(p.x - feet.x, p.y - feet.y); if (h >= kNone || std::fabs(h - own) > 64 || d > (in.roomN ? kHall : kWideSeen) || (in.roomN && !InRooms(in, p.x, p.y, 32))) continue; v.push_back(p); }
        std::vector<int>& walls = hallBy; walls.clear(); for (int i : l.live) { const float x = l.ball[i].mid.x - feet.x, y = l.ball[i].mid.y - feet.y, b = l.ball[i].r + kHall; if (x * x + y * y < b * b && l.is[i] & Links::kPiece && !(l.is[i] & Links::kFlat) && l.span[i].high > feet.z + 60 && l.span[i].low < feet.z + 60) walls.push_back(i); }
        v.erase(std::remove_if(v.begin(), v.end(), [&](const V3& p) { if (std::hypot(p.x - feet.x, p.y - feet.y) < 60) return false; for (int i : walls) if (Blocks(l.obj[i], l.shape[i], eye, p + V3{ 0, 0, 38 })) return true; return false; }), v.end()); const size_t step = 1 + (v.size() - 1) / 64; for (size_t q = 0; q < v.size(); q += step) hall.Add(v[q]); hall.Close(); const V3 eyes = Of(in.camera); hallOff = hall; for (int q = 0; q < hall.n; ++q) { const V3 d = eyes - hall.p[q]; hallOff.p[q] = hall.p[q] + d * (kHallOff / std::sqrt(Dot(d, d))); }
    }
    Net hall, hallOff; std::vector<V3> hallAt; std::vector<int> hallBy;
    Net NetOf(V3 feet, V3 c, V3 r, float wide, float deep, bool near_ = false) const   // of that, what lies in an oval round him, and not far behind him
    {
        Net k = BodyOf(feet, r); int m[2] = {}; for (int pass = 0; pass < 3; ++pass) { const int room = 64 - kBody - (pass == 2 ? k.n - kBody : 0), stride = pass ? 1 + (m[pass - 1] - 1) / std::max(1, room) : 1; int seen = 0; for (const V3& p : around) { const V3 d = p - feet; const float x = Dot(d, r) / wide, y = Dot(d, c); if (y < -70 || x * x + y * y / (deep * deep) > 1) continue; const int far_ = !near_ || std::hypot(d.x, d.y) >= kRightBy; if (!pass) ++m[far_]; else if (far_ == pass - 1 && seen++ % stride == 0) k.Add(p); } }   // where there are too many, those right by him stay (with In::given), the others are thinned
        k.Close(); return k;
    }
    struct Cone { V3 mid, v; float r, l2; Cone(const Net& k, V3 camera) : mid(k.mid), v(camera - k.mid), r(k.r), l2(Dot(camera - k.mid, camera - k.mid)) {} bool Meets(const Links::Ball& b) const { const V3 w = b.mid - mid; const float t = std::clamp(Dot(w, v) / l2, 0.f, 1.f), q = r * (1 - t) + b.r; const V3 d = w - v * t; return Dot(d, d) < q * q; } };   // a quick no
    // The things whose balls may meet one of these cones, or lie in the pyramid of the picture nearer than `near_`, or in a box (x0..y1): four at a time
    struct Fat { V3 mid, v; float r, l2; explicit Fat(const Cone& c) : mid(c.mid), v(c.v), r(c.r * 1.1f + 16), l2(c.l2) {} void Hold(const Cone& c) { const V3 d = c.mid - mid; r = std::max(r, (std::sqrt(Dot(d, d)) + c.r) * 1.1f + 16); } };
    static void Sift(const Links& l, const Fat* fat, int fats, const float* box, V3 cam, V3 dir, V3 r, V3 up, float near_, std::vector<int>& out)
    {
        out.clear(); const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1), none = _mm_set1_ps(-0.f); const auto dot = [](__m128 x, __m128 y, __m128 z, V3 v) { return _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, _mm_set1_ps(v.x)), _mm_mul_ps(y, _mm_set1_ps(v.y))), _mm_mul_ps(z, _mm_set1_ps(v.z))); };
        for (size_t k = 0; k < l.live.size(); k += 4) { const __m128 x = _mm_loadu_ps(&l.bx[k]), y = _mm_loadu_ps(&l.by[k]), z = _mm_loadu_ps(&l.bz[k]), b = _mm_loadu_ps(&l.br[k]); __m128 hit = zero;
            for (int f = 0; f < fats; ++f) { const Fat& c = fat[f]; const __m128 wx = _mm_sub_ps(x, _mm_set1_ps(c.mid.x)), wy = _mm_sub_ps(y, _mm_set1_ps(c.mid.y)), wz = _mm_sub_ps(z, _mm_set1_ps(c.mid.z)), t = _mm_min_ps(one, _mm_max_ps(zero, _mm_mul_ps(dot(wx, wy, wz, c.v), _mm_set1_ps(1 / c.l2)))), q = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(one, t), _mm_set1_ps(c.r)), b); const __m128 dx = _mm_sub_ps(wx, _mm_mul_ps(t, _mm_set1_ps(c.v.x))), dy = _mm_sub_ps(wy, _mm_mul_ps(t, _mm_set1_ps(c.v.y))), dz = _mm_sub_ps(wz, _mm_mul_ps(t, _mm_set1_ps(c.v.z))); hit = _mm_or_ps(hit, _mm_cmplt_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), _mm_mul_ps(dz, dz)), _mm_mul_ps(q, q))); }
            if (near_ > 0) { const __m128 wx = _mm_sub_ps(x, _mm_set1_ps(cam.x)), wy = _mm_sub_ps(y, _mm_set1_ps(cam.y)), wz = _mm_sub_ps(z, _mm_set1_ps(cam.z)), d = _mm_xor_ps(none, dot(wx, wy, wz, dir)), e = _mm_mul_ps(b, _mm_set1_ps(0.8f)); __m128 in = _mm_and_ps(_mm_cmplt_ps(d, _mm_set1_ps(near_)), _mm_cmpgt_ps(_mm_add_ps(d, b), zero)); in = _mm_and_ps(in, _mm_cmplt_ps(_mm_andnot_ps(none, dot(wx, wy, wz, r)), _mm_add_ps(_mm_mul_ps(d, _mm_set1_ps(0.18f)), e))); in = _mm_and_ps(in, _mm_cmplt_ps(_mm_andnot_ps(none, dot(wx, wy, wz, up)), _mm_add_ps(_mm_mul_ps(d, _mm_set1_ps(0.1f)), e))); hit = _mm_or_ps(hit, in); }
            if (box) hit = _mm_or_ps(hit, _mm_and_ps(_mm_and_ps(_mm_cmpgt_ps(x, _mm_set1_ps(box[0])), _mm_cmplt_ps(x, _mm_set1_ps(box[1]))), _mm_and_ps(_mm_cmpgt_ps(y, _mm_set1_ps(box[2])), _mm_cmplt_ps(y, _mm_set1_ps(box[3])))));
            for (int m = _mm_movemask_ps(hit), q = 0; m; m >>= 1, ++q) if (m & 1 && k + q < l.live.size()) out.push_back(l.live[k + q]); }
    }
    struct Turned { float c, s; }; static bool InBox(const Inside& b, float x, float y, float more) { return InBox(b, { std::cos(b.turn), std::sin(b.turn) }, x, y, more); }
    static bool InBox(const Inside& b, Turned t, float x, float y, float more) { const float dx = x - b.mid[0], dy = y - b.mid[1], c = t.c, s = t.s; return std::fabs(dx * c - dy * s) < b.half[0] + more && std::fabs(dx * s + dy * c) < b.half[1] + more; }
    std::vector<unsigned char> lowAs;   // of this plan: 0 not asked yet, 1 low, 2 not
    bool Low(const Links& l, int i, V3 feet, V3 cam)   // what stays because it is low (kLow, kWalk)
    {
        if (lowAs[i]) return lowAs[i] == 1; const float up = l.top[i] - feet.z, more = want[i] ? 0 : kLowMore; bool low = up <= kLow + more; if (!low && up <= kWalk + more && !(l.obj[i].flags & kFrame)) { const auto over = [&](const Net& k) { int hit = 0; for (int q = kBody / 2; q < kBody; ++q) hit += Blocks(l.obj[i], l.shape[i], k.p[q], cam); return Of20(hit) <= (want[i] ? 1 : 3); }; low = over(self); for (size_t k = 0; k < nets.size() && low; k += 5) low = over(nets[k]); } lowAs[i] = low ? 1 : 2; return low;
    }
    std::vector<unsigned char> giv; std::vector<float> cutAt, wasCut, restCut;   // with In::given only: by thing, what was chosen, and the height it goes down to
    bool Fixed(int i) const { return !giv.empty() && giv[i] >= 3; }
    template<class F, class H> void Given(const Links& l, const In& in, V3 feet, const F& never, const H& hides)
    {
        now = &in; giv.assign(l.n, 0); cutAt.assign(l.n, kBare); const auto put = [&](int thing, int number) { if (number >= in.givenN || giv[thing] || !in.given[number]) return; giv[thing] = in.given[number]; if (giv[thing] == 2) { if (in.givenStump) cutAt[thing] = in.givenStump[number]; else giv[thing] = 1; } };
        for (int i : l.live) put(i, i); for (const auto& e : l.same) put(e.thing, e.number); for (int i : l.live) if (giv[i] == 2 && !(l.obj[i].flags & (kBuild | kFrame)) && (l.obj[i].flags & kLeaf || std::min({ l.obj[i].half[0], l.obj[i].half[1], l.obj[i].half[2] }) >= 24)) { giv[i] = 1; cutAt[i] = kBare; }   // no stumps of trees and wrecks: they go whole or stay
        for (int i : l.live) if (giv[i] == 3 && l.span[i].low > feet.z + kHigh && !(l.is[i] & Links::kStill) && !(l.obj[i].flags & kNever)) giv[i] = 1;
        for (int i : l.live) if (sideOf[i] == kBehind) { giv[i] = l.obj[i].flags & (kBuild | kFrame) ? 4 : 0; /* (any other thing falls with what carried it: Loose) */ cutAt[i] = kBare; } else if (sideOf[i] == kThrough && giv[i] == 3 && !(l.is[i] & Links::kStill) && CutsBehind(l, in, i)) { giv[i] = 2; cutAt[i] = line; }
        // Whoever chose it: a thing goes only when it is large or tall AND hides him, or a good part of the ground round him that he sees; or when it is attached to one that does. The parts of one building that were chosen and hang together answer as one, a scaffold too
        stays.resize(l.n, 1); small_.clear(); slight_.clear(); for (Lump& u : lumps) u.look = -1; team.assign(l.n, -1); teams.clear(); starts.clear(); waiting.clear(); enum { kFree = -2 };
        for (int i : l.live) { if (giv[i] < 1 || giv[i] > 3 || (giv[i] < 3 ? never(i) : l.span[i].high <= feet.z + kFloor || Beneath(l, i) || Low(l, i, feet, sight.cam)) || !Shown(l, i)) { stays[i] = 1; rest[i] = kNone; continue; } if (Starts(l, i)) { team[i] = kFree; starts.push_back(i); } else waiting.push_back(i); }
        const auto house = [&](int i) { return l.is[i] & Links::kPiece && l.obj[i].flags & kBuild; };
        for (int s : starts) if (team[s] == kFree) { Team t; t.free = !asks; t.many = house(s) || l.frameOf[s] >= 0; const int number = (int)teams.size(); queue.clear(); queue.push_back(s); team[s] = number; const auto add = [&](int j) { if (team[j] == kFree) { team[j] = number; queue.push_back(j); } };
            for (size_t q = 0; q < queue.size(); ++q) { const int i = queue[q]; t.was = t.was || rest[i] < kNone; if (const int g = l.frameOf[i]; g >= 0) { t.whole = true; for (int e = l.firstF[g]; e < l.firstF[g + 1]; ++e) add(l.frames[e]); } else if (lumpOf[i] >= 0) { t.whole = true; for (int j : lumps[lumpOf[i]].parts) add(j); } else if (house(i)) for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) if (house(l.nears[e]) && l.frameOf[l.nears[e]] < 0) add(l.nears[e]); }
            if (house(s) && l.frameOf[s] < 0 && Alone(l, s, feet)) { t.many = false; t.loose = true; } else if (house(s) && l.frameOf[s] < 0 && Small(l, s, feet)) { t.whole = true; for (int i : some_) small_.push_back({ i, (int)teams.size() }); } else if (house(s) && l.frameOf[s] < 0) t.whole = t.open = true;
            t.loose = t.loose || (!t.many && !(l.obj[s].flags & kBuild)); teams.push_back(t); }
        // mine: 1: it hides some of what its team hides; 2: a reason by itself
        mine.assign(l.n, 0); for (int i : some) if (team[i] >= 0) mine[i] = hides(i, teams[team[i]], rest[i] < kNone);
        for (Team& t : teams) t.goes = t.Enough();
        if (in.given) for (int i : slight_) if (giv[i] && !(l.is[i] & Links::kGround)) { Team t; t.loose = true; t.was = rest[i] < kNone; (void)hides(i, t, t.was); int most = 0; for (int k = 0; k < 5; ++k) most = std::max(most, Of20(Bits(t.m[k] & t.body))); if (most >= (t.was ? kHalfHim - 4 : kHalfHim)) mine[i] = 3; }
        const auto out = [&](int i) { stays[i] = 0; if (giv[i] < 3) Take(i, kWay); }; for (int i : waiting) { rest[i] = kNone; if (mine[i] == 3) { rest[i] = 0; out(i); } } for (int i : starts) if (const Team& t = teams[team[i]]; mine[i] == 2 || (t.goes && (mine[i] || (t.whole && !(t.open && giv[i] == 3))))) { rest[i] = 0; out(i); } else { rest[i] = kNone; waiting.push_back(i); }   // rest: 0: it has a reason of its own
        // a small house goes as one: also those of its big parts that nobody chose
        for (const auto& h : small_) if (const int i = h.first; teams[h.second].goes && !Out(i) && giv[i] != 4 && !never(i)) { rest[i] = 0; out(i); }
        // attached: one step, to what has a reason of its own
        // ... of a building that goes all that was chosen and holds to it, step by step; of anything else one step
        for (size_t was = waiting.size() + 1; waiting.size() < was;) { was = waiting.size(); waiting.erase(std::remove_if(waiting.begin(), waiting.end(), [&](int i) { if (rest[i] == 0 || !(l.obj[i].flags & kBuild) || team[i] >= 0 || !With(l, i)) return false; out(i); return true; }), waiting.end()); }
        queue.clear(); for (int i : waiting) { if (rest[i] == 0) continue; stays[i] = 1; if (Attached(l, i)) queue.push_back(i); } for (int i : queue) out(i);
        // ... a scaffold with all its parts that were chosen
        for (size_t k = 0, n = queue.size(); k < n; ++k) if (const int g = l.frameOf[queue[k]]; g >= 0) for (int e = l.firstF[g]; e < l.firstF[g + 1]; ++e) if (const int i = l.frames[e]; giv[i] >= 1 && giv[i] <= 3 && !Out(i) && !never(i) && Shown(l, i)) out(i);
        // what the map was cutting it goes on cutting as long as what goes waits
        mapped.resize(l.n, 0); for (int i : l.live) { const bool now_ = giv[i] == 3 && !stays[i]; if (now_) late[i] = 0; else if (giv[i] == 3 && mapped[i] && (late[i] += in.dt) <= kHoldFar) stays[i] = 0; mapped[i] = giv[i] == 3 && !stays[i]; }
        for (const auto& e : l.same) stays[e.number] = stays[e.thing];
    }
    std::vector<unsigned char> mapped;   // by number: chosen for the map, and it was cutting it
    std::vector<std::pair<int, int>> small_; std::vector<int> some_; std::vector<unsigned char> seenBy;   // small_: the parts of small houses, and the team each belongs to
    bool Alone(const Links& l, int s, V3 feet) const   // a building in one model that joins no other over his floor (a monument, a chimney), and he is not in it: as what is no part of a building
    {
        for (int e = l.near1[s]; e < l.near1[s + 1]; ++e) if (const int j = l.nears[e]; l.is[j] & Links::kPiece && l.obj[j].flags & kBuild && l.frameOf[j] < 0 && l.span[j].high > line) return false; const CutObj& o = l.obj[s]; return std::fabs(feet.x - o.mid[0]) > Reach(o, { 1, 0, 0 }) || std::fabs(feet.y - o.mid[1]) > Reach(o, { 0, 1, 0 });
    }
    bool Small(const Links& l, int s, V3 feet)   // all that hangs together with s: one storey, no wider than kSmallHouse either way; and he is not in it. Its parts are then in some_
    {
        float x0 = 1e9f, y0 = 1e9f, z0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z1 = -1e9f; bool small = true; seenBy.resize(l.n, 0); some_.clear(); some_.push_back(s); seenBy[s] = 1;
        for (size_t k = 0; k < some_.size() && small; ++k) { const int i = some_[k]; const CutObj& o = l.obj[i]; const float x = Reach(o, { 1, 0, 0 }), y = Reach(o, { 0, 1, 0 }); x0 = std::min(x0, o.mid[0] - x); x1 = std::max(x1, o.mid[0] + x); y0 = std::min(y0, o.mid[1] - y); y1 = std::max(y1, o.mid[1] + y); z0 = std::min(z0, l.span[i].low); z1 = std::max(z1, l.span[i].high); small = x1 - x0 <= kSmallHouse && y1 - y0 <= kSmallHouse && z1 - z0 <= kOneStorey;
            for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) if (const int j = l.nears[e]; !seenBy[j] && l.is[j] & Links::kPiece && l.obj[j].flags & kBuild && l.frameOf[j] < 0) { seenBy[j] = 1; some_.push_back(j); } }
        for (int i : some_) seenBy[i] = 0; return small && some_.size() > 1 && !(feet.x > x0 && feet.x < x1 && feet.y > y0 && feet.y < y1);
    }
    bool asks = false;   // the map of heights wants something cut, or he is inside. Else he is free, and nothing goes but what the last word takes, because it hides more than kHideMost of him
    std::vector<int> slight_; std::vector<unsigned char> mine; int seen_ = 0;   // seen_: of how many places of the ground
    struct Team { uint64_t m[5] = {}, by[5] = {}, body = 0, hall = 0; int n[5] = {}, halls = 0; bool many = false, was = false, goes = false, whole = false, loose = false, open = false, free = false; bool Enough() const { if (free) return false; if (halls > 3 && Bits(hall) >= std::max(2.f, halls * (loose ? kHallOne - (was ? kHallBack : 0) : was ? kHallLess : kHallPart))) return true; if (loose) for (int k = 0; k < (was ? 5 : 1); ++k) if (n[k] && Bits(m[k] & ~body) >= std::max(3.f, n[k] * (was ? kGroundLess : kGroundOne))) return true; for (int k = 0; k < (was ? 5 : 1); ++k) { const int a = Of20(Bits(m[k] & body)), b = Bits(m[k] & (loose ? by[k] : ~body)), of = loose ? Bits(by[k]) : n[k]; if (was ? a >= 3 || (of && b >= std::max(2.f, of * (open ? kGroundPart * 0.6f : kGroundLess))) : a >= (many ? 2 : 6) || (of && b >= std::max(loose ? 2.f : 3.f, of * (open ? kGroundPart : kGroundOne)))) return true; } return false; } };   // things that go together or not at all; which of the places on him and round him they hide, seen from his own place and from four beside it. loose: no part of a building: of the ground only what lies right by him counts (by). free: nothing asks for a cut (asks): then nothing goes for its own sake; what hides him all the same is taken by the last word (Last), the worst first
    std::vector<unsigned char> stays; std::vector<int> team, starts; std::vector<Team> teams;   // stays, by number: chosen, but it hides nothing and holds to nothing that does: it stays whole, the map (3) is not to cut it either
    bool Shown(const Links& l, int i) const { const V3 w = l.ball[i].mid - sight.cam; const float z = -Dot(w, sight.dir), b = l.ball[i].r + (Was(i) ? kBeside + 300 : kBeside); return z > -b && std::fabs(Dot(w, sight.right)) < z * 0.177f + b && std::fabs(Dot(w, sight.up)) < z * 0.1f + b; }   // in the picture or close beside it. What is not has no reason to go
    bool Was(int i) const { return want[i] || (i < (int)giv.size() && giv[i] == 3 && !stays[i]); }
    bool Out(int i) const { return mark[i] || (giv[i] == 3 && !stays[i]); }
    // ---- before him, behind him ----
    // With In::given and behindStays. What lies as a whole farther from the camera than he does stays, whoever chose it (but the roof and the storeys over him while he is inside). A part of a building that reaches far to both sides of him is cut through at his plane: only what is nearer goes (Answer::leans)
    enum : unsigned char { kBefore, kBehind, kThrough }; std::vector<unsigned char> sideOf, sideWas, hidesHim, raised; std::vector<float> clearFor; float raise = 0, outFor = 100; V3 himAt = {}, toCam = {}, plane = {};   // plane: level, one long, towards the camera: square to the walls of the houses round him, so that a far wall which runs aslant through the picture is on the far side of him from end to end; without houses towards the camera itself
      // by thing. raised: it hides neither him nor the ground right round him, so it ends raise higher
    bool Through(int i) const { return i < (int)sideOf.size() && sideOf[i] == kThrough; }
    bool Behind(int i) const { return i < (int)sideOf.size() && sideOf[i] == kBehind && giv[i] == 4; }
    // A room seen aslant has two walls whose inside faces the camera. The plane through him keeps one from end to end; the other runs on past him towards the camera. It has a plane of its own, along its inner face: what lies beyond that is never between the camera and him, nor before the floor of his room. It stays where the wall is and does not go with him
    V3 plane2 = {}; float farAt = 0; bool hasFar = false; std::vector<unsigned char> beside;   // plane2: level, one long, square to plane, towards the camera; farAt: along it, of the world; beside: by thing: it is part of that wall or stands behind it, along the wall's length (what comes after its end is another house)
    bool Kept(int i, float x, float y) const { return (x - himAt.x) * plane.x + (y - himAt.y) * plane.y <= kThroughAt || (hasFar && i < (int)beside.size() && beside[i] && x * plane2.x + y * plane2.y <= farAt && x * plane.x + y * plane.y <= wallEnd + 16); }   // of a thing that is cut through this place stays
    static float First(const Links& l, int i, V3 from, V3 to)   // where the line meets it first, as a part of its way; 2: it does not
    {
        const CutObj& o = l.obj[i]; if (l.fine[i]) { const V3 w = from - Of(o.mid), v = to - from; float t0 = 0, t1 = 1, p[3], d[3]; for (int k = 0; k < 3; ++k) { p[k] = Dot(w, Of(o.axis[k])); d[k] = Dot(v, Of(o.axis[k])); const float h = o.half[k]; if (std::fabs(d[k]) < 1e-4f) { if (std::fabs(p[k]) > h) return 2; continue; } float a = (-h - p[k]) / d[k], b = (h - p[k]) / d[k]; if (a > b) std::swap(a, b); t0 = std::max(t0, a); t1 = std::min(t1, b); if (t0 > t1) return 2; } float best = 2; Lines(o, *l.fine[i], p, d, t0, t1, [&](float t) { best = std::min(best, t); return false; }); return best; }
        if (!Blocks(o, l.shape[i], from, to)) return 2; float a = 0, b = 1; for (int k = 0; k < 9; ++k) { const float m = (a + b) / 2; if (Blocks(o, l.shape[i], from, from + (to - from) * m)) b = m; else a = m; } return b;
    }
    void Far(const Links& l, const In& in, V3 feet, V3 c)
    {
        const bool had = hasFar; const V3 was = plane2; hasFar = false; beside.assign(l.n, 0); if (!behindStays.load() || Dot(plane, c) > 0.99999f) return; V3 n = { -plane.y, plane.x, 0 }; if (Dot(n, c) < 0) n = n * -1; const bool same = had && Dot(n, was) > 0.98f; if (Dot(n, c) < (same ? 0.04f : 0.12f)) return;   // (seen square on, both walls beside him are seen on edge)
        static const float high_[3] = { 130, 165, 200 };   /* over railings, a stage, counters, and under the ceiling */ const float reach = kFarWall, him = Dot(feet, n), at = Dot(feet, plane); struct Hit { float d; int i; }; std::vector<Hit> hits; std::vector<int> walls; int rays = 0;
        for (int i : l.live) { const CutObj& o = l.obj[i]; if (!(o.flags & kBuild) || o.flags & (kFrame | kMoves | kNever) || !(l.is[i] & Links::kPiece) || l.span[i].low > feet.z + 130 || l.span[i].high < feet.z + 150) continue; const V3 w = l.ball[i].mid - feet; if (std::hypot(w.x, w.y) < reach + 500 + l.ball[i].r) walls.push_back(i); }
        const auto first = [&](V3 from, V3 to, int& who) { float t = 2; for (int i : walls) if (const float a = First(l, i, from, to); a < t) { t = a; who = i; } return t; };
        for (int side : { 1, -1 }) for (int k = side > 0 ? 0 : 1; k <= 4; ++k) { const V3 p = feet + plane * (side * k * 100.f); int who = 0; if (k) { bool free = false; for (float z : high_) free = free || first(p - plane * (side * 100.f) + V3{ 0, 0, z }, p + V3{ 0, 0, z }, who) > 1; if (!free) break; }   // only from where he could go straight along: the next room has walls of its own
            for (float z : high_) { ++rays; const float t = first(p + V3{ 0, 0, z }, p + V3{ 0, 0, z } - n * reach, who); if (t <= 1 && t * reach > 12) hits.push_back({ him - t * reach, who }); } }
        const auto votes = [&](float d) { int k = 0; for (const Hit& h : hits) k += h.d > d - 26 && h.d < d + 6; return k; }; float best = 0; int most = 0; for (const Hit& h : hits) if (const int k = votes(h.d); k > most || (k == most && h.d > best)) { most = k; best = h.d; }   // the wall most of them meet: a window or a niche lies a little deeper
        if (most * 4 < rays) most = 0; bool held_ = false; if (same) { const int k = votes(wallAt); const bool on = him > wallAt + 12 && him < wallAt + reach && at < wallEnd; if (k > 1 && k * 2 >= most) held_ = true, nextAt = kNone; else if (on && most < 4) held_ = true; else if (on) { if (nextAt >= kNone || std::fabs(best - nextAt) > 26) { nextAt = best; nextFrom = feet; } const V3 w = feet - nextFrom; held_ = Dot(w, w) < kNextFar * kNextFar; } } if (held_) best = wallAt; else { nextAt = kNone; if (most < 4) return; }   // the one it had stays until another has won for a stretch of his way: past a door, a pillar, a piece of a partition the rays meet something else for a moment
        hasFar = true; plane2 = n; wallAt = best; const float gap = him - best; farAt = best + (gap >= 64 ? 40.f : gap >= 32 ? 8.f : 2.f);   // what sticks out of the wall a little (pillars, sills, boards) belongs to it
        const auto along = [&](int i) { return Dot(l.ball[i].mid, plane); }; const auto over_ = [&](int i) { return in.inside && l.span[i].low > feet.z + 130; }; queue.clear(); wallEnd = at; const auto put = [&](int i) { beside[i] = 1; queue.push_back(i); wallEnd = std::max(wallEnd, std::min(along(i) + Reach(l.obj[i], plane), at + 2000)); }; for (const Hit& h : hits) if (!beside[h.i] && h.d > best - 26 && h.d < best + 6) put(h.i);
        for (size_t k = 0; k < queue.size(); ++k) for (int e = l.near1[queue[k]]; e < l.near1[queue[k] + 1]; ++e) { const int j = l.nears[e]; const CutObj& o = l.obj[j]; if (beside[j] || !(o.flags & kBuild) || o.flags & (kFrame | kMoves | kNever) || !(l.is[j] & Links::kPiece) || l.span[j].high < feet.z + 60 || l.span[j].low > feet.z + 130) continue; const float m = Dot(l.ball[j].mid, n), r = Reach(o, n); if (m - r < farAt + 8 && m + r > best - 40 && along(j) - Reach(o, plane) < at + 2000) put(j); }   // how far the wall runs: from piece to piece along its line
        const auto covers = [&](int i) { const Net him_ = BodyOf(feet, { -c.y, c.x, 0 }); const V3 cam = Of(in.camera); int hit = 0; for (int q = 0; q < him_.body; ++q) { const float t = First(l, i, him_.p[q], cam); if (t > 1) continue; const V3 at_ = him_.p[q] + (cam - him_.p[q]) * t; hit += Dot(at_, n) <= farAt && Dot(at_, plane) <= wallEnd + 16; } if (hit >= 2) beside[i] = 0; return hit >= 2; };   // what of it would stay there is before him all the same: a roof high up, far before him
        for (int i : l.live) { const CutObj& o = l.obj[i]; if (over_(i)) { beside[i] = 0; continue; } if (!beside[i] && along(i) - Reach(o, plane) < wallEnd + 16) beside[i] = 1; if (!beside[i] || sideOf[i] != kBefore) continue; const float m = Dot(l.ball[i].mid, n), r = Reach(o, n); if (m + r <= farAt || (r <= kBothSides && m <= best)) { if (!hidesHim[i]) sideOf[i] = kBehind; /* (a board of that wall may stand before him) */ } else if (r > kBothSides && m - r < farAt - 8 && o.flags & kBuild && !(o.flags & (kFrame | kMoves | kNever)) && !(hidesHim[i] && covers(i))) { sideOf[i] = kThrough; if (raise > 0) raised[i] = 1; } }
    }
    WallStays FarSlab() const { WallStays s; s.to[0] = plane2.x; s.to[1] = plane2.y; s.at = farAt; s.high = leanHigh; const float way = plane.y * plane2.x - plane.x * plane2.y; if (way > 0) s.end = wallEnd + 16; else s.from = -(wallEnd + 16); return s; }
    float wallAt = 0, wallEnd = 0, nextAt = kNone; V3 nextFrom = {};   // of the wall itself: along plane2, and where it ends towards the camera, along plane
    bool CutsBehind(const Links& l, const In& in, int i) const   // would the map of heights take some of it behind him? Else it is left to the map, which spares what of it stands far to the side
    {
        if (!in.map) return true; const CutObj& o = l.obj[i]; const float x = Reach(o, { 1, 0, 0 }), y = Reach(o, { 0, 1, 0 }); for (int v = 0; v < 12; ++v) for (int u = 0; u < 12; ++u) { const float a = o.mid[0] + x * ((u + 0.5f) / 6 - 1), b = o.mid[1] + y * ((v + 0.5f) / 6 - 1); if (Kept(i, a, b) && in.map->At(a, b) < l.span[i].high - 8) return true; } return false;
    }
    V3 Plane(const Links& l, V3 feet, V3 c) const
    {
        struct Way { float at, x, y, sum; }; std::vector<Way> ways; float all = 0; const auto near_ = [](float a, float b) { const float d = std::fabs(a - b); return std::min(d, 1.5707963f - d) < 0.06f; };   // how the houses stand: those within 3 degrees of each other together
        for (int i : l.live) { const CutObj& o = l.obj[i]; if (!(o.flags & kBuild) || o.flags & (kFrame | kMoves | kNever) || !(l.is[i] & Links::kPiece) || l.span[i].low > feet.z + 130 || l.span[i].high < feet.z + 60) continue; const V3 w = l.ball[i].mid - feet; if (std::hypot(w.x, w.y) > kHouses + l.ball[i].r) continue;
            int a = 0; for (int k = 1; k < 3; ++k) if (std::fabs(o.axis[k][2]) > std::fabs(o.axis[a][2])) a = k; const int e = a == 0 ? 1 : 0, f = a == 2 ? 1 : 2, u = o.half[e] > o.half[f] ? e : f; if (o.half[u] < 48) continue; const float p = std::fabs(Dot(w, Of(o.axis[e]))) - o.half[e], q = std::fabs(Dot(w, Of(o.axis[f]))) - o.half[f], far_ = std::hypot(std::max(0.f, p), std::max(0.f, q)); if (far_ > kHouses) continue;
            const float s = std::min(o.half[u], 1200.f) * (far_ <= 0 && std::min(o.half[e], o.half[f]) > 100 ? 4.f : 1.f) * (1 - far_ / (kHouses * 1.1f)), t = std::atan2(o.axis[u][1], o.axis[u][0]), m = std::fmod(t + 6.2831853f, 1.5707963f); all += s; Way* to = nullptr; for (Way& v : ways) if (near_(v.at, m)) { to = &v; break; } if (!to) { ways.push_back({ m, 0, 0, 0 }); to = &ways.back(); } to->x += s * std::cos(4 * t); to->y += s * std::sin(4 * t); to->sum += s; }
        const auto held_ = [&](V3 n) { return Dot(plane, plane) > 0.5f && std::max(std::fabs(Dot(n, plane)), std::fabs(n.x * plane.y - n.y * plane.x)) > 0.9986f; }; const Way* best = nullptr; float most = 0; bool same = false; for (const Way& v : ways) { const float t = std::atan2(v.y, v.x) / 4; const bool h = held_({ std::cos(t), std::sin(t), 0 }); const float w = v.sum * (h ? 1.6f : 1.f); if (w > most) { most = w; best = &v; same = h; } }
        if (!best || best->sum < (same ? 0.25f : 0.4f) * all) return c; const float t = std::atan2(best->y, best->x) / 4; V3 to = c; most = -1; for (int k = 0; k < 4; ++k) { const V3 n = { std::cos(t + k * 1.5707963f), std::sin(t + k * 1.5707963f), 0 }; const float d = Dot(n, c) + (Dot(n, plane) > 0.98f ? 0.1f : 0.f); if (d > most) { most = d; to = n; } } return Dot(to, plane) > 0.9986f ? plane : to;   // (between two it stays with the one it had: as long as the same houses are round him it does not turn)
    }
    void Sides(const Links& l, const In& in, V3 feet, V3 cam, V3 c, V3 r, float rise)
    {
        himAt = feet; toCam = c; plane = Plane(l, feet, c); sideWas.swap(sideOf); sideWas.resize(l.n, kBefore); clearFor.resize(l.n, 0.f); sideOf.assign(l.n, kBefore); hidesHim.assign(l.n, 0); const bool stays_ = behindStays.load() != 0; raise = std::max(0.f, restHigh.load() - kBase); raised.resize(l.n, 0); if (raise <= 0) std::fill(raised.begin(), raised.end(), (unsigned char)0); if (!stays_ && raise <= 0) return; Net him = BodyOf(feet, r); him.Close(); const Cone cone(him, cam); queue.clear();
        for (int i : l.live) { const CutObj& o = l.obj[i]; const V3 w = l.ball[i].mid - feet; if (std::sqrt(Dot(w, w)) > 6000 + l.ball[i].r) { raised[i] = 0; if (stays_ && Dot(w, c) + Reach(o, c) <= kBehindMore) sideOf[i] = kBehind; continue; } const float at = Dot(w, c), deep = Reach(o, c), side = std::max(0.f, std::fabs(Dot(w, r)) - Reach(o, r)); const bool was = Was(i), over = (was ? outFor < 1 : in.inside) && l.span[i].low > (was ? std::min(own, feet.z) : feet.z) + 130;   /* (on a flight of stairs his feet pass that height; what is away waits for his floor) */
            if (stays_ && !over) { const float at2 = Dot(w, plane), deep2 = Reach(o, plane), front_ = std::min(at + deep, at2 + deep2), rear = at2 - deep2; const bool hides = front_ > kThroughAt && cone.Meets(l.ball[i]) && [&] { int hit = 0; for (int q = 0; q < him.n; ++q) hit += Blocks(o, l.shape[i], him.p[q], cam); return hit >= 2; }(); hidesHim[i] = hides;   /* (a thin wall a hand before him does; Far asks too) */
                const bool wide = deep2 > kBothSides && (o.flags & kBuild || (deep2 > 400 && !(o.flags & (kLeaf | kRock | kLand)) && !(l.is[i] & (Links::kGround | Links::kStill)))) && !(o.flags & (kFrame | kMoves | kNever)); clearFor[i] = was && front_ <= kThroughAt ? clearFor[i] + in.dt * (front_ <= -kClear ? 4 : 1) : 0;
                // What is away or cut comes back when it has been behind him for a moment, or is well behind him for half of one: he may turn round at once, and it would be there and gone. What stays goes the moment it is nearer than he or hides him
                if (was) { if (clearFor[i] >= kMoment || (sideWas[i] == kThrough && leanHigh > kLeanUp && at2 + deep2 <= kThroughAt)) sideOf[i] = kBehind;   /* (of what is cut through all is to be seen by then) */ else if (wide && rear < kThroughAt - (sideWas[i] == kThrough ? 0 : 64)) sideOf[i] = kThrough; }
                else if (front_ <= kThroughAt) sideOf[i] = kBehind; else if (at + deep <= kBehindMore + kBehindSide * std::max(0.f, side - 100) || at2 + deep2 <= kBehindMore || (deep2 <= kBothSides && (at <= kBehindMore + kBehindSide * std::max(0.f, side - 100) || at2 <= kBehindMore))) { if (!hides) sideOf[i] = kBehind; } else if (wide && rear < kThroughAt - 8) sideOf[i] = kThrough; }
            if (raise > 0) { const float may = side > kNextTo + 30 ? 1e9f : (at - deep - kNextTo) * rise; raised[i] = !(was && !raised[i]) /* what is low stays low until he stands (Thinker) or it was whole again */ && o.flags & kBuild && !(o.flags & (kFrame | kMoves)) && (sideOf[i] == kThrough || (!foot[i] && may >= kBase + raise - (raised[i] ? 24.f : 0.f)));   /* (of the hall he is in its pews and a raised floor stay; Lower asks whether that hides him) */ if (!raised[i] && l.is[i] & Links::kPiece && o.flags & kBuild && Linker::Wall(o)) queue.push_back(i); } }
        if (raise <= 0) return; const auto flat = [&](int i) { const CutObj& o = l.obj[i]; int a = 0; for (int k = 1; k < 3; ++k) if (std::fabs(o.axis[k][2]) > std::fabs(o.axis[a][2])) a = k; const int e = a == 0 ? 1 : 0, f = a == 2 ? 1 : 2; return Of(o.axis[o.half[e] < o.half[f] ? e : f]); };   // through the wall
        for (size_t k = 0; k < queue.size(); ++k) { const int i = queue[k]; const V3 n = flat(i); for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) if (const int j = l.nears[e]; raised[j] && Linker::Wall(l.obj[j]) && std::fabs(Dot(flat(j), n)) > 0.97f && std::fabs(Dot(l.ball[j].mid - l.ball[i].mid, n)) < 48) { raised[j] = 0; queue.push_back(j); } }   // one height for all of a wall: the lowest
    }
    // What ends higher and hides somebody all the same goes down as the others do
    void Lower(const Links& l, const In& in, V3 cam)
    {
        if (raise <= 0) return; for (int i : gone) if (raised[i] && cutAt[i] > kBare) { if (want[i] && i < (int)stump.size() && stump[i] > cutAt[i] && stump[i] <= Base(i) + 2 * kBase) cutAt[i] = stump[i];   /* his floor sinks a little: not up and down with it */ bool down = cones[0].Meets(l.ball[i]) && [&] { int n = 0; for (int q = 0; q < self.body; ++q) n += Meets(l, in, i, self.p[q], cam, kNone) == 2; return n >= 2; }(); for (int k = 0; k < in.otherN && !down; ++k) { int n = 0; const Net& o = nets[k * 5]; if (cones[5 + k * 5].Meets(l.ball[i])) for (int q = 0; q < o.n; ++q) n += Meets(l, in, i, o.p[q], cam, kNone) == 2; down = n >= 3; } if (down) { raised[i] = 0; cutAt[i] = Through(i) ? std::max(Base(i), l.span[i].low) : Base(i); } }
    }
    // ---- his floor ----
    // Nothing under it goes: what lies under it stays, what rises over it ends kBase over it. own: its height. On a flight of stairs it is the lower floor until he is nearly up: one change a flight, and nothing that is kept can reach over his chest. In the open: his own height, in steps
    float own = kNone, line = kBare, stand = kBare; float Base(int i) const { const bool low = i < (int)lower.size() && lower[i]; return (foot[i] ? std::max(line, stand) : line) - (low ? kBase - kBaseNear : 0) + (!low && i < (int)raised.size() && raised[i] ? raise : 0); }   /* where i ends at the least; what still hid him from there, a little lower (Low_) */ bool Beneath(const Links& l, int i) const { return l.span[i].low < own - kUnderFoot && l.span[i].high <= line + 8; }
    bool Ends(const Links& l, int i) const { const CutObj& o = l.obj[i]; const float low = l.span[i].low, high = l.span[i].high; return low < own - kUnderFoot && !(o.flags & kLeaf) && (o.flags & (kBuild | kFrame) || (low + high) / 2 < own || (l.is[i] & Links::kPiece && Linker::Wall(o) && std::min({ o.half[0], o.half[1], o.half[2] }) < 24)); }   // a tree or a car that stands lower goes whole when most of it rises over his floor: no stumps of those
    float Floor(const In& in)   // may be called before Make, with the same In
    {
        const V3 feet = Of(in.feet); Around(in, feet, kWideSeen + kSlackWide); const float d = feet.z - own; const int n = (int)around.size(); const auto near_ = [&](float z, float w) { int k = 0; for (const V3& p : around) k += std::fabs(p.z - 12 - z) <= w; return k; };
        const auto common = [&](float low, float high, float w, int& most) { most = 0; float at = feet.z; for (const V3& p : around) if (const float z = p.z - 12; z > low && z < high && z != at) if (const int k = near_(z, w); k > most) { most = k; at = z; } return at; }; const int some_ = std::max(8, n * 3 / 20); int most;   // the height at which most of the floor round him lies
        if (d >= -40 && d <= 40) {} else if (!in.hasFloor || n < 12 || d > 300 || d < -600) own = feet.z; else if (near_(feet.z, 28) >= some_) own = common(feet.z - 28, feet.z + 28, 4, most); else if (d < 0) { const float at = common(-kNone, feet.z + 8, 12, most); own = most >= some_ ? at : feet.z; }
        // Both heights are held, or every wall that ends there would go up and down with him over uneven ground. line: until his floor is another one by a step. stand, where what he stands on ends: over a bump or a kerb it stays, or the whole row of walls that carries his floor would come along
        if (std::fabs(own + kBase - line) >= kSameLine) line = own + kBase; const float to = std::max(line, feet.z + kBase); if (stand < std::max(line, feet.z + kStandLess) || stand > to + kStandMore) stand = to;
        return line;
    }
    // ---- what may start a removal ----
    struct Sight_ { V3 cam, dir, right, up; float far_ = 1, feet = 0; } sight; std::vector<unsigned char> fills; std::vector<unsigned> filled; std::vector<float> frameTop; std::vector<int> waiting;   // fills: of 64, how much of its box a thing fills, seen along each of its three sides, and how wide it is along its length (in 4 units). filled: from which shape (Links::cast). frameTop: of each scaffold the highest part
    float LookOf(const Links& l, int i)   // how large its silhouette is, as if it stood where he stands: times his own. Fills in fills
    {
        const CutObj& o = l.obj[i]; unsigned char* f = &fills[i * 4]; if (filled[i] != l.cast[i])
        {
            const Shape s = o.flags & kFrame ? l.shape[i].Whole() : l.shape[i]; filled[i] = l.cast[i]; bool m[3][8][8] = {}; for (int z = 0; z < 8; ++z) for (int c = 0; c < 64; ++c) if (s.bit[z] >> c & 1) { const int x = c & 7, y = c >> 3; m[0][y][z] = m[1][x][z] = m[2][x][y] = true; }
            for (int k = 0; k < 3; ++k) { int n = 0; for (auto& r : m[k]) for (bool q : r) n += q; f[k] = (unsigned char)n; }
            const int k = Linker::Longest(o), a = k == 0 ? 1 : 0, c = k == 2 ? 1 : 2; float w[8] = {}; for (int q = 0; q < 8; ++q) { int na = 0, nc = 0; for (int e = 0; e < 8; ++e) { na += k > a ? m[c][e][q] : m[c][q][e]; nc += k > c ? m[a][e][q] : m[a][q][e]; } w[q] = std::max(na * o.half[a], nc * o.half[c]) / 4; } std::sort(w, w + 8); f[3] = (unsigned char)std::min(255.f, w[5] / 4);
        }
        float area = 0; for (int k = 0; k < 3; ++k) area += o.half[(k + 1) % 3] * o.half[(k + 2) % 3] * std::fabs(Dot(Of(o.axis[k]), sight.dir)) * f[k] / 16.f; const float near_ = sight.far_ / std::max(200.f, Dot(sight.cam - Of(o.mid), sight.dir)); return area * near_ * near_ / 5160;
    }
    // A thing placed as one reference of many small parts (a duct, a stack of crates): the parts that touch each other count as one thing. Not of buildings and scaffolds, those have their own ways
    struct Lump { std::vector<int> parts; float top, wide, look; }; std::vector<Lump> lumps; std::vector<int> lumpOf;   // look: this plan's, < 0: not asked yet
    void Lumps(const Links& l)
    {
        lumps.clear(); lumpOf.assign(l.n, -1); const auto one = [&](int i) { return l.obj[i].ref && !(l.obj[i].flags & (kBuild | kFrame | kNever | kLeaf)) && !(l.is[i] & Links::kStill); };   // (the trees of a group each go by themselves)
        for (int s : l.live) { if (lumpOf[s] >= 0 || !one(s)) continue; Lump u; u.top = -1e9f; u.look = -1; const int number = (int)lumps.size(); u.parts.push_back(s); lumpOf[s] = number; const auto add = [&](int j) { if (lumpOf[j] < 0 && l.obj[j].ref == l.obj[s].ref && one(j)) { lumpOf[j] = number; u.parts.push_back(j); } };
            for (size_t k = 0; k < u.parts.size(); ++k) { const int i = u.parts[k]; for (int e = l.first[i]; e < l.first[i + 1]; ++e) add(l.holds[e]); for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) add(l.bys[e]); for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) add(l.nears[e]); }
            if (u.parts.size() < 3) { for (int i : u.parts) lumpOf[i] = -2; continue; }
            float a[3] = { 1e9f, 1e9f, 1e9f }, b[3] = { -1e9f, -1e9f, -1e9f }; for (int i : u.parts) { const CutObj& o = l.obj[i]; for (int k = 0; k < 3; ++k) { const float r = Reach(o, { k == 0 ? 1.f : 0.f, k == 1 ? 1.f : 0.f, k == 2 ? 1.f : 0.f }); a[k] = std::min(a[k], o.mid[k] - r); b[k] = std::max(b[k], o.mid[k] + r); } u.top = std::max(u.top, l.top[i]); } float w[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }; std::sort(w, w + 3); u.wide = w[1]; lumps.push_back(std::move(u)); }
    }
    bool Starts(const Links& l, int i)
    {
        if (lumpOf[i] >= 0) { Lump& u = lumps[lumpOf[i]]; const bool was = Was(i); if (u.top <= sight.feet + kTall - (was ? kTallLess : 0) || u.wide < kSlim) return false; if (u.look < 0) { u.look = 0; for (int j : u.parts) u.look += LookOf(l, j); } return u.look >= kLargeSize * (was ? kLargeLess : 1); }

        const bool was = Was(i); const float least = sight.feet + kTall - (was ? kTallLess : 0); if (const int g = l.frameOf[i]; g >= 0 && l.firstF[g + 1] - l.firstF[g] > 2) return frameTop[g] > least; if (l.top[i] <= least) return false; if (l.obj[i].flags & kBuild && (l.is[i] & Links::kPiece || l.of1[i] < l.of1[i + 1])) return true;   // a part of a building is as large as the building
        if (LookOf(l, i) < kLargeSize * (was ? kLargeLess : 1) || fills[i * 4 + 3] * 4 < kSlim) { slight_.push_back(i); return false; } if (l.is[i] & Links::kFlat && l.span[i].high - l.span[i].low < 12) for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) if (l.is[l.bys[e]] & Links::kFlat) return false;   // rubbish and rubble on a floor
        return true;
    }
    // To something that goes for a reason of its own: that holds it, or it is let into it, hangs on it or is a small part of it; and nothing that stays carries it: the ground, or a top under it on which at least half of its foot stands that is carried at all. To touch something at the side is not to be carried. A big part of a building is never attached: it needs a reason of its own
    const In* now = nullptr; float FloorAt(float x, float y, float most) const { if (!now || !now->hasFloor) return -kNone; const int a = (int)std::floor((x - now->floorX) / 64), b = (int)std::floor((y - now->floorY) / 64); if (a < 0 || b < 0 || a >= In::kFloors || b >= In::kFloors) return -kNone; const float h = now->floor[b * In::kFloors + a]; return h <= most ? h : -kNone; }   // now: this plan's
    bool Attached(const Links& l, int i) const
    {
        const CutObj& o = l.obj[i]; if (!(o.flags & (kBuild | kFrame))) return false;   // touching is no reason: what nothing carries any more goes in the second pass (Loose)
        if (l.is[i] & Links::kPiece && (o.flags & kBuild || l.span[i].high <= sight.feet + kTall - (Was(i) ? kTallLess : 0))) return false;
        const bool upright = o.flags & kBuild || (std::min({ o.half[0], o.half[1], o.half[2] }) < 12 && l.span[i].high - l.span[i].low > 100 && !Linker::Slender(o));   // a door leaf, a sign, ivy: it stands on the ground, but the wall holds it
        if (!upright && (l.is[i] & Links::kGround || (l.is[i] & Links::kPiece && FloorAt(o.mid[0], o.mid[1], l.span[i].low + 24) > l.span[i].low - 20))) return false; bool by = false; float stay = 0, go = 0; const float x = std::max(4.f, Reach(o, { 1, 0, 0 })), y = std::max(4.f, Reach(o, { 0, 1, 0 }));
        const auto held_ = [&](int j) { if (!j) return; by = by || Own(j); const CutObj& q = l.obj[j]; if (upright || l.top[j] > l.span[i].low + 24 || l.top[j] < l.span[i].low - 40) return; const float a = std::min(o.mid[0] + x, q.mid[0] + Reach(q, { 1, 0, 0 })) - std::max(o.mid[0] - x, q.mid[0] - Reach(q, { 1, 0, 0 })), b = std::min(o.mid[1] + y, q.mid[1] + Reach(q, { 0, 1, 0 })) - std::max(o.mid[1] - y, q.mid[1] - Reach(q, { 0, 1, 0 })); if (a > 0 && b > 0) (Out(j) ? go : stay) += a * b; };
        for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) held_(l.bys[e]); for (int e = l.first2[i]; e < l.first2[i + 1]; ++e) held_(l.beside[e]); for (int e = l.of1[i]; e < l.of1[i + 1]; ++e) held_(l.of[e]); return (by && (stay <= 0 || stay < go)) || Own(l.other[i]) || Own(l.tied[i]);   // (a wire goes when either end does)
    }
    bool Own(int i) const { return i && (rest[i] == 0 || links->obj[i].flags & kBuild) && Out(i); }
    bool With(const Links& l, int i) const   // a smaller part of a building: something of that building goes that it holds to, or all that it carries does
    {
        if (l.is[i] & Links::kPiece) { if (l.span[i].high <= sight.feet + kTall - (Was(i) ? kTallLess : 0)) return false; for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) if (const int j = l.nears[e]; Out(j) && !(l.is[j] & Links::kFlat) && l.ball[j].r > 0.5f * l.ball[i].r) return true; return false; }
        for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) if (Out(l.bys[e])) return true; for (int e = l.first2[i]; e < l.first2[i + 1]; ++e) if (Out(l.beside[e])) return true; for (int e = l.of1[i]; e < l.of1[i + 1]; ++e) if (Out(l.of[e])) return true;
        bool all = l.load1[i] < l.load1[i + 1]; for (int e = l.load1[i]; e < l.load1[i + 1] && all; ++e) all = Out(l.load[e]); return all;
    }
    // What belongs to a thing that went, goes. The small rest of a scaffold, its feet and planks, when what it was joined to is gone; but not the plank under him or close by, it is his way. A door as its gate; without a gate as the walls beside it when all of them go, down to the highest of their rests
    void Belongs(const Links& l, V3 feet)
    {
        kinOf.assign(l.n, 0); const auto size = [&](int i) { return l.ball[i].r * l.ball[i].r; }; for (int k = 0; k + 1 < (int)l.firstF.size(); ++k) { float out = 0; for (int e = l.firstF[k]; e < l.firstF[k + 1]; ++e) if (mark[l.frames[e]]) out += size(l.frames[e]); if (out <= 0) continue;
            for (int e = l.firstF[k]; e < l.firstF[k + 1]; ++e) { const int s = l.frames[e]; if (mark[s] || kinOf[s]) continue; queue.clear(); queue.push_back(s); kinOf[s] = 1; float left = 0; bool was = false, by = false, stay = false;
                for (size_t q = 0; q < queue.size(); ++q) { const int i = queue[q]; const CutObj& o = l.obj[i]; left += size(i); was = was || want[i]; stay = stay || Fixed(i) || l.is[i] & Links::kStill || (l.is[i] & Links::kPiece && std::min(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })) > 40 && l.span[i].low < feet.z + kLow && std::hypot(std::max(0.f, std::fabs(o.mid[0] - feet.x) - Reach(o, { 1, 0, 0 })), std::max(0.f, std::fabs(o.mid[1] - feet.y) - Reach(o, { 0, 1, 0 }))) < (was ? kWayUp : kWayUp + 48)); for (int d = l.kin1[i]; d < l.kin1[i + 1]; ++d) { const int j = l.kin[d]; if (mark[j]) by = true; else if (!kinOf[j]) { kinOf[j] = 1; queue.push_back(j); } } }
                if (by && !stay && left <= out * (was ? 0.35f : 0.25f)) for (int i : queue) Take(i, kOver); } }
        for (int i : l.live) if (l.obj[i].flags & kMoves && l.kin1[i] < l.kin1[i + 1] && !Fixed(i) && !(l.is[i] & Links::kStill)) { bool gate = false, all = true; float at = kBare; for (int e = l.kin1[i]; e < l.kin1[i + 1]; ++e) gate = gate || l.obj[l.kin[e]].flags & kMoves; for (int e = l.kin1[i]; e < l.kin1[i + 1]; ++e) { const int j = l.kin[e]; if (gate && !(l.obj[j].flags & kMoves)) continue; all = all && mark[j]; if (mark[j]) at = std::max(at, cutAt[j]); }
            if (!all || (mark[i] && cutAt[i] <= at) || l.span[i].high <= std::max(at, feet.z + kFloor)) continue; Take(i, kOver, at); }
    }
    std::vector<unsigned char> kinOf;
    // What he stands on, and what carries that (of a building, or right under him): whoever chose it, it never goes, it ends at line, or kBase over his feet where he is on his way up
    std::vector<unsigned char> foot, stoodOn; float ownThen = kNone; std::vector<int> footing;   // stoodOn: at the last plan; it stays his footing until he is kOffFoot from it
    std::vector<V3> steps; bool Steps(const Links& l, int i) const { for (const V3& p : steps) if (!Blocks(l.obj[i], l.shape[i], p + V3{ 0, 0, 32 }, p + V3{ 0, 0, 110 }) && Bears(l, i, p)) return true; return false; }   // steps: where he can be in a moment. Does he walk on it there
    static float LandAt(const Links& l, float x, float y)   // the height of the landscape, kBare where it is not known
    {
        const int cx = Linker::Cell(x, 4096), cy = Linker::Cell(y, 4096); const auto e = l.tiles.find(Linker::Key(cx, cy)); if (e == l.tiles.end() || !e->second->land) return kBare; const float u = (x - cx * 4096.f) / 128, v = (y - cy * 4096.f) / 128; const int i = std::clamp((int)u, 0, 31), j = std::clamp((int)v, 0, 31); const float a = u - i, b = v - j; const auto& h = e->second->h; return (h[j][i] * (1 - a) + h[j][i + 1] * a) * (1 - b) + (h[j + 1][i] * (1 - a) + h[j + 1][i + 1] * a) * b;
    }
    static bool Bears(const Links& l, int i, V3 p)   // does it carry him at this place. A rock only where it comes out of the landscape
    {
        const float low = l.obj[i].flags & kRock ? std::max(p.z - 40, LandAt(l, p.x, p.y) + 4) : p.z - 40; return low < p.z + 24 && Blocks(l.obj[i], l.shape[i], p + V3{ 0, 0, 24 }, { p.x, p.y, low });
    }
    void Footing(const Links& l, const In& in, V3 feet)
    {
        steps.clear(); if (in.hasFloor) for (int y = 0; y < In::kFloors; ++y) for (int x = 0; x < In::kFloors; ++x) { const V3 p = { in.floorX + (x + 0.5f) * 64, in.floorY + (y + 0.5f) * 64, in.floor[y * In::kFloors + x] }; if (p.z < 1e8f && std::fabs(p.z - feet.z) < 80 && std::hypot(p.x - feet.x, p.y - feet.y) < kSoonFoot) steps.push_back(p); }
        stoodOn.resize(l.n, 0); foot.assign(l.n, 0); footing.clear(); for (size_t k = 0; k < l.live.size(); ++k) { const float x = l.bx[k] - feet.x, y = l.by[k] - feet.y, b = l.br[k] + (stoodOn[l.live[k]] ? kOffFoot : kSoonFoot); if (x * x + y * y > b * b) continue; const int i = l.live[k]; if (l.obj[i].flags & (kNever | kNoTouch | kLeaf) || (l.obj[i].flags & kFrame && !(l.is[i] & Links::kPiece)) || l.span[i].low > feet.z + 24 || l.span[i].high < feet.z - 40) continue; for (int q = 0; q < 5 && !foot[i]; ++q) { const V3 p = feet + V3{ q == 1 ? 16.f : q == 2 ? -16.f : 0.f, q == 3 ? 16.f : q == 4 ? -16.f : 0.f, 0 }; if (Bears(l, i, p)) { foot[i] = 1; footing.push_back(i); } } if (!foot[i] && stoodOn[i] && std::fabs(own - ownThen) < 100 && Away(l.obj[i], feet) < kOffFoot) { foot[i] = 1; footing.push_back(i); } if (!foot[i] && Away(l.obj[i], feet) < kSoonFoot && !(l.obj[i].flags & (kMoves | kRock)) && Steps(l, i)) foot[i] = 2; }
        std::fill(stoodOn.begin(), stoodOn.end(), 0); for (int i : footing) stoodOn[i] = 1; ownThen = own;
        for (size_t k = 0; k < footing.size(); ++k) { const int i = footing[k]; const auto too = [&](int j) { if (foot[j] != 1 && l.span[j].low < std::min(feet.z, l.span[i].low - 12) && !(l.obj[j].flags & (kNever | kNoTouch | kLeaf)) && (l.obj[j].flags & (kBuild | kFrame) || (!(l.is[i] & Links::kGround) && l.is[j] & Links::kPiece && l.ball[j].r > l.ball[i].r * 0.5f) || Blocks(l.obj[j], l.shape[j], feet, feet - V3{ 0, 0, 400 }))) { foot[j] = 1; footing.push_back(j); } }; for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) too(l.bys[e]); for (int e = l.post1[i]; e < l.post1[i + 1]; ++e) too(l.posts[e]); }
    }
    void Take(int i, Why w)
    {
        if (!giv.empty()) { const Links& l = *links; const float least = Base(i); if (Behind(i) || Beneath(l, i) || ((foot[i] || (i < (int)raised.size() && raised[i])) && l.span[i].high <= least + 8)) return; if (cutAt[i] > kBare || foot[i] || Ends(l, i)) cutAt[i] = std::max(cutAt[i], least); if (Through(i)) cutAt[i] = std::max({ cutAt[i], least, l.span[i].low }); } if (!mark[i]) { mark[i] = w; gone.push_back(i); }
    }
    void Take(int i, Why w, float at) { cutAt[i] = at; Take(i, w); }   // down to a height

    void Fresh(int i)   // number i is nothing now, or something new (Lives): all that is kept by number from one Make to the next
    {
        const size_t k = i; if (k < okLate.size()) okLate[k] = kNone; if (k < want.size()) { want[k] = why[k] = 0; rest[k] = kNone; } if (k < late.size()) { late[k] = 0; from[k] = {}; alone[k] = 0; } if (k < stump.size()) stump[k] = kBare; if (k < stays.size()) stays[k] = 1; if (k < mapped.size()) mapped[k] = 0; if (k < sure.size()) { sure[k] = 0; sureLate[k] = 0; } if (k < lower.size()) { lower[k] = 0; lowerLate[k] = 0; } if (k < wentFor.size()) wentFor[k] = part[k] = early[k] = 0; if (k < stoodOn.size()) stoodOn[k] = 0; if (k < giv.size()) giv[k] = 0; if (k < raised.size()) raised[k] = 0; if (k < sideOf.size()) sideOf[k] = kBefore; if (k < clearFor.size()) clearFor[k] = 0;
    }
    void Make(const std::shared_ptr<const Links>& links_, const In& in)
    {
        if (!links_) return; const Links& l = *links_; const int n = l.n; const bool other = links != links_;
#ifdef OBJPLAN_TIME
        double since_ = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
        if (other) { Lumps(l); links = links_; want.resize(n, 0); why.resize(n, 0); rest.resize(n, kNone); late.resize(n, 0); from.resize(n); alone.resize(n, 0); lives.See(l, [&](int i) { Fresh(i); }); before.erase(std::remove_if(before.begin(), before.end(), [&](int i) { return !want[i]; }), before.end()); frayed.erase(std::remove_if(frayed.begin(), frayed.end(), [&](const std::pair<int, V3>& e) { return !want[e.first]; }), frayed.end()); wasBase.assign(1, -1); }
        const V3 feet = Of(in.feet), cam = Of(in.camera), away = cam - feet; const float flat = std::max(1.f, std::hypot(away.x, away.y)), rise = away.z / flat; const V3 c = { away.x / flat, away.y / flat, 0 }, r = { -c.y, c.x, 0 };
        const float far_ = std::sqrt(Dot(away, away)); const V3 dir = away * (1 / far_), up = { -c.x * dir.z, -c.y * dir.z, std::hypot(dir.x, dir.y) };
        mark.assign(n, 0); gone.clear();   // mark: Why, this time
        lowAs.assign(n, 0); if (want.size() < (size_t)n) want.resize(n, 0); if (!in.given && !giv.empty()) { giv.clear(); cutAt.clear(); wasCut.clear(); wasBase.assign(1, -1); } const auto never = [&](int i) { return (l.is[i] & Links::kStill) || Fixed(i) || l.span[i].high <= feet.z + kFloor || (in.given && Beneath(l, i)) || Low(l, i, feet, cam); };
        sight = { cam, dir, r, up, far_, feet.z }; if (fills.size() != (size_t)n * 4) { fills.resize((size_t)n * 4, 0); filled.resize(n, 0); } frameTop.assign(l.firstF.empty() ? 0 : l.firstF.size() - 1, -1e30f); for (size_t k = 0; k < frameTop.size(); ++k) for (int e = l.firstF[k]; e < l.firstF[k + 1]; ++e) frameTop[k] = std::max(frameTop[k], l.top[l.frames[e]]);
        const auto ahead = [&](int i) { return Dot(l.ball[i].mid - feet, c) + (l.ball[i].r > 24 ? Reach(l.obj[i], c) : l.ball[i].r); };   // how far it reaches past him towards the camera
        // ---- before him, and before those he fights ----
        // What is gone is asked from five places, his own and kSlack to every side: so it goes and comes at places farther apart than he moves about
        const float round = in.given ? kWideSeen : in.inside ? kWideIn : kWide, deep = in.given ? kDeepSeen : in.inside ? kDeepIn : kDeep; if (in.given) { Floor(in); Footing(l, in, feet); leanSteep = 100; outFor = in.inside ? 0 : outFor + in.dt; leanHigh = outFor < 1 ? kLeanUp : 8000; Sides(l, in, feet, cam, c, r, rise); Far(l, in, feet, c); Seen(l, feet); RoomOf(l, in, feet); } else Around(in, feet, round + 2 * kSlack); const float slack = in.given ? kSlackWide : kSlack; Net net[5]; for (int k = 0; k < 5; ++k) net[k] = NetOf(feet + c * (k == 1 ? slack : k == 2 ? -slack : 0.f) + r * (k == 3 ? slack : k == 4 ? -slack : 0.f), c, r, round, deep, in.given != nullptr); nets.clear(); cones.clear(); for (const Net& k : net) cones.emplace_back(k, cam);
        for (int k = 0; k < in.otherN * 5; ++k) { nets.push_back(BodyOf(Of(in.others[k / 5]) + c * (k % 5 == 1 ? kSlack : k % 5 == 2 ? -kSlack : 0.f) + r * (k % 5 == 3 ? kSlack : k % 5 == 4 ? -kSlack : 0.f), r)); nets.back().Close(); cones.emplace_back(nets.back(), cam); }
        const auto lines = [&](int i, const Net& k) { uint64_t m = 0; for (int q = 0; q < k.n; ++q) if (Blocks(l.obj[i], l.shape[i], k.p[q], cam)) m |= 1ull << q; return m; };
        const auto fills_ = [&](int i, bool was) { const V3 w = l.ball[i].mid - cam; const float z = -(w.x * dir.x + w.y * dir.y + w.z * dir.z), b = l.ball[i].r, more = was && in.given ? 300.f : 0.f; return z < far_ * (was ? kNear + (in.given ? 0.08f : 0.03f) : kNear) && z > -b && std::fabs(Dot(w, r)) < z * 0.18f + b * 0.8f + more && std::fabs(Dot(w, up)) < z * 0.1f + b * 0.8f + more; };   // close to the camera: it would fill the picture
        const int ground = net[0].n - net[0].body; half.clear(); uint64_t open = 0;   // half: what hides a little of the ground, and which places
        std::vector<Fat>& fat = fats; fat.clear(); fat.emplace_back(cones[0]); for (int k = 1; k < 5; ++k) fat[0].Hold(cones[k]); for (int k = 0; k < in.otherN; ++k) { fat.emplace_back(cones[5 + k * 5]); for (int q = 1; q < 5; ++q) fat.back().Hold(cones[5 + k * 5 + q]); } if (in.given && hall.n) fat.emplace_back(Cone(hall, cam)); self = net[0]; Sift(l, fat.data(), (int)fat.size(), nullptr, cam, dir, r, up, far_ * (kNear + 0.03f), some);
        OBJPLAN_T(0)
        if (in.given) {
            uint64_t by[5] = {}; for (int k = 0; k < 5; ++k) for (int q = net[k].body; q < net[k].n; ++q) if (std::hypot(net[k].p[q].x - feet.x, net[k].p[q].y - feet.y) < kRightBy) by[k] |= 1ull << q;
            const Cone room(hall, cam); seen_ = net[0].n - net[0].body; asks = in.inside || in.within || !in.map || in.map->Asks(); Given(l, in, feet, never, [&](int i, Team& t, bool was) {   // what thing i adds to what its team hides
                t.body = net[0].Body(); unsigned char adds = 0; uint64_t only = 0, in_ = 0; if (hall.n && room.Meets(l.ball[i])) { t.halls = hall.n; if (const uint64_t m = lines(i, t.loose ? hallOff : hall)) { t.hall |= m; in_ = m; if (was || Bits(m) > 1) adds = 1; } } for (int k = 0; k < (t.was ? 5 : 1); ++k) { t.n[k] = net[k].n - net[k].body; t.by[k] = by[k]; if (!cones[k].Meets(l.ball[i]) || ahead(i) <= (t.was ? -slack : 24.f)) continue; const uint64_t m = lines(i, net[k]); t.m[k] |= m; if ((was && m) || (!k && (m & t.body || Bits(m) > 1))) adds = 1; if (!k || was) only |= m; }
                if (giv[i] == 3 && t.open) adds = (only & t.body) || Bits(only) >= std::max(2.f, t.n[0] * (was ? kGroundPart * 0.6f : kGroundPart)) || Bits(in_) >= std::max(2.f, t.halls * (was ? kHallLess : kHallPart)) || (ahead(i) > 24 && Before(l, i) >= (was ? kFrontWas : kFront));   // left to the map, of a building that is opened: only with a reason of its own, else it stays whole
                for (int k = 0; k < in.otherN * 5 && adds < 2; k += was ? 1 : 5) if (cones[5 + k].Meets(l.ball[i]) && Of20(Bits(lines(i, nets[k]))) >= (was ? 4 : 6)) adds = 2;
                return (unsigned char)(!t.loose && fills_(i, was) ? 2 : adds); });
            Belongs(l, feet); if (cutAt != wasCut) { wasCut = cutAt; wasBase.assign(1, -1); } } else {
        for (int i : some) {
            if (!Starts(l, i)) continue; const bool was = want[i] && why[i] == kWay; bool take = false;
            for (int k = 0; k < (was ? 5 : 1) && !take; ++k) { if (!cones[k].Meets(l.ball[i]) || never(i) || ahead(i) <= (was ? -kSlack : 24.f)) continue; const uint64_t m = lines(i, net[k]); const int a = Of20(Bits(m & net[k].Body())), b = Bits(m & ~net[k].Body()), g = net[k].n - net[k].body; take = was && !in.inside ? a >= 3 || (g && b >= std::max(2.f, g * 0.06f)) : a >= (l.is[i] & Links::kPiece ? 4 : 6) || (g && b >= std::max(3.f, g * kGroundOne)); if (!take && !was && b) half.push_back({ i, m & ~net[0].Body() }); }
            for (int k = 0; k < in.otherN * 5 && !take; k += was ? 1 : 5) take = cones[5 + k].Meets(l.ball[i]) && !never(i) && Of20(Bits(lines(i, nets[k]))) >= (was ? 4 : 6);
            if (!take) take = fills_(i, was) && !never(i);
            if (take) Take(i, kWay); }
        OBJPLAN_T(1)
        // many that hide a little each: the worst of them go until enough of the ground is seen
        if (in.inside) half.erase(std::remove_if(half.begin(), half.end(), [&](const Part& h) { return !(l.is[h.i] & Links::kPiece); }), half.end());   // (furniture stays)
        for (const auto& h : half) open |= h.places; while (ground && Bits(open) > ground * kGroundAll) { size_t most = 0; int best = 0; for (size_t k = 0; k < half.size(); ++k) { const int b = Bits(half[k].places); if (b > best) { best = b; most = k; } } if (best < std::max(3.f, ground * kGroundPart)) break; Take(half[most].i, kWay); half[most].places = 0; open = 0; for (const auto& h : half) open |= h.places; }
        OBJPLAN_T(2)
        // ---- over the line and in the gap ----
        for (size_t k = 0; k < gone.size(); ++k) { const int g = gone[k]; if (!(l.is[g] & Links::kPiece)) continue;
            for (int e = l.near1[g]; e < l.near1[g + 1]; ++e) { const int i = l.nears[e]; if (mark[i] || never(i)) continue; const V3 d = l.ball[i].mid - feet, on = l.ball[i].mid - l.ball[g].mid; const bool was = want[i] && why[i] == kOver; const float more = was ? kSlack : 0, side = std::fabs(Dot(d, r)), at = Dot(d, c); if (at <= -more) continue;
                const float height = l.span[i].high - l.span[i].low; const bool stands = l.span[i].low > l.span[g].low + 0.5f * (l.span[g].high - l.span[g].low) && std::hypot(on.x, on.y) < 0.4f * std::min(l.ball[i].r, l.ball[g].r) + 8;   // straight over a piece that goes
                if ((stands || side < std::min(round, 300.f) + more) && l.span[i].low + 0.6f * height > feet.z + rise * at - more) Take(i, kOver); } }
        OBJPLAN_T(3)
        // ---- inside ----
        if (in.inside && in.roomN) Room(l, in, feet, cam, c);
        OBJPLAN_T(4)
        // ---- calm ----
        for (int i : gone) rest[i] = 0; for (int i : before) { if (mark[i] || !want[i] || why[i] == kHung || rest[i] > kHold) continue; rest[i] += in.dt; if (rest[i] <= kHold && !never(i)) Take(i, (Why)why[i]); }
        for (const auto& t : l.twins) if (!mark[t.first] != !mark[t.second]) { const int i = mark[t.first] ? t.second : t.first; if (!never(i)) Take(i, (Why)mark[mark[t.first] ? t.first : t.second]); }
        // ---- a scaffold goes whole: when one of its parts does, unless most of it stands behind him; and when it leans on what goes ----
        for (int k = 0; k + 1 < (int)l.firstF.size(); ++k) { int out = 0, ahead_ = 0, leaning = 0; Why w = kWay; const int a = l.firstF[k], b = l.firstF[k + 1]; for (int e = a; e < b; ++e) { const int i = l.frames[e]; if (mark[i]) { ++out; w = (Why)mark[i]; } if (Dot(l.ball[i].mid - feet, c) > 0) ++ahead_; bool leans = false; for (int q = l.near1[i]; q < l.near1[i + 1] && !leans; ++q) leans = mark[l.nears[q]] && !(l.obj[l.nears[q]].flags & kFrame) && l.span[l.nears[q]].high - l.span[l.nears[q]].low > 300; leaning += leans; }
            if ((out && ahead_ * 2 > b - a) || out * 2 > b - a) { for (int e = a; e < b; ++e) if (!never(l.frames[e])) Take(l.frames[e], w); } else if (leaning * 5 >= b - a && ahead_ * 2 > b - a) { for (int e = a; e < b; ++e) if (!never(l.frames[e])) Take(l.frames[e], kHung); } else if (out) for (int e = a; e < b; ++e) if (mark[l.frames[e]]) { mark[l.frames[e]] = 0; spared = true; } }
        if (spared) { gone.erase(std::remove_if(gone.begin(), gone.end(), [&](int i) { return !mark[i]; }), gone.end()); spared = false; }
        OBJPLAN_T(5)
        // ---- a column before him that carried only what goes ----
        for (size_t k = 0; k < gone.size(); ++k) for (int g = gone[k], e = l.post1[g]; e < l.post1[g + 1]; ++e) { const int i = l.posts[e]; if (mark[i] || never(i) || Dot(l.ball[i].mid - feet, c) < 24) continue; bool all = true, way = false; for (int q = l.load1[i]; q < l.load1[i + 1]; ++q) { const unsigned char m = mark[l.load[q]]; all = all && m; way = way || (m && m != kRoof); } if (all && way) Take(i, kOver); }
        }
        // ---- what nothing holds any more: only looked for when something else has changed ----
        base = gone; std::sort(base.begin(), base.end()); const float feetStep = std::floor(feet.z / 32); if (base != wasBase || feetStep != wasFeet) { wasBase = base; wasFeet = feetStep; Hang(l, in, feet, cam); again = true; } for (int i : hung) Take(i, kHung);
        // ---- no slices ----
        const auto hides = [&](int i) { for (int k = 0; k < 5; ++k) if (cones[k].Meets(l.ball[i]) && (in.given ? lines(i, net[k]) : lines(i, net[k]) & ~net[k].Body())) return true; return false; };
        if (again || std::hypot(feet.x - sliceAt.x, feet.y - sliceAt.y) > 32 || Dot(c, sliceTo) < 0.999f) { again = false; if (Dot(c, sliceTo) < 0.999f) for (auto& e : frayed) e.second.z = 1e9f; sliceAt = feet; sliceTo = c; Slices(l, in, feet, cam, c, r, dir, up, far_, hides); more.clear(); if (!rests.empty()) { for (size_t k = 0; k < rests.size(); ++k) { if (in.given) Take(rests[k], kOver, restCut[k]); else Take(rests[k], kOver); } more.swap(hung); Hang(l, in, feet, cam); more.swap(hung); } } for (size_t k = 0; k < rests.size(); ++k) { if (in.given) Take(rests[k], kOver, restCut[k]); else Take(rests[k], kOver); } for (int i : more) Take(i, kHung);
        // Loose: what falls may take along what stands or hangs on it, up to the last; else the next plan would find it, and one made afresh would show it again for a moment
        if (in.given) { Last(l, in, feet, cam, r); Calm(l, in, feet, cam, r); Lower(l, in, cam); Low_(l, in, feet, cam, r); { size_t had; int k = 0; do { had = gone.size(); Loose(l, in, feet, cam, c); } while (gone.size() != had && ++k < 6); } if (strict.load()) { Strict(l, in, feet, cam, c, r); if (hangGoes.load()) Hung(l, in, feet, cam, c); } Ride(l, in); }
        OBJPLAN_T(6)
        for (int i : before) if (!mark[i] && want[i]) { want[i] = why[i] = 0; ++flips; } for (int i : gone) { flips += !want[i]; want[i] = 1; why[i] = mark[i]; } before = gone;
        for (const auto& e : l.same) { want[e.number] = want[e.thing]; why[e.number] = why[e.thing]; }
        OBJPLAN_T(7)
        Under(l, in, feet, cam, c, r, other);
        OBJPLAN_T(8)
    }
    // ---- outside: a house is drawn up to the ground line of the wall nearest to him ----
    bool MapCuts(const Links& l, const In& in, int i) const   // does the map of heights take something of it
    {
        const CutObj& o = l.obj[i]; const float x = Reach(o, { 1, 0, 0 }), y = Reach(o, { 0, 1, 0 }); for (int v = 0; v < 12; ++v) for (int u = 0; u < 12; ++u) if (EndOf(in, i, o.mid[0] + x * ((u + 0.5f) / 6 - 1), o.mid[1] + y * ((v + 0.5f) / 6 - 1)) < l.span[i].high - 8) return true; return false;
    }
    // The answer: under the lines all of such a thing stays, above them nothing but what lies behind him, no low rest. The plan itself keeps what it had thought of, for when he steps inside
    void Crop(const Links& l, Answer& a) const
    {
        if (a.crops.empty()) return; const auto put = [&](int i, int t) { a.want[i] = 1; if (!a.why[i]) a.why[i] = kWay; if (i < (int)a.byMap.size()) a.byMap[i] = 0; if (a.stump.size() < a.want.size()) a.stump.resize(a.want.size(), kBare); a.stump[i] = Through(t) ? l.span[t].low : kBare; if (Through(t) && std::find(a.leans.begin(), a.leans.end(), i) == a.leans.end()) { a.leans.push_back(i); if (hasFar && beside[t] && !a.walls.empty()) a.fars.push_back(i); } };
        std::vector<unsigned char> in_(a.want.size(), 0); for (int i : a.crops) if (l.is[i] & Links::kHere && mark[i]) { in_[i] = 1; put(i, i); }   /* (what is left to the map stays with it: what the map keeps of it, beside him, stands besides) */ for (const auto& e : l.same) if (in_[e.thing]) put(e.number, e.thing);
        a.dark.clear();   /* nothing is seen of the ground they stand on */ const auto none = [&](int i) { return a.stump[i] <= kBare; }; const int had = a.basedOwn; std::vector<int> own_, others; for (int k = 0; k < (int)a.based.size(); ++k) if (!none(a.based[k])) (k < had ? own_ : others).push_back(a.based[k]); for (int i : a.leans) if (std::find(own_.begin(), own_.end(), i) == own_.end() && std::find(others.begin(), others.end(), i) == others.end()) own_.push_back(i); a.basedOwn = (int)own_.size(); a.based = own_; a.based.insert(a.based.end(), others.begin(), others.end());
    }
    std::vector<int> crops; std::vector<housecut::Side> sides;   // HouseRule fills them
    bool MayCrop(const Links& l, const In& in, int i) const { return (mark[i] || (giv[i] == 3 && !stays[i] && in.level)) && sideOf[i] != kBehind && !(l.obj[i].flags & (kLeaf | kRock | kLand | kNever)) && (mark[i] || MapCuts(l, in, i)); }
    float Before(const Links& l, int i) const   // how much of the picture, down to his floor, thing i covers: of 16 x 9 lines
    {
        int n = 0; for (int y = 0; y < 9; ++y) for (int x = 0; x < 16; ++x) { const V3 d = sight.right * ((x - 7.5f) / 8 * 0.1763f) + sight.up * ((4 - y) / 4.5f * 0.0992f) - sight.dir; if (d.z > -0.01f) continue; const V3 to = sight.cam + d * ((sight.cam.z - own) / -d.z); n += Blocks(l.obj[i], l.shape[i], to, sight.cam); } return n / 144.f;
    }
    // ---- the last word: he is seen ----
    // With In::given, after all else: the lines to him once more, against what would be drawn. It is not asked what a thing is, nor who chose it. What stands lower than his floor, a wall of a building on his floor and what is cut already end at line; anything else goes whole. Never: the ground, what he stands on, what ends no higher
    // than kBase over his feet. Lines that the ground or something of those hides count for nobody. A line through leaves alone counts half
    std::vector<unsigned char> sure; std::vector<float> sureLate; std::vector<int> nearHim, sures; struct Veil { int i; uint64_t full, half, full2, half2; bool ends; }; std::vector<Veil> veils; std::vector<int> unit;   // sure, by number: went for this; sureLate: seconds since it last had to
    int Meets(const Links& l, const In& in, int i, V3 p, V3 cam, float under) const   // the line from p, against what is drawn of it up to the height under: 0 free, 1 through leaves alone, 2 hidden
    {
        const CutObj& o = l.obj[i]; Shape s = l.shape[i]; if (l.fine[i]) s.form = l.fine[i]; const V3 v = cam - p; float end = under; if (mark[i]) { if (cutAt[i] <= kBare) return 0; end = std::min(end, cutAt[i]); } if (p.z >= end) return 0; V3 to = end < cam.z ? p + v * ((end - p.z) / v.z) : cam; if (!Blocks(o, s, p, to)) return 0;
        if (!mark[i] && giv[i] == 3 && !stays[i] && in.level) { bool hit = false; const float flat = std::hypot(to.x - p.x, to.y - p.y); const int n = std::clamp((int)(flat / 24) + 1, 1, 400); for (int k = 0; k < n && !hit; ++k) { const V3 a = p + (to - p) * ((float)k / n), b = p + (to - p) * ((k + 1.f) / n), m = (a + b) * 0.5f, w = m - l.ball[i].mid; const float r = l.ball[i].r + 24; if (Dot(w, w) > r * r) continue; const float h = EndOf(in, i, m.x, m.y); if (a.z >= h) continue; hit = Blocks(o, s, a, b.z > h ? a + (b - a) * ((h - a.z) / (b.z - a.z)) : b); } return hit ? 2 : 0; }
        if (!(o.flags & kLeaf)) return 2; if (s.form && s.form->told) return Blocks(o, s, p, to, 1) ? 2 : 1;   // its own triangles say what is leaf and what is wood
        const float high = l.span[i].high - l.span[i].low; if (high < 200) return 1; const float low = l.span[i].low + high / 4; if (p.z < low && Blocks(o, s, p, to.z > low ? p + v * ((low - p.z) / v.z) : to)) return 2;   // its trunk: the lowest quarter, and what lies close to its middle
        const float dx = p.x - o.mid[0], dy = p.y - o.mid[1], a = v.x * v.x + v.y * v.y, b = dx * v.x + dy * v.y, c = dx * dx + dy * dy - 48 * 48, q = b * b - a * c; if (q <= 0 || a < 1) return 1; const float t1 = std::min((-b + std::sqrt(q)) / a, (to.z - p.z) / std::max(1.f, v.z)), t0 = std::max(0.f, (-b - std::sqrt(q)) / a); return t1 > t0 && Blocks(o, s, p + v * t0, p + v * t1) ? 2 : 1;
    }
    static bool Earth(const Links& l, V3 p, V3 cam)   // does the landscape hide it
    {
        const V3 v = cam - p; const float flat = std::hypot(v.x, v.y); uint64_t key = ~0ull; const Tile* t = nullptr; for (float d = 48; d < 2400 && d < flat; d += 48) { const V3 q = p + v * (d / flat); const int x = Linker::Cell(q.x, 4096), y = Linker::Cell(q.y, 4096); if (const uint64_t k = Linker::Key(x, y); k != key) { key = k; const auto e = l.tiles.find(k); t = e != l.tiles.end() ? e->second.get() : nullptr; } if (t && t->land && t->Ground(q.x - x * 4096.f, q.y - y * 4096.f) > q.z + 2) return true; } return false;
    }
    static bool Slab(const Links& l, int i) { return l.obj[i].flags & kLand && !(l.obj[i].flags & kNever) && (l.is[i] & (Links::kFlat | Links::kGround | Links::kStill)) == (Links::kFlat | Links::kGround | Links::kStill); }   // a slab of a road or a pavement on the landscape: ground, but only up to his floor
    static bool Known(const Links& l, int i)   // the landscape is known all under it: no hole when it is gone
    {
        const CutObj& o = l.obj[i]; const float a = Reach(o, { 1, 0, 0 }), b = Reach(o, { 0, 1, 0 }); for (int k = 0; k < 5; ++k) { const float x = o.mid[0] + (k == 1 ? a : k == 2 ? -a : 0), y = o.mid[1] + (k == 3 ? b : k == 4 ? -b : 0); const auto e = l.tiles.find(Linker::Key(Linker::Cell(x, 4096), Linker::Cell(y, 4096))); if (e == l.tiles.end() || !e->second->land) return false; } return true;
    }
    void Last(const Links& l, const In& in, V3 feet, V3 cam, V3 r)
    {
        sure.resize(l.n, 0); sureLate.resize(l.n, 0); Net him = BodyOf(feet, r); him.Close(); const Cone cone(him, cam); const Fat f(cone); Sift(l, &f, 1, nullptr, cam, sight.dir, sight.right, sight.up, 0, nearHim); veils.clear(); uint64_t lost = 0; for (int q = 0; q < him.n; ++q) if (Earth(l, him.p[q], cam)) lost |= 1ull << q;
        const auto cut = [&](int i) { return (mark[i] && cutAt[i] > kBare) || (!mark[i] && giv[i] == 3 && !stays[i] && in.level); };
        const auto may = [&](int i) { return (!(l.is[i] & Links::kStill) || Slab(l, i)) && giv[i] != 4 && l.top[i] > feet.z + kBase && !Beneath(l, i) && ((!(l.obj[i].flags & kRock) && !(l.is[i] & Links::kStill)) || foot[i] || Known(l, i)); };
        const auto ends = [&](int i) { const unsigned f_ = l.obj[i].flags; return foot[i] || Through(i) || (!(f_ & kRock) && (Ends(l, i) || (f_ & (kBuild | kFrame) && (cut(i) || (l.is[i] & Links::kPiece && !(l.is[i] & Links::kFlat) && l.span[i].low < line - 8))))); };   // no stumps of trees, wrecks and rocks
        for (int i : nearHim) { if ((mark[i] && cutAt[i] <= kBare) || l.obj[i].flags & kNever || !cone.Meets(l.ball[i])) continue; Veil v = { i, 0, 0, 0, 0, false }; for (int q = 0; q < him.n; ++q) { const int m = Meets(l, in, i, him.p[q], cam, kNone); if (m) (m == 2 ? v.full : v.half) |= 1ull << q; } if (!(v.full | v.half)) continue; if (!may(i)) { lost |= v.full; continue; }
            v.ends = ends(i); if (v.ends) for (int q = 0; q < him.n; ++q) if ((v.full | v.half) >> q & 1) { const int m = Meets(l, in, i, him.p[q], cam, line); if (m) (m == 2 ? v.full2 : v.half2) |= 1ull << q; } veils.push_back(v); }
        // hidden: in halves of a line. all: by all of what is drawn; else only what would come free
        bool was = false; for (const Veil& v : veils) was = was || (sure[v.i] && Was(v.i)); const auto hidden = [&](bool all, bool rocks) { uint64_t full = 0, half_ = 0; for (const Veil& v : veils) if (rocks || !(l.obj[v.i].flags & kRock)) { full |= v.full & (all ? ~0ull : ~v.full2); half_ |= v.half & (all ? ~0ull : ~v.half2); } return 2 * Bits(full & ~lost) + Bits(half_ & ~full & ~lost); }; const auto left_ = [&] { uint64_t full = lost, half_ = 0; for (const Veil& v : veils) { full |= v.full; half_ |= v.half; } return 2 * Bits(full) + Bits(half_ & ~full); };   // left_: all of him that is not seen, whatever hides it
        const float whole = 2.f * him.n; const bool rocks = hidden(true, true) >= whole * kHideRock; sures.clear(); const auto go = [&](int i, bool ends_) { if (ends_) { if (giv[i] == 3) stays[i] = 0; cutAt[i] = kBare; Take(i, kWay); if (cutAt[i] < line) cutAt[i] = line; } else { cutAt[i] = kBare; Take(i, kWay); if (mark[i]) cutAt[i] = kBare; } if (!mark[i]) return; sure[i] = 1; sureLate[i] = 0; sures.push_back(i); };
        const bool all_ = hidden(true, rocks) > whole * (was ? kHideWas : kHideMost) || std::any_of(veils.begin(), veils.end(), [&](const Veil& v) { return (rocks || !(l.obj[v.i].flags & kRock)) && Bits((v.full | v.half) & ~(v.full2 | v.half2) & ~lost) >= him.n * (sure[v.i] && Was(v.i) ? kHideAloneWas : kHideAlone); }); const auto tall = [&](const Veil& v) { return l.span[v.i].high > feet.z + 160 && !(mark[v.i] && cutAt[v.i] <= feet.z + 160); }; const auto high = [&] { uint64_t full = 0, half_ = 0; for (const Veil& v : veils) if (tall(v) && (rocks || !(l.obj[v.i].flags & kRock))) { full |= v.full & ~v.full2; half_ |= v.half & ~v.half2; } return 2 * Bits(full & ~lost) + Bits(half_ & ~full & ~lost); };
        const bool tall_ = high() > whole * (was ? kHideTallWas : kHideTall); const auto close_ = [&](const Veil& v) { return l.obj[v.i].flags & kBuild && Bits((v.full | v.half) & ~(v.full2 | v.half2) & ~lost) >= (sure[v.i] && Was(v.i) ? 1 : 2) && ((mark[v.i] && cutAt[v.i] > line) || Away(l.obj[v.i], feet + V3{ 0, 0, 60 }) < kRightBeside); };   /* a part of a house that is cut already, or stands right beside him, and would hide less of him if it were low: then a few lines are enough */
        if (all_ || tall_ || std::any_of(veils.begin(), veils.end(), close_))
        {
            // the worst first. unit: what goes together (a scaffold, a thing of many parts), by veil
            unit.assign(veils.size(), -1); int units = 0; const auto one = [&](int a, int e) { return a == e || (l.frameOf[a] >= 0 && l.frameOf[a] == l.frameOf[e]) || (lumpOf[a] >= 0 && lumpOf[a] == lumpOf[e]); };
            const auto unseen = [&] { uint64_t full = lost, half_ = 0; for (size_t k = 0; k < veils.size(); ++k) { const Veil& v = veils[k]; const bool out = unit[k] >= 0; full |= out ? v.full2 : v.full; half_ |= out ? v.half2 : v.half; } return 2 * Bits(full) + Bits(half_ & ~full); };
            for (;;) { const bool enough = unseen() <= whole * kHideLeast; uint64_t lost_ = lost; for (size_t k = 0; k < veils.size(); ++k) if (unit[k] >= 0) lost_ |= veils[k].full2; int best = -1; float most = 0; for (size_t k = 0; k < veils.size(); ++k) { const Veil& v = veils[k]; if (unit[k] >= 0 || (!rocks && l.obj[v.i].flags & kRock) || ((enough || (!all_ && !(tall_ && tall(v)))) && !close_(v))) continue; const float w = (2 * Bits(v.full & ~v.full2 & ~lost_) + Bits(v.half & ~v.half2 & ~lost_)) * (sure[v.i] && Was(v.i) ? 1.25f : 1.f); if (w > most) { most = w; best = (int)k; } }
                if (best < 0 || most < whole * kHideOne) break; const int u = units++, i = veils[best].i; for (size_t k = 0; k < veils.size(); ++k) if (unit[k] < 0 && one(veils[k].i, i)) unit[k] = u; }
            for (size_t k = 0; k < veils.size(); ++k) if (unit[k] >= 0) { const Veil& v = veils[k]; if (!mark[v.i] || cutAt[v.i] > line) go(v.i, v.ends); const auto too = [&](int j) { if ((!mark[j] || cutAt[j] > line) && may(j)) go(j, ends(j)); }; if (const int g = l.frameOf[v.i]; g >= 0) for (int e = l.firstF[g]; e < l.firstF[g + 1]; ++e) too(l.frames[e]); else if (lumpOf[v.i] >= 0) for (int j : lumps[lumpOf[v.i]].parts) too(j); }
        }
        // what was lowered for this and is cut higher by the others comes up again after kHoldFar only; what goes whole waits in Calm
        for (int i : l.live) if (sure[i] && std::find(sures.begin(), sures.end(), i) == sures.end()) { sureLate[i] += in.dt; if (!Was(i)) sure[i] = 0; else if (sureLate[i] <= kHoldFar && mark[i] && cutAt[i] > line) { cutAt[i] = kBare; if (ends(i)) { Take(i, kWay); if (cutAt[i] < line) cutAt[i] = line; } } }
        if (!sures.empty()) Belongs(l, feet);
    }
    // With In::given: what no reason takes any more still waits, wherever it had one last: kHoldFar, high up kHoldHigh. But what went only with others comes back when something it touches does
    std::vector<float> late; std::vector<V3> from; std::vector<unsigned char> alone; std::vector<int> back, brief; std::vector<float> wentFor, part, early, ownAt;   /* ownAt: his floor when it last had a reason: on another floor what is low there comes back at once */   // wentFor, part, by number: seconds since it went; since it would have come up in part. late, by number: seconds since it had a reason
    bool Opened(const Links& l, int i) const   // the building it belongs to is still open beside it: then it does not come back alone
    {
        const auto gone_ = [&](int j) { return mark[j] && l.obj[j].flags & kBuild; }; if (l.obj[i].flags & kBuild) for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) if (gone_(l.nears[e])) return true;
        for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) if (gone_(l.bys[e])) return true; for (int e = l.first2[i]; e < l.first2[i + 1]; ++e) if (gone_(l.beside[e])) return true; return false;
    }
    // What he stands on, what lies under that and what may not go is there at once: it was open while he was a storey lower. (The feet of a scaffold go with it and wait with it)
    // What was cut may still hide him where he stands right behind it: the least height a wall keeps is measured for one a few steps away
    std::vector<unsigned char> lower; std::vector<float> lowerLate;   // by number: ends kBaseNear over his floor; seconds since it last had to
    static float Away(const CutObj& o, V3 p) { const V3 d = p - Of(o.mid); float s = 0; for (int k = 0; k < 3; ++k) { const float a = std::max(0.f, std::fabs(Dot(d, Of(o.axis[k]))) - o.half[k]); s += a * a; } return std::sqrt(s); }
    void Low_(const Links& l, const In& in, V3 feet, V3 cam, V3 r)
    {
        lower.resize(l.n, 0); lowerLate.resize(l.n, 0); Net him = BodyOf(feet, r); him.Close(); const Cone cone(him, cam); uint64_t lost = 0; veils.clear(); bool was = false; for (int q = 0; q < him.n; ++q) if (Earth(l, him.p[q], cam)) lost |= 1ull << q;
        for (int i : nearHim) { if (l.obj[i].flags & kNever || (mark[i] && cutAt[i] <= kBare) || !cone.Meets(l.ball[i])) continue; Veil v = { i, 0, 0, 0, 0, false }; const float at = foot[i] ? std::max(line, stand) : line; v.ends = mark[i] && cutAt[i] <= at + 8 && l.obj[i].flags & kBuild && !(l.is[i] & Links::kFlat) && Away(l.obj[i], feet + V3{ 0, 0, 20 }) < kStep; for (int q = 0; q < him.n; ++q) { const float h = cutAt[i]; if (v.ends) cutAt[i] = at; const int m = Meets(l, in, i, him.p[q], cam, kNone); cutAt[i] = h; if (m) (m == 2 ? v.full : v.half) |= 1ull << q; if (m && v.ends && Meets(l, in, i, him.p[q], cam, at - kBase + kBaseNear)) v.full2 |= 1ull << q; } if (v.full | v.half) { veils.push_back(v); was = was || (v.ends && lower[i]); } }
        const float whole = 2.f * him.n; const auto left_ = [&] { uint64_t full = lost, half_ = 0; for (const Veil& v : veils) { full |= v.full; half_ |= v.half; } return 2 * Bits(full) + Bits(half_ & ~full); }; sures.clear();
        if (left_() > whole * (was ? kHideWas : kHideMost)) while (left_() > whole * kHideLeast) { Veil* best = nullptr; int most = 0; for (Veil& v : veils) if (v.ends) { const int w = 2 * Bits(v.full & ~v.full2) + (lower[v.i] ? 1 : 0); if (w > most) { most = w; best = &v; } } if (!best || most < whole * kHideOne) break; best->ends = false; best->full = best->full2; sures.push_back(best->i); }
        for (int i : sures) { lower[i] = 1; lowerLate[i] = 0; } for (int i : l.live) if (lower[i]) { if (std::find(sures.begin(), sures.end(), i) == sures.end() && (lowerLate[i] += in.dt) > kHoldFar) lower[i] = 0; else if (mark[i] && cutAt[i] > kBare && cutAt[i] <= (foot[i] ? std::max(line, stand) : line) + 8) cutAt[i] = Base(i); }
    }
    std::vector<V3> lowFrom;   // by number: the place where what is left of it last had to be as low as it is
    // What is to come up, as high as it would: would it hide him where he may be in a moment? The camera goes with him, so the line to it is the same everywhere: from places on the thing back along that line to his floor, and of those within kRiseRound of him it is asked
    bool Soon(const Links& l, const In& in, int i, V3 feet, V3 cam, V3 r) const
    {
        const CutObj& o = l.obj[i]; const V3 to = cam - feet; if (to.z < 1) return false; const int u = o.half[0] * (1 - std::fabs(o.axis[0][2])) >= o.half[1] * (1 - std::fabs(o.axis[1][2])) ? 0 : 1; const V3 along = Of(o.axis[u]) * o.half[u]; const float low = std::max(l.span[i].low, feet.z + 72), high = std::min(l.span[i].high, cutAt[i] > kBare ? cutAt[i] : kNone) - 4; if (high <= low) return false;
        for (int h = 0; h < 3; ++h) for (int k = -2; k <= 2; ++k) { const V3 at = Of(o.mid) + along * (k * 0.4f); const float z = low + (high - low) * h / 2, t = (z - feet.z - 64) / to.z; const V3 w = { at.x - to.x * t - feet.x, at.y - to.y * t - feet.y, 0 }; if (Dot(w, w) > kRiseRound * kRiseRound) continue;
            const Net him = BodyOf(feet + w, r); int hit = 0; for (int q = 0; q < him.n; ++q) hit += Meets(l, in, i, him.p[q], cam + w, kNone) == 2; if (hit >= him.n * kHideOne) return true; }
        return false;
    }
    void Calm(const Links& l, const In& in, V3 feet, V3 cam, V3 r)
    {
        brief.clear(); lowFrom.resize(l.n, V3{ 1e9f, 0, 0 }); wentFor.resize(l.n, 0); part.resize(l.n, 0); for (int i : before) if (want[i]) wentFor[i] += in.dt; early.resize(l.n, 0); ownAt.resize(l.n, 0); for (int i : gone) { early[i] = 0; ownAt[i] = own; if (!want[i]) { wentFor[i] = part[i] = 0; lowFrom[i] = feet; } }
        // a changed mind waits, but not when he has to be seen: what went whole does not come up in part for a moment, a low rest does not go nor rise for one; what he stands on is there at once
        for (int i : gone) if (want[i]) { const float was = i < (int)stump.size() ? stump[i] : kBare; float now_ = cutAt[i]; if (was <= kBare || now_ <= was + 16) lowFrom[i] = feet; else if (!foot[i]) { const float least = std::min(now_, std::max(was, line)); if (now_ > least + 16 && ((part[i] += in.dt) <= (std::hypot(feet.x - lowFrom[i].x, feet.y - lowFrom[i].y) < kAwayFrom ? kHoldHigh : kLeastGone) || (raise > 0 && raised[i]) || (in.givenSoon && i < in.givenN && in.givenSoon[i] <= least + 16) || Soon(l, in, i, feet, cam, r))) { cutAt[i] = least; continue; } part[i] = 0; continue; } const bool waits = was <= kBare ? now_ > kBare && !foot[i] : ((now_ <= kBare && was <= line + 8) || now_ > was + 16) && !(foot[i] && was < std::max(line, feet.z + kBase) - 8); if (!waits) part[i] = 0; else if ((part[i] += in.dt) <= (was <= kBare && !Ends(l, i) ? kHoldFar : kLeastGone) || (now_ > kBare && !foot[i] && Soon(l, in, i, feet, cam, r))) cutAt[i] = was; else part[i] = 0; }
        for (int i : gone) { late[i] = 0; from[i] = feet; alone[i] = rest[i] == 0 || sure[i]; } held.assign(l.n, 0); back.clear(); for (int i : before) if (!mark[i] && want[i]) { if (giv[i] == 4 || (l.is[i] & Links::kStill && !Slab(l, i)) || (l.span[i].high <= line + 8 && (!(l.obj[i].flags & kFrame) || Beneath(l, i)))) { if (giv[i] != 4 && !foot[i]) { early[i] += in.dt; if (std::fabs(own - ownAt[i]) < 40 && (wentFor[i] < kLeastGone || early[i] < kReturn)) brief.push_back(i); } continue; } early[i] = 0; late[i] += in.dt; held[i] = 1; if (late[i] > (l.span[i].low > feet.z + kHigh || Opened(l, i) || std::hypot(feet.x - from[i].x, feet.y - from[i].y) < kAwayFrom ? kHoldHigh : kHoldFar)) { held[i] = 0; back.push_back(i); } }
        const auto with = [&](int j) { if (held[j] == 1 && !alone[j]) { held[j] = 0; back.push_back(j); } }; for (size_t k = 0; k < back.size(); ++k) { const int i = back[k]; for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) with(l.nears[e]); for (int e = l.first[i]; e < l.first[i + 1]; ++e) with(l.holds[e]); for (int e = l.let1[i]; e < l.let1[i + 1]; ++e) with(l.let[e]); }
        for (int i : before) if (held[i] == 1) { const float was = late[i]; if (i < (int)stump.size() && stump[i] > kBare) Take(i, (Why)why[i], stump[i]); else { cutAt[i] = kBare; Take(i, (Why)why[i]); if (mark[i] && !foot[i] && !(l.obj[i].flags & (kBuild | kFrame))) cutAt[i] = kBare; } late[i] = was; }   // as it was: what had gone whole does not come up in part first
        for (int i : brief) if (!mark[i]) { cutAt[i] = i < (int)stump.size() ? stump[i] : kBare; mark[i] = why[i]; gone.push_back(i); }   // whatever brings it back: not for a moment
    }
    // The last word over everything above ("classic objstrict 1"): the camera's view of him alone decides, wherever the camera is moved. A thing goes when lines from his body to the camera meet it, two of the 24 at least; what hangs together with
    // such a thing goes only when it too is on the camera's side of him and lies over the place in the picture where he is. Everything else stays, for whatever reason it was to go: the rest of the house, what nothing holds, what is close to the camera, what
    // hides the ground or somebody else. When he is not in the picture nothing goes. What went stays gone while it hides him from beside where he is, or from where he will be in a moment (kStrictSoon), and for kStrictHold after that, whatever the plan above has made of it meanwhile: nothing blinks at an edge.
    std::vector<float> okLate, okEnd; std::vector<unsigned char> okay; V3 strictAt = { 1e9f, 0, 0 }, strictGo = {}; int spared_ = 0;   // by number: okLate: seconds since it last passed; okEnd: up to there it stood then (kBare: whole gone, kNone: the map took nothing of it). strictGo: his pace. spared_: how many the last plan would have taken without this
    bool InPicture(const In& in, V3 feet, V3 cam) const { const V3 f = Of(in.look); if (Dot(f, f) < 0.5f || in.wide <= 0) return true; const V3 d = feet + V3{ 0, 0, 60 } - cam; const float z = Dot(d, f), h = std::max(1e-3f, std::hypot(f.x, f.y)); const V3 right = { f.y / h, -f.x / h, 0 }, up_ = { -f.x * f.z / h, -f.y * f.z / h, h }; return z > 1 && std::fabs(Dot(d, right)) < z * in.wide + 40 && std::fabs(Dot(d, up_)) < z * in.tall + 80; }
    void Strict(const Links& l, const In& in, V3 feet, V3 cam, V3 c, V3 r)
    {
        okLate.resize(l.n, kNone); okEnd.resize(l.n, kBare); okay.assign(l.n, 0); spared_ = 0; if (in.fresh) std::fill(okLate.begin(), okLate.end(), kNone);
        { const V3 v = feet - strictAt; const float way = std::sqrt(Dot(v, v)); strictAt = feet; const V3 now_ = in.dt > 0.01f && way < 700 * in.dt + 4 && !in.fresh ? v * (1 / in.dt) : V3{}; const float a_ = std::sqrt(Dot(now_, now_)), b_ = std::sqrt(Dot(strictGo, strictGo)); strictGo = way < 1 ? V3{} : ahead.load() && (b_ < 100 || Dot(now_, strictGo) < 0.8f * a_ * b_) ? now_ : (strictGo + now_) * 0.5f; }   // (he starts or turns: at once)
        some.clear(); for (int i : gone) some.push_back(i); for (int i : l.live) { if (okLate[i] < kNone) { if (ahead.load() && only.load() && !want[i]) okLate[i] = kNone; /* (it had come back meanwhile) */ else okLate[i] += in.dt; } if (!mark[i] && giv[i] == 3 && !stays[i]) some.push_back(i); }
        const size_t asked = some.size(); const bool own1 = ahead.load() && only.load(); for (int i : l.live) if (okLate[i] < kNone && okEnd[i] < kNone && !mark[i] && !(giv[i] == 3 && !stays[i]) && giv[i] != 4 && (own1 ? l.span[i].high > std::max(feet.z, own) + kFloor : !foot[i]) && !(l.obj[i].flags & kNever)) some.push_back(i);   // from here on: gone a moment ago, and the plan above wants it back or has handed it to somebody else
        const size_t known_ = some.size(); std::vector<unsigned char>& own_ = strictOwn; own_.assign(l.n, 0); if (own1) for (int i : l.live) if (okLate[i] >= kNone && !mark[i] && !(giv[i] == 3 && !stays[i]) && giv[i] != 4 && !(l.obj[i].flags & kNever) && !(l.is[i] & Links::kStill) && l.span[i].high > std::max(feet.z, own) + kFloor && Dot(l.ball[i].mid - feet, c) + l.ball[i].r > 0 && Shown(l, i) && !Beneath(l, i) && !Low(l, i, feet, cam)) { some.push_back(i); own_[i] = 1; }   // the plan above has not come to it (yet)
        if (some.empty()) return; std::vector<unsigned char>& again_ = strictAgain; again_.assign(l.n, 0); for (size_t k = asked; k < known_; ++k) again_[some[k]] = 1;
        if (InPicture(in, feet, cam)) {
            struct Look { V3 mid, d; float far_ = 0; V3 up; Net him; Cone eye; Look(const Net& n, V3 lens) : him(n), eye(n, lens) {} }; std::vector<Look> look; const auto from_ = [&](V3 f, V3 lens) { Net body = BodyOf(f, r); body.Close(); Look q(body, lens); q.mid = f + V3{ 0, 0, 60 }; const V3 to = lens - q.mid; q.far_ = std::sqrt(Dot(to, to)); q.d = to * (1 / std::max(1.f, q.far_)); q.up = { -c.x * q.d.z, -c.y * q.d.z, std::hypot(q.d.x, q.d.y) }; look.push_back(std::move(q)); };
            from_(feet, cam); for (int k = 1; k < 5; ++k) from_(feet + c * (k == 1 ? kStrictSlack : k == 2 ? -kStrictSlack : 0.f) + r * (k == 3 ? kStrictSlack : k == 4 ? -kStrictSlack : 0.f), cam); if (Dot(strictGo, strictGo) > 40 * 40) for (float t : kStrictSoon) from_(feet + strictGo * t, cam + strictGo * t); const size_t looks = look.size(); if (own1 && looks > 5) for (float t : kStrictAhead) from_(feet + strictGo * t, cam + strictGo * t);
            const auto hits = [&](int i, const Look& q) { if (!q.eye.Meets(l.ball[i])) return 0; Shape s = l.shape[i]; if (l.fine[i]) s.form = l.fine[i]; const V3 lens = q.mid + q.d * q.far_; int n = 0; for (int k = 0; k < q.him.n && n < 2; ++k) n += Blocks(l.obj[i], s, q.him.p[k], lens); return n; };
            const auto before_ = [&](int i, const Look& q, float more) {   // on the camera's side of him, and over his place in the picture
                const CutObj& o = l.obj[i]; const V3 w = l.ball[i].mid - q.mid; const float at = Dot(w, q.d); if (at <= 24 || Dot(w, c) - std::min(Reach(o, c), 64.f) <= 0) return false; const float t = 1 / std::max(0.2f, 1 - at / q.far_); const V3 v = w - q.d * at; const float x = std::fabs(Dot(v, r)) - Reach(o, r), y = Dot(v, q.up), h = Reach(o, q.up); return x * t < kStrictWide + more && (y - h) * t < kStrictHigh + more && (y + h) * t > -kStrictWide - more; };
            std::unordered_map<int, int> lump_; std::vector<int>& soon = strictSoon; front.clear(); soon.clear(); const auto lump = [&](int i) { if (lumpOf[i] >= 0) lump_[lumpOf[i]] = 1; };
            for (size_t k = 0; k < some.size(); ++k) { const int i = some[k]; const bool was = okLate[i] < kNone; bool ok = (k < asked || own_[i]) && hits(i, look[0]) >= 2; if (!ok && own1 && !again_[i]) for (size_t q = looks; q < look.size() && !ok; ++q) ok = hits(i, look[q]) >= 2; if (!ok && was) for (size_t q = 0; q < looks && !ok; ++q) ok = hits(i, look[q]) > 0; if (ok) { okay[i] = 1; front.push_back(i); lump(i); } else if (!was && !own_[i]) for (size_t q = 5; q < looks; ++q) if (hits(i, look[q]) >= 2) { soon.push_back(i); break; } }
            const auto kept = [&](int j) { if (okLate[j] >= kNone) return false; for (size_t q = 0; q < looks; q += q ? 1 : 5) if (before_(j, look[q], 40)) return true; return false; };   // it is gone: as long as it lies over him now or in a moment
            if (!lump_.empty()) for (int i : some) if (!okay[i] && lumpOf[i] >= 0 && lump_.count(lumpOf[i]) && (!only.load() || kept(i) || (!again_[i] && before_(i, look[0], 0)))) { okay[i] = 1; front.push_back(i); }   // (one placed thing of many parts: a whole front with its columns, its walls and its steps. What of it hides nothing of him stays)
            const auto each = [&](int g, auto&& with) { for (int e = l.near1[g]; e < l.near1[g + 1]; ++e) with(l.nears[e]); for (int e = l.first[g]; e < l.first[g + 1]; ++e) with(l.holds[e]); for (int e = l.tie1[g]; e < l.tie1[g + 1]; ++e) with(l.ties[e]); };
            for (size_t k = 0; k < front.size(); ++k) each(front[k], [&](int j) { if (j > 0 && j < l.n && !okay[j] && (mark[j] || again_[j]) && (kept(j) || (mark[j] && before_(j, look[0], 0)))) { okay[j] = 1; front.push_back(j); } });
            for (size_t k = 0; k < soon.size(); ++k) each(soon[k], [&](int j) { if (j > 0 && j < l.n && !okay[j] && (mark[j] || again_[j]) && kept(j)) { okay[j] = 1; front.push_back(j); soon.push_back(j); } });   // what will go in a moment holds down what is gone already, and takes nothing itself yet
            for (int i : front) { okLate[i] = 0; if (own_[i]) okEnd[i] = kBare; else if (!again_[i]) okEnd[i] = EndOf(in, i, l.ball[i].mid.x, l.ball[i].mid.y); if (okEnd[i] < -kNone / 2 || (own1 && okEnd[i] >= kNone)) okEnd[i] = kBare; }   // (outdoors the map takes nothing: what goes goes here)
            if (own1 && look.size() > 5) { const size_t at_ = look.size(); for (int i : some) if (!okay[i] && okLate[i] > kStrictHold && okLate[i] < kStrictLong) { if (std::fabs(strictGo.z) > 60 || (in.inside && mark[i] && okLate[i] < 2 * kStrictHold)) { okay[i] = 1; continue; } /* (on stairs, and in a house of many rooms: the next room and the storey he comes to have the same things before them) */ if (look.size() == at_) for (int k = 0; k < 16; ++k) { const float far1 = k < 8 ? kStrictRound : kStrictRound / 2, x = std::cos(k * 0.7853982f) * far1, y = std::sin(k * 0.7853982f) * far1; from_(feet + V3{ x, y, 0 }, cam + V3{ x, y, 0 }); } for (size_t q = at_; q < look.size() && !okay[i]; ++q) if (hits(i, look[q]) >= 2) okay[i] = 1; } } }
        for (int i : some) if (okay[i] || okLate[i] <= kStrictHold) { const float to = okEnd[i] < kNone / 2 && okEnd[i] > kBare ? okEnd[i] : l.span[i].low < feet.z - 100 ? (own1 ? std::max(line, feet.z + kBase) : feet.z) : kBare; /* what reaches under his floor stays up to it: it hides nothing there */ if (own1 || again_[i] || (only.load() && !mark[i])) { stays[i] = 0; const bool had_ = mark[i] != 0; if (giv[i] == 3 && !only.load()) continue; if (!had_) Take(i, kWay, to); if (own1 && mark[i] && !again_[i] && cutAt[i] <= kBare && l.obj[i].flags & (kBuild | kFrame) && l.span[i].low < feet.z + 24 && Away(l.obj[i], feet + strictGo * kStrictAhead[2]) < kSoonFoot) cutAt[i] = std::max(line, feet.z + kBase); /* (he is about to be in it or under it: it keeps its foot, as what carries him does) */ } } else { okLate[i] = kNone; if (again_[i] || own_[i]) continue; ++spared_; if (mark[i]) { mark[i] = 0; cutAt[i] = kBare; } stays[i] = 1; }   // (stays: of every one, else the map of heights takes what the choice had left to it and the plan had made whole)
        gone.erase(std::remove_if(gone.begin(), gone.end(), [&](int i) { return !mark[i]; }), gone.end());
    }
    std::vector<unsigned char> strictAgain, strictOwn; std::vector<int> strictSoon;
    // The last word named what goes. What hung on that hangs in the air now: signs, vents, windows, the roof over a wall. It goes in the same plan, by the same rules of what carries what as above, asked of what really goes
    int hungN = 0;   // so many
    void Hung(const Links& l, const In& in, V3 feet, V3 cam, V3 c)
    {
        const size_t from_ = gone.size(); hungN = 0; if (gone.empty()) return; for (int i : gone) if (cutAt[i] > kBare && Skin(l, i)) cutAt[i] = kBare;   /* (a stain has no low rest of its own: it ended higher than the wall it is on) */ size_t had; int k = 0; do { had = gone.size(); Loose(l, in, feet, cam, c); } while (gone.size() != had && ++k < 6);
        for (size_t q = from_; q < gone.size(); ++q) { const int i = gone[q]; if (Dot(l.ball[i].mid - feet, c) + Reach(l.obj[i], c) <= kOnlyFrom) { mark[i] = 0; cutAt[i] = kBare; stays[i] = 1; continue; } stays[i] = 0; ++hungN; }   // (what lies behind his plane is not cut, whatever it hung on)
        gone.erase(std::remove_if(gone.begin() + from_, gone.end(), [&](int i) { return !mark[i]; }), gone.end());
    }
    // Loose things last of all, so in the same frame as what carries them, both ways: one goes when all it lies on goes there, or ends lower than it lies; on another loose thing down the whole pile. What lies on the ground, or on nothing that is known, stays
    int floating = 0;   // of the latter
    void Ride(const Links& l, const In& in)
    {
        floating = 0; for (size_t k = 0; k < l.riders.size(); ++k) { const int i = l.riders[k]; if (l.ride1[k] == l.ride1[k + 1]) { ++floating; continue; } bool holds = false; for (int e = l.ride1[k]; e < l.ride1[k + 1] && !holds; ++e) { const int j = l.ride[e]; holds = !j || (l.obj[j].flags & kRides ? !mark[j] : EndOf(in, j, l.ball[i].mid.x, l.ball[i].mid.y) >= l.span[i].low - 4); } if (!holds && !mark[i]) { cutAt[i] = kBare; mark[i] = kHung; gone.push_back(i); } }
    }
    // The second pass, with In::given: from what surely stands (the ground, his floor and what is lower, what may not go) through every contact that remains. Of a thing that ends at a height, or is left to the map, only what is under that height keeps anything. What this
    // does not reach hangs in the air: it goes, when it hung together with the ground before; and when it never did (the makers left it so, or no contact is known), only if it touches what goes, itself or through others, or lies close to that on the camera's side of him
    std::vector<unsigned char> stood, shaky; std::vector<int> wires, loose, by_;   // stood: 1 it stands; by_: on what (OBJPLAN_BY)
    float EndOf(const In& in, int i, float x, float y) const { if (mark[i]) return cutAt[i] <= kBare ? -kNone : Through(i) && Kept(i, x, y) ? cutAt[i] + leanHigh : cutAt[i]; if (giv[i] != 3 || stays[i] || !in.level) return kNone; if (in.map) { const float h = in.map->At(x, y); return h < kNone ? std::max(h, line) : kNone; } const int u = (int)std::floor((x - in.footX) / 32), v = (int)std::floor((y - in.footY) / 32); if (u < 0 || v < 0 || u >= In::kFeet || v >= In::kFeet) return kNone; const float h = in.level[v * In::kFeet + u]; return h < kNone ? std::max(h, line) : kNone; }
    std::vector<unsigned char> hangs_, fell_;
    bool Leans(const Links& l, const In& in, V3 feet, int i)
    {
        const CutObj& o = l.obj[i]; if (!mark[i] && giv[i] != 4 && !(l.is[i] & (Links::kStill | Links::kWith)) && (Skin(l, i) || (Spread(l, i) && l.ball[i].r > 32 && !(l.is[i] & Links::kGround) && l.span[i].low > l.soil[i] + 12 && l.span[i].high > feet.z + kFloor))) return true;   /* (rubbish spread over two floors goes with the one that carries most of it) */ if (mark[i] || o.flags & (kBuild | kFrame | kNever | kRides | kRock | kMoves) || !(l.is[i] & Links::kPiece) || l.is[i] & (Links::kGround | Links::kStill | Links::kWith | Links::kFlat) || l.other[i] || giv[i] == 4 || l.span[i].high <= feet.z + kFloor) return false; if (o.flags & kHangs) return true; if (o.flags & kLeaf) return false;
        const float low = l.span[i].low; if (low <= l.soil[i] + 12) return false; if (OnFloor(l, in, i) && low <= own + 20) return false; for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) if (const int j = l.bys[e]; (l.span[j].high <= low + 24 || l.is[j] & Links::kFlat) && Linker::Under(l, i, j, 12)) return false; return true;
    }
    struct Spot { int by, cell; V3 at; }; std::unordered_map<int, std::vector<Spot>> spots_; int spotsOf = -1;   // where a thing touches others, as long as the links are the same
    const std::vector<Spot>& Touches(const Links& l, int i)
    {
        if (spotsOf != l.number) { spots_.clear(); spotsOf = l.number; } const auto got = spots_.try_emplace(i); std::vector<Spot>& v = got.first->second; if (got.second) { const auto ask = [&](int j) { if (j == i || !(l.is[j] & Links::kHere) || l.obj[j].flags & (kNever | kRides) || (l.obj[j].flags & kLeaf && (l.obj[j].flags & kHangs || !(l.obj[i].flags & kHangs)))) return;   /* a tree holds vines, a vine nothing */ for (const Spot& s : v) if (s.by == j) return; const size_t had = v.size(); Linker::Spots(l.obj[j], l.shape[j], l.obj[i], l.shape[i], kTouch, [&](int k, const V3& p) { v.push_back({ j, k, p }); }); if (v.size() == had && l.ball[j].r < l.ball[i].r) Linker::Spots(l.obj[i], l.shape[i], l.obj[j], l.shape[j], kTouch, [&](int, const V3& p) { const CutObj& o = l.obj[i]; int c[3]; for (int q = 0; q < 3; ++q) c[q] = std::clamp((int)std::floor((Dot(p - Of(o.mid), Of(o.axis[q])) + o.half[q]) * 4 / std::max(o.half[q], 0.1f)), 0, 7); v.push_back({ j, (c[2] * 8 + c[1]) * 8 + c[0], p }); }); }; for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) ask(l.bys[e]); for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) ask(l.nears[e]); for (int e = l.from1[i]; e < l.from1[i + 1]; ++e) ask(l.from[e]); } return v;
    }
    // Do two things really touch, by their triangles: 1 yes (at most some 20 units apart), 0 no, 2 of one only its cells are known. The contacts of the links are those of cells, up to 128 wide for what is smaller than large: they name holders that are a hand's breadth or a yard away. Kept as long as both shapes are the same
    std::unordered_map<uint64_t, unsigned char> real_;
    static bool Close_(const CutObj& a, const CutForm& fa, const CutObj& b, const CutForm& fb, V3 mid, V3 half, int& left)
    {
        if (--left < 0) return true; if (!Linker::Has(a, fa, b, mid, half, kTouch) || !Linker::Has(b, fb, b, mid, half, 0)) return false; const float most = std::max({ half.x, half.y, half.z }); if (most <= 6) return true;
        const int k = half.x == most ? 0 : half.y == most ? 1 : 2; (k == 0 ? half.x : k == 1 ? half.y : half.z) = most / 2; const V3 d = Of(b.axis[k]) * (most / 2); return Close_(a, fa, b, fb, mid - d, half, left) || Close_(a, fa, b, fb, mid + d, half, left);
    }
    int Real(const Links& l, int a, int b)
    {
        if (!l.fine[a] || !l.fine[b]) return 2; if (l.ball[a].r < l.ball[b].r || (l.ball[a].r == l.ball[b].r && a > b)) std::swap(a, b); if (real_.size() > 300000) real_.clear(); const auto got = real_.try_emplace((uint64_t)l.cast[a] << 32 | l.cast[b], (unsigned char)0); if (!got.second) return got.first->second;
        const CutObj& o = l.obj[b]; int left = 20000; return got.first->second = !Linker::Apart(l.obj[a], o, kTouch) && Close_(l.obj[a], *l.fine[a], o, *l.fine[b], Of(o.mid), Of(o.half), left);
    }
    static bool Bears(const Links& l, int a, int b)   // can a carry b, once they touch: what is under it, what it hangs from, what is clearly bigger (of large frames: what is about as big). A bush nothing but vines and what is small
    {
        const unsigned f = l.obj[a].flags, g = l.obj[b].flags; const float ra = l.ball[a].r, rb = l.ball[b].r; const bool firm = f & (kBuild | kFrame | kRock); if (firm) return true; if (f & kLeaf) return (g & kHangs && ra > rb) || ra > 2 * rb;
        if (g & (kBuild | kFrame | kRock)) return ra > 0.5f * rb && Linker::Under(l, b, a, 24); return ra > (rb < 150 ? 1.5f : 0.6f) * rb || Linker::Under(l, b, a, 24) || l.span[a].low >= l.span[b].high - 0.35f * (l.span[b].high - l.span[b].low);
    }
    // A plane on a wall: a stain, a window or a piece of facade put on. The wall behind it carries what seems to hang on it: it reached from the low rest of a cut wall up to three fans on the third floor, and kept them, their pipes and itself in the air
    static bool Sheet(const CutObj& o) { if (!(o.flags & kBuild) || o.flags & (kFrame | kMoves)) return false; int k = 0; for (int q = 1; q < 3; ++q) if (o.half[q] < o.half[k]) k = q; return o.half[k] < 2 && std::fabs(o.axis[k][2]) < 0.5f; }
    bool Skin(const Links& l, int i) { if (!Sheet(l.obj[i])) return false; const std::vector<int>& v = Bearers(l, i); return std::any_of(v.begin(), v.end(), [&](int j) { return l.obj[j].flags & kBuild && l.ball[j].r > l.ball[i].r && !Sheet(l.obj[j]); }); }   // (one that lies on nothing bigger is a wall itself)
    static bool Mine(const Links& l, int a, int b) { return l.obj[a].ref && l.obj[a].ref == l.obj[b].ref; }   // parts of one collection
    static bool Within(const Links& l, int a, int b) { const CutObj& o = l.obj[b]; const V3 d = l.ball[a].mid - l.ball[b].mid; for (int q = 0; q < 3; ++q) if (std::fabs(o.axis[q][2]) < 0.7f && std::fabs(Dot(d, Of(o.axis[q]))) > o.half[q]) return false; return true; }   // the middle of a lies within the walls of b
    static bool Spread(const Links& l, int a) { return !(l.obj[a].flags & (kBuild | kFrame | kRock | kLand)) && l.is[a] & Links::kFlat && l.span[a].high - l.span[a].low < 48; }   // rubbish, a rug: where both it and what stands on it touch the same bigger thing, it is that one that carries
    std::unordered_map<int, std::vector<int>> bearers_; int bearersOf = -1; std::vector<unsigned char> brushed;   // brushed: by number: something it touches or that holds it goes
    const std::vector<int>& Bearers(const Links& l, int i)   // what really carries it; when nothing it touches could, all of that. Empty: it touches nothing, or not all of it is known
    {
        if (bearersOf != l.number) { bearers_.clear(); bearersOf = l.number; } const auto got = bearers_.try_emplace(i); std::vector<int>& v = got.first->second; if (!got.second || l.other[i] || !l.fine[i]) return v; std::vector<int> seen, all_, spread; bool known = true;
        const auto ask = [&](int j) { if (j <= 0 || j == i || !known || !(l.is[j] & Links::kHere) || l.obj[j].flags & (kNever | kRides) || l.other[j] || std::find(seen.begin(), seen.end(), j) != seen.end()) return; seen.push_back(j); const int r = Real(l, j, i); if (r == 2) { known = false; return; } if (!r) return; all_.push_back(j); if (Bears(l, j, i)) (Sheet(l.obj[j]) || (l.ball[i].r > 48 && Spread(l, j)) ? spread : v).push_back(j); };
        for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) ask(l.bys[e]); for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) ask(l.nears[e]); for (int e = l.from1[i]; e < l.from1[i + 1]; ++e) ask(l.from[e]); if (!known) { v.clear(); return v; } const size_t firm_ = v.size(); for (int s : spread) if (std::none_of(v.begin(), v.begin() + firm_, [&](int x) { return l.ball[x].r > l.ball[s].r && Real(l, x, s) == 1; })) v.push_back(s); if (v.empty()) v = all_;
        if (l.obj[i].flags & kBuild && std::any_of(v.begin(), v.end(), [&](int j) { return Mine(l, i, j) && l.is[j] & Links::kGround && l.ball[j].r > l.ball[i].r; })) { const auto body = [&](int j) { return Mine(l, i, j) && l.is[j] & Links::kGround && l.ball[j].r > l.ball[i].r && Within(l, i, j); }; const bool in_ = std::any_of(v.begin(), v.end(), body); v.erase(std::remove_if(v.begin(), v.end(), [&](int j) { return in_ ? !body(j) : l.obj[j].flags & kBuild && !Mine(l, i, j); }), v.end()); } return v;   // the stairs and floors in a house made in one piece, and what is on its roof, belong to its walls: that they stand on one another, or touch the neighbour's wall, does not carry them
    }
    std::unordered_map<int, std::vector<int>> nigh_; int nighOf = -1;
    const std::vector<int>& Nigh(const Links& l, int i)   // of a thing that touches nothing (a sign on arms that are not part of it): what is closest to it, up to 200 away
    {
        if (nighOf != l.number) { nigh_.clear(); nighOf = l.number; } const auto got = nigh_.try_emplace(i); std::vector<int>& v = got.first->second; if (!got.second) return v; std::vector<int> some_; for (int j : l.live) { const V3 d = l.ball[j].mid - l.ball[i].mid; const float r = l.ball[i].r + l.ball[j].r + 200; if (j != i && Dot(d, d) < r * r && !l.other[j] && !(l.obj[j].flags & (kNever | kRides | kLeaf)) && (l.obj[j].flags & (kBuild | kFrame | kRock) || l.ball[j].r > l.ball[i].r)) some_.push_back(j); }
        for (float gap : { 16.f, 30.f, 60.f, 100.f, 200.f }) { for (int j : some_) if (!Linker::Apart(l.obj[i], l.obj[j], gap)) v.push_back(j); if (!v.empty()) break; } return v;
    }
    std::unordered_map<int, std::vector<int>> liesOn_; int liesOf = -1; std::vector<unsigned char> over_;   // over_: by number: what is right under it has gone
    const std::vector<int>& LiesOn(const Links& l, int g)   // what lies or stands on it or in it, by the shapes and not by the contacts: things that touch one another name each other as holders, and not what carries them all
    {
        if (liesOf != l.number) { liesOn_.clear(); liesOf = l.number; } const auto got = liesOn_.try_emplace(g); std::vector<int>& v = got.first->second; if (!got.second || l.ball[g].r < 32) return v; const V3 m = l.ball[g].mid; const float x = Reach(l.obj[g], { 1, 0, 0 }), y = Reach(l.obj[g], { 0, 1, 0 });
        for (int i : l.live) { const V3 d = l.ball[i].mid - m; if (i == g || std::fabs(d.x) > x || std::fabs(d.y) > y || l.span[i].low > l.span[g].high + 24 || l.span[i].low < l.span[g].low - 8 || l.obj[i].flags & (kBuild | kFrame | kNever | kRides | kRock) || l.is[i] & Links::kStill || l.span[i].low <= l.soil[i] + 12 || l.ball[i].r > l.ball[g].r) continue; if (Linker::Under(l, i, g, 24)) v.push_back(i); } return v;
    }
    bool Hangs(const Links& l, const In& in, int i)   // is enough of what it hangs on still there
    {
        const std::vector<Spot>& v = Touches(l, i);
        std::array<unsigned char, 512> at = {}; float top = -kNone, left = -kNone; for (const Spot& s : v) { const bool out = (mark[s.by] && cutAt[s.by] <= kBare) || (!fell_.empty() && fell_[s.by]), good = !out && s.at.z <= EndOf(in, s.by, s.at.x, s.at.y); at[s.cell] |= good ? 2 : 1; top = std::max(top, s.at.z); if (good) left = std::max(left, s.at.z); }
        int all_ = 0, on = 0; for (unsigned char q : at) all_ += q != 0, on += (q & 2) != 0; return !all_ || ((l.obj[i].flags & kHangs ? on * 3 >= all_ * 2 : on * 2 >= all_) && top - left <= std::clamp((l.span[i].high - l.span[i].low) / 4, 40.f, 64.f));
    }
    void Loose(const Links& l, const In& in, V3 feet, V3 cam, V3 c)
    {
        loose.clear(); if (gone.empty() && std::none_of(l.live.begin(), l.live.end(), [&](int i) { return giv[i] == 3 && !stays[i]; })) return; stood.assign(l.n, 0); queue.clear(); const auto whole = [&](int i) { return !mark[i] && (giv[i] != 3 || stays[i] || !in.level); }; const auto away_ = [&](int i) { return mark[i] && cutAt[i] <= kBare; };
        // Its carrier has gone: what was right under it, or, where it is on no floor, all that held it. Then nothing lets it stand but a way from what stands: not that it lies lower than his floor, nor that he could walk there (a chair in a cabin made in one piece, what lies in a wreck beside the road)
        over_.assign(l.n, 0); for (int g : gone) if (away_(g) || Through(g)) for (int i : LiesOn(l, g)) if (away_(g) || EndOf(in, g, l.ball[i].mid.x, l.ball[i].mid.y) <= l.span[i].low - 4) over_[i] = 1;
        brushed.assign(l.n, 0); const auto brush = [&](int g) { for (int e = l.near1[g]; e < l.near1[g + 1]; ++e) brushed[l.nears[e]] = 1; for (int e = l.first[g]; e < l.first[g + 1]; ++e) brushed[l.holds[e]] = 1; for (int e = l.tie1[g]; e < l.tie1[g + 1]; ++e) brushed[l.ties[e]] = 1; }; for (int g : gone) brush(g);
        const auto off = [&](int j, int i) { return mark[j] && EndOf(in, j, l.ball[i].mid.x, l.ball[i].mid.y) <= l.span[i].low - 4; };   // gone, or cut so low that it does not reach up to it
        const auto bare = [&](int i) { if (!brushed[i] || (l.obj[i].flags & kBuild && l.span[i].low < own + 24)) return false; const std::vector<int>& v = Bearers(l, i); return !v.empty() && std::all_of(v.begin(), v.end(), [&](int j) { return off(j, i); }); };   // all that really carried it has gone
        const auto lost_ = [&](int i) { if (l.is[i] & Links::kStill || l.obj[i].flags & (kFrame | kNever | kRides) || foot[i] || l.span[i].low <= l.soil[i] + 12) return false; if (bare(i)) return true; if (l.obj[i].flags & (kBuild | kRock)) return false; bool any = false, all = true; for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) if (const int j = l.bys[e]) { any = true; all = all && off(j, i); } return over_[i] || (any && all && !OnFloor(l, in, i)); };
        const auto sure = [&](int i) { if (l.is[i] & Links::kStill || giv[i] == 4) return true; if (lost_(i) || (shaky[i] && Skin(l, i))) return false; return l.is[i] & Links::kGround || (l.span[i].low < own - kUnderFoot && !(l.obj[i].flags & kHangs && l.is[i] & Links::kPiece)) || (l.is[i] & Links::kFlat && std::fabs(l.span[i].high - own) < 48); };
        const auto weak = [&](int i) { return l.span[i].high <= feet.z + kFloor || (whole(i) && !(l.is[i] & Links::kWith) && Low(l, i, feet, cam) && OnFloor(l, in, i)); };
        // The storeys over him: what is no part of the building, but stands or hangs on it up there (frames, lift shafts, rubble, signs on the roof), goes with it when most of what it is joined to does
        for (size_t was = 0, now_ = 1; was != now_;) { was = gone.size(); for (int i : l.live) { if (away_(i) || giv[i] < 1 || giv[i] > 3 || l.obj[i].flags & (kBuild | kNever) || !(l.is[i] & Links::kPiece) || l.is[i] & (Links::kGround | Links::kStill) || l.span[i].low < feet.z + kOverHim || !Shown(l, i)) continue; float all = 0, out = 0; bool house_ = false; for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) { const int j = l.nears[e]; const float w = std::min(l.ball[j].r, l.ball[i].r); const bool part = l.obj[j].flags & kBuild; if (!part && l.span[j].low < feet.z + kOverHim) continue; all += w * w; if (away_(j)) { out += w * w; house_ = house_ || part || why[j] == kHung || mark[j] == kHung; } } if (house_ && out > all * 0.5f) Fall(i, feet); } now_ = gone.size(); }
        const auto holds = [&](int a, int b) { if (whole(a) && whole(b)) return true; const bool hung_ = whole(b) && !(l.is[b] & Links::kPiece) && l.ball[b].r <= l.ball[a].r; if (l.ball[a].r < l.ball[b].r) std::swap(a, b); const auto ends = [&](int k, float x, float y) { return EndOf(in, k ? b : a, x, y); }; if (hung_) { if (mark[a] && cutAt[a] > kBare && !Through(a) && (cutAt[a] >= l.span[b].high || cutAt[a] <= l.span[b].low)) return cutAt[a] >= l.span[b].high; for (float g : { kTouch, kArm }) if (Linker::MeetsBelow(l.obj[a], l.shape[a], l.obj[b], l.shape[b], g, [](int, float, float) { return kNone; })) return Linker::Kept(l.obj[a], l.shape[a], l.obj[b], l.shape[b], g, ends) >= 0.5f; return false; } return Linker::MeetsBelow(l.obj[a], l.shape[a], l.obj[b], l.shape[b], kTouch, ends) || (!(l.is[b] & Links::kPiece) && Linker::MeetsBelow(l.obj[a], l.shape[a], l.obj[b], l.shape[b], kArm, ends)); };
        // shook: something it is joined to goes, is cut or falls: then only what really carries it keeps it (Links::soft)
        std::vector<unsigned char>& shook = shaky; shook.assign(l.n, 0); const auto shake = [&](int i) { bool any = false; for (int e = l.tie1[i]; e < l.tie1[i + 1]; ++e) if (const int j = l.ties[e]; !shook[j]) shook[j] = 1, any = any || stood[j]; return any; }; for (int i : gone) shake(i); for (int i : l.live) if (giv[i] == 3 && !stays[i] && !mark[i]) shake(i);
        // A big thing that is no part of a building and has no foot of its own (a board on a wall, a vine, a frame let into a wall) is held by all it hangs on together: when more than half of that goes (of a vine a third), or it would stand out far over the edge of what is left, the low rest of a wall under it keeps it no more
        hangs_.assign(l.n, 0); const auto kept = [&](int i) { if (!shook[i]) return true; unsigned char& h = hangs_[i]; if (!h) h = Leans(l, in, feet, i) && !Hangs(l, in, i) ? 2 : 1; return h == 1; };
        const auto end = [&](int a, int b) { return (stood[a] || (!away_(a) && (l.other[a] == b || l.tied[a] == b))) && holds(a, b); };   // of a thing held at both ends; two planks nailed to each other do not wait for each other
        const auto rests = [&](int i) { if (l.obj[i].flags & (kNoTouch | kRides)) return false; const V3 d = Of(l.obj[i].axis[Linker::Longest(l.obj[i])]); const float half_ = l.obj[i].half[Linker::Longest(l.obj[i])] * 0.1f; float lo = kNone, hi = -kNone; for (const Spot& s : Touches(l, i)) if (stood[s.by] && !Sheet(l.obj[s.by]) && s.at.z <= EndOf(in, s.by, s.at.x, s.at.y)) { const float at = Dot(s.at - l.ball[i].mid, d); lo = std::min(lo, at); hi = std::max(hi, at); } return lo <= half_ && hi >= -half_; };   // a capstone, a beam over many posts: long, but its middle lies on or between what stands, whichever of them were taken for its two ends
        const auto lies = [&](int a, int b) { const V3 m = l.ball[b].mid; const float low = l.span[b].low; return !(l.obj[b].flags & kNoTouch) && l.span[a].low < low + 8 && l.span[a].high > low - 12 && holds(a, b) && Blocks(l.obj[a], l.shape[a], { m.x, m.y, std::min(m.z, low + 24) }, { m.x, m.y, low - 12 }); };
        wires.clear(); for (int i : l.live) if (l.other[i] && !away_(i)) wires.push_back(i);
        const auto bears = [&](int a, int b) { if (!brushed[b] || l.other[b] || l.obj[b].flags & kFrame) return true; const std::vector<int>& v = Bearers(l, b); return v.empty() || std::find(v.begin(), v.end(), a) != v.end(); };
        std::unordered_map<int, std::vector<int>> borne; for (int i : l.live) if (brushed[i] && !l.other[i] && !(l.obj[i].flags & (kFrame | kNever | kRides))) for (int j : Bearers(l, i)) borne[j].push_back(i);   // borne: what each of them carries, by the triangles
        const auto flood = [&] { for (size_t k = 0;;) { for (; k < queue.size(); ++k) { const int a = queue[k]; if (const auto e = borne.find(a); e != borne.end()) for (int b : e->second) if (!stood[b] && !away_(b) && kept(b) && holds(a, b)) { stood[b] = 1; queue.push_back(b);
#ifdef OBJPLAN_BY
            by_.resize(l.n); by_[b] = a;
#endif
            }
            for (int e = l.tie1[a]; e < l.tie1[a + 1]; ++e) if (const int b = l.ties[e]; !stood[b] && !away_(b) && !(l.soft[e] && shook[b]) && !(l.obj[a].flags & kNoTouch && (l.other[a] == b || l.tied[a] == b)) && kept(b) && bears(a, b) && (l.other[b] ? (end(l.other[b], b) && end(l.tied[b], b)) || lies(a, b) : holds(a, b))) { stood[b] = 1; queue.push_back(b);
#ifdef OBJPLAN_BY
            by_.resize(l.n); by_[b] = a;
#endif
        } } const size_t had = queue.size(); for (int i : wires) if (!stood[i] && ((end(l.other[i], i) && end(l.tied[i], i) && (stood[l.other[i]] || stood[l.tied[i]])) || (kept(i) && rests(i)))) { stood[i] = 1; queue.push_back(i); } if (queue.size() == had) break; } };   // (a wire: both ends)
        fell_.clear(); for (int round_ = 0; round_ < 6; ++round_) { if (round_) { fell_.assign(l.n, 0); for (int i : l.live) fell_[i] = !stood[i] && !away_(i); } std::fill(hangs_.begin(), hangs_.end(), 0); std::fill(stood.begin(), stood.end(), 0); queue.clear();
        for (int i : l.live) if (!away_(i) && sure(i)) { stood[i] = 1; queue.push_back(i);
#ifdef OBJPLAN_BY
            by_.resize(l.n); by_[i] = 0;
#endif
        }
        flood();
        // What is low and stands on a floor stands, though no contact is known; but not when that floor is a thing itself that nothing carries (what lies on the landing of a bridge does not keep the bridge)
        front.clear(); for (int i : l.live) if (!stood[i] && !away_(i) && weak(i)) front.push_back(i); std::sort(front.begin(), front.end(), [&](int a, int b) { return l.span[a].low < l.span[b].low || (l.span[a].low == l.span[b].low && a < b); });
        for (int i : front) { if (stood[i] || lost_(i)) continue; bool any = !(l.is[i] & Links::kPiece) && l.by1[i] < l.by1[i + 1], good = false; const auto look = [&](int j) { if (!good && j > 0 && j < l.n && j != i && l.is[j] & Links::kHere && Linker::Under(l, i, j, 24)) { any = true; good = stood[j] && !off(j, i); } }; for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) look(l.bys[e]); for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) look(l.nears[e]); for (int e = l.tie1[i]; e < l.tie1[i + 1]; ++e) look(l.ties[e]); if (any && !good) continue; stood[i] = 1; queue.clear(); queue.push_back(i); flood(); }
        bool more_ = false; for (int i : l.live) if (!stood[i] && !away_(i)) more_ = shake(i) || more_; if (!more_) break; }   // what falls shakes what it is joined to: once more, until nothing new falls
        for (int i : l.live) if (!stood[i] && !away_(i) && (sideOf[i] == kBehind ? lost_(i) : l.span[i].high > feet.z + kFloor || lost_(i))) loose.push_back(i);
        // the foot of a scaffold's post lies on the ground, but it is nothing without the post
        for (size_t k = 0; k < gone.size(); ++k) if (const int g = gone[k]; l.obj[g].flags & kFrame && cutAt[g] <= kBare) for (int e = l.kin1[g]; e < l.kin1[g + 1]; ++e) { const int i = l.kin[e]; if (mark[i] || foot[i] || Fixed(i) || !(l.obj[i].flags & kFrame) || l.is[i] & (Links::kPiece | Links::kStill) || l.span[i].high > feet.z + kFloor) continue; bool all = true; for (int q = l.kin1[i]; q < l.kin1[i + 1] && all; ++q) all = away_(l.kin[q]) || l.span[l.kin[q]].high <= l.span[i].high; if (all) Fall(i, feet); }
        // what never hung together with the ground: only that which touches what goes
        const size_t n = loose.size(); front.clear(); for (int i : gone) if (cutAt[i] <= kBare && !(l.is[i] & Links::kRooted)) front.push_back(i); held.assign(l.n, 0); for (int i : front) held[i] = 1; for (size_t k = 0; k < front.size(); ++k) for (int e = l.tie1[front[k]]; e < l.tie1[front[k] + 1]; ++e) if (const int j = l.ties[e]; !held[j] && !(l.is[j] & Links::kRooted)) { held[j] = 1; front.push_back(j); }
        for (size_t k = 0; k < n; ++k) { const int i = loose[k]; if (l.is[i] & Links::kRooted || held[i]) { Fall(i, feet); if (!mark[i] && !Behind(i) && lost_(i)) { mark[i] = kHung; gone.push_back(i); } continue; } if (l.ball[i].r > 48) { const std::vector<int>& v = Nigh(l, i); if (!v.empty() && std::all_of(v.begin(), v.end(), [&](int j) { return off(j, i); })) { Fall(i, feet); continue; } } if (!Shown(l, i) || Dot(l.ball[i].mid - feet, c) < 24) continue; for (int g : gone) if (cutAt[g] <= kBare || (Through(g) && off(g, i))) { const V3 d = l.ball[g].mid - l.ball[i].mid; const float b = l.ball[g].r + l.ball[i].r + kArm; if (Dot(d, d) < b * b && !Linker::Apart(l.obj[i], l.obj[g], kArm)) { Fall(i, feet); break; } } }
    }
    void Fall(int i, V3 feet) { cutAt[i] = kBare; Take(i, kHung); late[i] = 0; from[i] = feet; alone[i] = 0; }
    std::vector<int> rests, more, front, groupOf; std::vector<std::pair<int, V3>> frayed; /* the ends, and where he stood when one was in the way */ bool again = true; V3 sliceAt = { 1e9f, 0, 0 }, sliceTo = { 0, 0, 0 };
    // Of a building that is opened, chosen or not: a part no larger than kSingle (a panel of 512 x 512) that has lost kLone of what it was joined to, or kFrayed when it hides some of him or of the ground; one lower or narrower than kScrap that has lost its neighbours on two sides or more, and a panel that has lost them on two opposite sides or three. It ends where most of its neighbours do
    template<class F> void Between(const Links& l, V3 feet, V3 cam, V3 c, V3 r, const F& hides)
    {
        restCut.clear(); const auto left = [&](int i) { return mark[i] || (giv[i] == 3 && !stays[i]) || std::find(rests.begin(), rests.end(), i) != rests.end(); }; front.clear(); for (int g : gone) if (l.is[g] & Links::kPiece) for (int e = l.near1[g]; e < l.near1[g + 1]; ++e) front.push_back(l.nears[e]);
        std::sort(front.begin(), front.end()); front.erase(std::unique(front.begin(), front.end()), front.end()); front.erase(std::remove_if(front.begin(), front.end(), [&](int i) { const CutObj& o = l.obj[i]; return mark[i] || giv[i] == 4 || !stays[i] || !(l.is[i] & Links::kPiece) || !(o.flags & kBuild) || l.is[i] & Links::kStill || o.flags & (kFrame | kLand | kMoves) || l.ball[i].r > kSingle || l.span[i].high <= feet.z + kFloor || Dot(l.ball[i].mid - feet, c) < 60 || std::fabs(Dot(l.ball[i].mid - feet, r)) > (want[i] ? 1300 : 1000) + l.ball[i].r || Beneath(l, i) || Low(l, i, feet, cam); }), front.end());
        for (int turn = 0; turn < 3; ++turn) { const size_t n = rests.size(); for (int i : front) { if (left(i)) continue; const CutObj& o = l.obj[i]; const int u = o.half[0] * (1 - std::fabs(o.axis[0][2])) >= o.half[1] * (1 - std::fabs(o.axis[1][2])) ? 0 : 1; float x = o.axis[u][0], y = o.axis[u][1]; const float len = std::hypot(x, y); if (len < 0.1f) { x = 1; y = 0; } else { x /= len; y /= len; }
                const float wide = 2 * std::max(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })), high = l.span[i].high - l.span[i].low, back = want[i] && why[i] == kOver ? kSliceMore : 0; const bool scrap = !(std::min(wide, high) > kPanel || (l.is[i] & Links::kFlat && wide > kPanel)); float all = 0; for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) if (const int j = l.nears[e]; l.is[j] & Links::kPiece && !(l.is[j] & Links::kStill) && (l.obj[j].flags & kBuild || left(j))) all += l.ball[j].r * l.ball[j].r;
                unsigned sides = 0; float out = 0, down = 0, most = 0, at = kBare; for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) { const int j = l.nears[e]; if (!(l.is[j] & Links::kPiece) || l.is[j] & Links::kStill || !left(j)) continue; const float w = l.ball[j].r * l.ball[j].r; out += w; if (cutAt[j] > kBare) { down += w; if (w > most) { most = w; at = cutAt[j]; } }
                    const V3 d = l.ball[j].mid - l.ball[i].mid; const auto part = [&](V3 a) { return Dot(d, a) / std::max(1.f, Reach(o, a) + Reach(l.obj[j], a)); }; const float p[3] = { part({ x, y, 0 }), part({ -y, x, 0 }), part({ 0, 0, 1 }) }; int k = 0; for (int q = 1; q < 3; ++q) if (std::fabs(p[q]) > std::fabs(p[k])) k = q; if (std::fabs(p[k]) > 0.3f) sides |= 1u << (k * 2 + (p[k] > 0)); }
                const bool panel = l.is[i] & Links::kFlat || std::min(wide, high) >= kScrap; const bool lone = out > 0 && (out >= all * (kLone - back) || (out >= all * (kFrayed - back) && hides(i))); if (!lone && !scrap) continue; if (!lone && Bits(sides) < (panel ? 3 : 2) && !(panel && ((sides & 3) == 3 || (sides & 12) == 12 || (sides & 48) == 48))) continue; rests.push_back(i); restCut.push_back(down * 2 > out && at > l.span[i].low ? at : kBare); } if (rests.size() == n) break; }
    }
    // The buildings before him, as far as they are in the picture: of the pieces that hang together the ones that are left when most of them go
    template<class F> void Slices(const Links& l, const In& in, V3 feet, V3 cam, V3 c, V3 r, V3 dir, V3 up, float far_, const F& hides)
    {
        rests.clear(); if (in.given) { Between(l, feet, cam, c, r, hides); return; } Sift(l, nullptr, 0, nullptr, cam, dir, r, up, far_, front); groupOf.assign(l.n, -1); size_t n = 0; for (int i : front) { if (!(l.is[i] & Links::kPiece) || l.is[i] & Links::kStill || l.obj[i].flags & (kFrame | kLand | kMoves) || Dot(l.ball[i].mid - feet, c) < 60 || l.span[i].high <= feet.z + kWalk || (!mark[i] && Low(l, i, feet, cam)) || (in.roomN && InRooms(in, l.ball[i].mid.x, l.ball[i].mid.y, 150))) continue; groupOf[i] = -2; front[n++] = i; } front.resize(n);
        for (int s : front) if (groupOf[s] == -2) { queue.clear(); queue.push_back(s); groupOf[s] = s; float all = 0, out = 0, left = 0, was = 0; for (size_t k = 0; k < queue.size(); ++k) { const int i = queue[k]; const CutObj& o = l.obj[i]; float a = o.half[0], b = o.half[1], d = o.half[2]; if (a < b) std::swap(a, b); if (b < d) b = d; if (a < b) std::swap(a, b); const float w = std::min(a, 400.f) * std::min(b, 400.f); all += w; if (mark[i]) out += w; else { left += w; if (want[i] && why[i] == kOver) was += w; } for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) if (groupOf[l.nears[e]] == -2) { groupOf[l.nears[e]] = s; queue.push_back(l.nears[e]); } }
            if (left > 0 && out >= all * (was > left * 0.5f ? kSlice - kSliceMore : kSlice)) for (int i : queue) if (!mark[i]) rests.push_back(i); }
        // a frayed end: a piece that hides some of the ground round him and has lost much of what it was joined to
        const size_t whole = rests.size(); const auto frays = [&](int i, float least) { if (mark[i] || !(l.is[i] & Links::kPiece) || l.obj[i].flags & kFrame || std::find(rests.begin(), rests.end(), i) != rests.end()) return; float all = 0, out = 0; for (int e = l.near1[i]; e < l.near1[i + 1]; ++e) { const int j = l.nears[e]; if (!(l.is[j] & Links::kPiece)) continue; const float w = l.ball[j].r * l.ball[j].r; all += w; if (mark[j]) out += w; } if (out > 0 && out >= all * least) rests.push_back(i); };
        for (const auto& h : half) if (Bits(h.places) >= 3) frays(h.i, kFrayed); std::vector<std::pair<int, V3>> now; for (size_t k = whole; k < rests.size(); ++k) now.push_back({ rests[k], feet }); for (const auto& e : frayed) if (const size_t n = rests.size(); e.first < l.n && want[e.first] && (Dot(e.second - feet, e.second - feet) < 4 * kSlack * kSlack || hides(e.first))) { frays(e.first, kFrayed - kSliceMore); if (rests.size() > n) now.push_back(e); } frayed.swap(now);
    }
    void Hang(const Links& l, const In& in, V3 feet, V3 cam)
    {
        // held: 0 stands as before, 1 stood on something that is gone, 2 gone or loose. Only what stood on what is gone is looked at again
        queue.clear(); hung.clear(); if (in.given) return;   // (Loose asks more exactly)
        held.assign(l.n, 0); std::vector<int>& cut = some; cut = gone; for (int i : gone) held[i] = 2;
        const auto lost = [&](int g, int i) { return cutAt.empty() || l.span[i].low >= cutAt[g]; };   // of what is cut at a height the rest still holds what begins under it
        const auto loose = [&](int i) { for (int e = l.first2[i]; e < l.first2[i + 1]; ++e) if (!mark[l.beside[e]] || !lost(l.beside[e], i)) return false; return true; };
        const auto stands = [&](int i) { return Fixed(i) || !(l.is[i] & Links::kWith) && Low(l, i, feet, cam) && (l.is[i] & Links::kGround || l.span[i].low <= Street(l, in, i, l.ball[i].mid.x, l.ball[i].mid.y) + 24); };   // low and on the ground or on a floor: never hung, whatever it leaned on
        const auto drop = [&](int i) { if (stands(i)) return; held[i] = 2; cut.push_back(i); if (Falls(l, i, feet)) hung.push_back(i); };
        for (int g : gone) { for (int e = l.let1[g]; e < l.let1[g + 1]; ++e) if (!held[l.let[e]] && lost(g, l.let[e]) && loose(l.let[e])) drop(l.let[e]); for (int e = l.end1[g]; e < l.end1[g + 1]; ++e) if (!held[l.ends[e]] && lost(g, l.ends[e]) && (l.is[l.ends[e]] & (Links::kGround | Links::kStill | Links::kHeld)) == Links::kHeld) drop(l.ends[e]); }
        const size_t out = cut.size(); for (size_t k = 0; k < cut.size(); ++k) for (int e = l.kid1[cut[k]]; e < l.kid1[cut[k] + 1]; ++e) if (!held[l.kids[e]] && lost(cut[k], l.kids[e]) && !stands(l.kids[e])) { held[l.kids[e]] = 1; cut.push_back(l.kids[e]); }
        for (size_t k = out; k < cut.size(); ++k) for (int e = l.by1[cut[k]]; e < l.by1[cut[k] + 1] && held[cut[k]]; ++e) if (!held[l.bys[e]] || (held[l.bys[e]] == 2 && !lost(l.bys[e], cut[k]))) { held[cut[k]] = 0; queue.push_back(cut[k]); }
        for (size_t k = 0; k < queue.size(); ++k) for (int e = l.first[queue[k]]; e < l.first[queue[k] + 1]; ++e) if (held[l.holds[e]] == 1) { held[l.holds[e]] = 0; queue.push_back(l.holds[e]); }
        for (size_t k = out; k < cut.size(); ++k) if (held[cut[k]] && Falls(l, cut[k], feet)) hung.push_back(cut[k]);
    }
    // ---- the ground where a building was, and its lowest ring ----
    std::vector<float> stump; std::vector<int> based, leans; int basedOwn = 0; float leanX = 0, leanY = 0, leanSteep = 1.5f, leanHigh = kLeanUp; std::vector<unsigned char> dark, inner; std::vector<int> underBase; float darkX = 0, darkY = 0, darkHigh = 40, gridX = 0, gridY = 0; Net self; bool wasDark = false, wasRing = false; int darkWay = 0;
    static bool InRooms(const In& in, float x, float y, float more) { for (int b = 0; b < in.roomN; ++b) if (InBox(in.room[b], x, y, more)) return true; return false; }
    // inner: 1 where a cell lies inside a building: walls round it in most directions, as far as something is overhead, or close walls in all of them. An overhang over the street has walls to one side only
    void Inner(const Links& l, float x0, float y0)
    {
        enum { S = In::kFeet }; static const int dx[8] = { 1, -1, 0, 0, 1, -1, 1, -1 }, dy[8] = { 0, 0, 1, -1, 1, -1, -1, 1 }; std::vector<unsigned char> wall(S * S, 0), roof(S * S, 0), hits(S * S, 0), close_(S * S, 0), far_(S * S); 
        for (int v = 0; v < S; v += 2) for (int u = 0; u < S; u += 2) { const float x = x0 + u * 32, y = y0 + v * 32; const int cx = Linker::Cell(x, 4096), cy = Linker::Cell(y, 4096); static thread_local uint64_t key = ~0ull; static thread_local const Tile* t = nullptr; if ((u == 0 && v == 0) || key != Linker::Key(cx, cy)) { key = Linker::Key(cx, cy); const auto e = l.tiles.find(key); t = e == l.tiles.end() ? nullptr : e->second.get(); } if (!t) continue; const int a = (int)((x - cx * 4096.f) / 32), b = (int)((y - cy * 4096.f) / 32); for (int q = 0; q < 4; ++q) { const int from = (b + q / 2) * Tile::kSide + a + q % 2, to = (v + q / 2) * S + u + q % 2; wall[to] = t->wall[from]; roof[to] = t->roof[from]; } }
        for (int d = 0; d < 8; ++d) {   // far_: 0 open, 255: under a roof up to the wall (or the edge of the map), else the way to a wall in cells + 1
            for (int q = 0; q < S * S; ++q) { const int i = dx[d] + dy[d] * S > 0 ? S * S - 1 - q : q, x = i % S + dx[d], y = i / S + dy[d]; const bool out = x < 0 || y < 0 || x >= S || y >= S; unsigned char f = 0; if (out) f = roof[i] ? 255 : 0; else { const int j = y * S + x; if (wall[j]) f = roof[i] ? 255 : 1; else if (far_[j] == 255) f = roof[i] ? 255 : 1; else if (far_[j]) f = far_[j] < 24 ? far_[j] + 1 : 0; } far_[i] = f; hits[i] += f == 255; close_[i] += f != 0; } }
        inner.assign(S * S, 0); for (int i = 0; i < S * S; ++i) inner[i] = wall[i] == 2 || (!wall[i] && (hits[i] >= 5 || close_[i] == 8));
    }
    float Street(const Links& l, const In& in, int i, float x, float y) const   // the height of the street beside a wall
    {
        float best = l.soil[i], least = 1e9f; if (in.hasFloor) for (int v = -1; v <= 1; ++v) for (int u = -1; u <= 1; ++u) { const int a = (int)std::floor((x - in.floorX) / 64) + u, b = (int)std::floor((y - in.floorY) / 64) + v; if (a < 0 || b < 0 || a >= In::kFloors || b >= In::kFloors) continue; const float f = in.floor[b * In::kFloors + a], d = std::fabs(f - l.span[i].low); if (f < 1e8f && d < 160 && d < least) { least = d; best = f; } } return best;
    }
    bool OnFloor(const Links& l, const In& in, int i) const   // it begins at the landscape or at a floor; its own surface is none
    {
        const float low = l.span[i].low, x = l.ball[i].mid.x, y = l.ball[i].mid.y; if (low <= l.soil[i] + 24) return true; if (!in.hasFloor) return false;
        for (int v = -1; v <= 1; ++v) for (int u = -1; u <= 1; ++u) { const int a = (int)std::floor((x - in.floorX) / 64) + u, b = (int)std::floor((y - in.floorY) / 64) + v; if (a < 0 || b < 0 || a >= In::kFloors || b >= In::kFloors) continue; const float f = in.floor[b * In::kFloors + a]; if (!(f < 1e8f) || std::fabs(f - low) >= 160 || low > f + 24) continue; const float px = in.floorX + (a + 0.5f) * 64, py = in.floorY + (b + 0.5f) * 64; if (f > low + 24 && Blocks(l.obj[i], l.shape[i], { px, py, f + 16 }, { px, py, f - 24 })) continue; return true; } return false;
    }
    void Under(const Links& l, const In& in, V3 feet, V3 cam, V3 c, V3 r, bool other)
    {
        enum { S = In::kFeet, D = Answer::kDark }; const bool cuts = std::any_of(gone.begin(), gone.end(), [&](int i) { return !cutAt.empty() && cutAt[i] > kBare; }), room = in.roomN && !in.given; basedOwn = 0; if (!in.dark && !in.base && !room && !cuts) { dark.clear(); for (int i : based) stump[i] = kBare; based.clear(); stump.clear(); wasDark = wasRing = false; return; }
        const bool maps = in.dark || in.base, moved = maps && (other || !(wasDark || wasRing) || in.footX != gridX || in.footY != gridY); if (moved) Inner(l, in.footX, in.footY); const auto cell = [&](float x, float y) { const int u = (int)std::floor((x - in.footX) / 32), v = (int)std::floor((y - in.footY) / 32); return u < 0 || v < 0 || u >= S || v >= S ? -1 : v * S + u; };
        const int way = (int)std::lround(c.x * kDarkAhead / 64) * 100 + (int)std::lround(c.y * kDarkAhead / 64);   // turning the view moves the window
        if (maps && (moved || underBase != wasBase || in.dark != wasDark || way != darkWay || (in.given && in.level))) { darkWay = way;
            gridX = in.footX; gridY = in.footY; dark.clear(); if (in.dark) Ground(l, in, cam, c); underBase = wasBase; wasDark = in.dark; }
        wasRing = in.base; if (!maps) { wasDark = false; dark.clear(); } for (int i : based) stump[i] = kBare; for (const auto& e : l.same) if (e.number < (int)stump.size()) stump[e.number] = kBare; based.clear(); leans.clear(); if (!in.base && !room && !cuts) { stump.clear(); return; }
        // The ring: walls that go, stand on the street, and have the inside on one side only
        stump.resize(l.n, kBare); struct Wall { int i; float street; int up; }; std::vector<Wall> v; std::unordered_map<int, int> at;
        for (int i : gone) { const CutObj& o = l.obj[i]; if (!(l.is[i] & Links::kPiece) || (in.given && (!in.base || cutAt[i] > kBare)) || o.flags & (kFrame | kMoves | kLand) || l.is[i] & Links::kFlat || mark[i] == kRoof || !Linker::Wall(o) || std::max(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })) < 64) continue; const bool own = in.roomN && InRooms(in, o.mid[0], o.mid[1], 120); if (!own && !(in.base && o.flags & kBuild)) continue;
            int a = 0; for (int k = 1; k < 3; ++k) if (std::fabs(o.axis[k][2]) > std::fabs(o.axis[a][2])) a = k; int e = a == 0 ? 1 : 0, f = a == 2 ? 1 : 2; if (o.half[e] > o.half[f]) std::swap(e, f);   // e: through the wall, f: along it
            const V3 m = Of(o.mid), out = Of(o.axis[e]), along = Of(o.axis[f]); const bool thick = o.half[e] > 60; bool ring = own; float street = own ? Street(l, in, i, m.x, m.y) : kNone; if (own && std::fabs(street - feet.z) < 64) street = feet.z; for (int s = -1; s <= 1 && !own; ++s) { const V3 p = m + along * (s * 0.6f * o.half[f]), p1 = p + out * (o.half[e] + 56), p2 = p - out * (o.half[e] + 56); const int k1 = cell(p1.x, p1.y), k2 = cell(p2.x, p2.y); if (k1 < 0 || k2 < 0) continue; if (inner[k1] != inner[k2] || (thick && !(inner[k1] && inner[k2]))) { ring = true; const V3 w = inner[k1] ? p2 : p1; street = std::min(street, Street(l, in, i, w.x, w.y)); } }
            if (!ring || l.span[i].low > street + 24 || l.span[i].high < street + 100 || street + kBase > feet.z + kLow) continue; if (own && thick && !in.given) leans.push_back(i);   /* with In::given the map of heights decides, and nothing that goes by it stands higher than its rest. Besides, only Room knows the place it leans about, and that is not asked then: the stairs at `floors` stood 200 over their rest for a moment */ at[i] = (int)v.size(); v.push_back({ i, street, (int)v.size() }); }
        const auto root = [&](int i) { while (v[i].up != i) i = v[i].up = v[v[i].up].up; return i; }; for (size_t k = 0; k < v.size(); ++k) for (int e = l.near1[v[k].i]; e < l.near1[v[k].i + 1]; ++e) { const auto o = at.find(l.nears[e]); if (o != at.end() && std::fabs(v[o->second].street - v[k].street) < 64) v[root((int)k)].up = root(o->second); }
        std::unordered_map<int, std::vector<int>> house; for (size_t k = 0; k < v.size(); ++k) house[root((int)k)].push_back((int)k);
        for (const auto& h : house) { float wide = 0; bool own = false; std::vector<float> s; for (int k : h.second) { const CutObj& o = l.obj[v[k].i]; wide += 2 * std::max(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })); own = own || (in.roomN && InRooms(in, o.mid[0], o.mid[1], 120)); s.push_back(v[k].street); } if (wide < 300 && !own) continue; std::nth_element(s.begin(), s.begin() + s.size() / 2, s.end()); const float line = std::round(s[s.size() / 2] / 8) * 8 + kBase; for (int k : h.second) { stump[v[k].i] = line; based.push_back(v[k].i); } }   // one line for all of it. It hides his legs at most, as anything low may
        basedOwn = (int)based.size(); if (cuts) for (int i : gone) if (cutAt[i] > kBare) { stump[i] = cutAt[i]; based.push_back(i); if (Through(i)) leans.push_back(i); } if (in.given) { leanX = himAt.x + plane.x * kThroughAt; leanY = himAt.y + plane.y * kThroughAt; }
        for (const auto& e : l.same) stump[e.number] = stump[e.thing];
    }
    void Ground(const Links& l, const In& in, V3 cam, V3 c)   // the map: dark
    {
        enum { S = In::kFeet, D = Answer::kDark }; std::vector<unsigned char> step(S * S, 0); std::vector<float> soil(S * S, 0.f); const bool map = in.given && in.level; std::vector<int>& q = queue; q.clear(); const auto down = [&](int k, float street) { return !map || std::max(in.level[k], line) < street + kNearStreet; }; const auto beside = [](int i, int d) { const int u = i % S + (d == 0) - (d == 1), v = i / S + (d == 2) - (d == 3); return u < 0 || v < 0 || u >= S || v >= S ? -1 : v * S + u; };
        const bool byThing = only.load() && strict.load();   // outdoors each thing goes for itself, and the map of heights says nothing of most of them: the ground under the museum, cut for him in the street, stayed as it was, in the shade of the walls that are not drawn, and that is black
        for (int i : gone) { const CutObj& o = l.obj[i]; if (!(o.flags & kBuild) || !(l.is[i] & Links::kPiece) || o.flags & kFrame || mark[i] == kRoof || l.span[i].high < l.soil[i] + 100 || InRooms(in, o.mid[0], o.mid[1], 150)) continue; const bool low_ = byThing && cutAt[i] < std::max(l.soil[i], in.feet[2]) + kNearStreet + 30; const Raster t(o, l.shape[i]); t.Each(gridX, gridY, S, [&](int k) { if (!step[k] && (low_ || down(k, l.soil[i]))) { step[k] = 1; q.push_back(k); soil[k] = l.soil[i]; } }); }
        if (map) for (int i : l.live) { const CutObj& o = l.obj[i]; if (giv[i] != 3 || stays[i] || mark[i] || !(o.flags & kBuild) || !(l.is[i] & Links::kPiece) || o.flags & kFrame || l.span[i].high < l.soil[i] + 100 || std::fabs(o.mid[0] - in.feet[0]) > S * 16 + l.ball[i].r || std::fabs(o.mid[1] - in.feet[1]) > S * 16 + l.ball[i].r || InRooms(in, o.mid[0], o.mid[1], 150)) continue; Raster(o, l.shape[i]).Each(gridX, gridY, S, [&](int k) { if (!step[k] && down(k, l.soil[i])) { step[k] = 1; q.push_back(k); soil[k] = l.soil[i]; } }); }
        const size_t under = q.size(); for (size_t k = 0; k < q.size(); ++k) { const int i = q[k]; if (k < under && !inner[i]) { bool by = false; for (int d = 0; d < 4 && !by; ++d) { const int j = beside(i, d); by = j >= 0 && inner[j]; } if (!by) step[i] = 0; continue; } if (step[i] > 8) continue; for (int d = 0; d < 4; ++d) { const int j = beside(i, d); if (j < 0 || step[j] || !inner[j] || !(byThing || down(j, soil[i]))) continue; step[j] = step[i] + 1; soil[j] = soil[i]; q.push_back(j); } }   // from under what is gone some cells on, but only inside the building
        for (int i = 0; i < S * S; ++i) if (step[i] && (in.foot[i] || (in.roomN && InRooms(in, gridX + (i % S) * 32 + 16, gridY + (i / S) * 32 + 16, 96)))) step[i] = 0;
        const float box[4] = { gridX, gridX + S * 32, gridY, gridY + S * 32 }; Sift(l, nullptr, 0, box, cam, c, c, c, 0, some);   // a floor that stays, stairs, a kerb: not dark, there is something to see
        for (int i : some) { const CutObj& o = l.obj[i]; if (mark[i] || o.flags & (kMoves | kNever | kLand | kFrame) || !(l.is[i] & Links::kPiece) || l.span[i].low > in.feet[2] + 60 || l.span[i].high < l.soil[i] + 2 || (l.span[i].high > in.feet[2] + 60 && !(l.is[i] & Links::kFlat)) || Linker::Strip(o)) continue; Raster(o, l.shape[i]).Each(gridX, gridY, S, [&](int k) { step[k] = 0; }); }
        std::vector<unsigned char> seen(S * S, 0); for (int i = 0; i < S * S; ++i) if (step[i] && !seen[i]) { q.clear(); q.push_back(i); seen[i] = 1; for (size_t k = 0; k < q.size(); ++k) for (int d = 0; d < 4; ++d) { const int j = beside(q[k], d); if (j >= 0 && step[j] && !seen[j]) { seen[j] = 1; q.push_back(j); } } if (q.size() < 32) for (int j : q) step[j] = 0; }   // no blots
        // No holes in it either: one to three cells each way that a step of his, a post or a stone left out, with such ground all round, would be black blots (the church, heading 283)
        { std::vector<int> hole; for (int y = 4; y < S - 4; ++y) for (int x = 4; x < S - 4; ++x) { const int i = y * S + x; if (step[i]) continue; const auto run = [&](int by) { int n = 0; while (n < 4 && !step[i + by * (n + 1)]) ++n; return n; }; if (run(-1) + run(1) > 2 || run(-S) + run(S) > 2) continue; if (in.roomN && InRooms(in, gridX + x * 32 + 16, gridY + y * 32 + 16, 96)) continue; hole.push_back(i); } for (int i : hole) step[i] = 1; }
        const std::vector<unsigned char> bare = step;   // what stood there has gone, and no floor stays: here all that lies flat is that ground, up to 40 over his feet, also a sheet of earth that was laid over the landscape
        // Where a floor lies above the landscape (a pavement, a yard on supports), the bare ground is seen under its edge. There it gets dark too. The landscape does so at any height (cut.hlsli, F4LAND), other flat things up to darkHigh: under the lowest of those floors, so they stay light
        darkHigh = 40; if (in.deep && in.hasFloor) { const auto land = [&](int i) { const float x = gridX + (i % S) * 32 + 16, y = gridY + (i / S) * 32 + 16; const int cx = Linker::Cell(x, 4096), cy = Linker::Cell(y, 4096); const auto t = l.tiles.find(Linker::Key(cx, cy)); return t == l.tiles.end() || !t->second->land ? kNone : t->second->Ground(x - cx * 4096.f, y - cy * 4096.f); };
            some.clear(); for (int i = 0; i < S * S; ++i) if (step[i]) some.push_back(i); float lowest = kNone; size_t from = 0; for (int turn = 0; turn < kUnder && from < some.size(); ++turn) { const size_t n = some.size(); for (; from < n; ++from) for (int d = 0; d < 4; ++d) { const int j = beside(some[from], d); if (j < 0 || step[j]) continue; const int u = (int)std::floor((gridX + (j % S) * 32 + 16 - in.floorX) / 64), v = (int)std::floor((gridY + (j / S) * 32 + 16 - in.floorY) / 64); if (u < 0 || v < 0 || u >= In::kFloors || v >= In::kFloors) continue; const float f = in.floor[v * In::kFloors + u]; if (f > 1e8f || f < land(j) + 24) continue; step[j] = 1; lowest = std::min(lowest, f); some.push_back(j); } }
            const size_t all = some.size(); for (size_t k = 0; k < all; ++k) for (int d = 0; d < 4; ++d) { const int j = beside(some[k], d); if (j < 0 || step[j] || in.foot[j] || land(j) > in.feet[2]) continue; int n = 0; for (int e = 0; e < 4; ++e) { const int o = beside(j, e); n += o >= 0 && step[o]; } if (n >= 3) { step[j] = 1; some.push_back(j); } }   // (a heap of rubble on it, where nobody walks)
            if (lowest < 1e8f) darkHigh = std::min(40.f, lowest - 8 - in.feet[2]); }
        const int m0 = (S - D) / 2 + (int)std::lround(c.x * kDarkAhead / 64) * 2, m1 = (S - D) / 2 + (int)std::lround(c.y * kDarkAhead / 64) * 2; darkX = gridX + m0 * 32; darkY = gridY + m1 * 32; dark.assign(D * D, 0); for (int y = 0; y < D; ++y) for (int x = 0; x < D; ++x) { const int i = (y + m1) * S + x + m0; if (!step[i]) continue; int n = 0; for (int v = -1; v <= 1; ++v) for (int u = -1; u <= 1; ++u) n += step[i + v * S + u] != 0; dark[y * D + x] = (unsigned char)((n == 9 ? kDarkMost : n * kDarkMost / 10) | (bare[i] ? kBareGround : 0)); }
    }
    static bool Falls(const Links& l, int i, V3 feet) { return !(l.is[i] & Links::kStill) && !(l.span[i].high <= feet.z + kFloor && l.is[i] & Links::kFlat); }
    void Room(const Links& l, const In& in, V3 feet, V3 cam, V3 c)
    {
        // Points all over the room's floor. What is higher than a man and not the room's own, and stands between them and the camera, hides the room
        struct { V3 p[256]; int n = 0; } k; for (int b = 0; b < in.roomN; ++b) { const Inside& o = in.room[b]; const float co = std::cos(o.turn), si = std::sin(o.turn); const int side = in.roomN > 3 ? 5 : in.roomN > 1 ? 7 : 11; for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) { const float u = ((x + 0.5f) / side * 2 - 1) * o.half[0], v = ((y + 0.5f) / side * 2 - 1) * o.half[1]; const V3 p = { o.mid[0] + u * co + v * si, o.mid[1] - u * si + v * co, feet.z + 20 }; if (std::hypot(p.x - feet.x, p.y - feet.y) < 1200 && k.n < 256) k.p[k.n++] = p; } }
        if (!k.n) return; { float a = kNone, b = -kNone; for (int q = 0; q < k.n; ++q) { const float d = Dot(k.p[q] - feet, c); a = std::min(a, d); b = std::max(b, d); } const V3 at = feet + c * (a + 0.45f * (b - a)); leanX = at.x; leanY = at.y; } Net all; for (int q = 0; q < k.n; ++q) all.mid = all.mid + k.p[q] * (1.f / k.n); for (int q = 0; q < k.n; ++q) { const V3 d = k.p[q] - all.mid; all.r = std::max(all.r, std::sqrt(Dot(d, d))); } const Cone cone(all, cam); Turned t[8]; for (int b = 0; b < in.roomN; ++b) t[b] = { std::cos(in.room[b].turn), std::sin(in.room[b].turn) }; float x0 = kNone, x1 = -kNone, y0 = kNone, y1 = -kNone; for (int b = 0; b < in.roomN; ++b) { const Inside& o = in.room[b]; const float r = std::hypot(o.half[0], o.half[1]) + 220; x0 = std::min(x0, o.mid[0] - r); x1 = std::max(x1, o.mid[0] + r); y0 = std::min(y0, o.mid[1] - r); y1 = std::max(y1, o.mid[1] + r); }
        const float box[4] = { x0, x1, y0, y1 }; const Fat wide_(cone); Sift(l, &wide_, 1, box, cam, c, c, c, 0, some); for (int i : some) {
            if (mark[i] || l.is[i] & Links::kStill || l.span[i].high <= feet.z + 110) continue; const V3 m = l.ball[i].mid; const bool close = m.x > x0 && m.x < x1 && m.y > y0 && m.y < y1; if (!close && !cone.Meets(l.ball[i])) continue; const bool was = want[i] && (why[i] == kRoof || why[i] == kRoom); bool in_ = false, own = false; const float low = l.span[i].low;
            if (close) for (int b = 0; b < in.roomN; ++b) { const Inside& o = in.room[b]; if (std::fabs(m.x - o.mid[0]) + std::fabs(m.y - o.mid[1]) > 1.5f * (o.half[0] + o.half[1]) + 300) continue; in_ = in_ || InBox(o, t[b], m.x, m.y, 40); own = own || InBox(o, t[b], m.x, m.y, 90 + std::min(60.f, l.ball[i].r * 0.3f)); }
            if (own && low > feet.z + (was ? 90 : 130) && (l.is[i] & (Links::kPiece | Links::kFlat) || (in_ && low > feet.z + (was ? 130 : 160)))) { Take(i, kRoof); continue; }
            if (own && l.is[i] & Links::kPiece && !(l.is[i] & Links::kFlat) && !(l.obj[i].flags & (kFrame | kLand)) && low < feet.z + 90 && l.span[i].high > feet.z + 150) {   // a wall of his room before its floor, as the camera sees it: down to its low rest (Under). One behind the floor meets no line and stays whole
                int hit = 0; const float need = std::max(2.f, k.n * (was ? 0.03f : 0.08f)); for (int q = 0; q < k.n && hit < need; ++q) hit += Dot(m - k.p[q], c) > -Reach(l.obj[i], c) && Blocks(l.obj[i], l.shape[i], k.p[q], cam); if (hit >= need) Take(i, kRoom); continue; }
            if (own || !(l.is[i] & Links::kPiece || l.ball[i].r > 70) || !cone.Meets(l.ball[i]) || Dot(m - all.mid, c) < -0.5f * all.r) continue; int hit = 0; const int need = std::max(1, k.n / 40); for (int q = 0; q < k.n && hit < need; ++q) hit += Blocks(l.obj[i], l.shape[i], k.p[q], cam); if (hit >= need) Take(i, kRoom); }
        // ... and the rest of that house as far as it stands before the room, down to the ground: its walls that are seen from the edge are met by hardly a line, and would stand there alone
        const V3 r = { -c.y, c.x, 0 }; float wide = 0; for (int q = 0; q < k.n; ++q) wide = std::max(wide, std::fabs(Dot(k.p[q] - all.mid, r))); for (size_t g = 0; g < gone.size(); ++g) if (mark[gone[g]] == kRoom && l.is[gone[g]] & Links::kPiece) for (int e = l.near1[gone[g]]; e < l.near1[gone[g] + 1]; ++e) {
            const int i = l.nears[e]; if (mark[i] || l.is[i] & Links::kStill || l.span[i].high <= feet.z + 110) continue; const V3 d = l.ball[i].mid - all.mid; if (std::fabs(Dot(d, r)) > wide + 128 || Dot(d, c) < -0.5f * all.r) continue; bool own = false; for (int b = 0; b < in.roomN && !own; ++b) own = InBox(in.room[b], t[b], l.ball[i].mid.x, l.ball[i].mid.y, 90 + std::min(60.f, l.ball[i].r * 0.3f)); if (!own) Take(i, kRoom); }
    }
    struct Part { int i; uint64_t places; }; std::vector<Part> half; std::vector<V3> around; std::vector<Net> nets; std::vector<Cone> cones; std::vector<Fat> fats; float wasFeet = 0; bool spared = false;
#ifdef OBJPLAN_TIME
    double spent[9] = {};   // microseconds
#endif
};

// What went as an object and is now left to the map of heights: the old way holds until the new one is in force, all of it and in the picture (InForce). Else the thing is seen for a moment, for the map is written before the answer
// is taken and eases its cells. The other way round nothing is needed: an object goes at once (Fade::map). No fixed time: at most as long as the cells need that were under way when the answer came.
#define OBJPLAN_HAND
#define OBJPLAN_HOLD   // Walls::Lines can be told how the panels end now
typedef std::function<bool(const CutObj& o, const Answer& a, std::vector<std::pair<int, int>>& wait, bool first)> InForce;   // first: fill wait with the cells of the map under o that are still on their way; then: drop from it what has arrived. True: nothing is left, and the map of this frame was made with answer a or a later one
struct Hand
{
    struct One { int i, thing; unsigned born; std::vector<std::pair<int, int>> wait; }; std::vector<One> all; std::vector<int> freed; std::vector<unsigned char> held, gone; const Answer* last = nullptr;   // freed: in this frame; held, gone (with the last answer, as an object), by number
    bool Is(int i) const { return i < (int)held.size() && held[i]; }
    void Step(const Answer& a, const unsigned char* share, const unsigned* life, const InForce& force)
    {
        const int n = (int)a.want.size(); freed.clear(); if ((int)held.size() < n) { held.resize(n, 0); gone.resize(n, 0); } const Links& l = *a.links; const bool fresh = &a != last; last = &a; const size_t before = all.size();
        if (fresh) { const auto one = [&](int i, int thing) { const bool map = i < (int)a.byMap.size() && a.byMap[i]; if (force && map && gone[i] && !held[i] && share[i] > 127) { held[i] = 1; all.push_back({ i, thing, l.born[i], {} }); } gone[i] = a.want[i] && !map; }; for (int i : l.live) one(i, i); for (const auto& e : l.same) one(e.number, e.thing); }
        for (size_t k = 0; k < all.size(); ++k) { One& o = all[k]; const bool is = l.Is(o.i, life) && l.born[o.i] == o.born; if (is && o.i < (int)a.byMap.size() && a.byMap[o.i] && !force(l.obj[o.thing], a, o.wait, k >= before)) continue; held[o.i] = 0; freed.push_back(o.i); std::swap(all[k--], all.back()); all.pop_back(); }
    }
};

// The game's thread: what is shown moves to what is wanted in kFade seconds. share: for the pixel side (objects_gpu.inl), by object number (0 stays, 255 gone)
static const float kFade = 0.25f;
inline std::atomic<int> goneMs{ 100 };   // "classic objfade": what goes is gone after so many ms: it hides him. What comes back takes kFade
static const float kBackWait = 0.5f;   // ... and it only starts to come back after so long: what a plan gives back and the next ones take again is not seen in between
inline float FadeOut() { return std::max(0.01f, goneMs.load() * 0.001f); }
struct Fade
{
    std::vector<float> now, wait; std::vector<unsigned char> map, foot; const Answer* last = nullptr; Lives lives; std::shared_ptr<const Links> told;   // now: -1: new; map: until the last answer the map of heights showed it (Answer::byMap)
    std::vector<int> feet; void Fresh(int i, unsigned char* share) { share[i] = 0; if (i < (int)now.size()) { now[i] = -1; wait[i] = 0; map[i] = 0; } }   // (Lives)
    void Step(const Answer& a, float dt, unsigned char* share, const unsigned* life = nullptr, const Hand* hand = nullptr)   // life: the counts of the giver of the numbers as they are now: what has gone since the answer was made is left alone
    {
        const int n = (int)a.want.size(); if ((int)now.size() < n) { now.resize(n, -1.f); map.resize(n, 0); wait.resize(n, 0); foot.resize(n, 0); } const float d = dt / kFade, off = dt / FadeOut(), waits = ahead.load() && only.load() && strict.load() ? kBackWait : 0; if (&a != last) { for (int i : feet) foot[i] = 0; feet = a.footing; for (int i : feet) if (i < n) foot[i] = 1; } if (told != a.links) { told = a.links; lives.See(*told, [&](int i) { Fresh(i, share); }, life); }
        const auto one = [&](int i) { if (i >= n || !lives.Is(i, a.links->born[i])) return; if (now[i] < 0) { now[i] = a.want[i]; share[i] = a.want[i] ? 255 : 0; return; } const float w = hand && hand->Is(i) ? 1.f : a.want[i]; if (map[i] && w > 0 && !(i < (int)a.byMap.size() && a.byMap[i])) { map[i] = 0; now[i] = 0.996f; share[i] = 254; return; } /* (it was gone by the map already: no fade, or it flashes) */ if (w > 0) wait[i] = 0; if (now[i] == w) return; if (w <= 0 && waits > 0 && !foot[i] && !(i < (int)a.byMap.size() && a.byMap[i] && !only.load()) && wait[i] < waits) { wait[i] += dt; if (now[i] > 0.5f) { now[i] = std::min(1.f, now[i] + off); share[i] = (unsigned char)(now[i] * 255 + 0.5f); return; } /* (more than half gone: it goes all the way first, else it would be a blink) */ } now[i] = w > now[i] ? std::min(w, now[i] + off) : std::max(w, now[i] - d); share[i] = (unsigned char)(now[i] * 255 + 0.5f); };   // (new: as it is to be, without a fade)
        for (int i : a.links->live) one(i); for (const auto& e : a.links->same) one(e.number); if (&a != last) { last = &a; for (size_t i = 0; i < map.size(); ++i) map[i] = i < a.byMap.size() ? a.byMap[i] : 0; }
    }
};

inline float Lean(const float* toCamera, float leanX, float leanY, float x, float y, float steep = 1.5f, float high = kLeanUp) { return std::clamp(((leanX - x) * toCamera[0] + (leanY - y) * toCamera[1]) * steep, 0.f, high); }   // so much higher; toCamera: level, one long
inline float LeanFar(const WallStays* w, int n, float x, float y) { float h = 0; for (int k = 0; k < n; ++k) if (w[k].In(x, y)) h = std::max(h, w[k].high); return h; }   // the same of the walls that stay (Answer::fars)
struct Under   // what lies under a removed building, as the pixels are to see it now: eased by Cutter::Show
{
    enum { S = Answer::kDark }; float stump[kMost]; unsigned char backs[kMost], dark[S * S], bare[S * S] = {}; float x = 0, y = 0, high = 40, leanX = 0, leanY = 0, leanSteep = 1.5f, leanHigh = kLeanUp, leanTo[2] = {}; WallStays wall[WallStays::kWalls]; int wallN = 0; /* the first one's edge comes along to and goes, it does not jump */ bool any = false;   // stump: kBare or a height of the world, as objcut::States takes it: below it the object stays whatever its share; dark: S x S cells of 32 units, [north][east], from (x, y), as objcut::Ground takes it, with high (over his feet); any: there is something dark. backs: 1: it has such a rest, the backs of its walls are drawn, dark, down to the ground; 2 besides: it leans (Answer::leans, Lean), 4: the walls that stay count for it (Answer::fars, LeanFar)
    std::vector<float> now; struct Rise { int i; unsigned born; float line, at; bool backs; }; std::vector<Rise> rise; const Answer* last = nullptr; std::vector<int> leaning, fars; Lives lives; std::shared_ptr<const Links> told;
    void Fresh(int i) { stump[i] = kBare; backs[i] = 0; if (i >= (int)new_.size()) new_.resize(i + 1 + i / 2, 0); new_[i] = 1; }   // (Lives; its Rise goes with its birth)
    bool Moves(int i, float end) const { for (const Rise& r : rise) if (r.i == i && lives.Is(i, r.born)) return end > kBare ? r.line == end && r.at != end : r.at > kBare; return false; }   // its rest is just on its way to end (kBare: sinks to nothing), for the checks
    Crop crop;   // what is drawn up to a line of the picture
    wallrows::Heights walls; unsigned short heads[kMost] = {}; std::vector<unsigned char> new_; std::vector<int> walled;   // of what has backs & 8 every wall has a height of its own: walls, and heads, the numbers of the headers (Rows). new_: seen for the first time: it does not come up slowly. walled: those with bit 8 now
    static constexpr float kFarFrom = 1500, kFarPace = 4000; float gone = 0;   // the edge comes from so far, units a second; gone: how far it has gone away again
    Under() { for (float& f : stump) f = kBare; memset(dark, 0, sizeof dark); memset(backs, 0, sizeof backs); }
    void Step(const Answer& a, float dt, const unsigned char* share, const unsigned* life = nullptr, const Hand* hand = nullptr)   // life: as Fade's
    {
        const float d = dt / kFade, off = dt / FadeOut(); const bool fresh = &a != last; last = &a; if (!a.dark.empty()) high = a.darkHigh; if (told != a.links) { told = a.links; lives.See(*told, [&](int i) { Fresh(i); }, life); }
        const auto old = [&](const Rise& r) { return !lives.Is(r.i, r.born); }; rise.erase(std::remove_if(rise.begin(), rise.end(), old), rise.end()); if (fresh) for (int i : leaning) backs[i] = 0;
        if (now.empty()) now.assign(S * S, 0.f); if (!a.dark.empty() && (a.darkX != x || a.darkY != y)) { std::vector<float> to(S * S); const int u = (int)std::lround((a.darkX - x) / 32), v = (int)std::lround((a.darkY - y) / 32); for (int j = 0; j < S; ++j) for (int i = 0; i < S; ++i) { const int p = i + u, q = j + v; to[j * S + i] = p >= 0 && q >= 0 && p < S && q < S ? now[q * S + p] : (a.dark[j * S + i] & 127) / 255.f; } now.swap(to); unsigned char was[S * S]; memcpy(was, bare, sizeof was); for (int j = 0; j < S; ++j) for (int i = 0; i < S; ++i) { const int p = i + u, q = j + v; bare[j * S + i] = p >= 0 && q >= 0 && p < S && q < S ? was[q * S + p] : 0; } x = a.darkX; y = a.darkY; }
        if (any || !a.dark.empty()) { any = false; for (int i = 0; i < S * S; ++i) { const float w = a.dark.empty() ? 0.f : (a.dark[i] & 127) / 255.f; float& n = now[i]; if (w > 0) bare[i] = a.dark[i] & kBareGround; /* (it keeps that while it fades) */ if (n != w) n = w > n ? std::min(w, n + d) : std::max(w, n - d); dark[i] = (unsigned char)(n * 255 + 0.5f); if (dark[i]) { dark[i] |= bare[i]; any = true; } } }
        if (fresh) for (size_t k = 0; k < a.based.size(); ++k) { const int i = a.based[k]; if (!lives.Is(i, a.links->born[i])) continue; const bool own = (int)k < a.basedOwn; bool have = false; for (Rise& r : rise) if (r.i == i && r.born == a.links->born[i]) { have = true; r.line = a.stump[i]; r.backs = own; break; } if (!have) rise.push_back({ i, a.links->born[i], a.stump[i], share[i] < 255 ? a.stump[i] : a.stump[i] - 64, own }); }   // (goes just now: its foot stays from the start; else the foot rises)
        for (size_t k = 0; k < rise.size(); ++k) { Rise& r = rise[k]; const bool stays = (hand && hand->Is(r.i)) || (r.i < (int)a.stump.size() && a.stump[r.i] > kBare); if (stays) r.at = r.at < r.line ? std::min(r.line, r.at + 64 * d) : std::max(r.line, r.at - std::max(64.f, (r.at - r.line) * 3) * (r.at - r.line > 60 ? off : d)) /* (down as fast as a wall fades: it hides him) */; else if (!a.want[r.i]) { if (!share[r.i]) r.at = kBare; } else r.at -= 64 * d; const bool out = !stays && r.at < r.line - 64; stump[r.i] = out ? kBare : r.at; if (out) { backs[r.i] = 0; rise[k--] = rise.back(); rise.pop_back(); } }
        if (fresh) { leanX = a.leanX; leanY = a.leanY; leanSteep = a.leanSteep; leanHigh = a.leanHigh; memcpy(leanTo, a.leanTo, sizeof leanTo); const auto keep = [&](std::vector<int>& now_, const std::vector<int>& to) { std::vector<int> all = to; for (int i : now_) if (i < (int)a.want.size() && !a.want[i] && share[i] && !(i < (int)a.byMap.size() && a.byMap[i]) && std::find(to.begin(), to.end(), i) == to.end()) all.push_back(i); now_.swap(all); };   // what comes back is seen as it was until it is there: a wall he has passed would be hidden to its last bit first
            keep(leaning, a.leans); if (!a.walls.empty()) { const WallStays& w = a.walls[0]; const float at = wallN && w.to[0] * wall[0].to[0] + w.to[1] * wall[0].to[1] > 0.98f ? wall[0].at : w.at - kFarFrom; wallN = std::min((int)a.walls.size(), (int)WallStays::kWalls); for (int k = 0; k < wallN; ++k) wall[k] = a.walls[k]; wall[0].at = at; keep(fars, a.fars); } }
        if (wallN) { const float step = kFarPace * dt; float& at = wall[0].at; if (!a.walls.empty()) { const float to = a.walls[0].at; gone = 0; at = at < to ? std::min(to, at + step) : std::max(to, at - step); } else if ((gone += step) > kFarFrom) { wallN = 0; fars.clear(); } else at -= step; } for (const Rise& r : rise) backs[r.i] = r.backs && stump[r.i] > kBare; for (int i : leaning) if (stump[i] > kBare) backs[i] |= 2; if (wallN) for (int i : fars) if (stump[i] > kBare && backs[i] & 2) backs[i] |= 4;
        const std::function<float(int)> rest = [&](int i) { return stump[i] > kBare ? stump[i] : -wallline::kWhole; }; for (int i : walled) backs[i] &= 7; walled.clear();
        if (fresh) { std::vector<wallrows::Heights::Asked> ask; for (size_t k = 0; k < a.walled.size(); ++k) { const int i = a.walled[k]; const bool first = i < (int)new_.size() && new_[i]; if (lives.Is(i, a.links->born[i])) ask.push_back({ i, a.links->born[i], a.links->span[i].high, share[i] == 255 && !first, &a.wallOf[k] }); } if (!ask.empty() || !walls.all.empty()) walls.Say(ask, a.valley, a.bay, rest); std::fill(new_.begin(), new_.end(), (unsigned char)0); }
        if (!walls.all.empty()) walls.Step(dt, rest, [&](int i, unsigned born) { return !lives.Is(i, born) || i >= (int)a.want.size() ? 0 : a.want[i] ? 1 : share[i] ? 2 : 0; }); for (const auto& o : walls.all) { backs[o.i] = (unsigned char)(backs[o.i] & 7 | 8 | 1); walled.push_back(o.i); }
        for (const auto& e : a.links->same) if (lives.Is(e.number, a.links->born[e.number])) { stump[e.number] = stump[e.thing]; backs[e.number] = backs[e.thing]; }
        if (!a.crops.empty() || !crop.all.empty()) crop.Step(a.crops, a.sides, fresh, dt, [&](int i) { return a.links->born[i]; }, [&](int i, unsigned born) { return lives.Is(i, born); }, [&](int i) { return i < (int)a.want.size() && a.want[i]; }, [&](int i) { return share[i]; }); if (!crop.all.empty()) for (const auto& e : a.links->same) if (crop.Is(e.thing)) { if (e.number >= (int)crop.is.size()) crop.is.resize(e.number + 1, 0); crop.is[e.number] = 1; }
    }
    // How high thing i, if it goes, still stands at a place of the world; Flat: but for what stays behind him (backs & 2)
    float Flat(int i, float x, float y) const { const auto* const o = walls.Find(i); return o ? walls.Top(*o, x, y, stump[i] > kBare ? stump[i] : -wallline::kWhole) : stump[i]; }
    float Ends(int i, float x, float y) const { float h = Flat(i, x, y); if (backs[i] & 2 && stump[i] > kBare) { const float rise = std::max(leanTo[0] || leanTo[1] ? Lean(leanTo, leanX, leanY, x, y, leanSteep, leanHigh) : 0, backs[i] & 4 ? LeanFar(wall, wallN, x, y) : 0); if (rise > 0) h = std::max(h, stump[i] + rise); } return crop.Is(i) ? std::max(h, crop.Ends(x, y)) : h; }
    // The rows for the pixels, from the feet and the zero they are drawn with; after Step, once a frame. What finds no room there goes by its rest alone
    int Rows(uint32_t (*row)[4], const float* feet, float zero)
    {
        if (walls.all.empty()) return 0; const std::vector<int> all = walled; for (int i : all) backs[i] &= 7; walled.clear(); const int n = walls.Pack(row, feet, zero, [&](int i) { return stump[i] > kBare ? stump[i] : -wallline::kWhole; }, [&](int i, int slot) { heads[i] = (unsigned short)slot; backs[i] = backs[i] & (slot ? 7 : 1) | 8; walled.push_back(i); }); if (told) for (const auto& e : told->same) if (lives.Is(e.number, told->born[e.number])) { backs[e.number] = backs[e.thing]; heads[e.number] = heads[e.thing]; } return n;
    }
};

template <class T> struct Slot   // a finished thing handed from one thread to another; the reader never waits
{
    std::mutex m; std::shared_ptr<T> it; void Put(std::shared_ptr<T> v) { std::lock_guard<std::mutex> g(m); it.swap(v); } void Take(std::shared_ptr<T>& into) { std::unique_lock<std::mutex> g(m, std::try_to_lock); if (g.owns_lock() && it != into) into = it; }
};

typedef void (*Choice)(const Links& links, const In& in, std::vector<unsigned char>& given, std::vector<float>& stump, std::vector<float>& level); inline Choice choice = nullptr; inline void (*chosen)(const Links& links, const In& in, Answer& a) = nullptr;   // who chooses when In::map is set (objpieces.h), and what it makes of the answer; on Cutter's second thread
// The last word on the parts of buildings near him: each wall for itself (wallline.h). What the plan before it says stays the plan's own memory: this only looks at it
struct WallRule
{
    std::unordered_map<const CutForm*, std::vector<wallline::Wall>> known; wallline::Door door; wallline::Memory memory; V3 lastAt = { 1e9f, 0, 0 }; double made = 0, longest = 0; int walls = 0;   // known: by model, once (a CutForm is never freed); made, longest: ms
    const std::vector<wallline::Wall>* Of_(const CutForm* f)
    {
        const auto e = known.find(f); if (e != known.end()) return &e->second; const auto t = std::chrono::steady_clock::now(); std::vector<float> v; v.reserve(f->tri.size() * 9); std::vector<unsigned> n(f->tri.size() * 3); for (size_t k = 0; k < n.size(); ++k) n[k] = (unsigned)k; float to[3]; for (int k = 0; k < 3; ++k) to[k] = f->half[k] / CutForm::kOne; for (const auto& q : f->tri) for (const auto& c : q.p) for (int k = 0; k < 3; ++k) v.push_back(c[k] * to[k]);
        auto& w = known[f] = wallline::Walls(v.data(), n.data(), f->tri.size()); walls += (int)w.size(); const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); made += ms; longest = std::max(longest, ms); return &w;
    }
    static bool Part(const CutObj& o) { return o.flags & kBuild && !(o.flags & (kFrame | kMoves | kNever | kRock)); }
    // The houses he is inside: something over him and round him (two of five lines up), walls in ten of sixteen directions, and of those three at least are the house's. Or he stands on it and it has walls on both sides of him, twice at least: a house that has lost half of its walls
    static std::unordered_set<int> Own(const Links& l, V3 feet, const std::vector<unsigned char>& foot)
    {
        std::vector<int> about; for (int i : l.live) { const Links::Ball& b = l.ball[i]; if (Part(l.obj[i]) && l.house[i] && std::hypot(b.mid.x - feet.x, b.mid.y - feet.y) < b.r + 800) about.push_back(i); } std::unordered_set<int> own; int over = 0;
        for (int k = 0; k < 5; ++k) { const V3 a = feet + V3{ k == 1 ? 100.f : k == 2 ? -100.f : 0, k == 3 ? 100.f : k == 4 ? -100.f : 0, 110 }, b = a + V3{ 0, 0, 1400 }; for (int i : about) if (std::hypot(l.ball[i].mid.x - a.x, l.ball[i].mid.y - a.y) < l.ball[i].r && Planner::First(l, i, a, b) <= 1) { ++over; break; } } if (over < 2) return own;
        std::unordered_map<int, int> of; int met = 0, who[16] = {}; const V3 he = feet + V3{ 0, 0, 100 }; for (int k = 0; k < 16; ++k) { const V3 e = { std::cos(k * 0.3926991f), std::sin(k * 0.3926991f), 0 }; float best = 800; int whose = 0; for (int i : about) { const V3 w = l.ball[i].mid - he; if (std::fabs(w.x * e.y - w.y * e.x) > l.ball[i].r || Dot(w, e) < -l.ball[i].r) continue; const float t = Planner::First(l, i, he, he + e * best); if (t <= 1) { best *= t; whose = l.house[i]; } } who[k] = whose; if (whose) { ++met; ++of[whose]; } }
        if (met >= 10) for (const auto& e : of) if (e.second >= 3) own.insert(e.first);
        for (int i : about) if (i < (int)foot.size() && foot[i] && !own.count(l.house[i])) { int both = 0; for (int k = 0; k < 8; ++k) both += who[k] == l.house[i] && who[k + 8] == l.house[i]; if (both >= 2) own.insert(l.house[i]); } return own;
    }
    // Is he in a house? First of all, once a plan. foot: Planner's: what he stands on
    bool Enter(const Links& l, const In& in, const std::vector<unsigned char>& foot)
    {
        const V3 feet = Of(in.feet); std::unordered_set<int> own = Own(l, feet, foot); if (own.empty() && door.in) for (int i : l.live) if (i < (int)foot.size() && foot[i] && l.house[i] && Part(l.obj[i]) && door.own.count(l.house[i])) { own = door.own; break; }   /* he is in until he has stepped off it: in a yard with a roof here and there it would change with every step */
        return door.Step(!own.empty(), own, { feet.x, feet.y, feet.z });
    }
    void Say(const Links& l, const In& in, const std::vector<V3>& around, Answer& a)   // around: Planner's: where one can stand round him
    {
        const int how = wallLines.load(); if (!how) return; const auto t = std::chrono::steady_clock::now(); const V3 feet = Of(in.feet);
        wallline::Site s; s.feet = { feet.x, feet.y, feet.z }; s.lens = { in.camera[0], in.camera[1], in.camera[2] }; s.inside = door.in; s.own = &door.own; s.pieces = how == 2; if (how == 1 && !s.inside) { memory = wallline::Memory(); lastAt = feet; return; }   /* outside all is as the planner said */ std::vector<wallline::P3> ground; for (const V3& p : around) if (std::hypot(p.x - feet.x, p.y - feet.y) < 420) ground.push_back({ p.x, p.y, p.z }); { const V3 d = feet - lastAt; if (Dot(d, d) > kJump * kJump || in.fresh) memory = wallline::Memory(); lastAt = feet; } s.memory = &memory; s.dt = in.dt; s.ground = ground.empty() ? nullptr : &ground;
        std::vector<wallline::Part> part; std::vector<int> of; a.stump.resize(l.n, kBare); a.stays.resize(l.n, 0);
        for (int i : l.live)
        {
            const CutObj& o = l.obj[i]; if (std::hypot(o.mid[0] - feet.x, o.mid[1] - feet.y) > 2000 + std::hypot(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 }))) continue; const bool build = Part(o); const unsigned char by = !a.want[i] ? 0 : a.stump[i] > kBare ? 2 : 1; if (!build && by != 1) continue;
            wallline::Part p; p.build = build; p.by = by; p.stump = by == 2 ? a.stump[i] : 0; p.house = l.house[i]; for (int k = 0; k < 3; ++k) { p.at[k] = p.mid[k] = o.mid[k]; for (int j = 0; j < 3; ++j) p.axis[k][j] = o.axis[k][j]; } p.half[0] = Reach(o, { 1, 0, 0 }); p.half[1] = Reach(o, { 0, 1, 0 }); p.half[2] = Reach(o, { 0, 0, 1 });
            if (const CutForm* const f = build ? l.fine[i] : nullptr) { int k = 0; for (int j = 1; j < 3; ++j) if (f->half[j] > f->half[k]) k = j; p.scale = f->half[k] > 0.01f ? o.half[k] / f->half[k] : 1; p.walls = Of_(f); } part.push_back(p); of.push_back(i);
        }
        const auto say = wallline::Make(part, s, &a.walls_, &a.valley); a.bay = wallline::Bay(s); std::vector<std::pair<float, int>> near_; bool less = false;
        for (size_t k = 0; k < of.size(); ++k) { const int i = of[k]; const wallline::Answer& w = say[k]; if (how == 1 && (w.valley || (w.line.empty() && !door.own.count(l.house[i])))) continue; if (w.by && !part[k].by && strict.load() && only.load()) continue;   /* it hides nothing of him: here the walls only save what is to stay of a thing that goes (the far walls of his house), they take nothing besides */   /* another house before his: as the planner said */ if (!w.by) { if (part[k].by) { a.want[i] = 0; a.stump[i] = kBare; a.stays[i] = 1; less = true; } continue; } a.want[i] = 1; const float to = w.by == 2 && w.stump > -1e8f ? w.stump : kBare; less = less || (a.stump[i] > kBare && to <= kBare); if (w.by == 2 && to > kBare && a.stump[i] <= kBare) a.based.push_back(i); a.stump[i] = to; if (w.valley || !w.line.empty()) near_.push_back({ std::hypot(l.ball[i].mid.x - feet.x, l.ball[i].mid.y - feet.y) - l.ball[i].r, (int)k }); }
        if (less) { const auto out = [&](int i) { return !a.want[i] || a.stump[i] <= kBare; }; int first = 0; for (int k = 0; k < a.basedOwn; ++k) first += !out(a.based[k]); a.based.erase(std::remove_if(a.based.begin(), a.based.end(), out), a.based.end()); a.basedOwn = first; }
        std::sort(near_.begin(), near_.end()); a.wallAt.assign(l.n, 0); for (const auto& e : near_) { const int i = of[e.second]; a.walled.push_back(i); a.wallOf.push_back(say[e.second]); a.wallAt[i] = (int)a.walled.size(); } const auto has = [&](int i) { return (a.wallAt[i] && a.wallOf[a.wallAt[i] - 1].valley) || !a.want[i]; }; for (auto* q : { &a.leans, &a.fars }) q->erase(std::remove_if(q->begin(), q->end(), has), q->end());   // (what the plan before leaves standing behind him stays; the walls judged one by one only add to it)
        for (const auto& e : l.same) { a.want[e.number] = a.want[e.thing]; a.stump[e.number] = a.stump[e.thing]; a.stays[e.number] = a.stays[e.thing]; } a.wallMs = (float)std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); a.wallMade = (float)made; a.wallsKnown = walls; a.wallModels = known.size();
    }
};

// Outside: the walls whose ground lines the houses before him are drawn up to (housecut.h; the lines are houseline.h's)
struct HouseRule
{
    struct One { std::vector<houseline::Side> sides; std::vector<houseline::Row> rows; }; std::unordered_map<int, One> known; std::shared_ptr<const Links> of; bool lined = false; int last = 0; double made = 0; int asked = 0; static constexpr float kSwitch = 96;   // known: by house, until the connections change
    static float Land(const Links& l, float x, float y) { const int a = Linker::Cell(x, 4096), b = Linker::Cell(y, 4096); const auto t = l.tiles.find(Linker::Key(a, b)); const float h = t == l.tiles.end() || !t->second->land ? houseline::kBare : t->second->Ground(x - a * 4096.f, y - b * 4096.f); return std::fabs(h) < 1e8f ? h : houseline::kBare; }
    // A box without triangles: a thin one is one wall, a thick one has four. axis: with the one that stands up last
    static std::vector<wallline::Wall> Box(const CutObj& o, float axis[3][3])
    {
        int a = 0; for (int k = 1; k < 3; ++k) if (std::fabs(o.axis[k][2]) > std::fabs(o.axis[a][2])) a = k; const int e = a == 0 ? 1 : 0, f = a == 2 ? 1 : 2; const float up = o.axis[a][2] < 0 ? -1.f : 1.f; for (int j = 0; j < 3; ++j) { axis[2][j] = o.axis[a][j] * up; axis[0][j] = o.axis[e][j]; } for (int j = 0; j < 3; ++j) axis[1][j] = axis[2][(j + 1) % 3] * axis[0][(j + 2) % 3] - axis[2][(j + 2) % 3] * axis[0][(j + 1) % 3];
        const float h[2] = { o.half[e], o.half[f] }, z = o.half[a]; std::vector<wallline::Wall> w; const auto put = [&](float x, float y, float d, float half, float along) { wallline::Wall v; v.n[0] = x; v.n[1] = y; v.d = d; v.half = half; v.from = -along; v.to = along; v.low = -z; v.high = z; v.area = 4 * along * z; for (int k = 0; k < wallline::kNodes; ++k) v.rail[k] = 1e9f; w.push_back(v); };
        if (std::min(h[0], h[1]) < 60) { if (h[0] < h[1]) put(1, 0, 0, h[0], h[1]); else put(0, 1, 0, h[1], h[0]); } else { put(1, 0, h[0] - 4, 4, h[1]); put(1, 0, 4 - h[0], 4, h[1]); put(0, 1, h[1] - 4, 4, h[0]); put(0, 1, 4 - h[1], 4, h[0]); } return w;
    }
    const One& House(const Links& l, int h, WallRule& walls)
    {
        const auto e = known.find(h); if (e != known.end()) return e->second; const auto t = std::chrono::steady_clock::now(); std::vector<wallline::Part> part; std::vector<std::vector<wallline::Wall>> own; std::vector<int> all; for (int i : l.live) if (l.house[i] == h && WallRule::Part(l.obj[i])) all.push_back(i); part.reserve(all.size()); own.reserve(all.size()); std::vector<const wallline::Part*> parts;
        for (int i : all) { const CutObj& o = l.obj[i]; wallline::Part p; p.house = h; p.build = true; for (int k = 0; k < 3; ++k) { p.at[k] = p.mid[k] = o.mid[k]; for (int j = 0; j < 3; ++j) p.axis[k][j] = o.axis[k][j]; } p.half[0] = Reach(o, { 1, 0, 0 }); p.half[1] = Reach(o, { 0, 1, 0 }); p.half[2] = Reach(o, { 0, 0, 1 }); if (const CutForm* const f = l.fine[i]) { int k = 0; for (int j = 1; j < 3; ++j) if (f->half[j] > f->half[k]) k = j; p.scale = f->half[k] > 0.01f ? o.half[k] / f->half[k] : 1; p.walls = walls.Of_(f); } else if (p.half[2] >= 40 && !(l.is[i] & Links::kFlat)) { own.push_back(Box(o, p.axis)); p.walls = &own.back(); } part.push_back(p); }
        for (const auto& p : part) parts.push_back(&p); One& to = known[h]; to.sides = houseline::Sides(parts, [&](float x, float y) { return Land(l, x, y); }, &to.rows); made += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); ++asked; return to;
    }
    void Say(const std::shared_ptr<const Links>& links, const In& in, Planner& p, WallRule& walls)
    {
        const Links& l = *links; p.crops.clear(); p.sides.clear(); const bool was = lined; lined = false; if (!groundLine.load() || !in.given || in.inside) return; if (of != links) { known.clear(); of = links; } std::vector<int> all; std::vector<int> house; for (int i : l.live) if (p.MayCrop(l, in, i)) { all.push_back(i); if (WallRule::Part(l.obj[i]) && l.house[i]) house.push_back(l.house[i]); } if (all.empty()) return; std::sort(house.begin(), house.end()); house.erase(std::unique(house.begin(), house.end()), house.end());
        const auto ground = [&](float x, float y) { const int u = (int)std::floor((x - in.floorX) / 64), v = (int)std::floor((y - in.floorY) / 64); if (in.hasFloor && u >= 0 && v >= 0 && u < In::kFloors && v < In::kFloors) if (const float f = in.floor[v * In::kFloors + u]; f < 1e8f && std::fabs(f - in.feet[2]) < 200) return f; return Land(l, x, y); };
        const auto put = [&](const houseline::Side& s) { housecut::Side o; o.n[0] = s.n[0]; o.n[1] = s.n[1]; o.d = s.d; o.from = s.from; o.to = s.to; o.foot = houseline::Foot(s, in.feet[0], in.feet[1], ground, in.feet[2]); p.sides.push_back(o); };
        // One house gives the line, the one whose wall is nearest to him, and all that hides him ends there: of the others as little goes as can be. It stays that one until another is nearer by kSwitch, or it hides him no more
        const float least = was ? -housecut::kIn : -48.f; int best = 0; float near_ = kNone; houseline::Side row; bool byRow = false; for (int h : house)
        {
            const One& o = House(l, h, walls); float d = kNone; houseline::Side s; for (const auto& e : o.sides) { housecut::Side q; q.n[0] = e.n[0]; q.n[1] = e.n[1]; q.d = e.d; q.from = e.from; q.to = e.to; if (housecut::Before(q, in.feet, in.camera) && housecut::Out(q, in.feet) >= least) d = std::min(d, housecut::Near(q, in.feet)); }
            bool r = false; if (d >= kNone && houseline::Between(o.rows, { in.feet[0], in.feet[1], in.feet[2] }, { in.camera[0], in.camera[1], in.camera[2] }, s)) { d = houseline::Far(s, in.feet[0], in.feet[1]); r = true; }   /* (in a court, in an inner corner he is outside of no side: the wall that the way to the eye meets first) */ if (d - (was && h == last ? kSwitch : 0) < near_) { near_ = d - (was && h == last ? kSwitch : 0); best = h; row = s; byRow = r; }
        }
        if (!best) return; last = best; for (const auto& s : House(l, best, walls).sides) put(s); if (byRow) put(row); if (housecut::Nearest(p.sides, in.feet, in.camera, least) < 0) { p.sides.clear(); return; } p.crops = all; std::vector<unsigned char> in_(l.n, 0); for (int i : all) in_[i] = 1; for (const auto& e : l.same) if (in_[e.thing]) p.crops.push_back(e.number); lined = true;
    }
};

struct Thinker   // one plan after the other: whoever chooses, the plan, what it makes of the answer
{
    std::vector<unsigned char> given; std::vector<float> ends, level; Planner p; WallRule walls; HouseRule houses;
    // While he moves changes wait (Calm). When he has stood for kStill seconds, and nobody he fights has moved, all that waits is let go in one step: the plan is made as if he had always stood here. So it does not depend on the way he came. Again only when the choice has changed since
    V3 stoodAt = { 1e9f, 0, 0 }, viewThen = {}; float others[24][3] = {}; int otherN = 0; unsigned number = 0; float stoodFor = 0, arriving = 0; V3 lastAt = { 1e9f, 0, 0 }, cameTo = {}; Lives round; bool settled = false; int settles = 0; std::vector<unsigned char> then; std::vector<float> endsThen;
    bool Due(const Links& l, const In& in)
    {
        const V3 feet = Of(in.feet), view = Of(in.camera) - feet; const auto off = [](V3 a, V3 b, float far_) { const V3 d = a - b; return Dot(d, d) > far_ * far_; }; bool same = !off(feet, stoodAt, 24) && !off(view, viewThen, 48) && otherN == in.otherN; for (int k = 0; k < in.otherN && same; ++k) same = !off(Of(in.others[k]), Of(others[k]), 48);
        // He came here at once (a door, a journey, setpos), or most of what is round him is another world than it was (a save was loaded where he stands): for kArrives seconds, until he walks on, every plan of a world that has changed is made afresh, as it is loaded bit by bit: what went because half of a house was not there yet does not stay gone
        const bool new_ = number != l.number; int come = 0; if (new_) round.See(l, [&](int i) { come += round.born[i] != 0; }); const bool jumped = off(feet, lastAt, kJump) || come * 2 > (int)l.live.size(); lastAt = feet; if (jumped) { arriving = kArrives; cameTo = feet; } else arriving = off(feet, cameTo, 100) ? 0 : std::max(0.f, arriving - in.dt); const bool afresh = arriving > 0 && (jumped || new_);
        if (!same) { stoodAt = feet; viewThen = view; otherN = in.otherN; memcpy(others, in.others, sizeof others); number = l.number; stoodFor = 0; settled = false; return afresh; }
        if (number != l.number) { number = l.number; if (settled) { settled = false; stoodFor = 0; } }   // something was loaded, or a thing was pushed. That does not put the first time off (at a place with bags that swing it would never come), and he does not stay with what was planned while half of the world was not there yet
        stoodFor += in.dt; return afresh || (!settled && stoodFor >= kStill);
    }
    std::shared_ptr<Answer> Make(const std::shared_ptr<const Links>& l, In& in)
    {
        const auto t = std::chrono::steady_clock::now(); auto a = std::make_shared<Answer>(); const auto once = [&] { if (in.map && choice) { choice(*l, in, given, ends, level); in.level = level.empty() ? nullptr : level.data(); in.given = given.data(); in.givenStump = ends.data(); in.givenN = l->n; in.givenSoon = (int)choiceSoon.size() >= l->n ? choiceSoon.data() : nullptr; } in.within = walls.door.in; p.Make(l, in); if (in.given) walls.Enter(*l, in, p.foot); };
        if (in.map && choice && Due(*l, in)) { const float dt = in.dt; const int was = p.flips; p = Planner(); houses.lined = false; p.flips = was; in.fresh = true; in.dt = 100; std::vector<unsigned char> w, s; std::vector<float> h; for (int k = 0; k < 8; ++k) { once(); in.fresh = false; if (k && w == p.want && s == p.stays && h == p.stump) break; w = p.want; s = p.stays; h = p.stump; } in.dt = dt; settled = true; ++settles; then = given; endsThen = ends; }
        else { once(); if (settled && (given != then || ends != endsThen)) { settled = false; stoodFor = 0; } }
        if (in.map && choice) { a->byMap.assign(l->n, 0); for (int i : l->live) a->byMap[i] = given[i] == 3; for (const auto& e : l->same) a->byMap[e.number] = a->byMap[e.thing]; } a->want = p.want; a->why = p.why; if (in.given) a->footing = p.footing; a->stump = p.stump; a->based = p.based; a->basedOwn = p.basedOwn; a->leans = p.leans; a->leanX = p.leanX; a->leanY = p.leanY; if (in.given) { a->leanTo[0] = p.plane.x; a->leanTo[1] = p.plane.y; if (p.hasFar) { a->walls.push_back(p.FarSlab()); for (int i : p.leans) if (p.beside[i]) a->fars.push_back(i); } } a->leanSteep = p.leanSteep; a->leanHigh = p.leanHigh; a->dark = p.dark; a->darkHigh = p.darkHigh; a->darkX = p.darkX; a->darkY = p.darkY; a->within = in.given && walls.door.in; if (in.given && !a->within) { houses.Say(l, in, p, walls); a->crops = p.crops; a->sides = p.sides; p.Crop(*l, *a); } else houses.lined = false;   /* in a house the walls say it */ a->floating = in.given ? p.floating : 0; if (in.given) { a->stays = p.stays; a->line = p.line; for (size_t i = 0; i < a->byMap.size() && i < p.stays.size(); ++i) if (p.stays[i] || p.want[i]) a->byMap[i] = 0; walls.Say(*l, in, p.around, *a); } a->links = l; { static std::atomic<unsigned> made{ 0 }; a->number = ++made; } if (in.map && choice && chosen) chosen(*l, in, *a); a->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); return a;
    }
};
inline bool Linker::Under(const Links& l, int i, int j, float down)
{
    const CutObj& o = l.obj[i]; const float a = Reach(o, { 1, 0, 0 }) * 0.5f, b = Reach(o, { 0, 1, 0 }) * 0.5f, low_ = l.span[i].low; const V3 m = l.ball[i].mid; if (l.obj[j].flags & kNoTouch || l.span[j].low >= low_ + 8 || l.span[j].high <= low_ - down) return false; const float top = std::min(m.z, low_ + 24);
    for (int q = 0; q < 5; ++q) { const float x = m.x + (q == 1 ? a : q == 2 ? -a : 0), y = m.y + (q == 3 ? b : q == 4 ? -b : 0); if (Planner::Blocks(l.obj[j], l.shape[j], { x, y, top }, { x, y, low_ - down })) return true; } return false;
}
inline void Linker::Riders(Links& l)   // what is right under each loose thing where it is now: under its middle and four places round that
{
    l.riders.clear(); l.ride.clear(); l.ride1.assign(1, 0); std::unordered_map<uint64_t, std::vector<int>> mine; for (int i : l.live) if (l.obj[i].flags & kRides) { l.riders.push_back(i); Columns(i, 0, [&](int x, int y) { mine[Key(x, y)].push_back(i); }); } if (l.riders.empty()) return;
    std::sort(l.riders.begin(), l.riders.end(), [&](int a, int b) { return l.span[a].low < l.span[b].low || (l.span[a].low == l.span[b].low && a < b); }); std::vector<int> order(l.n, 0); for (size_t k = 0; k < l.riders.size(); ++k) order[l.riders[k]] = (int)k;
    for (size_t k = 0; k < l.riders.size(); ++k) { const int i = l.riders[k]; const CutObj& o = l.obj[i]; const float a = Reach(o, { 1, 0, 0 }) * 0.5f, b = Reach(o, { 0, 1, 0 }) * 0.5f, low_ = l.span[i].low; const V3 m = l.ball[i].mid; const size_t from = l.ride.size(); if (low_ <= GroundAt(m.x, m.y) + 12) l.ride.push_back(0);
        float top = std::min(m.z, low_ + 24); for (float down : { 10.f, 24.f, 48.f }) { if (l.ride.size() > from) break; for (int q = 0; q < 5; ++q) { const V3 p = m + V3{ q == 1 ? a : q == 2 ? -a : 0, q == 3 ? b : q == 4 ? -b : 0, 0 }; const uint64_t at = Key(Cell(p.x, 256), Cell(p.y, 256)); const auto look = [&](const std::unordered_map<uint64_t, std::vector<int>>& in, bool loose) { const auto c = in.find(at); if (c == in.end()) return; for (int j : c->second) if (j != i && (!loose || order[j] < (int)k) && !(l.obj[j].flags & kNoTouch) && std::find(l.ride.begin() + from, l.ride.end(), j) == l.ride.end() && l.span[j].low < low_ + 8 && l.span[j].high > low_ - down && Planner::Blocks(l.obj[j], l.shape[j], { p.x, p.y, top }, { p.x, p.y, low_ - down })) l.ride.push_back(j); }; look(grid, false); look(mine, true); } }
        if (l.ride.size() == from) Columns(i, 0, [&](int x, int y) { const auto c = grid.find(Key(x, y)); if (c != grid.end()) for (int j : c->second) if (j != i && !(l.obj[j].flags & (kNoTouch | kRides)) && std::find(l.ride.begin() + from, l.ride.end(), j) == l.ride.end() && MeetsBelow(l.obj[j], l.shape[j], o, l.shape[i], kTouch, [](int, float, float) { return kNone; })) l.ride.push_back(j); });   // a broom that leans at a wall: under its middle there is nothing
        l.ride1.push_back((int)l.ride.size()); }
}
struct Cutter   // both threads. All its functions are for the game's thread, but CellIn and CellOut may be called from any other as well
{
    struct Cell { unsigned id = 0; bool gone = false; std::vector<int> num; std::vector<CutObj> obj; std::vector<Shape> shape; std::vector<unsigned> part, life; std::shared_ptr<const Block> saved; bool hasLand = false; Land land; };
    std::mutex m; std::condition_variable wake1, wake2; std::vector<std::unique_ptr<Cell>> todo; In ask; bool asked = false, stop = false; Slot<const Links> links; Slot<const Answer> answer; std::shared_ptr<const Answer> last; Fade fade; Hand hand; std::atomic<float> linkMs{ 0 }, planMs{ 0 }; std::atomic<int> late{ 0 }, guessed{ 0 }; /* things whose landscape came after them, so far; and those that still wait for it */ std::atomic<size_t> bytes{ 0 }; std::thread one, two;
    Cutter() { one = std::thread([this] { Link(); }); two = std::thread([this] { Plan(); }); }
    ~Cutter() { { std::lock_guard<std::mutex> g(m); stop = true; } wake1.notify_all(); wake2.notify_all(); one.join(); two.join(); }
    void CellIn(std::unique_ptr<Cell> c) { { std::lock_guard<std::mutex> g(m); todo.push_back(std::move(c)); } wake1.notify_one(); }
    void CellOut(unsigned id) { auto c = std::make_unique<Cell>(); c->id = id; c->gone = true; CellIn(std::move(c)); }
    void Ask(const In& in) { { std::unique_lock<std::mutex> g(m, std::try_to_lock); if (!g.owns_lock()) return; ask = in; asked = true; } wake2.notify_one(); }   // ten times a second, when he has moved a step, when the view turns
    const Answer* Show(float dt, unsigned char* share, Under* under = nullptr, const unsigned* life = nullptr, const InForce& force = nullptr) { answer.Take(last); if (last) { hand.Step(*last, share, life, force); fade.Step(*last, dt, share, life, &hand); if (under) under->Step(*last, dt, share, life, &hand); } return last.get(); }   // every frame. under: with In::dark or In::base. force: whether the map of heights has what an object leaves to it; what hand holds is to be asked as an object still
private:
    void Link()
    {
        Linker k; for (;;) { std::vector<std::unique_ptr<Cell>> now; { std::unique_lock<std::mutex> g(m); wake1.wait(g, [&] { return stop || !todo.empty(); }); if (stop) return; now.swap(todo); }
            const auto t = std::chrono::steady_clock::now(); for (auto& c : now) if (c->gone) k.Drop(c->id); else k.Add(c->id, c->num.data(), c->obj.data(), c->shape.size() == c->num.size() ? c->shape.data() : nullptr, (int)c->num.size(), c->hasLand ? &c->land : nullptr, c->part.size() == c->num.size() ? c->part.data() : nullptr, c->saved.get(), c->life.size() == c->num.size() ? c->life.data() : nullptr);
            auto made = k.Make(); linkMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t).count(); planclock::Add(planclock::kLinks, linkMs); bytes = k.Bytes() + made->Bytes(); { int n = 0; for (int i : made->live) n += k.guess[i]; guessed = n; late = k.regrounded; } links.Put(std::move(made)); { std::lock_guard<std::mutex> g(m); asked = asked || last_; } wake2.notify_one(); }
    }
    void Plan()
    {
        Thinker p; for (;;) { In in; { std::unique_lock<std::mutex> g(m); wake2.wait(g, [&] { return stop || asked; }); if (stop) return; in = ask; asked = false; last_ = true; } std::shared_ptr<const Links> l; { std::lock_guard<std::mutex> g(links.m); l = links.it; } if (!l) continue;
            auto a = p.Make(l, in); planMs = (float)a->ms; planclock::Add(planclock::kThings, a->ms); answer.Put(std::move(a)); }
    }
    bool last_ = false;
};
}   // namespace objplan
