// What is cut open goes by placed objects ("classic cut 5"; docs\classic\DESIGN.md, section 3): from the share of each object that is gone to the pixels. Part of f4rhi.cpp.
//
// The layer asks at every draw into the world's picture what it is made of (N11_SetObjects; native\n11_draw.h, Context::ObjPieces). A draw of one object has one state. A merged
// mesh is a row of stretches of triangles, one for each copy of a source mesh at each level of detail, and is drawn in pieces: neighbours that do the same together, what is wholly
// gone not at all. Each piece gives its state to the pixel shaders (cut.hlsli, F4CutObject) as one number of the root signature. Every pass draws the same pieces with the same
// states, so no pass sees a wall another has removed. What has no object (0) is cut by the map of heights, as with "classic cut 4".
//
// Who gives what: objcut::Use(value, runs) once: whose triangles a draw has; objcut::Stale() when that changes (a cell comes or goes); objcut::States(share, stump, backs, count)
// every frame before the first draw, on the game's thread: how much of each object is gone. With classic\cutobj.inl: Use([](const F4GeoDraw* p, const void*, unsigned long long, const float*) { return p ? CutObj_Draw(p) : CutObj_Direct(); }, CutObj_Runs). All of it runs where the game draws; nothing here is locked.
// Tests: "classic cutobj N" gives numbers of its own: one mesh in four is an object, in the others every 200 triangles are another; 1: a fifth of them fade out and in, 2: a fifth are gone,
// 3: a fifth are half gone, 4: a fifth are gone down to 100 units over the player's feet, 5: all stay, 0: off; -1: nothing is cut at all, to compare what it costs.
#ifndef F4OBJPART
#define F4OBJPART
struct N11ObjPart { unsigned first, count, state; };   // as in native\n11_objects.h
#endif
extern "C" int N11_Objects(); extern "C" void N11_SetObjects(unsigned (*of)(const F4GeoDraw* p, const void* key, unsigned long long byte, const float* b2, const unsigned* start, unsigned first, unsigned count, const N11ObjPart** parts, unsigned* state)); extern "C" void N11_ObjectsOn(int on); extern "C" void N11_ObjBones(unsigned* out); extern "C" void N11_SetObjMiss(void (*miss)(const F4GeoDraw* p, const void* key, int why, unsigned draws, const unsigned* starts, const unsigned* counts));
namespace objcut {
enum { kKnown = 256, kBacks = 512, kStump = 1024, kLean = 2048, kMapToo = 4096, kWalls = 8192, kLine = 16384, kCrop = 32768, kMax = 65536 };   // cut.hlsli: f4obj_state. kMapToo: what stays of it goes by the map of heights as well (true interiors). kLine: its walls are judged one by one: the upper 16 bits are the number of its header (Rows). kCrop: it stays up to a line of the picture (Crop)
// value: of a draw (p: its packet, null for a plain call; key, byte, b2: see Device::objFor, native\n11_objects.h): 0 no object known; bit 31: a merged mesh, whose runs `runs` gives by this value; else the object's number
typedef unsigned (*ValueOf)(const F4GeoDraw* p, const void* key, unsigned long long byte, const float* b2); typedef unsigned (*RunsOf)(unsigned value, const CutObjRun** runs);
struct Part { UINT end, state; }; struct Mesh { UINT version = 0; std::vector<Part> part; };   // a mesh's stretches as they are drawn now: its runs, those side by side that do the same as one
static bool rooms = false;   // he is in a true interior where single things may go (roomthings.inl), whatever way of cutting is chosen for the street
static ValueOf valueOf = nullptr; static RunsOf runsOf = nullptr; static bool on = false, fresh = true, stumps = false; static bool only = false; static unsigned char reach[kMax];   // only: Only, below; reach: by number: some of it lies behind him
 static int test = 0; static UINT version = 1; static float zero = 0;
static UINT state[kMax]; static unsigned char share[kMax], backs[kMax], known[kMax], crop[kMax]; static unsigned short head[kMax]; static bool allKnown = true; static float stump[kMax]; static UINT used = 1; static std::vector<Mesh> meshes; static std::vector<N11ObjPart> out;   // meshes: by the lower bits of their value, which are small numbers
static struct { UINT64 ticks, asked, questions, draws[2][4], pieces, left, meshes, both, differ; UINT frames, timed; } stat = {};   // draws: by packets, by calls: without an object, of one object, a merged mesh whole, one in pieces; left: triangles not drawn; ticks: of Frame; asked: of all `questions` in the `timed` frames, one in 16

static const Mesh& Parts(UINT value)
{
    const UINT at = value & 0x7fffffff; if (at >= 1u << 20) { static const Mesh none; return none; } if (at >= meshes.size()) meshes.resize(at + 1 + at / 2); Mesh& m = meshes[at]; if (m.version == version) return m; m.version = version; m.part.clear(); ++stat.meshes; const CutObjRun* r = nullptr; const UINT n = runsOf ? runsOf(value, &r) : 0; bool going = false;
    for (UINT i = 0; i < n; ++i) { if (r[i].object == ~0u) { if (!m.part.empty()) m.part.back().end = r[i].end; continue; } const UINT s = state[r[i].object & 0xffff]; going = going || (s & 255); if (!m.part.empty() && m.part.back().state == s) m.part.back().end = r[i].end; else m.part.push_back({ r[i].end, s }); }
    if (going) for (Part& p : m.part) if ((p.state & kKnown) && !(p.state & 255)) p.state |= kBacks;   // what stays beside it in the same mesh: nobody is to look into hollow walls
    return m;
}
static bool Gone(UINT s) { return (s & 255) == 255 && !(s & (kStump | kCrop)); }
// The game draws the world's depth first, by calls, and its colours by packets: a mesh with one number here and another there would leave black holes. Looked for in the timed frames
static std::unordered_map<UINT64, UINT> seen[2];
static void Same(bool call, const void* key, unsigned long long byte, UINT value) { const UINT64 k = (UINT64)key ^ byte << 40 ^ byte >> 24; seen[call][k] = value; auto it = seen[!call].find(k); if (it == seen[!call].end() || !((it->second | value) >> 31)) return; ++stat.both; if (it->second != value) ++stat.differ; }   // (what is not merged is drawn many times from one buffer: nothing to compare)
static struct { double ms = 0; unsigned long long frames = 0; } askedAll;   // what the answers took in the timed frames of all `measure&` so far, without the reading of the clock
static void Asked(double* ms, unsigned long long* frames) { *ms = askedAll.ms; *frames = askedAll.frames; }
static double Clock(); static bool timing = false; static UINT64 Ticks() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
enum { kWhys = 7 }; static const char* const whyNot[kWhys] = { "", "its pixel shader knows no objects", "a geometry shader or no list of triangles", "no buffer to know it by", "its mesh has more than 1,500 pieces", "many copies in one call", "does not begin or end with a triangle" };   // why the map of heights answers for a draw of something that has a number (N11_SetObjMiss; the last one: Answer, below)
static void (*audit)(const F4GeoDraw* p, const void* key, unsigned value, UINT first, UINT count, int why) = nullptr;   // "classic objcheck" (objcheck.inl), for one picture
static void Miss(const F4GeoDraw* p, const void* key, int why, unsigned draws, const unsigned* starts, const unsigned* counts) { if (!audit) return; const UINT value = valueOf ? valueOf(p, key, 0, nullptr) : 0; if (value || why == 5) for (unsigned i = 0; i < draws; ++i) audit(p, key, value, starts ? starts[i] : 0, counts[i], why); }
static unsigned Answer(const F4GeoDraw* p, const void* key, unsigned long long byte, const float* b2, const unsigned* start, unsigned first, unsigned count, const N11ObjPart** parts, unsigned* s)   // from the layer
{
    static const N11ObjPart nothing = {}; const UINT value = valueOf ? valueOf(p, key, byte, b2) : 0; if (audit) { const UINT f = first + (value >> 31 && start ? *start : 0); audit(p, key, value, f, count, value >> 31 && (f % 3 || count % 3) ? 6 : 0); } UINT64* const by = stat.draws[p ? 0 : 1]; *s = only ? (UINT)kKnown : 0u;
    if (!(value >> 31)) { *s = value ? state[value & 0xffff] : only ? (UINT)kKnown : 0u; ++by[value ? 1 : 0]; if (!Gone(*s)) return 0; stat.left += count / 3; *parts = &nothing; return 1; }
    const std::vector<Part>& m = Parts(value).part; if (m.empty()) { ++by[0]; return 0; } if (m.size() == 1) { *s = m[0].state; ++by[2]; if (!Gone(*s)) return 0; stat.left += count / 3; *parts = &nothing; return 1; } if (start) first += *start; const UINT from = first / 3, to = (first + count) / 3; if (first % 3 || count % 3) { ++by[0]; return 0; }
    size_t i = std::upper_bound(m.begin(), m.end(), from, [](UINT t, const Part& q) { return t < q.end; }) - m.begin(); out.clear();
    if (i < m.size() && m[i].end >= to) { *s = m[i].state; ++by[2]; if (!Gone(*s)) return 0; stat.left += count / 3; *parts = &nothing; return 1; }
    ++by[3]; for (UINT at = from; at < to;) { const bool is = i < m.size(); const UINT end = is ? (std::min)(m[i].end, to) : to, what = is ? m[i].state : only ? (UINT)kKnown : 0u; ++i; if (end <= at) continue; if (Gone(what)) stat.left += end - at; else out.push_back({ (at - from) * 3, (end - at) * 3, what }); at = end; }
    stat.pieces += out.size(); if (out.empty()) { *parts = &nothing; return 1; } *parts = out.data(); return (UINT)out.size();
}
static unsigned Of(const F4GeoDraw* p, const void* key, unsigned long long byte, const float* b2, const unsigned* start, unsigned first, unsigned count, const N11ObjPart** parts, unsigned* s)
{
    if (!timing) return Answer(p, key, byte, b2, start, first, count, parts, s); const UINT64 t = Ticks(); const unsigned n = Answer(p, key, byte, b2, start, first, count, parts, s); { static const double hz = [] { LARGE_INTEGER h; QueryPerformanceFrequency(&h); return 1000.0 / h.QuadPart; }(), clock_ = Clock(); const UINT64 d = Ticks() - t; stat.asked += d; if (g_cutTimed) askedAll.ms += (d - clock_) * hz; } ++stat.questions; Same(!p, key, byte, valueOf ? valueOf(p, key, byte, b2) : 0); return n;
}

static void Use(ValueOf value, RunsOf runs) { valueOf = value; runsOf = runs; ++version; meshes.clear(); }
static void Stale() { ++version; }
// heads: of what has backs[n] & 8: the number of its header in Rows, which then says how high it stands; null: none has one.
// crops: by number: 1: it stays under the planes of Crop; as many as there are places in it; null: none.
// share: 0 stays, 255 gone, between: fading. stump: below this height of the world the object stays, -1e30f or null: none. backs: the backs of its walls are drawn, dark, because a neighbour is gone; null: only of what
// hangs in one mesh with something that goes, and where the map of heights has something. known: 0: this number is not judged yet, the map of heights answers for it; 2: it is, and the map answers for what stays of it as well; null: all are known. [0] is not used. count: places in the arrays
static void States(const unsigned char* s, const float* low, const unsigned char* b, UINT count, const unsigned char* k = nullptr, const unsigned short* heads = nullptr, const std::vector<unsigned char>* crops = nullptr)
{
    { static UINT had = 0; const UINT n = crops ? (std::min)((UINT)crops->size(), (UINT)kMax) : 0; if (n && memcmp(crop, crops->data(), n)) { memcpy(crop, crops->data(), n); fresh = true; } if (n < had) { memset(crop + n, 0, had - n); fresh = true; } had = n; }
    count = (std::min)(count, (UINT)kMax); if (count > used) used = count; if (heads && memcmp(head, heads, count * 2)) { memcpy(head, heads, count * 2); fresh = true; } if (memcmp(share, s, count)) { memcpy(share, s, count); fresh = true; } if (count < used) { memset(share + count, 0, used - count); fresh = true; }
    static bool all = true; if (k) { if (all || memcmp(known, k, count)) { memcpy(known, k, count); all = false; fresh = true; } } else if (!all) { all = true; fresh = true; } if (k && count < used) memset(known + count, 0, used - count); allKnown = all;
    static bool dark = false; if (b) { if (!dark || memcmp(backs, b, count)) { memcpy(backs, b, count); dark = true; fresh = true; } } else if (dark) { memset(backs, 0, sizeof backs); dark = false; fresh = true; } if (low ? !stumps || memcmp(stump, low, count * 4) : stumps) { stumps = low != nullptr; if (low) memcpy(stump, low, count * 4); fresh = true; }
}
// Where removed buildings stood: 64 x 64 cells, [north][east], 255: there; x, y: the world's place of the map's corner; cell: units a cell. The landscape there, and what lies flat less than `high` units over the player's feet,
// is drawn very dark, with an edge as soft as a cell is wide. The caller lets it come and go with the shares; dark null: none. Any time before the first draw; kept until the next call
static void Ground(const unsigned char* dark, float x = 0, float y = 0, float cell = 64, float high = 40) { auto& w = cutaway::wish; w.ground = dark != nullptr; if (!dark) return; memcpy(w.under, dark, sizeof w.under); w.groundAt[0] = x; w.groundAt[1] = y; w.groundCell = cell; w.groundHigh = high; }
// Where the rests with backs[n] & 2 begin to stand higher (a place in the world): behind it, seen from the camera, by `steep` a unit and at most `high`; before it they are as flat as the others
static void Lean(float x, float y, float steep = 1.5f, float high = 200, const float* to = nullptr) {   /* to: level, one long: the side that is cut; without: towards the camera */ auto& w = cutaway::wish; w.rises = true; w.riseAt[0] = x; w.riseAt[1] = y; w.riseSteep = steep; w.riseHigh = high; w.riseTo[0] = to ? to[0] : 0; w.riseTo[1] = to ? to[1] : 0; }
// Walls that stay (objplan::WallStays, eight numbers each, of the world): of what has backs[n] & 4 besides, what lies in one of them stands higher too. n 0: there are none, and nothing is asked
static void Walls(const float* slabs, int n) { auto& w = cutaway::wish; w.wallN = n < 0 ? 0 : n > 8 ? 8 : n; memcpy(w.wall, slabs, 32 * w.wallN); }
// The walls judged one by one, as wallrows::Heights::Pack makes them from the same feet and the same zero, before the first draw of the frame. n 0: none
static void Rows(const UINT (*rows)[4], int n) { auto& w = cutaway::wish; n = n < 0 ? 0 : n > 800 ? 800 : n; if (!n && !w.lineN) return; memcpy(w.line, rows, 16 * (size_t)n); w.lineN = n; ++w.lineTurn; }
// The lines on the ground up to which what has crops[n] is drawn, how much lower they lie just now, and the ones they glide from, of which there is `was` left (objplan::Crop). None: nothing is drawn so
static void Crop(const std::vector<housecut::Side>* sides, const std::vector<housecut::Side>* old, float sink, float was) { auto& w = cutaway::wish; const std::vector<housecut::Side>* const of[2] = { sides, old }; for (int k = 0; k < 2; ++k) { w.sideN[k] = of[k] ? (int)(std::min)(of[k]->size(), (size_t)64) : 0; if (w.sideN[k]) std::copy(of[k]->begin(), of[k]->begin() + w.sideN[k], w.side[k]); } w.cropSink = sink; w.cropWas = was; }
// Outdoors with "classic objstrict 1" and "classic objonly 1": what has no number, or none that is known yet, stays whatever the map of heights says (cutaway.inl gives no map then), and of what goes only the camera's side of the player's upright
// plane is cut (cutaway.inl puts up one endless wall that stays, from there on back). behind: by number, `count` of them: some of it lies on the far side: only that is asked by the pixel
static void Only(bool v, const unsigned char* behind, UINT count) { if (v != only) { only = v; fresh = true; } if (!v) return; count = (std::min)(count, (UINT)kMax); if (memcmp(reach, behind, count)) { memcpy(reach, behind, count); fresh = true; } }
static void Set(bool v) { on = v; fresh = true; }

// ---- numbers of our own, to try this part alone ----
// Known by its index buffer (or transforms) alone, so that every pass gives a mesh the same numbers, by packet or by call (its copies share them): one mesh in four is one object, in the others every 200 triangles are another
enum { kTest = 4000 }; struct TestMesh { std::vector<CutObjRun> run; }; 
static std::unordered_map<UINT64, UINT> testIds; static std::vector<TestMesh> testMeshes;
static unsigned TestValue(const F4GeoDraw*, const void* key, unsigned long long byte, const float*)
{
    const UINT64 k = (UINT64)key ^ byte << 40 ^ byte >> 24; auto it = testIds.find(k); if (it == testIds.end()) { it = testIds.emplace(k, (UINT)testMeshes.size()).first; testMeshes.emplace_back(); } return it->second % 4 ? 0x80000000u | it->second : 1 + it->second * 7 % kTest;
}
static unsigned TestRuns(unsigned value, const CutObjRun** runs) { TestMesh& m = testMeshes[value & 0x7fffffff]; if (m.run.empty()) for (UINT i = 0; i < 500; ++i) m.run.push_back({ (i + 1) * 200, 1 + ((value & 0xffff) * 31 + i * 7) % kTest }); *runs = m.run.data(); return (UINT)m.run.size(); }
static void Test(int n)
{
    whole = n < 0; if (whole) { n = 0; if (GetEnvironmentVariableA("F4RHI_COUNTER", nullptr, 0)) SetEnvironmentVariableA("F4RHI_COUNTER", "NOTHING CUT"); }
    static ValueOf wasValue = nullptr; static RunsOf wasRuns = nullptr; if (n && !test) { wasValue = valueOf; wasRuns = runsOf; Use(TestValue, TestRuns); } if (!n && test) { Use(wasValue, wasRuns); static const unsigned char none[kMax] = {}; States(none, nullptr, nullptr, kMax); } test = n; fresh = true;
    if (n && GetEnvironmentVariableA("F4RHI_COUNTER", nullptr, 0)) { static const char* const names[] = { "TEST NUMBERS, A FIFTH FADES", "TEST NUMBERS, A FIFTH GONE", "TEST NUMBERS, A FIFTH HALF GONE", "TEST NUMBERS, A FIFTH CUT LOW", "TEST NUMBERS, ALL STAY" }; SetEnvironmentVariableA("F4RHI_COUNTER", names[(n < 5 ? n : 5) - 1]); }
}
static void TestGround(int n)   // "classic cutground 1": as if a house of 900 x 700 units had stood beside the player, to the east; 0: none
{
    static unsigned char m[4096]; if (n <= 0) { Ground(nullptr); return; } const float* f = cutaway::wish.feet; for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) m[y * 64 + x] = x >= 32 && x < 46 && y >= 26 && y < 37 ? 253 : 0; Ground(m, f[0] - 2048, f[1] - 2048);
}
static void TestStates()
{
    static unsigned char s[kTest + 1]; static float low[kTest + 1]; const double t = NowMs() / 1000; for (UINT i = 1; i <= kTest; ++i) { const UINT kind = (i * 2654435761u) >> 16; if (kind % 5 || test == 5) { s[i] = 0; continue; } double f = 1; if (test == 1) { f = fmod(t * 0.25 + (kind % 64) / 64.0, 1.0); f = f < 0.25 ? f * 4 : f < 0.5 ? 1 : f < 0.75 ? (0.75 - f) * 4 : 0; } else if (test == 3) f = 0.5; s[i] = (unsigned char)(f * 255 + 0.5); }
    if (test == 4) for (float& l : low) l = cutaway::wish.feet[2] + 100; States(s, test == 4 ? low : nullptr, nullptr, kTest + 1);
}

static double Clock() { const UINT64 t = Ticks(); for (int i = 0; i < 1000; ++i) Ticks(); return (Ticks() - t) / 1001.0; }   // what reading the clock takes, in its own steps: every timed question holds one reading
static void Frame(bool cutting)   // every frame, main thread, from cutaway::Frame
{
    static bool can = false; const bool use = cutting && (rooms || (on && (test || !cutaway::Indoors()))); if (use && !can) { can = N11_Objects() != 0; if (can) N11_SetObjects(Of); static bool said = false; if (!said) { said = true; Log("cut by objects: %s", can ? "ready" : "this shader package knows no objects: as \"classic cut 4\""); } }
    cutaway::wish.objects = use && can; N11_ObjectsOn(use && can); if (!use || !can) return; if (test) TestStates(); const UINT64 began = Ticks(); timing = !(stat.frames & 15); if (timing) { ++stat.timed; askedAll.frames += g_cutTimed; seen[0].clear(); seen[1].clear(); }
    if (stumps && zero != cutaway::wish.zero) fresh = true;
    if (fresh) {
        fresh = false; zero = cutaway::wish.zero; bool changed = false;
        for (UINT i = 1; i < used; ++i) { const UINT line = crop[i] ? kCrop : 0u; if (!allKnown && !known[i]) { const UINT v = only ? kKnown | line : line; if (state[i] != v) { state[i] = v; changed = true; } continue; } UINT v = kKnown | line | share[i] | ((backs[i] & 1) ? kBacks : 0u) | (!allKnown && known[i] == 2 ? kMapToo : 0u); const UINT rises = ((backs[i] & 2) ? kLean : 0u) | ((backs[i] & 6) == 6 ? kWalls : 0u); if (backs[i] & 8) v |= kStump | kLine | (UINT)head[i] << 16 | rises; else if (stumps && stump[i] > -1e29f) { const float h = floorf(stump[i] - zero) + 32768; v |= kStump | (UINT)(h < 0 ? 0 : h > 65535 ? 65535 : h) << 16 | rises; } if (only && share[i] && reach[i]) v |= kStump | kLean | kWalls;   /* (no rest of its own: the upper bits are 0, 32,768 under the zero) */ if (state[i] != v) { state[i] = v; changed = true; } } if (changed) ++version;
    }
    stat.ticks += Ticks() - began; if (++stat.frames >= 600) { LARGE_INTEGER hz; QueryPerformanceFrequency(&hz); const double f = stat.frames, ms = 1000.0 / hz.QuadPart; auto& d = stat.draws; unsigned bones[8]; N11_ObjBones(bones); Log("cut by objects: a frame: packets: %.0f without an object, %.0f of one, %.0f merged and whole, %.0f in pieces; calls: %.0f, %.0f, %.0f, %.0f; %.0f pieces, %.0f triangles not drawn; %.1f meshes looked through anew; the game's thread: %.4f ms for the shares, %.4f ms for the answers; of %.0f merged meshes in both passes %.1f have other numbers in one than in the other; shapes with bone numbers, asked and going: packets %.1f %.1f with bones, %.1f %.1f without, calls %.1f %.1f, %.1f %.1f", d[0][0] / f, d[0][1] / f, d[0][2] / f, d[0][3] / f, d[1][0] / f, d[1][1] / f, d[1][2] / f, d[1][3] / f, stat.pieces / f, stat.left / f, stat.meshes / f, stat.ticks * ms / f, stat.timed ? (std::max)(0.0, stat.asked - stat.questions * Clock()) * ms / stat.timed : 0.0, stat.timed ? (double)stat.both / stat.timed : 0.0, stat.timed ? (double)stat.differ / stat.timed : 0.0, bones[2] / f, bones[3] / f, bones[0] / f, bones[1] / f, bones[6] / f, bones[7] / f, bones[4] / f, bones[5] / f); stat = {}; }
}
}   // namespace objcut
