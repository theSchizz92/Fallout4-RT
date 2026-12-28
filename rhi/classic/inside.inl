// True interiors where floors of different height meet (inplan.h; docs\classic\DESIGN.md, section 3). Part of world.inl.
//
// world.inl's own heights are the rule, and in a room on one level they reach the shaders untouched. What inplan.h corrects of them is worked out on a
// thread of its own and laid over them here, each cell of 32 with a share of its own that comes and goes in kSoft seconds.
static struct { std::mutex m; std::condition_variable wake; bool ask = false; std::atomic<bool> busy{ false }, ready{ false }; inplan::In in; inplan::Out out; std::shared_ptr<Ground> ground; double ms = 0; } rooms;
static int glideOn = 1;   // test word "classic cutglide 0|1": 0: heights may jump at once, as before what is described at Glide
static int roomsOn = 1;   // test word "classic cutrooms 0|1|2": 0: as before inplan.h; 2: ceilings under his floor stay as well (a trial)
static const float kSoft = 0.3f;
static int tallOn = 1;   // test word "classic cuttall 0|1": what is farther from the camera than he is keeps its own height (inplan::Rise); 0: everything ends at the height over his storey
static float planRef = 0, ownHeight[M * M]; static unsigned char ownBack[M * M], ownPost[M * M]; static std::vector<inplan::Post> posts;   // inplan::Walls and Posts for the map as it is
struct KnownPost { inplan::Post p; float mid[2] = {}; bool again = false; }; static std::unordered_map<UINT64, KnownPost> postKnown; static std::vector<int> postsAsk;   // whether a pillar is one, by its place; those still to be looked at
static int postsOn = 1;   // test word "classic cutwhole 0|1": a pillar before him that hides neither him nor the ground round him stays whole (inplan::Posts)
struct Mend { int x = INT_MIN, y = 0; float h = 0, to = 0, share = 0; bool on = false, gone = false, slope = false, top = false, may = false, bare = false; float of = 0; };   // h: the height now, to: where it goes; may: inplan::MayRise; bare: the ground round it is not shown (inplan::kBare): no pillar before him stands whole there; share: how much of it counts; on: the last plan asks for it; top: it ends where all of his storey ends, of: at this height by the plan; gone: for nothing to stand there
static Mend mends[M * M]; static bool mending = false;   // mending: some share is not 0
struct TopAt { int x = INT_MIN, y = 0; float from = 0, z = 0; bool again = false; }; static TopAt tops[M * M]; static std::vector<int> topsAsk; static bool topsNew = false;   // the highest thing under `from` in a cell of 32: whether a heap is there (inplan.h). again: something may have changed there: it is asked again, and holds until then. topsAsk: cells of the map of the last plan still to be looked at
static void RoomsWork() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); for (;;) { { std::unique_lock<std::mutex> l(rooms.m); rooms.wake.wait(l, [] { return rooms.ask; }); rooms.ask = false; } const double t = NowMs(); inplan::Make(rooms.in, rooms.out); rooms.ms = NowMs() - t; planclock::Add(planclock::kRooms, rooms.ms); rooms.ready = true; rooms.busy = false; } }
// The height everything is measured from: the floor of the storey he is on; on a flight of stairs one of its ends (inplan::Storey). now_: the same, but a change takes kSoft seconds.
// Not his feet: they go up and down over whatever lies on the ground, and the tops of all walls went with them. The floor is that of the level ground he stands on, as the navigation mesh has it, and it holds as long as his feet are within kBump of it
enum { kBump = 24 }; struct Level_ { float ref = 0, now_ = 0; bool flight = false; };
static float RoomsFloor(const Ground& g, const float* feet) { const int t = g.rooms.Under(feet); if (t >= 0) { const inplan::Ground::Part& p = g.rooms.parts[g.rooms.region[t]]; if (!p.flight && p.high - p.low < inplan::kRise && fabsf(p.level - feet[2]) < kBump) return p.level; } return feet[2]; }
static float RoomsEnd(const Ground& g, const float* feet, float ref)   // on a flight: the floor of the level ground at that end of it, not the height of its own last step: they are not the same everywhere, and it would change once more when he steps off it
{
    static const Ground* of = nullptr; static int part = -1; static float asked = 0, is = 0; const int t = g.rooms.Under(feet), k = t >= 0 ? g.rooms.region[t] : -1; if (k < 0) return ref; if (of == &g && part == k && asked == ref) return is; of = &g; part = k; asked = is = ref; float best = kBump;
    for (size_t i = 0; i < g.rooms.region.size(); ++i) if (g.rooms.region[i] == k) for (int o : g.s.t[i].n) if (o >= 0) { const inplan::Ground::Part& p = g.rooms.parts[g.rooms.region[o]]; if (!p.flight && p.high - p.low < inplan::kRise && fabsf(p.level - ref) < best) { best = fabsf(p.level - ref); is = p.level; } } return is;
}
static float RoomsStand(const float* feet, const Level_& l) { return !l.flight && fabsf(feet[2] - l.ref) <= kBump ? l.ref : feet[2]; }   // how high he stands, without what is under his feet just now
static Level_ RoomsLevel(const std::shared_ptr<Ground>& g, const float* feet, float dt)
{
    static inplan::Keep keep; static float at[3] = { 1e9f, 0, 0 }, rate = 0; static const Ground* of = nullptr; static Level_ l; static float hold = 0, end = 0, even = 0; if (!cutaway::wish.indoors || !roomsOn || !g) { keep = inplan::Keep(); at[0] = 1e9f; rate = hold = 0; l.ref = l.now_ = feet[2]; l.flight = false; return l; }
    const float gone = hypotf(feet[0] - at[0], feet[1] - at[1]), before = l.ref; const bool jumped = gone > 200; if (of != g.get() || gone > 1 || fabsf(feet[2] - at[2]) > 0.5f) { if (jumped) keep = inplan::Keep(); of = g.get(); memcpy(at, feet, 12); l.ref = inplan::Storey(g->rooms, feet, keep, &l.flight); if (l.flight) l.ref = RoomsEnd(*g, feet, l.ref); }
    // Just come off a flight his feet are still on their way to the height of its end: that is his storey, or places with a floor as near over him as under him would change to and fro
    if (jumped || !glideOn) hold = 0; else if (l.flight) { hold = 0.5f; end = l.ref; } else if (hold > 0) { hold -= dt; const float d = fabsf(feet[2] - end); if (d < 3 || d > inplan::kUp) hold = 0; l.ref = hold > 0 ? end : feet[2]; }
    if (l.flight || hold > 0) even = l.ref; else { if (jumped || fabsf(feet[2] - even) > kBump) even = RoomsFloor(*g, feet); l.ref = even; }
    if (jumped) rate = 0; else if (fabsf(l.ref - before) > 0.5f) { rate = max(rate, fabsf(l.ref - l.now_) / kSoft); static int said = 0; if (fabsf(l.ref - before) > 48 && said++ < 60) Log("classic: on a flight of stairs: from the storey at %.0f to the one at %.0f (his feet at %.0f)", before, l.ref, feet[2]); }
    if (rate > 0) { const float d = l.ref - l.now_, step = rate * dt; if (fabsf(d) <= step) { l.now_ = l.ref; rate = 0; } else l.now_ += d > 0 ? step : -step; } else l.now_ = l.ref; return l;
}
// How high everything goes over his storey, held (test word "classic cuthold 0|1", 0: as measured). RoomHeight counts the ceilings of a wide neighbourhood in steps of 8: a room more that comes onto the map gives another
// height, and the tops of all walls went down by a hand and up again. So the height is held where it is in the world, while he walks and while he stands. Another one counts when it differs by more than kHeld and still does after
// kWay of walking; at once, when something would else be left between him and the camera, or when he has come to another storey; and in the first moments in a place, when its roofs are still coming.
static int holdOn = 1; static float roomAsk = 190, roomNow = 190, roomFrom = 0, planeNow = 0, planeOf = 0; static bool roomNew = false, roomSeen = false, roomHeld = false, roomGuess = false; enum { kHeld = 32, kWay = 250 };   // roomAsk: as measured last, roomFrom: the height that was measured from; room: what holds; roomNow: at this moment, in the picture; roomHeld: it is still on its way there; planeNow: the same in the world; planeOf: what the last plan of the corrections took for it: what it lets end there goes with it (RoomsPut)
static bool RoomsHides(const float* feet, float yaw, float cut, float held)   // does something still in the picture stand between him and the camera, that would go with `cut`? Five short rays a frame, through what lies between the two heights, one of three lines in turn
{
    static int turn = 0; turn = (turn + 1) % 3; const float ex = -sinf(yaw * view::kRad), ey = -cosf(yaw * view::kRad), rise = tanf(classic::down.now * view::kRad), side = (turn - 1) * 14.f; for (int h = 0; h < 5; ++h) {
        const float z = feet[2] + 20 + 25 * h, from = max(0.f, (cut - z) / rise), to = (held + 8 - z) / rise; if (to <= from) continue; const float a[3] = { feet[0] + ey * side + ex * from, feet[1] - ex * side + ey * from, z + from * rise }, b[3] = { feet[0] + ey * side + ex * to, feet[1] - ex * side + ey * to, held + 8 }; const float f = Pick(a, b, 41); if (f > 1) continue;
        const int x = (int)floorf((a[0] + (b[0] - a[0]) * f + ex) / 32) - now->x0 * 2, y = (int)floorf((a[1] + (b[1] - a[1]) * f + ey) / 32) - now->y0 * 2; if (x < 0 || y < 0 || x >= M || y >= M) continue; const Fine& p = fine[((y + now->y0 * 2) & (M - 1)) * M + ((x + now->x0 * 2) & (M - 1))]; if (a[2] + (b[2] - a[2]) * f < p.is) return true; } return false;
}
static void RoomsHold(const float* feet, const Level_& l, float yaw, float dt)
{
    static float to = 0, is = 0, ref = 0, at[2] = { 1e9f, 0 }, way = 0, rate = 256, came = 0.5f, fresh = 0; static int side = 0; static bool other = false; const float step = hypotf(feet[0] - at[0], feet[1] - at[1]); at[0] = feet[0]; at[1] = feet[1];
    if (!holdOn || !cutaway::wish.indoors || roomTest > 0 || step > 200) came = 0.5f; came -= dt; if (came > 0) { room = roomAsk; to = is = l.ref + room; ref = l.ref; roomNow = room; planeNow = l.now_ + room; roomHeld = false; side = 0; way = 0; other = roomNew = false; roomGuess = !roomSeen; fresh = 4; return; }
    fresh -= dt; if (fabsf(l.ref - ref) > 48) { other = true; roomNew = false; side = 0; way = 0; } ref = l.ref; const float q = roomFrom + roomAsk, now_ = other ? l.ref + roomAsk : min(q, l.ref + roomAsk), was = to; bool quick = false; roomGuess = roomGuess && fresh > 0;
    if (roomGuess && roomSeen && !other) { to = q; side = 0; way = 0; }   // (the ceilings came later than he did, and not all at once: what held until now was a guess, and is not held on to)
    else if (now_ < to - 1 && RoomsHides(feet, yaw, now_, to)) { to = now_; quick = true; side = 0; way = 0; }
    else if (other && roomNew && fabsf(roomFrom - l.ref) < 60) { if (fabsf(q - to) > kHeld) to = q; other = false; }   // (another storey under the same ceiling, a platform and its tracks: nothing changes)
    else if (!other) { const int s = q > to + kHeld ? 1 : q < to - kHeld ? -1 : 0; way = s && s == side ? way + (fresh > 0 ? max(step, 1000 * dt) : step) : 0; side = s; if (way > kWay) { to = q; side = 0; way = 0; } }
    if (to < l.ref + 134 || to > l.ref + 226) to = l.ref + max(150.f, min(210.f, other || q < l.ref ? roomAsk : q - l.ref));   // (too low over his head, or so high that it shows nothing any more: on a slope, or on another storey)
    if (to != was) rate = quick ? 900 : max(256.f, fabsf(to - is) / kSoft); const float s = rate * dt; is = is < to - s ? is + s : is > to + s ? is - s : to; roomHeld = is != to; room = to - l.ref; roomNow = is - l.now_; planeNow = is;
}
// Walls that are cut low go so by whole pieces, not cell by cell: the rules for them look at each cell of 32 for itself, so the top of a wall was a saw where they change their mind, and a notch crept along it while he walked. A piece is what
// lies in one block of kPiece cells of the world along a wall, as thick as it is; where a wall is no longer straight, or two meet, or something broad stands, each cell stays for itself. side: low for the room behind it: most of a piece decides.
// near_: low because it hides him, close to the line to the camera; far_: the same with more room beside it: a piece goes when near_ asks for a part of it, and stays so until far_ asks for none. Test word "classic cutpieces 0|1"
static int piecesOn = 1; enum { kPiece = 8, kThin = 8 };
static void RoomsPieces(unsigned char* low, const unsigned char* side, const unsigned char* close)
{
    static unsigned char way[M * M], done[M * M], by[M * M]; static short run[2][M * M]; memcpy(by, now->walk, sizeof by); inplan::Wide(by, 2);   // by: so near the ground that the wall itself is there, and not what is behind it
    memset(done, 0, sizeof done); const auto wall = [&](int c) { return now->near_[c] && !now->walk[c]; };
    for (int w = 0; w < 2; ++w) for (int j = 0; j < M; ++j) for (int i = 0; i < M;) { const auto at = [&](int k) { return w ? k * M + j : j * M + k; }; if (!wall(at(i))) { run[w][at(i++)] = 0; continue; } int e = i; while (e < M && wall(at(e))) ++e; for (int k = i; k < e; ++k) run[w][at(k)] = (short)(e - i); i = e; }
    for (int c = 0; c < M * M; ++c) { const int x = run[0][c], y = run[1][c]; way[c] = !x ? 0 : x <= kThin && y > x ? 2 : y <= kThin && x > y ? 1 : 0; }   // 1: along x, 2: along y
    static int todo[M * M]; for (int s = 0; s < M * M; ++s) { if (!way[s] || done[s]) continue; const int w = way[s], ox = now->x0 * 2, oy = now->y0 * 2; const auto block = [&](int c) { return (w == 1 ? c % M + ox : c / M + oy) >> 3; }; static_assert(kPiece == 8); const int b = block(s); int n = 0, all = 0, sides = 0, near_ = 0, far_ = 0; float was = 0; todo[n++] = s; done[s] = 1;
        for (int i = 0; i < n; ++i) { const int c = todo[i], x = c % M, y = c / M; if (by[c]) { ++all; sides += side[c]; near_ += close[c]; far_ += low[c] && !side[c]; } const Fine& f = fine[((y + oy) & (M - 1)) * M + ((x + ox) & (M - 1))]; was += f.x == x + ox && f.y == y + oy ? f.low : 0; for (int o : { x ? c - 1 : -1, x < M - 1 ? c + 1 : -1, y ? c - M : -1, y < M - 1 ? c + M : -1 }) if (o >= 0 && !done[o] && way[o] == w && block(o) == b) { done[o] = 1; todo[n++] = o; } }
        const bool is = was * 2 > n, to = all && (sides * (is ? 3 : 2) >= all || near_ * 8 >= all || (is && far_ > 0)); for (int i = 0; i < n; ++i) low[todo[i]] = to; }
    // What is in no piece: no single cell that is another one than all round it
    memcpy(done, low, sizeof done); for (int y = 1; y < M - 1; ++y) for (int x = 1; x < M - 1; ++x) { const int c = y * M + x; if (way[c] || close[c] || !wall(c)) continue; int n = 0, lows = 0; for (int b = -M; b <= M; b += M) for (int a = -1; a <= 1; ++a) if ((a || b) && wall(c + a + b)) { ++n; lows += done[c + a + b]; } if (n >= 3 && (done[c] ? lows * 4 <= n : lows * 4 >= n * 3)) low[c] = !done[c]; }
}
// How high things end by the ceiling over them is found cell by cell, and a beam, a pipe or a sagging board gave each cell another height: the top of one wall was a row of steps. So what hangs together and differs by no more than kBand ends
// at one height, the lowest of it: under all of that ceiling, in one line. It holds as long as it is no more than kLoose too low and not too high: the map moves on with him, and a lower cell at its far end is no reason to move a wall here.
// h: heights for cells of 64, kNone: no ceiling; kind: which map it is (0: to cut at, 1: the halls' own). Test word "classic cutflat 0|1"
static int flatOn = 1; enum { kBand = 48, kLoose = 48 };
static void RoomsFlat(float* h, int kind)
{
    static struct Was { int x = INT_MIN, y = 0; float z = 0; UINT64 key = 0; } was[2][N * N]; static int order[N * N], part[N * N]; static unsigned char done[N * N]; if (!flatOn) return; int n = 0; for (int i = 0; i < N * N; ++i) { done[i] = h[i] >= kNone; if (!done[i]) order[n++] = i; } std::sort(order, order + n, [&](int a, int b) { return h[a] != h[b] ? h[a] < h[b] : a < b; });
    static UINT64 key[2] = {}; if (placeAnew || NowMs() < hurryTill || roomGuess) ++key[kind];   // (just come: nothing to hold)
    for (int s = 0; s < n; ++s) { if (done[order[s]]) continue; const float low = h[order[s]]; int k = 0; part[k++] = order[s]; done[order[s]] = 1; float best = 0; int most = 0; static struct { float z; int n; } seen[8]; int kinds = 0;
        for (int i = 0; i < k; ++i) { const int c = part[i], x = c % N, y = c / N; const Was& w = was[kind][((y + now->y0) & (N - 1)) * N + ((x + now->x0) & (N - 1))]; if (w.x == x + now->x0 && w.y == y + now->y0 && w.key == key[kind] && w.z <= low + 2 && w.z >= low - kLoose) { int j = 0; while (j < kinds && fabsf(seen[j].z - w.z) > 0.5f) ++j; if (j == kinds && kinds < 8) { seen[kinds++] = { w.z, 0 }; } if (j < kinds && ++seen[j].n > most) { most = seen[j].n; best = w.z; } }
            for (int o : { x ? c - 1 : -1, x < N - 1 ? c + 1 : -1, y ? c - N : -1, y < N - 1 ? c + N : -1 }) if (o >= 0 && !done[o] && h[o] <= low + kBand) { done[o] = 1; part[k++] = o; } }
        const float to = most ? best : low; for (int i = 0; i < k; ++i) { const int c = part[i], x = c % N + now->x0, y = c / N + now->y0; h[c] = to; was[kind][(y & (N - 1)) * N + (x & (N - 1))] = { x, y, to, key[kind] }; } }
    // A wall between two rooms ends at the height of the lower one, all along: by whichever is nearer it was a row of steps
    if (kind) return; static float room_[N * N]; static unsigned char foot[N * N]; memcpy(room_, h, sizeof room_); for (int i = 0; i < N * N; ++i) { const int k = i / N * 2 * M + i % N * 2; foot[i] = now->walk[k] || now->walk[k + 1] || now->walk[k + M] || now->walk[k + M + 1]; }
    for (int i = 0; i < N * N; ++i) if (!foot[i] && h[i] < kNone) { const int x = i % N, y = i / N; const float floor = Of(now->x0 + x, now->y0 + y).floor; float low = kNone; for (int b = max(0, y - 2); b <= min(N - 1, y + 2); ++b) for (int a = max(0, x - 2); a <= min(N - 1, x + 2); ++a) if (foot[b * N + a] && room_[b * N + a] > h[i] - 64 && fabsf(Of(now->x0 + a, now->y0 + b).floor - floor) < 60) low = min(low, room_[b * N + a]); if (low < h[i]) h[i] = low; }   // (not that of a storey below)
}
// Starts a plan when something it depends on has changed. want, low: the rule's heights and low walls as they are when nothing moves any more
static void RoomsAsk(const std::shared_ptr<Ground>& g, const float* feet, const Level_& l, float yaw, const float* want, const unsigned char* low, bool changed, bool still)
{
    static const Ground* of = nullptr; static double at = 0; static float place[3] = { 1e9f, 0, 0 }, forYaw = 0, forRef = 0, forRoom = 0; static bool due = true; due = due || planAnew; if (topsNew && topsAsk.empty()) { topsNew = false; due = true; } due = due || changed || of != g.get() || fabsf(view::Between(forYaw, yaw)) > 1.5f || fabsf(forRef - l.ref) > 0.5f || fabsf(forRoom - room) > 0.5f || fabsf(feet[0] - place[0]) + fabsf(feet[1] - place[1]) > 24;
    if (still && (fabsf(view::Between(forYaw, yaw)) > 0.05f || fabsf(feet[0] - place[0]) + fabsf(feet[1] - place[1]) > 3)) due = true;   // (once more where he has come to rest)
    static float wantOf[N * N]; static unsigned char lowOf[M * M]; const bool other = memcmp(wantOf, want, sizeof wantOf) || memcmp(lowOf, low, sizeof lowOf); if (other) due = true;   // (a height or a low wall it was made with has changed since: at rest it stood on the old ones until he walked on)
    if (!due || rooms.busy || rooms.ready || !g || NowMs() - at < 60 || fabsf(now->ref - l.ref) > 12) return; static bool started = false; if (!started) { started = true; std::thread(RoomsWork).detach(); }
    if (other) { memcpy(wantOf, want, sizeof wantOf); memcpy(lowOf, low, sizeof lowOf); } const bool goesOn = !planAnew && of == g.get() && hypotf(feet[0] - place[0], feet[1] - place[1]) < 200; due = false; if (planAnew) { planAnew = false; for (TopAt& t : tops) t.again = true; } of = g.get(); at = NowMs(); memcpy(place, feet, 12); forYaw = yaw; forRef = l.ref; forRoom = room; inplan::In& in = rooms.in; rooms.ground = g; in.g = &g->rooms; in.x0 = now->x0; in.y0 = now->y0; memcpy(in.near_, now->near_, sizeof in.near_); memcpy(in.feet, feet, 12); in.feet[2] = RoomsStand(feet, l); in.ref = l.ref; in.strict = roomsOn == 2; in.cap = goesOn ? rooms.out.cap : inplan::kNone; in.room = roomTest > 0 ? roomTest : room; in.toEye[0] = -sinf(yaw * view::kRad); in.toEye[1] = -cosf(yaw * view::kRad); in.rise = tanf(classic::down.now * view::kRad);
    for (int i = 0; i < N * N; ++i) { const Cell& c = Of(now->x0 + i % N, now->y0 + i / N); in.floor[i] = c.floor; in.ceil[i] = c.known ? c.ceil : kNone; in.known[i] = c.known; }
    for (int c = 0; c < M * M; ++c) { const int i = c / M / 2 * N + c % M / 2; const float level = min(want[i], in.ref + in.room); in.full[c] = now->near_[c] ? level : inplan::kGone; in.was[c] = !now->near_[c] ? inplan::kGone : low[c] ? min(level, in.floor[i] + 56) : level;
        const int x = now->x0 * 2 + c % M, y = now->y0 * 2 + c / M; const TopAt& t = tops[(y & (M - 1)) * M + (x & (M - 1))]; in.top[c] = t.x == x && t.y == y && fabsf(t.from - inplan::Look(in, c)) < 8 ? t.z : inplan::kUnknown; }
    { std::lock_guard<std::mutex> k(rooms.m); rooms.busy = true; rooms.ask = true; } rooms.wake.notify_one();
}
// Rays straight down on what the plan would cut, a few hundred a frame at most: is it the top of a heap?
static void RoomsLook()
{
    if (topsAsk.empty()) return; static double since = 0; static int rays = 0, frames = 0; const double from = NowMs(); if (!since) { since = from; rays = frames = 0; } int n = 0; while (!topsAsk.empty() && (++n & 15 || NowMs() - from < (from < hurryTill ? 4 : 0.4))) { const int c = topsAsk.back(); topsAsk.pop_back(); const int x = rooms.in.x0 * 2 + c % M, y = rooms.in.y0 * 2 + c / M; TopAt& t = tops[(y & (M - 1)) * M + (x & (M - 1))]; const float high = inplan::Look(rooms.in, c), low = min(rooms.out.level[c], rooms.in.ref + inplan::kLow) - 24 /* (not only down to where it is cut now: a heap that is whole would be another one when it is asked again) */, was = t.x == x && t.y == y && fabsf(t.from - high) < 8 ? t.z : inplan::kUnknown; t.x = x; t.y = y; t.from = high; t.z = inplan::kGone; t.again = false;
        const float a[3] = { (x + 0.5f) * 32, (y + 0.5f) * 32, high - 1 }, b[3] = { a[0], a[1], low }; if (high > low + 1) { const float f = Pick(a, b, 41); if (f <= 1) t.z = a[2] + f * (b[2] - a[2]); } topsNew = topsNew || fabsf(t.z - was) > 4; }
    rays += n; ++frames; if (topsAsk.empty()) { if (rays > 200) Log("classic: looked from above at the tops of %d cells in %.0f ms, %d frames", rays, NowMs() - since, frames); since = 0; }
}
static void RoomsTake(const std::shared_ptr<Ground>& g)
{
    static UINT64 key = 0; static bool first = true; if (g && (placeAnew || (g->key != key && NowMs() < hurryTill))) { placeAnew = false; first = true; for (TopAt& t : tops) t = TopAt(); topsAsk.clear(); topsNew = false; for (Mend& m : mends) m = Mend(); mending = false; } else if (g && g->key != key) for (TopAt& t : tops) t.again = true;   // (a door has opened, something was pushed about: the ground is another one, and most of it as it was: that holds until the answer)
    if (g) key = g->key; if (!rooms.ready) return; const inplan::Out& o = rooms.out; if (!g || rooms.ground->key != g->key) { rooms.ready = false; return; }
    topsAsk.clear(); planeOf = rooms.in.ref + rooms.in.room; planRef = rooms.in.ref; int n = 0, heap = 0, clear = 0; for (int c = 0; c < M * M; ++c) if (o.ask[c] && (rooms.in.top[c] == inplan::kUnknown || tops[((rooms.in.y0 * 2 + c / M) & (M - 1)) * M + ((rooms.in.x0 * 2 + c % M) & (M - 1))].again)) topsAsk.push_back(c);
    for (int c = 0; c < M * M; ++c) { heap += o.is[c] == inplan::kHeap_; clear += o.is[c] == inplan::kClear; const int x = rooms.in.x0 * 2 + c % M, y = rooms.in.y0 * 2 + c / M; Mend& m = mends[(y & (M - 1)) * M + (x & (M - 1))]; const bool on = o.is[c] || o.slope[c], fresh = m.x != x || m.y != y; const Fine& was = fine[(y & (M - 1)) * M + (x & (M - 1))]; const bool new_ = fresh && (first || was.x != x || was.y != y || !glideOn); if (fresh) { m = Mend(); m.x = x; m.y = y; } m.on = on; m.may = inplan::MayRise(o.is[c], o.level[c], rooms.in.ref, o.over[c] != 0); m.bare = o.is[c] == inplan::kBare; if (!on) continue; ++n; mending = true;
        m.gone = o.level[c] <= inplan::kGone; m.to = m.gone ? rooms.in.ref - 260 : o.level[c]; m.slope = o.slope[c] != 0; m.of = m.to; m.top = !m.gone && fabsf(m.to - rooms.in.ref - rooms.in.room) < 1; if (new_) m.share = 1; if (fresh || m.share <= 0) m.h = m.to; } first = false;   // (new_: it comes onto the map with this; what stands there already gets its correction little by little)
    static double said = 0; if (NowMs() - said > 3000 && n) { said = NowMs(); Log("classic: where floors of different height meet: %d of %d cells corrected (he at %.0f, storey %.0f, rooms %.0f high); %d a heap left whole, %d before him low, %s; %zu tops to look at; planned in %.2f ms on a thread of its own", n, M * M, rooms.in.feet[2], rooms.in.ref, rooms.in.room, heap, clear, o.cap < inplan::kNone ? "the floor over him goes" : "no floor before him", topsAsk.size(), rooms.ms); } rooms.ready = false;
}
static float RoomsPut(Mend& m, float is, float dt, bool* slope, bool* some)   // is: the rule's own height
{
    if (m.top && holdOn) { const float d = planeNow - planeOf; m.to = m.of + (fabsf(d) < 80 ? d : 0); }   // (80: another storey, whose plan is not there yet)
    m.share += m.on ? dt / kSoft : -dt / kSoft; m.share = m.share < 0 ? 0 : m.share > 1 ? 1 : m.share; const float step = 900 * dt; m.h = m.h < m.to - step ? m.h + step : m.h > m.to + step ? m.h - step : m.to; if (m.share <= 0) return is; *some = true; *slope = m.slope && m.share > 0.5f;
    if (m.gone && m.share >= 1 && m.h == m.to) return inplan::kGone; if (is <= inplan::kGone) return m.h; const float s = m.share * m.share * (3 - 2 * m.share); return is >= kNone ? m.h + (1 - s) * 900 : is + (m.h - is) * s;
}
// Whatever it comes from - the map moves on and ends elsewhere, a ceiling is found, a plan is new -, a height of a place that was on the map a frame ago never changes at once: at most 5000 a second, the fastest that the heights
// themselves go. Under a storey below his own, and far over his head, there is nothing to be seen of it
static float Glide(Fine& f, bool new_, float to, float dt, float storey)
{
    if (new_ || !glideOn) return f.is = to; const float lo = storey - 260, hi = storey + 1200, step = 5000 * dt + 1, a = max(lo, min(hi, f.is)), b = max(lo, min(hi, to)); return f.is = b > a + step ? a + step : b < a - step ? a - step : to;
}
// level, or its own height where inplan::Rise gives it that; it comes and goes at kRising a second, faster than the edge moves along a wall when he runs
static float Tall(Fine& f, bool new_, float level, bool may, float own, unsigned char back, const inplan::Post* post, bool free_, float tip, float along, float less, float dt, float storey, bool* slope)   // may: by the last plan; post: it is part of a pillar, free_: that hides nothing that matters, tip: up to where then; less: so much of a low wall it is
{
    enum { kRising = 900 }; if (own < kNone && along <= 0 && back != inplan::kFrontWall) less = 0;   // (low for a room behind it, but the hall he is in lies before it, and it is farther from the camera than he is)
    if (level <= -40000.f) { f.tallOn = false; return level; } float to = level; bool lean = false; if (tallOn && may && fabsf(planRef - now->ref) < 48 && level < kNone && less < 0.98f) { to = !post ? inplan::Rise(level, own, storey, along, back != 0, &lean) : free_ && tip > level + inplan::kMore ? tip : level; to = level + (to - level) * (1 - less); }
    if (to <= level && !f.tallOn) return level; if (!f.tallOn) { f.tallOn = true; f.tall = level; } const float step = kRising * dt; f.tall = new_ ? to : f.tall < to - step ? f.tall + step : f.tall > to + step ? f.tall - step : to; if (f.tall <= level) { f.tall = level; if (to <= level) f.tallOn = false; return level; }
    if (lean) *slope = true; return f.tall;
}
static UINT64 PostKey(const inplan::Post& p) { return (UINT64)(UINT)(int)floorf((now->x0 * 2 + p.x) * 4 + 0.5f) << 32 | (UINT)(int)floorf((now->y0 * 2 + p.y) * 4 + 0.5f); }
static void PostsNew()
{
    static UINT64 of = 0; static float at = 0; const UINT64 k = rooms.ground ? rooms.ground->key : 0; if (postsAnew || fabsf(at - now->ref) > 48 || postKnown.size() > 4000) { at = now->ref; postKnown.clear(); } else if (k != of || planAnew) for (auto& e : postKnown) e.second.again = true; postsAnew = false; of = k; postsAsk.clear(); const float dx = now->x0 * 2.f, dy = now->y0 * 2.f;
    for (size_t i = 0; i < posts.size(); ++i) { inplan::Post& p = posts[i]; const auto e = postKnown.find(PostKey(p)); const KnownPost* w = e == postKnown.end() ? nullptr : &e->second; if (!w || w->again) postsAsk.push_back((int)i); if (!w) for (const auto& o : postKnown) if (fabsf(o.second.mid[0] - dx - p.x) < 1.5f && fabsf(o.second.mid[1] - dy - p.y) < 1.5f) { w = &o.second; break; }   // (a cell of the ground beside it came or went: it is the same pillar, until it is asked)
        if (!w) continue; const float own = p.own; p = w->p; p.own = own; p.x -= dx; p.lo[0] -= dx; p.hi[0] -= dx; p.y -= dy; p.lo[1] -= dy; p.hi[1] -= dy; }   // (kept as cells of the world)
    std::sort(postsAsk.begin(), postsAsk.end(), [&](int a, int b) { const auto d = [&](int i) { return fabsf(posts[i].x - M / 2) + fabsf(posts[i].y - M / 2); }; return d(a) > d(b); });   // (the nearest is the last)
}
static void PostsLook(float level)   // one a frame: some forty rays, never more than 140; where he has just come all of them, as long as there is time
{
    for (const double from = NowMs(); !postsAsk.empty();) { inplan::Post& p = posts[postsAsk.back()]; postsAsk.pop_back(); const UINT64 k = PostKey(p); KnownPost& w = postKnown[k]; const float dx = now->x0 * 2.f, dy = now->y0 * 2.f; w.mid[0] = p.x + dx; w.mid[1] = p.y + dy; w.again = false; inplan::PostRays(p, now->x0 * 64.f, now->y0 * 64.f, level, [](const float* a, const float* b) { return Pick(a, b, 41); }); w.p = p; w.p.x += dx; w.p.lo[0] += dx; w.p.hi[0] += dx; w.p.y += dy; w.p.lo[1] += dy; w.p.hi[1] += dy; if (from > hurryTill || NowMs() - from > 4) return; }
}
// The height from which everything goes at a place, for whoever asks what is still to be seen there; false: nothing is known of it
static bool Goes(const float* p, float& level)
{
    const int x = (int)floorf(p[0] / kCell), y = (int)floorf(p[1] / kCell); const Cell& c = Of(x, y); if (c.x != x || c.y != y) return false; level = c.level; if (!cutaway::wish.indoors) return true;
    const int fx = (int)floorf(p[0] / 32), fy = (int)floorf(p[1] / 32); { const Fine& f = fine[(fy & (M - 1)) * M + (fx & (M - 1))]; if (f.x == fx && f.y == fy && f.tallOn) { level = f.tall; return true; } } if (!mending) return true; const Mend& m = mends[(fy & (M - 1)) * M + (fx & (M - 1))]; if (m.x == fx && m.y == fy && m.share > 0.5f) level = m.gone ? inplan::kGone : m.h; return true;
}
// Whether the floor he stands on (the map has the floors nearest to his height) is between the eye and somebody lower down: nothing of them is to be seen then, and their words or a line round them would stand on his floor with nobody under them
static bool Under(const float* feet, const float* eye)
{
    if (!cutaway::wish.on) return false; const float d[3] = { eye[0] - feet[0], eye[1] - feet[1], eye[2] - feet[2] - 90 }; if (d[2] < 64) return false; const float flat = sqrtf(d[0] * d[0] + d[1] * d[1]), part = 1 / max(max(flat, d[2]) / 32, 1.f);   // from the head, 32 units a step
    float z = feet[2] + 90; for (int i = 1; i <= 64; ++i) { const float t = i * part; if (t >= 1) break; const float p[3] = { feet[0] + d[0] * t, feet[1] + d[1] * t, feet[2] + 90 + d[2] * t }; const int x = (int)floorf(p[0] / kCell), y = (int)floorf(p[1] / kCell); const Cell& c = Of(x, y); const float was = z; z = p[2]; if (c.x != x || c.y != y || c.floor >= kNone || c.floor <= feet[2] + 100 || was >= c.floor || z < c.floor) continue; float level; const float at[3] = { p[0], p[1], c.floor }; if (Goes(at, level) && level > c.floor) return true; } return false;   // (a floor that is cut away itself covers nobody)
}
// Test word "classic cutjumps N": from here on the heights as the shaders get them are compared with the frame before, 0: the answer goes into the log (cutjumps.h). Whether anything is there: a ray down the middle of the cell
#include "cutjumps.h"
static CutJumps jumps;
static void Jumps(float dt, const float* feet, const Level_& l)
{
    using cutaway::wish; if (!jumps.on || !wish.indoors) return; jumps.Frame(dt, feet[2]); jumps.Plane(planeNow); const float least = l.now_ - 256, most = max(feet[2], l.now_) + 1000; /* both glide: heights come from room + 900 over the storey and go to 260 under it */ auto shown = [&](int x, int y, float a, float b) { const float from[3] = { (x + 0.5f) * 32, (y + 0.5f) * 32, max(a, b) }, to[3] = { from[0], from[1], min(a, b) }; return Pick(from, to, 41) <= 1; };
    for (int i = 0; i < M * M; ++i) { const UINT v = wish.heights[i >> 1] >> ((i & 1) * 16) & 0xffff; const int x = now->x0 * 2 + i % M, y = now->y0 * 2 + i / M; jumps.Put(x, y, v == 65535 ? 1e9f : v <= 769 ? -40000.f : (float)((int)(v & ~1u) - 32768) + wish.zero, least, most, dt, feet[2], [&](float a, float b) { return shown(x, y, a, b); }); }
}
static void JumpsAsk(int n)
{
    if (jumps.on) { const CutJumps& j = jumps; Log("classic: jumps %d (corrections %d): %d frames in %.1f s, the longest %.0f ms; his feet from %.0f to %.0f; %d cells changed; at once: %d in %d frames, %d of them with something there; there and back within 2 s: %d, %d with something there; the height of the room (cuthold %d) turned round within 2 s: %d times", j.series, roomsOn, j.frames, j.time, j.longest * 1000, j.low, j.high, j.changed, j.jumps, j.jumpFrames, j.jumpsShown, j.backs, j.backsShown, holdOn, j.turns);
        for (int i = 0; i < j.worstN; ++i) { const auto& w = j.worst[i]; Log("classic: jumps %d: at %d %d from %.0f to %.0f after %.2f s, his feet at %.0f%s", j.series, w.x * 32 + 16, w.y * 32 + 16, w.from, w.to, w.at, w.z, w.shown ? ", something is there" : ""); }
        for (int i = 0; i < j.backN; ++i) { const auto& w = j.back[i]; if (w.shown) Log("classic: jumps %d: there and back at %d %d from %.0f to %.0f after %.2f s, his feet at %.0f", j.series, w.x * 32 + 16, w.y * 32 + 16, w.from, w.to, w.at, w.z); } }
    jumps.on = false; if (n > 0) { jumps.Start(n); if (!cutaway::wish.indoors) Log("classic: jumps %d: only a true interior is counted, and he is in none", n); }
}
