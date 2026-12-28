// How high each wall of a building stands in the frame that is drawn, and the same as rows of the constant block for the pixels (cut.hlsli, F4CutLine). wallline.h says what a plan wants; this eases from plan to plan and packs.
// No Windows, no game: tested by objplan_test.cpp, and against the shader by objid\rows_test.cpp.
#pragma once
#include "wallline.h"
#include <cstdint>
#include <cstring>
#include <functional>
namespace wallrows {
using namespace wallline;
enum { kHeads = 160, kValleyAt = kHeads, kFirst = kHeads + 2, kRows = 800 };   // the block: headers, one an object (the first one: the valley and nothing else, for all that have no more), the valley, then the walls: four rows each, two when it stands whole
static const uint32_t kAll = 65535; static const float kNothing = -1e6f, kFull = 1e6f;
inline uint32_t Bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

struct Heights
{
    struct Row { Line l; Hold h; bool leaves = false; };   // leaves: the plan asks for this wall no more: it goes to what the rest of the object has there
    struct One { int i = 0, slot = -1; unsigned born = 0; bool valley = false, sinks = false, still = false; float sink = 0, high = 0; std::vector<Row> row; };   // still: it comes back: as it was until it is there. sink: so much lower than the valley what is in no wall still ends; sinks: on the way down, then the valley counts no more. high: its top
    struct Asked { int i; unsigned born; float high; bool gone; const Answer* a; };   // gone: nothing of it over its rest was seen just now. high: its top. In the order of how near they are
    std::vector<One> all; Valley v, to, plan; float off = 0, deeper = 0; Site now; bool seen = false, any = false; unsigned char taken[kHeads] = {}; int left = 0;   // v: the valley as it is now; to: where it goes. plan: as the last plan had it, off, deeper: how much farther across and lower that is than the one straight before him (it is made as wide as his room). now: where he and the lens are in this frame (Now), seen: that is known; left: things that found no room

    float Other(const One& o, float x, float y, float rest) const { return o.valley ? std::max(rest, std::min(v.At(x, y), o.high) - o.sink) : rest; }
    float Top(const One& o, float x, float y, float rest) const   // of the world. rest: how high what is in no wall ends without the valley
    {
        float top = -kWhole; for (const Row& r : o.row) { const Wall& w = r.l.w; const float a = Along(w, x, y); if (std::fabs(Across(w, x, y)) > w.half + 2 || a < w.from - 2 || a > w.to + 2) continue; if (Whole(r)) return kFull; const int n = Nodes(w) - 1; const float u = std::clamp((a - w.from) / (w.to - w.from) * n, 0.f, (float)n); const int i = std::min((int)u, n - 1); top = std::max(top, r.h.shown[i] + (r.h.shown[i + 1] - r.h.shown[i]) * (u - i)); }
        return top > -kWhole ? top : Other(o, x, y, rest);
    }
    const One* Find(int i) const { for (const One& o : all) if (o.i == i) return &o; return nullptr; }

    // A new plan. rest: of a thing, as Top takes it, as it is now
    void Now(const float* feet, const float* lens) { now.feet = { feet[0], feet[1], feet[2] }; now.lens = { lens[0], lens[1], lens[2] }; seen = true; }   // before Step, in every frame: the valley goes with him, not with the plans
    void Say(const std::vector<Asked>& ask, const Valley& valley, const Valley& bay, const std::function<float(int)>& rest)
    {
        bool uses = false; for (const One& o : all) uses = uses || o.valley; plan = to = valley; off = valley.d - bay.d; deeper = valley.base - bay.base; if (seen) Follow(); if (!any || !uses) { v = to; mid = off; any = true; } std::vector<One> now; now.reserve(ask.size());
        for (const Asked& q : ask)
        {
            const One* was = nullptr; for (const One& o : all) if (o.i == q.i && o.born == q.born) was = &o; One o; o.i = q.i; o.born = q.born; o.high = q.high; if (was) { o.slot = was->slot; o.sink = was->sink; o.valley = was->valley; } const float r = rest(q.i); const auto before = [&](float x, float y) { return was ? Top(*was, x, y, r) : r; };
            if (q.a->valley) { if (!o.valley) { o.valley = true; o.sink = q.gone ? std::max(0.f, o.high - std::max(r, valley.low)) : 0; } } else if (o.valley) { if (q.gone) o.sinks = true; else o.valley = false; }
            for (const Line& l : q.a->line)
            {
                Row n; n.l = l; const Row* old = nullptr; if (was) for (const Row& e : was->row) if (Same(e.l.w, l.w)) old = &e; if (old) n.h = old->h; else { n.h.any = true; const int m = Nodes(l.w); for (int k = 0; k < kNodes; ++k) { const float full = l.w.high + 1; float at = l.whole ? full : std::min(full, l.h[std::min(k, std::max(0, l.nodes - 1))]); if (q.gone) { float x, y; Place(l.w, std::min(k, m - 1), x, y); at = std::clamp(before(x, y), std::min(l.w.low - 1, full), full); } n.h.shown[k] = at; } } o.row.push_back(n);
            }
            if (was && q.gone) for (const Row& e : was->row) { bool stays = false; for (const Row& n : o.row) stays = stays || Same(e.l.w, n.l.w); if (!stays) { o.row.push_back(e); o.row.back().leaves = true; } }
            now.push_back(std::move(o));
        }
        for (One& o : all) { bool there = false; for (const Asked& q : ask) there = there || (q.i == o.i && q.born == o.born); if (there) continue; o.still = false; o.sinks = o.valley; for (Row& r : o.row) r.leaves = true; now.push_back(std::move(o)); } all.swap(now);   // no longer asked about: its walls go to its rest (it comes back: Step's `keep`)
    }
    // Every frame. keep: 0 forget it, 1 go on, 2 as it is: it comes back, and is as it was until it is there
    void Step(float dt, const std::function<float(int)>& rest, const std::function<int(int, unsigned)>& keep)
    {
        const Valley before = v; if (any && seen) { Follow(); v.n[0] = to.n[0]; v.n[1] = to.n[1]; v.along = to.along; v.slope = to.slope; const float k = 1 - std::exp(-12 * dt); mid += (off - mid) * k; v.d = to.d - off + mid; const auto go = [&](float& f, float t) { f += (t - f) * k; if (std::fabs(t - f) < 0.05f) f = t; }; if (std::fabs(to.low - v.low) > 400) { v = to; mid = off; } go(v.half, to.half); go(v.base, to.base); go(v.low, to.low); }
        else if (any) { const float k = 1 - std::exp(-12 * dt); const auto at = [](const Valley& q, float& x, float& y) { x = q.n[0] * q.d - q.n[1] * q.along; y = q.n[1] * q.d + q.n[0] * q.along; }; float x0, y0, x1, y1; at(v, x0, y0); at(to, x1, y1); if (std::hypot(x1 - x0, y1 - y0) > 600 || v.n[0] * to.n[0] + v.n[1] * to.n[1] < -0.5f) v = to; else { x0 += (x1 - x0) * k; y0 += (y1 - y0) * k; float a = v.n[0] + (to.n[0] - v.n[0]) * k, b = v.n[1] + (to.n[1] - v.n[1]) * k; const float l = std::max(1e-3f, std::hypot(a, b)); v.n[0] = a / l; v.n[1] = b / l; v.d = v.n[0] * x0 + v.n[1] * y0; v.along = v.n[0] * y0 - v.n[1] * x0; const auto go = [&](float& f, float t) { f += (t - f) * k; if (std::fabs(t - f) < 0.05f) f = t; }; go(v.half, to.half); go(v.slope, to.slope); go(v.base, to.base); go(v.low, to.low); } }
        // by how much the valley can have risen somewhere in this frame: what sinks sinks by so much more, or its moving edge would show for a moment what is just going
        const auto across = [&](const Valley& q) { return q.d - q.n[0] * now.feet.x - q.n[1] * now.feet.y; }; const auto foot = [&](const Valley& q) { return q.base - q.slope * (q.along - (q.n[0] * now.feet.y - q.n[1] * now.feet.x)); }; const float rose = any ? std::fabs(across(v) - across(before)) + std::fabs(v.half - before.half) + std::max(std::fabs(v.low - before.low), std::fabs(foot(v) - foot(before))) + 1500 * (1 + std::fabs(v.slope)) * std::hypot(v.n[0] - before.n[0], v.n[1] - before.n[1]) : 0;
        for (size_t k = 0; k < all.size(); ++k)
        {
            One& o = all[k]; const int what = keep(o.i, o.born); if (what == 1) { const float r = rest(o.i), pace = std::max(400.f, o.high - to.low) * 4 * dt; if (o.valley) { if (o.sinks) { o.sink += pace + rose; if (o.high - o.sink <= std::max(r, to.low - 400)) { o.valley = o.sinks = false; o.sink = 0; } } else o.sink = std::max(0.f, o.sink - pace); }
                for (size_t q = 0; q < o.row.size(); ++q) { Row& e = o.row[q]; if (!e.leaves) { e.h.Step(e.l, dt); continue; } Line t; t.w = e.l.w; t.nodes = Nodes(t.w); bool there = true; for (int j = 0; j < kNodes; ++j) { float x, y; Place(t.w, std::min(j, t.nodes - 1), x, y); t.h[j] = std::max(t.w.low - 1, Other(o, x, y, r)); there = there && std::fabs(e.h.shown[j] - std::min(t.h[j], t.w.high + 1)) < 1; } e.l.whole = false; e.h.Step(t, dt); if (there) { o.row.erase(o.row.begin() + q--); } } }
            if (what == 0 || (what == 1 && o.row.empty() && !o.valley)) { if (o.slot > 0) taken[o.slot] = 0; all.erase(all.begin() + k--); }
        }
    }
    // What the pixels get: heights over `zero` of the world (the maps' own), places from his feet. slot(i, row): the number of thing i's header; what finds no room is not named. The rows used
    template <class F> int Pack(uint32_t (*row)[4], const float* feet, float zero, const std::function<float(int)>& rest, const F& slot)
    {
        const auto put = [](uint32_t* r, float a, float b, float c, float d) { r[0] = Bits(a); r[1] = Bits(b); r[2] = Bits(c); r[3] = Bits(d); }; left = 0; int used = kFirst; put(row[0], 0, kNothing, 0, kFull); row[0][0] = kFirst;
        put(row[kValleyAt], v.n[0], v.n[1], v.d - v.n[0] * feet[0] - v.n[1] * feet[1], v.half); put(row[kValleyAt + 1], v.along - (v.n[0] * feet[1] - v.n[1] * feet[0]), v.slope, v.low - zero, v.base - zero);
        for (One& o : all)
        {
            const float r = rest(o.i); if (o.row.empty() && o.valley && o.sink <= 0 && !o.sinks && r <= v.low) { if (o.slot > 0) taken[o.slot] = 0; o.slot = 0; slot(o.i, 0); continue; }
            int need = 0; for (const Row& e : o.row) need += Whole(e) ? 2 : 4; if (o.slot <= 0) { o.slot = -1; for (int s = 1; s < kHeads && o.slot < 0; ++s) if (!taken[s]) { o.slot = s; taken[s] = 1; } } if (o.slot < 0 || used + need > kRows) { ++left; continue; } uint32_t* const h = row[o.slot]; put(h, 0, std::max(kNothing, r - zero), o.sink, o.valley ? std::max(1.f, o.high + 1 - zero) : 0); h[0] = (uint32_t)used | (uint32_t)o.row.size() << 16; slot(o.i, o.slot);
            for (int turn = 0; turn < 2; ++turn) for (const Row& e : o.row)   // what stands whole comes first: there a pixel is done
            {
                if (Whole(e) != !turn) continue; const Wall& w = e.l.w; const int n = Nodes(w) - 1; const bool all_ = Whole(e); uint32_t* a = row[used], * b = row[used + 1]; put(a, w.n[0], w.n[1], w.d - w.n[0] * feet[0] - w.n[1] * feet[1], w.half + 2); put(b, w.from - (w.n[0] * feet[1] - w.n[1] * feet[0]), n / std::max(1.f, w.to - w.from), 0, 0); b[2] = (uint32_t)n | (all_ ? 256u : 0u); used += 2; if (all_) continue;
                for (int k = 0; k < kNodes; ++k) { const float g = std::clamp(std::floor(e.h.shown[k] - zero) + 32768, 0.f, 65535.f); uint32_t& u = row[used + k / 8][k / 2 % 4]; u = k & 1 ? u | (uint32_t)g << 16 : (uint32_t)g; } used += 2;
            }
        }
        return used;
    }
    static int Nodes(const Wall& w) { return std::clamp((int)std::ceil((w.to - w.from) / kStep) + 1, 2, (int)kNodes); }   // as wallline::Make has them
    static bool Whole(const Row& r) { if (!r.l.whole || r.leaves) return false; for (float f : r.h.shown) if (f < r.l.w.high) return false; return true; }   // whole and there: then also what stands over the wall
private:
    float mid = 0;   // off, eased
    void Follow() { to = Bay(now); to.d += off; to.base += deeper; to.half = plan.half; }
    static bool Same(const Wall& a, const Wall& b) { return std::fabs(a.d - b.d) < 1 && std::fabs(a.from - b.from) < 1 && std::fabs(a.to - b.to) < 1 && a.n[0] * b.n[0] + a.n[1] * b.n[1] > 0.999f; }
    static void Place(const Wall& w, int k, float& x, float& y) { const float a = w.from + (w.to - w.from) * k / (Nodes(w) - 1); x = w.n[0] * w.d - w.n[1] * a; y = w.n[1] * w.d + w.n[0] * a; }
};
// Word for word what the pixels do with it: how high the thing with this header stands at a place, from his feet, over the maps' zero
inline float Look(const uint32_t (*t)[4], uint32_t head, float x, float y)
{
    const auto f = [](uint32_t u) { float v; memcpy(&v, &u, 4); return v; }; const uint32_t* const a = t[head]; float wall = -1e30f, other = f(a[1]);
    if (a[3]) { const uint32_t *p = t[kValleyAt], *q = t[kValleyAt + 1]; const float across = f(p[0]) * x + f(p[1]) * y - f(p[2]), along = f(p[0]) * y - f(p[1]) * x; other = std::max(other, std::min(std::max(f(q[2]), f(q[3]) + f(q[1]) * (along - f(q[0]))) + std::max(0.f, std::fabs(across) - f(p[3])), f(a[3])) - f(a[2])); }
    uint32_t r = a[0] & 65535; for (uint32_t k = 0; k < a[0] >> 16; ++k)
    {
        const uint32_t *p = t[r], *q = t[r + 1]; const bool whole = (q[2] & 256) != 0; const float n = (float)(q[2] & 255), across = f(p[0]) * x + f(p[1]) * y - f(p[2]), u = (f(p[0]) * y - f(p[1]) * x - f(q[0])) * f(q[1]);
        if (std::fabs(across) <= f(p[3]) && u >= -2 * f(q[1]) && u <= n + 2 * f(q[1])) { if (whole) return 1e6f; { const float e = std::clamp(u, 0.f, n); const uint32_t i = (uint32_t)std::min(e, n - 1); const auto at = [&](uint32_t k) { return (float)(t[r + 2 + k / 8][k / 2 % 4] >> (k & 1) * 16 & 65535) - 32768; }; wall = std::max(wall, at(i) + (at(i + 1) - at(i)) * (e - i)); } } r += whole ? 2 : 4;
    }
    return wall > -1e29f ? wall : other;
}
}   // namespace wallrows
