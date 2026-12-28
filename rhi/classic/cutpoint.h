// Whose is a place that a ray through the game's collision has met, and is that still drawn? The arrow, the things under it and who can be seen ask the game's collision, which knows nothing of the cutaway. The map of heights
// says it for what the map cuts (hexmove.inl, CutAway); with "classic cut 6" whole objects go, and the map need not say so. No game in it (needless_test.cpp).
#pragma once
#include "objplan.h"
namespace objplan {
// p: the place; way: the ray's direction, one unit long; off(i): is object i taken away from the picture at p. -1: something that is drawn is there; 1: only things that are taken away; 0: nothing we know of.
// The collision is plainer than what is drawn, so a little before and behind p counts, and if nothing is there, somewhat more, but then only for what is taken away
template <class Off> int WhoseAt(const Links& l, V3 p, V3 way, const Off& off)
{
    for (const float reach : { 14.f, 28.f }) { int found = 0; const V3 from = p - way * reach, all = way * (2 * reach);
        for (int i : l.live) {
            const auto& b = l.ball[i]; const V3 d = p - b.mid; const float r = b.r + reach; if (Dot(d, d) > r * r) continue; const CutObj& o = l.obj[i]; float a[3], w[3]; bool in = true; const V3 rel = from - Of(o.mid);
            for (int k = 0; k < 3; ++k) { a[k] = Dot(rel, Of(o.axis[k])); w[k] = Dot(all, Of(o.axis[k])); const float m = a[k] + w[k] / 2; in = in && std::fabs(m) <= o.half[k] + reach; } if (!in || (reach > 14 && !off(i))) continue;
            const Shape& s = l.shape[i]; bool meets = false; if (s.form) { CutObj q = o; for (float& h : q.half) h = std::max(h, 0.5f); meets = Planner::Lines(q, *s.form, a, w, 0, 1, [](float) { return true; }); }
            else { int c[3]; for (int k = 0; k < 3; ++k) c[k] = std::clamp((int)std::floor(((a[k] + w[k] / 2) / std::max(o.half[k], 0.5f) + 1) * 4), 0, 7); meets = s.At(c[0], c[1], c[2]); }
            if (!meets) continue; if (!off(i)) return -1; found = 1; }
        if (found) return found; }
    return 0;
}
}
