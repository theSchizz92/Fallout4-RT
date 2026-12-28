// "classic cut 6" (docs\classic\DESIGN.md, section 3): the plan of the whole pieces (cutplan.h, "classic cut 4") decides what goes, the placed objects carry it out.
// No Windows, no game: tested by objpieces_test.cpp.
//
// The plan is a map of heights, cells of 32 units: over a place everything higher than that goes. Each object is asked at the places it stands on how much of it that takes:
//   most of it: it goes whole; a part of a building that begins under the height ends there, in one line with its neighbours; any other thing has no rest;
//   little of it: it stays whole;
//   in between: a large piece (a long wall, a big roof, a house that is one model) is left to the map, pixel by pixel, as with way 4; a smaller one does what its middle does.
// Objects nobody has judged yet are left to the map as well, so there is never a hole. What then hangs in the air goes too, what is low and can be walked over stays (Planner, In::given).
#pragma once
#include "objplan.h"
namespace objplan {
struct Pieces
{
    enum Is : unsigned char { kStay, kWhole, kRest, kMap };
    struct Spot { float x, y, low, high; };   // of an object: a column of 32 units or less (large ones: 64) that it fills, from low to high
    Lives lives; struct One { bool made = false; unsigned cast = 0; std::vector<Spot> spot; Is is = kStay, next = kStay; float rest = kBare, nextRest = kBare, since = 0; Edge edge{ kBare }; };
    std::vector<One> one; std::vector<int> all; V3 was = { 0, 0, 0 }; float run = 0; std::vector<float> wish; std::vector<Edge> edge, held; int count[4] = {};
    static constexpr float kMost = 0.6f, kLittle = 0.25f, kMostWas = 0.45f, kLittleWas = 0.15f;   // the shares, and for what is gone already
    static constexpr float kLarge = 150, kHuge = 400;   // half as long as this, and it may be cut in the middle; a house that is one model goes to one height only when nearly all of it is to go
    static constexpr float kBack = 0.6f, kBackRun = 1.2f;   // seconds that the plan must have wanted less before a thing comes back or ends elsewhere: while he stands, and while he moves
    static constexpr float kSliver = 24;     // what reaches over the height by less stays whole; what would stand under it by less goes whole

    static void Spots(const CutObj& o, const Shape& s, std::vector<Spot>& out)
    {
        out.clear(); int u = 0; for (int k = 1; k < 3; ++k) if (std::fabs(o.axis[k][2]) > std::fabs(o.axis[u][2])) u = k; const int a = u == 0 ? 1 : 0, b = u == 2 ? 1 : 2; const auto bins = [](float half) { return std::clamp((int)std::ceil(half / 16), 1, 8); }; const int na = bins(o.half[a]), nb = bins(o.half[b]);
        const auto place = [&](float i, float j, float h) { V3 p = Of(o.mid); const float f[3] = { i, j, h }; const int k[3] = { a, b, u }; for (int q = 0; q < 3; ++q) p = p + Of(o.axis[k[q]]) * (f[q] * o.half[k[q]]); return p; };
        if (s.form) {   // from where to where it really reaches, in columns as wide as those below
            const auto wide = [](float half, int n) { const float w = half * 2 / n; return n * (w > 64 ? std::min((int)std::ceil(w / 64), 6) : 1); }; const int ma = wide(o.half[a], na), mb = wide(o.half[b], nb); for (int j = 0; j < mb; ++j) for (int i = 0; i < ma; ++i) { const float lo[2] = { (i * 2.f / ma - 1) * CutForm::kOne, (j * 2.f / mb - 1) * CutForm::kOne }, hi[2] = { ((i + 1) * 2.f / ma - 1) * CutForm::kOne, ((j + 1) * 2.f / mb - 1) * CutForm::kOne }; float low, high; if (!s.form->Column(a, b, u, lo, hi, low, high)) continue; const float x = (i + 0.5f) * 2 / ma - 1, y = (j + 0.5f) * 2 / mb - 1; const V3 v = place(x, y, low / CutForm::kOne), w = place(x, y, high / CutForm::kOne); out.push_back({ (v.x + w.x) / 2, (v.y + w.y) / 2, std::min(v.z, w.z), std::max(v.z, w.z) }); }
            if (!out.empty()) return; }
        for (int j = 0; j < nb; ++j) for (int i = 0; i < na; ++i) {
            int low = 8, high = -1; for (int y = j * 8 / nb; y < (j + 1) * 8 / nb; ++y) for (int x = i * 8 / na; x < (i + 1) * 8 / na; ++x) for (int h = 0; h < 8; ++h) { int c[3]; c[a] = x; c[b] = y; c[u] = h; if (s.At(c[0], c[1], c[2])) { low = std::min(low, h); high = std::max(high, h); } } if (high < 0) continue;
            const int more = std::max(1, (int)std::ceil(std::max(o.half[a] * 2 / na, o.half[b] * 2 / nb) / 64)), ma = o.half[a] * 2 / na > 64 ? std::min(more, 6) : 1, mb = o.half[b] * 2 / nb > 64 ? std::min(more, 6) : 1;
            for (int q = 0; q < mb; ++q) for (int p = 0; p < ma; ++p) { const float x = (i + (p + 0.5f) / ma) * 2 / na - 1, y = (j + (q + 0.5f) / mb) * 2 / nb - 1; const V3 v = place(x, y, low / 4.f - 1), w = place(x, y, (high + 1) / 4.f - 1); out.push_back({ (v.x + w.x) / 2, (v.y + w.y) / 2, std::min(v.z, w.z), std::max(v.z, w.z) }); } }
    }
    // What the plan says about one thing now. was: it is gone already
    struct Said { Is is; float rest; }; std::vector<float> levels;
    Said Ask(const Links& l, int i, const One& t, const CutMap& m)
    {
        const CutObj& o = l.obj[i]; const bool was = t.is != kStay; int n = 0, cut = 0; levels.clear(); float low = kNone, high = -kNone, over = 0, tall = 0; const Spot* middle = nullptr; float best = kNone;
        for (const Spot& s : t.spot) { ++n; const float v = m.At(s.x, s.y); const float d = std::hypot(s.x - o.mid[0], s.y - o.mid[1]); if (d < best) { best = d; middle = &s; } tall += s.high - s.low; if (s.high <= v + 8) continue; ++cut; levels.push_back(v); low = std::min(low, s.low); high = std::max(high, s.high); over += s.high - std::max(v, s.low); }
        if (!n) return { kMap, kBare }; if (!cut) return { kStay, kBare };
        const float q = (float)cut / n; const float half = std::max(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })); const bool large = half > kLarge, house = (o.flags & kBuild) && !(o.flags & (kFrame | kMoves)), frame = (o.flags & kFrame) != 0; if (q < (was ? kLittleWas : kLittle)) return { kStay, kBare };
        std::sort(levels.begin(), levels.end()); float rest = half <= 64 ? levels.front() : levels[levels.size() / 2]; int same = 0;   // (a post ends as low as anything about it)
         for (float v : levels) same += std::fabs(v - rest) < 20;
        if (!house && !frame) return over > (was ? 0.15f : 0.25f) * tall ? Said{ kWhole, kBare } : Said{ kStay, kBare };   // furniture, trees, rocks: no slices, no stumps of them
        if (half > kHuge && !frame && q < (was ? 0.8f : 0.9f)) return { kMap, kBare };
        if (q < (was ? kMostWas : kMost) && !frame) { if (large) return { kMap, kBare }; if (!middle) return { kStay, kBare }; const float v = m.At(middle->x, middle->y); if (v >= kNone || middle->high <= v + 8) return { kStay, kBare }; }
        if (frame) return { kWhole, kBare };
        const float top = l.top[i], foot = l.span[i].low; if (rest <= foot + kSliver) return { kWhole, kBare }; if (top - rest < kSliver) return { kStay, kBare };
        if (l.is[i] & Links::kFlat) return over > 0.5f * tall ? Said{ kWhole, kBare } : large ? Said{ kMap, kBare } : Said{ kStay, kBare };
        if (large && same * 10 < (int)levels.size() * 7) return { kMap, kBare };   // (a house that is one model: his room and its walls end at different heights)
        return { kRest, rest };
    }
    // A neighbour nobody can walk in: a hollow model with a front only, black from behind. Opened at all, and on the camera's side of him, it ends as low as the front of his own house does
    static bool Shell(const Links& l, int i, const In& in)
    {
        const CutObj& o = l.obj[i]; if (!in.hasFloor || !(o.flags & kBuild) || o.flags & (kFrame | kMoves) || l.is[i] & Links::kFlat || l.span[i].high - l.span[i].low < 200) return false; int u = 0; for (int k = 1; k < 3; ++k) if (std::fabs(o.axis[k][2]) > std::fabs(o.axis[u][2])) u = k; const int a = u == 0 ? 1 : 0, b = u == 2 ? 1 : 2; if (o.half[a] < 100 || o.half[b] < 100) return false;
        int seen = 0, walk = 0; for (int v = -3; v <= 3; ++v) for (int w = -3; w <= 3; ++w) { const V3 p = Of(o.mid) + Of(o.axis[a]) * (o.half[a] * w * 0.28f) + Of(o.axis[b]) * (o.half[b] * v * 0.28f); const int x = (int)std::floor((p.x - in.floorX) / 64), y = (int)std::floor((p.y - in.floorY) / 64); if (x < 0 || y < 0 || x >= In::kFloors || y >= In::kFloors) continue; ++seen; walk += in.floor[y * In::kFloors + x] < 1e8f; } return seen >= 24 && walk * 8 <= seen;
    }
    // What the map leaves standing before somebody's body goes all the same (a tree the rays went past, a wall of his own room): so many twentieths of him may it hide (Planner::BodyOf)
    std::vector<Planner::Net> body; std::vector<Planner::Cone> cone;
    static bool Meets(const Links& l, int i, V3 from, V3 to, const Said& s, const CutMap& m)   // the line meets the part of it that stays
    {
        const CutObj& o = l.obj[i]; const Shape& f = l.shape[i]; const V3 w = from - Of(o.mid), v = to - from; float t0 = 0, t1 = 1, p[3], d[3]; for (int k = 0; k < 3; ++k) { p[k] = Dot(w, Of(o.axis[k])); d[k] = Dot(v, Of(o.axis[k])); const float h = std::max(o.half[k], 2.f); if (std::fabs(d[k]) < 1e-4f) { if (std::fabs(p[k]) > h) return false; continue; } float a = (-h - p[k]) / d[k], b = (h - p[k]) / d[k]; if (a > b) std::swap(a, b); t0 = std::max(t0, a); t1 = std::min(t1, b); if (t0 > t1) return false; }
        if (f.form) return Planner::Lines(o, *f.form, p, d, t0, t1, [&](float t) { if (s.is == kStay) return true; const float z = from.z + v.z * t; return s.is == kRest ? z < s.rest : z < m.At(from.x + v.x * t, from.y + v.y * t); });
        const Shape all = o.flags & kFrame ? f.Whole() : f; const float far_ = std::sqrt(Dot(v, v)); const int n = std::min(200, (int)((t1 - t0) * far_ / 10) + 1); for (int k = 0; k <= n; ++k) { const float t = t0 + (t1 - t0) * (k + 0.5f) / (n + 1); int c[3]; for (int q = 0; q < 3; ++q) c[q] = std::clamp((int)std::floor((p[q] + d[q] * t + o.half[q]) * 4 / std::max(o.half[q], 0.1f)), 0, 7); if (!all.At(c[0], c[1], c[2])) continue; if (s.is == kStay) return true; const float z = from.z + v.z * t; if (s.is == kRest ? z < s.rest : z < m.At(from.x + v.x * t, from.y + v.y * t)) return true; }
        return false;
    }
    Said Clear(const Links& l, int i, const One& t, Said s, const CutMap& m, V3 cam)
    {
        for (size_t k = 0; k < cone.size(); ++k) { if (s.is == kWhole) return s; if (!cone[k].Meets(l.ball[i])) continue; const bool piece = (l.is[i] & Links::kPiece) != 0; const int most = (piece ? 4 : 6) - (t.is != kStay ? 2 : 0); int n = 0; for (int q = 0; q < body[k].n; ++q) n += Meets(l, i, body[k].p[q], cam, s, m); if (Planner::Of20(n) < most) continue;
            const CutObj& o = l.obj[i]; const float feet = body[k].p[0].z - Planner::kBodyLow, low = std::max(low_, feet + 56); if (std::max(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })) > kHuge || (s.is == kMap && l.span[i].high - l.span[i].low > 250)) { if (s.is == kRest) s = { kMap, kBare }; continue; }   // (a house that is one model: the map ends its walls at different heights)
            s = (o.flags & kBuild) && !(o.flags & (kFrame | kMoves)) && !(l.is[i] & Links::kFlat) && l.span[i].low + kSliver < low && (s.is != kRest || s.rest > low + 1) ? Said{ kRest, low } : Said{ kWhole, kBare }; }
        return s;
    }
    // The room he is in, when he is inside a building outdoors: the floor within 420 units that he sees from where he stands. A wall that hides some of it from the camera ends low; the walls beside and behind the room hide none and keep its height
    std::vector<V3> room; std::vector<int> walls; std::vector<Said> say; float low_ = 0;   // low_: CutMap::low
    void Room(const Links& l, const In& in, V3 feet, const CutMap& m)
    {
        room.clear(); walls.clear(); if (!in.inside || !in.hasFloor) return; for (int i : l.live) { const V3 d = l.ball[i].mid - feet; const float r = l.ball[i].r + 440; if (l.obj[i].flags & kBuild && !(l.obj[i].flags & (kFrame | kMoves)) && !(l.is[i] & Links::kFlat) && l.span[i].high > feet.z + 60 && l.span[i].low < feet.z + 60 && Dot(d, d) < r * r) walls.push_back(i); }
        const V3 eye = feet + V3{ 0, 0, 60 }; const Said whole = { kStay, kBare }; for (int y = 0; y < In::kFloors; ++y) for (int x = 0; x < In::kFloors; ++x) { const float f = in.floor[y * In::kFloors + x]; const V3 p = { in.floorX + x * 64 + 32, in.floorY + y * 64 + 32, f + 14 }; if (f > 1e8f || std::fabs(f - feet.z) > 48 || std::hypot(p.x - feet.x, p.y - feet.y) > 420 || m.At(p.x, p.y) >= kNone) continue;
            bool seen = true; for (size_t k = 0; k < walls.size() && seen; ++k) seen = !Meets(l, walls[k], eye, p + V3{ 0, 0, 40 }, whole, m); if (seen) room.push_back(p); }
    }
    int Hides(const Links& l, int i, const Said& s, const CutMap& m, V3 cam) const { int n = 0; for (const V3& p : room) { const V3 w = l.ball[i].mid - p, v = cam - p; const float t = std::clamp(Dot(w, v) / Dot(v, v), 0.f, 1.f); const V3 d = w - v * t; if (Dot(d, d) < l.ball[i].r * l.ball[i].r) n += Meets(l, i, p, cam, s, m); } return n; }
    bool Tall(const Links& l, int i, const Said& s, V3 feet) const { const CutObj& o = l.obj[i]; return (s.is == kMap || (s.is == kRest && s.rest > low_ + 24)) && o.flags & kBuild && !(o.flags & (kFrame | kMoves)) && !(l.is[i] & Links::kFlat) && std::max(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })) <= kHuge; }
    void Front(const Links& l, V3 feet, V3 cam, const CutMap& m)
    {
        if (room.empty()) return; const Said low = { kRest, low_ }; const auto along = [&](int i) { return (l.ball[i].mid.x - feet.x) * m.e[0] + (l.ball[i].mid.y - feet.y) * m.e[1]; }; std::vector<int> next;
        for (int i : l.live) if (Tall(l, i, say[i], feet)) { const bool was = one[i].is == kRest && one[i].rest < low_ + 24; const int n = Hides(l, i, say[i], m, cam); if (n && n - Hides(l, i, low, m, cam) >= (was ? 1 : std::max(2, (int)room.size() / 25))) { say[i] = low; next.push_back(i); } }
        for (size_t q = 0; q < next.size(); ++q) for (int e = l.near1[next[q]]; e < l.near1[next[q] + 1]; ++e) { const int k = l.nears[e]; if (Tall(l, k, say[k], feet) && along(k) > along(next[q]) - 24 && along(k) > 0) { say[k] = low; next.push_back(k); } }   // and what is built on to it, towards the camera
        for (int i : next) if (l.span[i].low + kSliver > low.rest) say[i] = { kWhole, kBare };
    }
    unsigned links = ~0u;
    // given: by number, what In::given takes: 0 stays, 1 goes whole, 2 ends at stump, 3 the map answers
    void Choose(const Links& l, const In& in, std::vector<unsigned char>& given, std::vector<float>& stump)
    {
        if (in.fresh) { one.clear(); links = ~0u; run = 0; } const CutMap& m = *in.map; const bool other = links != l.number; links = l.number; if ((int)one.size() < l.n) one.resize(l.n); given.assign(l.n, 0); stump.assign(l.n, kBare); for (int& c : count) c = 0;
        if (other) lives.See(l, [&](int i) { one[i] = One(); }); if (other) for (int i : l.live) { One& t = one[i]; if (!t.made) t = One(); else if (t.cast == l.cast[i]) continue; t.cast = l.cast[i]; Spots(l.obj[i], l.shape[i], t.spot); }   // (its shape came after it: the same thing still)
        const V3 feet = Of(in.feet), cam = Of(in.camera); low_ = m.low > kBare ? m.low : feet.z + 56; run = std::hypot(feet.x - was.x, feet.y - was.y) > 60 * in.dt ? 1.f : std::max(0.f, run - in.dt); was = feet; const float back = run > 0 ? kBackRun : kBack; all.clear(); { const V3 away = cam - feet; const float flat = std::max(1.f, std::hypot(away.x, away.y)); const V3 side = { -away.y / flat, away.x / flat, 0 }; body.clear(); cone.clear(); body.push_back(Planner::BodyOf(feet, side)); for (int k = 0; k < in.otherN; ++k) body.push_back(Planner::BodyOf(Of(in.others[k]), side)); for (Planner::Net& k : body) { k.Close(); cone.emplace_back(k, cam); } }
        const auto skip = [&](int i) { return (l.is[i] & Links::kStill) || (l.obj[i].flags & kNever) || std::fabs(l.ball[i].mid.x - feet.x) - l.ball[i].r > 4000 || std::fabs(l.ball[i].mid.y - feet.y) - l.ball[i].r > 4000; };
        choiceSoon.assign(l.n, kNone); say.assign(l.n, Said{ kStay, kBare }); for (int i : l.live) { if (skip(i)) continue; Said s = Clear(l, i, one[i], Ask(l, i, one[i], m), m, cam); if ((s.is == kMap || (s.is == kRest && s.rest > low_ + 24)) && (l.ball[i].mid.x - feet.x) * m.e[0] + (l.ball[i].mid.y - feet.y) * m.e[1] > 0 && Shell(l, i, in)) s = l.span[i].low + kSliver < low_ ? Said{ kRest, low_ } : Said{ kWhole, kBare }; say[i] = s; }
        Room(l, in, feet, m); Front(l, feet, cam, m);
        for (int i : l.live) { One& t = one[i]; if (l.is[i] & Links::kStill || l.obj[i].flags & kNever) { given[i] = l.is[i] & Links::kGround || l.obj[i].flags & kRides ? 0 : 3; continue; }   /* (a loose thing: the plan looks at what carries it) */ if (skip(i)) { t.is = kMap; t.made = false; given[i] = kMap; continue; }
            const Said s = say[i]; const auto rank = [](Is k) { return k == kStay ? 0 : 1; };
            if (!t.made) { t.made = true; t.is = t.next = s.is; t.rest = t.nextRest = s.rest; t.since = 0; }
            else if (s.is == t.is && std::fabs(s.rest - t.rest) < 16) t.since = 0;
            else { if (s.is != t.next || (s.is == kRest && std::fabs(s.rest - t.nextRest) >= 16)) { t.next = s.is; t.nextRest = s.rest; t.since = 0; } t.since += in.dt; if (rank(s.is) > rank(t.is) || t.since > back) { t.is = s.is; t.rest = s.rest; t.since = 0; } } choiceSoon[i] = t.is == kRest && s.is == kRest && s.rest < t.rest ? s.rest : kNone;
            given[i] = t.is; stump[i] = t.is == kRest ? t.rest : kBare; if (t.is == kRest) all.push_back(i); ++count[t.is]; }
        // One height for the panels of one wall (Walls), from the heights that have been calmed. Beside a stair every panel keeps an even edge of its own
        wish.clear(); held.clear(); for (int i : all) { wish.push_back(stump[i]); held.push_back(one[i].edge); } Walls::Lines(l.obj, all, wish, edge, &held); for (int i : l.live) if (one[i].is != kRest) one[i].edge = { kBare }; for (size_t k = 0; k < all.size(); ++k) { one[all[k]].edge = edge[k]; stump[all[k]] = edge[k].z; }
    }
};
inline Pieces& ThePieces() { static Pieces p; return p; }
// Where something goes, on the grid of the map of heights and a cell round it: only there the map still cuts what has no number of its own (decals, draws in many copies, meshes of too many pieces), so that does what the objects do
inline void CellsOf(const Pieces& t, const Links& l, const CutMap& m, Answer& a)   // after the plan
{
    enum { M = CutMap::M }; a.e[0] = m.e[0]; a.e[1] = m.e[1]; a.a0 = m.a0; a.b0 = m.b0; a.off = false; static std::vector<unsigned char> at, built; at.assign(M * M, 0); built.assign(M * M, 0); const float high = (m.low > kBare ? m.low : -kNone) + 64;
    for (int i : l.live) if (i < (int)t.one.size() && l.obj[i].flags & kBuild && !(l.obj[i].flags & (kFrame | kMoves | kNever))) {   // where parts of buildings stand or hang over his height, whether they go or not
        const int r = std::max(Reach(l.obj[i], { 1, 0, 0 }), Reach(l.obj[i], { 0, 1, 0 })) > 128 ? 1 : 0; for (const Pieces::Spot& s : t.one[i].spot) { if (s.high < high) continue; const int x = (int)std::floor((s.x * m.e[1] - s.y * m.e[0]) / 32) - m.a0, y = (int)std::floor((s.x * m.e[0] + s.y * m.e[1]) / 32) - m.b0; for (int v = std::max(0, y - r); v <= std::min(M - 1, y + r); ++v) for (int u = std::max(0, x - r); u <= std::min(M - 1, x + r); ++u) built[v * M + u] = 1; } }
    for (int i : l.live) {
        const bool map = i < (int)a.byMap.size() && a.byMap[i]; if (i >= (int)t.one.size() || (!map && !(i < (int)a.want.size() && a.want[i]))) continue; const Pieces::One& o = t.one[i]; if (map && (l.is[i] & Links::kStill || l.obj[i].flags & kNever || !o.made || o.is != Pieces::kMap)) continue;
        const int r = std::max(Reach(l.obj[i], { 1, 0, 0 }), Reach(l.obj[i], { 0, 1, 0 })) > 128 ? 1 : 0; for (const Pieces::Spot& s : o.spot) { const int x = (int)std::floor((s.x * m.e[1] - s.y * m.e[0]) / 32) - m.a0, y = (int)std::floor((s.x * m.e[0] + s.y * m.e[1]) / 32) - m.b0; if (x < 0 || y < 0 || x >= M || y >= M) { a.off = true; continue; } for (int v = std::max(0, y - r); v <= std::min(M - 1, y + r); ++v) for (int u = std::max(0, x - r); u <= std::min(M - 1, x + r); ++u) at[v * M + u] = 1; } }
    a.cells.assign(2 * M * M, 0); std::copy(built.begin(), built.end(), a.cells.begin() + M * M); /* the second half: for the even light (cutplan.h, Even) */ for (int far_ = 6; far_ > 0; far_ -= 5) for (int y = 0; y < M; ++y) for (int x = 0; x < M; ++x) if (at[y * M + x]) for (int v = std::max(0, y - far_); v <= std::min(M - 1, y + far_); ++v) for (int u = std::max(0, x - far_); u <= std::min(M - 1, x + far_); ++u) a.cells[v * M + u] = far_ > 1 ? 2 : 1;   // 2: five cells round it keep the light of an opened place, as in cutplan.h, so that no edge of the light is seen
}
inline void CellsByMap(const Links& l, const In& in, Answer& a) { CellsOf(ThePieces(), l, *in.map, a); }   // objplan::chosen
inline void ChooseByMap(const Links& l, const In& in, std::vector<unsigned char>& given, std::vector<float>& stump, std::vector<float>& level)   // Cutter's second thread: objplan::choice
{
    ThePieces().Choose(l, in, given, stump); level.clear(); enum { S = In::kFeet }; level.resize(S * S);   // level: the map on the grid of In::foot, for the dark ground
    for (int y = 0; y < S; ++y) for (int x = 0; x < S; ++x) level[y * S + x] = in.map->At(in.footX + x * 32 + 16, in.footY + y * 32 + 16);
}
}   // namespace objplan
