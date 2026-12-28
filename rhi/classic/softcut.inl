// The soft ways to look past a house (cutplan.h, Soft; cut.hlsli, F4CutSoft; docs\classic\DESIGN.md, section 3). Inside namespace world.
//   F4RHI_CLASSIC_SECTIONS=3, "classic cut 3" : an egg in the picture round the player in which houses before him thin out; 4: every piece of a house that is before that egg thins out as a whole.
//   "classic cutlight N" : light on the ground under a house that is gone, times that in opened rooms ("classic outline light").  "classic cutopen 0|1" (tests): 0: as if nobody were hidden, 2: that ends in 0.15 s.
//   "classic cuteven 0|1" ("classic cut 6"): 1: that light follows what goes (cutplan.h, Even) and is evened out between its cells; 0: as it was, by the plan's houses and in squares.
//   "classic smallroof 0|1" ("classic cut 6"): 1: a small roof over him outdoors (half a platform of a scaffold, an awning) asks for nothing while nothing hides him (as it is at first); 0: it goes, whether it hides him or not.
//   "classic cutarch 0|1" : 1: where the line to the camera runs under a roof, rays tell an arcade from a hollow house, which hides him; 0: both count as an arcade.
//   "classic cutnoise 0|1" (tests): the grain of what thins out is the same in every frame, or another one in each.
// Both open only while something hides him (or somebody in the fight, or the place under the pointer while aiming), and close when he is seen again.
struct Soft { int a = INT_MIN, b = 0; float level = kNone, gone = 0; unsigned char what = 0; bool room = false; double last = -1e9; float glow = 0; unsigned char lit = 0; float even = 0; };   // gone: how much of it; last: when it last was to go. glow, lit ("classic cut 6"): a thing is gone there or near by, eased, and the light the plan gave the place since it began; even: how much of the even light (cutplan.h, Even), eased
static std::vector<Soft> softs; static struct { bool on = false; float e[2] = {}; int a0 = 0, b0 = 0, way = 0; float floor[N * N]; unsigned char light[N * N]; } softPut;
static bool evenOn = true;
static struct Egg { float at[3] = {}, open = 0; double hidden = -1e9; } eggs[8];
static bool slowBack = false;   // "classic cut 6": while he moves, a piece stays gone for two seconds after it was last in the way, so nothing comes back between two steps
static int smallRoof = 1; static void SmallRoof(int v) { smallRoof = v; }
static struct { bool any = false; float level[M * M]; unsigned char roof[M * M]; double hid = -1e9; } goal_;   // the plan as it is to be seen when everything has gone or come: "classic cut 6" takes whole objects by it (objpieces.h)
static const objplan::Answer* (*cellsNow)() = nullptr;   // objects.inl: where objects go, for "classic cut 6"
static float LowFloor() { static float at = 1e9f; const float z = cutaway::wish.feet[2]; if (fabsf(z - at) > 40) at = z; return at + 56; }   // "classic cut 6": nothing is cut lower than this: the floors below him stay whole
static struct { unsigned char on[M * M]; int a0 = 0, b0 = 0; unsigned by = 0; } softWait;   // the map as it was last written: which cells are still on their way to what goes, and the number of the answer whose objects it knows (0: none)
static Soft& SoftOf(int a, int b) { return softs[(b & (M - 1)) * M + (a & (M - 1))]; }
// A line that comes to the camera under a roof and over the floor: through an arcade, or through the walls of a house, which is hollow and for the map no other thing than an arcade. Rays through the collision tell: three
// side by side, two of them must meet a wall (a post stops one, a window lets one through). line: 0 to 3; from, to: the part of it that lies under roofs. What was found holds a second, until somebody or the camera has moved, or more of the world has come in
static struct { double all = 0, worst = 0; UINT asked = 0, rays = 0; } walledMs; static bool archOn = true;
static bool Walled(const float* at, const view::Pose& q, int line, const float* from, const float* to)
{
    static struct Asked { float at[3], cam[3]; double when; bool is; } asked[16][4]; static int next[4] = {}; static bool made = false; if (!made) { made = true; for (auto& a : asked) for (Asked& e : a) e.when = -1e9; }
    const float cam[3] = { q.at.x, q.at.y, q.at.z }; const double t = NowMs(); for (auto& a : asked) { const Asked& e = a[line]; bool same = t - e.when < 1000 && e.when >= askAgain; for (int k = 0; k < 3; ++k) same = same && fabsf(e.at[k] - at[k]) < 4 && fabsf(e.cam[k] - cam[k]) < 16; if (same) return e.is; }
    LARGE_INTEGER c0, c1, hz; QueryPerformanceCounter(&c0); Asked& e = asked[next[line]][line]; next[line] = (next[line] + 1) & 15; memcpy(e.at, at, 12); memcpy(e.cam, cam, 12); e.when = t; const float dx = to[0] - from[0], dy = to[1] - from[1], l = max(1.f, sqrtf(dx * dx + dy * dy)); int n = 0;
    for (int o = -1; o <= 1; ++o) { float p[3] = { from[0] - dy / l * o * 14, from[1] + dx / l * o * 14, from[2] }; const float b[3] = { to[0] - dy / l * o * 14, to[1] + dx / l * o * 14, to[2] };
        for (int i = 0; i < 6; ++i) { const float f = Pick(p, b, 41); ++walledMs.rays; if (f > 1) break; if (hitLayer == 1 || hitLayer == 13 || hitLayer == 17) { ++n; break; } float left = 0; for (int k = 0; k < 3; ++k) left += (b[k] - p[k]) * (b[k] - p[k]); const float on = f + 6 / max(6.f, sqrtf(left)); if (on >= 1) break; for (int k = 0; k < 3; ++k) p[k] += on * (b[k] - p[k]); } }
    e.is = n >= 2; QueryPerformanceCounter(&c1); QueryPerformanceFrequency(&hz); const double ms = (c1.QuadPart - c0.QuadPart) * 1000.0 / hz.QuadPart; walledMs.all += ms; walledMs.worst = max(walledMs.worst, ms); ++walledMs.asked; return e.is;
}
static bool Hidden(const float* at, const view::Pose& q, bool already)   // whether houses stand between somebody and the camera, by the map of what is highest: of four lines two at least; while they are gone already, one
{
    const float dx = q.at.x - at[0], dy = q.at.y - at[1], flat = sqrtf(dx * dx + dy * dy); if (flat < 100 || !softOpen || NowMs() < softFrom) return false; const float ex = dx / flat, ey = dy / flat; int n = 0;
    for (int k = 0; k < 4; ++k) { const float side = k == 3 ? 0.f : (k - 1) * 34.f, z0 = at[2] + (k == 3 ? 110.f : 60.f), rise = (q.at.z - z0) / flat; float in0 = -1, in1 = 0; bool met = false; for (float s = 40; s < min(2600.f, flat - 100); s += 40) { const int x = (int)floorf((at[0] + ex * s - ey * side) / kCell), y = (int)floorf((at[1] + ey * s + ex * side) / kCell); if (x < now->x0 || y < now->y0 || x >= now->x0 + N || y >= now->y0 + N) break;
        const Cell& c = Of(x, y); const float z = z0 + s * rise; if (!c.topKnown || c.land || c.top < z || c.top < c.floor + 140) continue; if (c.known && c.ceil < kNone && z < c.ceil && z > c.floor) { if (in0 < 0) in0 = s; in1 = s; continue; } met = true; break; }
        if (archOn && !met && in0 >= 0) { const auto on = [&](float s, float* p) { p[0] = at[0] + ex * s - ey * side; p[1] = at[1] + ey * s + ex * side; p[2] = z0 + s * rise; }; float a[3], b[3]; on(in0 - 40, a); on(in1 + 40, b); met = Walled(at, q, k, a, b); } n += met; }
    return n >= (already ? 1 : 2);
}
// What stands beyond the map towards the camera, in cells of 128: a few rays a frame, for whole pieces only
static struct FarCell { int x = INT_MIN, y = 0; float top = 0; unsigned char is = 0; double at = 0; } farCells[N * N];
static void FarRays(const float* feet)
{
    static int turn = 0; view::Pose q; if (!classic::ReadPose(q)) return; const double from = NowMs(); const int cx = (int)floorf(feet[0] / 128) - N / 2, cy = (int)floorf(feet[1] / 128) - N / 2; const float ex = q.at.x - feet[0], ey = q.at.y - feet[1], l = max(1.f, hypotf(ex, ey));
    for (int looked = 0, rays = 0; looked < 400 && rays < 24; ++looked) { if (!(rays & 3) && NowMs() - from > 0.06) break; turn = (turn + 1) % (N * N); const int x = cx + turn % N, y = cy + turn / N; const float px = (x + 0.5f) * 128, py = (y + 0.5f) * 128, dx = px - feet[0], dy = py - feet[1], s = (dx * ex + dy * ey) / l; if (s < 0 || s > 3300 || fabsf(dx * ey - dy * ex) / l > 2100 || (fabsf(dx) < 1900 && fabsf(dy) < 1900)) continue;
        FarCell& c = farCells[(y & (N - 1)) * N + (x & (N - 1))]; if (c.x == x && c.y == y && c.at >= askAgain && from - c.at < (c.is ? 20000 : 1500)) continue; const float h = Top(px, py, feet[2]); ++rays; c.x = x; c.y = y; c.at = from; c.is = h <= -kNone ? 0 : hitLayer == 1 ? 1 : 2; c.top = h; }
}
static void FarPut(cutplan::In& in, const float* feet)
{
    in.farX = (int)floorf(feet[0] / 128) - N / 2; in.farY = (int)floorf(feet[1] / 128) - N / 2; for (int i = 0; i < N * N; ++i) { const int x = in.farX + i % N, y = in.farY + i / N; const FarCell& c = farCells[(y & (N - 1)) * N + (x & (N - 1))]; const bool is = c.x == x && c.y == y; in.farIs[i] = is ? c.is : 0; in.farTop[i] = is ? c.top : 0; }
}
static void GonePut(cutplan::In& in)   // what is gone now, in cells of the world's map: it takes less to keep a piece away than to send it
{
    memset(in.gone, 0, sizeof in.gone); if (!softPut.on || softPut.way != 2) return; for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) { const float px = (in.x0 + x + 0.5f) * 64, py = (in.y0 + y + 0.5f) * 64; const int a = (int)floorf(cutplan::Across(softPut.e, px, py) / 32), b = (int)floorf(cutplan::Along(softPut.e, px, py) / 32); const Soft& s = SoftOf(a, b); in.gone[y * N + x] = s.a == a && s.b == b && s.gone > 0.5f && s.what == cutplan::kMeets; }
}
static void SoftTake()   // a finished plan. After a turn of the view a place goes on from as much of it as was gone
{
    const cutplan::Out& o = plan.out; if (softs.empty()) softs.resize(M * M); const bool same = softPut.on && softPut.e[0] == o.toEye[0] && softPut.e[1] == o.toEye[1]; static std::vector<Soft> old; if (!same) old = softs; const double t = NowMs();
    for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) { const int wa = o.a0 + a, wb = o.b0 + b, i = b * M + a; Soft& s = SoftOf(wa, wb); float gone = 0, glow = 0, light = 0; unsigned char lit = 0;
        if (same) { if (s.a == wa && s.b == wb) { gone = s.gone; glow = s.glow; lit = s.lit; light = s.even; } } else if (softPut.on) { float x, y; cutplan::World(o.toEye, (wa + 0.5f) * 32, (wb + 0.5f) * 32, x, y); const int oa = (int)floorf(cutplan::Across(softPut.e, x, y) / 32), ob = (int)floorf(cutplan::Along(softPut.e, x, y) / 32); const Soft& w = old[(ob & (M - 1)) * M + (oa & (M - 1))]; if (w.a == oa && w.b == ob) { gone = w.gone; glow = w.glow; lit = w.lit; light = w.even; } }
        const float before = s.level; if (!(same && s.a == wa && s.b == wb)) s.last = gone > 0.5f ? t : -1e9; const bool keep = same && s.a == wa && s.b == wb && gone > 0 && o.level[i] >= kNone; s.a = wa; s.b = wb; s.level = keep ? before : o.level[i]; s.gone = gone; s.glow = glow; s.lit = lit; s.even = light; s.what = o.soft[i]; s.room = o.kind[i] == cutplan::kRoom; }
    memcpy(softPut.e, o.toEye, 8); softPut.a0 = o.a0; softPut.b0 = o.b0; softPut.way = o.softly; memcpy(softPut.floor, o.floor, sizeof softPut.floor); memcpy(softPut.light, o.light, sizeof softPut.light); softPut.on = true; plan.ready = false;
    static double said = 0; if (t - said > 3000) { said = t; Log("classic: cut: soft way %d: %d cells of houses may go; planned in %.2f ms on a thread of its own; the player is %s; %u lines under roofs asked with %u rays, %.3f ms in all, at most %.3f", o.softly, o.cuts, plan.ms, eggs[0].open > 0 ? "hidden" : "seen", walledMs.asked, walledMs.rays, walledMs.all, walledMs.worst); walledMs = {}; }
}
static void SoftPut(float dt, const float* extra, const unsigned char* rooms, bool him)
{
    using cutaway::wish; const int way = SoftWay(); bool taken = plan.ready; if (taken && plan.out.softly != way) { plan.ready = false; taken = false; } if (taken) SoftTake(); if (!softPut.on || softPut.way != way) return; const double t = NowMs(); view::Pose q; if (!classic::ReadPose(q)) return;
    if (way == 2) FarRays(wish.feet);
    // The eggs: the first is the player's
    float at[8][3]; int n = 1; memcpy(at[0], wish.feet, 12); { float more[24][3]; const int k = Others(more, 24); for (int i = 0; i < k && n < 8; ++i) memcpy(at[n++], more[i], 12); } bool any = false; wish.holes = 0; wish.open = 0;
    for (int i = 0; i < 8; ++i) { Egg& g_ = eggs[i]; const bool is = i < n && (i || him); if (is) { if (i && hypotf(at[i][0] - g_.at[0], at[i][1] - g_.at[1]) > 200) { g_.open = 0; g_.hidden = -1e9; } memcpy(g_.at, at[i], 12); if (Hidden(at[i], q, g_.open > 0)) g_.hidden = t; }
        g_.open = t - g_.hidden < 400 ? min(1.f, g_.open + dt * 4) : max(0.f, g_.open - dt * 4); if (g_.open <= 0) continue; any = any || t - g_.hidden < 400; float* const h = wish.hole[wish.holes++]; const float o = g_.open * g_.open * (3 - 2 * g_.open), ahead = i ? 30 : cutplan::kEggAhead;
        for (int k = 0; k < 3; ++k) h[k] = g_.at[k] - wish.feet[k] + (k < 2 ? softPut.e[k] * ahead : 60); h[3] = o * (i ? cutplan::kEggSmall : cutplan::kEgg); wish.open = max(wish.open, o); }
    wish.sections = true; wish.lean = false; wish.soft_ = way; wish.phase = softNoise ? (float)fmod((double)(g_presentIndex % 1024) * 0.6180339887, 1.0) : 0; memcpy(wish.way, softPut.e, 8); wish.origin[0] = softPut.a0 * 32.f; wish.origin[1] = softPut.b0 * 32.f;
    static float zero = 1e9f; static bool moving = true, hadExtra = false, wasAny = false; static double next = 0; static UINT64 lastFrame = 0; const bool back = g_presentIndex - lastFrame > 3; lastFrame = g_presentIndex; const objplan::Answer* const by = slowBack && cellsNow ? cellsNow() : nullptr; const bool turned = by && (by->e[0] != softPut.e[0] || by->e[1] != softPut.e[1]); if (by && !by->off) wish.open = 0;   // (off the map goes only what an object says)
    softWait.by = by ? by->number : 0;   // (from here on this frame's map is right for these objects, also when it need not be written again)
    static size_t bySum = 0; size_t sum = 1; if (by) { for (size_t i = 0; i < by->cells.size(); i += 8) { UINT64 v; memcpy(&v, &by->cells[i], 8); sum = (sum ^ (size_t)v) * 0x100000001b3ull + (sum >> 29); } sum = (sum ^ (UINT)by->a0) * 31 + (UINT)by->b0; } const bool other = sum != bySum; bySum = sum; const bool even = evenOn && by && wish.lit, evenNew = even != wish.even; wish.even = even; static bool evenHis = false, evenWait = false; evenWait = even && (evenWait || taken || other || evenNew || inside_ != evenHis);   // (while what goes is still that of the heading before, each place keeps the light it has)
    if (!taken && !moving && !extra && !hadExtra && !back && !other && !evenNew && !(evenWait && !turned) && zero == wish.zero && any == wasAny && t < next) return;
    zero = wish.zero; hadExtra = extra != nullptr; wasAny = any; moving = false; next = t + 250; unsigned short* const to = reinterpret_cast<unsigned short*>(wish.heights);
    static float walkAt[2] = {}; static double walked = -1e9; if (hypotf(wish.feet[0] - walkAt[0], wish.feet[1] - walkAt[1]) > 40) { walkAt[0] = wish.feet[0]; walkAt[1] = wish.feet[1]; walked = t; } const double hold = slowBack && t - walked < 1000 ? 2000 : 400;
    // The even light: worked out when what goes, the plan or the building he is inside are others. In that one there is as little of it as in his room
    static unsigned char lights[M * M]; { const bool his = inside_; if (evenWait && !turned) { static unsigned char is[M * M], house[M * M]; const bool two = by->cells.size() >= 2 * M * M; for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) { const int x = softPut.a0 + a - by->a0, y = softPut.b0 + b - by->b0; const bool on = x >= 0 && y >= 0 && x < M && y < M; is[b * M + a] = on ? by->cells[y * M + x] : 0; house[b * M + a] = on && two ? by->cells[M * M + y * M + x] : 0; } cutplan::Even(is, house, softPut.light, his ? 2 : 15, lights); evenHis = his; evenWait = false; } }
    const float least = slowBack ? LowFloor() : -1e9f; goal_.any = any; if (any) goal_.hid = t; softWait.a0 = softPut.a0; softWait.b0 = softPut.b0; for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) {
        Soft& s = SoftOf(softPut.a0 + a, softPut.b0 + b); unsigned f = 99; float h = s.level; bool room = false, goes = false, roof = false;
        if (way == 1) { if (s.what == cutplan::kGoes || s.what == cutplan::kMeets) f = 1; }
        else { if (any && s.what == cutplan::kMeets) s.last = t; const float goal = t - s.last < (s.gone > 0 ? hold : 1) ? 1.f : 0.f; goes = goal > 0; moving = moving || s.gone > 0 && s.what != cutplan::kMeets; if (s.gone != goal) { s.gone = s.gone < goal ? min(goal, s.gone + dt * 4) : max(goal, s.gone - dt * 4); moving = true; } if (s.what == cutplan::kGoes) f = 1; else if (s.gone > 0 && h < kNone) f = 1 + (unsigned)(s.gone * 14 + 0.5f); }
        if (s.what == cutplan::kBack && f == 99) { f = 0; h = zero; }
        if (extra && (under || (s.what != cutplan::kGoes && s.what != cutplan::kMeets))) { const int x = (int)floorf(((softPut.a0 + a + 0.5f) * softPut.e[1] + (softPut.b0 + b + 0.5f) * softPut.e[0])) - now->x0 * 2, y = (int)floorf((-(softPut.a0 + a + 0.5f) * softPut.e[0] + (softPut.b0 + b + 0.5f) * softPut.e[1])) - now->y0 * 2; if (x >= 0 && y >= 0 && x < M && y < M && extra[y * M + x] < kNone) { roof = f == 99 || (s.gone < 1 && !goes); h = f != 99 && (s.gone >= 1 || goes) ? min(h, extra[y * M + x]) : extra[y * M + x]; goes = true; f = 15; room = under && rooms[y / 2 * N + x / 2] != 0; } }
        if (f != 99 && f && h < least) h = least; goal_.level[b * M + a] = goes ? h : kNone; goal_.roof[b * M + a] = roof; softWait.on[b * M + a] = f != 99 && f != 0 && goes && f < 15 && s.what != cutplan::kGoes; bool light = false; const unsigned char plan_ = softPut.light[b / 2 * N + a / 2] & 15; if (!by || turned) s.lit = plan_;
        else {   // light: the map cuts nothing there, but the place has the light of an opened one: beside what goes, and where a thing is gone for longer than the plan wants
            const int x = softPut.a0 + a - by->a0, y = softPut.b0 + b - by->b0, is = x >= 0 && y >= 0 && x < M && y < M ? by->cells[y * M + x] : 0; const float goal = is ? 1.f : 0.f; if (s.glow != goal) { s.glow = s.glow < goal ? min(goal, s.glow + dt * 4) : max(goal, s.glow - dt * 4); moving = true; } s.lit = s.glow > 0 ? max(s.lit, plan_) : plan_;
            if (is != 1 || f == 99 || !f) { light = s.glow > 0 && s.lit; if (!light && f != 99 && f) f = 99; if (light && (is != 2 || f == 99 || !f)) f = max(2u, 1 + (unsigned)(s.glow * 14 + 0.5f)); } }
        if (even && !turned) { const float to_ = room ? wish.light > 2 ? 2 / wish.light : 1.f : lights[b * M + a] / 15.f; if (s.even != to_) { s.even = s.even < to_ ? min(to_, s.even + dt * 4) : max(to_, s.even - dt * 4); moving = true; } }
        const int up = (int)floorf((h - zero) / 8 + 0.5f) + 1024; to[b * M + a] = light ? (unsigned short)(2046u << 5 | f << 1 | (room ? 1 : 0)) : f == 99 || h >= kNone || up > 2046 ? 65535 : (unsigned short)((unsigned)max(up, 0) << 5 | f << 1 | (room ? 1 : 0)); }
    static unsigned char lit[N * N]; if (even) for (int b = 0; b < N; ++b) for (int a = 0; a < N; ++a) { float v = 0; for (int k = 0; k < 4; ++k) v += SoftOf(softPut.a0 + 2 * a + k % 2, softPut.b0 + 2 * b + k / 2).even; lit[b * N + a] = (unsigned char)(v * 15 / 4 + 0.5f); }
    else if (!wish.lit) memset(lit, 0, sizeof lit);   // (no light is added: tint.inl)
    else for (int b = 0; b < N; ++b) for (int a = 0; a < N; ++a) { unsigned char v = 0; for (int k = 0; k < 4; ++k) v = max(v, SoftOf(softPut.a0 + 2 * a + k % 2, softPut.b0 + 2 * b + k / 2).lit); lit[b * N + a] = v; }
    for (int i = 0; i < N * N; ++i) reinterpret_cast<unsigned short*>(wish.floors)[i] = (unsigned short)(((unsigned)(int)(max(-32000.f, min(32000.f, softPut.floor[i] - zero)) + 32768) & ~31u) | (softPut.light[i] & 16) | lit[i]);   // (the lowest four bits: the light, the fifth: what lies flat stays)
    for (int i = 0; i < N * N; ++i) { Cell& c = Of(now->x0 + i % N, now->y0 + i / N); const float x = (c.x + 0.5f) * kCell, y = (c.y + 0.5f) * kCell; const int a = (int)floorf(cutplan::Across(softPut.e, x, y) / 32), b = (int)floorf(cutplan::Along(softPut.e, x, y) / 32); const Soft& s = SoftOf(a, b); c.level = min(c.roof, any && s.a == a && s.b == b && s.what == cutplan::kMeets ? s.level : kNone); }   // for the pointer: a house seen before the egg is not there
}
// The plan for "classic cut 6", in the heights of the world. Handed over ten times a second; without anything to cut it is empty, not null (null: "classic cut 5" chooses by itself).
static bool SoftReady(const CutObj& o, const objplan::Answer& a, std::vector<std::pair<int, int>>& wait, bool first)   // objplan::InForce: under an object that is left to the map from now on
{
    if (!softPut.on) return true; const int a0 = softWait.a0, b0 = softWait.b0; const auto on = [&](int x, int y) { x -= a0; y -= b0; return x >= 0 && y >= 0 && x < M && y < M && softWait.on[y * M + x]; };
    if (first) { const float e[3] = { softPut.e[0], softPut.e[1], 0 }, r[3] = { e[1], -e[0], 0 }; const objplan::V3 m = objplan::Of(o.mid); const float u = objplan::Dot(m, objplan::Of(r)), v = objplan::Dot(m, objplan::Of(e)), hu = objplan::Reach(o, objplan::Of(r)), hv = objplan::Reach(o, objplan::Of(e)); const int x0 = max(a0, (int)floorf((u - hu) / 32)), x1 = min(a0 + M - 1, (int)floorf((u + hu) / 32)), y0 = max(b0, (int)floorf((v - hv) / 32)), y1 = min(b0 + M - 1, (int)floorf((v + hv) / 32)); for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) if (on(x, y)) wait.push_back({ x, y }); return false; }
    wait.erase(std::remove_if(wait.begin(), wait.end(), [&](const std::pair<int, int>& c) { return !on(c.first, c.second); }), wait.end()); return wait.empty() && (int)(softWait.by - a.number) >= 0 && softWait.by;
}
static std::shared_ptr<const objplan::CutMap> Goal()
{
    auto m = std::make_shared<objplan::CutMap>(); std::fill(m->level, m->level + M * M, objplan::kNone); static_assert(M == objplan::CutMap::M, "CutMap"); const auto& w = cutaway::wish; if (!w.on || w.indoors || !softPut.on || w.soft_ != 2) return m;
    memcpy(m->e, softPut.e, 8); m->a0 = softPut.a0; m->b0 = softPut.b0; m->feet[0] = w.feet[0]; m->feet[1] = w.feet[1]; for (int i = 0; i < M * M; ++i) m->level[i] = goal_.level[i] < kNone ? goal_.level[i] : objplan::kNone; m->low = LowFloor();
    if (smallRoof && under && !inside_ && !goal_.any && NowMs() - goal_.hid > 1500) for (int i = 0; i < M * M; ++i) if (goal_.roof[i]) m->level[i] = objplan::kNone;   // (1.5 s: at the edge of what hides him it does not come and go)
    if (goal_.any) m->beyond = max(w.feet[2] + 60, m->low); return m;
}
