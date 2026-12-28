// Using things (docs\classic\DESIGN.md). Part of hexmove.inl, inside its namespace.
//
// What can be used is asked of the game: its own test for the crosshair (0x9dfec0, with the player's own direction left out of it) and
// its own text ("Safe / Search / [Novice]"). A click on such a thing sends the player there by the straightest walkable way; near
// enough to it, with nothing between, he turns to it and uses it once, by the game's own function for the player (0xead140).
// What is used from a certain place (terminals, workbenches, chairs: the furniture's own markers, kept at its base form) is used from there and
// facing as the marker says, wherever the player comes from: he runs round to that place, is set on it exactly when less than kSlide away, turns, and then uses it.
// In a fight (fightPoints set and not negative) the way there is made of hexes, as far as the points reach; using costs kUseCost.
//   console: classic use FORMID | useat x y z | usekind loot|door|person|empty [farther than] [form type] | things [N]
namespace use {
enum Kind : unsigned char { kLoot, kDoor, kPerson, kEmpty };
enum : int { kUseCost = 3, kHexesAPoint = 2 }; static const float kSlide = 72;   // units: about a metre
static int (*fightPoints)() = nullptr;        // the player's action points in his turn of a fight; -1: no fight. Set by the combat
static bool (*fightSpend)(int) = nullptr;     // takes that many; false: not enough
struct Thing { UINT handle, form; unsigned char type; Kind kind; bool person, owned, locked; V3 at, lo, hi; float turn; char name[72], lock[40]; int spots; V3 spot[4]; float face[4]; };   // spot, face: the places to use it from, and which way
// lo, hi: its box, turned by `turn` about `at`
static std::vector<Thing> things, thingsNew; static double scanMs = 0, scanWorst = 0; static UINT scanFrames = 0;
struct Text { char* data; unsigned short length, room; }; static Text text{};   // the game's string; kept, so that it is allocated once

// ---- asked of the game (main thread) ----
template <class R, class... A> static R Call(size_t rva, A... a) { return reinterpret_cast<R (*)(A...)>(Exe() + rva)(a...); }
template <class R, class... A> static R Virtual(void* o, size_t slot, A... a) { return reinterpret_cast<R (*)(void*, A...)>((*static_cast<char***>(o))[slot / 8])(o, a...); }
static bool Crosshair(char* r)   // the game's test, from any direction
{
    float &aside = At<float>(Exe(), 0x3758e38), &front = At<float>(Exe(), 0x3758e68); const float a = aside, f = front; aside = 1e9f; front = -2; const bool ok = Call<bool>(0x9dfec0, Global(0x58e2b30), static_cast<void*>(r)); aside = a; front = f; return ok;
}
static void Copy(char* to, size_t room, const char* from, size_t n) { if (n >= room) n = room - 1; memcpy(to, from, n); to[n] = 0; }
static bool AskRaw(char* r, Thing& t)
{
    __try {
        char* const base = At<char*>(r, 0xe0); if (!base || At<UINT>(r, 0x10) & 0x820 || r == Player()) return false; t.type = (unsigned char)base[0x1a]; if (t.type == 0x24 || t.type == 0x25 || !Call<bool>(0x40baa0, static_cast<void*>(r))) return false;
        void* const node = Virtual<void*>(r, 0x460); if (!node || !Crosshair(r) || Call<bool>(0x40c6d0, static_cast<void*>(r))) return false; if ((t.type == 0x2a || t.type == 0x37) && Call<bool>(0x47c800, static_cast<void*>(r), static_cast<void*>(Player()), false)) return false;
        if (text.data) text.data[0] = 0; if (!Virtual<bool>(base, 0x300, static_cast<void*>(r), static_cast<void*>(&text)) || !text.data || !text.data[0]) return false;
        const char* s = text.data; const char* e = strchr(s, '\n'); Copy(t.name, sizeof t.name, s, e ? e - s : strlen(s)); if (!t.name[0]) return false;
        t.form = At<UINT>(r, 0x14); memcpy(&t.at, &At<float>(r, 0xd0), 12); t.turn = At<float>(r, 0xc8); const bool actor = r[0x1a] == 0x41; t.person = actor && !Virtual<bool>(r, 0x600, true);
        const char* const none = *reinterpret_cast<char**>(Exe() + 0x3730148); const bool empty = none && *none && e && strstr(e, none); t.kind = t.person ? kPerson : t.type == 0x20 ? kDoor : empty ? kEmpty : kLoot;
        t.owned = Call<bool>(0x47f0b0, static_cast<void*>(r)) && !Call<bool>(0x47f770, static_cast<void*>(r), static_cast<void*>(Player()), true, false) && Call<bool>(0x410140, static_cast<void*>(r));
        char* const lock = Call<char*>(0x47fee0, static_cast<void*>(r)); t.locked = lock && (lock[0x10] & 1); t.lock[0] = 0; if (t.locked) if (const char* b = strrchr(s, '[')) { const char* c = strchr(b, ']'); Copy(t.lock, sizeof t.lock, b + 1, c ? c - b - 1 : strlen(b + 1)); }
        t.spots = 0; if (t.type == 0x37 || t.type == 0x2a) { char* const m = At<char*>(base, 0x188); const UINT n = At<UINT>(base, 0x198); const float c = cosf(t.turn), s = sinf(t.turn);   // 32 bytes each: place, keyword, heading, kinds of entering
            for (UINT i = 0; m && i < n && n < 64 && t.spots < 4; ++i) { const float* const q = reinterpret_cast<float*>(m + 32 * i); t.spot[t.spots] = { t.at.x + q[0] * c + q[1] * s, t.at.y - q[0] * s + q[1] * c, t.at.z + q[2] }; t.face[t.spots++] = t.turn + q[6]; } }
        const float* const ball = &At<float>(node, 0xb0); const float size = ball[3];   // the ball round what is drawn: true for whatever was moved, thrown or killed
        const short* const b = boxAt >= 0 ? &At<short>(base, boxAt) : nullptr; const bool boxed = b && !actor && b[0] < b[3] && b[1] < b[4] && b[2] <= b[5] && size > 40;
        if (t.person) { t.lo = { -20, -20, 0 }; t.hi = { 20, 20, fmaxf(30, fminf(ball[2] + size - t.at.z, 300)) }; t.turn = 0; }   // up to the top of that ball. A standing person's has a radius of 72 units and ends 136 over the feet; sitting or bent down it is lower
        else if (boxed) { t.lo = { (float)b[0], (float)b[1], (float)b[2] }; t.hi = { (float)b[3], (float)b[4], (float)b[5] }; }
        else { const float k = size < 4 ? 4 : size > 60 ? 45 : size * 0.75f; t.at = { ball[0], ball[1], ball[2] }; t.turn = 0; t.lo = { -k, -k, actor ? -20 : -k }; t.hi = { k, k, actor ? 20 : k }; }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("use: a thing could not be asked"); return false; }
}
static bool Again(Thing& t) { char* r = Held(t.handle); if (!r) return false; const bool ok = AskRaw(r, t); Drop(r); return ok; }   // as it is now
static UINT RefOf(void* node) { __try { void* r = node ? Call<void*>(0x408580, node) : nullptr; return r ? HandleOf(r) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static int ScanRaw(char* cell, UINT from, UINT to, const float* me, Thing* out, int most, UINT* size)
{
    int n = 0; __try { char** const refs = At<char**>(cell, 0x70); const UINT count = At<UINT>(cell, 0x80); *size = count; if (!refs || count > 200000) { *size = 0; return 0; }
        for (UINT i = from; i < to && i < count && n < most; ++i) { char* const r = refs[i]; if (!r) continue; const float* const p = &At<float>(r, 0xd0); if (Away(p, me) > 2400 || fabsf(p[2] - me[2]) > 1600) continue; if (AskRaw(r, out[n])) { out[n].handle = HandleOf(r); if (out[n].handle) ++n; } } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}
static void Scan(const float* me)   // some of the cell's things each frame; all of them again about every second
{
    static char* cells[16]; static int count = 0, cell = 0; static UINT at = 0; static double rest = 0, begun = 0; const double t = NowMs(); if (t < rest) return; if (!count) { count = CellsRaw(cells, 16); cell = 0; at = 0; begun = t; thingsNew.clear(); if (!count) return; }
    char* now[16]; if (CellsRaw(now, 16) != count || memcmp(now, cells, count * sizeof *now)) { count = 0; return; }
    enum { kStep = 60 }; static Thing found[kStep]; UINT size = 0; const int n = ScanRaw(cells[cell], at, at + kStep, me, found, kStep, &size); thingsNew.insert(thingsNew.end(), found, found + n); at += kStep;
    if (at >= size) { at = 0; if (++cell >= count) { things.swap(thingsNew); static int said = 0; if (said++ < 4) Log("use: %zu things round here can be used; %d cells looked through in %.0f ms", things.size(), count, t - begun); count = 0; rest = t + 300; } }
    const double ms = NowMs() - t; scanMs += ms; if (ms > scanWorst) scanWorst = ms; ++scanFrames;
}

// ---- where it is ----
static V3 Local(const Thing& t, const V3& p) { const float c = cosf(t.turn), s = sinf(t.turn), x = p.x - t.at.x, y = p.y - t.at.y; return { x * c - y * s, x * s + y * c, p.z - t.at.z }; }
static V3 World(const Thing& t, const V3& p) { const float c = cosf(t.turn), s = sinf(t.turn); return { t.at.x + p.x * c + p.y * s, t.at.y - p.x * s + p.y * c, t.at.z + p.z }; }
static V3 Middle(const Thing& t) { return World(t, { (t.lo.x + t.hi.x) / 2, (t.lo.y + t.hi.y) / 2, (t.lo.z + t.hi.z) / 2 }); }
static V3 Nearest(const Thing& t, const V3& p) { V3 q = Local(t, p); q.x = fminf(t.hi.x, fmaxf(t.lo.x, q.x)); q.y = fminf(t.hi.y, fmaxf(t.lo.y, q.y)); q.z = fminf(t.hi.z, fmaxf(t.lo.z, q.z)); return World(t, q); }
static float Beside(const Thing& t, const V3& feet) { V3 q = Nearest(t, feet); return Away(&q.x, &feet.x); }   // from above
static float Range() { __try { return fmaxf(At<float>(Exe(), 0x3758d90), At<float>(Player(), 0xcd4)); } __except (EXCEPTION_EXECUTE_HANDLER) { return 180; } }   // the game's own activation distance
static float between[3]; static UINT betweenLayer = 0; static const char* why = "";   // what the last Reach failed on
static bool Free(const Thing& t, const V3& eye, V3 to)   // nothing solid between, but the thing itself
{
    float p[3] = { eye.x, eye.y, eye.z }; const float q[3] = { to.x, to.y, to.z }; for (int i = 0; i < 5; ++i) { const float f = world::Pick(p, q, 41); if (f > 1) return true; for (int k = 0; k < 3; ++k) p[k] += f * (q[k] - p[k]); const UINT l = world::hitLayer; if (RefOf(world::hitNode) == t.handle) return true; const float x = p[0] - q[0], y = p[1] - q[1], z = p[2] - q[2], d = sqrtf(x * x + y * y + z * z); if (d < 9) return true; const V3 at = { p[0], p[1], p[2] }, b = Nearest(t, at); const float bx = b.x - at.x, by = b.y - at.y, bz = b.z - at.z; if (t.type == 0x37 && sqrtf(bx * bx + by * by + bz * bz) < 14) return true;   // a screen is let into its own wall or desk
        if (l == 1 || l == 2 || l == 10 || l == 13 || l == 17 || l == 29 || l == 31) { memcpy(between, p, 12); betweenLayer = l; return false; } for (int k = 0; k < 3; ++k) p[k] += (q[k] - p[k]) / d * 4; } return true;
}
static bool Reach(const Thing& t, const V3& feet)   // could it be used from here? The game's distance, from the eyes to its box; a clear line; a screen from the front
{
    const V3 eye = { feet.x, feet.y, feet.z + 110 }, n = Nearest(t, eye); const float x = n.x - eye.x, y = n.y - eye.y, z = n.z - eye.z; if (sqrtf(x * x + y * y + z * z) > Range() - 8) { why = "too far"; return false; }
    if (t.type == 0x37) { const float dx = feet.x - t.at.x, dy = feet.y - t.at.y, l = sqrtf(dx * dx + dy * dy) + 1e-3f; if ((-sinf(t.turn) * dx - cosf(t.turn) * dy) / l < 0.5f) { why = "not before the screen"; return false; } }
    const V3 m = Middle(t); V3 top = m; top.z = t.at.z + t.hi.z; why = "something is between"; return Free(t, eye, n) || Free(t, eye, m) || Free(t, eye, top);
}

// ---- under the pointer ----
static float Through(const Thing& t, const V3& from, const V3& dir, float wider)   // how far along the ray its box begins; -1: beside it
{
    using view::operator+; const V3 o = Local(t, from), e = Local(t, from + dir); const float p[3] = { o.x, o.y, o.z }, d[3] = { e.x - o.x, e.y - o.y, e.z - o.z }, lo[3] = { t.lo.x, t.lo.y, t.lo.z }, hi[3] = { t.hi.x, t.hi.y, t.hi.z }; float a = 0, b = 1e9f;
    for (int k = 0; k < 3; ++k) { const float l = lo[k] - wider, h = hi[k] + wider; if (fabsf(d[k]) < 1e-6f) { if (p[k] < l || p[k] > h) return -1; continue; } float u = (l - p[k]) / d[k], v = (h - p[k]) / d[k]; if (u > v) std::swap(u, v); a = fmaxf(a, u); b = fminf(b, v); } return a <= b ? a : -1;
}
static void Follow()   // whoever walks is asked where he is now: the round through the cell takes about a second
{
    for (Thing& t : things) if (t.person) if (char* r = Held(t.handle)) { float p[3]; if (Place(r, p)) t.at = { p[0], p[1], p[2] }; Drop(r); }
}
static bool Under(float sx, float sy, Thing& out)
{
    view::Pose q; float me[3]; if (!classic::ReadPose(q) || !Place(Player(), me)) return false; Follow(); const view::Ray r = view::Through(q, sx, sy); using view::operator+; using view::operator-; using view::operator*; V3 end; if (r.dir.z > -0.05f || !view::OnLevel(r, me[2] - 1200, end)) return false;
    struct Hit { float at; size_t i; }; Hit hits[16]; int n = 0; for (size_t i = 0; i < things.size() && n < 16; ++i) { const Thing& t = things[i]; const float size = fmaxf(t.hi.x - t.lo.x, fmaxf(t.hi.y - t.lo.y, t.hi.z - t.lo.z)); const float a = Through(t, r.from, r.dir, size < 30 ? 9.f : 3.f); if (a < 0) continue; const V3 m = Middle(t); if (t.person ? persons::Off(&t.at.x) : CutAway(&m.x)) continue; hits[n++] = { a, i }; }
    if (!n) return false;
    // The first solid thing that is in the picture; what lies farther than that is hidden by it
    float p[3] = { r.from.x, r.from.y, r.from.z }, solid = 1e9f; UINT who = 0; V3 from; if (view::OnLevel(r, me[2] + 1200, from) && view::Dot(from - r.from, r.dir) > 0) memcpy(p, &from, 12); const float to[3] = { end.x, end.y, end.z };
    for (int i = 0; i < 24; ++i) { const float f = world::Pick(p, to, 41); if (f > 1) break; for (int k = 0; k < 3; ++k) p[k] += f * (to[k] - p[k]); const UINT l = world::hitLayer; const V3 h = { p[0], p[1], p[2] }; const UINT ref = RefOf(world::hitNode); bool whole = false; for (int k = 0; k < n; ++k) whole |= things[hits[k].i].person && things[hits[k].i].handle == ref; if (whole || !CutAway(p, r.dir, l)) { bool mine = false; for (int k = 0; k < n; ++k) mine |= things[hits[k].i].handle == ref; if (mine) { who = ref; solid = view::Dot(h - r.from, r.dir); break; } if (l == 1 || l == 2 || l == 4 || l == 10 || l == 13 || l == 17 || l == 29 || l == 31) { solid = view::Dot(h - r.from, r.dir); break; } } const V3 on_ = h + r.dir * 7.0f; memcpy(p, &on_, 12); if (p[2] <= to[2]) break; }
    int best = -1; float score = 1e9f; for (int k = 0; k < n; ++k) { const Thing& t = things[hits[k].i]; if (t.handle == who) { best = k; break; } if (hits[k].at > solid + 14) continue; const V3 d = t.hi - t.lo; const float s = d.x * d.y + d.x * d.z + d.y * d.z; if (s < score) { score = s; best = k; } }   // what the ray meets itself; else the smallest whose box it goes through
    if (best < 0) return false; out = things[hits[best].i]; return Again(out);
}
static struct { bool on = false, near_ = false; Thing t{}; float ax = -1, ay = -1; double at = 0, since = 0, ms = 0; UINT looks = 0; } pointed;
static void Point()   // every frame; looks only when the arrow or the picture has moved, or now and then
{
    const double t = NowMs(); const float x = ax, y = ay; if (t - pointed.at < (x == pointed.ax && y == pointed.ay ? 250 : 40)) return; pointed.at = t; pointed.ax = x; pointed.ay = y; Thing h; const bool on = Under(x, y, h); if (on && (!pointed.on || h.handle != pointed.t.handle)) pointed.since = t; pointed.on = on; pointed.near_ = false; if (on) { pointed.t = h; float p[3]; pointed.near_ = Place(Player(), p) && Reach(h, { p[0], p[1], p[2] }); } pointed.ms += NowMs() - t; ++pointed.looks;
}

// What the game takes for "looked at" (its E key, its own text): what the arrow rests on, when the player could use it from where he stands; else nothing.
// The game's own ray would start from the camera, far above. For floattext::Pick, after TalkPick. True: answered.
static bool PointerPick(void* caster)
{
    if (!moveMode || !caster || !OnMainThread()) return false; __try {
        const UINT none = *reinterpret_cast<UINT*>(Exe() + 0x38cce04), h = pointed.on && pointed.near_ ? pointed.t.handle : none; float at[3] = {}; if (h != none) { const V3 m = Middle(pointed.t); at[0] = m.x; at[1] = m.y; at[2] = m.z; } else if (!Place(Player(), at)) return false;
        struct { UINT activate, magnet, telekinesis, dialogue; void* object; void* cast; UINT group; UINT pad; } d = { h, none, none, none, nullptr, nullptr, 0, 0 }; Call<void>(0x9de0b0, caster, static_cast<const void*>(&d), static_cast<const float*>(at)); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static UINT LookedAt() { UINT h = 0; __try { UINT d[16] = {}; Call<void*>(0x9ddfa0, Global(0x58e2b30), static_cast<void*>(d)); static UINT was = 1; if (d[0] != was) { was = d[0]; Log("use: the game's own pick is now handle %08x (none is %08x)", d[0], *reinterpret_cast<UINT*>(Exe() + 0x38cce04)); } if (d[0] == *reinterpret_cast<UINT*>(Exe() + 0x38cce04)) return 0; if (char* r = Held(d[0])) { h = At<UINT>(r, 0x14); Drop(r); } } __except (EXCEPTION_EXECUTE_HANDLER) {} return h; }   // the form the game takes for looked at now

// ---- there and use it ----
enum Stage { kIdle, kOnTheWay, kTurning }; static Stage stage = kIdle; static Thing goal; static struct { bool run = false, hexes = false; double t0 = 0, looked = 0, turned = 0, nearAt = 0; float nearest = 1e9f; int spot = 0; bool slid = false, seat = false; double lent = 0; std::vector<int> bad; V3 planned{}; float steps = 0; int plans = 0; } go;
static void Tell(const char* s)
{
#if __has_include("bar.inl")
    bar::Log(s);
#else
    floattext::Say(Player(), s, 0xffff5a, 3);
#endif
    Log("use: told: %s", s);
}
static float Off(const V3& feet) { const V3& s = goal.spot[go.spot]; return fabsf(s.z - feet.z) > 70 ? 1e9f : Away(&s.x, &feet.x); }   // how far from the place it is used from
static bool Seat(const V3& feet) { const V3& s = goal.spot[go.spot]; return !Wide(feet, { s.x, s.y, feet.z }); }   // no room to stand on the place itself: a chair is there. The game knows from which side one gets into it
static bool There(const V3& feet)   // can it be used from here, without a step?
{
    if (!goal.spots) return Reach(goal, feet); for (int i = 0; i < goal.spots; ++i) { go.spot = i; if (Off(feet) < 16) return true; } go.spot = 0; return false;
}
static bool Open(const V3& a, const V3& b)   // can one walk straight from a to b? The ground hangs together all the way, no edge nearer than a shoulder, nobody in between
{
    const float dx = b.x - a.x, dy = b.y - a.y, l = sqrtf(dx * dx + dy * dy); const int n = (int)(l / 18) + 1; int was = -1; for (int i = 0; i <= n; ++i) { const float k = (float)i / n; V3 p = { a.x + dx * k, a.y + dy * k, a.z + (b.z - a.z) * k }; const int m = NodeAt(p, 26, 0); if (m < 0) return false; if (i && i < n && walls) { V3 q = p; if (walls->Clear(q, 24) > 2) return false; }
        if (m != was) { if (i && i < n && m < (int)shut.size() && (shut[m] & 0x7f)) return false; if (was >= 0 && !have->grid.Between(was, m)) return false; if (was >= 0 && was < (int)shut.size() && (shut[was] & 0x80) && finder.Cut(was, m)) return false; was = m; } } return true;
}
static void Straighten(std::vector<hexpath::Point>& w)   // the hexes only say which rooms and which side of things: between them the straightest walkable way
{
    if (w.size() < 3) return; std::vector<hexpath::Point> o(1, w[0]); size_t i = 0; while (i + 1 < w.size()) { size_t j = i + 1; float along = 0; for (size_t k = i + 2; k < w.size() && k < i + 14; ++k) { along += Away(&w[k].at.x, &w[k - 1].at.x); if (along > 600 || !Open(w[i].at, w[k].at)) break; j = k; } o.push_back(w[j]); i = j; } w.swap(o);
}
static void Shorten(std::vector<hexpath::Point>& w)   // straight, and no farther than needed
{
    if (stage != kOnTheWay || go.hexes || w.size() < 2) return; Straighten(w); if (goal.spots) { const V3 s = { goal.spot[go.spot].x, goal.spot[go.spot].y, w.back().at.z }; if (Away(&s.x, &w.back().at.x) > 3) { if (w.size() > 2 && Open(w[w.size() - 2].at, s)) w.pop_back(); w.push_back({ s, true }); } return; } const float near_ = goal.person ? 75.f : 48.f; float beside = 1e9f; std::vector<hexpath::Point> o(1, w[0]);
    for (size_t i = 0; i + 1 < w.size(); ++i) { const V3 a = w[i].at, b = w[i + 1].at; const float l = Away(&a.x, &b.x); const int n = (int)(l / 12) + 1; for (int k = 0; k <= n; ++k) { const float u = (float)k / n; const V3 p = { a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u, a.z + (b.z - a.z) * u }; beside = Beside(goal, p); if (beside > near_ || fabsf(p.z - goal.at.z) > 220 || !Reach(goal, p)) continue; if (i || k) o.push_back({ p, false }); if (o.size() < 2) o.push_back({ p, false }); w.swap(o); return; } o.push_back(w[i + 1]); }
}
static int Stand(const V3& feet, std::vector<int>& way)   // the hex to go to: from which it can be used, and the shortest way there
{
    const int a = NodeAt(feet, 120, 2); if (a < 0 || a >= (int)isle.size()) return -1;
    if (goal.spots) {   // the hexes round each of its places; the shortest way wins
        int best = -1; float score = 1e9f; for (int i = 0; i < goal.spots; ++i) { const V3& s = goal.spot[i]; std::vector<std::pair<float, int>> l; for (int n = 0; n < (int)have->grid.nodes.size() && n < (int)isle.size(); ++n) { const V3& o = have->grid.nodes[n].at; if (isle[n] != isle[a] || fabsf(o.z - s.z) > 70) continue; const float d = Away(&o.x, &s.x); if (d < kSlide && std::find(go.bad.begin(), go.bad.end(), n) == go.bad.end()) l.push_back({ d, n }); }
            std::sort(l.begin(), l.end()); std::vector<int> w; for (size_t k = 0; k < l.size() && k < 4; ++k) { if (!Way(a, l[k].second, w)) continue; const float q = (float)w.size() * 70 + l[k].first; if (q < score) { score = q; best = l[k].second; way = w; go.spot = i; } break; } }
        return best;
    }
    struct Try { float s; int n; }; std::vector<Try> tries; const float far_ = Range(); for (int n = 0; n < (int)have->grid.nodes.size() && n < (int)isle.size(); ++n) { const auto& o = have->grid.nodes[n]; if (isle[n] != isle[a] || fabsf(o.at.z - goal.at.z) > 260 || Away(&o.at.x, &goal.at.x) > 700) continue; const float d = Beside(goal, o.at); if (d > far_ || std::find(go.bad.begin(), go.bad.end(), n) != go.bad.end()) continue; if (n < (int)shut.size() && (shut[n] & 0x7f) && !goal.person) continue; tries.push_back({ d + Away(&o.at.x, &feet.x) * 0.02f, n }); }
    std::sort(tries.begin(), tries.end(), [](const Try& p, const Try& q) { return p.s < q.s; }); int best = -1, ways = 0; float score = 1e9f; std::vector<int> w; for (size_t i = 0; i < tries.size() && i < 60 && ways < 6; ++i) { if (!Reach(goal, have->grid.nodes[tries[i].n].at)) continue; ++ways; if (!Way(a, tries[i].n, w)) continue; const float s = (float)w.size() * 70 + tries[i].s * 1.2f; if (s < score) { score = s; best = tries[i].n; way = w; } } return best;
}
static void Face() { if (stage == kOnTheWay) { order.on = false; Lay(nullptr); } stage = kTurning; go.turned = NowMs(); }
static bool Plan(bool again)
{
    float p[3]; if (!Place(Player(), p) || !have) return false; shutAt = 0; Shut(); const double t = NowMs(); std::vector<int> way; const int n = Stand({ p[0], p[1], p[2] }, way); if (n < 0) return false; ++go.plans; go.planned = goal.at; const float to[3] = { have->grid.nodes[n].at.x, have->grid.nodes[n].at.y, have->grid.nodes[n].at.z };
    stage = kOnTheWay; if (!Order(to, go.run || (again && order.run))) { stage = kIdle; return false; } order.use = true; if (!again) Log("use: the way was planned in %.2f ms: %zu points, %.0f units", NowMs() - t, mine->way.size(), order.units); return true;
}
static bool Start(UINT handle, bool run)
{
    float p[3]; stage = kIdle; Cancel("something is to be used"); goal = Thing(); goal.handle = handle; if (!have || !Place(Player(), p) || !Again(goal)) { Log("use: it cannot be used now"); return false; } go = {}; go.run = run; go.t0 = NowMs(); const V3 feet = { p[0], p[1], p[2] }; const V3 m = Middle(goal); Log("use: %s (%08x, type %x) at %.0f %.0f %.0f, %.0f units beside its box, reach %.0f%s%s", goal.name, goal.form, goal.type, m.x, m.y, m.z, Beside(goal, feet), Range(), goal.locked ? ", locked" : "", goal.owned ? ", owned" : "");
    for (int i = 0; i < goal.spots; ++i) Log("use: it is used from %.0f %.0f %.0f, facing %.0f", goal.spot[i].x, goal.spot[i].y, goal.spot[i].z, view::Between(0, goal.face[i] / view::kRad));
    const int points = fightPoints ? fightPoints() : -1; if (There(feet)) { if (points >= 0 && points < kUseCost) { Tell("Not enough action points."); return false; } Log("use: in reach already"); Face(); return true; }
    if (points >= 0) { std::vector<int> way; const int n = Stand(feet, way); if (n < 0) { Tell("You cannot get there."); return false; } const int steps = (int)way.size() - 1; go.hexes = true; const int most = points * kHexesAPoint; const bool both = steps + kUseCost * kHexesAPoint <= most; const int far_ = steps < most ? steps : most; if (far_ < 1) { Tell("Not enough action points."); return false; } const V3 to = have->grid.nodes[way[far_]].at; stage = kIdle; const bool ok = Order(&to.x, far_ > 2); if (ok && both) { stage = kOnTheWay; order.use = true; go.planned = goal.at; } return ok; }
    if (Plan(false)) return true; Tell(goal.spots ? "You cannot reach that." : "You cannot get there."); return false;
}
static bool UseRaw(char* r) { __try { void* p = r; return Call<bool>(0xead140, static_cast<void*>(Player()), static_cast<void*>(&p)); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("use: the game's function failed"); return false; } }
static void TurnTo(float z) { __try { Call<void>(0xd720c0, static_cast<void*>(Player()), z); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static void PutAt(const V3& to, float facing)   // as the game does it when the animation of entering begins (0x140e85680)
{
    __try { char* const p = static_cast<char*>(Player()); alignas(16) float at[4] = { to.x, to.y, to.z, 0 }; Call<void>(0x40c060, static_cast<void*>(p), static_cast<const float*>(at)); Call<void>(0xd5b990, Global(0x5ac64f0), static_cast<void*>(p), At<void*>(p, 0xb8), static_cast<const float*>(at), facing, false, false); } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("use: the player could not be set on the place"); }
}
static void Marked()   // the log: where the player stands and where the thing is used from
{
    float p[3]; if (!goal.spots || !Place(Player(), p)) return; const float f = At<float>(Player(), 0xc8) / view::kRad, w = goal.face[go.spot] / view::kRad; const V3& s = goal.spot[go.spot]; Log("use: %s: the player at %.1f %.1f %.1f facing %.1f; its place %.1f %.1f %.1f facing %.1f: %.1f units and %.1f degrees off", goal.name, p[0], p[1], p[2], f, s.x, s.y, s.z, w, Away(p, &s.x), fabsf(view::Between(f, w)));
}
static void Frame()   // main thread, every frame, after Follow
{
    float p[3]; if (stage == kIdle || !Place(Player(), p)) return; const double t = NowMs(); const V3 feet = { p[0], p[1], p[2] };
    if (stage == kOnTheWay) {
        if (goal.spots && !go.hexes) {   // at its place, or held up just before it
            const float d = Off(feet); if (d > 7 && d < kSlide && Seat(feet)) { go.seat = true; Log("use: something stands on its place (a chair): the game leads the player onto it from here, %.0f units off", d); Face(); return; } if (d < go.nearest - 2) { go.nearest = d; go.nearAt = t; } if (d < 7 || (d < kSlide && (t - go.nearAt > 350 || order.arrived || !order.on))) { Face(); return; } }
        if (!order.on) { stage = kIdle; if (order.blocked) Tell("You cannot get there."); return; }
        if (order.arrived) { if (!Again(goal)) { Cancel("it is gone"); stage = kIdle; return; } if (There(feet) || (goal.spots && Off(feet) < kSlide)) { Face(); return; } { const int n = NodeAt(feet, 120, 2), to = have ? NodeAt(order.to, 60, 2) : -1; go.bad.push_back(n); go.bad.push_back(to); Log("use: from %.0f %.0f %.0f it cannot be used: %s (%.0f %.0f %.0f, layer %u); another place is looked for", p[0], p[1], p[2], why, between[0], between[1], between[2], betweenLayer); } if (go.plans < 6 && !go.hexes && Plan(true)) return; Cancel("it cannot be reached from here"); stage = kIdle; Tell("You cannot get there."); return; }
        if (t - go.looked < 150) return; go.looked = t; if (!Again(goal)) { Cancel("it cannot be used any more"); stage = kIdle; return; }
        if (!go.hexes) { if (goal.person && Beside(goal, feet) < 75 && Reach(goal, feet)) { Face(); return; } if (Away(&goal.at.x, &go.planned.x) > 45 && !Plan(true)) { Cancel("it went where nobody can follow"); stage = kIdle; } }
        return;
    }
    static double last = 0; const float dt = (float)fmin(0.05, (t - last) / 1000); last = t; const V3 m = Middle(goal); const float dx = goal.spots ? sinf(goal.face[go.spot]) * 100 : m.x - p[0], dy = goal.spots ? cosf(goal.face[go.spot]) * 100 : m.y - p[1], facing = At<float>(Player(), 0xc8); float want = dx * dx + dy * dy > 100 ? atan2f(dx, dy) : facing, d = fmodf(want - facing, 6.2831853f); if (d > 3.14159265f) d -= 6.2831853f; if (d < -3.14159265f) d += 6.2831853f; const float most = 9 * dt;   // some 500 degrees a second
    if (goal.spots && !go.seat && t - go.turned < 1200) if (const float off = Off(feet); off > 2 && off < kSlide) { const float k = fminf(1, 200 * dt / off); const V3 to = { p[0] + (goal.spot[go.spot].x - p[0]) * k, p[1] + (goal.spot[go.spot].y - p[1]) * k, p[2] }; if (!go.slid) { go.slid = true; Log("use: set on its place, %.0f units on", off); } PutAt(to, facing); }
    if (!go.seat && fabsf(d) > (goal.spots ? 0.02f : 0.05f) && t - go.turned < 1200) { TurnTo(facing + fmaxf(-most, fminf(most, d))); return; }
    if (goal.locked && !goal.spots) { if (!go.lent) { go.lent = t; classic::Lend(900); return; } if (t - go.lent < 300) return; classic::Lend(400); }   // the lock: see Lend
    stage = kIdle; if (fightPoints && fightPoints() >= 0 && fightSpend && !fightSpend(kUseCost)) { Tell("Not enough action points."); return; }
    char* const r = Held(goal.handle); if (!r) return; const bool ok = UseRaw(r); Drop(r); Log("use: %s used: %s; the player stands at %.0f %.0f %.0f, %.0f units beside it, facing %.0f degrees off, %.2f s after the click", goal.name, ok ? "yes" : goal.locked ? "a lock" : "NO", p[0], p[1], p[2], Beside(goal, feet), fabsf(d) / view::kRad, (t - go.t0) / 1000); if (goal.spots) Marked();
}
static bool Leads(UINT handle)   // a door to another place: going through it makes the game save. The test words never use one
{
    char* r = Held(handle); if (!r) return false; bool yes = true; __try { yes = Call<void*>(0x47fc20, static_cast<void*>(r)) != nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) {} Drop(r); return yes;
}
static bool Tested(UINT handle) { if (Leads(handle)) { Log("use: that door leads elsewhere, and the game would save: not in a test"); return false; } return Start(handle, false); }
static bool Console(const char* c)
{
    char w[24] = "", s[32] = ""; float v[3] = {}; const int n = sscanf_s(c, "%23s %31s", w, (unsigned)sizeof w, s, (unsigned)sizeof s); if (n < 1) return false;
    if (!strcmp(w, "use") && n > 1) { const UINT id = strtoul(s, nullptr, 16); for (const Thing& t : things) if (t.form == id) { Tested(t.handle); return true; } Log("use: %08x is not among the %zu things here", id, things.size()); return true; }
    if (!strcmp(w, "useat") && sscanf_s(c, "%*s %f %f %f", v, v + 1, v + 2) == 3) { const Thing* b = nullptr; float best = 1e9f; for (const Thing& t : things) { const V3 m = Middle(t); const float d = Away(&m.x, v) + fabsf(m.z - v[2]); if (d < best) { best = d; b = &t; } } if (b) Tested(b->handle); return true; }
    if (!strcmp(w, "usekind") && n > 1)   // the nearest door, person, loot or empty that is farther than so many units: the arrow goes there and clicks
    {
        static const char* const kinds[] = { "loot", "door", "person", "empty" }; float least = 0, type = 0, p[3]; sscanf_s(c, "%*s %*s %f %f", &least, &type); if (!Place(Player(), p)) return true; const Thing* b = nullptr; float best = 1e9f; for (const Thing& t : things) { const float d = Away(&t.at.x, p) + 3 * fabsf(t.at.z - p[2]); if (strcmp(kinds[t.kind], s) || d < least || d >= best || (type > 0 && t.type != (int)type) || (t.type == 0x20 && Leads(t.handle))) continue; best = d; b = &t; }
        if (!b) { Log("use: none of that kind"); return true; } view::Pose q; const V3 m = Middle(*b); float sx = -1, sy = -1; const UINT h = b->handle; classic::ReadPose(q); const bool in = view::Seen(q, m, sx, sy); Log("use: the nearest %s: %s (%08x) at %.0f %.0f %.0f, in the picture at %.3f %.3f", s, b->name, b->form, m.x, m.y, m.z, sx, sy);
        if (in) { ax = sx; ay = sy; pointed.at = 0; pointed.ax = -1; Point(); Log("use: under the arrow there: %s", pointed.on ? pointed.t.name : "nothing"); if (pointed.on && pointed.t.handle == h) { ++clicks; return true; } } Tested(h); return true;
    }
    if (!strcmp(w, "usewhere")) { Marked(); return true; }
    if (!strcmp(w, "usenot"))   // the nearest thing nobody can get to
    {
        float p[3]; if (!Place(Player(), p) || !have) return true; std::vector<Thing> l = things; std::sort(l.begin(), l.end(), [&](const Thing& a, const Thing& b) { return Away(&a.at.x, p) < Away(&b.at.x, p); }); shutAt = 0; Shut(); std::vector<int> way; const V3 feet = { p[0], p[1], p[2] };
        for (size_t i = 0; i < l.size() && i < 60; ++i) { goal = l[i]; if (Leads(goal.handle) || Reach(goal, feet) || Stand(feet, way) >= 0) continue; const bool ok = Start(l[i].handle, false); Log("use: that one was %s, %.0f units away: %s", l[i].name, Away(&l[i].at.x, p), ok ? "STARTED" : "not started"); return true; } Log("use: every one of %zu can be got to", l.size()); return true;
    }
    if (!strcmp(w, "things")) { float p[3]; if (!Place(Player(), p)) return true; const int most = n > 1 ? atoi(s) : 40; std::vector<const Thing*> l; for (const Thing& t : things) l.push_back(&t); std::sort(l.begin(), l.end(), [&](const Thing* a, const Thing* b) { return Away(&a->at.x, p) < Away(&b->at.x, p); }); static const char* const kinds[] = { "loot", "door", "person", "empty" }; Log("use: %zu things; pointed at: %s; the game takes %08x for looked at; a frame %.4f ms (worst %.2f), under the arrow %.3f ms each time", l.size(), pointed.on ? pointed.t.name : "nothing", LookedAt(), scanFrames ? scanMs / scanFrames : 0, scanWorst, pointed.looks ? pointed.ms / pointed.looks : 0);
        for (int i = 0; i < most && i < (int)l.size(); ++i) { const Thing& t = *l[i]; const V3 m = Middle(t); Log("use:   %08x %-7s type %02x %4.0f away at %.0f %.0f %.0f: %s%s%s%s", t.form, kinds[t.kind], t.type, Away(&t.at.x, p), m.x, m.y, m.z, t.name, t.owned ? " (owned)" : "", t.locked ? " locked " : "", t.lock); } return true; }
    return false;
}
}   // namespace use
