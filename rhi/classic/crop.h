// What stays of a house that is drawn up to a line (housecut.h), from plan to plan: how the line comes and goes. Part of objplan.h.
// No Windows, no game: tested by objplan_test.cpp, and against the shader (cut.hlsli, F4CutBelow) by objid\rows_test.cpp.
#pragma once
#include "housecut.h"
#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>
namespace objplan {
struct Crop
{
    struct One { int i; unsigned born; }; std::vector<One> all; std::vector<housecut::Side> sides, old, next; housecut::Row row[housecut::kRows], before[housecut::kRows]; int n = 0, m = 0; float glide = 1; bool waits = false; float eye[3] = {}, feet[3] = {}, sink = 0; bool leaves = false, seen = false; std::vector<unsigned char> is; unsigned turns = 0; float turn = 0;   /* how often it went over to other walls, and how far the last time */
    static constexpr float kDeep = 1500, kPace = 6000;   // sink: the line lies so much lower than it is to: it rises when what is to stay had gone already, and sinks when the house goes as a whole; else the part over the line just fades. is: by number, for the card
    // sides: the walls whose line counts; old: those before them, as long as the line glides from there (glide: 0 at the old one, 1 there); next, waits: the plan has other walls already: they come when it has arrived
    bool Moves() const { return glide < 1 || sink > 0; }   // it is on its way: else it lies at its walls, and only they move in the picture
    bool Is(int i) const { return i < (int)is.size() && is[i]; }
    float Ends(float x, float y) const { if (!n) return -1e30f; const float h = housecut::Ends(row, n, eye, x, y); return (m ? h + (housecut::Ends(before, m, eye, x, y) - h) * (1 - glide) : h) - sink; }   // so high over the ground of the world stays what is in `all`
    float There(float x, float y) const { return n ? housecut::Ends(row, n, eye, x, y) : -1e30f; }   // where it goes
    void Now(const float* feet_, const float* eye_) { memcpy(feet, feet_, 12); memcpy(eye, eye_, 12); seen = true; }   // in every frame, before Step: the plane goes with the eye, not with the plans
    // crops, sides: what the newest plan says; fresh: it is a new one. born(i): the birth of number i in that plan's connections; there(i, born): it is still the same thing. goes(i): the plan wants it gone; share(i): 0 it stands, 255 gone
    template <class B, class T, class G, class S> void Step(const std::vector<int>& crops, const std::vector<housecut::Side>& sides_, bool fresh, float dt, const B& born, const T& there, const G& goes, const S& share)
    {
        if (fresh)
        {
            const bool some = !crops.empty() && !sides_.empty(); if (some) { leaves = false; if (all.empty()) { sides = sides_; old.clear(); glide = 1; waits = false; } else { next = sides_; waits = true; } }
            std::vector<One> next; if (some) for (int i : crops) next.push_back({ i, born(i) }); std::vector<unsigned char> to(is.size(), 0); const auto put = [&](int i) { if (i >= (int)to.size()) to.resize(i + 1 + i / 2, 0); to[i] = 1; }; for (const One& o : next) put(o.i);
            if (some && all.empty()) { sink = 0; for (const One& o : next) if (share(o.i) > 127) { sink = kDeep; break; } }   // the house was gone: what is to stay of it comes up from below
            bool whole = false; for (const One& o : all) if (there(o.i, o.born) && !(o.i < (int)to.size() && to[o.i])) { if (goes(o.i)) { if (some) continue; whole = true; } next.push_back(o); put(o.i); }   // it comes back: as it was until it is there. It goes as a whole, and no other house has a line: the line sinks
            if (whole) leaves = true; all.swap(next);
        }
        const float step = kPace * dt; sink = leaves ? std::min(kDeep, sink + step) : std::max(0.f, sink - step);
        all.erase(std::remove_if(all.begin(), all.end(), [&](const One& o) { return !there(o.i, o.born) || (goes(o.i) ? leaves && sink >= kDeep : !share(o.i)); }), all.end());
        std::fill(is.begin(), is.end(), (unsigned char)0); for (const One& o : all) { if (o.i >= (int)is.size()) is.resize(o.i + 1 + o.i / 2, 0); is[o.i] = 1; }
        if (all.empty()) { n = m = 0; sink = 0; leaves = waits = false; glide = 1; sides.clear(); old.clear(); return; } if (!seen) { n = m = 0; return; }
        if (glide < 1) { glide = std::min(1.f, glide + dt * 4); if (glide >= 1) old.clear(); }
        if (waits && glide >= 1) { waits = false; housecut::Row to[housecut::kRows]; const int k = housecut::Rows(next, feet, eye, to), had = housecut::Rows(sides, feet, eye, row); float off = 0; if (k && had) for (int q = 0; q < 25; ++q) { const float x = feet[0] + (q % 5 - 2) * 300, y = feet[1] + (q / 5 - 2) * 300; off = std::max(off, std::fabs(housecut::Ends(to, k, eye, x, y) - housecut::Ends(row, had, eye, x, y))); } if (k) { if (off > 6) { old = sides; glide = 0; ++turns; turn = off; } sides = next; } }   // (no wall at all: the line stays where it was)
        n = housecut::Rows(sides, feet, eye, row); m = old.empty() ? 0 : housecut::Rows(old, feet, eye, before);
    }
};
// Word for word what the pixels do with it. row: three numbers a plane, from his feet: n of them, from the fifth on m of the line it comes from, of which there is `was` left; p: from his feet
inline bool Below(const float (*row)[4], unsigned n, unsigned m, float was, float x, float y, float z)
{
    if (!n) return false; float h = 1e9f; for (unsigned k = 0; k < n; ++k) h = std::min(h, row[k][0] * x + row[k][1] * y + row[k][2]); if (!m) return z <= h;
    float g = 1e9f; for (unsigned k = 0; k < m; ++k) g = std::min(g, row[4 + k][0] * x + row[4 + k][1] * y + row[4 + k][2]); return z <= h + (g - h) * was;
}
// The planes as the card gets them: eye: from his feet
inline int CropRows(const std::vector<housecut::Side>& sides, const float* feet, const float* eye, float sink, float (*to)[4])
{
    housecut::Row row[housecut::kRows]; const float at[3] = { feet[0] + eye[0], feet[1] + eye[1], feet[2] + eye[2] }; const int n = housecut::Rows(sides, feet, at, row); for (int k = 0; k < n; ++k) { to[k][0] = row[k].x; to[k][1] = row[k].y; to[k][2] = eye[2] - row[k].x * eye[0] - row[k].y * eye[1] - sink; to[k][3] = 0; } return n;
}
}   // namespace objplan
