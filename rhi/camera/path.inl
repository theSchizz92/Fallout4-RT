// A walk recorded once and played back the same way every time, and a frame counter (docs\port\CHANGES.md 3.15). Part of f4rhi.cpp.
//
// For comparison films: the same route, at the same speed, in the original renderer and in this one. Works in every mode.
//   F4RHI_PATH=record : F7 starts writing down where the player walks and looks, F7 again ends it (F8 drops the take and runs F4RHI_CONSOLE_MENU again, which
//     is where the session began): f4rhi_path.txt beside the game
//     (the one before it is kept as f4rhi_path_before.txt). Only the player's own steps are written, so the route cannot lead through walls.
//   F4RHI_PATH=play   : goes to the route's start and waits; F7 plays it, F7 again stops. The steps are smoothed (no farther than
//     kStray units from where the player walked) and the place comes from the clock, not from the count of frames, so two films line up.
//     Every frame's time goes to f4rhi_path_native.csv or f4rhi_path_original.csv; averages to the log.
//   F4RHI_PATH_HOUR (12), F4RHI_PATH_WEATHER (2b52a, clear): the same light every time.   F4RHI_PATH_AUTO=N (tests): no key is waited for, it starts by itself N seconds after it is ready.   F4RHI_PATH_SECONDS=N (tests): a recording started so ends after N seconds.
//   Outdoors only, and a route is played in the world it was recorded in: it is brought to the Commonwealth if it belongs there, any other has to be entered first.
//   F4RHI_COUNTER=1 or a caption : frames a second, frame time and its curve, drawn into the picture's top left corner (so that every recorder sees it).
// In the F4RHI_CONSOLE list, during a play: "walk N" holds the walk at its second N and the rest of the list until it is there,
// "walk go" lets it go on. So settings changed in between ("opt NAME=VALUE") are pictured from one and the same place.
// Both start with the game's own console words: people neither notice nor fight the player, nothing can be saved (these are
// no games to keep), time stands still. During the play the collision is off and the game's own setpos moves the player.
extern "C++" {
namespace campath {
static char* Exe() { static char* const e = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); return e; }
template <size_t N> static bool Env(const char* name, char (&v)[N]) { const DWORD n = GetEnvironmentVariableA(name, v, (DWORD)N); if (n && n < N) return true; v[0] = 0; return false; }   // (a value that does not fit leaves the buffer as it was: taken as not set)
static void Console(const char* c) { reinterpret_cast<void (*)(const char*)>(Exe() + RVA(0x125b4a0))(c); Log("path: console: %s", c); }
struct Step { double t; float x, y, z, pitch, yaw; };       // seconds; the feet; radians
static const double kRate = 60; static const float kStray = 10;   // units: about 14 cm, less than the player is thick
static std::vector<Step> raw, way; static UINT worldId = 0;
static int mode = -1;       // 0 off, 1 record, 2 play
static bool autoRun = false; static double autoWait = 500;
enum { kWaiting, kGoing, kReady, kCounting, kRunning, kEnded }; static int state = kWaiting; static double stateAt = 0, clockFrom = 0;
static double stopAt = -1; static bool stopped = false;   // "walk N"
static std::wstring FilePath(const wchar_t* name) { wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); wchar_t* s = wcsrchr(p, L'\\'); return std::wstring(p, s + 1) + name; }

static void* Player() { __try { return *reinterpret_cast<void**>(Exe() + RVA(0x5aa4388)); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
static bool Outdoors(UINT* id, int* cx, int* cy)
{
    __try { char* tes = *reinterpret_cast<char**>(Exe() + RVA(0x5aa4288)); if (!tes || *reinterpret_cast<void**>(tes + 0x58)) return false; char* w = *reinterpret_cast<char**>(tes + 0xd8); if (!w) return false;
        *id = *reinterpret_cast<UINT*>(w + 0x14); *cx = *reinterpret_cast<int*>(tes + 0x48); *cy = *reinterpret_cast<int*>(tes + 0x4c); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool CameraPlace(float* p) { __try { char* c = *reinterpret_cast<char**>(Exe() + RVA(0x58ceb28)); char* n = c ? *reinterpret_cast<char**>(c + 0x20) : nullptr; if (!n) return false; memcpy(p, n + 0xa0, 12); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
// Moved as the console's "setpos" does it (0x1404f3c30: the place, the character controller, the 3D), as a task in the game's queue (task 0x1b,
// function 0x1007: reference, axis, value), which the main thread empties at the start of its next frame. Done here at once, at the end of
// a frame, another thread saw the player's nodes half moved: single frames with the camera at twice the player's place or at the world's middle,
// seen as white flashes. (The queue's own entry 0x140d583f0 runs a task at once when the main thread calls it: so it is put in by hand.)
static void NoVanity() { __try { char* c = *reinterpret_cast<char**>(Exe() + RVA(0x58ceb28)); if (c) c[0x1a4] = 0; } __except (EXCEPTION_EXECUTE_HANDLER) {} }   // PlayerCamera::bAllowAutoVanityMode
static bool Put(const Step& s)
{
    char* p = static_cast<char*>(Player()); if (!p) return false; NoVanity();
    volatile long* const lock = reinterpret_cast<volatile long*>(Exe() + RVA(0x5ac6528)); volatile bool held = false;   // BSSpinLock: owner, count
    const auto release = [](volatile long* l) { if (l[1] == 1) { l[0] = 0; MemoryBarrier(); InterlockedCompareExchange(&l[1], 0, 1); } else InterlockedDecrement(&l[1]); };
    __try {
        char* q = *reinterpret_cast<char**>(Exe() + RVA(0x5ac64f0)); void** active = q ? *reinterpret_cast<void***>(q + 0x10) : nullptr; if (!active) return false;
        const auto add = reinterpret_cast<bool (__fastcall*)(void*, const UINT64*)>((*reinterpret_cast<void***>(active))[1]);
        const long me = (long)GetCurrentThreadId(); const bool mine = lock[0] == me; if (mine) InterlockedIncrement(&lock[1]); else { for (int n = 0; InterlockedCompareExchange(&lock[1], 1, 0); ++n) Sleep(n > 1000 ? 1 : 0); lock[0] = me; MemoryBarrier(); } held = true;
        const float v[3] = { s.x, s.y, s.z };
        for (int i = 0; i < 3; ++i) { UINT64 task[16] = {}; task[0] = 0x1b; task[1] = 0x1007; task[2] = (UINT64)p; task[3] = (UINT64)('X' + i); memcpy(&task[4], &v[i], 4);
            InterlockedIncrement(reinterpret_cast<volatile long*>(p + 0x28)); if (!add(active, task)) InterlockedDecrement(reinterpret_cast<volatile long*>(p + 0x28)); }
        held = false; release(lock);
        float* a = reinterpret_cast<float*>(p + 0xc0); a[0] = s.pitch; float y = fmodf(s.yaw, 6.2831853f); a[2] = y < 0 ? y + 6.2831853f : y; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { if (held) release(lock); return false; }   // (a lock left held would stop the game for good)
}
// ---- the file ----
static bool WriteRaw()
{
    CopyFileW(FilePath(L"f4rhi_path.txt").c_str(), FilePath(L"f4rhi_path_before.txt").c_str(), FALSE);
    FILE* f = nullptr; if (_wfopen_s(&f, FilePath(L"f4rhi_path.txt").c_str(), L"w") || !f) return false;
    fprintf(f, "# f4rhi route 1: seconds, x, y, z of the player's feet, pitch, heading (degrees)\nworld %08x\n", worldId);
    for (const Step& s : raw) fprintf(f, "%.4f %.3f %.3f %.3f %.4f %.4f\n", s.t, s.x, s.y, s.z, s.pitch * 57.2957795f, s.yaw * 57.2957795f);
    fclose(f); return true;
}
static bool fromHere = false;   // a line "here" in the file: the steps count from where the player stands when the walk is set up (written by a script for a place nobody walked)
static bool ReadRaw()
{
    raw.clear(); FILE* f = nullptr; if (_wfopen_s(&f, FilePath(L"f4rhi_path.txt").c_str(), L"r") || !f) return false; char l[256];
    while (fgets(l, sizeof l, f)) { Step s; if (l[0] == '#') continue; if (!strncmp(l, "world ", 6)) { worldId = strtoul(l + 6, nullptr, 16); continue; } if (!strncmp(l, "here", 4)) { fromHere = true; continue; }
        if (sscanf_s(l, "%lf %f %f %f %f %f", &s.t, &s.x, &s.y, &s.z, &s.pitch, &s.yaw) == 6 && s.t >= 0 && s.t < 7200 && isfinite(s.x + s.y + s.z + s.pitch + s.yaw) && (raw.empty() || s.t > raw.back().t)) { s.pitch /= 57.2957795f; s.yaw /= 57.2957795f; raw.push_back(s); } }
    fclose(f); return raw.size() > 10;
}

// ---- smoothing ----
static float Flat(const Step& p, const Step& a, const Step& b)   // from above: distance of p from the stretch a-b
{
    const float dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy; float t = l > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / l : 0; t = t < 0 ? 0 : t > 1 ? 1 : t; const float x = a.x + t * dx - p.x, y = a.y + t * dy - p.y; return sqrtf(x * x + y * y);
}
template <class F> static double Bell(int n, int i, double sigma, F value)   // gaussian mean round i; the ends hold their value
{
    if (sigma < 0.01) return value(i); const int r = (int)(3 * sigma * kRate) + 1; double sum = 0, w = 0; for (int k = -r; k <= r; ++k) { const double q = k / (sigma * kRate), g = exp(-0.5 * q * q); int j = i + k; j = j < 0 ? 0 : j >= n ? n - 1 : j; sum += g * value(j); w += g; } return sum / w;
}
static void Smooth()
{
    // Even steps in time; standing without a look round is cut to a second and a half; headings run on past 360.
    std::vector<Step> r = raw; double cut = 0, since = r[0].t; for (size_t i = 1; i < r.size(); ++i) { const Step &a = raw[i - 1], &b = raw[i]; const bool still = fabsf(a.x - b.x) + fabsf(a.y - b.y) < 0.05f && fabsf(a.yaw - b.yaw) + fabsf(a.pitch - b.pitch) < 1e-4f;
        if (!still) since = b.t; else if (b.t - since > 1.5) cut += b.t - a.t; r[i].t = b.t - cut; float d = b.yaw - a.yaw; while (d > 3.14159265f) d -= 6.2831853f; while (d < -3.14159265f) d += 6.2831853f; r[i].yaw = r[i - 1].yaw + d; }
    const double t0 = r[0].t; const int n = (int)((r.back().t - t0) * kRate) + 1; std::vector<Step> e(n); size_t at = 0;
    for (int i = 0; i < n; ++i) { const double t = i / kRate; while (at + 2 < r.size() && r[at + 1].t - t0 < t) ++at; const Step &a = r[at], &b = r[at + 1]; const double l = b.t - a.t; float f = l > 0 ? (float)((t + t0 - a.t) / l) : 0; f = f < 0 ? 0 : f > 1 ? 1 : f;
        e[i] = { t, a.x + f * (b.x - a.x), a.y + f * (b.y - a.y), a.z + f * (b.z - a.z), a.pitch + f * (b.pitch - a.pitch), a.yaw + f * (b.yaw - a.yaw) }; }
    // The steps: at every place the widest smoothing that keeps within kStray of the walk, so corners are not cut into walls.
    static const double sig[] = { 0, 0.06, 0.12, 0.2, 0.3, 0.45, 0.7 }; const int levels = (int)std::size(sig); std::vector<std::vector<Step>> s(levels, e); std::vector<double> level(n, 0); const int look = (int)(1.2 * kRate);
    auto stray = [&](const Step& p, int i) { float d = 1e9f; for (int j = i > look ? i - look : 0; j < i + look && j + 1 < n; ++j) { const float q = Flat(p, e[j], e[j + 1]); if (q < d) d = q; } return n > 1 ? d : 0.f; };
    std::vector<unsigned char> open(n, 1); for (int l = 1; l < levels; ++l) for (int i = 0; i < n; ++i) { s[l][i].x = (float)Bell(n, i, sig[l], [&](int j) { return (double)e[j].x; }); s[l][i].y = (float)Bell(n, i, sig[l], [&](int j) { return (double)e[j].y; }); if (open[i] && stray(s[l][i], i) <= kStray * 0.8f) level[i] = l; else open[i] = 0; }
    std::vector<double> low(n); const int near_ = (int)(0.6 * kRate); for (int i = 0; i < n; ++i) { double m = level[i]; for (int j = i > near_ ? i - near_ : 0; j <= i + near_ && j < n; ++j) if (level[j] < m) m = level[j]; low[i] = m; }
    way = e; float worst = 0, worstUp = 0;
    for (int i = 0; i < n; ++i) { double l = Bell(n, i, 0.25, [&](int j) { return low[j]; }); int k = (int)l; if (k > levels - 2) k = levels - 2; const float f = (float)(l - k); Step& w = way[i];
        w.x = s[k][i].x + f * (s[k + 1][i].x - s[k][i].x); w.y = s[k][i].y + f * (s[k + 1][i].y - s[k][i].y); w.z = (float)Bell(n, i, 0.25, [&](int j) { return (double)e[j].z; });
        w.pitch = (float)Bell(n, i, 0.35, [&](int j) { return (double)e[j].pitch; }); w.yaw = (float)Bell(n, i, 0.35, [&](int j) { return (double)e[j].yaw; }); const float d = stray(w, i), u = fabsf(w.z - e[i].z); if (d > worst) worst = d; if (u > worstUp) worstUp = u; }
    double length = 0; for (int i = 1; i < n; ++i) length += sqrt(pow(way[i].x - way[i - 1].x, 2) + pow(way[i].y - way[i - 1].y, 2));
    Log("path: %zu recorded steps, %.1f s (%.1f s of standing still cut), %.0f units (%.0f m); smoothed: at most %.1f units beside the recorded steps, %.1f above or below them", raw.size(), n / kRate, cut, length, length / 70, worst, worstUp);
}
static Step At(double t)   // between the even steps: Catmull-Rom
{
    const int n = (int)way.size(); const double f = t * kRate; int i = (int)floor(f); if (i < 0) return way.front(); if (i >= n - 1) return way.back(); const float u = (float)(f - i);
    const Step &a = way[i ? i - 1 : 0], &b = way[i], &c = way[i + 1], &d = way[i + 2 < n ? i + 2 : n - 1];
    auto m = [u](float p0, float p1, float p2, float p3) { return p1 + 0.5f * u * (p2 - p0 + u * (2 * p0 - 5 * p1 + 4 * p2 - p3 + u * (3 * (p1 - p2) + p3 - p0))); };
    return { t, m(a.x, b.x, c.x, d.x), m(a.y, b.y, c.y, d.y), m(a.z, b.z, c.z, d.z), m(a.pitch, b.pitch, c.pitch, d.pitch), m(a.yaw, b.yaw, c.yaw, d.yaw) };
}

// ---- frame times of a play ----
struct Frame { double t; float ms, at[3], eye[3], yaw; }; static std::vector<Frame> frames;
static void WriteFrames()
{
    if (frames.size() < 10) return; const bool ours = g.mode == 3; FILE* f = nullptr; if (_wfopen_s(&f, FilePath(ours ? L"f4rhi_path_native.csv" : L"f4rhi_path_original.csv").c_str(), L"w") || !f) return;
    fprintf(f, "seconds,frame_ms,x,y,z,camera_x,camera_y,camera_z,heading\n"); std::vector<float> s; double sum = 0;
    for (const Frame& q : frames) { fprintf(f, "%.4f,%.3f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f\n", q.t, q.ms, q.at[0], q.at[1], q.at[2], q.eye[0], q.eye[1], q.eye[2], q.yaw * 57.2957795f); s.push_back(q.ms); sum += q.ms; } fclose(f);
    std::sort(s.begin(), s.end()); const size_t n = s.size(); size_t k = n / 100; if (!k) k = 1; double low = 0; for (size_t i = n - k; i < n; ++i) low += s[i];
    hitchrep::WholeWalk(false);
    Log("path: played in %s: %zu frames in %.1f s: average %.2f ms (%.1f a second), median %.2f ms, slowest hundredth %.2f ms (%.1f a second), longest %.1f ms", ours ? "the native renderer" : "the original renderer", n, sum / 1000, sum / n, 1000 * n / sum, s[n / 2], low / k, 1000 * k / low, s[n - 1]);
}

// ---- "walk N" of the console list ----
static bool WalkTo(const char* s)
{
    if (mode != 2) return false; stopped = false; stopAt = strcmp(s, "go") ? atof(s) : -1; return true;
}
static bool Holding() { return mode == 2 && stopAt >= 0 && !stopped && state != kEnded; }   // the list waits: not there yet

// ---- what happens each frame ----
static bool Pressed(int vk, bool& was)   // F7, F8: the game has no use for them
{
    if (g_background) return false; const bool down = (GetAsyncKeyState(vk) & 0x8000) && GetForegroundWindow() == g_gameWindow, hit = down && !was; was = down; return hit;
}
static void Go(int s) { state = s; stateAt = NowMs(); }
// F4RHI_PATH_KEYS=1 (a diagnostic, off): somebody watches the played walk and shows where something is wrong. Space stops it exactly
// there and writes down the second, a picture and 24 consecutive frames; the left and right arrows step half a second; Space goes on.
// At its end the walk begins again.
static bool ByKeys() { static int on = -1; if (on < 0) { char e[8]; on = Env("F4RHI_PATH_KEYS", e) && atoi(e) ? 1 : 0; } return on == 1; }
static int marks = 0; static bool marked = false; static double stepAt = 0; static UINT picW = 0, picH = 0;   // the finished picture's size, from the counter
// F4RHI_PATH_UP=<units>[,<seconds>] (a diagnostic, off, live): the camera goes that much higher than it was recorded, for all of the walk or until that second (then down within three).
static float Lift(double t)
{
    static float up = 0, until = 1e9f; static UINT64 readAt = 0; if (!readAt || g_presentIndex - readAt >= 15) { readAt = g_presentIndex; char e[32]; up = 0; until = 1e9f; if (Env("F4RHI_PATH_UP", e)) sscanf_s(e, "%f,%f", &up, &until); }
    const float k = 1 - (float)(t - until) / 3; return up * (k < 0 ? 0 : k > 1 ? 1 : k * k * (3 - 2 * k));
}
static void Mark(const char* what)
{
    ++marks; marked = true; Log("path: %s %d at %.3f s", what, marks, stopAt); sprintf_s(g_shotName, "mark%d", marks);
    if (picW && !g_burst.armed) { char b[96]; sprintf_s(b, "mark%d 24 0 0 %u %u", marks, picW, picH); BurstAsk(b); }
}
static void Tick()
{
    if (g_background) NoVanity();   // (a test run: nobody presses anything, and after two minutes the camera would leave the player and circle)
    if (mode == 0) return; if (!OnMainThread()) return;
    if (mode < 0) { char e[16]; mode = Env("F4RHI_PATH", e) ? !_stricmp(e, "record") ? 1 : !_stricmp(e, "play") ? 2 : 0 : 0; autoRun = Env("F4RHI_PATH_AUTO", e) && atof(e) > 0; if (autoRun) autoWait = atof(e) * 1000; if (!mode) return;
        if (mode == 2) { if (!ReadRaw()) { Log("path: no f4rhi_path.txt beside the game, or nothing in it: record a route first"); mode = 0; return; } Smooth(); } }
    const double now = NowMs(); static double last = 0, calmFrom = 0; const double ms = last ? now - last : 0; last = now; if (ms > 300) calmFrom = now;
    static bool was7 = false, was8 = false; const bool key = Pressed(VK_F7, was7), again = Pressed(VK_F8, was8); UINT world = 0; int cx = 0, cy = 0; const bool out = Outdoors(&world, &cx, &cy) && Player(), here = out && world == worldId; const auto put = [here](Step s) { if (here) { s.z += Lift(s.t); Put(s); } };   // never in another world or an interior
    if (again && mode == 1 && (state == kReady || state == kRunning)) {   // F8: this take is dropped, back to where the session began (the file of the last finished one stays)
        static char menu[512]; raw.clear(); if (!Env("F4RHI_CONSOLE_MENU", menu)) { Log("path: take dropped (F4RHI_CONSOLE_MENU not set: the player stays here)"); Go(kReady); return; }
        for (char* c = menu; c; ) { char* bar = strchr(c, '|'); if (bar) *bar = 0; if (*c) Console(c); c = bar ? bar + 1 : nullptr; }
        Log("path: take dropped, back to the start"); calmFrom = now; Go(kWaiting); return; }   // (waits for the world and says its words again: a loaded save brings its own hour and weather, and could be saved over)
    switch (state) {
    case kWaiting: {   // for the world, and four seconds of it without a load
        if (!out) { calmFrom = now; return; } if (now - calmFrom < 4000) return;
        if (mode == 2) { if (float p[8]; fromHere && ReadPlayerPlace(p)) { fromHere = false; for (Step& s : raw) { s.x += p[4]; s.y += p[5]; s.z += p[6]; s.yaw += p[2]; } Smooth(); } if (!worldId) worldId = world; if (worldId != world && worldId != 0x3c) { Log("path: the route was recorded in world %08x and this is %08x: go there first; nothing is played", worldId, world); mode = 0; return; } }
        char h[24], w[24], c[64]; if (!Env("F4RHI_PATH_HOUR", h)) strcpy_s(h, "12"); if (!Env("F4RHI_PATH_WEATHER", w)) strcpy_s(w, "2b52a");
        Console("SetInChargen 1 1 1"); Console("setini \"bDisableAutoSave:SaveGame\" 1"); { static bool once = false; if (!once) { once = true; Console("tgm"); Console("tdetect"); Console("tcai"); } }   /* these three switch over each time */ Console("set timescale to 0"); sprintf_s(c, "set gamehour to %s", h); Console(c); sprintf_s(c, "fw %s", w); Console(c);
        Console("setini \"bDisableAutoVanityMode:Camera\" 1");   // nobody presses anything during a play: the camera would leave the player's eyes and circle him
        Console("cgf \"Game.ForceFirstPerson\"");
        if (mode == 2) { Console("tcl"); Console("tm"); const int x = (int)floorf(way[0].x / 4096), y = (int)floorf(way[0].y / 4096); if (worldId == 0x3c && (world != worldId || abs(x - cx) > 1 || abs(y - cy) > 1)) { sprintf_s(c, "cow Commonwealth %d %d", x, y); Console(c); } }
        Go(mode == 2 ? kGoing : kReady); if (mode == 1) Log("path: ready to record (F7)"); return; }
    case kGoing:      // to the start, and time there for what is far away to load
        if (ms > 300) stateAt = now; if (!here) stateAt = now; if (now - stateAt < 1500) return; put(way[0]); if (now - stateAt > 8000) { Log("path: at the start, ready to play (F7)"); Go(kReady); } return;
    case kReady: case kEnded:
        if (mode == 2) { if (state == kEnded) { put(way.back()); if (now - stateAt > 3000) { if (autoRun && !ByKeys()) { Log("path: finished"); mode = 0; return; } Console("cgf \"Game.ForceFirstPerson\""); Go(kGoing); } return; } put(way[0]); }
        if (!out || !(key || (autoRun && now - stateAt > autoWait))) return;
        if (mode == 1) { raw.clear(); worldId = world; clockFrom = now; Go(kRunning); Log("path: recording"); if (!g_background) std::thread([] { Beep(880, 150); }).detach(); return; }
        Go(kCounting); return;
    case kCounting: put(way[0]); if (now - stateAt >= 3000) { clockFrom = now; frames.clear(); frames.reserve(1 << 16); Go(kRunning); hitchrep::WholeWalk(true); Log("path: playing"); } return;
    case kRunning: {
        const double t = (now - clockFrom) / 1000; g_pathSecond = stopped ? stopAt : t; float p[8]; if (!ReadPlayerPlace(p)) return;
        if (mode == 1) {
            const bool jumped = !raw.empty() && (fabsf(p[4] - raw.back().x) + fabsf(p[5] - raw.back().y) > 600); static double secs = -1; if (secs < 0) { char e[16]; secs = Env("F4RHI_PATH_SECONDS", e) ? atof(e) : 0; }
            if (!key && out && world == worldId && !jumped && !(autoRun && secs > 0 && t > secs)) { raw.push_back({ t, p[4], p[5], p[6], p[0], p[2] }); return; }
            const bool ok = raw.size() > 10 && WriteRaw(); Log("path: recording ended%s: %zu steps, %.1f s%s", key ? "" : !out || world != worldId ? " (a door was used)" : jumped ? " (the player was moved)" : "", raw.size(), raw.empty() ? 0 : raw.back().t, ok ? ", written to f4rhi_path.txt" : ": NOT written"); if (ok) Smooth();
            if (!g_background) std::thread([] { Beep(440, 300); }).detach(); Go(kReady); if (autoRun) { Log("path: finished"); mode = 0; } return;
        }
        if (ByKeys()) {
            static bool wasSpace = false, wasLeft = false, wasRight = false; const bool space = Pressed(VK_SPACE, wasSpace), left = Pressed(VK_LEFT, wasLeft), right = Pressed(VK_RIGHT, wasRight);
            if (space && stopped) { Log("path: goes on from %.3f s", stopAt); clockFrom = now - stopAt * 1000; stopAt = -1; stopped = false; put(At((now - clockFrom) / 1000)); return; }
            if (space && t > 0) { stopAt = t; stopped = true; Mark("stopped, mark"); }
            else if (stopped && (left || right)) { stopAt += left ? -0.5 : 0.5; if (stopAt < 0) stopAt = 0; if (stopAt > way.back().t) stopAt = way.back().t; clockFrom = now - stopAt * 1000; stepAt = now; marked = false; }
            else if (stopped && !marked && now - stepAt > 1200) Mark("stepped, mark");
            if (stopped) { clockFrom = now - stopAt * 1000; put(At(stopAt)); return; }
        }
        if (stopAt >= 0 && t >= stopAt) {   // held: the clock stands with the player
            clockFrom = now - stopAt * 1000; if (!stopped) { stopped = true; Log("path: held at %.2f s", stopAt); } if (key) { stopAt = -1; Go(kEnded); return; } put(At(stopAt)); return; }
        Frame q = {}; q.t = t; q.ms = (float)ms; memcpy(q.at, p + 4, 12); q.yaw = p[2]; if (g.mode == 3 && (g_cameraPos[0] != 0 || g_cameraPos[1] != 0)) memcpy(q.eye, g_cameraPos, 12); else CameraPlace(q.eye);   /* the place the picture was drawn from; the game's camera node may already be the next frame's */ if (t > 0) frames.push_back(q);
        if (key || t > way.back().t) { WriteFrames(); Go(kEnded); return; }
        put(At(t)); return; }
    }
}

// ---- the counter ----
static void Words(char* s, size_t n)   // what the panel says under the figures; nothing while a route is played
{
    s[0] = 0; if (mode <= 0) return; const double now = NowMs();
    if (state == kWaiting || state == kGoing) sprintf_s(s, n, "Getting ready..."); else if (state == kReady) sprintf_s(s, n, mode == 1 ? "F7: record   F8: back to the start" : "F7: play the route"); else if (state == kCounting) sprintf_s(s, n, "Starting in %d", 3 - (int)((now - stateAt) / 1000));
    else if (state == kRunning && mode == 2 && ByKeys() && stopped) sprintf_s(s, n, "%.1f s   Space: go on   < >: step", stopAt);
    else if (state == kRunning && mode == 1) { const int t = (int)((now - clockFrom) / 1000); sprintf_s(s, n, "RECORDING %d:%02d   F7: stop   F8: redo", t / 60, t % 60); }
}
static void Counter(const game::RendererData* rd)   // on the game's thread, over the finished picture. Drawn by the processor and copied: no shader, no state of the game's touched
{
    static bool on = false, asked = false, dead = false; static char caption[64]; static UINT64 readAt = 0; static double last = 0; if (dead) return;
    if (!asked || g_presentIndex - readAt >= 15) {   // live: Settings > Display > "Frame counter"; and a comparison within one run says which of the two is on
        readAt = g_presentIndex; char c[64] = {}; const DWORD n = f4opt::Env("F4RHI_COUNTER", c, sizeof c); const bool fits = n < sizeof c; if (!asked && !fits) Log("counter: the caption is longer than 63 characters: left out"); asked = true;
        on = n && (!fits || strcmp(c, "0")); if (n) strcpy_s(caption, fits && strcmp(c, "1") ? c : ""); if (!on) last = 0; }
    if (!on || !rd || !OnMainThread() || !rd->renderWindow[0].swapChain) return;
    static const int W = 600, H = 250, gx = 24, gy = 150, gw = 552, gh = 80; const double now = NowMs(); const float ms = last ? (float)(now - last) : 0; last = now;
    static float ring[gw]; static int head = 0; ring[head] = ms; head = (head + 1) % gw;
    static HDC dc = nullptr; static UINT* px = nullptr; static HFONT big, small_;
    if (!dc) { dc = CreateCompatibleDC(nullptr); BITMAPINFO b = {}; b.bmiHeader = { sizeof b.bmiHeader, W, -H, 1, 32 }; HBITMAP m = CreateDIBSection(dc, &b, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0); if (!m || !px) { dead = true; return; } SelectObject(dc, m); SetBkMode(dc, TRANSPARENT);
        big = CreateFontW(-68, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); small_ = CreateFontW(-28, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); }
    static double textAt = 0, sum = 0; static int count = 0; sum += ms; ++count; bool whole = false;   // whole: the words changed too, not the curve alone
    if (now - textAt > 250 && sum > 0) {   // four times a second: the average since the last time
        const double mean = sum / count; textAt = now; whole = true; sum = 0; count = 0; RECT all = { 0, 0, W, gy }; FillRect(dc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH)); char t[96];
        auto put = [&](HFONT f, COLORREF c, int x, int y, const char* s, UINT how = 0) { SelectObject(dc, f); SetTextColor(dc, c); RECT r = { x, y, W - 24, gy }; DrawTextA(dc, s, -1, &r, DT_SINGLELINE | DT_NOCLIP | how); };
        char w[96]; Words(w, sizeof w); put(small_, RGB(190, 190, 190), 24, 12, w[0] ? w : caption); sprintf_s(t, "%.0f FPS", 1000 / mean); put(big, RGB(255, 255, 255), 24, 48, t); sprintf_s(t, "%.1f ms", mean); put(big, RGB(255, 255, 255), 24, 48, t, DT_RIGHT); GdiFlush();
    }
    // The curve: 0 to 33.3 ms, a line at 16.7; the newest frame at the right.
    for (int y = 0; y < gh; ++y) { UINT* r = px + (gy + y) * W + gx; const bool line = y == 0 || y == gh / 2 || y == gh - 1; for (int x = 0; x < gw; ++x) r[x] = line ? 0x505050 : 0x141414; }
    for (int x = 0; x < gw; ++x) { float v = ring[(head + x) % gw] * gh / 33.333f; int top = gh - 1 - (int)(v > gh - 1 ? gh - 1 : v); const float p = ring[(head + (x ? x - 1 : 0)) % gw] * gh / 33.333f; int from = gh - 1 - (int)(p > gh - 1 ? gh - 1 : p); if (from > top) { const int k = from; from = top; top = k; } for (int y = from; y <= top + 1 && y < gh; ++y) px[(gy + y) * W + gx + x] = 0x6fd08c; }
    ComPtr<ID3D11Texture2D> bb; if (FAILED(rd->renderWindow[0].swapChain->GetBuffer(0, IID_PPV_ARGS(&bb)))) return; D3D11_TEXTURE2D_DESC d; bb->GetDesc(&d); picW = d.Width; picH = d.Height; if (d.Width < W + 96u || d.Height < H + 96u) return;
    const int kind = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? 1 : d.Format == DXGI_FORMAT_R10G10B10A2_UNORM ? 2 : d.Format == DXGI_FORMAT_B8G8R8A8_UNORM ? 3 : d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 4 : 0;   // 4: HDR output, whose picture holds the same signal values as numbers from 0 to 1 (docs\port\hdr_output.md 3.2)
    if (!kind) { dead = true; Log("counter: the picture's format is %d: not drawn", (int)d.Format); return; }
    static USHORT half[256]; if (kind == 4 && !half[255]) for (int i = 1; i < 256; ++i) { int e; const float m = frexpf(i / 255.0f, &e); half[i] = (USHORT)(((e + 14) << 10) + (int)((m * 2 - 1) * 1024 + 0.5f)); }
    static std::vector<UINT> out(W * H); static std::vector<UINT64> wide; if (kind == 4 && wide.empty()) wide.resize(W * H); static bool filled = false; if (!filled) { filled = true; whole = true; } const int y0 = whole ? 0 : gy, y1 = whole ? H : gy + gh; for (int i = y0 * W; i < y1 * W; ++i) { const UINT c = px[i], r = c >> 16 & 255, g_ = c >> 8 & 255, b = c & 255; if (kind == 4) { wide[i] = 0x3c00ull << 48 | (UINT64)half[b] << 32 | (UINT64)half[g_] << 16 | half[r]; continue; } out[i] = kind == 1 ? 0xff000000u | b << 16 | g_ << 8 | r : kind == 3 ? 0xff000000u | c : 0xc0000000u | (b * 1023 / 255) << 20 | (g_ * 1023 / 255) << 10 | r * 1023 / 255; }
    static ComPtr<ID3D11Texture2D> tex; static ComPtr<ID3D11Device> of; static DXGI_FORMAT as = DXGI_FORMAT_UNKNOWN; ComPtr<ID3D11Device> dev; bb->GetDevice(&dev); ComPtr<ID3D11DeviceContext> ctx; if (dev) dev->GetImmediateContext(&ctx); if (!ctx) return;
    if (!tex || of != dev || as != d.Format) { of = dev; as = d.Format; D3D11_TEXTURE2D_DESC t = {}; t.Width = W; t.Height = H; t.MipLevels = t.ArraySize = 1; t.Format = d.Format; t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_DEFAULT; t.BindFlags = D3D11_BIND_SHADER_RESOURCE; tex.Reset(); filled = false; if (FAILED(dev->CreateTexture2D(&t, nullptr, &tex))) { dead = true; Log("counter: no texture"); return; } }
    const D3D11_BOX part = { 0, (UINT)y0, 0, (UINT)W, (UINT)y1, 1 }; ctx->UpdateSubresource(tex.Get(), 0, &part, kind == 4 ? (const void*)(wide.data() + y0 * W) : out.data() + y0 * W, kind == 4 ? W * 8 : W * 4, 0); ctx->CopySubresourceRegion(bb.Get(), 0, 48, 48, 0, tex.Get(), 0, nullptr);
    static double spent = 0; static int n = 0; spent += NowMs() - now; if (++n == 600) { Log("counter: %.3f ms a frame", spent / n); spent = 0; n = 0; }
}
}   // namespace campath
}
