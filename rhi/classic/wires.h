// What a hanging wire is fastened to ("classic cut 6"). The game knows no more of a wire than a ball round it; the plugin files say where its two ends are (objsrc.h). Which thing holds an end is asked here, by
// the things' own triangles: a wire hangs from a hook on a wall, and the box of a scaffold or of a leaning pole near by holds the same place without touching it.
#pragma once
#include "objplan.h"
namespace objplan {
static const float kEnd[] = { 3, 6, 12, 24, 48 };   // how near a thing must come to a wire's end, in steps: the first step at which anything does decides
// Does the thing come as near as `r` to this place (each way along its own axes)
inline bool Near(const CutObj& o, const Shape& s, const V3& p, float r)
{
    const V3 d = p - Of(o.mid); float at[3]; for (int k = 0; k < 3; ++k) { at[k] = Dot(d, Of(o.axis[k])); if (std::fabs(at[k]) > o.half[k] + r) return false; }
    float lo[3], hi[3]; if (s.form) { for (int k = 0; k < 3; ++k) { const float u = o.half[k] > 0.01f ? CutForm::kOne / o.half[k] : 0; lo[k] = (at[k] - r) * u; hi[k] = (at[k] + r) * u; if (!u) { lo[k] = -1; hi[k] = 1; } } return s.form->In(lo, hi); }
    int a[3], b[3]; for (int k = 0; k < 3; ++k) { const float u = o.half[k] > 0.01f ? 4 / o.half[k] : 0; a[k] = std::max(0, std::min(7, (int)std::floor((at[k] - r) * u + 4))); b[k] = std::max(0, std::min(7, (int)std::floor((at[k] + r) * u + 4))); }
    for (int z = a[2]; z <= b[2]; ++z) for (int y = a[1]; y <= b[1]; ++y) for (int x = a[0]; x <= b[0]; ++x) if (s.At(x, y, z)) return true; return false;
}
// The thing that holds a wire's end: the nearest by its shape, of several as near the smallest. When nothing comes near: the smallest building whose box has the place in it (a house in one model, its hook a
// part of a wall that is drawn elsewhere). 0: none that is known. step: which of kEnd, or their number
inline int Holder(const Links& l, const V3& p, int* step = nullptr)
{
    enum { kSteps = sizeof kEnd / sizeof *kEnd }; const float most = kEnd[kSteps - 1]; int best = 0, at = kSteps, in = 0; float least = kNone, tight = kNone; for (size_t k = 0; k < l.live.size(); ++k) { const float x = p.x - l.bx[k], y = p.y - l.by[k], z = p.z - l.bz[k], r = l.br[k] + most * 1.8f; if (x * x + y * y + z * z > r * r) continue; const int i = l.live[k]; const CutObj& o = l.obj[i]; const float v = (o.half[0] + 4) * (o.half[1] + 4) * (o.half[2] + 4);
        for (int s = 0; s <= at && s < kSteps; ++s) { if (s == at && v >= least) break; if (!Near(o, l.shape[i], p, kEnd[s])) continue; best = i; at = s; least = v; break; }
        if (o.flags & kBuild && v < tight) { const V3 d = p - Of(o.mid); bool all = true; for (int q = 0; q < 3 && all; ++q) all = std::fabs(Dot(d, Of(o.axis[q]))) < o.half[q] + 24; if (all) { tight = v; in = i; } } }
    if (step) *step = at; return best ? best : in;
}
}
