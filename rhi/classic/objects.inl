// "classic cut 5": what is cut open goes by placed objects (docs\classic\DESIGN.md, section 3). This joins the three parts; part of f4rhi.cpp, after everything of the classic mode.
//   cutobj.inl        which object every drawn triangle belongs to, whose it is by the game's files, and what every cell holds
//   objplan.h         what touches and holds what, and which objects go so that he is seen (two threads of its own)
//   objects_gpu.inl   the share of every object that is gone, down to the pixels
// The game's thread hands in where everybody stands ten times a second and moves what is shown towards what is wanted every frame; it waits for nothing.
// Inside the game's own interiors nothing of the plan runs: they open by the map of heights, whatever way is chosen, and single things go as roomthings.inl says. For the terrain, and for what has no object or is not judged yet, the map of heights answers as it does there.
// "classic objgone N": what is gone now, and why, as f4rhi_gone_N.txt. "classic objcheck N": whether the picture shows what the plan says (objcheck.inl), in the log.
#include "roomthings.inl"
extern "C++" {
namespace byobjects {
using world::N;
static objplan::Cutter* cutter = nullptr; static unsigned char share[objplan::kMost], known[objplan::kMost]; static objplan::Under* under = nullptr; static bool was = false;
static bool anew = false;                                              // it was off: numbers may mean other things now
static bool pieces = false;                                             // "classic cut 6": what goes is chosen by the plan of the pieces (softcut.inl), and by objects it goes
static std::shared_ptr<const objplan::CutMap> (*goal)() = nullptr;      // that plan: world::Goal
static std::atomic<bool> ready{ false };                                // the cutter is there
static void Pieces(bool v) { pieces = v; }
static std::unordered_map<UINT, size_t> came;   // by cell: how many things of it were there at most (on the thread that hands them in)
static void CellIn(UINT id, std::vector<int>&& number, std::vector<CutObj>&& box, std::vector<CutShape>&& shape, std::vector<UINT>&& part, std::vector<UINT>&& life, const cutobj::CutLand* land)
{
    if (cutobj::forRooms) { roomthings::CellIn(id, std::move(number), std::move(box), std::move(shape), std::move(life)); return; } if (!ready) return;
    if (size_t& m = came[id]; number.size() > m + m / 8 + 4) { m = number.size(); ++world::loaded; }   // more of the world is there than was
    auto c = std::make_unique<objplan::Cutter::Cell>(); c->id = id; c->num = std::move(number); c->obj = std::move(box); static_assert(sizeof(CutShape) == sizeof(objplan::Shape), "Shape"); c->shape.resize(shape.size()); if (!shape.empty()) memcpy(c->shape.data(), shape.data(), shape.size() * sizeof(CutShape)); c->part = std::move(part); c->life = std::move(life);
    if (land) { c->hasLand = true; c->land.x = land->x; c->land.y = land->y; static_assert(sizeof c->land.h == sizeof land->h, "Land"); memcpy(c->land.h, land->h, sizeof land->h); } cutter->CellIn(std::move(c));
}
static const objplan::Answer* Cells() { return pieces && cutter && cutter->last && !cutter->last->cells.empty() ? cutter->last.get() : nullptr; }   // world::cellsNow
static objplan::Inside Room(const world::Box& b) { objplan::Inside o; memcpy(o.mid, b.at, 12); memcpy(o.half, b.half, 12); o.turn = b.turn; return o; }
static bool Only() { return objplan::strict.load() && objplan::only.load() && pieces; }   // outdoors: see objcut::Only
static bool Behind(const float* p) { if (!Only()) return false; view::Pose q{}; if (!classic::ReadPose(q)) return false; const float* f = cutaway::wish.feet; const float x = q.at.x - f[0], y = q.at.y - f[1]; return (p[0] - f[0]) * x + (p[1] - f[1]) * y <= objplan::kOnlyFrom * sqrtf(x * x + y * y); }   // behind his plane nothing is taken away
static void Ask(const view::Pose& q, float dt)
{
    static objplan::In in; const auto& w = cutaway::wish; memcpy(in.feet, w.feet, 12); in.camera[0] = q.at.x; in.camera[1] = q.at.y; in.camera[2] = q.at.z; in.look[0] = q.forward.x; in.look[1] = q.forward.y; in.look[2] = q.forward.z; in.wide = tanf(q.fov * view::kRad / 2); in.tall = in.wide / (std::max)(0.5f, q.aspect); in.dt = dt; in.otherN = world::Others(in.others, 24); in.inside = world::inside_; in.roomN = 0;
    if (in.inside) { for (int i = 0; i < world::boxN && in.roomN < 8; ++i) in.room[in.roomN++] = Room(world::boxes[i]); if (!in.roomN && world::roofBox.half[0] > 0) in.room[in.roomN++] = Room(world::roofBox); }
    const auto map = world::now; in.hasFloor = map != nullptr; if (map) { enum { F = objplan::In::kFloors, kFrom = (N - F) / 2 }; in.floorX = (map->x0 + kFrom) * world::kCell; in.floorY = (map->y0 + kFrom) * world::kCell; for (int y = 0; y < F; ++y) for (int x = 0; x < F; ++x) { const int a = x + kFrom, b = y + kFrom, k = b * 2 * world::M + a * 2; const bool foot = map->walk[k] || map->walk[k + 1] || map->walk[k + world::M] || map->walk[k + world::M + 1]; in.floor[y * F + x] = foot ? map->floor[b * N + a] : objplan::kNone; } }
    in.dark = in.deep = cutobj::darkGround; in.base = cutobj::lowRest; if ((in.dark || in.base) && map) { static_assert(objplan::In::kFeet == world::M && sizeof in.foot == sizeof map->walk, "foot"); in.footX = map->x0 * world::kCell; in.footY = map->y0 * world::kCell; memcpy(in.foot, map->walk, sizeof in.foot); } else in.dark = in.deep = in.base = false;
    in.map = pieces && goal ? goal() : nullptr; cutter->Ask(in);
}
static void Gone(const objplan::Answer& a, int n)
{
    char file[64]; sprintf_s(file, "f4rhi_gone_%d.txt", n); FILE* f = nullptr; if (fopen_s(&f, file, "w") || !f) return; static const char* const why[] = { "-", "way", "over", "roof", "room", "hung" }; const auto& w = cutaway::wish; fprintf(f, "feet %.0f %.0f %.0f inside %d boxes %d\n", w.feet[0], w.feet[1], w.feet[2], world::inside_, world::boxN);
    for (size_t i = 1; i < a.want.size(); ++i) if (a.want[i] && a.Known((int)i)) { const CutObj& o = cutobj::obj[i]; fprintf(f, "%zu %s %.0f %.0f %.0f half %.0f %.0f %.0f ref %x base %x flags %d share %d %s\n", i, why[a.why[i] < 6 ? a.why[i] : 0], o.mid[0], o.mid[1], o.mid[2], o.half[0], o.half[1], o.half[2], o.ref, o.base, o.flags, share[i], cutobj::info[i].model); } fclose(f);
}
// Hanging wires. The plan does not judge them: the game knows only a ball round each. Their ends come from the plugin files (objsrc.h). A wire goes when what one of its ends is fastened to has gone, or when it
// crosses the picture before him; one whose ends are not known, when it hangs on the camera's side of him. It goes whole and fades like everything else.
struct Wire { UINT n, ref; bool ends, stale; float a[3], b[3], sag; int hold[2]; unsigned born[2]; }; static std::vector<Wire> wires;
static void WireList()   // when the numbers or the connections have changed
{
    std::unordered_map<UINT, Wire> was; for (const Wire& w : wires) was[w.n] = w; wires.clear(); cutobj::Look l;
    for (UINT i = 1; i < cutobj::numberTop && i < objplan::kMost; ++i) { if (!cutobj::never[i] || cutobj::info[i].baseType != 0x35) continue; const CutObj& o = cutobj::obj[i]; Wire w = {}; const auto h = was.find(i); if (h != was.end() && h->second.ref == o.ref) w = h->second; w.n = i; w.ref = o.ref; w.stale = true;
        if (!w.ends) if (const auto e = cutobj::wireEnd.find(o.ref); e != cutobj::wireEnd.end()) { w.ends = true; memcpy(w.a, e->second.end[0], 12); memcpy(w.b, e->second.end[1], 12); w.sag = (std::max)(0.f, w.a[2] + w.b[2] - 2 * o.mid[2]); } wires.push_back(w); }
}
static bool Crosses(const view::Pose& q, const float* feet, const Wire& w, bool gone)   // the picture before him: within a third of its width and half its height of him (a little more, once it is gone)
{
    const bool strict = objplan::strict.load() != 0; const float wide = strict ? (gone ? 0.09f : 0.06f) : gone ? 0.42f : 0.34f, tall = strict ? (gone ? 0.17f : 0.13f) : gone ? 0.6f : 0.5f, t = tanf(10 * view::kRad); const auto to = [&](const float* p, float up, float& x, float& y) { const view::V3 d = { p[0] - q.at.x, p[1] - q.at.y, p[2] + up - q.at.z }; const float z = view::Dot(d, q.forward); if (z < 60) { x = y = 9; return z; } x = view::Dot(d, q.right) / z / t; y = view::Dot(d, q.up) / z / (t * 9 / 16); return z; };
    float hx, hy; const float his = to(feet, 60, hx, hy); for (int k = 0; k <= 16; ++k) { const float s = k / 16.f, p[3] = { w.a[0] + (w.b[0] - w.a[0]) * s, w.a[1] + (w.b[1] - w.a[1]) * s, w.a[2] + (w.b[2] - w.a[2]) * s - 4 * s * (1 - s) * w.sag }; float x, y; const float z = to(p, 0, x, y); if (z > 60 && z < his - 40 && fabsf(x - hx) < wide && fabsf(y - hy) < tall) return true; } return false;
}
static void Wires(const view::Pose& q, const float* feet, const objplan::Links& l, float dt)
{
    static UINT seen = 0; if (const UINT v = cutobj::wireChange.load(); v != seen) { seen = v; WireList(); } static size_t next = 0; for (size_t k = 0; k < wires.size(); ++k) { if (++next >= wires.size()) next = 0; Wire& w = wires[next]; if (!w.stale || !w.ends) continue; w.stale = false; for (int e = 0; e < 2; ++e) { w.hold[e] = objplan::Holder(l, objplan::Of(e ? w.b : w.a)); w.born[e] = l.born[w.hold[e]]; } break; }   // (one a frame)
    const float x = q.at.x - feet[0], y = q.at.y - feet[1], r = sqrtf(x * x + y * y) + 1e-3f; const int step = (int)(255 * dt / objplan::kFade) + 1, off = (int)(255 * dt / objplan::FadeOut()) + 1; const bool strict = objplan::strict.load() != 0, with = !strict || objplan::hangGoes.load();   // strict: it goes with what holds it where that end lies before him; behind him nothing is taken away
    for (const Wire& w : wires) { const CutObj& o = cutobj::obj[w.n]; if (o.ref != w.ref) continue; unsigned char& s = share[w.n]; bool gone = false; if (w.ends) { gone = Crosses(q, feet, w, s > 127); for (int e = 0; e < 2 && !gone && with; ++e) { const int h = w.hold[e]; const float* const p = e ? w.b : w.a; gone = h && (!strict || ((p[0] - feet[0]) * x + (p[1] - feet[1]) * y) / r > objplan::kOnlyFrom) && h < l.n && l.born[h] == w.born[e] && share[h] > 127 && (e ? w.b : w.a)[2] > under->Ends(h, (e ? w.b : w.a)[0], (e ? w.b : w.a)[1]); } }
        else gone = !strict && ((o.mid[0] - feet[0]) * x + (o.mid[1] - feet[1]) * y) / r > (s > 127 ? -0.4f : -0.2f) * o.half[0] && o.mid[2] > feet[2] + 100; s = (unsigned char)(gone ? (std::min)(255, s + off) : (std::max)(0, s - step)); }
}
static void Went()   // numbers that were given back since the last frame: nothing of what they were is kept, wherever the frame keeps something by number. (The plan's threads: Links::life. Before a number is given again it rests)
{
    static UINT seen = 0; const UINT v = cutobj::freedN; if (v == seen) return; seen = v; static std::vector<unsigned short> n; n.clear(); { cutobj::Hold h; n.swap(cutobj::freed); } const auto one = [](int i) { known[i] = 0; cutter->fade.lives.Gone(i); cutter->fade.Fresh(i, share); under->lives.Gone(i); under->Fresh(i); }; if (n.size() >= objplan::kMost) for (int i = 1; i < objplan::kMost; ++i) one(i); else for (unsigned short i : n) one(i);
}
#include "objcheck.inl"
#include "objlinks.h"
static void Links(const objplan::Links& l, int n)   // "classic objdump N": what the plan knows, beside the list of the objects
{
    LinkFile f; memcpy(f.feet, cutaway::wish.feet, 12); LinksList(l, f); char file[64]; sprintf_s(file, "f4rhi_links_%d.bin", n); const bool ok = LinksWrite(file, f); Log("cut by objects: %zu things and %zu links written to %s: %s", f.thing.size(), f.edge.size(), file, ok ? "done" : "FAILED");
}
// What lies on a wall and is no thing by itself (a stain, a poster, a crack): with "classic objgone N", in the log, whether it goes with what it is on
static void Stains(const objplan::Answer& a, int n)
{
    const objplan::Links& l = *a.links; const auto& w = cutaway::wish; int all = 0, there = 0; cutobj::Look k; for (UINT i = 1; i < cutobj::numberTop && i < objplan::kMost; ++i) { const CutObj& o = cutobj::obj[i]; if (!(o.half[0] + o.half[1] + o.half[2] > 0)) continue; const char* const m = cutobj::info[i].model; const bool ball = objplan::Linker::Round(o), named = o.ref == 0x1e5a3d;
        if (!named && !(ball && cutobj::info[i].baseType != 0x35) && !cutobj::Has(m, "decal") && !cutobj::Has(m, "stain")) continue; const float x = o.mid[0] - w.feet[0], y = o.mid[1] - w.feet[1]; if (!named && x * x + y * y > 2000.f * 2000.f) continue; ++all; const bool is = l.Is((int)i, cutobj::lifeOf); int by = 0, gone = 0; if (is) for (int e = l.by1[i]; e < l.by1[i + 1]; ++e) { ++by; gone += share[l.bys[e]] > 127; } const bool lost = share[i] <= 127 && by && gone == by; there += lost; if (!named && !lost && all > 40) continue;
        Log("stain %d: ref %x, number %u, %s, type %02x, at %.0f %.0f %.0f, half %.0f %.0f %.0f%s, %s; the plan %s; held by %d, of them gone %d; it is %s%s", n, o.ref, i, m[0] ? m : "no model", cutobj::info[i].baseType, o.mid[0], o.mid[1], o.mid[2], o.half[0], o.half[1], o.half[2], ball ? " (a ball only)" : "", o.flags & kCutMerged ? "merged" : "single", !is ? "does not know it" : l.is[i] & objplan::Links::kStill ? "never takes it" : a.want[i] ? "takes it" : "leaves it", by, gone, share[i] > 127 ? "gone" : "there", lost ? ": IN THE AIR" : ""); }
    Log("stains %d: %d within 2000, %d there though all that held them has gone", n, all, there);
}
#include "cutlog.inl"
static bool TakenAway(const float* p, const float* way)   // a ray of the game met something at p: is it one of those that are cut away as a whole or down to a height (main thread; for hexmove.inl)
{
    if (roomthings::was) return roomthings::TakenAway(p); if (!was || !cutter || !cutter->last || !cutter->last->links || Behind(p)) return false; const objplan::Links& l = *cutter->last->links; const auto off = [&](int i) { if (!known[i] || share[i] <= 127) return false; const float to = under->Ends(i, p[0], p[1]); return !(to > objplan::kBare && p[2] <= to + 1); }; return objplan::WhoseAt(l, objplan::Of(p), objplan::Of(way), off) > 0;
}
// The same place, when the map of heights says it is taken away: does a thing that was left to the map stand there all the same, because it stays under the ground line? (hexmove.inl, CutAway: the map knows nothing of the line)
static bool UnderLine(const float* p, const float* way)
{
    if (roomthings::was || !was || !under || !under->crop.n || !cutter || !cutter->last || !cutter->last->links) return false; const objplan::Links& l = *cutter->last->links; const objplan::Crop& c = under->crop; if (p[2] > c.Ends(p[0], p[1]) + 1) return false;
    return objplan::WhoseAt(l, objplan::Of(p), objplan::Of(way), [&](int i) { return !c.Is(i); }) < 0;
}
// Does what somebody stands on still stand in the picture, at their feet p: -1 yes, 1 it is taken away, 0 nothing known there (the landscape, or no plan). map: what the map of heights says there, for what is left to it (main thread; persons.inl)
static int Stands(const float* p, bool map)
{
    if (roomthings::was || !was || !cutter || !cutter->last || !cutter->last->links) return 0; if (Behind(p)) return -1; const auto off = [&](int i) { if (!known[i]) return map; if (share[i] <= 127) return false; const float to = under->Ends(i, p[0], p[1]); return !(to > objplan::kBare && p[2] <= to + 1); };
    return objplan::WhoseAt(*cutter->last->links, { p[0], p[1], p[2] }, { 0, 0, -1 }, off);
}
static bool Within() { return was && cutter && cutter->last && cutter->last->within; }   // cut 6 is on and he is in a house by its walls: also where the game says it is outside (main thread)
static bool LogConsole(const char* c) { int v; if (sscanf_s(c, "objunder %d", &v) == 1) { cutaway::wish.belly = v != 0; Log("console: classic objunder %d: undersides of what is cut outdoors are %s", v, v ? "drawn, black" : "not drawn: the ground is"); return true; } return cutlog::Console(c) || roomthings::Console(c); }
static bool LogStopped() { return cutlog::stopped; }
static bool LogHolds() { return cutlog::Holds(); }
static bool inRooms = false; static void Plan();
static void Joined()   // who hands in what, and who asks for whose number: once
{
    static bool done = false; if (done) return; done = true; cutobj::cellIn = CellIn; cutobj::cellOut = [](UINT id) { roomthings::CellOut(id); if (ready) { came.erase(id); cutter->CellOut(id); } }; cutobj::changed = [] { objcut::Stale(); }; objcut::Use([](const F4GeoDraw* p, const void* key, unsigned long long, const float*) { return p ? CutObj_Draw(p) : CutObj_Direct(key); }, CutObj_Runs);
}
static void Frame() { const bool in = classic::On() && cutobj::state == 1 && cutaway::Indoors(); if (in && roomthings::on) Joined(); inRooms = roomthings::Frame(in); Plan(); if (cutlog::file || cutlog::wantsAt) cutlog::Frame(cutter ? cutter->last.get() : nullptr, was); }   // every frame, main thread, before cutaway::Frame
static void Plan()
{
    const bool inside = cutaway::Indoors(), on = objcut::on && classic::On() && cutobj::state == 1 && !inside; if (on != was) { was = on; if (objcut::on) Log("cut by objects: %s", on ? "on" : inside ? "off: an interior of the game's, which opens in its own way by the map of heights" : "off"); if (!on) { anew = true; static const unsigned char none[2] = {}; objcut::States(none, nullptr, nullptr, 1, none); objcut::Ground(nullptr); } } cutobj::wanted = on || inRooms || (cutlog::mode > 1 && cutobj::state == 1 && !inside); if (!on) { cutaway::wish.only = false; objcut::Only(false, nullptr, 0); return; }   /* the rule is one for outdoors: left on, it kept everything without a number in every interior that he entered from outside */
    if (!cutter) { goal = world::Goal; objplan::choice = objplan::ChooseByMap; objplan::chosen = objplan::CellsByMap; world::cellsNow = Cells; cutter = new objplan::Cutter; under = new objplan::Under; ready = true; Joined(); }
    static double last = 0, asked = 0, spent = 0, most = 0; static UINT frames = 0; const double t = NowMs(); const float dt = (float)(std::min)(0.1, (t - last) / 1000); last = t;
    static float at[3] = {}; static view::Pose seen; view::Pose q{}; const auto& w = cutaway::wish; const bool there = w.on && !w.indoors && classic::ReadPose(q); if (there && (t - asked > objplan::kAskMs || fabsf(w.feet[0] - at[0]) + fabsf(w.feet[1] - at[1]) + fabsf(w.feet[2] - at[2]) > objplan::kAskWay)) { Ask(q, (float)(std::min)(0.5, (t - asked) / 1000)); asked = t; memcpy(at, w.feet, 12); }
    Went(); static const objplan::InForce force = world::SoftReady; if (there) { const float lens[3] = { q.at.x, q.at.y, q.at.z }; under->walls.Now(w.feet, lens); if (objplan::groundLine || !under->crop.all.empty()) under->crop.Now(w.feet, lens); }   /* the valley before him goes with him and with the view, not with the plans */
    const objplan::Answer* const a = cutter->Show(dt, share, under, cutobj::lifeOf, force); static const objplan::Links* links = nullptr; static UINT count = 1, nevers = 0; static bool shown = false; const bool use = there && a;
    static std::vector<unsigned char> byMap; if (const UINT v = cutobj::neverChange; anew || use != shown || (use && (a->links.get() != links || v != nevers || a->byMap != byMap))) { const bool list = anew || use != shown || !use || a->links.get() != links || v != nevers; anew = false; if (use) byMap = a->byMap; shown = use; nevers = v; links = use ? a->links.get() : nullptr; memset(known, 0, sizeof known); count = 1; if (use) for (int i = 1; i < links->n; ++i) if (links->Is(i, cutobj::lifeOf)) { known[i] = !(i < (int)byMap.size() && byMap[i]) || Only(); count = i + 1; } if (use) for (UINT i = 1; i < cutobj::numberTop && i < objplan::kMost; ++i) if (cutobj::never[i] && !links->Is(i, cutobj::lifeOf)) { known[i] = 1; if (cutobj::info[i].baseType != 0x35) share[i] = 0; count = (std::max)(count, i + 1); } if (use && list) WireList(); }
    if (use) { for (int i : cutter->hand.freed) if (i < (int)byMap.size() && byMap[i] && known[i] && !cutobj::never[i] && !Only()) known[i] = 0; for (const auto& o : cutter->hand.all) known[o.i] = 1; }   // (what an object took away and the map is to keep away: asked as an object until the map can)
    if (use) Wires(q, w.feet, *links, dt);
    if (use) { float x = under->leanX, y = under->leanY; if (under->leanSteep > 2) { x = w.feet[0] + under->leanTo[0] * objplan::kThroughAt; y = w.feet[1] + under->leanTo[1] * objplan::kThroughAt; } objcut::Lean(x, y, under->leanSteep, under->leanHigh, under->leanTo); objcut::Walls(&under->wall[0].to[0], under->wallN); static_assert(sizeof(objplan::WallStays) == 32, "Walls"); }   /* his plane goes with him in every frame, not with the plans */ { static UINT rows[wallrows::kRows][4]; static_assert(wallrows::kRows == 800 && sizeof(UINT) == sizeof(uint32_t), "f4cut_line"); objcut::Rows(rows, use ? under->Rows(reinterpret_cast<uint32_t (*)[4]>(rows), w.feet, w.zero) : 0); } const bool line = use && !under->crop.all.empty(); objcut::States(share, use ? under->stump : nullptr, use ? under->backs : nullptr, count, known, use ? under->heads : nullptr, line ? &under->crop.is : nullptr); objcut::Crop(line ? &under->crop.sides : nullptr, line ? &under->crop.old : nullptr, line ? under->crop.sink : 0, line ? 1 - under->crop.glide : 0); static_assert(objplan::Under::S == 64, "Ground"); if (use && under->any) objcut::Ground(under->dark, under->x, under->y, 32, under->high); else objcut::Ground(nullptr); cutaway::wish.pale = cutobj::paleGround;
    {   // which of what goes reaches behind him, seen from the camera
        const bool hard = Only(); static unsigned char behind[objplan::kMost]; if (hard && use) { float x = q.at.x - w.feet[0], y = q.at.y - w.feet[1]; const float r = sqrtf(x * x + y * y) + 1e-3f; x /= r; y /= r; const objplan::V3 to = { x, y, 0 }; for (UINT i = 1; i < count; ++i) { if (!share[i]) { behind[i] = 0; continue; } const CutObj& o = cutobj::obj[i]; behind[i] = (o.mid[0] - w.feet[0]) * x + (o.mid[1] - w.feet[1]) * y - objplan::Reach(o, to) < objplan::kOnlyFrom + 2; } }
        cutaway::wish.only = hard; objcut::Only(hard, behind, use ? count : 0); static int was_ = -1; if (was_ != (int)hard) { was_ = hard; Log("cut by objects: outdoors %s", hard ? "nothing is cut but what stands between the camera and the player and hides them, and of that nothing behind them" : "the map of heights cuts too, and whole things go with what is behind the player"); }
    }
    CheckFrame(use ? a : nullptr);
    if (cutobj::goneList >= 0 && a) { Gone(*a, cutobj::goneList); Stains(*a, cutobj::goneList); cutobj::goneList = -1; }
    if (cutobj::linkList >= 0) { if (use) Links(*links, cutobj::linkList); else Log("cut by objects: no links to write: nothing is judged now"); cutobj::linkList = -1; }
    const double ms = NowMs() - t; spent += ms; most = (std::max)(most, ms); if (++frames >= 600) { int n[6] = {}, live = 0; if (use) { live = (int)links->live.size(); for (int i : links->live) if (i < (int)a->want.size() && a->want[i]) ++n[a->why[i] < 6 ? a->why[i] : 0]; }
        Log("cut by objects: %d things judged, gone: %d in the way, %d over those, %d roofs, %d before the room, %d that nothing holds; connections made in %.1f ms, the plan in %.2f ms, on threads of their own; %.1f MB; the game's thread %.4f ms a frame, at most %.2f; the ground worked out again for %d, only guessed for %d; loose things %zu, nothing known under %d of them", live, n[1], n[2], n[3], n[4], n[5], cutter->linkMs.load(), cutter->planMs.load(), cutter->bytes.load() / 1048576.0, spent / frames, most, cutter->late.load(), cutter->guessed.load(), use ? links->riders.size() : 0, use ? a->floating : 0); if (use) Log("cut by objects: wall by wall: %d things (%d of them only opened before him), %d walls, %d whole; %d rows of the block, no room for %d things; %.2f ms of the plan; %d walls known of %zu models, %.1f ms in all", a->walls_.parts, a->walls_.valleys, a->walls_.lines, a->walls_.whole, w.lineN, under->walls.left, a->wallMs, a->wallsKnown, a->wallModels, a->wallMade); spent = most = 0; frames = 0; }
}
}   // namespace byobjects
}
