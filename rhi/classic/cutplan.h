// Which part of the houses between the camera and the player's surroundings is cut away, and how low (docs\classic\DESIGN.md, section 3).
// No Windows, no game: tested by cutplan_test.cpp. A worker thread runs Make(); world.inl and sections.inl fill in what it needs.
//
// The play space is the ground within kPlay of the player that he can walk to, everybody else in a fight, and the place under the pointer while aiming.
// A line of sight goes up from each of its places to the camera; the lowest one over a cell is what a house there may not reach over. A house is
// cut at the next lower of evenly spaced heights, so its edge is level. What is beside the play space is never touched, whatever it hangs together with.
//
// The map made here is turned with the camera: its first axis goes across the picture, its second towards the camera. A cut therefore ends at a
// plane that is upright and straight in the picture. The cells are fixed to the world as long as the camera's heading is the same.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>
namespace cutplan {
enum { N = 64, M = 128, kAhead = 96 };   // N: cells of 64 units of the world's map, a side; M: cells of 32 of this one; kAhead: that many of them lie on the camera's side
static const float kPlay = 700, kNone = 1e9f, kCell = 32;   // kPlay: how far round the player the ground is to be seen (F4RHI_CLASSIC_PLAY)
static const float kDeep = 1400;                            // ... and towards the camera, where the ground is seen so much aslant that this is as far in the picture
static const float kBehind = 160;                           // ... and behind him, away from the camera: what stands there hides nothing that matters
static const float kStep = 128;                             // the heights a house is cut at are this far apart (half a storey)
static const float kHangs = 300;                            // what is this far over a floor one can walk on hangs there (a bridge, a crane): no piece of it is left in the air under the line
static const float kAir = 600;                              // over open ground everything higher than this goes as well, where it is over the line: cables, arms of cranes, pipes the rays from above missed
static const float kEggPieces = 440, kEggInside = 190;     // whole pieces: only what stands before this much round the player goes; and while he is inside a building
static const float kAirPieces = 480;                        // the same for whole pieces: over the lamp posts, under the awnings and cables between the houses
static const float kRail = 56, kHouse = 240, kBeforeHim = 140, kSlack = 48;   // never lower over the street than a railing; what is lower than kHouse is no house (right in front of the player: kBeforeHim); a roof may reach this far over the line
// The soft ways: an egg round the player in the picture (soft 1), or every piece of a house that meets it as a whole (soft 2). A piece is what hangs together at about the same height of roof
static const float kEgg = 720, kEggHigh = 0.61f, kEggEdge = 0.3f;   // half its width, its height by its width, and the share of its radius over which its edge thins out
static const float kEggAhead = 90, kEggBehind = 110, kEggSmall = 230;   // its middle is so far on the camera's side of him, it reaches so far behind that; the half width of one for somebody else
static const float kStump = 32;                             // so high over the street round it, or over its own ground floor, a piece is cut, in one height: a wall ends in one line, and no floor is cut
static const float kPiece = 110;                            // a step in the roofs higher than this parts two pieces
enum Soft : unsigned char { kStays, kGoes, kMeets, kBack }; // of a cell: kGoes: may go, kMeets: and is seen before the egg; kBack: stays beside one that goes, and its walls' insides are seen
enum Kind : unsigned char { kPlain, kRoom, kShell, kShellFlat, kShellAll, kBesideShell, kBesideFlat, kBesideAll, kFar };   // cut.hlsli reads these: kRoom: a room one can walk in; kShell and on: an empty house, drawn solid black inside; kBeside...: the part of one that stays whole; kFar: nothing is known of what stands there: along the line of sight, by the shader itself
struct In {
    int x0, y0;                                             // the world's map: its first cell, in cells of 64
    float top[N * N], floor[N * N], ceil[N * N], under[N * N][3]; unsigned char known[N * N], land[N * N], own[N * N];   // the highest thing over a cell, and whether that is the ground; ceil: the lowest thing over its floor, under: the next ones above that, from below; own: a house the player is in, which has a rule of its own
    unsigned char walk[M * M], play[M * M];                 // cells of 32: one can stand there; he can get there without a long way round
    float feet[3], anchor[2], toEye[2], eyeAlong, eyeUp;    // anchor: the middle of the play space, which follows the player in steps; toEye: level, towards the camera, length 1; the camera from the feet
    float reach, step; bool lean, him;                      // lean: heights follow the line of sight instead of steps; him: the player is there (not a view moved away from him)
    float more[24][3]; int mores;                           // other places to be seen: feet of fighters, the place under the pointer
    int soft;                                               // 0 cut in sections, 1 an egg, 2 whole pieces
    int farX, farY; float farTop[N * N]; unsigned char farIs[N * N], gone[N * N];   // the same highest things in cells of 128, for whole pieces beyond the map: 0 not known, 1 a house, 2 the ground; gone: in cells of the map: what whole pieces have taken away already
    bool inside;                                            // he is inside a building in the open world (own): that is opened as an interior is, not by this plan, which only looks after its neighbours
    float storey;                                           // the height from which everything of that building goes (inside), one for all of it
};
struct Out {
    float toEye[2]; int a0, b0; bool lean;                  // this map's first cell, in cells of 32 along its own axes
    float level[M * M]; unsigned char kind[M * M];          // everything over level goes, kNone: nothing; for kBeside... it is the height up to which the inside is black
    unsigned char soft[M * M]; int softly; unsigned char light[N * N];   // for the soft ways: Soft, and which of them; light: how much of the even light a place gets, of 15, in cells of 64 of this map
    float floor[N * N], sink, middle, half; int cuts, sources;            // sink: carried back to the player at the slope of his own line to the camera, the lowest line of sight passes this far under his feet; middle, half: across the picture, nothing is cut farther than half from middle, less towards the camera, where the lines of sight meet
};
inline float Across(const float* e, float x, float y) { return x * e[1] - y * e[0]; }
inline float Along(const float* e, float x, float y) { return x * e[0] + y * e[1]; }
inline void World(const float* e, float a, float b, float& x, float& y) { x = a * e[1] + b * e[0]; y = -a * e[0] + b * e[1]; }
// The street's height under every cell of the world's map, carried on under the houses, from the player outward (see Streets in world.inl)
inline void Street(const In& in, float* g)
{
    std::vector<int> order; order.reserve(N * N); std::vector<unsigned char> seen(N * N, 0); const int px = (int)std::floor(in.feet[0] / 64) - in.x0, py = (int)std::floor(in.feet[1] / 64) - in.y0, s = std::min(N - 1, std::max(0, py)) * N + std::min(N - 1, std::max(0, px));
    g[s] = in.feet[2]; seen[s] = 1; order.push_back(s);
    for (size_t i = 0; i < order.size(); ++i) { const int c = order[i], x = c % N, y = c / N, nb[4] = { x ? c - 1 : -1, x < N - 1 ? c + 1 : -1, y ? c - N : -1, y < N - 1 ? c + N : -1 };
        for (int o : nb) if (o >= 0 && !seen[o]) { seen[o] = 1; order.push_back(o); const float dx = (o % N - px) * 64.f, dy = (o / N - py) * 64.f, most = 60 + 0.35f * std::sqrt(dx * dx + dy * dy); g[o] = in.known[o] && in.land[o] ? in.top[o] : in.floor[o] < g[c] + 48 && in.floor[o] < in.feet[2] + most ? in.floor[o] : g[c]; } }
}
// Joined cells for which same(a, b) holds, each group handed to use(group)
template <class Is, class Same, class Use> inline void Groups(Is is, Same same, Use use)
{
    std::vector<unsigned char> seen(M * M, 0); std::vector<int> part; for (int s = 0; s < M * M; ++s) if (!seen[s] && is(s)) { part.assign(1, s); seen[s] = 1;
        for (size_t i = 0; i < part.size(); ++i) { const int c = part[i], a = c % M, b = c / M, nb[4] = { a ? c - 1 : -1, a < M - 1 ? c + 1 : -1, b ? c - M : -1, b < M - 1 ? c + M : -1 }; for (int o : nb) if (o >= 0 && !seen[o] && is(o) && same(c, o)) { seen[o] = 1; part.push_back(o); } } use(part); }
}
template <class F> inline void Beside(int c, F f) { const int a = c % M, b = c / M; if (a) f(c - 1); if (a < M - 1) f(c + 1); if (b) f(c - M); if (b < M - 1) f(c + M); }
// Whether a house over this place (across and towards the camera from the player's feet) is seen before the egg round `z` over his feet, half as wide as `half`
inline float Edge(const In& in, float du, float ds, float half, float z)   // so high over the feet the egg begins over this place
{
    const float up = in.eyeUp - z, d = std::sqrt(in.eyeAlong * in.eyeAlong + up * up), k = 1 - ds / in.eyeAlong; if (k < 0.05f || ds < 0) return 1e9f; const float x = du / (k * half * 0.85f); if (x * x >= 1) return 1e9f;
    return z + ds * up / in.eyeAlong - half * kEggHigh * 0.85f * std::sqrt(1 - x * x) * k * d / in.eyeAlong;
}
inline bool Meets(const In& in, float du, float ds, float high, float half, float z) { const float low = Edge(in, du, ds, half, z); return low < 1e8f && high > low; }
inline void Make(const In& in, Out& out)
{
    // Whole pieces: first what the egg would take; at the end that goes as well, whole, so that nothing is left standing which the egg would hide
    static thread_local In one; static thread_local Out egg; const bool both = in.soft == 2; if (both) { one = in; one.soft = 1; Make(one, egg); }
    const float* const e = in.toEye; out.toEye[0] = e[0]; out.toEye[1] = e[1]; out.lean = in.lean; const float ua = Across(e, in.anchor[0], in.anchor[1]), uf = Across(e, in.feet[0], in.feet[1]), sf = Along(e, in.feet[0], in.feet[1]);
    out.a0 = (int)std::floor(ua / kCell) - M / 2; out.b0 = (int)std::floor(Along(e, in.anchor[0], in.anchor[1]) / kCell) - (M - kAhead);
    static thread_local float street[N * N], rail[M * M], top[M * M], ground[M * M], line[M * M], wide[M * M], hang[M * M], under[M * M]; static thread_local unsigned char house[M * M], near_[M * M], flat[M * M], open[M * M], gone[M * M], stand[M * M], known[M * M], own[M * M], room[M * M], shell[M * M], from[M * M], far_[M * M]; memset(far_, 0, sizeof far_); Street(in, street);
    for (float& h : hang) h = kNone; memset(from, 0, sizeof from); memset(room, 0, sizeof room); out.sources = 0;
    for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) {
        const int c = b * M + a; const float u = (out.a0 + a + 0.5f) * kCell, s = (out.b0 + b + 0.5f) * kCell; float x, y; World(e, u, s, x, y);
        const int fx = (int)std::floor(x / 32) - in.x0 * 2, fy = (int)std::floor(y / 32) - in.y0 * 2; const bool on = fx >= 0 && fy >= 0 && fx < M && fy < M; const int i = on ? fy / 2 * N + fx / 2 : -1, f = on ? fy * M + fx : -1;
        known[c] = on && in.known[i]; own[c] = on && in.own[i]; top[c] = known[c] ? in.top[i] : -kNone; const bool stands = on && in.walk[f] != 0;
        ground[c] = !on ? in.feet[2] : std::fabs(in.floor[i] - in.feet[2]) < 200 && (stands || top[c] > in.floor[i] + 120) ? std::max(street[i], in.floor[i]) : street[i];   // (a raised square has its own height; a roof one can walk on is no street)
        gone[c] = on && in.soft == 2 && in.gone[i]; bool bare = on && in.land[i] != 0; stand[c] = open[c] = 0; if (in.soft == 2 && !known[c]) { const int p = (int)std::floor(x / 128) - in.farX, q = (int)std::floor(y / 128) - in.farY; if (p >= 0 && q >= 0 && p < N && q < N && in.farIs[q * N + p]) { known[c] = 1; own[c] = 0; bare = in.farIs[q * N + p] == 2; top[c] = in.farTop[q * N + p]; } }
        const float high = known[c] && !bare && !own[c] ? top[c] - ground[c] : 0, du = u - uf, ds = s - sf;
        house[c] = high > kHouse || (in.him && high > kBeforeHim && std::fabs(du) < 130 && ds > -32 && ds < 640); if (!on) continue;
        stand[c] = stands; open[c] = stands && in.ceil[i] > in.floor[i] + 300; room[c] = stands && house[c] && top[c] > in.floor[i] + 120; hang[c] = room[c] && in.ceil[i] < kNone && in.ceil[i] > in.floor[i] + kHangs ? in.ceil[i] - 24 : kNone;
        if (in.inside) { if (own[c] && stands && std::fabs(in.floor[i] - in.feet[2]) < 200 && du * du + ds * ds < 1100 * 1100) from[c] = 1; }   // (inside: the whole room is to be seen)
        else if (in.play[f] && stands && std::fabs(in.floor[i] - in.feet[2]) < 200 && ds > -kBehind) { const float dv = s - Along(e, in.anchor[0], in.anchor[1]), dw = u - ua, deep = dv > 0 ? kDeep / kPlay : 1; if (dw * dw + dv * dv / (deep * deep) < in.reach * in.reach) from[c] = 1; }
        if (in.him && du * du + ds * ds < 100 * 100 && (!house[c] || du * du + ds * ds < 40 * 40)) from[c] = 1;
        out.sources += from[c];
    }
    // The lowest line of sight over each cell, column by column towards the camera
    for (int a = 0; a < M; ++a) { const float u = (out.a0 + a + 0.5f) * kCell; float h[2] = { kNone, kNone }, rise[2] = {}; for (int b = 0; b < M; ++b) {   // [0]: from the ground round the player, [1]: from fighters and the pointer
        const int c = b * M + a; const float s = (out.b0 + b + 0.5f) * kCell; for (int w = 0; w < 2; ++w) if (h[w] < kNone) h[w] += rise[w] * kCell; auto place = [&](int w, float z) { const float away = std::max(300.f, in.eyeAlong - (s - sf)); if (z + 20 < h[w]) { h[w] = z + 20; rise[w] = std::max(0.15f, (in.eyeUp - (z - in.feet[2])) / away); } };
        if (from[c]) place(0, std::max(in.feet[2] - 200, std::min(in.feet[2] + 200, ground[c])));
        for (int k = 0; k < in.mores; ++k) { const float du = u - Across(e, in.more[k][0], in.more[k][1]), ds = s - Along(e, in.more[k][0], in.more[k][1]); if (du * du + ds * ds < 90 * 90) place(1, in.more[k][2]); }
        const bool behind = s < sf - 8; if (behind && house[c]) h[0] = kNone;   // what stands behind him is never opened: the ground it hides is not play space
        line[c] = behind ? h[1] : std::min(h[0], h[1]); } }
    for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) { float h = kNone; for (int k = std::max(0, a - 2); k <= std::min(M - 1, a + 2); ++k) h = std::min(h, line[b * M + k]); wide[b * M + a] = h; }   // (two cells wider: navigation meshes end a little before walls)
    // The heights: what reaches over the line is cut at the next lower step
    for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) { float g = kNone; for (int k = std::max(0, b - 4); k <= std::min(M - 1, b + 4); k += 2) for (int j = std::max(0, a - 4); j <= std::min(M - 1, a + 4); j += 2) g = std::min(g, ground[k * M + j]); const int c = b * M + a; rail[c] = std::max(std::floor((g + kRail + 8) / 16) * 16, std::ceil((ground[c] + kRail / 2) / 16) * 16); }   // the street hardly slopes: one height for a stretch of wall
    float* const L = out.level; auto low = [&](int c) { return rail[c]; };
    out.middle = ua; out.half = in.reach; out.sink = 1; out.softly = in.soft; for (int b = 0; b < N; ++b) for (int a = 0; a < N; ++a) { float x, y; World(e, (out.a0 + 2 * a + 1) * kCell, (out.b0 + 2 * b + 1) * kCell, x, y); const int i = (int)std::floor(x / 64) - in.x0, k = (int)std::floor(y / 64) - in.y0; out.floor[b * N + a] = i >= 0 && k >= 0 && i < N && k < N ? in.floor[k * N + i] : in.feet[2]; }
    const float half = in.inside ? kEggInside : in.soft == 2 ? kEggPieces : kEgg;
    if (in.soft) {
        static thread_local unsigned char rest[M * M]; unsigned char* const S = out.soft; memset(S, kStays, M * M); memset(rest, 0, sizeof rest);   // rest: of the building he is inside
        out.cuts = 0; auto du = [&](int c) { return (out.a0 + c % M + 0.5f) * kCell - uf; }; auto ds = [&](int c) { return (out.b0 + c / M + 0.5f) * kCell - sf; };
        auto meets = [&](int c, float more = 1) { if (in.him && Meets(in, du(c), ds(c), top[c] - in.feet[2], half * more, 60)) return true; for (int k = 0; k < in.mores; ++k) { const float mu = Across(e, in.more[k][0], in.more[k][1]) - uf, ms = Along(e, in.more[k][0], in.more[k][1]) - sf; if (Meets(in, du(c) - mu, ds(c) - ms, top[c] - in.more[k][2], kEggSmall * more, 60)) return true; } return false; };
        auto may = [&](int c) { return house[c] && known[c] && !own[c]; };
        for (int c = 0; c < M * M; ++c) { L[c] = kNone; out.kind[c] = kPlain; if (!known[c] && !own[c] && ds(c) > 0 && (in.soft == 1 || (in.inside ? wide[c] < kNone : Meets(in, du(c), ds(c), kNone, half, 60)))) { L[c] = in.inside ? std::max(wide[c], ground[c] + 60) : ground[c] + 60; S[c] = in.soft == 1 ? kGoes : kMeets; } }
        if (in.soft == 1) { for (int c = 0; c < M * M; ++c) if (may(c) && ds(c) > -16 && wide[c] < kNone && top[c] > wide[c] + kSlack) S[c] = meets(c) ? kMeets : kGoes; }
        else {
            static thread_local int piece[M * M]; for (int& p : piece) p = -1; std::vector<std::vector<int>> all; Groups(may, [&](int a, int b) { return std::fabs(top[a] - top[b]) < kPiece; }, [&](const std::vector<int>& p) { for (int c : p) piece[c] = (int)all.size(); all.push_back(p); });
            for (int turn = 0; turn < 3; ++turn) for (size_t i = 0; i < all.size(); ++i) { if (all[i].empty() || all[i].size() > 40) continue; std::vector<int> touch(all.size(), 0); int best = -1; for (int c : all[i]) Beside(c, [&](int o) { const int p = piece[o]; if (p >= 0 && p != (int)i && (++touch[p], best < 0 || touch[p] > touch[best])) best = p; }); if (best < 0) continue; if (in.inside) { int up_ = -1; for (size_t p = 0; p < all.size(); ++p) if (touch[p] > 1 && top[all[p][0]] > top[all[i][0]] && (up_ < 0 || touch[p] > touch[up_])) up_ = (int)p; if (up_ >= 0) best = up_; } /* (the corner of a tower: with the tower, not with the scaffold before it) */ for (int c : all[i]) { piece[c] = best; all[best].push_back(c); } all[i].clear(); }   // (a chimney, a dormer, the edge of a roof: with what it stands on)
            auto his = [&](const std::vector<int>& p) { int touch = 0; for (int c : p) { const int x = c % M, y = c / M; bool at = false; for (int k = std::max(0, y - 2); k <= std::min(M - 1, y + 2) && !at; ++k) for (int j = std::max(0, x - 2); j <= std::min(M - 1, x + 2) && !at; ++j) at = own[k * M + j] != 0; touch += at; } return touch * 4 > (int)p.size() || touch > 60; };   // the rest of the building he is in: along much of it
            for (const std::vector<int>& p : all) { int n = 0, away = 0; for (int c : p) away += gone[c]; const bool is = away * 2 > (int)p.size(); for (int c : p) n += ds(c) > 0 && (meets(c, is ? 1.12f : 1) || (in.inside && wide[c] < kNone && top[c] > wide[c] + (is ? 0 : kSlack))); if (in.inside && his(p)) { for (int c : p) rest[c] = 1; continue; } if (n < (is ? 4 : in.inside ? 6 : 10)) continue; for (int c : p) if (ds(c) > -16 || (open[c] && ds(c) > -1100)) S[c] = kMeets; }   // (what hangs over open ground goes also behind him: a rest of it would be left in the air)
            // Small rests at what goes (an edge of its roof, a cable, a scrap of its wall) go with it, also behind him: they would hang in the air
            for (int turn = 0; turn < 2; ++turn) { static thread_local unsigned char was[M * M]; memcpy(was, S, sizeof was); Groups([&](int c) { return may(c) && !was[c]; }, [](int, int) { return true; }, [&](const std::vector<int>& p) { if (p.size() > 90) return; if (in.inside && his(p)) { for (int c : p) rest[c] = 1; return; } for (int c : p) { const int a = c % M, b = c / M; for (int k = std::max(0, b - 3); k <= std::min(M - 1, b + 3); ++k) for (int j = std::max(0, a - 3); j <= std::min(M - 1, a + 3); ++j) if (was[k * M + j] && house[k * M + j]) { for (int o : p) S[o] = kMeets; return; } } }); }
            if (in.inside) {
                // The other parts of what goes, of another height (a tower that grows narrower), go with it: no strip of it stays
                for (int turn = 0; turn < 3; ++turn) for (const std::vector<int>& p : all) { if (p.empty() || p.size() > 220 || rest[p[0]]) continue; int away = 0, touch = 0; for (int c : p) { bool at = false; Beside(c, [&](int o) { at = at || (S[o] && house[o] && known[o] && !rest[o] && piece[o] != piece[c]); }); touch += at; away += S[c] != 0; } if (away * 2 > (int)p.size() || touch < 4 || touch * 12 < (int)p.size()) continue; for (int c : p) if (ds(c) > -16) S[c] = kMeets; }
                // and what is shut in by his own building (a part of its roof of another height) belongs to that
                for (const std::vector<int>& p : all) { if (p.empty() || p.size() > 400 || rest[p[0]]) continue; int edge = 0, touch = 0; for (int c : p) { bool out_ = false, at = false; Beside(c, [&](int o) { if (piece[o] != piece[c]) { out_ = true; at = at || rest[o] || own[o]; } }); edge += out_; touch += at; } if (touch * 5 > edge * 3) for (int c : p) { rest[c] = 1; S[c] = kStays; } }
                // The rest of his own building is cut at his storey's height, all of it: one flat height, as in an interior, not the slope of the line of sight (a wall would be cut to a saw)
                for (int c = 0; c < M * M; ++c) if (rest[c]) { if (top[c] > in.storey) { S[c] = kMeets; L[c] = in.storey; out.kind[c] = open[c] ? kPlain : kRoom; ++out.cuts; } else rest[c] = 0; }
            }
        }
        // One height for all that hangs together: a little over the street round it, by the higher parts of that, so that no paving is cut
        Groups([&](int c) { return house[c] && S[c] && !rest[c]; }, [](int, int) { return true; }, [&](const std::vector<int>& p) {
            std::vector<float> g; for (int c : p) { const int a = c % M, b = c / M; if (a < 3 || b < 3 || a > M - 4 || b > M - 4) continue; for (int o : { c - 3, c + 3, c - 3 * M, c + 3 * M }) if (!house[o] && known[o]) g.push_back(ground[o]); } if (g.empty()) for (int c : p) g.push_back(ground[c]); std::sort(g.begin(), g.end()); float one = g[g.size() * 17 / 20]; const bool steep = one - g[g.size() * 3 / 20] > 130; const float street_ = one;
            g.clear(); for (int c : p) if (room[c] && ground[c] < street_ + 170) g.push_back(ground[c]); if (g.size() > 11) { std::sort(g.begin(), g.end()); one = std::max(one, g[g.size() * 9 / 10]); }
            for (int c : p) { const float at = std::ceil((steep ? rail[c] - kRail + kStump : one + kStump) / 8) * 8; L[c] = ground[c] + 10 > at ? std::ceil((ground[c] + kStump) / 32) * 32 : at; out.kind[c] = open[c] ? kPlain : kRoom; ++out.cuts; } });
        // What reaches out of a wall goes with it; over open ground cables do. Where what goes ends, one sees the insides of what stays
        { static thread_local unsigned char was[M * M]; memcpy(was, S, sizeof was); for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) { const int c = b * M + a; if ((house[c] && (S[c] || in.soft == 2 || ds(c) < -16)) || own[c] || !known[c]) continue; unsigned char to = 0; bool next = false; float at = kNone; for (int k = std::max(0, b - 2); k <= std::min(M - 1, b + 2); ++k) for (int j = std::max(0, a - 2); j <= std::min(M - 1, a + 2); ++j) if (house[k * M + j] && was[k * M + j]) { to = std::max(to, was[k * M + j]); at = std::min(at, L[k * M + j]); next = next || (std::abs(k - b) < 2 && std::abs(j - a) < 2); }
            if (to) { S[c] = to; L[c] = next || house[c] || top[c] < ground[c] + 40 || top[c] > ground[c] + 200 ? std::max(at, stand[c] ? ground[c] + kStump : -kNone) : std::max(at, top[c] + 8); } /* (a car beside the wall stays) */ else if (ds(c) > 40 && !house[c] && wide[c] < kNone && !(in.inside && b + 2 < M && ((own[c + M] && ground[c] < ground[c + M] - 100) || (own[c + 2 * M] && ground[c] < ground[c + 2 * M] - 100)))) {   /* (not the back wall of his own room where it stands over water or a drop) */ S[c] = in.soft == 1 ? kGoes : kMeets; L[c] = in.inside ? std::max(wide[c], ground[c] + 140) : ground[c] + (in.soft == 1 ? kAir : kAirPieces); } } }
        // Edges of roofs that no ray met reach a little farther, and wires hang there, lamp posts lean: what a ray has not met goes; and ground shut in by what goes (a shaft, a yard, a hole in the roof) belongs to it: there is no light either
        for (int c = 0; c < M * M; ++c) near_[c] = 99; for (int c = 0; c < M * M; ++c) if (house[c] && S[c] && !open[c]) near_[c] = 0; static thread_local unsigned char mine[M * M]; memcpy(mine, rest, sizeof mine);   // mine: beside his own building, whose walls stay up to his storey
        for (int turn = 1; turn <= 5; ++turn) for (int c = 0; c < M * M; ++c) if (near_[c] == turn - 1) Beside(c, [&](int o) { if (near_[o] == 99 && !house[o]) { near_[o] = (unsigned char)turn; mine[o] = mine[c]; } });
        if (in.soft == 2) for (int c = 0; c < M * M; ++c) if (near_[c] > 0 && near_[c] < 99 && !house[c] && known[c] && !own[c] && (!S[c] || S[c] == kGoes)) { S[c] = kMeets; L[c] = mine[c] ? in.storey : std::max(ground[c] + kStump, top[c] < ground[c] + (near_[c] <= 3 && !stand[c] ? 140 : kHouse) ? top[c] + 16 : -kNone); }   // (right beside it only what is as low as a car stays: scaffolds, pipes and stairs belong to it)
        if (in.soft == 2) { static thread_local unsigned char past[M * M]; for (int c = 0; c < M * M; ++c) past[c] = house[c] && S[c] && !open[c] && !rest[c]; for (int turn = 0; turn < 12; ++turn) { static thread_local unsigned char was[M * M]; memcpy(was, past, sizeof was); for (int c = 0; c < M * M; ++c) if (was[c]) Beside(c, [&](int o) { if (!past[o] && !known[o] && !own[o] && ds(o) > 0) past[o] = (unsigned char)(turn + 2); }); } for (int c = 0; c < M * M; ++c) if (past[c] && !known[c]) { bool his_ = false; if (S[c]) { const int x = c % M, y = c / M; for (int k = std::max(0, y - 3); k <= std::min(M - 1, y + 3); ++k) for (int j = std::max(0, x - 3); j <= std::min(M - 1, x + 3); ++j) his_ = his_ || own[k * M + j] || rest[k * M + j]; } if (!S[c] || (in.inside && past[c] <= 5 && !his_)) { S[c] = kMeets; L[c] = std::min(L[c], ground[c] + 60); } } }   // where the map ends beside what goes: the rest of it
        static thread_local unsigned char shut[M * M]; memset(shut, 0, sizeof shut); for (int way = 0; way < 4; ++way) for (int k = 0; k < M; ++k) { int d = 99; for (int j = 0; j < M; ++j) { const int q = way & 1 ? M - 1 - j : j, c = way & 2 ? q * M + k : k * M + q; if (house[c] && S[c]) d = 0; else if (++d <= 12) shut[c] |= 1 << way; } }
        for (int c = 0; c < M * M; ++c) if (!house[c] && known[c] && !own[c] && !stand[c] && shut[c] == 15) { if (!S[c]) { S[c] = in.soft == 1 ? kGoes : kMeets; L[c] = std::max(ground[c], top[c]) + kHouse; } near_[c] = 0; }
        // Over open ground between two parts that go: a beam or a roof the rays went past, wires
        if (in.soft == 2) for (int c = 0; c < M * M; ++c) if (!house[c] && known[c] && !own[c] && near_[c] == 99 && ds(c) > 0 && ((shut[c] & 3) == 3 || (shut[c] & 12) == 12)) { S[c] = kMeets; L[c] = std::max(ground[c] + 150, top[c] < ground[c] + kHouse ? top[c] + 16 : -kNone); }
        if (both && in.him && !in.inside) for (int c = 0; c < M * M; ++c) if (!house[c] && known[c] && !own[c] && (egg.soft[c] == kGoes || egg.soft[c] == kMeets)) {
            const float low_ = std::max(egg.level[c], in.feet[2] + Edge(in, du(c), ds(c), half, 60)); if (low_ > in.feet[2] + 3000 || ((S[c] == kGoes || S[c] == kMeets) && L[c] <= low_)) continue; if (S[c] == kGoes || S[c] == kMeets || top[c] > low_ + 24) { S[c] = kMeets; L[c] = low_; } }
        // Over a house that stays because it is lower than the line of sight, or hardly reaches over it: what the map does not know of (signs, tubes, cables on its roof) and is in the way goes all the same
        if (in.soft == 2 && in.him && !in.inside) for (int c = 0; c < M * M; ++c) if (may(c) && !S[c]) { const float low_ = Edge(in, du(c), ds(c), half * 2, 60); if (low_ < 1e8f) { S[c] = kMeets; L[c] = std::max(in.feet[2] + low_, top[c] + 24); } }
        // The light: whole where a house stood, less and less over five cells round it, so that no edge of it is seen
        for (int c = 0; c < M * M; ++c) if (S[c] == kGoes || S[c] == kMeets || near_[c] == 99 || own[c]) continue; else { S[c] = in.soft == 1 ? kGoes : kMeets; L[c] = ground[c] + kAir; }
        // What lies flat inside an empty house is its ground: nothing tells how high it is, so the shader keeps it (bit 4 of the light)
        for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) { const int c = b * M + a; bool in_ = house[c] && S[c] && !rest[c] && !stand[c] && a > 1 && b > 1 && a < M - 2 && b < M - 2; for (int k = -2; in_ && k <= 2; ++k) in_ = house[c + k] && house[c + k * M] && !room[c + k] && !room[c + k * M]; flat[c] = in_; }
        for (int b = 0; b < N; ++b) for (int a = 0; a < N; ++a) { static const float part[6] = { 1, 1, 0.8f, 0.55f, 0.3f, 0.12f }; float l = 0; for (int k = 0; k < 4; ++k) { const int c = (2 * b + k / 2) * M + 2 * a + k % 2; if (near_[c] < 6 && !open[c]) l += part[near_[c]]; } int f = 0; for (int k = 0; k < 4; ++k) f += flat[(2 * b + k / 2) * M + 2 * a + k % 2]; out.light[b * N + a] = (unsigned char)((int)(l * 15 / 4 + 0.5f) | (f > 1 ? 16 : 0)); }
        for (int way = 0; way < 4; ++way) for (int k = 0; k < M; ++k) { int d = 99; for (int j = 0; j < M; ++j) { const int q = way & 1 ? M - 1 - j : j, c = way & 2 ? q * M + k : k * M + q; if (house[c] && (S[c] == kGoes || S[c] == kMeets)) d = 0; else if (++d <= 16 && house[c] && S[c] == kStays) S[c] = kBack; } }
        return;
    }
    for (int c = 0; c < M * M; ++c) { L[c] = kNone; if (wide[c] >= kNone) continue; if (!known[c]) { if (!own[c] && c / M >= M - kAhead) { L[c] = std::max(wide[c], ground[c] + 60); far_[c] = 1; } continue; } if (house[c] && top[c] > wide[c] + kSlack) L[c] = std::max(low(c), in.lean ? wide[c] : std::floor(wide[c] / in.step) * in.step); }
    for (int turn = 0; turn < 5; ++turn) { static thread_local float was[M * M]; memcpy(was, hang, sizeof was); for (int c = 0; c < M * M; ++c) if (house[c] && was[c] >= kNone) Beside(c, [&](int o) { if (was[o] < kNone && std::fabs(top[o] - top[c]) < 120) hang[c] = std::min(hang[c], was[o]); }); }   // (its edges, over what one cannot walk on)
    for (int c = 0; c < M * M; ++c) if (L[c] < kNone && hang[c] < L[c]) L[c] = std::max(low(c), hang[c]);
    // Under a floor or the belly of something that hangs, not through it: else a slab or a beam is left in the air
    for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) { const int c = b * M + a; under[c] = kNone; if (!house[c] || L[c] >= kNone) continue; float x, y; World(e, (out.a0 + a + 0.5f) * kCell, (out.b0 + b + 0.5f) * kCell, x, y); const int i = ((int)std::floor(y / 64) - in.y0) * N + (int)std::floor(x / 64) - in.x0;
        for (int k = 0; k < 4; ++k) { const float u = k ? in.under[i][k - 1] : in.ceil[i]; if (u < L[c] && L[c] - u < 160 && u > ground[c] + 100) under[c] = std::floor((u - 24) / 16) * 16; } }
    for (int turn = 0; turn < 2; ++turn) { static thread_local float was[M * M]; memcpy(was, under, sizeof was); for (int c = 0; c < M * M; ++c) if (house[c] && was[c] >= kNone) Beside(c, [&](int o) { if (was[o] < kNone && std::fabs(top[o] - top[c]) < 120) under[c] = std::min(under[c], was[o]); }); }
    for (int c = 0; c < M * M; ++c) if (L[c] < kNone && under[c] < L[c]) L[c] = std::max(low(c), under[c]);
    // No scraps: a small cut is none, unless it is before the player; a small rest of a house inside the play space's width goes with what it stands at; a small stretch of another height takes its neighbour's
    auto cut = [&](int c) { return house[c] && L[c] < kNone; };
    Groups(cut, [](int, int) { return true; }, [&](const std::vector<int>& p) { if (p.size() >= 40) return; for (int c : p) if (std::fabs((out.a0 + c % M + 0.5f) * kCell - uf) < 130 || (p.size() >= 8 && top[c] > ground[c] + 600)) return; for (int c : p) L[c] = kNone; });
    Groups([&](int c) { return house[c] && L[c] >= kNone && wide[c] < kNone; }, [](int, int) { return true; }, [&](const std::vector<int>& p) { if (p.size() > 100) return; float to = kNone; for (int c : p) Beside(c, [&](int o) { if (cut(o)) to = std::min(to, L[o]); }); if (to < kNone) for (int c : p) L[c] = std::max(to, low(c)); });
    if (!in.lean) for (int turn = 0; turn < 2; ++turn) Groups(cut, [&](int a, int b) { return L[a] == L[b]; }, [&](const std::vector<int>& p) { if (p.size() > 48) return; float to = kNone; for (int c : p) Beside(c, [&](int o) { if (cut(o) && L[o] != L[p[0]]) to = std::min(to, L[o]); }); if (to < kNone) for (int c : p) L[c] = std::max(to, low(c)); });
    // Cornices and signs reach out of a wall: two cells round a cut are cut with it, as far as the play space is wide
    { static thread_local float was[M * M]; memcpy(was, L, sizeof was); for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) { const int c = b * M + a; if (house[c] || own[c] || wide[c] >= kNone) continue; if (known[c]) L[c] = std::max(wide[c], ground[c] + kAir); float to = kNone, next = kNone; for (int k = std::max(0, b - 2); k <= std::min(M - 1, b + 2); ++k) for (int j = std::max(0, a - 2); j <= std::min(M - 1, a + 2); ++j) if (house[k * M + j]) { to = std::min(to, was[k * M + j]); if (std::abs(k - b) < 2 && std::abs(j - a) < 2) next = std::min(next, was[k * M + j]); } if (next >= kNone) to = std::max(to, ground[c] + 140); /* (a car beside a low wall keeps its roof) */ if (to < kNone) L[c] = std::min(L[c], std::max(to, ground[c] + kRail)); } }
    // What a cut shows. A room has a floor one can walk on, three cells round that belong to it; all else in a house is an empty shell and is drawn solid
    for (int c = 0; c < M * M; ++c) { shell[c] = house[c]; out.kind[c] = far_[c] ? kFar : kPlain; }
    for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) if (room[b * M + a]) for (int k = std::max(0, b - 3); k <= std::min(M - 1, b + 3); ++k) for (int j = std::max(0, a - 3); j <= std::min(M - 1, a + 3); ++j) shell[k * M + j] = 0;
    auto is = [&](int a, int b) { return a >= 0 && b >= 0 && a < M && b < M && shell[b * M + a]; }; out.cuts = 0;
    for (int b = 0; b < M; ++b) {
        int near_[M]; float high[M]; for (int way = 0; way < 2; ++way) { int d = 99; float t = 0; for (int k = 0; k < M; ++k) { const int a = way ? M - 1 - k : k, c = b * M + a; if (cut(c)) { t = d ? top[c] : std::max(t, top[c]); d = 0; } else ++d; if (!way || d < near_[a]) { near_[a] = d; high[a] = t; } } }
        for (int a = 0; a < M; ++a) { const int c = b * M + a; if (cut(c)) { ++out.cuts; if (!shell[c]) { out.kind[c] = kRoom; continue; } } else if (!house[c] || (wide[c] >= kNone && (!shell[c] || near_[a] > 12))) continue;
            const int was_ = !cut(c) && wide[c] < kNone;   // a house that is lower than the line: only what is far over its roof goes, as over open ground
            bool flat = true; for (int k = -2; flat && k <= 2; ++k) flat = is(a + k, b) && is(a, b + k); bool all = flat && is(a, b + 3) && is(a, b + 4); for (int k = 0; all && k <= 4; ++k) all = is(a - 2, b + k) && is(a - 1, b + k) && is(a + 1, b + k) && is(a + 2, b + k);
            out.kind[c] = (unsigned char)((cut(c) ? kShell : kBesideShell) + (all ? 2 : flat ? 1 : 0)); if (!cut(c)) L[c] = std::min(top[c], high[a]) - 30; if (was_ == 1) { L[c] = std::max(wide[c], std::max(top[c] + 100, ground[c] + kAir)); out.kind[c] = (unsigned char)(!shell[c] ? kPlain : kShell + (all ? 2 : flat ? 1 : 0)); } }
    }
    out.middle = ua; out.half = in.reach; for (int k = 0; k < in.mores; ++k) out.half = std::max(out.half, std::fabs(Across(e, in.more[k][0], in.more[k][1]) - ua) + 90); out.half += 40;
    { const float slope = in.eyeUp / in.eyeAlong; out.sink = 1; for (int a = 0; a < M; ++a) { const int c = (M - 1) * M + a; if (wide[c] < kNone) out.sink = std::max(out.sink, slope * ((out.b0 + M - 0.5f) * kCell - sf) - (wide[c] - in.feet[2])); } }
    for (int b = 0; b < N; ++b) for (int a = 0; a < N; ++a) { float x, y; World(e, (out.a0 + 2 * a + 1) * kCell, (out.b0 + 2 * b + 1) * kCell, x, y); const int i = (int)std::floor(x / 64) - in.x0, k = (int)std::floor(y / 64) - in.y0; out.floor[b * N + a] = i >= 0 && k >= 0 && i < N && k < N ? in.floor[k * N + i] : in.feet[2]; }
}
// "classic cut 6": the even light where buildings go by their objects, in cells of 32 of the plan's map, of 15. The plan's own light (Out::light) follows the plan's houses: none under a hole in a roof, none behind him, and so
// squares of dark on a lit floor and black walls at the far end of an opened room. This follows what really goes.
//   is: 1: something that goes stands or hangs there; house: a part of a building stands or hangs there, over his height, gone or not; plan: Out::light; whole: how much an opened place gets (15; little in his own room)
// An opened place is where something goes over a house, and what is shut in by that (a hole in its roof). From there the light is carried on away from the camera, under the roof that stays, as deep as the house is: what the
// camera sees through the opening. It gets weaker on the way, down to four tenths. Outside it ends within three cells.
inline void Even(const unsigned char* is, const unsigned char* house, const unsigned char* plan, int whole, unsigned char* out)
{
    enum { kShut = 14, kDeep_ = 40, kDoor = 5 }; static thread_local unsigned char shut[M * M]; static thread_local float lit[M * M], to[M * M]; memset(shut, 0, sizeof shut);
    for (int way = 0; way < 4; ++way) for (int k = 0; k < M; ++k) { int d = 99; for (int j = 0; j < M; ++j) { const int q = way & 1 ? M - 1 - j : j, c = way & 2 ? q * M + k : k * M + q; if (is[c] == 1 && house[c]) d = 0; else if (++d <= kShut) shut[c] |= 1 << way; } }
    for (int c = 0; c < M * M; ++c) lit[c] = is[c] == 1 && (house[c] || shut[c] == 15) ? (float)whole : shut[c] == 15 ? whole * 0.999f : 0.f;
    // carried on, from the row nearer to the camera; the lines of sight lie almost beside each other, so it hardly spreads. Only from an opening as wide as a door and more: a branch that goes at the corner of a neighbour opens nothing
    static const float kStep_ = 0.08f, kHalf = 0.4f; static thread_local unsigned char deep[M * M], from[M * M]; for (int c = 0; c < M * M; ++c) deep[c] = lit[c] > 0 ? 0 : 255;
    for (int b = 0; b < M; ++b) for (int a = 0, run = 0; a <= M; ++a) { const bool on = a < M && !deep[b * M + a]; if (on) { ++run; continue; } for (int k = a - run; k < a; ++k) from[b * M + k] = run < kDoor ? 255 : 0; if (a < M) from[b * M + a] = 255; run = 0; }
    for (int b = M - 2; b >= 0; --b) for (int a = 0; a < M; ++a) { const int c = b * M + a, side = b & 3 ? 0 : 1; if (!deep[c] || !house[c]) continue; int d = 255; for (int j = std::max(0, a - side); j <= std::min(M - 1, a + side); ++j) d = std::min(d, from[c + M - a + j] + 1); if (d > kDeep_) continue; deep[c] = from[c] = (unsigned char)d; lit[c] = std::max(lit[c], whole * std::max(kHalf, 1 - kStep_ * d) * std::min(1.f, (kDeep_ - d) / 6.f)); }
    for (int turn = 0; turn < 3; ++turn) { memcpy(to, lit, sizeof to); for (int c = 0; c < M * M; ++c) if (!deep[c]) continue; else Beside(c, [&](int o) { to[c] = std::max(to[c], lit[o] - whole * 0.3f); }); memcpy(lit, to, sizeof lit); }   // its edge, one cell a turn
    for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) { const int c = b * M + a; float v = lit[c]; if (is[c] == 1) v = std::max(v, (float)(plan[b / 2 * N + a / 2] & 15)); out[c] = a < 2 || b < 2 || a > M - 3 || b > M - 3 ? 0 : (unsigned char)std::min(15.f, v + 0.5f); }   // (nothing at the edge of the map: the shader carries its last cells on)
}
}   // namespace cutplan
