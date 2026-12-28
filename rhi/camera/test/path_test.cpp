// The offline test of rhi\camera\path.inl (F4RHI_PATH, F4RHI_COUNTER): build.ps1 beside it. No game, no window, no graphics card (WARP).
//
// The program sits at the game's address (0x140000000), and the few pieces of the game path.inl touches are made there: the
// console's entry, the player, the world, the player's camera and the task queue with its lock. The clock, the keys and the
// main thread's queue are the test's, so whole sessions (record, F8, play) run in a moment and always the same.
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <iterator>
#include <string>
#include <thread>
#include <vector>
using Microsoft::WRL::ComPtr;

static std::vector<std::string> logged, said;   // log lines; console words
static void Log(const char* f, ...) { char t[1024]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a); logged.push_back(t); }
namespace f4opt { static DWORD Env(const char* name, char* v, DWORD n) { return GetEnvironmentVariableA(name, v, n); } }   // (the settings store: the environment is enough here)
static double clockMs = 1000; static double NowMs() { return clockMs; }
static bool mainThread = true; static bool OnMainThread() { return mainThread; }
static bool g_background = false; static HWND g_gameWindow = reinterpret_cast<HWND>(1); static float g_cameraPos[3];
static struct { int mode = 3; } g;
namespace game { struct RendererWindow { IDXGISwapChain* swapChain; }; struct RendererData { RendererWindow renderWindow[1]; }; }
static char* const kBase = reinterpret_cast<char*>(0x140000000);
static bool ReadPlayerPlace(float* out) { const char* p = *reinterpret_cast<char**>(kBase + 0x5aa4388); if (!p) return false; memcpy(out, p + 0xc0, 32); return true; }
static int keyDown = 0; static SHORT TestKey(int vk) { return vk == keyDown ? (SHORT)0x8000 : 0; } static HWND TestFront() { return g_gameWindow; } static BOOL TestBeep(DWORD, DWORD) { return TRUE; }
#define GetAsyncKeyState TestKey
#define GetForegroundWindow TestFront
#define Beep TestBeep
// what the renderer has and the walk's diagnostics (the pause keys, the hitch report) touch: nothing happens here
static unsigned long long g_presentIndex = 0; static double g_pathSecond = 0; static char g_shotName[64] = ""; static struct { bool armed = false; } g_burst; static void BurstAsk(const char*) {}
namespace hitchrep { static void WholeWalk(bool) {} }
#include "../path.inl"

static int failed = 0, checks = 0;
static void Check(bool ok, const char* what) { ++checks; if (!ok) ++failed; printf("%s: %s\n", ok ? "pass" : "FAIL", what); }
static bool Said(const char* w) { for (auto& s : said) if (s == w) return true; return false; }
static bool Logged(const char* w) { for (auto& s : logged) if (s.find(w) != std::string::npos) return true; return false; }

// ---- the pieces of the game ----
static char *player, *tes, *world, *camera, *queueObj; static void* active[2]; static void* vtable[2]; static long* lockWords; static bool faultInAdd = false, lockSeen = true;
struct Task { UINT64 w[16]; }; static std::vector<Task> tasks;
static void ConsoleStub(const char* c) { said.push_back(c); }
static bool __fastcall AddStub(void*, const UINT64* t) { if (lockWords[1] != 1 || lockWords[0] != (long)GetCurrentThreadId()) lockSeen = false; if (faultInAdd) *reinterpret_cast<volatile int*>(8) = 1; Task k; memcpy(k.w, t, sizeof k.w); tasks.push_back(k); return true; }
static char* At(size_t offset, size_t size) { char* a = kBase + offset; char* page = reinterpret_cast<char*>(reinterpret_cast<UINT_PTR>(a) & ~(UINT_PTR)0xffff); MEMORY_BASIC_INFORMATION m = {}; VirtualQuery(page, &m, sizeof m); if (m.State == MEM_FREE && !VirtualAlloc(page, 0x20000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) return nullptr; (void)size; return a; }
static bool MakeGame()
{
    if (reinterpret_cast<char*>(GetModuleHandleA(nullptr)) != kBase) return false;
    char* con = At(0x125b4a0, 16); char* pl = At(0x5aa4388, 8); char* te = At(0x5aa4288, 8); char* cam = At(0x58ceb28, 8); char* qu = At(0x5ac64f0, 8); lockWords = reinterpret_cast<long*>(At(0x5ac6528, 8)); if (!con || !pl || !te || !cam || !qu || !lockWords) return false;
    con[0] = 0x48; con[1] = (char)0xb8; void* to = reinterpret_cast<void*>(&ConsoleStub); memcpy(con + 2, &to, 8); con[10] = (char)0xff; con[11] = (char)0xe0;   // mov rax, to; jmp rax
    player = static_cast<char*>(calloc(1, 0x1000)); tes = static_cast<char*>(calloc(1, 0x1000)); world = static_cast<char*>(calloc(1, 0x1000)); camera = static_cast<char*>(calloc(1, 0x1000)); queueObj = static_cast<char*>(calloc(1, 0x100));
    memcpy(pl, &player, 8); memcpy(te, &tes, 8); memcpy(cam, &camera, 8); memcpy(qu, &queueObj, 8); memcpy(tes + 0xd8, &world, 8); camera[0x1a4] = 1;
    vtable[1] = reinterpret_cast<void*>(&AddStub); active[0] = vtable; void* a = active; memcpy(queueObj + 0x10, &a, 8); return true;
}
static void Player(float x, float y, float z, float yaw) { float* p = reinterpret_cast<float*>(player + 0xc0); p[0] = 0; p[2] = yaw; p[4] = x; p[5] = y; p[6] = z; *reinterpret_cast<int*>(tes + 0x48) = (int)floorf(x / 4096); *reinterpret_cast<int*>(tes + 0x4c) = (int)floorf(y / 4096); }
static void World(UINT id) { *reinterpret_cast<UINT*>(world + 0x14) = id; void* w = id ? world : nullptr; memcpy(tes + 0xd8, &w, 8); }
static float queuedMost = 0;   // the farthest one frame's tasks moved the player
static void Step1(double ms)   // one frame: the game empties its queue, then the end of the frame
{
    float* p = reinterpret_cast<float*>(player + 0xd0); const float was[2] = { p[0], p[1] };
    for (Task& t : tasks) { const int axis = (int)t.w[3] - 'X'; memcpy(&p[axis], &t.w[4], 4); InterlockedDecrement(reinterpret_cast<long*>(t.w[2] + 0x28)); } const bool any = !tasks.empty(); tasks.clear();
    if (any) { const float d = sqrtf((p[0] - was[0]) * (p[0] - was[0]) + (p[1] - was[1]) * (p[1] - was[1])); if (d > queuedMost) queuedMost = d; }
    clockMs += ms; campath::Tick();
}
static void Run(double seconds, double ms = 8, const std::function<void(double)>& each = nullptr) { for (double t = 0; t < seconds * 1000; t += ms) { if (each) each(t / 1000); Step1(ms); } }
static void Press(int vk) { keyDown = vk; Step1(8); keyDown = 0; Step1(8); }
static void Fresh(const char* path) { campath::mode = -1; campath::state = campath::kWaiting; campath::raw.clear(); campath::way.clear(); campath::worldId = 0; logged.clear(); said.clear(); tasks.clear(); SetEnvironmentVariableA("F4RHI_PATH", path); }
static void WriteText(const char* t) { FILE* f = nullptr; _wfopen_s(&f, campath::FilePath(L"f4rhi_path.txt").c_str(), L"w"); if (f) { fputs(t, f); fclose(f); } }
static void Clean() { for (const wchar_t* n : { L"f4rhi_path.txt", L"f4rhi_path_before.txt", L"f4rhi_path_native.csv", L"f4rhi_path_original.csv" }) DeleteFileW(campath::FilePath(n).c_str()); }

// a walk of 20 s: along a street, round a right-angled corner, a stop of 5 s, on past heading 360
static void WalkAt(double t, float* p)
{
    const double v = 140, w = t < 8 ? t : t < 13 ? 8 : t - 5; const double d = w * v; const float jitter = (float)(1.5 * sin(t * 40)) * (t < 8 || t > 13 ? 1.f : 0.f);
    p[0] = 1000 + (float)(d < 700 ? d : 700) + jitter; p[1] = 1000 + (float)(d < 700 ? 0 : d - 700) - jitter; p[2] = 50; p[3] = (float)(6.0 + (w < 5 ? 0 : (w - 5) * 0.12)); if (p[3] >= 6.2831853f) p[3] -= 6.2831853f;
}

// ---- the counter ----
static void CounterOn(const char* name, DXGI_FORMAT format, bool drawn)
{
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; ComPtr<IDXGISwapChain> sc; HWND w = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 1280, 720, nullptr, nullptr, nullptr, nullptr);   // never shown
    DXGI_SWAP_CHAIN_DESC s = {}; s.BufferDesc.Width = 1280; s.BufferDesc.Height = 720; s.BufferDesc.Format = format; s.SampleDesc.Count = 1; s.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; s.BufferCount = 1; s.OutputWindow = w; s.Windowed = TRUE;
    char what[160]; if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &s, &sc, &dev, nullptr, &ctx))) { sprintf_s(what, "counter %s: no WARP swap chain", name); Check(false, what); DestroyWindow(w); return; }
    ComPtr<ID3D11Texture2D> bb, st; sc->GetBuffer(0, IID_PPV_ARGS(&bb)); ComPtr<ID3D11RenderTargetView> v; dev->CreateRenderTargetView(bb.Get(), nullptr, &v); const float grey[4] = { 0.5f, 0.5f, 0.5f, 1 }; ctx->ClearRenderTargetView(v.Get(), grey);
    game::RendererData rd = {}; rd.renderWindow[0].swapChain = sc.Get(); for (int i = 0; i < 60; ++i) { clockMs += 8; campath::Counter(&rd); }
    D3D11_TEXTURE2D_DESC d; bb->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0; dev->CreateTexture2D(&d, nullptr, &st); ctx->CopyResource(st.Get(), bb.Get());
    D3D11_MAPPED_SUBRESOURCE m; int inside = 0, outside = 0; if (st && SUCCEEDED(ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) { const int bytes = format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4; const char* first = static_cast<char*>(m.pData);
        for (int y = 0; y < 720; ++y) for (int x = 0; x < 1280; ++x) { const char* p = first + y * m.RowPitch + x * bytes; if (memcmp(p, first, bytes)) { if (x >= 48 && x < 648 && y >= 48 && y < 298) ++inside; else ++outside; } } ctx->Unmap(st.Get(), 0); }
    if (drawn && format == DXGI_FORMAT_R16G16B16A16_FLOAT && st && SUCCEEDED(ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) { unsigned most = 0, alpha = 0; for (int y = 48; y < 298; ++y) for (int x = 48; x < 648; ++x) { const unsigned short* p = reinterpret_cast<const unsigned short*>(static_cast<char*>(m.pData) + y * m.RowPitch) + x * 4; for (int c = 0; c < 3; ++c) if (p[c] > most) most = p[c]; alpha |= p[3] ^ 0x3c00; } ctx->Unmap(st.Get(), 0); Check(most == 0x3c00 && !alpha, "counter, floating point: white is 1, nothing is brighter, all of it opaque"); }
    sprintf_s(what, "counter %s: %d of 150000 pixels of its place written, %d outside it", name, inside, outside); Check((drawn ? inside == 150000 : inside == 0) && outside == 0, what); DestroyWindow(w);
}

int main(int argc, char**)
{
    if (argc > 1) {   // the counter: a run of its own, its switch is read once
        SetEnvironmentVariableA("F4RHI_COUNTER", "A CAPTION"); CounterOn("on, 8 bits", DXGI_FORMAT_R8G8B8A8_UNORM, true); CounterOn("on, 10 bits (another device and format)", DXGI_FORMAT_R10G10B10A2_UNORM, true); CounterOn("on, floating point (HDR output)", DXGI_FORMAT_R16G16B16A16_FLOAT, true);
        SetEnvironmentVariableA("F4RHI_COUNTER", "0"); g_presentIndex += 100; CounterOn("switched off while the game runs", DXGI_FORMAT_R16G16B16A16_FLOAT, false); SetEnvironmentVariableA("F4RHI_COUNTER", "1"); g_presentIndex += 100; CounterOn("and on again", DXGI_FORMAT_R16G16B16A16_FLOAT, true);
        printf("%d checks, %d failed\n", checks, failed); return failed ? 1 : 0;
    }
    if (!MakeGame()) { printf("FAIL: the test could not be laid out at the game's addresses\n"); return 1; } Clean(); World(0x3c); Player(0, 0, 50, 6);

    // off
    CounterOn("off", DXGI_FORMAT_R8G8B8A8_UNORM, false);
    const std::vector<char> before(player, player + 0x1000); Fresh(nullptr); Run(20); Check(campath::mode == 0 && said.empty() && logged.empty() && tasks.empty() && !memcmp(before.data(), player, before.size()) && camera[0x1a4] == 1, "off: no console word, no log line, nothing queued, player and camera untouched");
    Fresh("a value much longer than any it knows"); Run(6); Check(campath::mode == 0 && said.empty(), "a value it does not know: off");
    Fresh("play"); Run(6); Check(campath::mode == 0 && said.empty() && Logged("no f4rhi_path.txt"), "play without a route: off, said in the log");

    // one move
    const long refs = *reinterpret_cast<long*>(player + 0x28); campath::Step s = { 0, 1, 2, 3, 0.1f, -1 }; bool ok = campath::Put(s); const float* a = reinterpret_cast<float*>(player + 0xc0); float v0 = 0; if (tasks.size() == 3) memcpy(&v0, &tasks[2].w[4], 4);
    Check(ok && tasks.size() == 3 && tasks[0].w[0] == 0x1b && tasks[0].w[1] == 0x1007 && tasks[0].w[2] == (UINT64)player && tasks[0].w[3] == 'X' && v0 == 3 && *reinterpret_cast<long*>(player + 0x28) == refs + 3 && fabsf(a[2] - 5.2831853f) < 1e-5f, "a move: three tasks, one reference each, heading brought into 0 to 360");
    Check(lockSeen && !lockWords[0] && !lockWords[1], "a move: the queue's lock held while adding, free afterwards"); *reinterpret_cast<long*>(player + 0x28) = refs; tasks.clear();
    lockWords[0] = (long)GetCurrentThreadId(); lockWords[1] = 1; const auto keep = vtable[1]; vtable[1] = reinterpret_cast<void*>(+[](void*, const UINT64*) -> bool { return false; }); campath::Put(s); vtable[1] = keep;
    Check(lockWords[1] == 1 && lockWords[0] == (long)GetCurrentThreadId() && *reinterpret_cast<long*>(player + 0x28) == refs, "a refused move under this thread's own lock: the lock stays as it was, no reference left over"); lockWords[0] = lockWords[1] = 0;
    faultInAdd = true; ok = campath::Put(s); faultInAdd = false; Check(!ok && !lockWords[0] && !lockWords[1], "an access violation in the game's queue: survived, the lock given back"); tasks.clear(); *reinterpret_cast<long*>(player + 0x28) = refs;
    char* const none = nullptr; memcpy(kBase + 0x5aa4388, &none, 8); Check(!campath::Put(s), "no player: nothing done"); memcpy(kBase + 0x5aa4388, &player, 8);

    // record
    SetEnvironmentVariableA("F4RHI_CONSOLE_MENU", "coc Somewhere|say again"); Fresh("record"); float w[4]; WalkAt(0, w); Player(w[0], w[1], w[2], w[3]); World(0); Run(1); World(0x3c); Run(3); Check(said.empty(), "record: four seconds of calm first"); Run(3); Check(Said("SetInChargen 1 1 1") && Said("tcai") && !Said("tcl") && Logged("ready to record"), "record: ready, saving off, people quiet, collision still on");
    World(0); Press(VK_F7); Check(campath::state == campath::kReady, "record: no start in an interior"); World(0x3c);
    Press(VK_F7); Check(campath::state == campath::kRunning, "record: F7 starts"); Run(2); said.clear(); Press(VK_F8); Check(Said("coc Somewhere") && Said("say again") && campath::raw.empty() && campath::state == campath::kWaiting, "record: F8 drops the take and runs each start command"); Run(6); Check(campath::state == campath::kReady && Said("SetInChargen 1 1 1") && !Said("tcai") && !Said("tgm"), "record: ready again after F8, the switch-over words not said twice");
    Press(VK_F7); const auto walk = [&](double t) { WalkAt(t, w); Player(w[0], w[1], w[2], w[3]); }; Run(20, 7, walk); Press(VK_F7); Check(Logged("written to f4rhi_path.txt") && campath::state == campath::kReady, "record: F7 ends and writes");
    const auto kept = campath::raw; UINT was = campath::worldId; Check(campath::ReadRaw() && campath::raw.size() == kept.size() && campath::worldId == was, "the file read back holds every step and the world"); float most = 0; for (size_t i = 0; i < kept.size() && i < campath::raw.size(); ++i) most = std::max(most, std::max(fabsf(kept[i].x - campath::raw[i].x), fabsf(kept[i].yaw - campath::raw[i].yaw) * 100)); Check(most < 0.01f, "the steps read back are the steps written");
    Press(VK_F7); Run(1, 7, walk); Player(9000, 0, 50, 0); Step1(8); Check(Logged("(the player was moved)"), "record: ends when the player is moved"); campath::WriteRaw();

    // smoothing
    campath::raw = kept; campath::Smooth(); const auto& way = campath::way; float stray = 0, turn = 0, jump = 0; for (auto& q : way) { float d = 1e9f; for (size_t i = 0; i + 1 < kept.size(); ++i) d = std::min(d, campath::Flat(q, kept[i], kept[i + 1])); stray = std::max(stray, d); }
    const double end = way.back().t; for (double t = 0; t < end; t += 1 / 240.0) { const auto p = campath::At(t), q = campath::At(t + 1 / 240.0); jump = std::max(jump, sqrtf((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y))); turn = std::max(turn, fabsf(p.yaw - q.yaw)); }
    char t[200]; sprintf_s(t, "smoothed: at most %.2f units beside the walk (%.0f allowed), at most %.2f units and %.4f radians between samples of 1/240 s", stray, campath::kStray, jump, turn); Check(stray <= campath::kStray && jump < 2 && turn < 0.01f, t);
    sprintf_s(t, "standing still cut: %.2f s of a walk of 20 s with a stop of 5 s", end); Check(end > 15.5 && end < 17.5, t); const auto e0 = campath::At(-5), e1 = campath::At(end + 5); Check(e0.x == way.front().x && e1.x == way.back().x, "before the start and after the end: the ends");
    campath::raw.assign(20, kept[0]); for (int i = 0; i < 20; ++i) campath::raw[i].t = i * 0.001; campath::Smooth(); Check(!campath::way.empty() && isfinite(campath::At(0.5).x), "a route of an instant: no fault");

    // a damaged file
    std::string bad = "world 0000003c\nnonsense\nnan 1 2 3 4 5\n-4 1 2 3 4 5\n1e30 1 2 3 4 5\n"; for (int i = 0; i < 20; ++i) { char l[100]; sprintf_s(l, "%d %s 0 0 0 0\n", i, i == 5 ? "nan" : "1"); bad += l; if (i == 7) bad += l; } bad += std::string(3000, '9') + "\n"; WriteText(bad.c_str());
    ok = campath::ReadRaw(); bool rises = true; for (size_t i = 1; i < campath::raw.size(); ++i) rises &= campath::raw[i].t > campath::raw[i - 1].t; sprintf_s(t, "a damaged file: %zu usable lines kept, in order", campath::raw.size()); Check(ok && rises && campath::raw.size() == 19, t);

    // play, held on the way
    campath::raw = kept; campath::worldId = 0x3c; campath::WriteRaw(); Fresh("play"); World(0x3c); Player(500, 500, 50, 0); Check(!campath::Holding(), "hold: nothing asked, nothing held"); Run(15); campath::WalkTo("2"); Press(VK_F7); Run(4); Check(campath::Holding(), "hold: the list waits while the walk is on its way"); Run(4);
    { const auto at = campath::At(2); const float x1 = *reinterpret_cast<float*>(player + 0xd0); Run(3); const float x2 = *reinterpret_cast<float*>(player + 0xd0); Check(!campath::Holding() && campath::stopped && fabsf(x1 - at.x) < 0.01f && x1 == x2, "hold: the player stands at that second of the walk"); }
    campath::WalkTo("go"); queuedMost = 0; Run(1); Check(queuedMost > 0 && queuedMost < 3, "hold: goes on from there without a jump"); campath::stopAt = -1; campath::stopped = false; *reinterpret_cast<long*>(player + 0x28) = refs;

    // play
    campath::raw = kept; campath::worldId = 0x3c; campath::WriteRaw(); Fresh("play"); World(0x3c); Player(30000, 30000, 50, 0); Run(5); Check(Said("tcl") && Said("tm") && Said("cow Commonwealth 0 0"), "play: collision and menus off, brought to the route's cell"); Player(500, 500, 50, 0); Run(10); Check(campath::state == campath::kReady, "play: at the start, ready");
    float x = *reinterpret_cast<float*>(player + 0xd0); Check(fabsf(x - campath::way[0].x) < 0.01f, "play: the player stands at the route's start"); Press(VK_F7); Run(3.1); queuedMost = 0; Run(8); sprintf_s(t, "play: no frame moved the player more than %.2f units", queuedMost); Check(campath::state == campath::kRunning && queuedMost > 0.5f && queuedMost < 3, t);
    World(0); Step1(8); Check(tasks.empty(), "play: nothing is moved in an interior or during a load"); World(0x3c); Run(12); Check(Logged("played in the native renderer") && GetFileAttributesW(campath::FilePath(L"f4rhi_path_native.csv").c_str()) != INVALID_FILE_ATTRIBUTES, "play: ends, writes its frames"); Check(!lockWords[0] && !lockWords[1] && *reinterpret_cast<long*>(player + 0x28) - refs == (long)tasks.size(), "play: lock free and no reference lost over the whole play"); Check(camera[0x1a4] == 0, "play: the idle camera is held off");
    campath::worldId = 0x10b; campath::raw = kept; campath::WriteRaw(); Fresh("play"); Run(6); Check(campath::mode == 0 && said.empty() && Logged("go there first"), "play: a route of another world is refused, with a line in the log");

    Clean();
    printf("%d checks, %d failed\n", checks, failed); return failed ? 1 : 0;
}
