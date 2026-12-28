// Single things that go in a true interior although the map of heights leaves them (inthings.h; docs\classic\DESIGN.md, section 3): what stands before him on his own level and hides more than half of him, and
// what hangs from a ceiling or a wall that is cut away. Part of f4rhi.cpp, between cutobj.inl, world.inl and objects.inl. The heights themselves (world.inl, inside.inl) are not touched, and where no such thing
// is nothing here changes the picture: a number that does not go is not known to the shaders, as before (objcut::States).
//
// cutobj.inl hands in the things of the interior when they have been read (CellIn, on its own thread). A few quiet threads work out what touches what, when things have come or gone; that takes from a tenth of a second
// to one or two, and until then nothing goes. When he has left, or many more things have come, what they are at is dropped. Another says eight times a second what goes. The game's thread hands in the heights as the shaders have them, and moves what is shown towards what is wanted.
// Only the picture: the game keeps the thing, its light and its shadow, as with everything else that is cut. The arrow goes through (TakenAway, for hexmove.inl).
// Test words: "classic cutthings 0|1": off, on; "classic cutthings N" from 2 on: what is gone now, and why, as f4rhi_things_N.txt.
extern "C++" {
#include "inthings.h"
namespace roomthings {
static int on = 1, listAt = -1; static std::atomic<bool> sides{ true };   // sides: what is not drawn from here holds nothing, nor does a ceiling that is cut away though a strip of it is left (test word "classic cutsides 0|1")

static const float kFade = 0.25f;
struct Given { enum { kIn, kOut, kForget } what; UINT id; std::vector<int> number; std::vector<CutObj> box; std::vector<CutShape> shape; std::vector<UINT> life; };
struct Answer { std::vector<int> number; std::vector<UINT> life; std::vector<float> end; std::vector<unsigned char> why; std::vector<CutObj> box; std::vector<const CutForm*> form; float hidden = 0, was = 0; int things = 0; };   // only what is gone; box and form: as it stands, for the arrow
struct Ask { UINT heights[world::M * world::M / 2], floors[world::N * world::N / 2]; float zero = 0; int x0 = 0, y0 = 0; inthings::See see; std::vector<hexes::V3> ground; UINT64 key = 0; };   // ground: three corners a triangle, of the whole interior: only when it is another one (key)
struct Room { std::unique_ptr<inthings::Web> web; std::vector<unsigned char> carries; std::vector<inthings::Thing> thing = std::vector<inthings::Thing>(1); std::vector<int> number = std::vector<int>(1); std::vector<UINT> life = std::vector<UINT>(1); double ms = 0; int turn = 0; };   // everything there is, and what of it touches what
static struct { std::mutex m; std::condition_variable wake; std::vector<Given> in; bool ask = false; int turn = 0; std::atomic<bool> busy{ false }; Ask q; std::shared_ptr<const Answer> answer; float lookMs = 0; } job;   // in: what came, what went and that he has left, in that order; turn: how often he has left
static struct { std::mutex m; std::condition_variable wake; std::unique_ptr<Room> todo, done; std::vector<hexes::V3> ground; bool busy = false; int things = 0; std::atomic<bool> stop{ false }; } make;   // things: so many are being worked at; stop: they are not wanted any more
static void CellIn(UINT id, std::vector<int>&& number, std::vector<CutObj>&& box, std::vector<CutShape>&& shape, std::vector<UINT>&& life) { { std::lock_guard<std::mutex> l(job.m); job.in.push_back({ Given::kIn, id, std::move(number), std::move(box), std::move(shape), std::move(life) }); } job.wake.notify_one(); }
static void CellOut(UINT id) { { std::lock_guard<std::mutex> l(job.m); job.in.push_back({ Given::kOut, id }); } job.wake.notify_one(); }

static void Corner(const CutObj& o, const float* p, float* to) { for (int k = 0; k < 3; ++k) to[k] = o.mid[k] + o.axis[0][k] * o.half[0] * p[0] + o.axis[1][k] * o.half[1] * p[1] + o.axis[2][k] * o.half[2] * p[2]; }
template <class P> static void Lay(const inthings::Thing& e, const P& put)   // a thing's triangles
{
    const float (*x_)[3] = e.box.axis; const bool turned = x_[0][0] * (x_[1][1] * x_[2][2] - x_[1][2] * x_[2][1]) - x_[0][1] * (x_[1][0] * x_[2][2] - x_[1][2] * x_[2][0]) + x_[0][2] * (x_[1][0] * x_[2][1] - x_[1][1] * x_[2][0]) < 0;   // left-handed axes: what turned left turns right
    float v[8][3]; if (e.form) { for (size_t n = 0; n < e.form->tri.size(); ++n) { const CutForm::Tri& r = e.form->tri[n]; for (int k = 0; k < 3; ++k) { const float p[3] = { (float)r.p[k][0] / CutForm::kOne, (float)r.p[k][1] / CutForm::kOne, (float)r.p[k][2] / CutForm::kOne }; Corner(e.box, p, v[k]); } put(v[0], v[turned ? 2 : 1], v[turned ? 1 : 2], e.form->Soft((int)n)); } return; }
    for (int z = 0; z < 8; ++z) for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) if (e.cells[z] >> (y * 8 + x) & 1) { for (int k = 0; k < 8; ++k) { const float p[3] = { (x + (k & 1)) / 4.f - 1, (y + (k >> 1 & 1)) / 4.f - 1, (z + (k >> 2)) / 4.f - 1 }; Corner(e.box, p, v[k]); } put(v[0], v[3], v[5], true); put(v[7], v[4], v[2], true); }   // no triangles known: its cells, crosswise
}
static void Make()   // the thread that works out what touches what, with some help
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); inthings::Web::calm = [] { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST); }; const int threads = (std::max)(1, (std::min)(4, (int)std::thread::hardware_concurrency() / 2));
    for (;;) {
        std::unique_ptr<Room> r; std::vector<hexes::V3> ground; { std::unique_lock<std::mutex> l(make.m); make.wake.wait(l, [] { return make.todo != nullptr; }); r = std::move(make.todo); ground = make.ground; } const double t = NowMs(); r->web = std::make_unique<inthings::Web>(); auto& w = *r->web;
        const bool whole = w.Make((int)r->thing.size() - 1, threads, [&](int i, const auto& put) { if (i) { Lay(r->thing[i], put); return; }
            for (size_t i_ = 0; i_ + 2 < ground.size(); i_ += 3) for (float d : { 8.f, 0.f, -8.f, -16.f, -24.f }) { float v[3][3]; for (int k = 0; k < 3; ++k) { v[k][0] = ground[i_ + k].x; v[k][1] = ground[i_ + k].y; v[k][2] = ground[i_ + k].z + d; } put(v[0], v[1], v[2], false); } }, &make.stop);   // 0: the ground somebody can walk on; the game's mesh lies up to so far off the floor itself
        if (!whole) { Log("classic: inside: %d things: dropped after %.0f ms, others are wanted", w.n ? w.n : (int)r->thing.size() - 1, NowMs() - t); { std::lock_guard<std::mutex> l(make.m); make.busy = false; } job.wake.notify_one(); continue; } w.Carries(r->carries); r->ms = NowMs() - t;
        Log("classic: inside: %d things, %zu places on the grid, %zu touches, worked out in %.0f ms on %d threads of their own", w.n, w.places, w.touch.size(), r->ms, threads); { std::lock_guard<std::mutex> l(make.m); make.done = std::move(r); make.busy = false; } job.wake.notify_one();
    }
}
static void Work()   // the thread that says what goes
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); std::unordered_map<UINT, Given> cells; static Ask q; UINT64 groundOf = 0; bool stale = false, moved = false; double since = 0, made = -1e9; auto room = std::make_unique<Room>(); std::unordered_map<int, int> at; inthings::Judge judge; judge.Start(0);
    for (;;) {
        bool look = false; int turn; std::vector<Given> in; { std::unique_lock<std::mutex> l(job.m); job.wake.wait_for(l, std::chrono::milliseconds(500), [] { return job.ask || !job.in.empty(); }); turn = job.turn; in.swap(job.in); if (job.ask) { job.ask = false; look = true; std::swap(q, job.q); } }
        bool left = false; for (Given& g_ : in) {
            if (g_.what == Given::kOut) { if (cells.erase(g_.id)) { stale = left = true; since = NowMs(); } continue; } if (g_.what == Given::kForget) { left = true; cells.clear(); at.clear(); room = std::make_unique<Room>(); judge.Start(0); stale = moved = false; made = -1e9; continue; }
            // the same things again, some of them somewhere else (a door, a tin that was kicked): where they are counts at once, what they touch when there is time for it
            const auto e = cells.find(g_.id); const bool same = e != cells.end() && e->second.number == g_.number && e->second.life == g_.life; if (same) { moved = true; for (size_t i = 0; i < g_.number.size(); ++i) if (const auto k = at.find(g_.number[i]); k != at.end() && room->life[k->second] == g_.life[i]) { inthings::Thing& o = room->thing[k->second]; o.box = g_.box[i]; o.form = g_.shape[i].form; memcpy(o.cells, g_.shape[i].bit, sizeof o.cells); } } else { stale = true; since = NowMs(); } cells[g_.id] = std::move(g_); }
        if (!in.empty()) { size_t n = 0; for (const auto& c : cells) n += c.second.number.size(); std::lock_guard<std::mutex> l(make.m); if (make.busy && (left || (stale && n > (size_t)make.things * 5 / 4 + 50))) make.stop = true; }   // what is being worked out is of no use any more
        if (look && q.key != groundOf && !q.ground.empty()) { groundOf = q.key; stale = true; since = NowMs() - 100; std::lock_guard<std::mutex> l(make.m); make.ground.swap(q.ground); }
        { std::unique_ptr<Room> got; { std::lock_guard<std::mutex> l(make.m); got = std::move(make.done); if (!make.busy && groundOf && !cells.empty() && ((stale && NowMs() - since > 200) || (moved && NowMs() - made > 10000))) {
                stale = moved = false; made = NowMs(); make.busy = true; auto r = std::make_unique<Room>(); r->turn = turn; for (const auto& c : cells) for (size_t i = 0; i < c.second.number.size() && r->thing.size() < 65000; ++i) { const CutObj& o = c.second.box[i]; if (o.flags & kCutNever && !(o.flags & kCutRides)) continue; inthings::Thing e; e.box = o; e.form = c.second.shape[i].form; memcpy(e.cells, c.second.shape[i].bit, sizeof e.cells); e.is = (unsigned char)((o.flags & (kCutBuilding | kCutRock) && !(o.flags & kCutMoves) ? inthings::kWall : 0) | (o.flags & kCutRides ? inthings::kStays : 0)); r->thing.push_back(e); r->number.push_back(c.second.number[i]); r->life.push_back(c.second.life[i]); } make.things = (int)r->thing.size() - 1; make.stop = false; make.todo = std::move(r); make.wake.notify_one(); } }
            if (got && got->turn == turn) {   // what was gone stays gone, by number
                inthings::Judge next; next.Start(got->web->n); next.since = judge.since; for (int i = 1; i <= got->web->n; ++i) { const auto e = at.find(got->number[i]); if (e == at.end() || room->life[e->second] != got->life[i]) continue; const int k = e->second; got->thing[i].box = room->thing[k].box; next.end[i] = judge.end[k]; next.why[i] = judge.why[k]; next.need[i] = judge.need[k]; next.air[i] = judge.air[k]; next.way[i] = judge.way[k]; next.hung[i] = judge.hung[k]; }
                judge = std::move(next); room = std::move(got); at.clear(); for (int i = 1; i < (int)room->number.size(); ++i) at[room->number[i]] = i; } }
        if (!look) continue; const double t = NowMs(); auto a = std::make_shared<Answer>();
        bool here = false; if (room->web) { const int x = (int)floorf(q.see.feet[0] / 32), y = (int)floorf(q.see.feet[1] / 32); for (int b = y - 5; b <= y + 5; ++b) for (int c = x - 5; c <= x + 5; ++c) { const auto e = room->web->ground.find(inthings::Web::Cell(c, b)); here = here || (e != room->web->ground.end() && e->second < q.see.feet[2] + 100); } }   // the ground is that of the place he is in (from one interior into the next everything is another within a second or two)
        if (here) {
            static float height[world::M * world::M]; for (int i = 0; i < world::M * world::M; ++i) { const UINT v = q.heights[i >> 1] >> ((i & 1) * 16) & 0xffff; height[i] = v == 65535 ? inthings::kNone : v <= 769 ? -40000.f : (float)((int)(v & ~1u) - 32768) + q.zero; }
            judge.sides = sides; const auto level = [&](int x, int y) { const int c = x - q.x0, r = y - q.y0; return c < 0 || r < 0 || c >= world::M || r >= world::M ? -40000.f : height[r * world::M + c]; };
            const auto dark = [&](int x, int y) { const int c = x - q.x0, r = y - q.y0; if (c < 0 || r < 0 || c >= world::M || r >= world::M) return false; const int k = (r >> 1) * world::N + (c >> 1); const float f = (std::min)((float)((int)(q.floors[k >> 1] >> ((k & 1) * 16) & 0xffff) - 32768) + q.zero, q.see.feet[2] + 30), rest = height[r * world::M + c] - f; return rest > 0 && rest < 72; };   // as cut.hlsli draws the backs of low walls (F4CutBack)
            judge.Look(*room->web, room->carries, [&](int i, bool) -> const inthings::Thing& { return room->thing[i]; }, level, dark, q.see); a->things = room->web->n; a->hidden = judge.hidden; a->was = judge.was;
            for (int i = 1; i <= room->web->n; ++i) if (judge.why[i]) { a->number.push_back(room->number[i]); a->life.push_back(room->life[i]); a->end.push_back(judge.end[i]); a->why.push_back(judge.why[i]); a->box.push_back(room->thing[i].box); a->form.push_back(room->thing[i].form); }
            if (const size_t n = a->number.size(); n > 40 && n * 2 > room->number.size()) { static int said = 0; if (said++ < 5) Log("classic: inside: %zu of %d things would hang in the air: not to be believed, all of them stay", n, a->things); a = std::make_shared<Answer>(); a->things = room->web->n; } }
        job.lookMs = (float)(NowMs() - t); { std::lock_guard<std::mutex> l(job.m); if (job.turn == turn) job.answer = a; } job.busy = false; }
}

static unsigned char share[65536], known[65536]; static float stump[65536]; static std::shared_ptr<const Answer> shown; static bool was = false; static std::vector<int> live;   // live: the numbers of which something is gone, or was a moment ago
static void List(int n)
{
    char file[64]; sprintf_s(file, "f4rhi_things_%d.txt", n); FILE* f = nullptr; if (fopen_s(&f, file, "w") || !f) return; const auto& w = cutaway::wish; fprintf(f, "feet %.0f %.0f %.0f, things %d, hidden %.2f, before %.2f\n", w.feet[0], w.feet[1], w.feet[2], shown ? shown->things : 0, shown ? shown->hidden : 0, shown ? shown->was : 0);
    if (shown) for (size_t i = 0; i < shown->number.size(); ++i) { const int k = shown->number[i]; const CutObj& o = shown->box[i]; fprintf(f, "%d %s %.0f %.0f %.0f half %.0f %.0f %.0f ref %x base %x share %d down to %.0f %s\n", k, shown->why[i] == 1 ? "hides" : "hangs", o.mid[0], o.mid[1], o.mid[2], o.half[0], o.half[1], o.half[2], o.ref, o.base, share[k], shown->end[i] > -1e29f ? shown->end[i] : -99999.f, cutobj::info[k].model); } fclose(f);
}
static void Off() { if (!was) return; was = false; objcut::rooms = false; memset(share, 0, sizeof share); memset(known, 0, sizeof known); shown.reset(); static const unsigned char none[2] = {}; objcut::States(none, nullptr, nullptr, 1, none); { std::lock_guard<std::mutex> l(job.m); job.in.push_back({ Given::kForget, 0 }); ++job.turn; job.answer.reset(); live.clear(); } job.wake.notify_one(); Log("classic: inside: single things: off"); }
// Every frame, main thread, before cutaway::Frame. inside: he is in a true interior and the cutaway is on. Gives whether the things of cutobj.inl are needed
static bool Frame(bool inside)
{
    if (!inside || !on) { Off(); return false; } if (!was) { was = true; objcut::rooms = true; static bool started = false; if (!started) { started = true; std::thread(Work).detach(); std::thread(Make).detach(); } Log("classic: inside: single things: on"); }
    static double last = 0, asked = 0; const double t = NowMs(); const float dt = (float)(std::min)(0.1, (t - last) / 1000); last = t; const auto& w = cutaway::wish; const auto map = world::now;
    if (w.on && w.map && w.indoors && map && t - asked > 120 && !job.busy) {
        asked = t; static float at[3] = { 1e9f, 0, 0 }; static UINT64 of = 0; Ask& q = job.q; memcpy(q.heights, w.heights, sizeof q.heights); memcpy(q.floors, w.floors, sizeof q.floors); static_assert(sizeof q.floors == sizeof w.floors, "floors"); q.zero = w.zero; q.x0 = map->x0 * 2; q.y0 = map->y0 * 2; memcpy(q.see.feet, w.feet, 12); const float yaw = classic::heading.now * view::kRad; q.see.toEye[0] = -sinf(yaw); q.see.toEye[1] = -cosf(yaw); q.see.rise = tanf(classic::down.now * view::kRad); q.see.time = t / 1000; q.see.fresh = hypotf(w.feet[0] - at[0], w.feet[1] - at[1]) > 200; memcpy(at, w.feet, 12);
        static double looked = 0; q.ground.clear(); if (t - looked > 1000) { looked = t; UINT64 k = 0; static hexes::Surface s; if (world::Copy(w.feet, 60000, s, &k, true) && k != of) { s = hexes::Surface(); const double c = NowMs(); if (world::Copy(w.feet, 60000, s, &k, false)) { of = k; for (const auto& e : s.t) for (int v : e.v) q.ground.push_back(s.v[v]); Log("classic: inside: the ground of the whole interior: %zu triangles, copied in %.2f ms", s.t.size(), NowMs() - c); } s = hexes::Surface(); } } q.key = of;
        { std::lock_guard<std::mutex> l(job.m); job.busy = true; job.ask = true; } job.wake.notify_one(); }
    { std::lock_guard<std::mutex> l(job.m); if (job.answer) shown = job.answer; }
    // What is shown: a thing that goes fades out in kFade seconds and is not drawn any more, and the other way round. Only while some of it is gone do the shaders know its number (2: the map of heights goes on answering for it as well)
    static std::vector<unsigned char> want(65536); if (shown) for (size_t i = 0; i < shown->number.size(); ++i) { const int k = shown->number[i]; if (cutobj::lifeOf[k] != shown->life[i]) continue; want[k] = 1; if (!known[k]) { known[k] = 2; live.push_back(k); } stump[k] = shown->end[i] > -1e29f ? shown->end[i] : objplan::kBare; }
    const int step = (int)(255 * dt / kFade) + 1; UINT count = 1; for (size_t i = 0; i < live.size();) { const int k = live[i]; share[k] = (unsigned char)(want[k] ? (std::min)(255, share[k] + step) : (std::max)(0, share[k] - step)); want[k] = 0; if (!share[k]) { known[k] = 0; live[i] = live.back(); live.pop_back(); continue; } count = (std::max)(count, (UINT)k + 1); ++i; }
    objcut::States(share, stump, nullptr, count, known); if (listAt >= 0) { List(listAt); listAt = -1; }
    static double said = 0; if (t - said > 10000 && shown) { said = t; int hides = 0, low = 0; for (size_t i = 0; i < shown->why.size(); ++i) { hides += shown->why[i] == 1; low += shown->end[i] > -1e29f; } Log("classic: inside: of %d things %zu are gone: %d hide him (%d of them down to a low rest), %zu hang in the air; %.0f %% of him hidden, %.0f %% without that; a look %.2f ms", shown->things, shown->number.size(), hides, low, shown->number.size() - hides, shown->hidden * 100, shown->was * 100, job.lookMs); }
    return true;
}
static bool Ready(int* n) { *n = shown ? shown->things : 0; std::lock_guard<std::mutex> l(make.m); return was && *n > 0 && !make.busy && !make.todo && !make.done; }   // what touches what is worked out for what there is (tests: "things N" in the console list)
static bool TakenAway(const float* p)   // a ray of the game met something at p (main thread): is it one of those that are not drawn there
{
    if (!was || !shown) return false; for (size_t i = 0; i < shown->number.size(); ++i) { const int n = shown->number[i]; if (share[n] <= 127 || cutobj::lifeOf[n] != shown->life[i] || p[2] < shown->end[i]) continue; const CutObj& o = shown->box[i]; float lo[3], hi[3]; bool in = true; for (int k = 0; k < 3 && in; ++k) { const float h = (std::max)(o.half[k], 0.5f), d = ((p[0] - o.mid[0]) * o.axis[k][0] + (p[1] - o.mid[1]) * o.axis[k][1] + (p[2] - o.mid[2]) * o.axis[k][2]) / h, r = 6 / h; in = fabsf(d) < 1 + r; lo[k] = (d - r) * CutForm::kOne; hi[k] = (d + r) * CutForm::kOne; } if (in && (!shown->form[i] || shown->form[i]->In(lo, hi))) return true; } return false;
}
static bool Console(const char* c) { float v = 0; if (sscanf_s(c, "cutsides %f", &v) == 1) { sides = v != 0; Log("classic: inside: what hangs on a wall that is only seen from behind, or from a ceiling that is cut away, %s", sides ? "goes" : "stays"); return true; } if (sscanf_s(c, "cutthings %f", &v) != 1) return false; if (v < 2) { on = v != 0; cutobj::rooms = on != 0; Log("classic: inside: what hides him or hangs in the air %s", on ? "goes" : "stays"); } else listAt = (int)v; return true; }
}   // namespace roomthings
}
