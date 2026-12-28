// Houses cut away in part (cutplan.h; docs\classic\DESIGN.md, section 3): what the plan is made from, and its heights eased into the picture. Inside namespace world.
//   F4RHI_CLASSIC_SECTIONS=N, "classic cut N" : 6 the pieces of a house go as whole placed objects (the usual way: objects.inl, objpieces.h, objplan.h), 4 the pieces cut at a height, 3 a soft oval round the player (both: softcut.inl). Settings > Gameplay offers these three. For tests: 5 by placed objects alone, 0 whole houses go (the older way), 1 only the part that hides the play space, in level steps, 2 the same with the cut along the line of sight.
//   F4RHI_CLASSIC_PLAY=units : how far round the player the ground is to be seen. F4RHI_CLASSIC_CUTSTEP=units, "classic cutstep N": the steps. "classic cutdump N" (tests): the plan's input as a file.
static int sections = 4; static bool softNoise = true, softOpen = true; static double softFrom = 0; static float cutStep = cutplan::kStep; static int cutDump = 0;
static void FarPut(cutplan::In& in, const float* feet); static void GonePut(cutplan::In& in);   // softcut.inl
static int SoftWay() { return inside_ ? 2 : sections - 2; }   // while he is inside a building outdoors both ways do the same: it opens as an interior does, and neighbours in the way go by whole pieces
static int Others(float (*out)[3], int most);   // sections_who.inl: who and what is to be seen besides the player's surroundings
static struct { std::mutex m; std::condition_variable wake; bool ask = false; std::atomic<bool> busy{ false }, ready{ false }; cutplan::In in; cutplan::Out out; double ms = 0; } plan;   // in: ours while not busy; out: the worker's while busy
static void PlanWork() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); for (;;) { { std::unique_lock<std::mutex> l(plan.m); plan.wake.wait(l, [] { return plan.ask; }); plan.ask = false; } const double t = NowMs(); cutplan::Make(plan.in, plan.out); plan.ms = NowMs() - t; planclock::Add(planclock::kPieces, plan.ms); plan.ready = true; plan.busy = false; } }
struct Section { int a = INT_MIN, b = 0; float now = kNone, goal = kNone, want = kNone; unsigned char kind = 0, wantKind = 0; double last = 0; int fx = 0, fy = 0; };   // now: the height in the picture; goal: where it goes; want: what the last plan says; last: when it last asked for the goal or lower; fx, fy: the cell of 32 of the world under its middle
static std::vector<Section> parts; static struct { bool on = false; float e[2] = {}; int a0 = 0, b0 = 0; float sink = 0, middle = 0, half = 0; bool lean = false; float floor[N * N]; } put;   // the map in use
static bool Beside(unsigned char k) { return k >= cutplan::kBesideShell && k <= cutplan::kBesideAll; }
static Section& Part(int a, int b) { return parts[(b & (M - 1)) * M + (a & (M - 1))]; }
static void SectionsAsk(const float* feet, float yaw, bool him, bool tops, const unsigned char* own)   // starts a plan when something it depends on has changed
{
    if (plan.busy || plan.ready) return; const double t = NowMs(); static double at = 0; static float forYaw = -1e9f, anchor[2] = { 1e9f, 1e9f }, was[24][3], eyeWas = 0; static int wasN = 0; static std::shared_ptr<Map> forMap; static float lastYaw = 0; static bool topsWaiting = true; static int forWay = 0; topsWaiting = topsWaiting || tops || forWay != sections + (inside_ ? 10 : 0); forWay = sections + (inside_ ? 10 : 0);
    view::Pose q; if (!classic::ReadPose(q)) return; const float e[2] = { -sinf(yaw * view::kRad), -cosf(yaw * view::kRad) }, along = (q.at.x - feet[0]) * e[0] + (q.at.y - feet[1]) * e[1], up = q.at.z - feet[2]; if (along < 100) return;
    const float turned = fabsf(view::Between(forYaw, yaw)); const bool still = fabsf(view::Between(lastYaw, yaw)) < 0.02f; lastYaw = yaw; const bool turn = turned > 1.5f || (still && turned > 0.05f);
    float more[24][3]; const int n = Others(more, 24); bool moved = n != wasN; for (int i = 0; i < n && !moved; ++i) moved = fabsf(more[i][0] - was[i][0]) + fabsf(more[i][1] - was[i][1]) > 40;
    const bool away = hypotf(feet[0] - anchor[0], feet[1] - anchor[1]) > 64; if (!turn && (t - at < 100 || (!away && !moved && !topsWaiting && forMap == now && fabsf(up - eyeWas) < 0.05f * up && t - at < 2000))) return;
    static bool started = false; if (!started) { started = true; std::thread(PlanWork).detach(); }
    std::unique_lock<std::mutex> ours(plan.m, std::try_to_lock); if (!ours) return;   // (never a wait on the game's thread: the next frame asks again)
    if (away) { anchor[0] = feet[0]; anchor[1] = feet[1]; } at = t; forYaw = yaw; forMap = now; topsWaiting = false; eyeWas = up; wasN = n; memcpy(was, more, sizeof was); cutplan::In& in = plan.in; in.x0 = now->x0; in.y0 = now->y0;
    for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) { const int i = y * N + x; const Cell& c = Of(now->x0 + x, now->y0 + y); in.top[i] = c.top; in.floor[i] = c.floor; in.ceil[i] = c.known ? c.ceil : kNone; memcpy(in.under[i], c.under, 12); in.known[i] = c.topKnown; in.land[i] = c.land; }
    memcpy(in.own, own, sizeof in.own); memcpy(in.walk, now->walk, sizeof in.walk); memcpy(in.play, now->play, sizeof in.play); memcpy(in.feet, feet, 12); memcpy(in.anchor, anchor, 8); memcpy(in.toEye, e, 8); in.eyeAlong = along; in.eyeUp = up; in.reach = playReach; in.step = cutStep; in.lean = sections == 2; in.soft = sections > 2 ? SoftWay() : 0; in.inside = inside_ && in.soft; in.storey = inside_ ? storeyAt : kNone; if (in.soft == 2) { FarPut(in, feet); GonePut(in); } in.him = him; in.mores = n; memcpy(in.more, more, sizeof more);
    if (cutDump) { char name[32]; sprintf_s(name, "f4rhi_cut_%d.bin", cutDump); FILE* f = nullptr; if (!fopen_s(&f, name, "wb") && f) { fwrite(&in, sizeof in, 1, f); fclose(f); Log("classic: cut: the plan's input is in %s", name); } cutDump = 0; }
    plan.busy = true; plan.ask = true; ours.unlock(); plan.wake.notify_one();
}
static void SectionsTake()   // a finished plan
{
    const cutplan::Out& o = plan.out; if (parts.empty()) parts.resize(M * M); const double t = NowMs(); const bool same = put.on && put.e[0] == o.toEye[0] && put.e[1] == o.toEye[1]; static std::vector<Section> old; if (!same && put.on) old = parts;
    for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) {
        const int wa = o.a0 + a, wb = o.b0 + b, i = b * M + a; Section& s = Part(wa, wb); const float level = o.level[i]; const unsigned char kind = o.kind[i];
        if (!same || s.a != wa || s.b != wb) {   // a place this map had not: it is there at once; after a turn of the view it goes on from the height it had
            Section f; f.a = wa; f.b = wb; float x, y; cutplan::World(o.toEye, (wa + 0.5f) * 32, (wb + 0.5f) * 32, x, y); f.fx = (int)floorf(x / 32); f.fy = (int)floorf(y / 32); f.now = Beside(kind) ? kNone : level; f.goal = f.want = f.now; f.kind = f.wantKind = kind; if (Beside(kind)) f.goal = f.want = level;
            if (!same && put.on) { const int oa = (int)floorf(cutplan::Across(put.e, x, y) / 32), ob = (int)floorf(cutplan::Along(put.e, x, y) / 32); const Section& w = old[(ob & (M - 1)) * M + (oa & (M - 1))]; if (w.a == oa && w.b == ob) { f.now = w.now; if (f.now < kNone && kind == cutplan::kPlain) f.kind = w.kind < cutplan::kBesideShell ? w.kind : kind; } }
            f.last = t; s = f; continue; }
        s.want = level; s.wantKind = kind; }
    memcpy(put.e, o.toEye, 8); put.a0 = o.a0; put.b0 = o.b0; put.sink = o.sink; put.middle = o.middle; put.half = o.half; put.lean = o.lean; memcpy(put.floor, o.floor, sizeof put.floor); put.on = true; plan.ready = false;
    static double said = 0; if (t - said > 3000) { said = t; Log("classic: cut: %d places to be seen, %d cells of houses cut; planned in %.2f ms on a thread of its own", o.sources, o.cuts, plan.ms); }
}
static void SectionsPut(float dt, const float* extra, const unsigned char* rooms)   // the heights for the shaders. extra: heights the other rules ask for (a roof over the player, a fence before him), in cells of 32 of the world's map; null: none
{
    using cutaway::wish; const double t = NowMs(); static double next = 0; static bool moving = true, hadExtra = false; static int a0 = INT_MIN, b0 = 0; static float zero = 1e9f, e0 = 9; static bool had = false; const bool taken = plan.ready; if (taken) SectionsTake(); if (!put.on) return;
    static float sink = 0; sink = sink <= 0 ? put.sink : sink + (put.sink - sink) * (1 - expf(-dt * 9)); wish.soft = max(1.f, sink);
    static float middle = 0, half = 0, for0 = 9; if (for0 != put.e[0] || fabsf(middle - put.middle) > 600) { for0 = put.e[0]; middle = put.middle; half = put.half; } { const float k = 1 - expf(-dt * 9); middle += (put.middle - middle) * k; half += (put.half - half) * k; } view::Pose q; const float u0 = cutplan::Across(put.e, wish.feet[0], wish.feet[1]), s0 = cutplan::Along(put.e, wish.feet[0], wish.feet[1]), far_ = classic::ReadPose(q) ? 1 / max(300.f, cutplan::Along(put.e, q.at.x, q.at.y) - s0) : 1 / 5000.f; wish.clip[0] = half; wish.clip[1] = far_; wish.clip[2] = middle - u0;
    wish.sections = true; wish.lean = put.lean; memcpy(wish.way, put.e, 8); wish.origin[0] = put.a0 * 32.f; wish.origin[1] = put.b0 * 32.f; const bool fresh = !had || a0 != put.a0 || b0 != put.b0 || zero != wish.zero || e0 != put.e[0]; static UINT64 lastFrame = 0; const bool back = g_presentIndex - lastFrame > 3; lastFrame = g_presentIndex;
    if (!taken && !fresh && !moving && !extra && !hadExtra && !back && t < next) return;
    had = true; a0 = put.a0; b0 = put.b0; zero = wish.zero; e0 = put.e[0]; next = t + 100; moving = false; hadExtra = extra != nullptr; unsigned short* const to = reinterpret_cast<unsigned short*>(wish.heights); const float fall = dt * 3500, rise = dt * 5000;
    for (int b = 0; b < M; ++b) for (int a = 0; a < M; ++a) {
        Section& s = Part(put.a0 + a, put.b0 + b); const float want = Beside(s.wantKind) ? kNone : s.want, goal = Beside(s.kind) ? kNone : s.goal;
        if (s.wantKind == cutplan::kFar) { s.now = s.goal = s.want; s.kind = s.wantKind; s.last = t; to[b * M + a] = 65534; continue; }
        if (want <= goal || t - s.last > 900 || s.kind == cutplan::kFar) { s.goal = s.want; s.kind = s.now < kNone && s.wantKind == cutplan::kPlain && want >= kNone ? s.kind : s.wantKind; s.last = t; }   // what is cut stays so for a while: nothing blinks while one walks past a gap
        const float g_ = Beside(s.kind) ? kNone : s.goal; if (g_ >= kNone) { if (s.now < kNone) { s.now += rise; moving = true; if (s.now > zero + 3000) { s.now = kNone; s.kind = s.wantKind; s.goal = s.want; } } } else { if (s.now >= kNone) s.now = g_ + 900; if (s.now != g_) { s.now = s.now > g_ + fall ? s.now - fall : s.now < g_ - rise ? s.now + rise : g_; moving = true; } }
        float h = s.now; unsigned k = s.kind; if (h >= kNone) { if (Beside((unsigned char)k)) h = s.goal; else k = 0; } else if (Beside((unsigned char)k)) k -= 3;
        if (extra) { const int x = s.fx - now->x0 * 2, y = s.fy - now->y0 * 2; if (x >= 0 && y >= 0 && x < M && y < M) { const float v = extra[y * M + x]; if (v < kNone && (v < h || Beside((unsigned char)k))) { h = v; k = rooms[y / 2 * N + x / 2] ? cutplan::kRoom : cutplan::kPlain; } } }
        to[b * M + a] = h >= kNone || h - zero > 30000 ? 65535 : (unsigned short)(((unsigned)(int)(max(h - zero, -32000.f) + 32768) & ~7u) | k); }
    for (int i = 0; i < N * N; ++i) cutaway::SetHeight(wish.floors, i, put.floor[i] - zero);
    for (int i = 0; i < N * N; ++i) { Cell& c = Of(now->x0 + i % N, now->y0 + i / N); const float x = (c.x + 0.5f) * kCell, y = (c.y + 0.5f) * kCell; const int a = (int)floorf(cutplan::Across(put.e, x, y) / 32), b = (int)floorf(cutplan::Along(put.e, x, y) / 32); const Section& s = Part(a, b); const bool in_ = s.a == a && s.b == b && fabsf(cutplan::Across(put.e, x, y) - middle) < half * (1 - (cutplan::Along(put.e, x, y) - s0) * far_); c.level = min(c.roof, in_ ? s.now : kNone); }   // for the pointer, the names and the texts: what is cut away is not there
}
