// Part (b) of the rule check: of what has gone in the picture, what had no need to. The rule: only large or tall things that obscure, and their attachments, get cut; what is left hanging goes in a second pass; and of a floor below
// his, the walls are still drawn though they stand before the camera. Judged from the shapes and from what holds what (Links), with a line test of its own: nothing here asks the planner (Planner, Pieces), so a mistake there is seen here. No Windows, no game: needless_test.cpp.
// What has gone had a need to when it
//   hides:   is large or tall, not low, and hides him; or, a part of a building or a scaffold, ground within 400 at his level that he could walk to or see; anything else: only the ground right round him (120). Inside a room, whatever it is: a tenth of that room's floor
//   held:    is held by one that hides: hangs on it, stands on it by the shortest way, is let into it, belongs to the same scaffold. One step, and held, not only touching; and not when something that stays carries it from below: then it could have stayed
//   feet:    ... of these the feet of the scaffold, though they lie under his floor + 56
//   own:     he is inside, and it is a storey, a wall, the roof of his own building over his floor: that is meant to go. (Of what is no part of a building only what begins over his head: a car that crashed through his floor has to hide something, or to have lost what held it)
//   with:    a part of a building of which another part hides: the building goes together, or there is a slot to look through
//   unheld:  nothing holds it that stays or should have stayed (the second pass)
//   scrap:   is one panel of a building (kScrap) with what had a need to go on two of its sides or more, and nothing else on these
// It had none:
//   follows: what held it went without need: it had to follow, the fault is there
//   alone:   none of all this: a fault. apart: those of them of another house than anything with a need, or of none; small_: those that are small or low
//   under:   gone though all of it lies under his floor + 56
// Besides: into: gone whole though it reaches more than 64 under his floor (its lower part should have stayed); loose: held across a gap of more than 32; partly: cut in part (5 to 60 %) without any of the first four.
// And of what stays in the picture, what looks wrong: loft: nothing that stays carries it down to the ground any more, nor does it lie on anything that stays; crumb: a single panel with removed neighbours on two sides or more, and no other on these; sliced: cut in part, not at one height but by a map of cells, so that one looks into it, though it hides nothing of him and less than a tenth of the ground.
// Every live object falls into exactly one Class, and the sum is checked (Adds): what is not looked at is counted with its reason, never left out in silence.
#pragma once
#include "objplan.h"
#include <cstring>
#include <functional>
#include <queue>
#include <unordered_set>
namespace objplan {
struct Needless
{
    static constexpr float kLarge = 200, kTall = 160;       // so wide on the level, or so high in itself (a man: 128; a wall panel: 256): below both it is small
    static constexpr float kLow = 128;                      // what ends lower than this over his feet, no higher than he is, is low
    static constexpr float kUnder = 56, kInto = 64;         // see under and into
    static constexpr float kRound = 400, kLevel = 56;       // ground that counts: so near him, and so near to the height of his feet
    static constexpr float kRight = 120, kScrap = 272;       // ... for what is no part of a building or a scaffold; the greatest extent of a single panel (256, and its rim)
    static constexpr float kStepUp = 40, kGap = 32;         // from one place of the ground to the next (32 away) on foot; attached across no more than this
    static constexpr float kLittle = 0.1f;                  // slight: hides nothing of him and less than this part of that ground
    static constexpr float kPartly = 0.05f, kOff = 0.6f;    // gone by less than this part: stays; by more than that: gone; between: stays in part
    enum Class : unsigned char { kStays, kPart, kHider, kHeldBy, kFeet, kOwn, kWith, kUnheld, kScraps, kFollows, kFault, kBelow, kOutside, kNeverCut, kUnknown, kClasses };
    static const char* Name(int c) { static const char* const n[] = { "stays", "stays in part", "gone: hides", "gone: held by one that hides", "gone: foot of a scaffold that hides", "gone: own storey over him", "gone: with its building", "gone: nothing holds it any more", "gone: would be left as a scrap", "gone after what went without need", "GONE WITHOUT NEED", "GONE UNDER HIS FLOOR + 56", "not looked at: outside the picture", "not looked at: never cut (people, effects, water)", "not looked at: a wire, its shape is not known" }; return n[c]; }
    std::vector<unsigned char> cls; int count[kClasses] = {}, live = 0; bool Adds() const { int n = 0; for (int c : count) n += c; return n == live; } int Gone() const { int n = 0; for (int c = kHider; c <= kBelow; ++c) n += count[c]; return n; } int Needed() const { return Gone() - count[kFollows] - count[kFault] - count[kBelow]; }
    enum : unsigned char { kGone = 1, kHides = 2, kNeed = 4, kTight = 8, kMeant = 16, kSmall = 32, kCut = 64, kLate = 128 };   // kNeed: hides or held; kLate: unheld or scrap. kCut: gone, or cut in part: what hangs on a wall that ends low has its reason from it as well
    std::vector<unsigned char> is; std::vector<int> alone, small_, under, into, loose, loft, crumb, sliced, bare, todo;   // bare: a stain, a decal, a wire (only a ball is known of its shape) that is still drawn though what it lies on is not; from its triangles, so only offline (needless_test.cpp, Bare)
    std::unordered_set<int> own, near_; int hiding = 0, slight = 0, apart = 0, meant = 0, partly = 0; bool inside = false;
    std::vector<float> off; std::vector<char> based, firm, due, carried;   // off: how much of it is gone. Is there a way to the ground, from one that holds to the next: with nothing gone; over what stays; over what stays and what should have stayed
    static constexpr float kFar = 1000; int right = 0; std::vector<V3> ground, farther, room;   // the first `right` of ground lie within kRight. farther: the same out to kFar, to say of a fault what it was for
    std::unordered_map<uint64_t, bool> close_; const Links* of = nullptr; unsigned number = 0;

    // ---- its own line test: a march of half a cell through the 8 x 8 x 8 cells of the shape; cut(m): the place m of it is not drawn any more
    template <class F> static bool Meets(const CutObj& o, const Shape& s, V3 a, V3 b, F cut)
    {
        const V3 v = b - a, w = a - Of(o.mid); float p[3], d[3], lo = 0, hi = 1; for (int k = 0; k < 3; ++k) { const float h = std::max(o.half[k], 0.5f); p[k] = (Dot(w, Of(o.axis[k])) / h + 1) * 4; d[k] = Dot(v, Of(o.axis[k])) / h * 4; if (std::fabs(d[k]) < 1e-6f) { if (p[k] < 0 || p[k] > 8) return false; continue; } const float x = -p[k] / d[k], y = (8 - p[k]) / d[k]; lo = std::max(lo, std::min(x, y)); hi = std::min(hi, std::max(x, y)); } if (lo > hi) return false;
        const int n = 1 + (int)(2 * (hi - lo) * std::max({ std::fabs(d[0]), std::fabs(d[1]), std::fabs(d[2]) })); for (int j = 0; j < n; ++j) { const float t = lo + (hi - lo) * (j + 0.5f) / n; int c[3]; for (int k = 0; k < 3; ++k) c[k] = std::clamp((int)std::floor(p[k] + d[k] * t), 0, 7); if (s.At(c[0], c[1], c[2]) && !cut(a + v * t)) return true; } return false;
    }
    static bool Whole(V3) { return false; }
    // The cells are coarse for a house that is one model: he stands inside a filled one. With the triangles at hand (tests offline) line decides, asked only where the line meets the box; without it the cells do, and then more counts as hiding than hides
    std::function<bool(int i, V3 a, V3 b, const std::function<bool(V3)>& cut)> line;
    template <class F> bool Stops(const Links& l, int i, V3 a, V3 b, F cut) const { static const Shape full = Shape::Full(); return line ? Meets(l.obj[i], full, a, b, Whole) && line(i, a, b, cut) : Meets(l.obj[i], l.shape[i], a, b, cut); }
    bool Covers(const Links& l, int i, V3 a, V3 b) const { static const Shape full = Shape::Full(); return l.obj[i].flags & kFrame ? Meets(l.obj[i], full, a, b, Whole) : Stops(l, i, a, b, Whole); }   // for the reason a thing has to go: a scaffold counts by its outline as a full area, not by its bars
    static bool Wire(const CutObj& o) { return !(o.flags & kMerged) && o.half[0] > 100 && std::fabs(o.half[0] - o.half[1]) < 0.01f && std::fabs(o.half[0] - o.half[2]) < 0.01f; }   // a ball for bounds, nothing else is known of it
    static bool Solid(const Links& l, int i) { return i > 0 && i < l.n && l.is[i] & Links::kHere && !(l.obj[i].flags & kNever) && !Wire(l.obj[i]); }   // trees and rocks are kLand: they count
    static float Width(const CutObj& o) { return 2 * std::max(Reach(o, { 1, 0, 0 }), Reach(o, { 0, 1, 0 })); }
    static bool Large(const Links& l, int i) { return Width(l.obj[i]) >= kLarge; } static bool Tall(const Links& l, int i) { return l.top[i] - l.span[i].low >= kTall; }
    static bool SmallOrLow(const Links& l, int i, V3 feet) { return (!Large(l, i) && !Tall(l, i)) || l.top[i] - feet.z < kLow; }
    struct Beam { V3 mid = { 0, 0, 0 }, v; float r = 0, l2; Beam(const std::vector<V3>& p, V3 cam) { for (const V3& q : p) mid = mid + q * (1.f / p.size()); for (const V3& q : p) { const V3 d = q - mid; r = std::max(r, std::sqrt(Dot(d, d))); } v = cam - mid; l2 = std::max(1.f, Dot(v, v)); }
        bool Near(const Links::Ball& b) const { const V3 w = b.mid - mid; const float u = std::clamp(Dot(w, v) / l2, 0.f, 1.f), far_ = r * (1 - u) + b.r; const V3 d = w - v * u; return Dot(d, d) <= far_ * far_; } };   // everything between those places and the camera

    // ---- the ground that counts. floor(x, y): the height one can stand on there, kNone: one cannot; asked for places 32 apart
    template <class F> void Ground(const Links& l, V3 feet, F floor) { Ground(l, feet, floor, kRound, ground); std::stable_partition(ground.begin(), ground.end(), [&](V3 q) { return std::hypot(q.x - feet.x, q.y - feet.y) < kRight; }); right = 0; while (right < (int)ground.size() && std::hypot(ground[right].x - feet.x, ground[right].y - feet.y) < kRight) ++right; Ground(l, feet, floor, kFar, farther); farther.erase(std::remove_if(farther.begin(), farther.end(), [&](V3 q) { return std::hypot(q.x - feet.x, q.y - feet.y) < kRound; }), farther.end()); }
    template <class F> void Ground(const Links& l, V3 feet, F floor, float round, std::vector<V3>& to) const
    {
        const int R = (int)(round / 32) + 1, W = 2 * R + 1; to.clear(); std::vector<float> h(W * W, kNone); std::vector<unsigned char> on(W * W, 0); const float x0 = std::floor(feet.x / 32) * 32 + 16, y0 = std::floor(feet.y / 32) * 32 + 16; const auto at = [&](int i) { return V3{ x0 + (i % W - R) * 32, y0 + (i / W - R) * 32, h[i] }; };
        for (int i = 0; i < W * W; ++i) { const V3 q = at(i); if (std::hypot(q.x - feet.x, q.y - feet.y) < round) h[i] = floor(q.x, q.y); }
        std::queue<int> go; for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) { const int i = (R + y) * W + R + x; if (h[i] < kNone && std::fabs(h[i] - feet.z) < kStepUp) { on[i] = 1; go.push(i); } }
        while (!go.empty()) { const int i = go.front(); go.pop(); const int x = i % W, y = i / W; for (int k = 0; k < 4; ++k) { const int u = x + (k == 0) - (k == 1), v = y + (k == 2) - (k == 3); if (u < 0 || v < 0 || u >= W || v >= W) continue; const int j = v * W + u; if (!on[j] && h[j] < kNone && std::fabs(h[j] - h[i]) <= kStepUp) { on[j] = 1; go.push(j); } } }
        const V3 eye = feet + V3{ 0, 0, 112 }; std::vector<int> about; for (int i : l.live) if (Solid(l, i)) { const V3 d = l.ball[i].mid - eye; const float r = l.ball[i].r + round + 60; if (Dot(d, d) < r * r) about.push_back(i); }
        for (int i = 0; i < W * W; ++i) { if ((i % W + i / W) & 1 || h[i] >= kNone || std::fabs(h[i] - feet.z) > kLevel) continue; const V3 q = at(i) + V3{ 0, 0, 12 }; bool free_ = on[i] != 0; if (!free_) { free_ = true; for (int k : about) if (Stops(l, k, eye, q, Whole)) { free_ = false; break; } } if (free_) to.push_back(q); }
    }
    // ---- his own building: he is inside when more than kUnderRoof of the ground within kRoofed of him (Ground first) has a piece of a building over it, up to 1,400. (0.4 lies between the church with its broken roof, 0.46, and the upper floor without one, 0.32, of the 13 places.) Its houses: what is over that ground, and under his feet
    static constexpr float kRoofed = 250, kUnderRoof = 0.4f; float roofed = 0;
    void Inside(const Links& l, V3 feet)
    {
        own.clear(); room.clear(); inside = false; std::vector<V3> at{ feet + V3{ 0, 0, 134 } }; for (const V3& g : ground) if (std::hypot(g.x - feet.x, g.y - feet.y) < kRoofed) at.push_back(g + V3{ 0, 0, 122 }); std::vector<char> hit(at.size(), 0); std::unordered_map<int, int> by;
        for (int i : l.live) { const auto& b = l.ball[i]; if (!Solid(l, i) || !(l.obj[i].flags & kBuild) || b.mid.z + b.r < feet.z + 100 || std::hypot(b.mid.x - feet.x, b.mid.y - feet.y) > b.r + kRoofed) continue; for (size_t k = 0; k < at.size(); ++k) if (std::hypot(b.mid.x - at[k].x, b.mid.y - at[k].y) <= b.r && (!hit[k] || l.house[i]) && Stops(l, i, at[k], at[k] + V3{ 0, 0, 1400 }, Whole)) { hit[k] = 1; if (l.house[i]) ++by[l.house[i]]; } }
        int n = 0; for (char h : hit) n += h; roofed = (float)n / at.size(); if (roofed <= kUnderRoof) return; inside = true; for (const auto& e : by) if (e.second * 4 >= (int)at.size()) own.insert(e.first);
        for (int i : l.live) if (Solid(l, i) && l.obj[i].flags & kBuild && l.house[i] && std::hypot(l.ball[i].mid.x - feet.x, l.ball[i].mid.y - feet.y) < l.ball[i].r && Stops(l, i, feet + V3{ 0, 0, 30 }, feet - V3{ 0, 0, 40 }, Whole)) own.insert(l.house[i]);
        for (const auto* from : { &ground, &farther }) for (const V3& g : *from) { const V3 a = g + V3{ 0, 0, 122 }; for (int i : l.live) { const auto& b = l.ball[i]; if (b.mid.z + b.r > a.z && std::hypot(b.mid.x - a.x, b.mid.y - a.y) <= b.r && Solid(l, i) && l.obj[i].flags & kBuild && (own.empty() || own.count(l.house[i])) && Stops(l, i, a, a + V3{ 0, 0, 1400 }, Whole)) { room.push_back(g); break; } } }   // the room: the ground he can walk to that his building is over
    }
    // ---- how far apart the filled cells of two things are: no more than kGap?
    bool Close(const Links& l, int i, int j)
    {
        const uint64_t key = (uint64_t)std::min(i, j) << 32 | (unsigned)std::max(i, j); const auto e = close_.find(key); if (e != close_.end()) return e->second; bool ok = false; const CutObj &a = l.obj[i], &b = l.obj[j]; const V3 far_ = l.ball[i].mid - l.ball[j].mid; const float r = l.ball[i].r + l.ball[j].r + kGap; if (Wire(a) || Wire(b)) ok = Dot(far_, far_) <= r * r;
        else if (Dot(far_, far_) <= r * r) { float ra[3], hb[3]; for (int k = 0; k < 3; ++k) { ra[k] = 0; hb[k] = b.half[k] / 8; for (int m = 0; m < 3; ++m) ra[k] += a.half[m] / 8 * std::fabs(Dot(Of(a.axis[m]), Of(b.axis[k]))); }
            for (int c = 0; c < 512 && !ok; ++c) { if (!l.shape[i].At(c & 7, c >> 3 & 7, c >> 6)) continue; const V3 m = Of(a.mid) + Of(a.axis[0]) * (((c & 7) - 3.5f) * a.half[0] / 4) + Of(a.axis[1]) * (((c >> 3 & 7) - 3.5f) * a.half[1] / 4) + Of(a.axis[2]) * (((c >> 6) - 3.5f) * a.half[2] / 4) - Of(b.mid); float q[3]; bool out = false; for (int k = 0; k < 3; ++k) { q[k] = Dot(m, Of(b.axis[k])); out = out || std::fabs(q[k]) > b.half[k] + ra[k] + kGap; } if (out) continue;
                for (int e2 = 0; e2 < 512 && !ok; ++e2) { if (!l.shape[j].At(e2 & 7, e2 >> 3 & 7, e2 >> 6)) continue; const int x[3] = { e2 & 7, e2 >> 3 & 7, e2 >> 6 }; float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = std::max(0.f, std::fabs(q[k] - (x[k] - 3.5f) * b.half[k] / 4) - hb[k] - ra[k]); d2 += d * d; } ok = d2 <= kGap * kGap; } } }
        return close_[key] = ok;
    }
    template <class F> static void Each(const std::vector<int>& first, const std::vector<int>& to, int i, F f) { if (i + 1 < (int)first.size()) for (int e = first[i]; e < first[i + 1] && e < (int)to.size(); ++e) f(to[e]); }
    template <class F> static void On(const Links& l, int i, F f) { Each(l.kid1, l.kids, i, f); Each(l.let1, l.let, i, f); Each(l.end1, l.ends, i, f); }   // what would hang in the air without i. (Not all of holds: panels side by side with nothing under them hold one another there, and a whole street front would be attached to one wall)
    template <class F> static void Beside(const Links& l, int i, F f) { On(l, i, f); Each(l.near1, l.nears, i, f); Each(l.first, l.holds, i, f); Each(l.by1, l.bys, i, f); Each(l.first2, l.beside, i, f); Each(l.kin1, l.kin, i, f); Each(l.load1, l.load, i, f); Each(l.post1, l.posts, i, f); if (i < (int)l.other.size() && l.other[i]) f(l.other[i]); }
    static bool Part(const CutObj& o) { return (o.flags & (kBuild | kFrame)) != 0; }   // of a building or a scaffold
    int Counts(const Links& l, int i) const { return Part(l.obj[i]) ? (int)ground.size() : right; }   // so many places of ground may give it a reason
    static bool Storey(const Links& l, int i, V3 feet) { return Part(l.obj[i]) || l.span[i].low > feet.z + kLow; }   // what is no part of a building belongs to the storeys over him only when it begins over his head
    // One step from what hides: what it holds
    void Held(const Links& l, bool gaps)
    {
        int i = 0; const auto with = [&](int j) { if (j <= 0 || j >= l.n || j == i || !(is[j] & kCut)) return; is[j] |= kNeed; if (!gaps || is[j] & (kHides | kTight) || Close(l, i, j)) is[j] |= kTight; }; const auto same = [&](int j) { if (j > 0 && j < l.n && is[j] & kCut) is[j] |= kNeed | kTight; };
        for (int k : l.live) if (is[k] & kHides) { i = k; is[i] |= kNeed | kTight; On(l, i, with); if (i < (int)l.frameOf.size() && l.frameOf[i] >= 0) Each(l.firstF, l.frames, l.frameOf[i], same); } for (const auto& e : l.twins) { if (is[e.first] & kHides) same(e.second); if (is[e.second] & kHides) same(e.first); }
        for (int k : l.live) if (l.obj[k].flags & kMoves && is[k] & kCut) Each(l.kin1, l.kin, k, [&](int j) { if (j > 0 && j < l.n && is[j] & kHides) same(k); });   // a door, by what it is hung in
    }
    bool Rooms(const Links& l, int i, V3 cam) const { int n = 0; for (const V3& g : room) n += Covers(l, i, g, cam); return n && n >= kLittle * room.size(); }   // it stands before so much of the room he is in
    // From what stands on the landscape, over all that is not away(j), from one that holds to what it holds. What no such way leads to with everything there stands by itself
    std::function<float(int i)> ends; std::function<bool(int i, V3 m)> away;   // if known: the height at which i is cut (kNone: not at one height); is the place m of i not drawn any more. Otherwise guessed from the share
    float Rest(const Links& l, int i) const { if (off[i] < kPartly) return kNone; const float h = ends ? ends(i) : kNone; return h < kNone ? h + 8 : off[i] <= kOff ? l.span[i].low + (1 - off[i]) * (l.top[i] - l.span[i].low) + kGap : kNone; }   // of one cut in part the lower part is there still, and holds what it reaches
    enum Way { kFirst, kDue, kNow }; template <class F> void Flood(const Links& l, std::vector<char>& on, Way way, F away)
    {
        on.assign(l.n, 0); todo.clear(); for (int i : l.live) if ((l.is[i] & Links::kGround || (way != kFirst && !based[i])) && !away(i)) { on[i] = 1; todo.push_back(i); }
        while (!todo.empty()) { const int i = todo.back(); todo.pop_back(); const float rest = way == kNow || (way == kDue && is[i] & (kNeed | kMeant)) ? Rest(l, i) : kNone; Each(l.first, l.holds, i, [&](int j) { if (j > 0 && j < l.n && !on[j] && l.is[j] & Links::kHere && !away(j) && l.span[j].low <= rest) { on[j] = 1; todo.push_back(j); } }); }
    }
    // Links knows one or two things that hold a thing, not all it lies on: does it lie on something that is still drawn? Five short lines down from it
    bool Rests(const Links& l, int i) const { return On_(l, i) >= 0; }
    int On_(const Links& l, int i) const   // what it lies on: 0 the landscape, -1 nothing
    {
        const auto& b = l.ball[i]; const float z = l.span[i].low, rx = Reach(l.obj[i], { 1, 0, 0 }) * 0.6f, ry = Reach(l.obj[i], { 0, 1, 0 }) * 0.6f; if (z - l.soil[i] < 24) return 0; const V3 to[5] = { { b.mid.x, b.mid.y, z }, { b.mid.x - rx, b.mid.y - ry, z }, { b.mid.x + rx, b.mid.y - ry, z }, { b.mid.x - rx, b.mid.y + ry, z }, { b.mid.x + rx, b.mid.y + ry, z } };
        for (int j : l.live) { if (j == i || !Solid(l, j) || off[j] > kOff || (based[j] && !firm[j])) continue; const auto& c = l.ball[j]; const V3 d = c.mid - to[0]; const float r = c.r + b.r + 24; if (Dot(d, d) > r * r) continue; const float rest = Rest(l, j); for (const V3& p : to) if (Stops(l, j, p + V3{ 0, 0, 10 }, p - V3{ 0, 0, 24 }, [&](V3 m) { return away ? away(j, m) : m.z > rest; })) return j; } return -1;
    }
    // ... carried from below, so that it need not go with what it leans on. A flat thing on edge (a door leaf, a poster, ivy, a pipe up a wall) is not, though it stands on the ground
    bool Carried(const Links& l, int i) const { const CutObj& o = l.obj[i]; return !(o.flags & kMoves) && !(std::min({ o.half[0], o.half[1], o.half[2] }) < 20 && l.span[i].high - l.span[i].low > 100) && Rests(l, i); }
    int House(const Links& l, int i) const { int h = l.house[i]; if (!h) Each(l.by1, l.bys, i, [&](int j) { if (!h && j > 0 && j < l.n) h = l.house[j]; }); if (!h) Each(l.first2, l.beside, i, [&](int j) { if (!h && j > 0 && j < l.n) h = l.house[j]; }); return h; }   // which building: of a small part, that of what holds it
    // On how many sides of the panel i something is missing(j) and nothing else is. Its sides: to either end of its own axes, not of the one along which it is thin. Of a floor only other floors count, of a wall only walls
    static bool Panel(const Links& l, int i) { const CutObj& o = l.obj[i]; return l.is[i] & Links::kPiece && o.flags & kBuild && !(o.flags & (kFrame | kMoves | kNever)) && 2 * std::max({ o.half[0], o.half[1], o.half[2] }) <= kScrap; }
    template <class F> static int Sides(const Links& l, int i, F missing)
    {
        const CutObj& o = l.obj[i]; const float most = std::max({ o.half[0], o.half[1], o.half[2] }); int open = 0, shut = 0;
        const auto one = [&](int j) { if (j <= 0 || j >= l.n || j == i || !(l.is[j] & Links::kPiece) || !(l.obj[j].flags & kBuild) || (l.is[i] ^ l.is[j]) & Links::kFlat) return; int side = -1; float least = kNone; const V3 d = Of(l.obj[j].mid) - Of(o.mid); for (int k = 0; k < 3; ++k) { if (o.half[k] < most * 0.25f) continue; const float a = Dot(d, Of(o.axis[k])), in = o.half[k] + Reach(l.obj[j], Of(o.axis[k])) - std::fabs(a); if (in < std::max(40.f, o.half[k] * 0.35f) && in < least) { least = in; side = 1 << (2 * k + (a > 0)); } } if (side > 0) (missing(j) ? open : shut) |= side; };
        Each(l.near1, l.nears, i, one); Each(l.first, l.holds, i, one); Each(l.by1, l.bys, i, one); int n = 0; for (open &= ~shut; open; open &= open - 1) ++n; return n;
    }
    // share(i): how much of the thing i is not drawn any more, 0 to 1; -1 - so much: the same for one outside the picture (it is not judged, but may hold something). body: places on him. Ground and Inside first
    template <class F> void Count(const Links& l, F share, const std::vector<V3>& body, V3 feet, V3 cam, bool gaps)
    {
        if (of != &l || number != l.number || (int)based.size() != l.n) { of = &l; number = l.number; close_.clear(); off.assign(l.n, 0); Flood(l, based, kFirst, [](int) { return false; }); } is.assign(l.n, 0); cls.assign(l.n, kClasses); alone.clear(); small_.clear(); under.clear(); into.clear(); loose.clear(); loft.clear(); crumb.clear(); sliced.clear(); bare.clear(); near_.clear(); off.assign(l.n, 0); hiding = slight = apart = meant = partly = 0; memset(count, 0, sizeof count); live = (int)l.live.size(); std::vector<int> gone, some;
        for (int i : l.live) { const float s = share(i); off[i] = Wire(l.obj[i]) || l.obj[i].flags & kNever ? 0 : s < 0 ? -1 - s : s; cls[i] = Wire(l.obj[i]) ? kUnknown : l.obj[i].flags & kNever ? kNeverCut : s < 0 ? kOutside : s < kPartly ? kStays : s <= kOff ? kPart : kClasses; if (cls[i] == kClasses || cls[i] == kPart) { is[i] |= kCut; some.push_back(i); } if (cls[i] == kClasses) { is[i] |= kGone; gone.push_back(i); } }
        std::vector<V3> all = body; all.insert(all.end(), ground.begin(), ground.end()); all.insert(all.end(), room.begin(), room.end()); if (!all.empty()) { const Beam beam(all, cam);
        for (int i : some) { const bool less = SmallOrLow(l, i, feet); if (less) is[i] |= kSmall; const bool open = cls[i] == kPart && !(ends && ends(i) < kNone); if (less || l.top[i] <= feet.z + kUnder || !beam.Near(l.ball[i])) { if (open && !less) sliced.push_back(i); continue; } int him = 0, land = 0; for (const V3& p : body) if (Covers(l, i, p, cam)) { ++him; break; } const int may = Counts(l, i); if (!him) for (int k = 0; k < may; ++k) land += Covers(l, i, ground[k], cam); const bool much = him || (land && land >= kLittle * may) || Rooms(l, i, cam); if (!much && open) sliced.push_back(i); if (!land && !much) continue; is[i] |= kHides; if (is[i] & kGone) { ++hiding; slight += !him && land < kLittle * may; } if (l.house[i]) near_.insert(l.house[i]); } }
        Held(l, gaps);
        if (inside) { todo.clear(); for (int i : l.live) if (l.house[i] && own.count(l.house[i]) && Storey(l, i, feet) && l.top[i] > feet.z + kUnder && (is[i] & kCut || cls[i] == kOutside)) { is[i] |= kMeant; todo.push_back(i); }   // outside the picture too: things in it may stand on them
            while (!todo.empty()) { const int i = todo.back(); todo.pop_back(); const auto with = [&](int j) { if (j > 0 && j < l.n && is[j] & kCut && !(is[j] & kMeant) && Storey(l, j, feet) && l.top[j] > feet.z + kUnder) { is[j] |= kMeant; todo.push_back(j); } }; On(l, i, with); Each(l.first, l.holds, i, with); } }   // of his own building all it holds, by whatever way
        Flood(l, firm, kNow, [&](int j) { return off[j] > kOff; }); carried.assign(l.n, 0); for (int i : gone) carried[i] = is[i] & kNeed && !(is[i] & kHides) && l.frameOf[i] < 0 && Carried(l, i);
        for (int i : gone) { if (l.top[i] <= feet.z + kUnder) { if (l.frameOf[i] >= 0 && is[i] & kNeed) cls[i] = kFeet; else { cls[i] = kBelow; under.push_back(i); } continue; } if (l.span[i].low < feet.z - kInto) into.push_back(i); if (is[i] & kNeed && !carried[i]) { cls[i] = is[i] & kHides ? kHider : kHeldBy; if (gaps && !(is[i] & kTight)) loose.push_back(i); } else if (is[i] & kMeant) { cls[i] = kOwn; ++meant; } else if (Part(l.obj[i])) { const int h = House(l, i); if (h && near_.count(h)) cls[i] = kWith; } }
        // The second pass, until nothing more comes of it. right_: gone, and with a need. (Outside the picture nothing is judged: there it counts as if it had stayed)
        const auto right_ = [&](int j) { return is[j] & kGone && cls[j] >= kHider && cls[j] <= kScraps; }; for (bool more = true; more;) { more = false; Flood(l, due, kDue, right_); for (int i : gone) if (cls[i] == kClasses && !due[i]) { cls[i] = kUnheld; is[i] |= kLate; more = true; } if (more) continue; for (int i : gone) if (cls[i] == kClasses && Panel(l, i) && Sides(l, i, right_) >= 2) { cls[i] = kScraps; is[i] |= kLate; more = true; } }
        for (int i : gone) if (cls[i] == kClasses) { bool held = l.is[i] & Links::kGround || !based[i]; Each(l.by1, l.bys, i, [&](int j) { held = held || (j > 0 && j < l.n && firm[j] && l.span[i].low <= Rest(l, j)); }); if (!held) { cls[i] = kFollows; continue; } cls[i] = kFault; alone.push_back(i); apart += Apart(l, i); if (is[i] & kSmall) small_.push_back(i); }
        for (int i : l.live) if (cls[i] == kStays || cls[i] == kPart) { partly += cls[i] == kPart && !(is[i] & (kNeed | kMeant)); if (based[i] && !firm[i] && !Rests(l, i)) loft.push_back(i); else if (cls[i] == kStays && Panel(l, i) && Sides(l, i, [&](int j) { return off[j] > kOff; }) >= 2) crumb.push_back(i); }
        for (int i : l.live) if (cls[i] < kClasses) ++count[cls[i]];
    }
    void Count(const Links& l, const std::vector<int>& gone, const std::vector<V3>& body, V3 feet, V3 cam) { std::vector<char> g(l.n, 0); for (int i : gone) if (i > 0 && i < l.n) g[i] = 1; Count(l, [&](int i) { return g[i] ? 1.f : 0.f; }, body, feet, cam, true); }   // with nothing but a list of what is gone
    bool Apart(const Links& l, int i) const { return !l.house[i] || !near_.count(l.house[i]); }
    // ---- why a fault went, as far as the shapes tell (after Count)
    enum Cause : unsigned char { kSmallHides, kSmallNot, kCarried, kNearGround, kTouches, kSecond, kFarGround, kNothing, kCauses };
    static const char* Of_(int c) { static const char* const n[] = { "small or low, though it hides him or ground that counts", "small or low, hides nothing", "attached, but something that stays carries it from below", "no part of a building, hides only ground 120 to 400 away", "only touches one that hides", "held by or touching only what goes with another", "hides only ground 400 to 1000 away", "hides nothing that counts" }; return n[c]; }
    int Why(const Links& l, int i, const std::vector<V3>& body, V3 cam) const
    {
        const auto any = [&](const std::vector<V3>& p, int from = 0, int to = 1 << 30) { for (int k = from; k < to && k < (int)p.size(); ++k) if (Stops(l, i, p[k], cam, Whole)) return true; return false; }; const int may = Counts(l, i); if (carried[i]) return kCarried; if (is[i] & kSmall) return any(body) || any(ground, 0, may) ? kSmallHides : kSmallNot; if (any(ground, may)) return kNearGround;
        bool first = false, second = false; Beside(l, i, [&](int j) { if (j > 0 && j < l.n && is[j] & kCut) { first = first || is[j] & kHides; second = second || is[j] & (kNeed | kLate); } }); return first ? kTouches : second ? kSecond : any(farther) ? kFarGround : kNothing;
    }
    // ---- the other side: how much of some places one sees, of 1. cut(i, m): the place m of the thing i is not drawn
    template <class F> float Seen(const Links& l, const std::vector<V3>& p, V3 cam, F cut) const
    {
        if (p.empty()) return 1; const Beam beam(p, cam); std::vector<char> hid(p.size(), 0); for (int i : l.live) if (Solid(l, i) && beam.Near(l.ball[i])) for (size_t k = 0; k < p.size(); ++k) if (!hid[k]) hid[k] = Stops(l, i, p[k], cam, [&](V3 m) { return cut(i, m); }); int n = 0; for (char h : hid) n += !h; return (float)n / p.size();
    }
};
}   // namespace objplan
