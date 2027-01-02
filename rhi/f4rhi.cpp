// f4rhi.dll: the modern-toolset side of the renderer boundary.
//
// The game (built with Visual C++ 2012) loads this DLL by name and calls plain C exports. Nothing but C types and COM
// interface pointers crosses the boundary (check A1 of the project's log). The game runs unchanged without this DLL:
// every changed game function looks its export up by name and keeps its original body as the fallback.
//
// This file is the DLL's one large translation unit: F4RHI_CreateDeviceAndSwapChain (what the game calls in place of
// D3D11CreateDeviceAndSwapChain) and the other F4RHI_* exports, the per-frame entry F4RHI_Frame, the ray tracing scene
// gathered from the game's geometry, and the glue for the passes kept in the sub-folders (native\ the Direct3D 11
// interfaces implemented on Direct3D 12, rt\ the ray tracing passes, sun\, dlss\, hdr\, fg\, mv\, cull\, hitch\,
// lighting\, options\), whose .inl files are included here. Design and history: docs\port\CHANGES.md (2 the
// architecture and the table of changed game functions, 3 each area, 4 every switch); docs\port\release_defaults.md
// for what is on when nothing is set.
//
// F4RHI_MODE chooses what the game's Direct3D 11 calls reach: `native` (the play configuration) the layer of
// rhi\native on a Direct3D 12 device; unset (with F4RHI_DEFAULTS=0) a Direct3D 11 device with a Direct3D 12 device
// beside it; `on12` Microsoft's D3D11On12, the first stage of the port, kept for comparison; `dx11` every export
// passes straight through to Direct3D 11. F4RHI_DEBUG=1 and F4RHI_D3D12_DEBUG=1 turn on the Direct3D debug layers.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <memory>
#include <windows.h>
#include <d3d11_4.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <stddef.h>
#include <share.h>
#include <tlhelp32.h>
#include <string>
#include <stdarg.h>
#include <stdio.h>
#include <algorithm>
#include <psapi.h>
#include <atomic>
#include <unordered_set>
#include <math.h>
#include <mutex>
#include <array>
#include <map>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>

using Microsoft::WRL::ComPtr;

// ---------------------------------------------------------------------------------------------------------------------
// log
// ---------------------------------------------------------------------------------------------------------------------
// A line is put together on the thread that says it and written to the file by a thread of the log's own: the lines the game's main thread
// says every 600 frames (up to 66 in one frame) took it 0.4 ms, at worst 1.8, most of that in the file system. The writer is woken by the first
// line of an empty queue, so a line reaches the file within a fraction of a millisecond. LogDrain writes what is left at once, on the caller's thread.
static CRITICAL_SECTION g_logLock, g_logWrite;   // the queue; the file (one writer at a time, in the queue's order)
static FILE* g_log; static std::string g_logQueue, g_logOut; static HANDLE g_logWake; static bool g_logOwnThread;

static void LogDrain()
{
    if (!g_log) return;
    EnterCriticalSection(&g_logWrite);
    EnterCriticalSection(&g_logLock); g_logOut.swap(g_logQueue); LeaveCriticalSection(&g_logLock);
    if (!g_logOut.empty()) { fwrite(g_logOut.data(), 1, g_logOut.size(), g_log); fflush(g_log); g_logOut.clear(); }
    LeaveCriticalSection(&g_logWrite);
}
static DWORD WINAPI LogWriter(void*)
{
    SetThreadDescription(GetCurrentThread(), L"f4rhi log"); for (;;) { WaitForSingleObject(g_logWake, INFINITE); LogDrain(); }
}
static void Log(const char* fmt, ...)
{
    if (!g_log) return;
    char line[1024]; SYSTEMTIME t; GetLocalTime(&t); std::string more;
    const int head = snprintf(line, sizeof line, "%02d:%02d:%02d.%03d [%5lu] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentThreadId()), room = (int)sizeof line - head;
    va_list a; va_start(a, fmt); const int n = vsnprintf(line + head, room, fmt, a); va_end(a); if (n < 0) return;
    if (n >= room) { more.resize((size_t)n + 1); va_start(a, fmt); vsnprintf(&more[0], more.size(), fmt, a); va_end(a); more.resize(n); }   // a long line: once more, with room
    EnterCriticalSection(&g_logLock);
    const bool first = g_logQueue.empty(); g_logQueue.append(line, more.empty() ? head + n : head); g_logQueue += more; g_logQueue += '\n';
    LeaveCriticalSection(&g_logLock);
    if (!g_logOwnThread) LogDrain(); else if (first) SetEvent(g_logWake);
}
void HookLog(const char* fmt, ...) { char s[1024]; va_list a; va_start(a, fmt); vsnprintf(s, sizeof s, fmt, a); va_end(a); Log("%s", s); }   // hooks\hooks.cpp

// native mode (rhi/native/n11.cpp)
extern "C" void N11_MarkExposure(ID3D11PixelShader* toneMap);
extern "C" HRESULT N11_Create(IDXGIAdapter* adapter, UINT flags, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context);
extern "C" void N11_SetLog(void (*log)(const char*));
extern "C" void N11_PsoAlias(const void* original, size_t originalSize, const void* bytes, size_t size);   // F4RHI_PSOPLAN: a shader created in place of one of the game's
extern "C" void N11_SetPipelineCache(const wchar_t* path);   // before N11_Create: the file pipeline states are kept in between runs
extern "C" void N11_SetShaderPackage(const wchar_t* path);   // before N11_Create: the file of replacement (DXIL) shaders
extern "C" unsigned long long N11_Draws();
extern "C" void N11_Trace(int on);
#include "native/f4geo.h"
#include "lighting/ggx_hook.h"   // GGX lighting: replacement light and composite shaders (F4RHI_GGX, docs/port/lighting_ggx.md)
#include "game.h"               // the two versions of the game: RVA, VER
#include "fg/f4fg.h"            // frame generation (F4RHI_FG; docs/port/frame_generation.md)
#include "fg/f4reflex.h"        // latency: Reflex through NvAPI (F4RHI_REFLEX; docs/port/frame_generation.md section 11)
#include "cull/f4cull_core.h"   // feedback occlusion culling (F4RHI_CULL; docs/port/native_culling.md, "C3 as built"); its exports are in cull\f4cull_glue.inl
#include "rt/rt_emissive.h"     // glowing shapes without a lamp as lights (F4RHI_EMISSIVE_LIGHTS; docs/port/rt_emissive.md)
#include "rt/rt_lightclass.h"   // which local lights are fixtures, effects or fills (F4RHI_LIGHTFILL, F4RHI_LIGHTCENSUS; docs/port/rt_lights.md 8)
#include "rt/rt_nrd.h"          // NVIDIA's NRD in place of the passes' own denoiser (F4RHI_RTDENOISE=nrd; docs/port/rt_nrd.md)
#include "dlss/f4rr.h"          // >>> F4RHI_DLSS_RR hunk 1 of 8 <<< DLSS Ray Reconstruction and the shared description of the upscaler's inputs (docs/port/dlss_rr.md)
#include "upscale/f4up.h"   // F4RHI_UPSCALER: AMD FSR and Intel XeSS in the place of DLSS Super Resolution
#include "rt/rt_cache.h"        // the further bounces from a world-space radiance cache (F4RHI_GI_BOUNCES, F4RHI_GI_CACHE; docs/port/rt_bounces.md)
#include "classic/covered.h"    // the classic view: where outdoors something is overhead
#include "rt/rt_restir_gi.h"    // the indirect light with reservoirs in place of rtp::Passes::Gi (F4RHI_GI=restir; docs/port/rt_restir_gi.md)
#include "rt/rt_thin.h"         // which triangles of a cut-out mesh are thin sheets (F4RHI_RTTRANSMIT; docs/port/rt_transmission.md)
#include "rt/rt_passes.h"       // soft sun shadows and one-bounce indirect light with their denoiser (F4RHI_SOFTSHADOWS, F4RHI_GI; docs/port/rt_next.md)
#include "rt/rt_pipboy.h"       // the player's own light in the lamp pass, and as a flashlight (F4RHI_PIPBOYSHADOW, F4RHI_PIPBOYLIGHT_MODE; docs/port/rt_pipboy.md)
#include "options/options.h"    // the settings store: f4rhi.ini under the environment for the user-facing switches (docs/port/options_menu.md)
#include "submit_thread.h"      // command lists handed to the queue on a thread of its own (F4RHI_SUBMITTHREAD)
#include "classic/goways.h"
#include "classic/inplan.h"
#include "classic/cutplan.h"
#include "classic/cutobj.h"
#include "classic/objsrc.h"
#pragma push_macro("small")   // (rpcndr.h)
#undef small
#include "classic/objplan.h"
#include "classic/objpieces.h"
#include "classic/flash.h"        // ... what the card draws of each, and what flashes
#include "classic/needless.h"
#include "classic/cutpoint.h"     // ... and whether what a ray has met is still drawn
#include "classic/singles.h"
#include "classic/wires.h"
#pragma pop_macro("small")
#include <deque>
#include "classic/meter.h"        // the classic view's own light meter
#include "classic/persons.h"    // ... and whose a shape without bones is
#include "classic/view.h"       // the classic mode's camera and hexes as numbers (docs/classic/DESIGN.md)
#include "hitch.h"              // hitch: where a long frame of the main thread went (F4RHI_HITCH; docs/port/hitches.md)
#include "rt/rt_gputime.h"      // GPU time of the ray tracing passes from timestamp queries, never waited for (the "gpu time:" log line; docs/port/rt_scale.md)
extern "C" int N11_GeoBegin(const F4GeoRun* run); extern "C" void N11_GeoDraw(const F4GeoDraw* draw); extern "C" void N11_GeoEnd(); extern "C" void N11_GeoStats(unsigned long long* out); extern "C" void N11_GeoWorkerStats(unsigned long long* out);   // draw packets (native/n11_geo.h)
// [gpu4k] GPU time per pass (F4RHI_GPUPROF; native\n11_gpuprof.h, docs/port/gpu_cost_4k.md): whether it is on, the stage the passes drawn from now on are listed under, a texture's name in the table
extern "C" int N11_GpuProf(); extern "C" void N11_GpuProfStage(const char* name); extern "C" void N11_GpuProfLabel(ID3D11Resource* r, const char* name);
extern "C" ID3D12Device* N11_Device12(); extern "C" ID3D12CommandQueue* N11_Queue12(); extern "C" ID3D12Resource* N11_Resource12(ID3D11Resource* r); extern "C" void N11_Park(ID3D11Resource* r);

static char g_dlssDump[48];   // "dlssdump [NAME]" in the F4RHI_CONSOLE list: the next DLSS evaluate saves its colour, depth and motion inputs as pictures
static float g_rtToSun[4] = {}, g_rtSunZ[2] = { 9, -9 };   // the sun the rhi\rt passes of this frame were given (and whether it was read), lowest and highest z so far
static int g_sunMaskPath = 0; static unsigned long long g_sunMaskSoft = 0, g_sunMaskHard = 0;   // the sun mask of the frame being drawn: 1 the soft one (rhi\rt), 2 the one-ray mask in its place
static bool g_shotDumped;   // a dump for the shot asked for was made in this frame: the shot is taken of the same one
static double g_pathSecond = -1;   // the second of the played walk (camera/path.inl; -1: none)
static char g_shotName[64];   // "shot NAME" in the F4RHI_CONSOLE list: the frame being finished is saved under that name
static bool g_cutTimed = false; static double g_cutMs = 0;   // only while a `measure&` runs: what the cutaway took of the game's thread this frame
static int g_sunKind = 0;   // what the game was told about the sun's cascades this frame: 0 not asked, 1 all of them (no answer), 2 accumulated but not drawn, 3 left out (the `measure` entry splits its frames by it)
static int g_sunPlan = -1;   // F4RHI_SUNCASCADES, or "suncascades N" in the F4RHI_CONSOLE list (test)
static unsigned long long g_sunAskedAt = 0;   // present index + 1 of the last frame the game asked stage 2
static unsigned long long g_sunMaskDoneAt = 0;   // present index + 1 of the last frame whose sun shadow mask was traced and applied; 0: none, or the last try failed
static thread_local unsigned t_runPackets; static thread_local unsigned long long t_runId, t_bucketState, t_bucketViews;   // the calling thread's current run of draw packets
static std::atomic<unsigned long long> g_runBins[10], g_runBinPackets[10], g_runEmpty;   // runs by length (1, 2-3, 4-7, ... 512 and more) and the packets in them
static struct { bool on = false; unsigned long long packets = 0, frames = 0, sumState = 0, sumFull = 0, sumPackets = 0; std::unordered_set<unsigned long long> state, full; } g_geoBuckets;   // F4RHI_GEOSTATS=1
static int g_geoHold = 0, g_geoSplit = -1;   // "geo 0" / "split N" in the F4RHI_CONSOLE list: packets refused (the game runs its own loop), packets split as the game splits oversized ones (tests)
static unsigned long long g_geoStateOnly; static unsigned g_geoMaxTex, g_geoMaxRes;   // draw packets that only set state; most textures / views seen in one packet

// F4RHI_BACKGROUND=1 (test runs while somebody uses the machine): see BackgroundHooks near DllMain. The bridge's own keys are off with it.
static bool g_background, g_backgroundOnTop;
static double g_rampLogUntil; static bool g_rampLogStart;   // console entry `ramplog N`
static SHORT KeyDownState(int vk);
extern "C" void N11_SetTuning(int index, float value);   // native/n11.cpp: the module's own constants for the light shaders
static bool EnvIs(const char* name, const char* value)
{
    char b[32]; DWORD n = f4opt::Env(name, b, sizeof b);   // (the settings store for the names in its table, the environment for the rest)
    return n && n < sizeof b && _stricmp(b, value) == 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// shared state: what later stages need from stage 1
// ---------------------------------------------------------------------------------------------------------------------
struct State {
    ComPtr<ID3D12Device> device12;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D11Device> device11;
    ComPtr<ID3D11DeviceContext> context11;
    ComPtr<ID3D11On12Device> on12;
    bool tearing = false;
    int mode = 0;   // 0 Direct3D 11 only, 1 Direct3D 12 with the game on D3D11On12, 2 two devices
    // two-device mode: what keeps the game's Direct3D 11 device and our Direct3D 12 device in step
    ComPtr<ID3D11Device5> device11_5;
    ComPtr<ID3D11DeviceContext4> context11_4;
    ComPtr<ID3D11Fence> fence11;       // one fence, seen from both devices
    ComPtr<ID3D12Fence> fence12;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    UINT64 fenceValue = 0;
};
static State g;
// Two-device and native mode both run the Direct3D 12 passes beside the game's Direct3D 11 calls. With two devices a shared
// fence orders them; in native mode there is one device and one queue, so submitting the game's pending commands is enough.
static bool Bridged() { return g.mode == 2 || g.mode == 3; }
static HRESULT Signal11(UINT64 value) { if (g.mode != 3) return g.context11_4->Signal(g.fence11.Get(), value); g.context11->Flush(); return subq::Signal(g.queue.Get(), g.fence12.Get(), value); }
static HRESULT Wait11(UINT64 value) { return g.mode != 3 ? g.context11_4->Wait(g.fence11.Get(), value) : S_OK; }

// ---------------------------------------------------------------------------------------------------------------------
// frame times, written to the log every 1000 frames: the same measurement in both modes (BASELINE_CHECKS.md B6, A6)
// ---------------------------------------------------------------------------------------------------------------------
static int g_statBucket = 0;   // which of two states the frame ran in (an A/B switch): frame times are also averaged per state
struct FrameStats {
    double bucketMs[2] = {}; long bucketCount[2] = {};
    LARGE_INTEGER last = {}, freq = {};
    std::vector<double> ms;
    void Frame(const char* mode)
    {
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        if (!freq.QuadPart) { QueryPerformanceFrequency(&freq); last = now; ms.reserve(1000); return; }
        ms.push_back((now.QuadPart - last.QuadPart) * 1000.0 / freq.QuadPart); last = now;
        if (ms.back() < 50) { bucketMs[g_statBucket & 1] += ms.back(); ++bucketCount[g_statBucket & 1]; }   // hitches left out
        if (ms.size() < 1000) return;
        double sum = 0; for (double v : ms) sum += v;
        std::sort(ms.begin(), ms.end());
        size_t low = ms.size() * 99 / 100;
        if (bucketCount[0] > 50 && bucketCount[1] > 50) Log("frames by switch state: off %.2f ms (%ld frames), on %.2f ms (%ld frames)", bucketMs[0] / bucketCount[0], bucketCount[0], bucketMs[1] / bucketCount[1], bucketCount[1]);
        bucketMs[0] = bucketMs[1] = 0; bucketCount[0] = bucketCount[1] = 0;
        Log("frames [%s]: average %.2f ms (%.0f fps), median %.2f ms, 1%% low %.2f ms (%.0f fps), worst %.2f ms", mode, sum / ms.size(),
            1000.0 * ms.size() / sum, ms[ms.size() / 2], ms[low], 1000.0 / ms[low], ms.back());
        ms.clear();
    }
};

// ---------------------------------------------------------------------------------------------------------------------
// the swap chain the game sees
// ---------------------------------------------------------------------------------------------------------------------
// F4RHI_FPSCAP=n (test, check P8): presents are held to n a second, by a sleep and then a short spin before the call, on
// whichever thread presents (the loading screen's thread as well). "fpscap N" in the F4RHI_CONSOLE list changes it.
static std::atomic<int> g_fpsCap{ -1 };
static void OptionsLog(); static void OptionsTick();   // options\options_glue.inl
static void FrameCap()
{
    { static std::atomic<bool> said{ false }; if (!said.exchange(true)) OptionsLog(); OptionsTick(); }
    int cap = g_fpsCap.load(std::memory_order_relaxed);
    if (cap < 0) { char e[16]; cap = f4opt::Env("F4RHI_FPSCAP", e, sizeof e) ? atoi(e) : 0; if (cap < 0) cap = 0; g_fpsCap = cap; if (cap) Log("present: held to %d a second (F4RHI_FPSCAP)", cap); }
    static LARGE_INTEGER freq, next; static SRWLOCK lock = SRWLOCK_INIT;
    if (!cap) return;
    AcquireSRWLockExclusive(&lock);
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now; QueryPerformanceCounter(&now); LONGLONG step = freq.QuadPart / cap;
    if (!next.QuadPart || now.QuadPart - next.QuadPart > step * 4) next.QuadPart = now.QuadPart;   // first frame, or far behind: start again from here
    LONGLONG wait = next.QuadPart - now.QuadPart;
    if (wait > 0) {
        LONGLONG ms = wait * 1000 / freq.QuadPart; if (ms > 2) Sleep((DWORD)(ms - 2));
        do { YieldProcessor(); QueryPerformanceCounter(&now); } while (now.QuadPart < next.QuadPart);
    }
    next.QuadPart += step;
    ReleaseSRWLockExclusive(&lock);
}
// Asked by the game's BSTimer::Update and its loading-screen loop (docs/port/frame_time.md 4.5): bit 0, the timers use the
// sub-millisecond delta; bits 1-6, the corrections of include/f4rhi_frametime.h (cloth 2, slow-motion ramp 4, per-frame factors 8, input 0x10, streaming 0x20, loading screen at a fixed rate 0x40); bits 8-15, milliseconds to sleep after each loading-screen frame (with 0x40: its frame interval). F4RHI_FRAMETIME (default 0: the
// game as it was), "frametime N" in the F4RHI_CONSOLE list. A plain read: called from several threads, some holding the renderer lock.
static unsigned FrameTimeEnv() { char e[16]; return GetEnvironmentVariableA("F4RHI_FRAMETIME", e, sizeof e) ? (unsigned)strtoul(e, nullptr, 0) & 0xff7fu : 0; }
static std::atomic<unsigned> g_frameTimeFlags{ FrameTimeEnv() };
extern "C" __declspec(dllexport) unsigned int __cdecl F4RHI_FrameTimeFlags(void) { return g_frameTimeFlags.load(std::memory_order_relaxed); }
// F4RHI_REFLEX (the block "Latency" further down): markers around the game's Present, the frame start when the game does not tell it, the end of it all.
extern "C" { static bool ReflexPresentBegin(); static void ReflexPresentEnd(bool marked); static void ReflexGone(); static void ReflexConsole(const char* command); static void FgShotAsk(const char* name); }   // defined inside the file's extern "C" part
// The game aims at 60 pictures a second divided by iPresentInterval:Display (BSGraphics::CreateD3DAndSwapChain 0x141d17460): with the usual 1 it asks for every 2nd refresh of a 120 Hz display
// and every 3rd of a 144 Hz one, so 60 and 48 a second at most. Its speed is right at any rate here (F4RHI_FRAMETIME), so 1 now means every refresh. 2 and more, set by hand, stay
// as the game works them out. A driver with vertical sync forced on hides all of this. F4RHI_SYNC=n: that interval, whatever the game asks for.
static bool PresentIntervalIsOne() { __try { const char* const s = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x384fcb0), * const name = *reinterpret_cast<const char* const*>(s + 0x10); return name && !strcmp(name, "iPresentInterval:Display") && *reinterpret_cast<const UINT*>(s + 8) == 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static UINT EveryRefresh(UINT asked)
{
    static const bool one = PresentIntervalIsOne(); static std::atomic<bool> said{ false };
    if (!said.exchange(true)) Log("present: the game asks for a picture at every %u. refresh of the display; %s", asked, one ? "it gets every refresh (iPresentInterval=1)" : "kept (iPresentInterval is not 1)");
    return one ? 1 : asked;
}
class ProxySwapChain final : public IDXGISwapChain {
public:
    ProxySwapChain(ComPtr<IDXGISwapChain3> real, const DXGI_SWAP_CHAIN_DESC& asked, UINT realFlags)
        : m_real(real), m_real3(real), m_asked(asked), m_realFlags(realFlags) {}
    // Direct3D 11 mode: every call goes to the game's own swap chain; the proxy only measures frame times.
    explicit ProxySwapChain(ComPtr<IDXGISwapChain> direct) : m_real(direct), m_asked(), m_realFlags(0) {}

    HRESULT CreateBuffers()
    {
        DXGI_SWAP_CHAIN_DESC1 d; HRESULT hr = m_real3->GetDesc1(&d);
        if (FAILED(hr)) return hr;
        m_wrapped.resize(d.BufferCount);
        for (UINT i = 0; i < d.BufferCount; ++i) {
            ComPtr<ID3D12Resource> buffer;
            if (FAILED(hr = m_real3->GetBuffer(i, IID_PPV_ARGS(&buffer)))) return hr;
            D3D11_RESOURCE_FLAGS flags = {}; flags.BindFlags = D3D11_BIND_RENDER_TARGET;
            // In and out state are both PRESENT: 11On12 makes the transitions it needs between acquire and release.
            hr = g.on12->CreateWrappedResource(buffer.Get(), &flags, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT,
                                               IID_PPV_ARGS(&m_wrapped[i]));
            if (FAILED(hr)) return hr;
        }
        D3D11_TEXTURE2D_DESC t = {};
        t.Width = d.Width; t.Height = d.Height; t.MipLevels = 1; t.ArraySize = 1; t.Format = d.Format; t.SampleDesc.Count = 1;
        t.Usage = D3D11_USAGE_DEFAULT; t.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (m_asked.BufferUsage & DXGI_USAGE_SHADER_INPUT) t.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
        if (m_asked.BufferUsage & DXGI_USAGE_UNORDERED_ACCESS) t.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
        if (FAILED(hr = g.device11->CreateTexture2D(&t, nullptr, &m_gameBuffer))) return hr;
        m_asked.BufferDesc.Width = d.Width; m_asked.BufferDesc.Height = d.Height;
        Log("buffers: %ux%u format %d, %u back buffers", d.Width, d.Height, (int)d.Format, d.BufferCount);
        return S_OK;
    }

    void ReleaseBuffers()
    {
        if (!m_real3) return;
        m_gameBuffer.Reset(); m_wrapped.clear();
        g.context11->Flush();   // 11On12 lets go of the D3D12 back buffers only once its pending work is submitted
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDXGIObject) || riid == __uuidof(IDXGIDeviceSubObject) ||
            riid == __uuidof(IDXGISwapChain)) {
            *out = static_cast<IDXGISwapChain*>(this); AddRef(); return S_OK;
        }
        *out = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_refs); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG n = InterlockedDecrement(&m_refs);
        if (!n) { Log("swap chain released"); ReflexGone(); ReleaseBuffers(); delete this; }
        return n;
    }
    // IDXGIObject
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID n, UINT s, const void* d) override { return m_real->SetPrivateData(n, s, d); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID n, const IUnknown* u) override { return m_real->SetPrivateDataInterface(n, u); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID n, UINT* s, void* d) override { return m_real->GetPrivateData(n, s, d); }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** p) override { return m_real->GetParent(riid, p); }
    // IDXGIDeviceSubObject
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** p) override { return m_real3 ? g.device11.Get()->QueryInterface(riid, p) : m_real->GetDevice(riid, p); }
    // IDXGISwapChain
    HRESULT STDMETHODCALLTYPE Present(UINT sync, UINT flags) override
    {
        if (flags & DXGI_PRESENT_TEST) return m_real->Present(sync, flags);
        { static int over = -2; if (over == -2) { char e[8]; over = GetEnvironmentVariableA("F4RHI_SYNC", e, sizeof e) ? atoi(e) : -1; if (over >= 0) Log("present: sync interval %d from F4RHI_SYNC (the game asks for %u)", over, sync); } if (over >= 0) sync = (UINT)over; else if (sync > 1) sync = EveryRefresh(sync); }   // F4RHI_SYNC=0: measurements with frames presented but not held to the display's rate
        FrameCap();
        m_stats.Frame(m_real3 ? "D3D11On12" : g.mode == 2 ? "two devices" : g.mode == 3 ? "native Direct3D 12" : "Direct3D 11");
        if (!m_real3) { const bool marked = ReflexPresentBegin(); const HRESULT hrp = m_real->Present(sync, flags); ReflexPresentEnd(marked); return hrp; }   // both do nothing unless F4RHI_REFLEX or F4RHI_FG is on
        UINT i = m_real3->GetCurrentBackBufferIndex();
        ID3D11Resource* target = m_wrapped[i].Get();
        g.on12->AcquireWrappedResources(&target, 1);
        g.context11->CopyResource(target, m_gameBuffer.Get());
        g.on12->ReleaseWrappedResources(&target, 1);
        g.context11->Flush();
        if (sync == 0 && g.tearing) flags |= DXGI_PRESENT_ALLOW_TEARING;   // the real swap chain is always windowed
        HRESULT hr = m_real->Present(sync, flags);
        if (m_presents < 3 || (FAILED(hr) && hr != DXGI_ERROR_WAS_STILL_DRAWING))
            Log("present %llu: sync %u flags 0x%x -> 0x%08lx", m_presents, sync, flags, hr);
        if (hr == DXGI_ERROR_DEVICE_REMOVED) Log("device removed: reason 0x%08lx", g.device12->GetDeviceRemovedReason());
        if (++m_presents % 3600 == 0) Log("%llu frames presented", m_presents);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT index, REFIID riid, void** out) override
    {
        if (!m_real3) return m_real->GetBuffer(index, riid, out);
        if (index != 0 || !m_gameBuffer) { if (out) *out = nullptr; return DXGI_ERROR_INVALID_CALL; }
        return m_gameBuffer.Get()->QueryInterface(riid, out);
    }
    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL fullscreen, IDXGIOutput* target) override
    {
        if (!m_real3) return m_real->SetFullscreenState(fullscreen, target);
        // A flip-model swap chain refuses to present after an exclusive-fullscreen switch until its buffers are resized,
        // which the game never does (first in-game run: every Present returned DXGI_ERROR_INVALID_CALL). So the real
        // swap chain stays windowed, and "fullscreen" is a borderless window covering the monitor; DXGI stretches the
        // back buffer to it when the sizes differ.
        if (fullscreen && !m_borderless) {
            HWND w = m_asked.OutputWindow; MONITORINFO mi = { sizeof mi };
            if (GetMonitorInfoA(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi)) {
                RECT now; GetWindowRect(w, &now);
                LONG_PTR style = GetWindowLongPtrA(w, GWL_STYLE);
                Log("fullscreen asked: window (%ld,%ld)-(%ld,%ld) style 0x%llx, monitor (%ld,%ld)-(%ld,%ld)", now.left, now.top, now.right, now.bottom,
                    (unsigned long long)style, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom);
                if (!EqualRect(&now, &mi.rcMonitor) || (style & (WS_CAPTION | WS_THICKFRAME))) {
                    SetWindowLongPtrA(w, GWL_STYLE, (style & ~(LONG_PTR)WS_OVERLAPPEDWINDOW) | WS_POPUP | WS_VISIBLE);
                    SetWindowPos(w, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                                 mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
                }
            }
            m_borderless = true;
        }
        if (m_fullscreen != (fullscreen != 0)) Log("SetFullscreenState(%d): borderless window, swap chain stays windowed", fullscreen);
        m_fullscreen = fullscreen != 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* fullscreen, IDXGIOutput** target) override
    {
        if (!m_real3) return m_real->GetFullscreenState(fullscreen, target);
        if (fullscreen) *fullscreen = m_fullscreen;
        if (target) { *target = nullptr; if (m_fullscreen) m_real->GetContainingOutput(target); }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* d) override
    {
        if (!d) return E_POINTER;
        if (!m_real3) return m_real->GetDesc(d);
        DXGI_SWAP_CHAIN_DESC r; HRESULT hr = m_real->GetDesc(&r);
        if (FAILED(hr)) return hr;
        *d = m_asked; d->BufferDesc = r.BufferDesc; d->Windowed = !m_fullscreen;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) override
    {
        Log("ResizeBuffers(%u, %u, %u, %d, 0x%x)", count, width, height, (int)format, flags);
        if (!m_real3) return m_real->ResizeBuffers(count, width, height, format, flags);
        ReleaseBuffers();
        HRESULT hr = m_real->ResizeBuffers(0, width, height, format, m_realFlags);   // 0: keep our own buffer count
        if (FAILED(hr)) { Log("  real ResizeBuffers -> 0x%08lx", hr); return hr; }
        hr = CreateBuffers();
        if (FAILED(hr)) Log("  CreateBuffers -> 0x%08lx", hr);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* d) override { return m_real->ResizeTarget(d); }
    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** o) override { return m_real->GetContainingOutput(o); }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* s) override { return m_real->GetFrameStatistics(s); }
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* c) override { return m_real->GetLastPresentCount(c); }

private:
    ~ProxySwapChain() = default;
    volatile LONG m_refs = 1;
    ComPtr<IDXGISwapChain> m_real;     // the swap chain that presents
    ComPtr<IDXGISwapChain3> m_real3;   // the same one in Direct3D 12 mode; null in Direct3D 11 mode
    FrameStats m_stats;
    DXGI_SWAP_CHAIN_DESC m_asked;
    UINT m_realFlags;
    std::vector<ComPtr<ID3D11Resource>> m_wrapped;   // the D3D12 back buffers, as D3D11 sees them
    ComPtr<ID3D11Texture2D> m_gameBuffer;            // what the game renders its final image into
    unsigned long long m_presents = 0;
    bool m_fullscreen = false;   // what the game believes
    bool m_borderless = false;   // the window has been made to cover the monitor
};

// ---------------------------------------------------------------------------------------------------------------------
// device creation
// ---------------------------------------------------------------------------------------------------------------------
static HRESULT CreateOn12(IDXGIAdapter* gameAdapter, UINT flags, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain,
                          ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
{
    HRESULT hr;
    bool debug = EnvIs("F4RHI_DEBUG", "1");
    if (debug) {
        ComPtr<ID3D12Debug> dbg;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) { dbg->EnableDebugLayer(); Log("D3D12 debug layer on"); }
        else { Log("D3D12 debug layer not available"); debug = false; }
    }
    ComPtr<IDXGIFactory6> factory;
    if (FAILED(hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) { Log("CreateDXGIFactory1 -> 0x%08lx", hr); return hr; }

    // the same adapter the game picked, from our own factory
    ComPtr<IDXGIAdapter1> adapter;
    if (gameAdapter) {
        DXGI_ADAPTER_DESC ad;
        if (SUCCEEDED(gameAdapter->GetDesc(&ad))) factory->EnumAdapterByLuid(ad.AdapterLuid, IID_PPV_ARGS(&adapter));
    }
    if (!adapter && FAILED(hr = factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)))) { Log("no adapter: 0x%08lx", hr); return hr; }
    DXGI_ADAPTER_DESC1 ad1; adapter->GetDesc1(&ad1); Log("adapter: %ls, %llu MB", ad1.Description, (unsigned long long)(ad1.DedicatedVideoMemory >> 20));

    if (FAILED(hr = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&g.device12)))) { Log("D3D12CreateDevice -> 0x%08lx", hr); return hr; }
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {};
    if (SUCCEEDED(g.device12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5))) Log("raytracing tier: %d (11 = DXR 1.1, inline ray tracing)", (int)o5.RaytracingTier);

    D3D12_COMMAND_QUEUE_DESC qd = {}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(hr = g.device12->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue)))) { Log("CreateCommandQueue -> 0x%08lx", hr); return hr; }

    IUnknown* queues[] = { g.queue.Get() };
    // asked for here and not in the import table: the d3d11.dll of another graphics mod (ENB) beside the game does not have it, and Windows would not load f4rhi.dll at all
    const auto on12 = reinterpret_cast<PFN_D3D11ON12_CREATE_DEVICE>(GetProcAddress(GetModuleHandleA("d3d11.dll"), "D3D11On12CreateDevice")); if (!on12) { Log("d3d11.dll has no D3D11On12CreateDevice"); return E_NOINTERFACE; }
    if (FAILED(hr = on12(g.device12.Get(), flags | (debug ? D3D11_CREATE_DEVICE_DEBUG : 0), nullptr, 0, queues, 1, 0,
                                          &g.device11, &g.context11, level))) { Log("D3D11On12CreateDevice -> 0x%08lx", hr); return hr; }
    if (FAILED(hr = g.device11.As(&g.on12))) { Log("no ID3D11On12Device: 0x%08lx", hr); return hr; }
    Log("D3D11On12 device: feature level 0x%x", (unsigned)g.device11->GetFeatureLevel());

    // The game records on deferred contexts from several threads and executes them on the immediate one.
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(g.context11.As(&mt))) mt->SetMultithreadProtected(TRUE);

    BOOL tearing = FALSE;
    g.tearing = SUCCEEDED(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof tearing)) && tearing;

    DXGI_SWAP_CHAIN_DESC1 sd = {};
    sd.Width = desc->BufferDesc.Width; sd.Height = desc->BufferDesc.Height; sd.Format = desc->BufferDesc.Format;
    sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = desc->BufferCount < 2 ? 2 : desc->BufferCount;
    sd.Scaling = DXGI_SCALING_STRETCH; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    sd.Flags = (desc->Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH) | (g.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    ComPtr<IDXGISwapChain1> sc1; ComPtr<IDXGISwapChain3> sc3;
    if (FAILED(hr = factory->CreateSwapChainForHwnd(g.queue.Get(), desc->OutputWindow, &sd, nullptr, nullptr, &sc1))) { Log("CreateSwapChainForHwnd -> 0x%08lx", hr); return hr; }
    if (FAILED(hr = sc1.As(&sc3))) return hr;
    Log("swap chain: %ux%u, flip discard, tearing %s", sd.Width, sd.Height, g.tearing ? "allowed" : "not supported");

    ProxySwapChain* proxy = new ProxySwapChain(sc3, *desc, sd.Flags);
    if (FAILED(hr = proxy->CreateBuffers())) { Log("CreateBuffers -> 0x%08lx", hr); proxy->Release(); return hr; }

    *swapChain = proxy;
    *device = g.device11.Get(); (*device)->AddRef();
    *context = g.context11.Get(); (*context)->AddRef();
    g.mode = 1;
    return S_OK;
}

// ---------------------------------------------------------------------------------------------------------------------
// two-device mode: the game keeps its own Direct3D 11 device; a Direct3D 12 device on the same adapter does the new work
// ---------------------------------------------------------------------------------------------------------------------
static HRESULT CreateSecondDevice(ID3D11Device* device, ID3D11DeviceContext* context)
{
    HRESULT hr;
    g.device11 = device; g.context11 = context;
    if (FAILED(hr = g.device11.As(&g.device11_5)) || FAILED(hr = g.context11.As(&g.context11_4))) { Log("no ID3D11Device5 / ID3D11DeviceContext4: 0x%08lx", hr); return hr; }
    ComPtr<IDXGIDevice> dxgi; ComPtr<IDXGIAdapter> adapter;
    if (FAILED(hr = g.device11.As(&dxgi)) || FAILED(hr = dxgi->GetAdapter(&adapter))) return hr;
    if (EnvIs("F4RHI_DEBUG", "1")) {
        ComPtr<ID3D12Debug> dbg;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) { dbg->EnableDebugLayer(); Log("D3D12 debug layer on"); }
    }
    if (FAILED(hr = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&g.device12)))) { Log("D3D12CreateDevice -> 0x%08lx", hr); return hr; }
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {};
    if (SUCCEEDED(g.device12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5))) Log("raytracing tier: %d (11 = DXR 1.1, inline ray tracing)", (int)o5.RaytracingTier);
    D3D12_COMMAND_QUEUE_DESC qd = {}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(hr = g.device12->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue)))) return hr;
    if (FAILED(hr = g.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.allocator)))) return hr;
    if (FAILED(hr = g.device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator.Get(), nullptr, IID_PPV_ARGS(&g.list)))) return hr;
    g.list->Close();
    // one fence both devices can signal and wait on
    HANDLE shared = nullptr;
    if (FAILED(hr = g.device11_5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&g.fence11)))) { Log("CreateFence -> 0x%08lx", hr); return hr; }
    if (FAILED(hr = g.fence11->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &shared))) { Log("fence CreateSharedHandle -> 0x%08lx", hr); return hr; }
    hr = g.device12->OpenSharedHandle(shared, IID_PPV_ARGS(&g.fence12)); CloseHandle(shared);
    if (FAILED(hr)) { Log("fence OpenSharedHandle -> 0x%08lx", hr); return hr; }
    return S_OK;
}

// ---------------------------------------------------------------------------------------------------------------------
// DLSS: stage 0, find out whether it can run. NGX is initialised on the game's Direct3D 11 device (DLSS has a Direct3D 11
// path, so it does not need the second device) and stays initialised. nvngx_dlss.dll must sit beside the executable.
// ---------------------------------------------------------------------------------------------------------------------
static HWND g_gameWindow;   // its thread is the game's main thread
static bool OnMainThread() { return g_gameWindow && GetWindowThreadProcessId(g_gameWindow, nullptr) == GetCurrentThreadId(); }
static NVSDK_NGX_Parameter* g_ngx;
static int g_dlss;   // 1 when DLSS Super Resolution reports itself available
static unsigned g_dlssOptimal[5][2];   // render size NGX names for DLAA, quality, balanced, performance at the output size; [4] the output size
static char g_dlssPreset[4] = { '-', '-', '-', '-' };   // the model preset asked for per mode (F4RHI_DLSS_PRESET); '-': NGX's default
extern "C" void N11_SetMipBias(float bias); extern "C" void N11_SetTextureBias(float bias); extern "C" unsigned N11_AnisotropicSamplers(unsigned* most);
// >>> F4RHI_DLSS_RR hunk 2 of 8 (docs/port/dlss_rr.md): state. F4RHI_DLSS_RR=1 (code default off, on in the play configuration), native mode only: with any
// DLSS mode on, Ray Reconstruction (nvngx_dlssd.dll) takes the upscaler's slot in place of Super Resolution, and the
// rhi\rt passes hand over raw one-sample traces instead of denoising them. Numpad plus switches between the two while
// the game runs. Whatever goes wrong (no DLL, old driver, creation or evaluate failing) falls back to Super Resolution.
//   F4RHI_DLSS_RR_PRESET   d, e or f: the model (default: NVIDIA's default)
//   F4RHI_RR_GIHALF        1: the indirect light stays at half resolution, raw, copied to its four pixels (cheaper; correlated noise)
//                          2: the same, with rare bright samples cut to their neighbourhood and handed over on the one traced pixel, and its diagonal neighbour (no bright 3 x 3 spots in dark rooms; the mean kept; rt_gi.hlsl OutlierSplit, rr_test.exe -specks)
//   F4RHI_DLSS_RR_RAW      1: the tone-mapped colour goes to the model as it is (for comparison only: it darkens what is not in direct light)
static f4rr::Rr g_rr;
#include "upscale/upscale_glue.inl"   // F4RHI_UPSCALER, first part: which one
static int g_rrWant = -1, g_fgWant = -1;   // F4RHI_DLSS_RR and F4RHI_FG as they are in use: read at the first question, and again by UpscalerLive when a menu changed them
static std::atomic<double> g_upLiveAt{ 0 };   // when UpscalerLive takes over what was changed (0: nothing waits)
static bool RrAsked() { if (g_rrWant < 0) g_rrWant = EnvIs("F4RHI_DLSS_RR", "1") ? 1 : 0; return g_rrWant != 0 && UpKind() == f4up::kDlss; }   // (with another maker's upscaler the rays keep our own denoiser)
extern "C" { static bool RrActive(); }   // Ray Reconstruction is what the upscaler's slot runs this frame (defined beside g_dlssOn, inside the exports' extern "C" block)
// <<< F4RHI_DLSS_RR

static const char kNgxProject[] = "7d1c2b7e-6a54-4e0f-9b0e-f4a1c0de0001"; static bool g_ngxStarted = false;   // (tried to, at least: options\cards.inl)
static bool g_dlssHere = false;   // NGX says that Super Resolution runs here
static void RrStart()   // F4RHI_DLSS_RR hunk 3 of 8: is the second feature there? At the start, or when it is switched on later
{
    if (g.mode != 3) Log("DLSS Ray Reconstruction: needs native mode (F4RHI_MODE=native); Super Resolution is used instead");
    else if (!g_rr.Init(g.device12.Get(), g_ngx, [](const char* line) { Log("%s", line); })) Log("DLSS Ray Reconstruction: not available (%s); Super Resolution is used instead", g_rr.Why());
    else { char e[8] = {}; GetEnvironmentVariableA("F4RHI_DLSS_RR_PRESET", e, sizeof e); const char p = (char)(e[0] | 0x20);
           g_rr.SetPreset(p == 'd' ? 4 : p == 'e' ? 5 : p == 'f' ? 6 : 0); }   // NVSDK_NGX_RayReconstruction_Hint_Render_Preset_D / _E / _F / _Default (by value: the header is not there in a build without the feature)
}
static void DlssSizes(UINT width, UINT height)   // the render size NGX names for each mode at this output size
{
    static const struct { const char* name; NVSDK_NGX_PerfQuality_Value value; } modes[] = {
        { "DLAA", NVSDK_NGX_PerfQuality_Value_DLAA }, { "quality", NVSDK_NGX_PerfQuality_Value_MaxQuality },
        { "balanced", NVSDK_NGX_PerfQuality_Value_Balanced }, { "performance", NVSDK_NGX_PerfQuality_Value_MaxPerf } };
    for (int i = 0; i < 4; ++i) { const auto& m = modes[i];
        unsigned w = 0, h = 0, maxW, maxH, minW, minH; float sharp;
        if (NVSDK_NGX_SUCCEED(NGX_DLSS_GET_OPTIMAL_SETTINGS(g_ngx, width, height, m.value, &w, &h, &maxW, &maxH, &minW, &minH, &sharp)) && w) {
            Log("DLSS: %-11s renders %ux%u for a %ux%u output", m.name, w, h, width, height); g_dlssOptimal[i][0] = w; g_dlssOptimal[i][1] = h; }
    }
    g_dlssOptimal[4][0] = width; g_dlssOptimal[4][1] = height;
}
static void ProbeDlss(ID3D11Device* device, UINT width, UINT height)
{
    if (g_ngxStarted) {   // a setting was changed while the game runs (UpscalerLive): NGX is started once in a run
        g_dlss = g_dlssHere ? 1 : 0; if (g_dlssHere) DlssSizes(width, height); if (g_ngx && RrAsked() && (!g_rr.Available() || g_rr.Failed())) RrStart(); return;
    }
    g_ngxStarted = true;
    wchar_t dir[MAX_PATH]; DWORD n = GetModuleFileNameW(nullptr, dir, MAX_PATH);
    while (n && dir[n - 1] != L'\\') --n;
    dir[n] = 0;   // NGX writes its own logs here
    // A project id of our own (any GUID-formatted string) with the "custom engine" type: no NVIDIA-issued application id.
    NVSDK_NGX_Result r = g.mode == 3 ? NVSDK_NGX_D3D12_Init_with_ProjectID(kNgxProject, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "0.1", dir, g.device12.Get())
                                     : NVSDK_NGX_D3D11_Init_with_ProjectID(kNgxProject, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "0.1", dir, device);
    if (NVSDK_NGX_FAILED(r)) { Log("DLSS: NGX init failed, 0x%08x", (unsigned)r); return; }
    if (NVSDK_NGX_FAILED(r = g.mode == 3 ? NVSDK_NGX_D3D12_GetCapabilityParameters(&g_ngx) : NVSDK_NGX_D3D11_GetCapabilityParameters(&g_ngx)) || !g_ngx) { Log("DLSS: no capability parameters, 0x%08x", (unsigned)r); return; }
    int available = 0, needsDriver = 0, init = 0; unsigned major = 0, minor = 0;
    g_ngx->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    g_ngx->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsDriver);
    g_ngx->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &major);
    g_ngx->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minor);
    g_ngx->Get(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &init);
    Log("DLSS: available %d, needs newer driver %d (minimum %u.%u), feature init result 0x%08x", available, needsDriver, major, minor, (unsigned)init);
    g_dlss = available ? 1 : 0; g_dlssHere = available != 0;
    if (RrAsked()) RrStart();   // F4RHI_DLSS_RR
    if (!available) return;
    DlssSizes(width, height);
    // F4RHI_DLSS_PRESET=<letter> (J, K, L, M ...; E and F are the old convolutional models) or "latest": the model asked for in
    // every quality mode. Unset: NGX's own default for the mode (which a driver profile may change). "latest" names the
    // newest models of this SDK's header outright: K for DLAA, quality and balanced, M for performance, L for ultra performance.
    char p[16] = "";
    if (GetEnvironmentVariableA("F4RHI_DLSS_PRESET", p, sizeof p) && p[0]) {
        const bool latest = !_stricmp(p, "latest"); const int letter = (p[0] | 0x20) - 'a' + 1;   // A = 1 ... O = 15, as the header numbers them
        if (latest || (letter >= 5 && letter <= 15 && !p[1])) {
            static const struct { const char* name; int latest; } hints[] = { { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, 11 }, { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality, 11 },
                { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, 11 }, { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, 11 },
                { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, 13 }, { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, 12 } };
            for (const auto& h : hints) NVSDK_NGX_Parameter_SetUI(g_ngx, h.name, (unsigned)(latest ? h.latest : letter));
            if (latest) { g_dlssPreset[0] = g_dlssPreset[1] = g_dlssPreset[2] = 'K'; g_dlssPreset[3] = 'M'; } else for (char& c : g_dlssPreset) c = (char)('A' + letter - 1);
            Log("DLSS: model preset asked for (F4RHI_DLSS_PRESET=%s): DLAA %c, quality %c, balanced %c, performance %c", p, g_dlssPreset[0], g_dlssPreset[1], g_dlssPreset[2], g_dlssPreset[3]);
        } else Log("DLSS: F4RHI_DLSS_PRESET=%s is not a preset letter (E to O) or \"latest\"; NGX's default stays", p);
    }
}

// Texture mip bias under upscaling (DLSS guide 3.5): the game picks mips for the render size; with log2(render width /
// output width) added to every sampler's bias they are the mips of the output size, which is what DLSS expects to
// reconstruct (-0.585 for quality, -1 for performance). Native mode only (the layer makes the samplers); set before the
// game creates its samplers, and again when the mode is changed while the game runs (the layer then writes them anew).
// F4RHI_DLSSMIPBIAS=<value> names the bias instead (0: none).
static void DlssMipBias()
{
    char e[16]; float bias = 0; const int mode = EnvIs("F4RHI_DLSS", "quality") ? 1 : EnvIs("F4RHI_DLSS", "balanced") ? 2 : EnvIs("F4RHI_DLSS", "performance") ? 3 : 0;
    if (GetEnvironmentVariableA("F4RHI_DLSSMIPBIAS", e, sizeof e)) bias = (float)atof(e);
    else if (mode && g_dlss && g_dlssOptimal[mode][0] && g_dlssOptimal[4][0]) bias = log2f((float)g_dlssOptimal[mode][0] / (float)g_dlssOptimal[4][0]);
    if (bias < -3 || bias > 3) bias = 0;
    static float now = 0; if (g.mode == 3) { if (bias == now) return; now = bias; N11_SetMipBias(bias); Log("DLSS: texture mip bias %.3f on every sampler that reads mips", bias); }
    else if (bias != 0) Log("DLSS: texture mip bias %.3f not applied (native mode only)", bias);
}

// A texture both devices can use: created on the Direct3D 11 device, opened on the Direct3D 12 one (state COMMON there).
static HRESULT CreateSharedTexture(const D3D11_TEXTURE2D_DESC& like, ComPtr<ID3D11Texture2D>& tex11, ComPtr<ID3D12Resource>& tex12)
{
    D3D11_TEXTURE2D_DESC d = like;
    d.Usage = D3D11_USAGE_DEFAULT; d.CPUAccessFlags = 0; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1; d.SampleDesc.Quality = 0;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    HRESULT hr; ComPtr<IDXGIResource1> res; HANDLE shared = nullptr;
    if (FAILED(hr = g.device11->CreateTexture2D(&d, nullptr, &tex11))) return hr;
    if (FAILED(hr = tex11.As(&res))) return hr;
    if (FAILED(hr = res->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &shared))) return hr;
    hr = g.device12->OpenSharedHandle(shared, IID_PPV_ARGS(&tex12)); CloseHandle(shared);
    return hr;
}

static void Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = from; b.Transition.StateAfter = to;
    g.list->ResourceBarrier(1, &b);
}

// ---------------------------------------------------------------------------------------------------------------------
// the game's renderer data, as much of it as this side reads. Layout from src/f4staging/f4blk_141d10000_5_o2.cpp
// (BSGraphics::RendererData) and f4blk_141d30000_1_o2.cpp (RenderTargetManager); see docs/render_targets.md.
// ---------------------------------------------------------------------------------------------------------------------
namespace game {
struct RenderTarget { ID3D11Texture2D* texture; ID3D11Texture2D* copyTexture; ID3D11RenderTargetView* rtView; ID3D11ShaderResourceView* srView; ID3D11ShaderResourceView* copySRView; ID3D11UnorderedAccessView* uaView; };
struct RendererWindow { HWND window; int x, y, width, height; IDXGISwapChain* swapChain; RenderTarget swapChainRenderTarget; };
struct DepthStencilTarget { ID3D11Texture2D* texture; ID3D11DepthStencilView* dsView[4]; ID3D11DepthStencilView* dsViewReadOnlyDepth[4]; ID3D11DepthStencilView* dsViewReadOnlyStencil[4]; ID3D11DepthStencilView* dsViewReadOnlyDepthStencil[4]; ID3D11ShaderResourceView* srViewDepth; ID3D11ShaderResourceView* srViewStencil; };
struct RendererData {
    void* shadowState; void* resourceCreator; unsigned adapter; DXGI_RATIONAL desiredRefreshRate, actualRefreshRate; int scaleMode, scanlineMode, fullScreen;
    bool appFullScreen, borderlessWindow, vsync, initialized, requestWindowSizeChange; unsigned newWidth, newHeight, presentInterval;
    ID3D11Device* device; ID3D11DeviceContext* context; RendererWindow renderWindow[32]; RenderTarget renderTargets[101]; DepthStencilTarget depthStencilTargets[13];
};
static_assert(offsetof(RendererData, device) == 0x48 && offsetof(RendererData, renderWindow) == 0x58, "RendererData head");
static_assert(offsetof(RendererData, renderWindow[0].swapChain) == 0x70, "the game reads its swap chain at +0x70");
static_assert(sizeof(RenderTarget) == 0x30 && offsetof(RendererData, renderTargets) == 0xa58, "render targets");
// BSGraphics::ViewData and RendererShadowState, from src/f4global/f4g_141d20590.cpp. Only PosAdjust and CameraData are read.
struct alignas(16) V4 { float v[4]; };
struct ViewData { float viewPort[4]; float depthRange[2]; V4 viewUp, viewRight, viewDir; V4 viewMat[4], projMat[4], viewProjMat[4], viewProjUnjittered[4],
                  currentViewProjUnjittered[4], previousViewProjUnjittered[4], inv1stPersonProjMat[4]; };
static_assert(sizeof(ViewData) == 0x210 && offsetof(ViewData, viewProjMat) == 0xd0, "ViewData");
struct alignas(16) RendererShadowState {
    int dirty[10]; bool readOnlyDepth, readOnlyStencil, usesVertexIndexBuffer; int renderTargets[8]; int depthStencil, depthStencilSlice, cubeMapRenderTarget, cubeMapRenderTargetView;
    int setRenderTargetMode[8]; int setDepthStencilMode, setCubeMapRenderTargetMode; int currentRenderTargetIndex, currentDepthStencilTargetIndex, currentCubeMapRenderTargetIndex;
    D3D11_VIEWPORT viewPort; int depthMode, stencilMode, exMode; unsigned stencilRef; int fillMode, cullMode, depthBiasMode, scissorMode, blendMode, alphaToCoverage, writeMode;
    bool alphaTestEnabled; float alphaTestRef;
    struct Stage { int addressMode[16]; int filterMode[16]; void* texture[16]; unsigned minLodMode[16]; } vs, ds, ps, cs;
    void* csUav[8]; void* constantBuffers[4][3]; unsigned long long vertexDesc; void* shaders[4]; int topology;
    V4 posAdjust, previousPosAdjust; ViewData cameraData;
};
static const size_t kRenderTargetIds = VER(3524, 3572), kDepthStencilTargetIds = VER(3924, 3972);   // uint32 arrays inside RenderTargetManager: logical index -> slot
enum { RT_MAIN = 1, RT_NORMALS = 27, RT_MOTION = 32, DS_MAIN = 1 };
}

// ---------------------------------------------------------------------------------------------------------------------
// debug view: the first frame data to cross in the game. Direct3D 11 copies the scene depth into a shared texture, a
// Direct3D 12 pass turns it into a grey image in a second shared texture, Direct3D 11 copies that over the back buffer.
// ---------------------------------------------------------------------------------------------------------------------
struct DepthView {
    UINT width = 0, height = 0; bool failed = false;
    ComPtr<ID3D11Texture2D> depth11, out11, extra11[2]; ComPtr<ID3D12Resource> depth12, out12, extra12[2];   // extra: normals, motion vectors
    ComPtr<ID3D12RootSignature> root; ComPtr<ID3D12PipelineState> pso; ComPtr<ID3D12DescriptorHeap> rtvHeap, srvHeap;
    UINT64 lastSubmitted = 0;
    // Direct3D 11 side: a depth-stencil texture cannot be shared, so a small pass writes the depth into a shared R32_FLOAT
    // texture. It is recorded on a deferred context of our own and executed with state restore, so the game's pipeline
    // state on the immediate context is untouched.
    ComPtr<ID3D11DeviceContext> deferred; ComPtr<ID3D11VertexShader> vs11; ComPtr<ID3D11PixelShader> ps11;
    ComPtr<ID3D11RenderTargetView> depthRtv11; ComPtr<ID3D11ShaderResourceView> srcSrv; ID3D11Texture2D* src = nullptr;
    ComPtr<ID3D11PixelShader> psMask11; ComPtr<ID3D11BlendState> multiply11; ComPtr<ID3D11ShaderResourceView> outSrv11;   // the shadow mask multiplied into the game's light targets
    ID3D11Texture2D* extraKnown[2] = {}; bool extraSet[2] = {}, extraUsable[2] = {};   // the game texture each extra copy was last set up for
};
static DepthView dv;

static const char kDepthCopyShader[] =
    "Texture2D<float> depth : register(t0);\n"
    "float4 vs(uint id : SV_VertexID) : SV_Position { return float4(float(id & 1) * 4 - 1, 1 - float(id >> 1) * 4, 0, 1); }\n"
    "float ps(float4 pos : SV_Position) : SV_Target { return depth.Load(int3(pos.xy, 0)); }\n";

static const char kDepthViewShader[] =
    "Texture2D<float> depth : register(t0); Texture2D<float2> normals : register(t1); Texture2D<float2> motion : register(t2);\n"
    "cbuffer c : register(b0) { uint mode; }\n"
    "float4 vs(uint id : SV_VertexID) : SV_Position { return float4(float(id & 1) * 4 - 1, 1 - float(id >> 1) * 4, 0, 1); }\n"
    "float4 ps(float4 pos : SV_Position) : SV_Target { int3 p = int3(pos.xy, 0);\n"
    // normals: the two stored channels as red and green, undecoded. motion: mid grey is no movement, 0.025 of the screen saturates
    "  if (mode == 2) return float4(normals.Load(p), 0, 1);\n"
    "  if (mode == 3) return float4(saturate(0.5 + motion.Load(p) * 20), 0.5, 1);\n"
    // distance shown on a log scale: depth 0 is black, the far plane is white
    "  float d = depth.Load(p);\n"
    "  float v = saturate(log2(1.0 / (1.0001 - d)) / 13.3); return float4(v, v, v, 1); }\n";

// With the engine's dynamic resolution in use the scene fills only the top-left ratio x size of each target (read from the
// render-target manager every frame in F4RHI_Frame): the traced passes cover, and unproject within, that rectangle.
static float g_renderRatio[2] = { 1, 1 };
static UINT RenderW() { return Drawn(dv.width, g_renderRatio[0]); }
static UINT RenderH() { return Drawn(dv.height, g_renderRatio[1]); }
static void TellDrawn() { const bool part = g_renderRatio[0] < 1 || g_renderRatio[1] < 1; g_drawnSize[0] = part ? (float)RenderW() : 0; g_drawnSize[1] = part ? (float)RenderH() : 0; }
static HRESULT ShareAs(const D3D11_TEXTURE2D_DESC& d, ComPtr<ID3D11Texture2D>& t11, ComPtr<ID3D12Resource>& t12)
{
    HRESULT hr; ComPtr<IDXGIResource1> res; HANDLE shared = nullptr;
    if (FAILED(hr = g.device11->CreateTexture2D(&d, nullptr, &t11))) return hr;
    if (g.mode == 3) { t12 = N11_Resource12(t11.Get()); return t12 ? S_OK : E_FAIL; }   // native mode: one device; the layer leaves "shared" textures in the common state between its lists
    if (FAILED(hr = t11.As(&res))) return hr;
    if (FAILED(hr = res->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &shared))) return hr;
    hr = g.device12->OpenSharedHandle(shared, IID_PPV_ARGS(&t12)); CloseHandle(shared);
    return hr;
}

static HRESULT DepthViewPipeline()
{
    HRESULT hr; ComPtr<ID3DBlob> vs, ps, sig, err;
    if (FAILED(hr = D3DCompile(kDepthViewShader, sizeof kDepthViewShader - 1, "depthview", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, &err)) ||
        FAILED(hr = D3DCompile(kDepthViewShader, sizeof kDepthViewShader - 1, "depthview", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &err))) {
        Log("depth view: shader compile -> 0x%08lx %s", hr, err ? (const char*)err->GetBufferPointer() : ""); return hr;
    }
    {   // the Direct3D 11 depth-copy pass
        ComPtr<ID3DBlob> v, p;
        if (FAILED(hr = D3DCompile(kDepthCopyShader, sizeof kDepthCopyShader - 1, "depthcopy", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &v, &err)) ||
            FAILED(hr = D3DCompile(kDepthCopyShader, sizeof kDepthCopyShader - 1, "depthcopy", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &p, &err))) return hr;
        if (FAILED(hr = g.device11->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &dv.vs11))) return hr;
        if (FAILED(hr = g.device11->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &dv.ps11))) return hr;
        if (FAILED(hr = g.device11->CreateDeferredContext(0, &dv.deferred))) return hr;
        static const char kMask[] = "Texture2D<float4> m : register(t0);\nstruct O { float4 a : SV_Target0; float4 b : SV_Target1; };\nO ps(float4 pos : SV_Position) { float v = m.Load(int3(pos.xy, 0)).r; O o; o.a = o.b = float4(v, v, v, 1); return o; }\n";   // both light targets get the mask: an output the shader does not write is undefined
        ComPtr<ID3DBlob> mp;
        if (FAILED(hr = D3DCompile(kMask, sizeof kMask - 1, "mask", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &mp, &err))) return hr;
        if (FAILED(hr = g.device11->CreatePixelShader(mp->GetBufferPointer(), mp->GetBufferSize(), nullptr, &dv.psMask11))) return hr;
        D3D11_BLEND_DESC bl = {}; bl.RenderTarget[0].BlendEnable = TRUE;   // target = target * mask; the target's alpha is kept
        bl.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR; bl.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO; bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(hr = g.device11->CreateBlendState(&bl, &dv.multiply11))) return hr;
    }
    D3D12_DESCRIPTOR_RANGE range = {}; range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range.NumDescriptors = 3;
    D3D12_ROOT_PARAMETER param[2] = {}; param[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; param[0].DescriptorTable.NumDescriptorRanges = 1;
    param[0].DescriptorTable.pDescriptorRanges = &range; param[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    param[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; param[1].Constants.Num32BitValues = 1; param[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rs = {}; rs.NumParameters = 2; rs.pParameters = param;
    if (FAILED(hr = D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) return hr;
    if (FAILED(hr = g.device12->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&dv.root)))) return hr;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {};
    p.pRootSignature = dv.root.Get(); p.VS = { vs->GetBufferPointer(), vs->GetBufferSize() }; p.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; p.SampleMask = ~0u;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; p.NumRenderTargets = 1; p.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM; p.SampleDesc.Count = 1;
    if (FAILED(hr = g.device12->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&dv.pso)))) return hr;
    D3D12_DESCRIPTOR_HEAP_DESC h = {}; h.NumDescriptors = 1; h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    if (FAILED(hr = g.device12->CreateDescriptorHeap(&h, IID_PPV_ARGS(&dv.rtvHeap)))) return hr;
    h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; h.NumDescriptors = 5; h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;   // 0 depth, 1 normals, 2 motion vectors, 3 the cut-out atlas, 4 what a compute pass writes (the sun shafts)
    return g.device12->CreateDescriptorHeap(&h, IID_PPV_ARGS(&dv.srvHeap));
}

// Never reset: where the DLL's part of a frame went (the console list's `settle` prints the difference over a long frame).
// 0 read-backs, 1 caster feed, 2 rest of the gather, 3 new structures, 4 instances, 5 skinned, 6 top level, 7 waits for our own lists, 8 structures built
static double g_cost[9] = {};
static void WaitForD3D12(UINT64 value)
{
    if (g.fence12->GetCompletedValue() >= value) return;
    hitch::Scope hsWait(hitch::kWaitRtList);   // hitch
    static double waited = 0; static long count = 0; LARGE_INTEGER q0, q1, qf; QueryPerformanceCounter(&q0);
    HANDLE done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    subq::Rescue(); g.fence12->SetEventOnCompletion(value, done); WaitForSingleObject(done, 5000); CloseHandle(done);
    QueryPerformanceCounter(&q1); QueryPerformanceFrequency(&qf); { const double w = (q1.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart; waited += w; g_cost[7] += w; } if (++count % 300 == 0) { Log("waits for our own Direct3D 12 lists: %.2f ms each over the last 300", waited / 300); waited = 0; }
}
// Our own lists without a wait in the middle of the frame (check R9; docs/port/rt_scale.md). Every pass used to wait for
// the previous list of ours to finish on the GPU before it reset the one allocator, so the second pass of a frame (the
// sun shafts after the rt passes) stalled the game's main thread for as long as the GPU took over the first: 3.7 to 6.8
// ms a wait in the 3840x2160 logs. List12Allocator hands out an allocator the GPU is through with, from a few. The one
// wait that stays is in RayViewBuild, once a frame, for LAST frame's lists (it rewrites the upload buffers they read).
// F4RHI_LISTWAIT=1: a wait before every list, as it was.
struct ListRing { enum { kMax = 8 }; ComPtr<ID3D12CommandAllocator> a[kMax]; UINT64 fence[kMax] = {}; int made = 0, last = -1; long waits = 0; };
static ListRing g_listRing;
static ID3D12CommandAllocator* List12Allocator()
{
    static const bool wait = EnvIs("F4RHI_LISTWAIT", "1");
    ListRing& r = g_listRing; int pick = -1;
    if (!wait) {
        if (r.last >= 0) r.fence[r.last] = g.fenceValue;   // what was recorded with it has been submitted by now, and every signal up to this value was queued after it
        const UINT64 done = g.fence12->GetCompletedValue();
        for (int i = 0; i < r.made && pick < 0; ++i) if (r.fence[i] <= done) pick = i;
        if (pick < 0 && r.made < ListRing::kMax && SUCCEEDED(g.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&r.a[r.made])))) pick = r.made++;
        if (pick < 0 && r.made) { pick = 0; for (int i = 1; i < r.made; ++i) if (r.fence[i] < r.fence[pick]) pick = i; WaitForD3D12(r.fence[pick]); ++r.waits; }   // the GPU is eight lists behind
    }
    if (pick < 0) { WaitForD3D12(dv.lastSubmitted); g.allocator->Reset(); r.last = -1; return g.allocator.Get(); }
    r.a[pick]->Reset(); r.last = pick; return r.a[pick].Get();
}
// GPU time of the ray tracing passes (rt/rt_gputime.h): queries around each, read back when the GPU has got there, one
// log line every 600 frames. F4RHI_GPUTIME=0: no queries.
static rtp::GpuTimer g_gpuTime;
static void GpuTimeFrame()
{
    static int state = 0; static long frames = 0;
    if (!state) { if (!g.device12 || !g.queue || !g.fence12) return; state = EnvIs("F4RHI_GPUTIME", "0") || !g_gpuTime.Init(g.device12.Get(), g.queue.Get()) ? 2 : 1; }
    if (state != 1) return;
    g_gpuTime.Collect(g.fence12->GetCompletedValue());
    // The period is F4RHI_GPUPROF's (F4RHI_GPUPROF_FRAMES, 600 presents by default), so that with both on the two tables cover the same frames: this line splits what that table calls "between lists" of the stages lights and post (docs/port/integration_w3.md)
    static long period = 0; if (!period) { char e[16]; period = GetEnvironmentVariableA("F4RHI_GPUPROF_FRAMES", e, sizeof e) ? atol(e) : 600; if (period < 1) period = 600; }
    if (++frames % period == 0) { char t[800]; double total = 0; const long dropped = g_gpuTime.Dropped();
        if (g_gpuTime.Report(t, sizeof t, (int)period, &total)) Log("gpu time: our Direct3D 12 passes %.2f ms a frame over the last %ld (%s); rendered %ux%u of %ux%u; queries dropped %ld, lists that had to wait for an allocator %ld", total, period, t, RenderW(), RenderH(), dv.width, dv.height, dropped, g_listRing.waits); }
}

// Keeps the shared copy of one colour target (0 normals, 1 motion vectors) matching `src`, and its Direct3D 12 view in
// descriptor 1 + i. A missing or unsuitable source leaves a null view there. Returns true when the copy exists.
static bool ExtraCopy(int i, ID3D11Texture2D* src, DXGI_FORMAT nullFormat)
{
    D3D11_TEXTURE2D_DESC sd = {}, have = {};
    if (src) src->GetDesc(&sd);
    if (dv.extra11[i]) dv.extra11[i]->GetDesc(&have);
    bool usable = src && sd.Width == dv.width && sd.Height == dv.height && sd.SampleDesc.Count == 1;
    if (usable && dv.extra11[i] && have.Format == sd.Format && have.Width == sd.Width && have.Height == sd.Height) return true;
    WaitForD3D12(dv.lastSubmitted);
    dv.extra11[i].Reset(); dv.extra12[i].Reset();
    UINT step = g.device12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE at = dv.srvHeap->GetCPUDescriptorHandleForHeapStart(); at.ptr += (SIZE_T)step * (1 + i);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = nullFormat; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
    if (usable) {
        D3D11_TEXTURE2D_DESC s = sd; s.MipLevels = 1; s.ArraySize = 1; s.Usage = D3D11_USAGE_DEFAULT; s.CPUAccessFlags = 0;
        s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        HRESULT hr = (sd.MipLevels == 1 && sd.ArraySize == 1) ? ShareAs(s, dv.extra11[i], dv.extra12[i]) : E_NOTIMPL;
        Log("view: %s %ux%u format %d bind 0x%x mips %u -> shared copy 0x%08lx", i ? "motion vectors" : "normals", sd.Width, sd.Height, (int)sd.Format, sd.BindFlags, sd.MipLevels, hr);
        if (FAILED(hr)) { dv.extra11[i].Reset(); dv.extra12[i].Reset(); usable = false; } else sv.Format = sd.Format;
    }
    g.device12->CreateShaderResourceView(usable ? dv.extra12[i].Get() : nullptr, &sv, at);
    return usable;
}

struct ApplyTargets { ID3D11RenderTargetView* rtv[2]; int count; };
// The ray-traced alignment view (mode 4), defined further down.
// The game draws the world into the depth range 0.01..1 (measured: distances rebuilt from the depth buffer were 1.00 % too
// long at every distance until this was taken out). F4RHI_DEPTHMIN overrides it.
static float GameDepthMin() { static float v = -1; if (v < 0) { char t[32]; v = GetEnvironmentVariableA("F4RHI_DEPTHMIN", t, sizeof t) ? (float)atof(t) : 0.01f; } return v; }
struct RayViewArgs { float clipToWorld[16]; float posAdjust[3]; int shadows; float toSun[3]; float bias; bool fromGame; float depthMin; };   // shadows 0: alignment, 1: sun shadow view, 2: sun shadow mask   // shadows 1: the sun shadow view, else alignment
// Test switches for the culling baseline (docs/port/native_culling.md stage C0), so that no ini file has to be edited:
// F4RHI_NOCOMBINED=1 clears the value of bUseCombinedObjects:General (exe+0x36e9c00), F4RHI_NOPREVIS=1 that of
// bUsePreCulledObjects:Display (exe+0x38c7890). Written when the device is created (the ini files have been read by then,
// no cell is loaded yet) and again every frame in case something writes them back.
static void TestSettings(bool first)
{
    // (not the game: rhi\test_harness.cpp loads the DLL into a small program, where these addresses are not mapped)
    { static int game = -1; if (game < 0) { game = GameKnown() ? 1 : 0; } if (!game) return; }
    static const bool noCombined = EnvIs("F4RHI_NOCOMBINED", "1"), noPrevis = EnvIs("F4RHI_NOPREVIS", "1");
    if (!noCombined && !noPrevis) { if (first) { char* exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); Log("settings: bUseCombinedObjects %d, bUsePreCulledObjects %d (as the game has them)", exe[RVA(0x36e9c00)], exe[RVA(0x38c7890)]); } return; }
    char* exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); char* c = exe + RVA(0x36e9c00); char* p = exe + RVA(0x38c7890); static int said = 0;
    if (first || ((noCombined && *c) || (noPrevis && *p)) && said++ < 5) Log("settings: bUseCombinedObjects was %d, bUsePreCulledObjects was %d%s; test switches set them to %d and %d", *c, *p, first ? "" : " (written back by the game)", noCombined ? 0 : *c, noPrevis ? 0 : *p);
    if (noCombined) *c = 0; if (noPrevis) *p = 0;
}

static bool RayViewReady();                       // pipeline and buffers exist
static void RayViewBuild(const RayViewArgs& a);   // records this frame's acceleration structure builds on g.list
static void RayViewBind(const RayViewArgs& a);    // pipeline state and root arguments for the draw
static bool RayViewEmpty(const char* who);        // after RayViewBuild: no object in the scene, so no ray may be traced this frame; the list has been run and the pass is over
static void AtlasService();                       // Direct3D 11: draws newly seen cut-out textures into the atlas (before the depth copy's signal)
static void AtlasUse(bool use);                   // Direct3D 12: the atlas into and out of its shader-resource state
static void CutoutsBind(UINT firstParam);         // root arguments t3 and t4
static void CutoutRoot(D3D12_DESCRIPTOR_RANGE* range2, D3D12_ROOT_PARAMETER* table, D3D12_ROOT_PARAMETER* two);

// The shared copies and passes the views need, made at first use and again when the game's depth buffer changes size.
// applying: the picture goes into the game's light targets, not onto a back buffer.
static bool DepthViewPrepare(ID3D11Texture2D* depth, ID3D11Texture2D* backBuffer, bool applying)
{
    D3D11_TEXTURE2D_DESC dd, bd; depth->GetDesc(&dd); backBuffer->GetDesc(&bd); HRESULT hr = S_OK;
    if (dd.Width != dv.width || dd.Height != dv.height) {
        WaitForD3D12(dv.lastSubmitted);
        Log("depth view: depth %ux%u format %d bind 0x%x, back buffer %ux%u format %d", dd.Width, dd.Height, (int)dd.Format, dd.BindFlags, bd.Width, bd.Height, (int)bd.Format);
        if (dd.Width != bd.Width || dd.Height != bd.Height || dd.SampleDesc.Count != 1 || (!applying && bd.Format != DXGI_FORMAT_R8G8B8A8_UNORM) || dd.Format != DXGI_FORMAT_R24G8_TYPELESS) {
            Log("depth view: sizes or formats not the expected ones; view off"); dv.failed = true; return false;
        }
        if (!dv.pso && FAILED(hr = DepthViewPipeline())) { Log("depth view: pipeline -> 0x%08lx", hr); dv.failed = true; return false; }
        D3D11_TEXTURE2D_DESC s = {}; s.Width = dd.Width; s.Height = dd.Height; s.MipLevels = 1; s.ArraySize = 1; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_DEFAULT;
        s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        s.Format = DXGI_FORMAT_R32_FLOAT; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(hr = ShareAs(s, dv.depth11, dv.depth12))) { Log("depth view: shared depth copy -> 0x%08lx", hr); dv.failed = true; return false; }
        dv.depthRtv11.Reset();
        if (FAILED(hr = g.device11->CreateRenderTargetView(dv.depth11.Get(), nullptr, &dv.depthRtv11))) { Log("depth view: depth copy target -> 0x%08lx", hr); dv.failed = true; return false; }
        s.Format = DXGI_FORMAT_R8G8B8A8_UNORM; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(hr = ShareAs(s, dv.out11, dv.out12))) { Log("depth view: shared output -> 0x%08lx", hr); dv.failed = true; return false; }
        dv.outSrv11.Reset();
        if (FAILED(hr = g.device11->CreateShaderResourceView(dv.out11.Get(), nullptr, &dv.outSrv11))) { Log("depth view: view of the shared output -> 0x%08lx", hr); dv.failed = true; return false; }
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = DXGI_FORMAT_R32_FLOAT; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
        g.device12->CreateShaderResourceView(dv.depth12.Get(), &sv, dv.srvHeap->GetCPUDescriptorHandleForHeapStart());
        g.device12->CreateRenderTargetView(dv.out12.Get(), nullptr, dv.rtvHeap->GetCPUDescriptorHandleForHeapStart());
        dv.width = dd.Width; dv.height = dd.Height;
        dv.extra11[0].Reset(); dv.extra11[1].Reset(); dv.extra12[0].Reset(); dv.extra12[1].Reset(); dv.extraKnown[0] = dv.extraKnown[1] = nullptr;
        Log("depth view: shared textures and Direct3D 12 pass ready");
    }
    return true;
}

// Returns 1 when the view was drawn into `backBuffer`. mode: 1 depth, 2 normals, 3 motion vectors, 4 ray-traced alignment.
static int DepthViewDraw(ID3D11Texture2D* depth, ID3D11Texture2D* backBuffer, int mode = 1, ID3D11Texture2D* normals = nullptr, ID3D11Texture2D* motion = nullptr,
                         const RayViewArgs* ray = nullptr, const ApplyTargets* apply = nullptr)
{
    if (mode == 4 && !ray) return 0;
    ComPtr<ID3D11Texture2D> applyTexture;   // with `apply`, the picture is multiplied into those targets and no back buffer is involved
    if (apply) { ComPtr<ID3D11Resource> r; apply->rtv[0]->GetResource(&r); if (r) r.As(&applyTexture); backBuffer = applyTexture.Get(); }
    if (!Bridged() || dv.failed || !depth || !backBuffer) return 0;
    D3D11_TEXTURE2D_DESC dd, bd; depth->GetDesc(&dd); backBuffer->GetDesc(&bd);
    HRESULT hr = S_OK;
    if (!DepthViewPrepare(depth, backBuffer, apply != nullptr)) return 0;
    ID3D11Texture2D* extraSrc[2] = { normals, motion }; bool extraOk[2];
    for (int i = 0; i < 2; ++i) {
        static const DXGI_FORMAT fallback[2] = { DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_R16G16_FLOAT };
        if (!dv.extraSet[i] || dv.extraKnown[i] != extraSrc[i]) { dv.extraUsable[i] = ExtraCopy(i, extraSrc[i], fallback[i]); dv.extraKnown[i] = extraSrc[i]; dv.extraSet[i] = true; }
        extraOk[i] = dv.extraUsable[i];
        if (extraOk[i]) g.context11->CopyResource(dv.extra11[i].Get(), extraSrc[i]);
    }
    if ((mode == 2 && !extraOk[0]) || (mode == 3 && !extraOk[1])) return 0;
    AtlasService();
    // Direct3D 11: copy the depth, signal
    if (dv.src != depth || !dv.srcSrv) {   // a view of the game's depth texture, remade when the game recreates the texture
        D3D11_SHADER_RESOURCE_VIEW_DESC v = {}; v.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels = 1;
        dv.srcSrv.Reset(); dv.src = depth;
        if (FAILED(hr = g.device11->CreateShaderResourceView(depth, &v, &dv.srcSrv))) { Log("depth view: view of the game's depth -> 0x%08lx", hr); dv.failed = true; return 0; }
    }
    {
        ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)dv.width, (float)dv.height, 0, 1 };
        ID3D11RenderTargetView* rt = dv.depthRtv11.Get(); ID3D11ShaderResourceView* sr = dv.srcSrv.Get();
        c->OMSetRenderTargets(1, &rt, nullptr); c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(dv.ps11.Get(), nullptr, 0); c->PSSetShaderResources(0, 1, &sr); c->Draw(3, 0);
        ComPtr<ID3D11CommandList> cl;
        if (FAILED(hr = c->FinishCommandList(FALSE, &cl))) { Log("depth view: FinishCommandList -> 0x%08lx", hr); dv.failed = true; return 0; }
        g.context11->ExecuteCommandList(cl.Get(), TRUE);   // TRUE: the game's state is put back afterwards
    }
    UINT64 copied = ++g.fenceValue; Signal11(copied); g.context11->Flush();
    // Direct3D 12: wait for it, draw, signal
    WaitForD3D12(dv.lastSubmitted);   // the allocator is free to reset once the previous frame's list has run
    subq::Wait(g.queue.Get(), g.fence12.Get(), copied);
    if (mode == 4 && !RayViewReady()) return 0;
    g.allocator->Reset(); subq::BeforeReset(g.list.Get()); g.list->Reset(g.allocator.Get(), dv.pso.Get());
    if (mode == 4) { RayViewBuild(*ray); if (RayViewEmpty("shadow mask")) return apply ? 1 : 0; }   // (nothing in the scene: everything is lit, the light targets stay as they are)
    Transition(dv.depth12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(dv.out12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (mode == 4) AtlasUse(true);
    for (int i = 0; i < 2; ++i) if (extraOk[i]) Transition(dv.extra12[i].Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    D3D12_VIEWPORT vp = { 0, 0, (float)dv.width, (float)dv.height, 0, 1 }; D3D12_RECT sc = { 0, 0, (LONG)RenderW(), (LONG)RenderH() };
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = dv.rtvHeap->GetCPUDescriptorHandleForHeapStart(); ID3D12DescriptorHeap* heaps[] = { dv.srvHeap.Get() };
    g.list->SetDescriptorHeaps(1, heaps);
    if (mode == 4) RayViewBind(*ray);
    else {
        g.list->SetGraphicsRootSignature(dv.root.Get());
        g.list->SetGraphicsRootDescriptorTable(0, dv.srvHeap->GetGPUDescriptorHandleForHeapStart()); g.list->SetGraphicsRoot32BitConstant(1, (UINT)mode, 0);
    }
    g.list->RSSetViewports(1, &vp); g.list->RSSetScissorRects(1, &sc); g.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    g.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); g.list->DrawInstanced(3, 1, 0, 0);
    Transition(dv.depth12.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    Transition(dv.out12.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
    if (mode == 4) AtlasUse(false);
    for (int i = 0; i < 2; ++i) if (extraOk[i]) Transition(dv.extra12[i].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (FAILED(hr = g.list->Close())) { Log("depth view: list Close -> 0x%08lx", hr); dv.failed = true; return 0; }
    ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists);
    UINT64 drawn = ++g.fenceValue; subq::Signal(g.queue.Get(), g.fence12.Get(), drawn); dv.lastSubmitted = drawn;
    // Direct3D 11: wait for it, put the picture on the back buffer
    Wait11(drawn);
    if (apply) {
        if (bd.Width != dv.width || bd.Height != dv.height) return 0;
        ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)dv.width, (float)dv.height, 0, 1 };
        ID3D11ShaderResourceView* sr = dv.outSrv11.Get(); const float factor[4] = { 1, 1, 1, 1 };
        c->OMSetRenderTargets((UINT)apply->count, apply->rtv, nullptr); c->OMSetBlendState(dv.multiply11.Get(), factor, ~0u);
        c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(dv.psMask11.Get(), nullptr, 0); c->PSSetShaderResources(0, 1, &sr); c->Draw(3, 0);
        ComPtr<ID3D11CommandList> cl;
        if (FAILED(hr = c->FinishCommandList(FALSE, &cl))) { Log("shadow mask: FinishCommandList -> 0x%08lx", hr); dv.failed = true; return 0; }
        g.context11->ExecuteCommandList(cl.Get(), TRUE);
    } else g.context11->CopyResource(backBuffer, dv.out11.Get());
    if (FAILED(hr = g.device12->GetDeviceRemovedReason())) { Log("depth view: Direct3D 12 device lost, 0x%08lx", hr); dv.failed = true; return 0; }
    return 1;
}

// ---------------------------------------------------------------------------------------------------------------------
// ray tracing on the Direct3D 12 device: acceleration structures and an inline ray query pass.
// ---------------------------------------------------------------------------------------------------------------------
#include "version.h"
#include "out/build_id.h"        // F4RHI_COMMIT: written by build.ps1, "" outside a git clone
#include "out/raytest_vs.h"
#include "out/raytest_ps.h"   // kRayTestPs: shaders\raytest.hlsl compiled by build.ps1 with dxc

struct Rt {
    bool tried = false, ok = false;
    ComPtr<ID3D12Device5> device; ComPtr<ID3D12GraphicsCommandList4> list;
    ComPtr<ID3D12Resource> testVb, testBlas, testInstances, testTlas;
    ComPtr<ID3D12RootSignature> root; ComPtr<ID3D12PipelineState> pso; ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D11Texture2D> out11; ComPtr<ID3D12Resource> out12; UINT width = 0, height = 0;
};
static Rt rt;

// With F4RHI_DEBUG=1 the Direct3D 12 debug layer keeps its messages; this writes them to the log.
static void LogD3D12Messages()
{
    ComPtr<ID3D12InfoQueue> q; if (!g.device12 || FAILED(g.device12.As(&q))) return;
    UINT64 n = q->GetNumStoredMessages();
    for (UINT64 i = 0; i < n && i < 20; ++i) {
        SIZE_T len = 0; q->GetMessage(i, nullptr, &len); std::vector<char> buf(len);
        D3D12_MESSAGE* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (SUCCEEDED(q->GetMessage(i, m, &len))) Log("D3D12: %s", m->pDescription);
    }
    q->ClearStoredMessages();
}

static HRESULT Buffer12(UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state, ComPtr<ID3D12Resource>& out)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = heap;
    D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = flags;
    return g.device12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&out));
}
static HRESULT Upload12(const void* data, UINT64 size, ComPtr<ID3D12Resource>& out)
{
    HRESULT hr; void* p = nullptr;
    if (FAILED(hr = Buffer12(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, out))) return hr;
    if (FAILED(hr = out->Map(0, nullptr, &p))) return hr;
    memcpy(p, data, (size_t)size); out->Unmap(0, nullptr); return S_OK;
}

// Records the build of one acceleration structure on rt.list. `scratch` must live until the list has run.
static HRESULT BuildAccel(const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& in, ComPtr<ID3D12Resource>& result, ComPtr<ID3D12Resource>& scratch)
{
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {};
    rt.device->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
    if (!info.ResultDataMaxSizeInBytes) return E_INVALIDARG;
    HRESULT hr;
    if (FAILED(hr = Buffer12(info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, result))) return hr;
    if (FAILED(hr = Buffer12(info.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, scratch))) return hr;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC b = {}; b.Inputs = in;
    b.DestAccelerationStructureData = result->GetGPUVirtualAddress(); b.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
    rt.list->BuildRaytracingAccelerationStructure(&b, 0, nullptr);
    D3D12_RESOURCE_BARRIER u = {}; u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; u.UAV.pResource = result.Get(); rt.list->ResourceBarrier(1, &u);
    return S_OK;
}

// One triangle mesh as a bottom-level structure. Index buffer optional (indexFormat UNKNOWN: none).
static HRESULT BuildBlas(D3D12_GPU_VIRTUAL_ADDRESS vertices, UINT stride, UINT vertexCount, DXGI_FORMAT positionFormat,
                         D3D12_GPU_VIRTUAL_ADDRESS indices, UINT indexCount, DXGI_FORMAT indexFormat, ComPtr<ID3D12Resource>& blas, ComPtr<ID3D12Resource>& scratch)
{
    D3D12_RAYTRACING_GEOMETRY_DESC geo = {}; geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES; geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    geo.Triangles.VertexBuffer.StartAddress = vertices; geo.Triangles.VertexBuffer.StrideInBytes = stride; geo.Triangles.VertexCount = vertexCount;
    geo.Triangles.VertexFormat = positionFormat; geo.Triangles.IndexBuffer = indices; geo.Triangles.IndexCount = indexCount; geo.Triangles.IndexFormat = indexFormat;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = {}; in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE; in.NumDescs = 1; in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; in.pGeometryDescs = &geo;
    return BuildAccel(in, blas, scratch);
}

// The top-level structure over `count` instances already in a buffer at `instances`.
static HRESULT BuildTlas(D3D12_GPU_VIRTUAL_ADDRESS instances, UINT count, ComPtr<ID3D12Resource>& tlas, ComPtr<ID3D12Resource>& scratch)
{
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = {}; in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD; in.NumDescs = count; in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; in.InstanceDescs = instances;
    return BuildAccel(in, tlas, scratch);
}

// ---------------------------------------------------------------------------------------------------------------------
// the ray tracing scene, gathered from the game: F4RHI_Geometry (called from BSShaderAccumulator::RegisterObject_Standard,
// on several threads) copies each new mesh once and lists an instance per registration; the frame thread turns new
// meshes into bottom-level structures and each frame's instance list into the top-level structure.
// Offsets into the game's objects are from the source (BSGeometry, BSTriShape, BSGraphics::TriShape, buffers).
// ---------------------------------------------------------------------------------------------------------------------
#include "out/rayview_vs.h"
#include "out/rayview_ps.h"

struct MeshKey {
    const void* shape; const void* data; UINT vertices, indices;
    bool operator==(const MeshKey& o) const { return shape == o.shape && data == o.data && vertices == o.vertices && indices == o.indices; }
};
struct MeshKeyHash { size_t operator()(const MeshKey& k) const { return std::hash<const void*>()(k.shape) ^ (std::hash<const void*>()(k.data) * 31) ^ ((size_t)k.vertices << 20) ^ k.indices; } };
struct MeshCpu { MeshKey key; DXGI_FORMAT format; UINT stride; std::vector<unsigned char> positions; std::vector<unsigned short> indices; std::vector<UINT> triUv; std::vector<UINT> triAlpha /* the corners' vertex alpha, three bytes a triangle, where the game multiplies it into the alpha test (CornerAlpha) */; bool glass = false, once = false; std::vector<UINT> attr; bool attrDone = false, boundDone = false; float at[3] = {}, bound[4] = {}; float shape[10] = {}; bool shapeDone = false; /* F4RHI_EMISSIVE_LIGHTS: MeshGlowShape */ };   // hitch: attr (when attrDone): the mesh's attributes worked out ahead by the worker; at: where its object stands (nearest first); bound: of the positions, mesh space (hitch\scene_jobs.inl)   // triUv: for cut-out meshes, three texture coordinates per triangle (two halves each)
struct MeshGpu { ComPtr<ID3D12Resource> blas; UINT64 lastSeen; D3D12_GPU_VIRTUAL_ADDRESS address; UINT uvBase = ~0u, uvCount = 0; UINT attrBase = ~0u, attrCount = 0; bool attrUv = false; UINT uvPre = 0, attrPre = 0; /* corner alpha: words that lie in FRONT of uvBase / attrBase, last triangle first (included in uvCount / attrCount) */ UINT poolChunk = ~0u; UINT64 poolOffset = 0, bytes = 0; float bound[4] = {}; float shape[10] = {}; /* F4RHI_EMISSIVE_LIGHTS: MeshGlowShape (centre, half extents, area, mean normal; area 0 unknown) */ UINT64 builtAt = 0; /* w3-tlas: the scene frame its build was recorded in (F4RHI_SCENECHECK) */ };   // hitch: bound: centre and radius in mesh space, radius 0 unknown (F4RHI_CASTERCULL)   // poolChunk: with F4RHI_BLASPOOL the structure lives in a chunk of BlasPool (blas is then null); bytes: its size either way   // attr*: the mesh's stretch of the attribute pool of the rhi\rt passes (only with F4RHI_SOFTSHADOWS / F4RHI_GI)   // uvBase: where the mesh's texture coordinates start in the pool, in uints
struct SceneInstance { MeshKey key; float xf[16]; UINT64 lastSeen; UINT hints; UINT id; UINT64 mainSeen = 0, depthHintAt = 0; float radius = 0; unsigned char type = 0; UINT64 flags = 0; const void* vtable = nullptr; UINT tile = 0; float alphaRef = 0; bool glass = false; float tint[3] = {}; bool caster = false, playerBody = false, lod = false, player = false; UINT color = 0, glow = 0; float emissive[3] = {}; float backLight = 0; };   // caster: the caster feed knows it as a shadow caster (sun\casters.inl)   // color, glow: 1 + the colour-table entry of the diffuse texture / the glow map (0 none); emissive: the property's emit colour x scale, linear (F4RHI_GI only)   // glass, tint: a blended surface taken in as glass (F4RHI_RTGLASS; alphaRef is then its opacity)   // tile: 1 + the atlas tile of the object's cut-out texture, 0 solid   // mainSeen: frame of the last registration from the main view; radius: of the model bound   // hints: one bit per accumulation hint among the geometry's passes   // xf: the game's NiTransform (3 rotation rows of 4 floats, translation, scale)
enum { SKIP_OTHER_ACCUMULATOR, SKIP_LOD, SKIP_MERGE_INSTANCED, SKIP_FAULT, SKIP_SKINNED, SKIP_ALPHA, SKIP_TYPE, SKIP_LAYOUT, SKIP_NO_DATA, SKIP_BAD_INDEX, SKIP_COUNT };
static const char* const kSkipNames[SKIP_COUNT] = { "other accumulator", "distant LOD", "merge-instanced", "unreadable", "skinned", "alpha", "type", "vertex layout", "no CPU data", "bad index" };
// F4RHI_BLASPOOL=1: the bottom-level structures of static meshes are cut out of 64 MB buffers instead of each getting a
// committed resource of its own. A cell change makes some 12,000 of them and drops as many: at 0.25 to 0.4 ms per
// committed resource made, and as much per one released, that was 3 to 5 s of 200 ms frames after a load and a stall of
// 0.5 to 1.5 s when the old cell's meshes were let go (BASELINE_CHECKS.md P9, 2026-12-24). Frame thread only. A freed
// range is handed out again at once: a mesh is only dropped when no top-level structure has named it for 600 frames.
// hitch: (F4RHI_SCENERING) with the build no longer waiting for last frame's lists, a resource it lets go of may still be
// named by them: it is kept until the GPU has passed every list submitted so far (hitch\scene_jobs.inl, RingTake). Frame thread.
static std::vector<std::pair<UINT64, ComPtr<ID3D12Resource>>> g_sceneRetired; static bool g_sceneRingOn = false;
static bool SceneSpareChunk(ComPtr<ID3D12Resource>& out);   // hitch\scene_jobs.inl
// hitch-s1b: the stamp is two signals on (was g.fenceValue: the lists submitted so far). The list being recorded is
// submitted under the next value or the one after (a pass signals once for its copies and once for its list), and a
// resource let go in the middle of a build may be named earlier in that very list.
static void SceneRetire(ComPtr<ID3D12Resource>& r) { if (r && g_sceneRingOn) g_sceneRetired.push_back({ g.fenceValue + 2, r }); r.Reset(); }
// w3-tlas (2026-12-25, the street-size sun shadow that comes and goes; BASELINE_CHECKS R4). Both off by default; with
// neither set nothing below runs differently.
// F4RHI_SCENEFIX=1: (1) a pool range that is freed is not handed out again at once: it is held back until two scene
// builds later and until the GPU has passed every list submitted by then (BlasPool::Drain), so that nothing recorded
// or in flight can name a range another mesh is being built into; (2) a skinned mesh whose new pose finds no room in
// the frame's upload buffer keeps its instance with the last pose (it left the top-level structure for that frame);
// (3) a mesh key built a second time gives back the first structure's stretches of the coordinate and attribute pools.
// F4RHI_SCENECHECK=1 (further down, SceneCheck) counts what (1) is about, and what the shadow pass is given.
static bool SceneFixOn() { static const bool on = EnvIs("F4RHI_SCENEFIX", "1"); return on; }
static bool SceneCheckOn() { static const bool on = EnvIs("F4RHI_SCENECHECK", "1"); return on; }
struct BlasPool {
    struct Held { UINT chunk; UINT64 offset, bytes, frame, fence; }; std::vector<Held> held; UINT64 now = 0, heldSoFar = 0;   // w3-tlas: F4RHI_SCENEFIX; now: the scene's frame (RayViewBuild)
    struct Freed { UINT64 va, bytes, frame; }; Freed freedLog[256] = {}; UINT freedAt = 0;   // w3-tlas: F4RHI_SCENECHECK, the last ranges given back
    void FreeNow(const MeshGpu& m); void Drain(UINT64 completed);
    enum : UINT64 { kChunk = 64ull << 20, kAlign = 1024, kLargest = 16ull << 20 };   // (structures above kLargest keep a resource of their own)
    struct Chunk { ComPtr<ID3D12Resource> buffer; D3D12_GPU_VIRTUAL_ADDRESS va = 0; std::map<UINT64, UINT64> free; UINT64 used = 0; };   // free: offset -> size, neighbours merged
    std::vector<Chunk> chunks; std::multimap<UINT64, std::pair<UINT, UINT64>> bySize;   // size -> (chunk, offset) of every free range
    UINT64 allocs = 0, frees = 0, chunksMade = 0, chunksReleased = 0;
    static bool On() { static const bool on = EnvIs("F4RHI_BLASPOOL", "1"); return on; }
    void Unlist(UINT c, UINT64 offset, UINT64 size) { auto r = bySize.equal_range(size); for (auto it = r.first; it != r.second; ++it) if (it->second.first == c && it->second.second == offset) { bySize.erase(it); return; } }
    bool Alloc(UINT64 size, MeshGpu* out, ID3D12Resource** buffer);
    void Free(const MeshGpu& m);
};
static BlasPool g_blasPool;
bool BlasPool::Alloc(UINT64 size, MeshGpu* out, ID3D12Resource** buffer)
{
    size = (size + kAlign - 1) & ~(kAlign - 1); if (!size || size > kLargest) return false;
    auto it = bySize.lower_bound(size);   // the smallest free range that holds it
    if (it == bySize.end()) {
        UINT c = 0; while (c < chunks.size() && chunks[c].buffer) ++c;   // (the slot of a released chunk is used again)
        Chunk made; hitch::Scope hsChunk(hitch::kRtPoolChunk);   // hitch
        if (!SceneSpareChunk(made.buffer))   // hitch: F4RHI_SCENEPREP, a chunk the worker made ahead
        if (FAILED(Buffer12(kChunk, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, made.buffer))) return false;
        made.va = made.buffer->GetGPUVirtualAddress(); made.free[0] = kChunk; ++chunksMade;
        if (c == chunks.size()) chunks.push_back(std::move(made)); else chunks[c] = std::move(made);
        it = bySize.insert({ kChunk, { c, 0 } });
    }
    const UINT c = it->second.first; const UINT64 offset = it->second.second, had = it->first; bySize.erase(it);
    Chunk& ch = chunks[c]; ch.free.erase(offset);
    if (had > size) { ch.free[offset + size] = had - size; bySize.insert({ had - size, { c, offset + size } }); }
    ch.used += size; ++allocs;
    out->poolChunk = c; out->poolOffset = offset; out->bytes = size; out->address = ch.va + offset; *buffer = ch.buffer.Get();
    return true;
}
void BlasPool::Free(const MeshGpu& m)
{
    if (m.poolChunk >= chunks.size() || !chunks[m.poolChunk].buffer) return;
    if (SceneCheckOn()) freedLog[freedAt++ & 255] = { chunks[m.poolChunk].va + m.poolOffset, m.bytes, now };   // w3-tlas
    if (SceneFixOn()) { held.push_back({ m.poolChunk, m.poolOffset, m.bytes, now, g.fenceValue + 2 }); ++heldSoFar; return; }   // w3-tlas: given back by Drain (the chunk keeps counting it as used, so it is not released meanwhile)
    FreeNow(m);
}
void BlasPool::Drain(UINT64 completed)   // w3-tlas: RayViewBuild, before this frame's structures are placed
{
    for (size_t k = 0; k < held.size();) {
        const Held h = held[k]; if (h.frame + 2 > now || (h.fence > completed && h.frame + 8 > now)) { ++k; continue; }   // (eight builds on, no list that could name it is left anywhere: the ring holds four sets at most)
        MeshGpu m; m.poolChunk = h.chunk; m.poolOffset = h.offset; m.bytes = h.bytes; FreeNow(m);
        held[k] = held.back(); held.pop_back();
    }
}
void BlasPool::FreeNow(const MeshGpu& m)
{
    if (m.poolChunk >= chunks.size() || !chunks[m.poolChunk].buffer) return;
    Chunk& ch = chunks[m.poolChunk]; UINT64 offset = m.poolOffset, size = m.bytes; ch.used -= size; ++frees;
    auto next = ch.free.lower_bound(offset);
    if (next != ch.free.end() && next->first == offset + size) { Unlist(m.poolChunk, next->first, next->second); size += next->second; next = ch.free.erase(next); }
    if (next != ch.free.begin()) { auto prev = std::prev(next); if (prev->first + prev->second == offset) { Unlist(m.poolChunk, prev->first, prev->second); offset = prev->first; size += prev->second; ch.free.erase(prev); } }
    ch.free[offset] = size; bySize.insert({ size, { m.poolChunk, offset } });
    if (!ch.used) {   // an empty chunk is let go unless it is the only empty one (a cell change frees and fills hundreds of megabytes)
        bool another = false; for (UINT i = 0; i < chunks.size(); ++i) another |= i != m.poolChunk && chunks[i].buffer && !chunks[i].used;
        if (another) { Unlist(m.poolChunk, 0, kChunk); ch.free.clear(); SceneRetire(ch.buffer); ch.va = 0; ++chunksReleased; }   // hitch: SceneRetire for Reset
    }
}const UINT64 kSceneUploadSize = 64ull << 20, kSceneScratchSize = 64ull << 20;
enum { kAtlasSize = 4096, kTileSize = 128, kAtlasTiles = (kAtlasSize / kTileSize) * (kAtlasSize / kTileSize) };   // kTileSize is also in shaders\cutout.hlsli
const UINT kUvPoolUints = 24u << 20;   // 96 MB: 8 million cut-out triangles. It was 32 MB until 2026-12-25; a load into Boston or Cambridge needs up to 52, and a mesh that finds no room stays solid to every ray for as long as it is loaded (g_uvLost counts them)
const UINT kAttrPoolUints = 48u << 20;   // 192 MB (64 until 2026-12-25; up to 97 needed), made only for the rhi\rt passes: a normal a triangle, and for cut-out meshes three texture coordinates before it
// The rhi\rt passes (docs/port/rt_next.md), all off in the code (the play configuration in options\options.h switches most on): bit 0 F4RHI_SOFTSHADOWS=1 (the sun's mask comes from
// rtp::Passes::Shadow, with a penumbra and the denoiser), bit 1 F4RHI_GI=1 (one-bounce indirect light in place of the
// ambient), bit 2 F4RHI_RTGLASS=1 (blended surfaces enter the scene as glass; only with one of the other two).
// With none set nothing below changes: no attribute pool, no 64-byte instance records, no glass.
static bool EnvIs(const char* name, const char* value);
static bool RtNextRestir() { static int v = -1; if (v < 0) v = EnvIs("F4RHI_GI", "restir") || EnvIs("F4RHI_GI_RESTIR", "1") ? 1 : 0; return v != 0; }   // the indirect light by rtp::RestirGi (everything else of F4RHI_GI=1 as it is)
static int RtNextFlags() { static int v = -1; if (v < 0) { int f = (EnvIs("F4RHI_SOFTSHADOWS", "1") ? 1 : 0) | (EnvIs("F4RHI_GI", "1") || RtNextRestir() ? 2 : 0); if (EnvIs("F4RHI_LIGHTSHADOWS", "1")) f |= 8; if (EnvIs("F4RHI_RTREFLECT", "1") || EnvIs("F4RHI_RTREFLECT", "lite") || EnvIs("F4RHI_RTREFLECT", "metal")) f |= 16; if (f && EnvIs("F4RHI_RTGLASS", "1")) f |= 4; v = f; } return v; }   // 8: the local lights' pass (F4RHI_LIGHTSHADOWS, further down) needs the passes' scene and geometry texture too. 16: reflections (rt\rt_reflect_game.inl; the bit was 8 on branch w3-refl)
// Light through thin things (docs/port/rt_transmission.md; check R13), only with the rhi\rt passes, off by default:
// F4RHI_RTTRANSMIT=1 foliage (alpha-tested shapes whose material is a tree's, shader flag 61, or has back-light power; of their triangles those that are sheets, not the skin of a trunk: MarkThin),
// 2 also two-sided static sheets with back-light power that are not alpha-tested (cloth, shades). A shadow ray that
// meets only such surfaces is tinted and dimmed by each instead of stopped (rt_common.hlsli, RT_INST_THIN).
//   F4RHI_RTTRANSMIT_STRENGTH  share of the light one layer lets through (0.35)
//   F4RHI_RTTRANSMIT_LAYERS    layers a ray may cross; the next one stops it (3)
//   F4RHI_RTTRANSMIT_TINT      0..1: how far the light takes the layer's hue (1)
//   F4RHI_RTTRANSMIT_DEBUG=1   light that came through a thin layer is shown magenta in the sun's mask
//   F4RHI_RTTRANSMIT_FLAT      0..1: how flat a connected piece of a cut-out mesh must be to count as a sheet (0.25;
//                              0: every triangle of the mesh; rt\rt_thin.h)
// Contact shadows (F4RHI_CONTACTSHADOWS=1, on in the play configuration; with the rhi\rt passes): rt_common.hlsli ContactShadow, in the sun's and the lamps' traces.
//   F4RHI_CONTACTSHADOWS_LEN    the march's length in units (0, the default: 1.25 x the shadow rays' start offset at the pixel, 2.5 to 3.3 units up close)
//   F4RHI_CONTACTSHADOWS_REACH  pixels further from the camera than this get none (1000 units)
static bool RtContact() { static int v = -1; if (v < 0) v = RtNextFlags() && EnvIs("F4RHI_CONTACTSHADOWS", "1") ? 1 : 0; return v != 0; }
static int RtTransmit() { static int v = -1; if (v < 0) { char e[8]; const int m = f4opt::Env("F4RHI_RTTRANSMIT", e, sizeof e) ? atoi(e) : 0; v = RtNextFlags() && m > 0 ? (m > 2 ? 2 : m) : 0; } return v; }
static float RtTransmitStrength() { static float v = -1; if (v < 0) { char e[32]; v = GetEnvironmentVariableA("F4RHI_RTTRANSMIT_STRENGTH", e, sizeof e) ? (float)atof(e) : 0.35f; if (!(v > 0 && v <= 1)) v = 0.35f; } return v; }
static void IntroSkip(const char* where);   // F4RHI_SKIPINTRO, by DllMain
// ---------------------------------------------------------------------------------------------------------------------
// Light classes (docs/port/rt_lights.md section 8; rhi\rt\rt_lightclass.h; check R11): which local lights come from
// something one can see (fixture), which are passing effects, and which are the level designers' fill lights.
//   F4RHI_LIGHTFILL          what is done with the fills (needs F4RHI_LIGHTSHADOWS=1, or F4RHI_GI for its list): 0 nothing, 1 lit
//                            but not shadowed, 2 dimmed by F4RHI_LIGHTFILL_SCALE (0.25), 3 removed (the default, by the
//                            project decision; 0 restores the game's lighting), 4 shadowed softly: a fill's rays stop
//                            F4RHI_LIGHTFILL_NEAR units short of it (unset: a quarter of its radius, 32 to 192; at most
//                            252), so what surrounds the light itself does not shut it in, and it shines from a source of
//                            radius F4RHI_LIGHTFILL_SIZE (32) for broad shadows; F4RHI_LIGHTFILL_SCALE acts here only
//                            when set (1 otherwise)
//   F4RHI_LIGHTFILL_GI       1 (default): the indirect light's own light list (F4RHI_GI) follows modes 2 and 3; 0: fills stay in it
//   F4RHI_LIGHTCENSUS        1: every light of the frame is logged with its class, once per cell the player enters (and at
//                            the console entry "lightcensus [NAME]" whether or not this is set)
//   F4RHI_LIGHTCLASS         1: the classes are worked out with none of the above (for F4RHI_LIGHTSHADOWS_DEBUG=4)
//   F4RHI_LIGHTCLASS_FILE    a text file of "<form id in hexadecimal> <fixture|effect|fill|unknown>" lines that overrule the
//                            rules, by a reference's id or its base form's (default: f4rhi_lightclass.txt in the game's folder)
//   F4RHI_LIGHTCLASS_EMISSIVE, _EMISSIVE_MIN, _EMISSIVE_MAX   a glowing shape within EMISSIVE x the light's radius (0.25),
//                            but at least MIN (48) and at most MAX (256) units, makes a bare light a fixture
//   F4RHI_LIGHTCLASS_EMIT    how bright a shape's own light must be to count as glowing (0.02, linear)
//   F4RHI_LIGHTCLASS_SHAPE   the most of a glowing shape's radius taken off the distance to it (96 units)
//   F4RHI_LIGHTCLASS_SIGNS, _SHADOW, _MODEL, _OWNER   0 switches one rule off (rt_lightclass.h: LightClassRules)
//   F4RHI_LIGHTCLASS_FILL_RADIUS, _FILL_INTENSITY    a bare light smaller / brighter than this is "unknown", not a fill (0: any)
//   F4RHI_LIGHTCLASS_SETTLE  frames a light must have been seen before it is called a fill (30): the glowing shapes
//                            beside it may not be in the scene yet when a cell has just loaded
// ---------------------------------------------------------------------------------------------------------------------
struct EmissiveShape { float pos[3], radius; const void* geometry; };
struct LightClasses {
    int wanted = -1, fill = 0; float shade = 64; float fillScale = 0.25f, fillNear = -1, fillSize = 32; bool fillGi = true, census = false; rtp::LightClassRules rules; float emitMin = 0.02f, shapeMax = 96; UINT settle = 30;
    std::vector<rtp::LightOverride> list;
    struct Entry { const void* ni; UINT refId; rtp::LightFacts facts; unsigned char cls, rule; UINT64 at, seen, first; unsigned char skip; };   // skip: LightClassOf
    std::unordered_map<const void*, Entry> cache; std::mutex lock;
    std::vector<EmissiveShape> glow; bool glowKnown = false;   // this frame's shapes that give off light (the frame thread's own)
};
static LightClasses lcls;
// The glowing shape nearest a place: its distance less its radius (shapeMax at most), 1e30 when there is none.
static float LightGlowNearest(const float* pos, const void** nearest, float* nearestRadius)
{
    float best = 1e30f; *nearest = nullptr; *nearestRadius = 0;
    for (const EmissiveShape& s : lcls.glow) { const float dx = s.pos[0] - pos[0], dy = s.pos[1] - pos[1], dz = s.pos[2] - pos[2];
        float d = sqrtf(dx * dx + dy * dy + dz * dz) - (s.radius < lcls.shapeMax ? s.radius : lcls.shapeMax); if (d < 0) d = 0;
        if (d < best) { best = d; *nearest = s.geometry; *nearestRadius = s.radius < lcls.shapeMax ? s.radius : lcls.shapeMax; } }
    return best;
}
static std::atomic<int> g_lightCensusAsk{ 0 }; static char g_lightCensusName[64];   // the console entry "lightcensus [NAME]"
static bool LightClassWanted()
{
    if (lcls.wanted >= 0) return lcls.wanted != 0;
    static std::mutex once; std::lock_guard<std::mutex> hold(once); if (lcls.wanted >= 0) return lcls.wanted != 0;
    char e[260]; auto num = [&](const char* name, double def) { return f4opt::Env(name, e, sizeof e) ? atof(e) : def; };
    lcls.fill = (int)num("F4RHI_LIGHTFILL", 3); if (lcls.fill < 0 || lcls.fill > 4) lcls.fill = 0;
    lcls.fillScale = (float)num("F4RHI_LIGHTFILL_SCALE", 0.25); if (!(lcls.fillScale >= 0 && lcls.fillScale <= 4)) lcls.fillScale = 0.25f;
        { char set[8]; if (lcls.fill == 4 && !f4opt::Env("F4RHI_LIGHTFILL_SCALE", set, sizeof set) && GetLastError() == ERROR_ENVVAR_NOT_FOUND) lcls.fillScale = 1; }   // (mode 4 dims only when asked to)
        lcls.fillNear = (float)num("F4RHI_LIGHTFILL_NEAR", -1); if (!(lcls.fillNear >= 0 && lcls.fillNear <= 252)) lcls.fillNear = -1;
        lcls.fillSize = (float)num("F4RHI_LIGHTFILL_SIZE", 32); if (!(lcls.fillSize >= 0 && lcls.fillSize <= 256)) lcls.fillSize = 32;
    lcls.fillGi = num("F4RHI_LIGHTFILL_GI", 1) != 0; lcls.census = num("F4RHI_LIGHTCENSUS", 0) != 0;
    rtp::LightClassRules& r = lcls.rules;
    r.emissiveReach = (float)num("F4RHI_LIGHTCLASS_EMISSIVE", r.emissiveReach); r.emissiveMin = (float)num("F4RHI_LIGHTCLASS_EMISSIVE_MIN", r.emissiveMin); r.emissiveMax = (float)num("F4RHI_LIGHTCLASS_EMISSIVE_MAX", r.emissiveMax);
    r.signs = num("F4RHI_LIGHTCLASS_SIGNS", 1) != 0; r.shadowIsSource = num("F4RHI_LIGHTCLASS_SHADOW", 1) != 0; r.modelIsSource = num("F4RHI_LIGHTCLASS_MODEL", 1) != 0; r.foreignIsSource = num("F4RHI_LIGHTCLASS_OWNER", 1) != 0;
    r.fillMinRadius = (float)num("F4RHI_LIGHTCLASS_FILL_RADIUS", 0); r.fillMaxIntensity = (float)num("F4RHI_LIGHTCLASS_FILL_INTENSITY", 0);
    lcls.emitMin = (float)num("F4RHI_LIGHTCLASS_EMIT", 0.02); lcls.shapeMax = (float)num("F4RHI_LIGHTCLASS_SHAPE", 96); lcls.settle = (UINT)num("F4RHI_LIGHTCLASS_SETTLE", 30);
    lcls.shade = (float)num("F4RHI_LIGHTSHADOWS_SHADE", 64); if (!(lcls.shade >= 0 && lcls.shade <= 252)) lcls.shade = 64;
    const bool view = EnvIs("F4RHI_LIGHTSHADOWS_DEBUG", "4");
    const bool on = ((RtNextFlags() & (2 | 8)) && (lcls.fill || lcls.census || view || num("F4RHI_LIGHTCLASS", 0) != 0)) || ((RtNextFlags() & 8) && lcls.shade > 0);
    if (on) {
        char path[MAX_PATH + 32] = "f4rhi_lightclass.txt";
        { DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH); if (n >= MAX_PATH) n = 0; while (n && path[n - 1] != '\\') --n; strcpy_s(path + n, sizeof path - n, "f4rhi_lightclass.txt"); }   // beside the executable, whatever the working directory (the stock launcher's may differ)
        GetEnvironmentVariableA("F4RHI_LIGHTCLASS_FILE", path, sizeof path);
        FILE* file = nullptr; int lines = 0, refused = 0;
        if (!fopen_s(&file, path, "r") && file) { char line[256]; while (fgets(line, sizeof line, file)) { rtp::LightOverride o; const char* s = line; while (*s == ' ' || *s == '\t') ++s; if (!*s || *s == '#' || *s == '\r' || *s == '\n') continue;
                if (rtp::ParseLightOverride(s, &o) && lcls.list.size() < 65536) { lcls.list.push_back(o); ++lines; } else ++refused; } fclose(file); }
        Log("lamps: light classes on: fills %s (F4RHI_LIGHTFILL=%d, scale %.2f; the indirect light's list %s), census %s; a glowing shape (own light over %.3f) within %.2f x radius (%.0f to %.0f units, up to %.0f of its radius taken off) makes a bare light a fixture; rules: signs %d, shadow %d, model %d, owner %d; fills need radius over %.0f, intensity under %.2f (0: any) and %u frames seen; list \"%s\": %s, %d ids (%d lines refused)",
            lcls.fill == 0 ? "as any light" : lcls.fill == 1 ? "lit, not shadowed" : lcls.fill == 2 ? "dimmed" : lcls.fill == 4 ? "shadowed softly" : "removed", lcls.fill, lcls.fillScale, lcls.fillGi ? "follows" : "keeps them", lcls.census ? "once a cell" : "on request",
            lcls.emitMin, r.emissiveReach, r.emissiveMin, r.emissiveMax, lcls.shapeMax, (int)r.signs, (int)r.shadowIsSource, (int)r.modelIsSource, (int)r.foreignIsSource, r.fillMinRadius, r.fillMaxIntensity, lcls.settle, path, file ? "read" : "not there", lines, refused);
        if (lcls.fill && !(RtNextFlags() & 8)) Log("lamps: F4RHI_LIGHTFILL acts on the direct light only with F4RHI_LIGHTSHADOWS=1 (the game draws its lights itself otherwise); here it acts on the indirect light's list alone");
    }
    lcls.wanted = on ? 1 : 0; return on;
}

// ---- glowing shapes as lights (F4RHI_EMISSIVE_LIGHTS=1; rt\rt_emissive.h, docs/port/rt_emissive.md) -------------------
// A glowing shape of the scene (the list above: a lighting-shader material with an emit colour) that no light of the game
// stands beside becomes one to four lights of the local lights' list (F4RHI_LIGHTSHADOWS) and of the list the indirect
// light's hits read. Nothing of it runs, and nothing changes, unless the switch is 1.
//   F4RHI_EMISSIVE_LIGHTS_SCALE   multiplies each shape's power (1): the reach goes with its square root
//   F4RHI_EMISSIVE_LIGHTS_MAX     the most lights a frame (32); nearest and strongest shapes first, those lit stay lit
//   F4RHI_EMISSIVE_LIGHTS_CAP     the most a light's colour may be (0.6, luma); _RADIUS the most it reaches (256 units);
//   F4RHI_EMISSIVE_LIGHTS_MIN     no light for a shape whose reach would be under this (40 units)
//   F4RHI_EMISSIVE_LIGHTS_GLOWMAP what a glow map is taken to leave of the emit colour (0.3: its mean is on the GPU alone)
//   F4RHI_EMISSIVE_LIGHTS_MATCH   multiplies the distance within which a game's light makes the shape "its lamp" (1)
//   F4RHI_EMISSIVE_LIGHTS_FADE    frames a light takes to come and go (45); _GI 0 keeps them out of the hits' list
//   F4RHI_EMISSIVE_LIGHTS_LIST    1: the log's 600-frame line is followed by one line a light made
struct EmissiveLights {
    int on = -1; rtp::EmissiveRules rules; UINT maxLights = 32, fade = 45, settle = 30; float glowMap = 0.3f, match = 1; bool gi = true, list = false;
    struct Shape { float colour[3] = {}, target[3] = {}; float level = 0, score = 0, radius = 0, bound = 0; UINT64 seen = 0, first = 0, matchedAt = 0, readAt = 0, movedAt = 0; bool lit = false, known = false, mesh = false, tried = false; int why = 0, can = 0; UINT id = 0, count = 0;
                   rtp::EmissiveShapeIn in = {}; rtp::Light made[4] = {}; };
    std::unordered_map<const void*, Shape> shapes;
    struct Near { float pos[3], reach; }; std::vector<Near> gameAll, gameLamp;   // the game's own lights (world space): those the hits read, those the lamp pass took last frame
    std::vector<rtp::Light> lights; std::vector<const void*> keys; UINT64 builtAt = ~0ull;   // this frame's lights, world space
    SRWLOCK litLock = SRWLOCK_INIT; std::vector<UINT> litIds;   // the instances (SceneInstance::id, in order) whose light is in the lists: their own glow is left out at the hits
    double ms = 0, lastMs = 0; long frames = 0, shapesSum = 0, freeSum = 0, madeSum = 0, splitSum = 0, why[7] = {};
};
static EmissiveLights em;
static bool EmissiveLightsOn()
{
    if (em.on >= 0) return em.on != 0;
    static std::mutex once; std::lock_guard<std::mutex> hold(once); if (em.on >= 0) return em.on != 0;
    char e[64]; auto num = [&](const char* name, double def) { return f4opt::Env(name, e, sizeof e) ? atof(e) : def; };
    const bool on = num("F4RHI_EMISSIVE_LIGHTS", 0) == 1;
    if (on) {
        rtp::EmissiveRules& r = em.rules; auto in = [](double v, double lo, double hi, double def) { return (float)(v >= lo && v <= hi ? v : def); };
        r.scale = in(num("F4RHI_EMISSIVE_LIGHTS_SCALE", 1), 0, 1000, 1); r.cap = in(num("F4RHI_EMISSIVE_LIGHTS_CAP", 0.6), 0.01, 16, 0.6); r.maxRadius = in(num("F4RHI_EMISSIVE_LIGHTS_RADIUS", 256), 16, 2048, 256);
        r.minRadius = in(num("F4RHI_EMISSIVE_LIGHTS_MIN", 40), 1, 2048, 40); em.glowMap = in(num("F4RHI_EMISSIVE_LIGHTS_GLOWMAP", 0.3), 0, 1, 0.3f); em.match = in(num("F4RHI_EMISSIVE_LIGHTS_MATCH", 1), 0, 16, 1);
        em.maxLights = (UINT)in(num("F4RHI_EMISSIVE_LIGHTS_MAX", 32), 1, 256, 32); em.fade = (UINT)in(num("F4RHI_EMISSIVE_LIGHTS_FADE", 45), 1, 600, 45);
        em.gi = num("F4RHI_EMISSIVE_LIGHTS_GI", 1) != 0; em.list = num("F4RHI_EMISSIVE_LIGHTS_LIST", 0) != 0;
        Log("emissive lights (F4RHI_EMISSIVE_LIGHTS=1): glowing shapes without a lamp of their own become lights: power x %.2f, reach %.0f to %.0f units, colour up to %.2f, a glow map counts as x %.2f, %u lights a frame at most, %u frames to come and go, a game's light within %.2f x its fixture reach is the shape's lamp; the hits' list %s",
            r.scale, r.minRadius, r.maxRadius, r.cap, em.glowMap, em.maxLights, em.fade, em.match, em.gi ? "gets them too (and the shape's own glow is left out at hits)" : "does not");
    }
    em.on = on ? 1 : 0; return on;
}
extern "C" { static void EmissiveLightsBuild(const float* eyeWorld, UINT64 now); }   // (defined inside the exports' extern "C" block; rhi\hitch\hitch_test.inl calls it)
static bool GlowWanted() { return LightClassWanted() || EmissiveLightsOn(); }   // the scene's walk collects the shapes that glow
// Is this instance's light in the lists (so that the hits of the indirect light leave its own glow out: INST_NOGLOW)? Any thread.
static bool EmissiveLit(UINT id)
{
    if (em.on <= 0) return false;
    AcquireSRWLockShared(&em.litLock); const bool lit = std::binary_search(em.litIds.begin(), em.litIds.end(), id); ReleaseSRWLockShared(&em.litLock);
    return lit;
}

// Skinned meshes: the vertices are moved by bones on the GPU, so the mesh in the vertex buffer is the rest pose. Each frame
// the registering thread works out the bone matrices and the skinned positions the way the game's own software skinner does
// (BSGraphics::Utility::ApplySkinningToGeometry, 0x141d2a9d0), in world space, and the frame thread rebuilds the mesh's
// bottom-level structure from them.
struct SkinSource { MeshKey key; std::vector<float> pos, weights; std::vector<unsigned char> bones; std::vector<unsigned short> indices; float extent = -1; /* hitch-s1b: the rest pose's largest side, -2 not a mesh (F4RHI_GEOCHECK) */ };   // per vertex: 3 floats, 4 weights, 4 bone numbers
// Shared / exclusive lock (the registering threads mostly look things up; a std::mutex here had them queue behind one another).
struct SceneLock { SRWLOCK s = SRWLOCK_INIT;   // hitch: the lock is tried first, a wait is timed
    void lock() { if (TryAcquireSRWLockExclusive(&s)) return; hitch::Scope w(hitch::kLockScene); AcquireSRWLockExclusive(&s); } void unlock() { ReleaseSRWLockExclusive(&s); }
    void lock_shared() { if (TryAcquireSRWLockShared(&s)) return; hitch::Scope w(hitch::kLockScene); AcquireSRWLockShared(&s); } void unlock_shared() { ReleaseSRWLockShared(&s); } };
struct SkinnedEntry {
    SRWLOCK lock = SRWLOCK_INIT;   // the fields below, between registering threads (the frame thread walks the table with skinLock held exclusively instead)
    std::shared_ptr<SkinSource> source; std::vector<float> world;   // world: this frame's skinned positions
    UINT64 agedAt = 0 /* the build it was left out of for not having been seen */, lastSeen = 0, claimed = ~0ull, fed = ~0ull, looked = 0 /* the claim the caster feed made itself, and the frame it last looked at this mesh (sun\casters.inl, F4RHI_SKINFEED) */, version = 0, builtVersion = ~0ull, paletteHash = 0, depthHintAt = 0; UINT hints = 0, id = 0, updates = 0, poseFrame = 0; /* the game's frame count when it was claimed */ bool sourceChanged = false;   // version: counts new poses
    ComPtr<ID3D12Resource> blas; UINT64 blasSize = 0, scratchSize = 0;
    // The structure's place: its own resource (blas), or with F4RHI_BLASPOOL=1 a range of the pool (pooled). blasVa is non-zero once it has one.
    MeshGpu pooled; bool inPool = false; D3D12_GPU_VIRTUAL_ADDRESS blasVa = 0; ID3D12Resource* blasIn = nullptr;
    void Drop() { if (inPool) g_blasPool.Free(pooled); inPool = false; SceneRetire(blas); blasVa = 0; blasIn = nullptr; }   // hitch: SceneRetire for Reset   // frame thread
};
struct Scene {
    std::unordered_map<const void*, SkinnedEntry> skinned;      // guarded by skinLock
    long persisted = 0; std::atomic<long> skinnedMeshes, skinnedVertices, skinFailed, skinUnmoved, skinRebuilt, skinRefitted, skinDynamic; std::atomic<long long> skinMicroseconds; UINT liveSkinned = 0;
    std::atomic<bool> on{ false };
    SceneLock lock;                                            // guards the next two, the read-back and flattened-shape tables and the cut-out tiles: shared by the registering threads when they only look up, exclusive to change
    SceneLock skinLock;                                        // guards `skinned` (the table: shared to find an entry, whose own lock then guards its fields; exclusive to add, remove or walk)
    std::unordered_map<MeshKey, int, MeshKeyHash> known;       // 1 copied or being copied, -1 rejected
    std::vector<MeshCpu> pending;
    // The game's registrations do not line up with its Present calls (a frame's list arrives in pieces), so instances are
    // kept per geometry object with the frame they were last registered in, and stay in the scene for two frames after.
    // Frame thread only: the registering threads write Touch records into buffers of their own (SceneTouch), which the
    // frame thread empties into this table once a frame (SceneApplyTouches).
    std::unordered_map<const void*, SceneInstance> instances;
    std::atomic<UINT64> frameNow{ 0 };
    std::atomic<long> hintSeen[32], gapSeen[5], acceptedWithoutDepthHint;   // per hint: geometries carrying it; gaps: frames since the same geometry was last registered (1, 2, 3-4, 5-8, more)
    bool depthWritersOnly = true;                                            // only geometries with a depth pre-pass (hints 25, 26); numpad 9
    struct Accumulator { const void* p; UINT mode; UINT64 count; } accumulators[16]; int accumulatorCount = 0;
    std::atomic<long> skipped[SKIP_COUNT]; std::atomic<long> seen, typeSeen[16], shadowSeen, modeSeen[40], modeTaken[40]; UINT modeMask = 0xffffffffu;   // modeMask: bit n lets shadow-view render mode 13 + n in (F4RHI_MODES, for finding out what each holds)
    // frame thread only
    std::unordered_map<MeshKey, MeshGpu, MeshKeyHash> blas;
    ComPtr<ID3D12Resource> upload, scratch, instanceBuffer, tlas, tlasScratch; unsigned char* uploadAt = nullptr; D3D12_RAYTRACING_INSTANCE_DESC* instanceAt = nullptr;
    UINT instanceCapacity = 0, liveInstances = 0, listedInstances = 0; UINT64 tlasSize = 0, tlasScratchSize = 0, frame = 0, blasBytes = 0; D3D12_GPU_VIRTUAL_ADDRESS tlasAddress = 0; UINT64 tlasPresent = 0; float tlasFrom[3] = {}; bool tlasAsked = false;   /* when it was built, and from which place of the world its own space counts; tlasAsked: the g-buffer has traced it since (CutSceneSet) */
    bool transposeRotation = true, usePosAdjust = true, tried = false, ok = false; UINT64 builtForPresent = 0;
    ComPtr<ID3D12RootSignature> root; ComPtr<ID3D12PipelineState> pso;
    // Texture cut-outs (shaders\cutout.hlsli). tiles and tileRequests are guarded by lock, the rest is the frame thread's.
    std::unordered_map<const void*, UINT> tiles;                              // texture (its name entry) -> atlas tile
    struct TileRequest { UINT tile; ID3D11ShaderResourceView* srv; };         // srv: a reference is held until the tile is drawn
    std::vector<TileRequest> tileRequests;
    unsigned char tileReady[kAtlasTiles] = {};
    ComPtr<ID3D11Texture2D> atlas11; ComPtr<ID3D12Resource> atlas12, uvPool, infoBuffer; ComPtr<ID3D11RenderTargetView> atlasRtv; ComPtr<ID3D11PixelShader> atlasPs; ComPtr<ID3D11SamplerState> atlasSampler;
    UINT* infoAt = nullptr; std::vector<std::pair<UINT, UINT>> uvFree;        // uvFree: unused stretches of the pool (start, count), in uints
    // The rhi\rt passes' own scene data, beside the above so that the older shaders read what they always read (frame thread only):
    ComPtr<ID3D12Resource> attrPool, instBuffer; rtp::Instance* instAt = nullptr; std::vector<std::pair<UINT, UINT>> attrFree; long glassInstances = 0, thinInstances = 0, thinTris = 0, thinTrisOf = 0; std::atomic<long> glassSeen;
    bool cutouts = true; long cutoutInstances = 0, tilesDrawn = 0, tilesFailed = 0; std::atomic<long> cutoutSeen, cutoutNoTexture;
    // The colour table of the indirect light (F4RHI_GI; docs/port/rt_next.md 4.2): 256 x 256 texels, one a texture, each
    // holding that texture's mean colour, drawn once by Direct3D 11 from the game's own view of it. colors and
    // colorRequests are guarded by colorLock (registering threads look up and add), the rest is the frame thread's.
    SRWLOCK colorLock = SRWLOCK_INIT; std::unordered_map<const void*, UINT> colors; std::vector<TileRequest> colorRequests;
    std::atomic<bool> tableOn{ false }; std::vector<unsigned char> colorReady; long colorsDrawn = 0, colorsFailed = 0, emissiveInstances = 0, tableInstances = 0; std::atomic<long> colorNoTexture;
    ComPtr<ID3D11Texture2D> table11; ComPtr<ID3D12Resource> table12; ComPtr<ID3D11RenderTargetView> tableRtv; ComPtr<ID3D11PixelShader> tablePs;
};
static Scene scene;
static double g_worldInViewMs = 0;      // when the draw count (over 1200 a frame) or the ray tracing scene (300 objects) first said the world is on screen (0: not yet); tests only
static UINT64 g_presentIndex = 0;        // counts the game's Present calls
static int g_viewOn = 0;                 // the debug view shown at Present (0 none)

static void SceneTouch(const void* geometry, const MeshKey& key, const float* xf, UINT hints);
static void SceneAdd(const MeshKey& key, DXGI_FORMAT format, UINT stride, const unsigned char* positions, const unsigned short* indices, const float* xf)
{
    std::lock_guard<SceneLock> hold(scene.lock);
    if (scene.known.find(key) == scene.known.end()) {
        scene.known[key] = 1;
        MeshCpu m; m.key = key; m.format = format; m.stride = stride; m.positions.assign(positions, positions + (size_t)stride * key.vertices); m.indices.assign(indices, indices + key.indices);
        scene.pending.push_back(std::move(m));
    }
    SceneTouch(key.shape, key, xf, 1u << 25);
}

static void LifeFault(); static bool BadRead(const void* p, size_t n);   // hitch-s1b: sun\casters.inl; further down
// What the hook reads from one BSGeometry. Plain data and no C++ objects: these two functions catch access violations.
struct GeomRead { float bound[4]; UINT64 flags; const void* vtable; const unsigned char* dynamicData; UINT dynamicSize; ID3D11Buffer* vbGpu; ID3D11Buffer* ibGpu; UINT vbOffset, vbSize, ibOffset, ibSize; bool gpuPending; const void* shape; const unsigned char* vdata; const unsigned char* idata; UINT64 desc; UINT triangles, vertices; unsigned char type; bool skinned, alpha; unsigned short alphaFlags; UINT lod0; float xf[16]; };
static bool ReadGeometry(const char* geo, GeomRead* o)
{
    __try {
        o->vtable = *(const void* const*)geo; memcpy(o->xf, geo + 0x70, 64); memcpy(o->bound, geo + 0x120, 16);   // kModelBound: centre, radius
        { const char* prop = *(const char* const*)(geo + 0x138); o->flags = prop ? *(const UINT64*)(prop + 0x30) : 0; }   // BSShaderProperty flags
        const char* alpha = *(const char* const*)(geo + 0x130);
        o->alpha = alpha != nullptr; o->alphaFlags = alpha ? *(const unsigned short*)(alpha + 0x28) : 0;   // NiAlphaProperty flags: bit 0 blending, bit 9 alpha test
        o->skinned = *(void* const*)(geo + 0x140) != nullptr; o->lod0 = *(const UINT*)(geo + 0x170);       // BSMeshLODTriShape: triangle count of the finest level
        const char* shape = *(const char* const*)(geo + 0x148); o->shape = shape;
        o->desc = *(const UINT64*)(geo + 0x150); o->type = *(const unsigned char*)(geo + 0x158);
        o->triangles = *(const UINT*)(geo + 0x160); o->vertices = *(const unsigned short*)(geo + 0x164);
        o->vdata = o->idata = nullptr; o->dynamicData = nullptr; o->dynamicSize = 0; o->vbGpu = o->ibGpu = nullptr; o->vbOffset = o->vbSize = o->ibOffset = o->ibSize = 0; o->gpuPending = false;
        if (o->type == 4) { o->dynamicSize = *(const UINT*)(geo + 0x170); o->dynamicData = *(const unsigned char* const*)(geo + 0x180); }   // BSDynamicTriShape: positions (halves) in its own CPU stream
        if (shape) {
            const char* vb = *(const char* const*)(shape + 8); const char* ib = *(const char* const*)(shape + 0x10);
            if (vb) { o->vdata = *(const unsigned char* const*)(vb + 8); o->vbGpu = *(ID3D11Buffer* const*)vb; o->vbSize = *(const UINT*)(vb + 0x34); o->vbOffset = *(const UINT*)(vb + 0x48); if (*(const volatile unsigned char*)(vb + 0x4e)) o->gpuPending = true; }   // BSGraphics::Buffer: data size +0x34, offset in a shared heap buffer +0x48, upload pending +0x4e
            if (ib) { o->idata = *(const unsigned char* const*)(ib + 8); o->ibGpu = *(ID3D11Buffer* const*)ib; o->ibSize = *(const UINT*)(ib + 0x34); o->ibOffset = *(const UINT*)(ib + 0x48); if (*(const volatile unsigned char*)(ib + 0x4e)) o->gpuPending = true; }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { LifeFault(); return false; }
}
static int CopyMesh(const GeomRead* r, UINT stride, UINT take, unsigned char* positions, unsigned short* indices)   // 0 copied, 1 unreadable, 2 an index out of range
{
    __try {
        for (UINT i = 0; i < r->vertices; ++i) memcpy(positions + (size_t)i * take, r->vdata + (size_t)i * stride, take);
        const unsigned short* s = (const unsigned short*)r->idata; UINT n = r->triangles * 3;
        for (UINT i = 0; i < n; ++i) { unsigned short v = s[i]; if (v >= r->vertices) return 2; indices[i] = v; }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
}

// hitch-s1b: NOTHING UNCHECKED REACHES A STRUCTURE BUILD. What the scene reads out of the game's memory (positions, bone
// matrices, world transforms) is read without the game's locks; the geometry life guard (sun\casters.inl) keeps a read
// off a destroyed geometry, but bones are plain nodes with no destruction hook, and a vertex buffer can be given to
// another mesh under a geometry that still lives. A mesh of random positions is a soup of triangles each as large as
// the whole mesh: every ray meets most of them, a frame of the trace passes takes the GPU seconds, and Windows takes
// the device away as hung (0x887a0006; the two losses of the first F4RHI_SMOOTH runs followed a cell change by seconds,
// each after one frame whose submit took 550 ms). So, whatever the read was:
//   - a static mesh enters only with finite positions (full floats: under 1e6 units from the mesh's origin);
//   - a skinned pose enters only finite and no larger than 16 times its rest pose plus 2000 units;
//   - an instance is listed only with a finite transform whose rotation rows are 0.1 to 10 long, scale under 1000,
//     place within 1e6 units;
//   - F4RHI_GEOCHECK=2 also refuses a static mesh of 128 triangles or more whose triangles are, on average, over 0.35
//     of the mesh's own extent (random positions give 0.5 to 0.7; a modelled mesh is far under 0.2).
// A refused mesh is asked for again after 600 frames. F4RHI_GEOCHECK=0: none of it. The 600-frame line counts each kind.
static float HalfToFloat(unsigned short h);
static int GeoCheck() { static const int v = [] { char e[8]; if (!GetEnvironmentVariableA("F4RHI_GEOCHECK", e, sizeof e)) return 1; return e[0] == '0' ? 0 : e[0] == '2' ? 2 : 1; }(); return v; }
struct MeshKey; static std::vector<std::pair<UINT64, MeshKey>> g_geoRetry;   // refused meshes and the frame of the refusal (the scene's lock)
static std::atomic<long> g_geoRejected[4];   // 0 a mesh's positions, 1 a mesh that is a soup, 2 a skinned pose, 3 an instance's transform (counted every frame it is left out)
static inline bool XfSane(const float* xf)   // the game's NiTransform: rotation rows at 0, 4, 8; translation at 12; scale at 15
{
    if (!(fabsf(xf[15]) < 1000.0f)) return false;
    for (int r = 0; r < 3; ++r) { const float* q = xf + r * 4; const float l = q[0] * q[0] + q[1] * q[1] + q[2] * q[2]; if (!(l > 0.01f && l < 100.0f) || !(fabsf(xf[12 + r]) < 1e6f)) return false; }
    return true;
}
// 0 fine, 1 a position that is not a number or out of range, 2 a soup. take: bytes a vertex (12 floats, 8 halves).
static int MeshWhyNot(const unsigned char* positions, UINT take, bool full, UINT vertices, const unsigned short* indices, UINT indexCount)
{
    const int level = GeoCheck(); if (!level || !vertices) return 0;
    auto at = [&](UINT v, float* p) { const unsigned char* s = positions + (size_t)v * take; if (full) memcpy(p, s, 12); else { unsigned short h[3]; memcpy(h, s, 6); for (int k = 0; k < 3; ++k) p[k] = (h[k] & 0x7c00) == 0x7c00 ? INFINITY : HalfToFloat(h[k]); } };
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (UINT i = 0; i < vertices; ++i) { float p[3]; at(i, p); for (int r = 0; r < 3; ++r) { if (!(fabsf(p[r]) < 1e6f)) return 1; if (p[r] < lo[r]) lo[r] = p[r]; if (p[r] > hi[r]) hi[r] = p[r]; } }
    const UINT tris = (indices && indexCount ? indexCount : vertices) / 3; if (level < 2 || tris < 128) return 0;
    const float extent = std::max(hi[0] - lo[0], std::max(hi[1] - lo[1], hi[2] - lo[2])); if (!(extent > 0)) return 0;
    const UINT step = std::max<UINT>(1, tris / 2048); double sum = 0; UINT n = 0;
    for (UINT t = 0; t < tris; t += step, ++n) {
        float a[3] = { 1e30f, 1e30f, 1e30f }, b[3] = { -1e30f, -1e30f, -1e30f };
        for (int k = 0; k < 3; ++k) { const UINT v = indices && indexCount ? indices[(size_t)t * 3 + k] : t * 3 + k; if (v >= vertices) return 1; float p[3]; at(v, p); for (int r = 0; r < 3; ++r) { if (p[r] < a[r]) a[r] = p[r]; if (p[r] > b[r]) b[r] = p[r]; } }
        sum += std::max(b[0] - a[0], std::max(b[1] - a[1], b[2] - a[2]));
    }
    return n && sum / n > 0.35 * extent ? 2 : 0;
}

// Cut-outs: what an alpha-tested object's texture is. BSGeometry: shader property +0x138 (a BSLightingShaderProperty by its
// vtable), its material +0x58, the material's diffuse NiTexture +0x48, that texture's name entry +0x10 and renderer texture
// (BSGraphics::Texture) +0x38. NiAlphaProperty +0x130: threshold +0x2a.
static const char* const g_lightingPropertyVtable = (const char*)GetModuleHandleA(nullptr) + RVA(0x30859f8);
struct CutRead { const void* key; void* gtex; unsigned char ref; };
static bool ReadCutout(const char* geo, CutRead* o)
{
    __try {
        const char* prop = *(const char* const*)(geo + 0x138); if (!prop || *(const char* const*)prop != g_lightingPropertyVtable) return false;
        const char* mat = *(const char* const*)(prop + 0x58); if (!mat) return false;
        const char* tex = *(const char* const*)(mat + 0x48); if (!tex) return false;
        o->gtex = *(void* const*)(tex + 0x38); const void* name = *(const void* const*)(tex + 0x10); o->key = name ? name : tex;
        const char* alpha = *(const char* const*)(geo + 0x130); o->ref = alpha ? *(const unsigned char*)(alpha + 0x2a) : 0;
        return o->gtex != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The back-light power of a BSLightingShaderProperty's material (BSLightingShaderMaterialBase +0xb4; the deferred
// pre-pass writes it to the albedo target's alpha, and the sun's shader adds albedo x alpha x sat(-N.L):
// docs/port/rt_transmission.md section 1). 0 when there is none or it cannot be read. Read from the source, not yet
// checked in the game.
static float ReadBackLight(const char* geo)
{
    __try {
        const char* prop = *(const char* const*)(geo + 0x138); if (!prop || *(const char* const*)prop != g_lightingPropertyVtable) return 0;
        const char* mat = *(const char* const*)(prop + 0x58); if (!mat) return 0;
        const float v = *(const float*)(mat + 0xb4); return v > 0 && v < 1e6f ? v : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// Glass (F4RHI_RTGLASS, docs/port/rt_next.md 3.3): a blended static surface with the standard blend (NiAlphaProperty
// flags: source factor in bits 1-4 = 6 source alpha, destination in bits 5-8 = 7 one minus source alpha; additive
// surfaces are glow, not occluders). Tint and opacity from the material; the offsets are read from the source and not
// yet checked in the game: BSEffectShaderProperty (vtable exe+0x30857c8, set by its constructor 0x1427caac0) material
// +0x58: base colour RGBA +0x48, colour scale +0x84, shown as pow(colour x scale, 2.2); BSLightingShaderProperty:
// material alpha +0x80 and no colour (the light let through is 1 - alpha).
static const char* const g_effectPropertyVtable = (const char*)GetModuleHandleA(nullptr) + RVA(0x30857c8);
struct GlassRead { float tint[3]; float opacity; };
static bool ReadGlass(const char* geo, unsigned short alphaFlags, GlassRead* o)
{
    if (((alphaFlags >> 1) & 15) != 6 || ((alphaFlags >> 5) & 15) != 7) return false;
    __try {
        const char* prop = *(const char* const*)(geo + 0x138); if (!prop) return false;
        const char* mat = *(const char* const*)(prop + 0x58); if (!mat) return false;
        const char* vt = *(const char* const*)prop;
        if (vt == g_effectPropertyVtable) {
            const float* c = (const float*)(mat + 0x48); const float s = *(const float*)(mat + 0x84);
            for (int i = 0; i < 3; ++i) { const float v = c[i] * s; o->tint[i] = v > 0 ? (v < 1 ? powf(v, 2.2f) : 1.0f) : 0.0f; }
            o->opacity = c[3];
        } else if (vt == g_lightingPropertyVtable) { o->tint[0] = o->tint[1] = o->tint[2] = 0; o->opacity = *(const float*)(mat + 0x80); }
        else return false;
        if (!(o->opacity >= 0 && o->opacity <= 1)) o->opacity = 0.5f;   // not a number or out of range: the field is not what it was read as
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The Direct3D view inside a BSGraphics::Texture: the first of its leading pointers that is a Direct3D 11 object (its
// vtable lies in d3d11.dll) and answers to the shader-resource-view interface. Returns a reference.
extern "C" int N11_ObjectHold(void* p, int kind);   // hitch-s1b: rhi\native\n11.cpp
static bool EnvIs(const char* name, const char* value);
static bool SrvHoldPlain() { static const bool v = EnvIs("F4RHI_BUFFERHOLD", "0"); return v; }
static ID3D11ShaderResourceView* SrvAt(const char* at, const char* lo, const char* hi)
{
    __try {
        IUnknown* p = *(IUnknown* const*)at; if (!p || ((size_t)p & 7)) return nullptr;
        if (g.mode == 3 && !SrvHoldPlain()) return N11_ObjectHold(p, 1) ? static_cast<ID3D11ShaderResourceView*>(static_cast<void*>(p)) : nullptr;   // hitch-s1b: only a view that is alive and still held by the game (see SafeAddRef); the layer's view object is its ID3D11ShaderResourceView
        const char* vt = *(const char* const*)p; if (vt < lo || vt >= hi) return nullptr;
        ID3D11ShaderResourceView* v = nullptr;
        return SUCCEEDED(p->QueryInterface(__uuidof(ID3D11ShaderResourceView), (void**)&v)) ? v : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static ID3D11ShaderResourceView* FindSrv(void* gtex)
{
    static const char* lo = nullptr; static const char* hi = nullptr;
    if (!hi) { HMODULE own = nullptr; if (g.mode == 3) GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)&SrvAt, &own);   // native mode: the views are the layer's objects, in this DLL
               const char* m = own ? (const char*)own : (const char*)GetModuleHandleA("d3d11.dll"); if (!m) return nullptr;
               lo = m; hi = m + ((const IMAGE_NT_HEADERS*)(m + ((const IMAGE_DOS_HEADER*)m)->e_lfanew))->OptionalHeader.SizeOfImage; }
    for (int off = 0; off <= 0x28; off += 8)
        if (ID3D11ShaderResourceView* v = SrvAt((const char*)gtex + off, lo, hi)) { static std::atomic<int> said{ 0 }; if (said++ < 3) Log("cut-outs: the game's texture view is at +0x%x of its texture object", off); return v; }
    static std::atomic<int> said{ 0 }; if (said++ < 3) Log("cut-outs: no Direct3D view found in texture object %p", gtex);
    return nullptr;
}
// scene.lock held. 1 + the atlas tile for a texture, asked to be drawn at first sight; 0 when there is none to be had.
static UINT TileFor(const void* key, ID3D11ShaderResourceView* direct, void* gtex);
static bool CopyUv(const unsigned char* vdata, const unsigned short* idata, UINT vertices, UINT count, UINT stride, UINT uvOffset, UINT* out)
{
    __try { for (UINT i = 0; i < count; ++i) { unsigned short v = idata[i]; if (v >= vertices) return false; memcpy(out + i, vdata + (size_t)v * stride + uvOffset, 4); } return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// Vertex alpha in the alpha test. A lighting shader whose property has flag 37 (vertex colours) multiplies the texture's
// alpha by the vertices' before the test: the skirt of a rubble pile, the edge of a dirt patch fade out that way over
// texture that is itself solid. Without it such a skirt was a solid sheet to every ray although the game draws nothing
// there, and the ground under it, seen through it, got no sun and no indirect light: black patches near rubble
// (2026-12-25). Per triangle one word, a byte a corner; none when the switch is off, the mesh has no colours or all its
// corners are opaque. F4RHI_CUTOUT_VALPHA=0: as before. Vertex descriptor: bit 49 colours, their offset in bits 24-27 (x4),
// RGBA bytes.
static bool CornerAlphaOn() { static const bool on = !EnvIs("F4RHI_CUTOUT_VALPHA", "0"); return on; }
static bool AlphaByCorners(UINT64 flags) { return (flags >> 37 & 1) && !(flags >> 61 & 1); }   // not flag 3: the rubble piles do not have it (F4RHI_PICK, Cambridge: 000400a180400201). Tree materials (61) are left alone: they keep the sway of a leaf in the colours
// F4RHI_CUTOUT_CULL (default on): a triangle whose three corners all lie under the alpha test's threshold can never be
// seen (the texture's alpha is at most 1). It is folded to a point before the structure is built, so that no ray stops
// to test it; its number, and with it the numbers of the others, stays. The skirts of rubble piles are full of them.
static std::atomic<long> g_culledTris{ 0 }, g_alphaTris{ 0 };
static void CullClearTriangles(const std::vector<UINT>& alpha, UINT ref, std::vector<unsigned char>& positions, UINT stride, std::vector<unsigned short>& indices)
{
    static const bool on = !EnvIs("F4RHI_CUTOUT_CULL", "0"); if (!on) return; long n = 0;
    for (size_t t = 0; t < alpha.size(); ++t) {
        const UINT w = alpha[t]; if ((w & 255) >= ref || (w >> 8 & 255) >= ref || (w >> 16 & 255) >= ref) continue;
        if (!indices.empty()) { if (t * 3 + 2 >= indices.size()) break; indices[t * 3 + 1] = indices[t * 3 + 2] = indices[t * 3]; }
        else { if ((t * 3 + 3) * stride > positions.size()) break; unsigned char* p = positions.data() + t * 3 * stride; memcpy(p + stride, p, stride); memcpy(p + 2 * (size_t)stride, p, stride); }
        ++n;
    }
    g_culledTris += n; g_alphaTris += (long)alpha.size();
}
static UINT ColorOffset(UINT64 desc, UINT stride) { const UINT o = (UINT)((desc >> 24) & 0xf) * 4; return ((desc >> 49) & 1) && o && o + 4 <= stride ? o : 0; }
static bool CopyAlpha(const unsigned char* vdata, const unsigned short* idata, UINT vertices, UINT tris, UINT stride, UINT colorOffset, UINT* out)   // false: unreadable, or opaque everywhere
{
    __try { UINT least = 255; for (UINT t = 0; t < tris; ++t) { UINT w = 0; for (int k = 0; k < 3; ++k) { const unsigned short v = idata[(size_t)t * 3 + k]; if (v >= vertices) return false; const UINT a = vdata[(size_t)v * stride + colorOffset + 3]; if (a < least) least = a; w |= a << (8 * k); } out[t] = w; } return least < 255; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static std::atomic<long> g_alphaMeshes{ 0 };
static long g_uvLost = 0, g_attrLost = 0; static UINT64 g_uvNow = 0, g_uvPeak = 0, g_attrNow = 0, g_attrPeak = 0;   // frame thread: meshes built without their coordinates / attributes because the pool (or the upload buffer) was full, and what the pools hold, in uints

static thread_local struct { bool main; float radius; unsigned char type; UINT64 flags; const void* vtable; UINT tile; float alphaRef; bool glass; float tint[3]; UINT color, glow; float emissive[3]; float backLight; } t_touch = { true, 0, 0, 0, nullptr };   // set by SceneGeometry for the SceneTouch it leads to
// A registration, as the registering thread leaves it for the frame thread. Each thread appends to a buffer of its own
// (its lock is only ever contended for the moment the frame thread takes the buffer's contents, once a frame): the
// registering threads, main thread included, no longer wait for one another here. Before, every registration took
// scene.lock to write the instance table, and about a sixth of the main thread's samples were that wait.
struct Touch { const void* geometry; MeshKey key; float xf[16]; UINT hints; bool main; float radius; unsigned char type; UINT64 flags; const void* vtable; UINT tile; float alphaRef; bool glass; float tint[3]; UINT color, glow; float emissive[3]; float backLight; };
struct TouchBuffer { SRWLOCK lock = SRWLOCK_INIT; std::vector<Touch> items; };
static SRWLOCK g_touchListLock = SRWLOCK_INIT; static std::vector<TouchBuffer*> g_touchBuffers;   // one per thread that ever registered; never freed
static void SceneTouch(const void* geometry, const MeshKey& key, const float* xf, UINT hints)   // any thread; no lock of the scene's needed
{
    static thread_local TouchBuffer* mine = nullptr;
    if (!mine) { mine = new TouchBuffer; mine->items.reserve(4096); AcquireSRWLockExclusive(&g_touchListLock); g_touchBuffers.push_back(mine); ReleaseSRWLockExclusive(&g_touchListLock); }
    Touch t; t.geometry = geometry; t.key = key; memcpy(t.xf, xf, sizeof t.xf); t.hints = hints; t.main = t_touch.main; t.radius = t_touch.radius; t.type = t_touch.type; t.flags = t_touch.flags; t.vtable = t_touch.vtable; t.tile = t_touch.tile; t.alphaRef = t_touch.alphaRef; t.glass = t_touch.glass; memcpy(t.tint, t_touch.tint, sizeof t.tint); t.color = t_touch.color; t.glow = t_touch.glow; memcpy(t.emissive, t_touch.emissive, sizeof t.emissive); t.backLight = t_touch.backLight;
    AcquireSRWLockExclusive(&mine->lock); mine->items.push_back(t); ReleaseSRWLockExclusive(&mine->lock);
}
extern "C" { static void CullKeepApply(unsigned long long now); static bool CullStarted(); }   // cull\f4cull_glue.inl: objects the culling hides stay in the scene
// Frame thread, once a frame before the instance table is read: the registrations made since the last time go into it.
static void SceneApplyTouches(std::vector<const void*>* which = nullptr)   // which: gets the objects touched
{
    static std::vector<TouchBuffer*> buffers; static std::vector<Touch> taken;
    AcquireSRWLockShared(&g_touchListLock); buffers = g_touchBuffers; ReleaseSRWLockShared(&g_touchListLock);
    const UINT64 now = scene.frameNow;
    for (TouchBuffer* b : buffers) {
        taken.clear(); AcquireSRWLockExclusive(&b->lock); taken.swap(b->items); ReleaseSRWLockExclusive(&b->lock);
        if (which) for (const Touch& t : taken) which->push_back(t.geometry);
        for (const Touch& t : taken) {
            auto found = scene.instances.find(t.geometry);
            if (found != scene.instances.end()) { UINT64 gap = now - found->second.lastSeen; if (gap) ++scene.gapSeen[gap == 1 ? 0 : gap == 2 ? 1 : gap <= 4 ? 2 : gap <= 8 ? 3 : 4]; }
            SceneInstance& i = found != scene.instances.end() ? found->second : scene.instances[t.geometry];
            bool again = found != scene.instances.end() && i.lastSeen == now;   // several views register the same object in one frame: their hints add up
            i.key = t.key; memcpy(i.xf, t.xf, sizeof i.xf); i.lastSeen = now; i.hints = again ? (i.hints | t.hints) : t.hints; if (i.hints & (3u << 25)) i.depthHintAt = now + 1; i.id = (UINT)(((size_t)t.geometry >> 4) * 2654435761u);   // a stable number per object, for the view's shading
            if (t.main) i.mainSeen = now + 1; i.radius = t.radius; i.type = t.type; i.flags = t.flags; i.vtable = t.vtable; i.tile = t.tile; i.alphaRef = t.alphaRef; i.glass = t.glass; memcpy(i.tint, t.tint, sizeof i.tint); i.color = t.color; i.glow = t.glow; memcpy(i.emissive, t.emissive, sizeof i.emissive); i.backLight = t.backLight;
        }
        taken.clear(); AcquireSRWLockExclusive(&b->lock); if (b->items.empty() && b->items.capacity() < taken.capacity()) b->items.swap(taken); ReleaseSRWLockExclusive(&b->lock);   // the storage goes back, so the thread does not allocate again
    }
    CullKeepApply(now);
}

static UINT TileFor(const void* key, ID3D11ShaderResourceView* direct, void* gtex)
{
    auto it = scene.tiles.find(key); if (it != scene.tiles.end()) return it->second + 1;
    if (scene.tiles.size() >= kAtlasTiles) return 0;
    ID3D11ShaderResourceView* srv = direct; if (srv) srv->AddRef(); else srv = FindSrv(gtex);
    if (!srv) { ++scene.cutoutNoTexture; return 0; }
    UINT tile = (UINT)scene.tiles.size(); scene.tiles[key] = tile; scene.tileRequests.push_back({ tile, srv }); return tile + 1;
}

// ---- what a surface looks like to the indirect light (F4RHI_GI) ------------------------------------------------------
// Read from a BSGeometry with a BSLightingShaderProperty (offsets checked against the decompiled source and the
// executable's code bytes, docs/port/rt_next.md 4.2; none of it compared with the running game yet):
//   diffuse texture: property +0x58 material, +0x48 NiTexture (a landscape material's first layer is the same field),
//     its name entry +0x10 (the table's key) and renderer texture +0x38;
//   emit colour: property +0xb8 points at three floats (not the property's own memory after ReplaceEmitColor: copied
//     here, never kept), scale +0xc8; the shaders use pow(colour x scale, 2.2);
//   glow map: shader flag 38 and a BSLightingShaderMaterialGlowmap (vtable exe+0x3095fa8), its texture at +0xc0.
static const char* const g_glowMaterialVtable = (const char*)GetModuleHandleA(nullptr) + RVA(0x3095fa8);
struct SurfaceRead { const void* key; void* gtex; const void* glowKey; void* glowGtex; float emissive[3]; };
static bool ReadSurface(const char* geo, UINT64 flags, SurfaceRead* o)
{
    o->key = o->glowKey = nullptr; o->gtex = o->glowGtex = nullptr; o->emissive[0] = o->emissive[1] = o->emissive[2] = 0;
    __try {
        const char* prop = *(const char* const*)(geo + 0x138); if (!prop || *(const char* const*)prop != g_lightingPropertyVtable) return false;
        const float* ec = *(const float* const*)(prop + 0xb8); const float scale = *(const float*)(prop + 0xc8);
        if (ec && scale > 0 && scale < 1000) for (int i = 0; i < 3; ++i) { const float v = ec[i] * scale; o->emissive[i] = v > 0 && v < 1000 ? powf(v < 16 ? v : 16.0f, 2.2f) : 0; }
        const char* mat = *(const char* const*)(prop + 0x58); if (!mat) return true;
        if (const char* tex = *(const char* const*)(mat + 0x48)) { o->gtex = *(void* const*)(tex + 0x38); const void* name = *(const void* const*)(tex + 0x10); o->key = name ? name : tex; }
        if ((flags >> 38 & 1) && *(const char* const*)mat == g_glowMaterialVtable)
            if (const char* tex = *(const char* const*)(mat + 0xc0)) { o->glowGtex = *(void* const*)(tex + 0x38); const void* name = *(const void* const*)(tex + 0x10); o->glowKey = name ? name : tex; }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { o->key = o->glowKey = nullptr; o->emissive[0] = o->emissive[1] = o->emissive[2] = 0; return false; }
}
// 1 + the colour-table entry of a texture, asked to be drawn at first sight; 0 when there is none to be had. Any thread.
enum { kTableSize = 256, kTableEntries = kTableSize * kTableSize };
static UINT ColorFor(const void* key, void* gtex)
{
    if (!key || !gtex || !scene.tableOn.load(std::memory_order_relaxed)) return 0;
    AcquireSRWLockShared(&scene.colorLock); auto it = scene.colors.find(key); const UINT have = it != scene.colors.end() ? it->second + 1 : 0; ReleaseSRWLockShared(&scene.colorLock);
    if (have) return have == ~0u ? 0 : have;
    ID3D11ShaderResourceView* srv = FindSrv(gtex);   // (outside the lock: it asks the view for its interface)
    AcquireSRWLockExclusive(&scene.colorLock);
    UINT got = 0; it = scene.colors.find(key);
    if (it != scene.colors.end()) { got = it->second + 1; if (got == ~0u) got = 0; if (srv) srv->Release(); }
    else if (!srv) { scene.colors[key] = ~0u - 1; ++scene.colorNoTexture; }   // remembered as having none: not asked again every frame
    else if (scene.colors.size() >= kTableEntries) srv->Release();
    else { const UINT entry = (UINT)scene.colors.size(); scene.colors[key] = entry; scene.colorRequests.push_back({ entry, srv }); got = entry + 1; }
    ReleaseSRWLockExclusive(&scene.colorLock);
    return got;
}

// A geometry left out of the scene. With F4RHI_SKIPLOG=1, those within 400 units of the camera are named in the log, once each.
static float g_cameraPos[3] = {};   // the world camera's PosAdjust, from the last frame
static bool ReadName(const char* geo, char* out, size_t room)
{
    __try { const char* entry = *(const char* const*)(geo + 0x10); if (!entry) return false; const char* s = entry + 0x18; size_t i = 0;
            for (; i + 1 < room && s[i]; ++i) { if ((unsigned char)s[i] < 32 || (unsigned char)s[i] > 126) return false; out[i] = s[i]; } out[i] = 0; return i > 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void Skip(int reason, const void* geometry, const GeomRead& r)
{
    ++scene.skipped[reason];
    static const bool on = EnvIs("F4RHI_SKIPLOG", "1"); if (!on || scene.frame < 600) return;
    float d[3] = { r.xf[12] - g_cameraPos[0], r.xf[13] - g_cameraPos[1], r.xf[14] - g_cameraPos[2] };
    if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 400.f * 400.f) return;
    static std::mutex m; static std::unordered_map<const void*, int> said; std::lock_guard<std::mutex> hold(m);
    if (said.size() >= 300 || said.count(geometry)) return; said[geometry] = 1;
    char name[96] = "?"; ReadName(static_cast<const char*>(geometry), name, sizeof name);
    Log("ray view: left out near the camera (reason %d): '%s' type %d, flags %016llx, alpha %d flags %04x, skinned %d, %u vertices, %u triangles, desc %016llx, radius %.0f, at %.0f %.0f %.0f, cpu data %d/%d",
        reason, name, (int)r.type, r.flags, (int)r.alpha, (unsigned)r.alphaFlags, (int)r.skinned, r.vertices, r.triangles, r.desc, r.bound[3], d[0], d[1], d[2], r.vdata != nullptr, r.idata != nullptr);
}

// Meshes the game keeps no CPU copy of (clothing, armour and other skinned pieces, mostly): their vertex and index buffers
// are read back from the GPU once, on the frame thread, and kept here. A registering thread that finds no CPU data asks
// for the read-back and leaves the mesh out until it is there (a frame or two).
struct Readback { std::vector<unsigned char> vertices, indices; UINT64 lastUsed = 0; bool ready = false, failed = false; };
struct ReadbackRequest { MeshKey key; ComPtr<ID3D11Buffer> vb, ib; UINT vbOffset = 0, vbSize = 0, ibOffset = 0, ibSize = 0; };
static std::unordered_map<MeshKey, std::shared_ptr<Readback>, MeshKeyHash> g_readback;   // scene.lock
static std::vector<ReadbackRequest> g_readbackQueue;                                      // scene.lock
static std::atomic<long> g_readbackDone{ 0 }, g_readbackFailed{ 0 };
// hitch-s1b: THE DEVICE LOSSES OF THE FIRST F4RHI_SMOOTH RUNS (0x887a0006, seconds after the game destroyed geometry).
// The pointer comes out of the game's BSGraphics::Buffer, read by whichever thread registers the geometry: since
// F4RHI_CASTER_THREAD that can be the feed's thread while the game tears the object down. A plain AddRef on a buffer
// the game has just released (count 0, queued by the layer for deletion) "took" a reference to an object that was
// deleted a few frames later; the read-back then recorded a copy out of it, naming a Direct3D 12 resource already
// destroyed, in a list the GPU went on to run. The layer is asked instead (rhi\native\n11.cpp, N11_ObjectHold): a
// reference is given only to a buffer that is alive and still held by its owner, else none and the mesh is left out.
// Without the layer (Direct3D 11 itself underneath) the old call stays.
extern "C" int N11_ObjectHold(void* p, int kind);   // 0 a buffer, 1 a shader-resource view
static bool SafeAddRefPlain(IUnknown* p) { __try { p->AddRef(); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static std::atomic<long> g_holdRefused{ 0 };
static bool SafeAddRef(IUnknown* p)
{
    static const bool plain = EnvIs("F4RHI_BUFFERHOLD", "0");
    if (g.mode != 3 || plain) return SafeAddRefPlain(p);
    if (N11_ObjectHold(p, 0)) return true;
    ++g_holdRefused; return false;
}
// Gives `r` CPU data from the read-back cache when the game has none. False: not there yet (asked for now, if it can be).
static bool EnsureCpuData(GeomRead& r, std::shared_ptr<Readback>& keep, bool preferGpu = false)
{
    if (r.vdata && r.idata && !(preferGpu && r.vbGpu && r.ibGpu && r.shape)) return true;
    if (!r.vbGpu || !r.ibGpu || !r.shape) return false;
    MeshKey key = { r.shape, r.vbGpu, r.vertices, r.triangles * 3 };
    {   // the usual case, with the lock only shared: read back already (lastUsed is one word, written without more care)
        bool found = false, ok = false;
        scene.lock.lock_shared();
        { auto it = g_readback.find(key);
          if (it != g_readback.end()) { found = true; it->second->lastUsed = scene.frameNow;
              if (!it->second->ready) ok = it->second->failed && r.vdata && r.idata; else { keep = it->second; r.vdata = keep->vertices.data(); r.idata = keep->indices.data(); ok = true; } } }
        scene.lock.unlock_shared();
        if (found) return ok;
    }
    std::lock_guard<SceneLock> hold(scene.lock);
    auto it = g_readback.find(key);
    if (it != g_readback.end()) {
        it->second->lastUsed = scene.frameNow;
        if (!it->second->ready) return it->second->failed && r.vdata && r.idata;
        keep = it->second; r.vdata = keep->vertices.data(); r.idata = keep->indices.data(); return true;
    }
    if (g_readbackQueue.size() >= 256 || r.gpuPending) return r.vdata && r.idata;
    ReadbackRequest q; q.key = key; q.vbOffset = r.vbOffset; q.vbSize = r.vbSize; q.ibOffset = r.ibOffset; q.ibSize = r.ibSize;
    if (!SafeAddRef(r.vbGpu)) return false; q.vb.Attach(r.vbGpu);
    if (!SafeAddRef(r.ibGpu)) return false; q.ib.Attach(r.ibGpu);
    auto entry = std::make_shared<Readback>(); entry->lastUsed = scene.frameNow; g_readback[key] = entry;
    g_readbackQueue.push_back(std::move(q)); return false;
}
static bool ReadBuffer11(ID3D11Buffer* source, UINT offset, UINT size, std::vector<unsigned char>& out)   // frame thread; size 0: to the end of the buffer
{
    D3D11_BUFFER_DESC d; source->GetDesc(&d); if (offset >= d.ByteWidth) return false;
    if (!size || size > d.ByteWidth - offset) size = d.ByteWidth - offset;
    if (size > (64u << 20)) return false;
    D3D11_BUFFER_DESC s = {}; s.ByteWidth = size; s.Usage = D3D11_USAGE_STAGING; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> staging; if (FAILED(g.device11->CreateBuffer(&s, nullptr, &staging))) return false;
    D3D11_BOX box = { offset, 0, 0, offset + size, 1, 1 }; g.context11->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, &box); d.ByteWidth = size;
    D3D11_MAPPED_SUBRESOURCE m; if (FAILED(g.context11->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    out.assign((const unsigned char*)m.pData, (const unsigned char*)m.pData + d.ByteWidth); g.context11->Unmap(staging.Get(), 0); return true;
}
// The two halves of ReadBuffer11, so that several copies can be recorded before the first is mapped: mapping a staging
// buffer submits what was recorded and waits for the GPU, and one wait then serves them all.
static bool ReadBegin11(ID3D11Buffer* source, UINT offset, UINT size, ComPtr<ID3D11Buffer>& staging, UINT& bytes)
{
    D3D11_BUFFER_DESC d; source->GetDesc(&d); if (offset >= d.ByteWidth) return false;
    if (!size || size > d.ByteWidth - offset) size = d.ByteWidth - offset;
    if (size > (64u << 20)) return false;
    D3D11_BUFFER_DESC s = {}; s.ByteWidth = size; s.Usage = D3D11_USAGE_STAGING; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(g.device11->CreateBuffer(&s, nullptr, &staging))) return false;
    D3D11_BOX box = { offset, 0, 0, offset + size, 1, 1 }; g.context11->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, &box); bytes = size; return true;
}
static bool ReadEnd11(ID3D11Buffer* staging, UINT bytes, std::vector<unsigned char>& out)
{
    D3D11_MAPPED_SUBRESOURCE m; if (FAILED(g.context11->Map(staging, 0, D3D11_MAP_READ, 0, &m))) return false;
    out.assign((const unsigned char*)m.pData, (const unsigned char*)m.pData + bytes); g.context11->Unmap(staging, 0); return true;
}
namespace scenejobs { static bool ReadAsync(); static void ReadbackAsync(); static bool OneCopyAFrame(); }   // hitch: hitch\scene_jobs.inl
static void ReadbackService()   // frame thread: a few read-backs a frame (they wait for the GPU)
{
    if (scenejobs::ReadAsync()) { scenejobs::ReadbackAsync(); return; }   // hitch: F4RHI_READASYNC, no wait
    // F4RHI_READBATCH=1: the copies of all of this frame's read-backs are recorded first and mapped afterwards (one wait
    // for the GPU a frame instead of two a read-back). Off: one after the other, as before.
    static const bool batch = EnvIs("F4RHI_READBATCH", "1");
    struct Job { ReadbackRequest q; std::shared_ptr<Readback> entry; ComPtr<ID3D11Buffer> sv, si; UINT vBytes = 0, iBytes = 0; bool begun = false; }; Job jobs[12]; int count = 0;
    if (batch) for (; count < 12; ++count) {
        Job& j = jobs[count];
        { std::lock_guard<SceneLock> hold(scene.lock); if (g_readbackQueue.empty()) break; j.q = std::move(g_readbackQueue.back()); g_readbackQueue.pop_back();
          auto it = g_readback.find(j.q.key); if (it != g_readback.end()) j.entry = it->second; }
        if (j.entry) j.begun = ReadBegin11(j.q.vb.Get(), j.q.vbOffset, j.q.vbSize, j.sv, j.vBytes) && ReadBegin11(j.q.ib.Get(), j.q.ibOffset, j.q.ibSize, j.si, j.iBytes);
    }
    for (int n = 0; n < 12; ++n) {
        ReadbackRequest q; std::shared_ptr<Readback> entry; std::vector<unsigned char> v, i; bool ok = false;
        if (batch) {
            if (n >= count) return; Job& j = jobs[n]; if (!j.entry) continue; q = std::move(j.q); entry = j.entry;
            ok = j.begun && ReadEnd11(j.sv.Get(), j.vBytes, v) && ReadEnd11(j.si.Get(), j.iBytes, i) && i.size() >= (size_t)q.key.indices * 2;
        } else {
        { std::lock_guard<SceneLock> hold(scene.lock); if (g_readbackQueue.empty()) return; q = std::move(g_readbackQueue.back()); g_readbackQueue.pop_back();
          auto it = g_readback.find(q.key); if (it == g_readback.end()) continue; entry = it->second; }
        ok = ReadBuffer11(q.vb.Get(), q.vbOffset, q.vbSize, v) && ReadBuffer11(q.ib.Get(), q.ibOffset, q.ibSize, i) && i.size() >= (size_t)q.key.indices * 2;
        }
        std::lock_guard<SceneLock> hold(scene.lock);
        if (ok) { entry->vertices.swap(v); entry->indices.swap(i); entry->ready = true; ++g_readbackDone; } else { entry->failed = true; ++g_readbackFailed; }
        if (!ok) { static int said = 0; if (said++ < 12) { D3D11_BUFFER_DESC dv = {}, di = {}; q.vb->GetDesc(&dv); q.ib->GetDesc(&di);
            Log("ray view: read-back failed: vertex buffer %u bytes usage %d bind 0x%x cpu 0x%x (read %zu at %u+%u), index buffer %u bytes usage %d bind 0x%x (read %zu at %u+%u), wanted %u vertices, %u indices", dv.ByteWidth, (int)dv.Usage, dv.BindFlags, dv.CPUAccessFlags, v.size(), q.vbOffset, q.vbSize, di.ByteWidth, (int)di.Usage, di.BindFlags, i.size(), q.ibOffset, q.ibSize, q.key.vertices, q.key.indices); } }
    }
}

// Reads the rest pose: positions, skin weights (three halves; the fourth weight is what is left of 1), bone numbers, indices.
static float HalfToFloat(unsigned short h);
static double NowMs();
// positionsOnly: just the positions again (a dynamic shape's rest pose changes with its morphs). Returns 0, or 1 unreadable, 2 bad index.
static int ReadSkinSource(const GeomRead* r, UINT stride, bool full, UINT skinOffset, const unsigned char* positions, UINT positionStride, bool positionsOnly,
                          float* pos, float* weights, unsigned char* bones, unsigned short* indices)
{
    __try {
        for (UINT v = 0; v < r->vertices; ++v) {
            const unsigned char* at = positions + (size_t)v * positionStride;
            if (full) memcpy(pos + v * 3, at, 12); else { const unsigned short* h = (const unsigned short*)at; pos[v * 3] = HalfToFloat(h[0]); pos[v * 3 + 1] = HalfToFloat(h[1]); pos[v * 3 + 2] = HalfToFloat(h[2]); }
            if (positionsOnly) continue;
            const unsigned char* src = r->vdata + (size_t)v * stride;
            const unsigned short* w = (const unsigned short*)(src + skinOffset); float a = HalfToFloat(w[0]), b = HalfToFloat(w[1]), c = HalfToFloat(w[2]);
            weights[v * 4] = a; weights[v * 4 + 1] = b; weights[v * 4 + 2] = c; weights[v * 4 + 3] = 1 - (a + b + c);
            memcpy(bones + v * 4, src + skinOffset + 8, 4);
        }
        if (positionsOnly) return 0;
        const unsigned short* s = (const unsigned short*)r->idata; UINT n = r->triangles * 3;
        for (UINT i = 0; i < n; ++i) { unsigned short v = s[i]; if (v >= r->vertices) return 2; indices[i] = v; }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
}
// The bone matrices of a geometry's BSSkin::Instance: 12 floats a bone (3 rows of 4; row i dotted with (x, y, z, 1) is world
// coordinate i) = the bone's world transform after its skin-to-bone transform. Returns the bone count, or a negative number.
// BSSkin::Instance: world transform pointers +0x28, their count +0x38, bone data +0x40. BSSkin::BoneData: array +0x10 (0x50
// bytes a bone, the skin-to-bone NiTransform at +0x10 of each), count +0x20. The per-axis bone scale (+0x50) is not applied.
static std::atomic<long> g_skinScaledBones{ 0 }, g_palChecked{ 0 }, g_palDiffer{ 0 }; static float g_palWorst = 0, g_palSample[24] = {}, g_palShift[3] = {};   // statistics; the floats are written without a lock
static thread_local float t_palWorst = -1, t_palWorstT = -1; static thread_local int t_palAge = -1;
static int ReadPalette(const char* geo, float* M, UINT maxBones)
{
    __try {
        const char* skin = *(const char* const*)(geo + 0x140); if (!skin) return -4;
        UINT n = *(const UINT*)(skin + 0x38); if (!n || n > maxBones) return -2;
        const float* const* boneWorld = *(const float* const* const*)(skin + 0x28); const char* boneData = *(const char* const*)(skin + 0x40);
        if (!boneWorld || !boneData) return -4;
        const char* data = *(const char* const*)(boneData + 0x10); if (!data || *(const UINT*)(boneData + 0x20) < n) return -3;
        const float* scales = *(const float* const*)(skin + 0x50);   // NiPoint3A a bone, or null
        static const float threshold = *(const float*)((const char*)GetModuleHandleA(nullptr) + RVA(0x2c68f70));
        long scaled = 0;
        for (UINT b = 0; b < n; ++b) {
            const float* W = boneWorld[b]; float* m = M + (size_t)b * 12;
            if (!W) { memset(m, 0, 48); continue; }
            const float* B = (const float*)(data + (size_t)b * 0x50 + 0x10); float s = W[15];
            // per-axis bone scale (body shape sliders), as the game's WriteSkinBone applies it: on when its x is above the threshold
            float f[3] = { s, s, s };
            if (scales && scales[b * 4] > threshold) { f[0] = s * scales[b * 4]; f[1] = s * scales[b * 4 + 1]; f[2] = s * scales[b * 4 + 2]; ++scaled; }
            for (int i = 0; i < 3; ++i) {
                float L[3] = { W[0 * 4 + i] * f[0], W[1 * 4 + i] * f[1], W[2 * 4 + i] * f[2] };
                for (int j = 0; j < 3; ++j) m[i * 4 + j] = L[0] * B[j * 4] + L[1] * B[j * 4 + 1] + L[2] * B[j * 4 + 2];
                m[i * 4 + 3] = L[0] * B[12] + L[1] * B[13] + L[2] * B[14] + W[12 + i] * B[15];
            }
        }
        if (scaled) g_skinScaledBones += scaled;
        {   // check against the palette the game itself last wrote for the GPU (a frame old; the rotation part does not depend on the camera)
            const float* pal = *(const float* const*)(skin + 0xa0);
            if (pal && *(const UINT*)(skin + 0xb0) == n && *(const UINT*)(skin + 0xbc)) {
                float worst = 0; UINT at = 0;
                for (UINT b = 0; b < n; ++b) { if (!boneWorld[b]) continue; for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) { float d = fabsf(M[b * 12 + i * 4 + j] - pal[b * 12 + i * 4 + j]); if (d > worst) { worst = d; at = b; } } }
                { float wt = 0; for (UINT b = 0; b < n; ++b) { if (!boneWorld[b]) continue; for (int i = 0; i < 3; ++i) { float d = fabsf(M[b * 12 + i * 4 + 3] - pal[b * 12 + i * 4 + 3]); if (d > wt) wt = d; } } t_palWorstT = wt; } t_palWorst = worst; t_palAge = (int)(*(const UINT*)((const char*)GetModuleHandleA(nullptr) + RVA(0x6541f88)) - *(const UINT*)(skin + 0xbc)); ++g_palChecked; if (worst > 0.05f) { ++g_palDiffer; if (worst > g_palWorst) { g_palWorst = worst; memcpy(g_palSample, M + at * 12, 48); memcpy(g_palSample + 12, pal + at * 12, 48); } }
                // translation of bone 0: mine (world) less the game's
                for (UINT b = 0; b < n; ++b) if (boneWorld[b]) { g_palShift[0] = M[b * 12 + 3] - pal[b * 12 + 3]; g_palShift[1] = M[b * 12 + 7] - pal[b * 12 + 7]; g_palShift[2] = M[b * 12 + 11] - pal[b * 12 + 11]; break; }
            }
        }
        return (int)n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
// F4RHI_POSECHECK=1 (a diagnostic, off): the bone matrices each skinned mesh near the camera was posed with for the rays
// are kept, and at the end of the frame compared with those the game wrote for its own draw of that same frame. A
// difference means the rays met another pose than the one on the screen (dark blotches on a moving body).
struct PoseKept { std::vector<float> m; UINT frame; UINT64 when; };
static SRWLOCK g_poseLock = SRWLOCK_INIT; static std::unordered_map<const void*, PoseKept> g_poses;
static bool PoseCheckOn() { static const bool on = EnvIs("F4RHI_POSECHECK", "1"); return on; }
static UINT GameFrame() { return *(const UINT*)((const char*)GetModuleHandleA(nullptr) + RVA(0x6541f88)); }
static void PoseKeep(const void* geometry, const float* m, int bones)
{
    const float d[3] = { m[3] - g_cameraPos[0], m[7] - g_cameraPos[1], m[11] - g_cameraPos[2] }; if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 800.f * 800.f) return;
    AcquireSRWLockExclusive(&g_poseLock); PoseKept& p = g_poses[geometry]; p.m.assign(m, m + (size_t)bones * 12); p.frame = GameFrame(); p.when = scene.frameNow; ReleaseSRWLockExclusive(&g_poseLock);
}
// 0 compared (rot: largest difference of a rotation element; move: of a bone's place relative to the first bone), 1 the game drew no such palette this frame, 2 unreadable
static int PoseCompare(const char* geo, const PoseKept& p, float* rot, float* move, int* age)
{
    __try {
        const char* skin = *(const char* const*)(geo + 0x140); if (!skin) return 2; const UINT n = (UINT)(p.m.size() / 12);
        const float* pal = *(const float* const*)(skin + 0xa0); if (!pal || *(const UINT*)(skin + 0xb0) != n) return 2;
        *age = (int)(*(const UINT*)(skin + 0xbc) - p.frame); if (*age < 0) return 1;
        const float* m = p.m.data(); *rot = *move = 0; UINT first = 0; while (first < n && m[first * 12] == 0 && m[first * 12 + 1] == 0 && m[first * 12 + 2] == 0) ++first; if (first == n) return 2;
        for (UINT b = first; b < n; ++b) { const float* a = m + b * 12; const float* g_ = pal + b * 12; if (a[0] == 0 && a[1] == 0 && a[2] == 0) continue;
            for (int i = 0; i < 3; ++i) { for (int j = 0; j < 3; ++j) *rot = (std::max)(*rot, fabsf(a[i * 4 + j] - g_[i * 4 + j])); *move = (std::max)(*move, fabsf((a[i * 4 + 3] - m[first * 12 + i * 4 + 3]) - (g_[i * 4 + 3] - pal[first * 12 + i * 4 + 3]))); } }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 2; }
}
static void PoseCheckFrame()   // frame thread, once a frame after the world is drawn
{
    if (!PoseCheckOn()) return;
    static long compared = 0, off = 0, undrawn = 0, bad = 0, frames = 0, ages[4] = {}, stale = 0; static float worstRot = 0, worstMove = 0; static int said = 0;
    AcquireSRWLockExclusive(&g_poseLock);
    for (auto& e : g_poses) { float rot = 0, move = 0; int age = 0; const int how = PoseCompare(static_cast<const char*>(e.first), e.second, &rot, &move, &age);
        if (how == 1) ++undrawn; else if (how == 2) ++bad; else { ++compared; ++ages[age > 3 ? 3 : age]; if (e.second.when + 1 < scene.frameNow) ++stale; const bool differs = rot > 0.01f || move > 0.05f; if (differs) { ++off; worstRot = (std::max)(worstRot, rot); worstMove = (std::max)(worstMove, move); }
            if (differs && said < 60) { ++said; char name[96] = "?"; ReadName(static_cast<const char*>(e.first), name, sizeof name); Log("pose check: '%s' %p: the rays' pose differs from the drawn one, rotation %.3f, place %.2f units (%zu bones; drawn %d frames after it was taken)", name, e.first, rot, move, e.second.m.size() / 12, age); } } }
    g_poses.clear(); ReleaseSRWLockExclusive(&g_poseLock);
    if (++frames == 300) { Log("pose check: 300 frames: %ld poses near the camera compared with the drawn ones, %ld differ (worst rotation %.3f, place %.2f units); not drawn %ld, unreadable %ld; drawn in the same frame %ld, one later %ld, two %ld, more %ld; kept over a build %ld", compared, off, worstRot, worstMove, undrawn, bad, ages[0], ages[1], ages[2], ages[3], stale); compared = off = undrawn = bad = frames = stale = 0; memset(ages, 0, sizeof ages); worstRot = worstMove = 0; }
}
// Runs f on the geometry's entry of scene.skinned. The table is only read to find the entry (threads registering
// different geometries do not wait for one another); the entry's own lock guards its fields.
template <class F> static void WithSkinned(const void* geometry, F f)
{
    scene.skinLock.lock_shared();
    auto it = scene.skinned.find(geometry);
    if (it != scene.skinned.end()) { SkinnedEntry& e = it->second; AcquireSRWLockExclusive(&e.lock); f(e); ReleaseSRWLockExclusive(&e.lock); scene.skinLock.unlock_shared(); return; }
    scene.skinLock.unlock_shared();
    std::lock_guard<SceneLock> hold(scene.skinLock); f(scene.skinned[geometry]);
}
// F4RHI_POSEFRESH=0: as before 2026-12-25 22:30. "Once a frame" was counted by the scene's builds, and a build is in the
// MIDDLE of the game's frame: a mesh registered again after it (a later view of the same frame) was claimed for the NEXT
// build with this frame's pose, and next frame's own registration was then turned away. The rays met a body one frame
// behind the drawn one; the surface of a running character lay inside or behind it and got no light: black patches on
// the back, none when standing. Now a claim made in an earlier frame of the game does not count.
static std::atomic<long> g_poseAgain{ 0 }; static long g_skinBlinks = 0;   // (the frame thread: RayViewBuild)
static bool PoseFresh() { static const bool on = !EnvIs("F4RHI_POSEFRESH", "0"); return on; }
static void SceneSkinned(const void* geometry, GeomRead& r, UINT hints)
{
    if (r.type != 3 && r.type != 8 && r.type != 5 && r.type != 4) { Skip(SKIP_SKINNED, geometry, r); return; }
    if (r.type == 5 && r.lod0 && r.lod0 <= r.triangles) r.triangles = r.lod0;
    UINT stride = (UINT)(r.desc & 0xf) * 4, skinOffset = (UINT)((r.desc >> 28) & 0xf) * 4; bool full = (r.desc >> 54) & 1, dynamic = r.type == 4;
    // a dynamic shape (heads, faces: type 4) keeps its positions as halves in a CPU stream of its own, whose stride is the descriptor's second nibble
    const unsigned char* positions = dynamic ? r.dynamicData : r.vdata; UINT positionStride = dynamic ? (UINT)((r.desc >> 4) & 0xf) * 4 : stride;
    if (dynamic) full = false;
    if ((!dynamic && !((r.desc >> 44) & 1)) || !skinOffset || skinOffset + 12 > stride || !r.vertices || !r.triangles || r.triangles > 2000000) { Skip(SKIP_LAYOUT, geometry, r); return; }
    if (dynamic && (positionStride < 8 || (UINT64)positionStride * r.vertices > r.dynamicSize)) { Skip(SKIP_LAYOUT, geometry, r); return; }
    std::shared_ptr<Readback> keep;
    // The CPU copy of a skinned mesh can be the mesh as it was loaded, before the body-shape morphs that the GPU buffer has:
    // skinned meshes are read back from the GPU (F4RHI_SKINCPU=1: the CPU copy is used when there is one).
    static const bool skinCpu = EnvIs("F4RHI_SKINCPU", "1");
    if (!EnsureCpuData(r, keep, !skinCpu)) { Skip(SKIP_NO_DATA, geometry, r); return; }
    if (keep && keep->vertices.size() < (size_t)stride * r.vertices) { Skip(SKIP_LAYOUT, geometry, r); return; }
    if (!dynamic) positions = r.vdata;
    if (!positions) { Skip(SKIP_NO_DATA, geometry, r); return; }
    MeshKey key = { r.shape, r.vdata, r.vertices, r.triangles * 3 }; UINT64 now = scene.frameNow;
    std::shared_ptr<SkinSource> source; UINT64 lastHash = 0; bool hadPose = false;
    {   // one skinning a frame for each geometry, however many views register it
        bool claimedAlready = false;
        WithSkinned(geometry, [&](SkinnedEntry& e) {
            const UINT gameFrame = GameFrame();
            if (e.claimed == now) { if (!PoseFresh() || e.poseFrame == gameFrame) { e.hints |= hints; claimedAlready = true; return; } g_poseAgain.fetch_add(1, std::memory_order_relaxed); hints |= e.hints; }
            e.poseFrame = gameFrame;
            // the depth pre-pass hint stays for a few frames: with the sun's cascades accumulated only now and then (F4RHI_SUNCASCADES=15) the views that give it do not register every frame
            if (e.hints & (3u << 25)) e.depthHintAt = e.claimed + 1; e.claimed = now; e.hints = 0; source = e.source; lastHash = e.paletteHash; hadPose = !e.world.empty(); });
        if (claimedAlready) return;
    }
    double t0 = NowMs(); bool fresh = false;
    if (!source || !(source->key == key)) {
        source = std::make_shared<SkinSource>(); source->key = key; fresh = true;
        source->pos.resize((size_t)r.vertices * 3); source->weights.resize((size_t)r.vertices * 4); source->bones.resize((size_t)r.vertices * 4); source->indices.resize(key.indices);
        if (ReadSkinSource(&r, stride, full, skinOffset, positions, positionStride, false, source->pos.data(), source->weights.data(), source->bones.data(), source->indices.data())) { ++scene.skinFailed; return; }
    }
    // only this thread touches source->pos (one skinning a frame for each geometry), so the rest pose can be refreshed in place
    else if (dynamic && ReadSkinSource(&r, stride, full, skinOffset, positions, positionStride, true, source->pos.data(), nullptr, nullptr, nullptr)) { ++scene.skinFailed; return; }
    static thread_local std::vector<float> palette; if (palette.empty()) palette.resize(1024 * 12);
    int bones = ReadPalette(static_cast<const char*>(geometry), palette.data(), 1024);
    if (bones <= 0) { ++scene.skinFailed; return; }
    if (PoseCheckOn()) PoseKeep(geometry, palette.data(), bones);
    {   static const bool logOn = EnvIs("F4RHI_SKIPLOG", "1");
        if (logOn && scene.frame >= 600) {
            const float* m = palette.data(); float d[3] = { m[3] - g_cameraPos[0], m[7] - g_cameraPos[1], m[11] - g_cameraPos[2] };
            if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 400.f * 400.f) {
                static std::mutex lm; static std::unordered_map<const void*, int> said; std::lock_guard<std::mutex> hold(lm);
                if (said.size() < 300 && !said.count(geometry)) { said[geometry] = 1; char name[96] = "?"; ReadName(static_cast<const char*>(geometry), name, sizeof name);
                    Log("ray view: skinned near the camera: '%s' type %d, %u vertices, %u triangles, %d bones, read back %d, palette differs from the game's by %.3f, translation by %.2f (game's is %d frames old), flags %016llx, desc %016llx, bone 0 at %.0f %.0f %.0f",
                        name, (int)r.type, r.vertices, r.triangles, bones, keep != nullptr, t_palWorst, t_palWorstT, t_palAge, r.flags, r.desc, d[0], d[1], d[2]); }
            }
        }
    }
    // Bones that did not move since the last pose (scenery that only happens to be skinned, anything standing still): the
    // positions are in world space, so the last pose and its structure are still right.
    UINT64 hash = 1469598103934665603ull; { const UINT* w = (const UINT*)palette.data(); for (int i = 0; i < bones * 12; ++i) { hash ^= w[i]; hash *= 1099511628211ull; } }
    if (dynamic) { const UINT* w = (const UINT*)source->pos.data(); for (size_t i = 0, n = source->pos.size(); i < n; ++i) { hash ^= w[i]; hash *= 1099511628211ull; } ++scene.skinDynamic; }
    if (!fresh && hadPose && hash == lastHash) {
        ++scene.skinUnmoved; WithSkinned(geometry, [&](SkinnedEntry& e) { e.lastSeen = now; e.hints |= hints; }); return;
    }
    std::vector<float> world((size_t)r.vertices * 3);
    const float* P = source->pos.data(); const float* Wt = source->weights.data(); const unsigned char* Bn = source->bones.data();
    // The weights are halves and do not add up to exactly 1: blended in world coordinates (tens of thousands of units from the
    // origin) that error moves a vertex by many units. So the bones are blended relative to a point on the mesh (the first
    // bone), as the game does relative to the camera, and the point is added back afterwards.
    float ref[3] = { 0, 0, 0 };
    for (int b = 0; b < bones; ++b) { const float* m = palette.data() + (size_t)b * 12; if (m[3] != 0 || m[7] != 0 || m[11] != 0) { ref[0] = m[3]; ref[1] = m[7]; ref[2] = m[11]; break; } }
    for (int b = 0; b < bones; ++b) { float* m = palette.data() + (size_t)b * 12; m[3] -= ref[0]; m[7] -= ref[1]; m[11] -= ref[2]; }
    for (UINT v = 0; v < r.vertices; ++v) {
        float S[12] = {}; const float* p = P + v * 3;
        for (int k = 0; k < 4; ++k) { float w = Wt[v * 4 + k]; UINT b = Bn[v * 4 + k]; if (w <= 0 || b >= (UINT)bones) continue; const float* m = palette.data() + (size_t)b * 12; for (int i = 0; i < 12; ++i) S[i] += w * m[i]; }
        for (int i = 0; i < 3; ++i) world[v * 3 + i] = S[i * 4] * p[0] + S[i * 4 + 1] * p[1] + S[i * 4 + 2] * p[2] + S[i * 4 + 3] + ref[i];
    }
    if (GeoCheck()) {   // hitch-s1b: a pose worked out from bones that were being freed or written is not a pose (see MeshWhyNot)
        auto side = [](const float* p, size_t count, float limit) { float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
            for (size_t v = 0; v < count; ++v) for (int i = 0; i < 3; ++i) { const float x = p[v * 3 + i]; if (!(fabsf(x) < limit)) return -2.0f; if (x < lo[i]) lo[i] = x; if (x > hi[i]) hi[i] = x; }
            return std::max(hi[0] - lo[0], std::max(hi[1] - lo[1], hi[2] - lo[2])); };
        if (fresh || dynamic || source->extent == -1) source->extent = side(P, r.vertices, 1e6f);
        const float now_ = source->extent < 0 ? -2.0f : side(world.data(), r.vertices, 1e7f);
        if (now_ < 0 || now_ > source->extent * 16 + 2000) {
            const long n = ++g_geoRejected[2]; ++scene.skinFailed;
            if (n <= 12) { char name[64] = "?"; ReadName(static_cast<const char*>(geometry), name, sizeof name); Log("ray view: skinned pose refused (F4RHI_GEOCHECK): '%s' %p, %u vertices, %d bones: rest pose %.0f units across, this pose %.0f (-2: not a number or out of range)", name, geometry, r.vertices, bones, source->extent, now_); }
            return;   // (the last pose stays for the few frames a skinned mesh is kept unregistered, then it leaves the scene)
        }
    }
    scene.skinMicroseconds += (long long)((NowMs() - t0) * 1000); ++scene.skinnedMeshes; scene.skinnedVertices += r.vertices;
    WithSkinned(geometry, [&](SkinnedEntry& e) {
        if (fresh) { e.source = source; e.sourceChanged = true; }
        e.world.swap(world); ++e.version; e.paletteHash = hash; e.lastSeen = now; e.hints |= hints; e.id = (UINT)(((size_t)geometry >> 4) * 2654435761u); });
}

// Merge-instanced shapes (many copies of small meshes drawn as one shape, placed by a per-copy transform the vertex shader
// reads from a GPU buffer) keep no CPU copy of anything. The game shows them to F4RHI_MergeShape while it builds them, and
// the finest level is flattened here into plain triangles in the shape's own space; the shape's world transform then
// places it like any other mesh. The flattened copy is kept for as long as the DLL lives (to do: drop it with the shape).
static unsigned long long LifeSeq(); static void LifeFault();   // hitch-s1b: sun\casters.inl
struct MergedMesh { MeshKey key; std::shared_ptr<std::vector<unsigned char>> positions; std::shared_ptr<std::vector<UINT>> triUv; const void* vtable; UINT verts; unsigned long long lifeSeq = 0; std::shared_ptr<std::vector<UINT>> triAlpha; };   // hitch-s1b: lifeSeq   // triUv: texture coordinates per triangle corner, when the vertices carry them   // vtable, verts: of the shape when flattened; the game reuses freed addresses for other objects
static std::unordered_map<const void*, MergedMesh> g_merged;   // scene.lock
static std::atomic<const void*> g_mergeVtable{ nullptr };   // the vtable of the merge-instanced shapes flattened so far (one class)
static std::atomic<long> g_mergedShapes{ 0 }, g_mergedFailed{ 0 }, g_mergedStale{ 0 }; static std::atomic<long long> g_mergedTriangles{ 0 };
static float HalfToFloat(unsigned short h)   // defined here, declared above
{
    UINT s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023, bits;
    if (e == 0) { if (!m) bits = s << 31; else { e = 1; while (!(m & 1024)) { m <<= 1; --e; } m &= 1023; bits = (s << 31) | ((e + 112) << 23) | (m << 13); } }
    else if (e == 31) bits = (s << 31) | 0x7f800000 | (m << 13);
    else bits = (s << 31) | ((e + 112) << 23) | (m << 13);
    float f; memcpy(&f, &bits, 4); return f;
}
// Returns the triangles written (9 floats each) or a negative number: -1 unreadable, -2 a copy number out of range, -3 an index out of range.
static int BakeMerged(const unsigned char* v, UINT stride, bool full, UINT verts, const unsigned short* idx, UINT lod0Tris, const unsigned short* ids, UINT align,
                      const unsigned char* shapes, UINT shapeCount, float* out, UINT* uvOut, UINT uvOffset, UINT* alphaOut, UINT colorOffset)
{
    __try {
        int n = 0;
        for (UINT t = 0; t < lod0Tris; ++t) {
            const unsigned short* i3 = idx + (size_t)t * 3;
            if (i3[0] == i3[1] || i3[1] == i3[2] || i3[0] == i3[2]) continue;   // padding
            UINT id = ids[t / align]; if (id >= shapeCount) return -2;
            const float* x = (const float*)(shapes + (size_t)id * 0x50); float s = x[15];
            for (int k = 0; k < 3; ++k) {
                if (i3[k] >= verts) return -3;
                const unsigned char* src = v + (size_t)i3[k] * stride; float p[3];
                if (full) memcpy(p, src, 12); else { const unsigned short* h = (const unsigned short*)src; p[0] = HalfToFloat(h[0]); p[1] = HalfToFloat(h[1]); p[2] = HalfToFloat(h[2]); }
                for (int r = 0; r < 3; ++r) out[(size_t)n * 9 + k * 3 + r] = (x[0 * 4 + r] * p[0] + x[1 * 4 + r] * p[1] + x[2 * 4 + r] * p[2]) * s + x[12 + r];
                if (uvOut) memcpy(uvOut + (size_t)n * 3 + k, src + uvOffset, 4);
                if (alphaOut) alphaOut[n] = (k ? alphaOut[n] : 0) | (UINT)src[colorOffset + 3] << (8 * k);
            }
            ++n;
        }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
// Is the object at `shape` still the one that was flattened? (Reads game memory that may have been freed.)
static bool ShapeStill(const void* shape, const void* vtable, UINT verts)
{
    __try { return *(const void* const*)shape == vtable && *(const unsigned short*)((const char*)shape + 0x164) == verts; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static double NowMs() { static LARGE_INTEGER f = {}; if (!f.QuadPart) QueryPerformanceFrequency(&f); LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart * 1000.0 / f.QuadPart; }
extern "C++" { namespace cutobj { static void Gone(const void* geometry); } }   // classic/cutobj.inl: hears of every shape that is destroyed
static double g_buildMs = 0, g_maskMs = 0, g_sectionMs[5] = {}; static long g_buildCount = 0, g_maskCount = 0;   // frame thread: time spent recording the scene build, and in the whole shadow pass
// hitch: what hitch\scene_jobs.inl (included before RayViewBuild) gives the code above it
namespace scenejobs {
static thread_local const void* t_mergeVtable = nullptr;   // set by the worker around its call of F4RHI_MergeShape: the shape's vtable as the hook saw it
static thread_local bool t_mergeInline = false;
static bool FlattenAsync(void* shape, const void* vertices, unsigned vertexSize, unsigned long long desc, unsigned totalVerts, const void* indices, unsigned totalIndices, const void* shapeIds, unsigned alignment, const void* shapeDatas, unsigned shapeCount, unsigned lod0Tris);
static bool FlattenWaiting(const void* shape); static bool TakingIn(); static bool ParallelFor(int chunks, void (*fn)(int, void*), void* arg); static int Workers(); static void PoolRest(); static bool FeedBreath(); static void RegFed(const void* geometry); static void RegFedKeep(bool notes); static bool LateOn(); static bool FeedStopped(); static bool FeedOnOwnThread(); static inline void FeedFirstRegistration(); static inline void EarlyAsk();
static bool RegLater(const void* accumulator, const void* geometry, const void* mainAccumulator, UINT renderMode, int mergeInstanced, UINT hints);
}
extern "C" __declspec(dllexport) void __cdecl F4RHI_MergeShape(void* shape, const void* vertices, unsigned vertexSize, unsigned long long desc, unsigned totalVerts,
    const void* indices, unsigned totalIndices, const void* shapeIds, unsigned alignment, const void* shapeDatas, unsigned shapeCount, unsigned lod0Tris)
{
    if (scenejobs::FlattenAsync(shape, vertices, vertexSize, desc, totalVerts, indices, totalIndices, shapeIds, alignment, shapeDatas, shapeCount, lod0Tris)) return;   // hitch: F4RHI_SCENEPREP, the worker flattens a copy
    hitch::Scope hsFlat(hitch::kRtFlatten, 1, lod0Tris);   // hitch
    static std::atomic<UINT> generation{ 0 };
    bool full = (desc >> 54) & 1;
    int n = -4;
    auto positions = std::make_shared<std::vector<unsigned char>>(); std::shared_ptr<std::vector<UINT>> uvs, alphas;
    if (shape && vertices && indices && shapeIds && shapeDatas && alignment && lod0Tris && lod0Tris <= 4000000 && (UINT64)lod0Tris * 3 <= totalIndices && vertexSize >= (full ? 12u : 8u)) {
        positions->resize((size_t)lod0Tris * 36);
        UINT uvOffset = (UINT)((desc >> 8) & 0xf) * 4;
        if (((desc >> 45) & 1) && uvOffset + 4 <= vertexSize) { uvs = std::make_shared<std::vector<UINT>>(); uvs->resize((size_t)lod0Tris * 3); }
        const UINT colorOffset = CornerAlphaOn() && uvs ? ColorOffset(desc, vertexSize) : 0; if (colorOffset) { alphas = std::make_shared<std::vector<UINT>>(); alphas->resize(lod0Tris); }
        n = BakeMerged((const unsigned char*)vertices, vertexSize, full, totalVerts, (const unsigned short*)indices, lod0Tris, (const unsigned short*)shapeIds, alignment,
                       (const unsigned char*)shapeDatas, shapeCount, (float*)positions->data(), uvs ? uvs->data() : nullptr, uvOffset, alphas ? alphas->data() : nullptr, colorOffset);
    }
    long count = ++g_mergedShapes;
    if (count <= 6 || n <= 0) { static std::atomic<int> said{ 0 }; if (said++ < 24) Log("merge shape %p: %u copies, %u vertices of %u bytes (%s), finest level %u triangles in blocks of %u -> %d", shape, shapeCount, totalVerts, vertexSize, full ? "floats" : "halves", lod0Tris, alignment, n); }
    std::lock_guard<SceneLock> hold(scene.lock);
    if (n <= 0) { ++g_mergedFailed; g_merged.erase(shape); return; }
    positions->resize((size_t)n * 36); g_mergedTriangles += n; if (uvs) uvs->resize((size_t)n * 3);
    if (alphas) { alphas->resize((size_t)n); bool any = false; for (UINT a : *alphas) if (a != 0xffffffu) { any = true; break; } if (!any) alphas.reset(); }
    MergedMesh m; m.key = { shape, (const void*)(size_t)(++generation), (UINT)n * 3, 0 }; m.positions = positions; m.triUv = uvs; m.triAlpha = alphas; m.vtable = scenejobs::t_mergeVtable ? scenejobs::t_mergeVtable : *(const void* const*)shape /* hitch: on the worker the object may be gone */; m.verts = totalVerts & 0xffff; g_mergeVtable = m.vtable;
    m.lifeSeq = LifeSeq();   // hitch-s1b
    g_merged[shape] = m;
}

// F4RHI_LODCENSUS=1 (sun\lodcensus.inl): what the views register and the scene refuses as distant LOD, between two
// censuses. [0] the main view, [1] the shadow views; [..][0] terrain (shader flag 33), [..][1] objects (34).
static bool LodCensusOn() { static const bool on = EnvIs("F4RHI_LODCENSUS", "1"); return on; }
static std::atomic<long long> g_lodSeen[2][2], g_lodSeenTris[2][2], g_lodSeenCast[2];
// F4RHI_LODCASTERS=1 (sun\lodcasters.inl): the object-LOD stand-in shapes the game draws enter the scene as casters that
// only sun shadow rays meet (instance mask rtp::MASK_LOD); =2: the terrain LOD shapes too. 0 / unset: nothing.
static int LodCastersMode() { static const int v = [] { char e[8]; if (!GetEnvironmentVariableA("F4RHI_LODCASTERS", e, sizeof e)) return 0; return e[0] == '2' ? 2 : e[0] == '1' ? 1 : 0; }(); return v; }
// F4RHI_LODCASTERS_TREES (only with F4RHI_LODCASTERS): the alpha-tested LOD shapes (each object-LOD block has one beside its
// opaque one: tree and fence cards cut out by the LOD atlas' alpha). Unset: as before, taken as solid sheets. 1: cut out
// by a copy of the LOD atlas (g_lodAlpha, material texture 2 of the rhi\rt passes), and left out where that cannot be
// done; 0: left out. sun\lodcasters.inl.
static int LodTreesMode() { static const int v = [] { char e[8]; if (!GetEnvironmentVariableA("F4RHI_LODCASTERS_TREES", e, sizeof e)) return -1; return e[0] == '1' ? 1 : 0; }(); return v; }
struct LodAlpha {   // the frame thread's, but for `ready`
    ComPtr<ID3D11Texture2D> t11; ComPtr<ID3D12Resource> t12; ComPtr<ID3D11RenderTargetView> rtv; ComPtr<ID3D11PixelShader> ps;
    const void* key = nullptr; const void* wantKey = nullptr; ID3D11ShaderResourceView* want = nullptr; std::atomic<bool> ready{ false }; bool failed = false, bind = false;
    UINT size = 2048, draws = 0; UINT64 switchedAt = 0;
};
static LodAlpha g_lodAlpha; static std::atomic<long long> g_lodCutSkipped{ 0 };   // instance records left out because the cut-out could not be honoured (counted every frame)
static std::unordered_set<const void*> g_lodGeoms;   // the geometries of the LOD instances; written by the frame thread before the instance walk, read by it (and its helpers) during the walk
static SRWLOCK g_lodFoundLock = SRWLOCK_INIT; static std::vector<const void*> g_lodFound;   // LOD shapes the caster feed has just refused (CasterExamine, whichever thread runs it), for LodCasters to take up

// ---- water for the reflection pass (F4RHI_RTREFLECT_WATER with F4RHI_RTREFLECT=lite; rt\rt_reflect_game.inl) --------------
// The game draws water in its forward pass, after the lighting, and it never enters the ray-tracing scene (it writes no
// depth). A water geometry is known by its pass: accumulation hint 13 is registered into batch group 10 and nothing else
// is (BSShaderAccumulator::RegisterObject_Standard), and group 10 is BSWaterShader's. Each one's triangles are kept here
// in model space with the transform it was last registered with; the reflection pass asks every frame for the ones
// registered for that frame (WaterGather). A flat sheet whose triangles fill its own rectangle (a cell's water is a
// grid) is kept as the two triangles of that rectangle. The scene itself is not changed: the geometry goes on through
// SceneGeometry as it always did. Nothing here runs unless the switch is on.
static bool WaterWanted() { static const bool v = EnvIs("F4RHI_RTREFLECT", "lite") && EnvIs("F4RHI_RTREFLECT_WATER", "1"); return v; }
struct WaterMesh { std::vector<float> tris; float xf[16] = {}; UINT64 seenAt = 0; const void* shape = nullptr; UINT vertices = 0, triangles = 0; };
static std::mutex g_waterLock; static std::unordered_map<const void*, WaterMesh> g_water;   // by geometry
static std::atomic<long> g_waterSeen{ 0 }, g_waterRefused{ 0 };
static void WaterSeen(const void* geometry, GeomRead r)
{
    ++g_waterSeen;
    {
        std::lock_guard<std::mutex> hold(g_waterLock);
        auto it = g_water.find(geometry);
        if (it != g_water.end() && it->second.shape == r.shape && it->second.vertices == r.vertices && it->second.triangles == r.triangles) { memcpy(it->second.xf, r.xf, sizeof r.xf); it->second.seenAt = g_presentIndex; return; }
    }
    static std::atomic<int> said{ 0 };
    auto refuse = [&](const char* why) { ++g_waterRefused; if (said++ < 16) { char name[64] = "?"; ReadName(static_cast<const char*>(geometry), name, sizeof name);
        Log("rt reflections: water '%s' left out (%s): type %d, skinned %d, %u vertices, %u triangles, desc %016llx", name, why, (int)r.type, (int)r.skinned, r.vertices, r.triangles, r.desc); } };
    if (r.skinned || (r.type != 3 && r.type != 8 && r.type != 5)) { refuse("not a plain triangle shape"); return; }
    const UINT stride = (UINT)(r.desc & 0xf) * 4; const bool full = (r.desc >> 54) & 1; const UINT take = full ? 12 : 8;
    if (!((r.desc >> 44) & 1) || stride < take || !r.vertices || !r.triangles || r.triangles > 20000) { refuse("its vertex layout"); return; }
    std::shared_ptr<Readback> keep;
    if (!EnsureCpuData(r, keep)) return;   // (asked for from the GPU's copy: there in a frame or two)
    if (keep && keep->vertices.size() < (size_t)stride * r.vertices) { refuse("its read-back is short"); return; }
    std::vector<unsigned char> pos((size_t)take * r.vertices); std::vector<unsigned short> idx((size_t)r.triangles * 3);
    if (CopyMesh(&r, stride, take, pos.data(), idx.data())) { refuse("unreadable"); return; }
    std::vector<float> v((size_t)r.vertices * 3); float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (UINT i = 0; i < r.vertices; ++i) for (int k = 0; k < 3; ++k) {
        float x; if (full) memcpy(&x, pos.data() + (size_t)i * 12 + k * 4, 4); else { unsigned short hf; memcpy(&hf, pos.data() + (size_t)i * 8 + k * 2, 2); x = HalfToFloat(hf); }
        if (!(fabsf(x) < 1e6f)) { refuse("a position is not a number"); return; }
        v[(size_t)i * 3 + k] = x; lo[k] = (std::min)(lo[k], x); hi[k] = (std::max)(hi[k], x);
    }
    WaterMesh m; memcpy(m.xf, r.xf, sizeof r.xf); m.seenAt = g_presentIndex; m.shape = r.shape; m.vertices = r.vertices; m.triangles = r.triangles;
    double area = 0;   // of the triangles, seen from above
    for (size_t t = 0; t + 2 < idx.size(); t += 3) { const float* a = &v[(size_t)idx[t] * 3]; const float* b = &v[(size_t)idx[t + 1] * 3]; const float* c = &v[(size_t)idx[t + 2] * 3];
        area += 0.5 * fabs((double)(b[0] - a[0]) * (c[1] - a[1]) - (double)(b[1] - a[1]) * (c[0] - a[0])); }
    const double rect = (double)(hi[0] - lo[0]) * (hi[1] - lo[1]);
    const bool sheet = hi[2] - lo[2] <= 0.5f && rect > 1 && fabs(area - rect) < 0.02 * rect;
    if (sheet) { const float z = 0.5f * (lo[2] + hi[2]); const float q[18] = { lo[0], lo[1], z, hi[0], lo[1], z, hi[0], hi[1], z, lo[0], lo[1], z, hi[0], hi[1], z, lo[0], hi[1], z }; m.tris.assign(q, q + 18); }
    else if (r.triangles <= 256) { m.tris.reserve(idx.size() * 3); for (unsigned short i : idx) m.tris.insert(m.tris.end(), &v[(size_t)i * 3], &v[(size_t)i * 3] + 3); }
    else { refuse("more triangles than the pass takes, and not a flat sheet that fills its rectangle"); }   // (kept, empty: not read again every frame)
    static std::atomic<int> told{ 0 };
    if (told++ < 16) { char name[64] = "?"; ReadName(static_cast<const char*>(geometry), name, sizeof name);
        Log("rt reflections: water '%s': %u triangles kept as %zu (%s), model box %.0f %.0f %.1f .. %.0f %.0f %.1f, at %.0f %.0f %.1f, scale %.2f", name, r.triangles, m.tris.size() / 9, sheet ? "a flat sheet: its rectangle" : "as they are",
            lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], r.xf[12], r.xf[13], r.xf[14], r.xf[15]); }
    std::lock_guard<std::mutex> hold(g_waterLock);
    g_water[geometry] = std::move(m);
}
// The water registered for this frame, in scene space (world minus posAdjust, as the top-level structure's instances),
// nine floats a triangle, nearest first when there are more than `most`; triangles wholly further than maxDist are left out.
static void WaterGather(const float* posAdjust, const float* camera, float maxDist, UINT most, std::vector<float>& out)
{
    out.clear(); std::vector<std::pair<float, size_t>> order;
    std::lock_guard<std::mutex> hold(g_waterLock);
    for (auto it = g_water.begin(); it != g_water.end();) {
        const WaterMesh& m = it->second; const UINT64 age = g_presentIndex - m.seenAt;
        if (age > 600) { it = g_water.erase(it); continue; }
        if (age <= 1 && XfSane(m.xf)) {
            const float* xf = m.xf; const float s = xf[15];
            for (size_t t = 0; t + 8 < m.tris.size(); t += 9) {
                float w[9], lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
                for (int k = 0; k < 3; ++k) { const float* p = &m.tris[t + k * 3];
                    for (int r = 0; r < 3; ++r) { float x = 0; for (int c = 0; c < 3; ++c) x += (scene.transposeRotation ? xf[c * 4 + r] : xf[r * 4 + c]) * s * p[c];
                        x += xf[12 + r] - (scene.usePosAdjust ? posAdjust[r] : 0); w[k * 3 + r] = x; lo[r] = (std::min)(lo[r], x); hi[r] = (std::max)(hi[r], x); } }
                float d2 = 0; for (int r = 0; r < 3; ++r) { const float d = (std::max)((std::max)(lo[r] - camera[r], camera[r] - hi[r]), 0.0f); d2 += d * d; }   // from the camera to the triangle's box
                if (d2 > maxDist * maxDist) continue;
                order.push_back({ d2, out.size() }); out.insert(out.end(), w, w + 9);
            }
        }
        ++it;
    }
    if (order.size() > most) {
        std::sort(order.begin(), order.end()); std::vector<float> nearest; nearest.reserve((size_t)most * 9);
        for (size_t i = 0; i < most; ++i) nearest.insert(nearest.end(), out.begin() + order[i].second, out.begin() + order[i].second + 9);
        out.swap(nearest);
    }
}

static void SceneGeometry(const void* accumulator, const void* geometry, const void* mainAccumulator, UINT renderMode, int mergeInstanced, UINT hints)
{
    ++scene.seen;
    {
        int i = 0, n = scene.accumulatorCount;   // a statistic: counted without the lock (this runs for every draw, on several threads); the lock only to add an entry
        for (; i < n; ++i) if (scene.accumulators[i].p == accumulator && scene.accumulators[i].mode == renderMode) { ++scene.accumulators[i].count; break; }
        if (i == n && n < 16) { std::lock_guard<SceneLock> hold(scene.lock); int k = scene.accumulatorCount; if (k < 16) { scene.accumulators[k] = { accumulator, renderMode, 1 }; scene.accumulatorCount = k + 1; } }
    }
    // taken: the main world view, and the shadow-map views (render modes 13, 15, 16, 17), whose casters the main view may not see
    bool shadowView = renderMode == 13 || renderMode == 15 || renderMode == 16 || renderMode == 17;
    if (accumulator != mainAccumulator && !shadowView) { ++scene.skipped[SKIP_OTHER_ACCUMULATOR]; return; }
    if (renderMode < 40) ++scene.modeSeen[renderMode];
    if (shadowView && !(scene.modeMask >> (renderMode - 13) & 1)) return;
    if (shadowView) ++scene.shadowSeen; else for (int b = 0; b < 32; ++b) if (hints >> b & 1) ++scene.hintSeen[b];
    GeomRead r;
    if (!ReadGeometry(static_cast<const char*>(geometry), &r)) { ++scene.skipped[SKIP_FAULT]; return; }
    if (!shadowView && (hints & (1u << 13)) && WaterWanted()) WaterSeen(geometry, r);   // water, for the reflection pass (above); what follows is as without it
    // Distant-LOD meshes (shader flags 33 LOD landscape, 34 LOD objects) stand in for cells that are not loaded, and their
    // shapes also cover the loaded area, where the real geometry is: the main view hides that part, the shadow views do not.
    if (r.flags & (3ull << 33)) {
        if (LodCensusOn()) { const int v = shadowView ? 1 : 0, k = (r.flags >> 33 & 1) ? 0 : 1; g_lodSeen[v][k].fetch_add(1, std::memory_order_relaxed); g_lodSeenTris[v][k].fetch_add(r.triangles < 4000000 ? r.triangles : 0, std::memory_order_relaxed); if (r.flags >> 9 & 1) g_lodSeenCast[v].fetch_add(1, std::memory_order_relaxed); }   // counted only: refused as before
        ++scene.skipped[SKIP_LOD]; return; }
    t_touch.vtable = r.vtable; t_touch.main = !shadowView; t_touch.radius = r.bound[3]; t_touch.type = r.type; t_touch.flags = r.flags; t_touch.tile = 0; t_touch.alphaRef = 0; t_touch.glass = false;
    t_touch.color = t_touch.glow = 0; t_touch.emissive[0] = t_touch.emissive[1] = t_touch.emissive[2] = 0;
    t_touch.backLight = RtTransmit() ? ReadBackLight(static_cast<const char*>(geometry)) : 0;
    if (RtNextFlags() & (2 | 16)) {   // indirect light and reflections (16): the surface's mean colour (its diffuse texture's entry in the colour table) and what it gives off
        SurfaceRead sr;
        if (ReadSurface(static_cast<const char*>(geometry), r.flags, &sr)) { t_touch.color = ColorFor(sr.key, sr.gtex); t_touch.glow = ColorFor(sr.glowKey, sr.glowGtex); memcpy(t_touch.emissive, sr.emissive, sizeof sr.emissive); }
    } else if (GlowWanted()) {   // the light classes ask which shapes glow (rt_lightclass.h); nothing else reads it without the indirect light
        SurfaceRead sr;
        if (ReadSurface(static_cast<const char*>(geometry), r.flags, &sr)) memcpy(t_touch.emissive, sr.emissive, sizeof sr.emissive);
    }
    {   // The usual case, with the lock only shared: a flattened shape already in the scene (its tile, if it is a cut-out, already asked for), or no flattened shape at all.
        bool done = false, absent = false; MeshKey mk = {}; UINT tile = 0; float alphaRef = 0;
        scene.lock.lock_shared();
        {
            auto m = g_merged.find(geometry);
            if (m == g_merged.end()) absent = true;
            else if (mergeInstanced != 0 && m->second.vtable == r.vtable && m->second.verts == r.vertices && scene.known.find(m->second.key) != scene.known.end()) {
                CutRead cr = {}; const bool cut = scene.cutouts && m->second.triUv && r.alpha && (r.alphaFlags & 0x200) && ReadCutout(static_cast<const char*>(geometry), &cr);
                done = true;
                if (cut) { auto t = scene.tiles.find(cr.key); if (t == scene.tiles.end()) done = false; else { tile = t->second + 1; alphaRef = (cr.ref ? cr.ref : 128) / 255.0f; ++scene.cutoutSeen; } }
                if (done) mk = m->second.key;
            }
        }
        scene.lock.unlock_shared();
        if (done) { t_touch.alphaRef = alphaRef; t_touch.tile = tile; SceneTouch(geometry, mk, r.xf, hints); return; }
        if (absent) { if (mergeInstanced > 0 || scenejobs::FlattenWaiting(geometry) /* hitch */) { ++scene.skipped[SKIP_MERGE_INSTANCED]; return; } goto plain; }
    }
    {   // a merge-instanced shape is known by having been flattened (the shadow-map hook does not say what kind it passes)
        std::unique_lock<SceneLock> hold(scene.lock);
        auto m = g_merged.find(geometry);
        if (m != g_merged.end() && (mergeInstanced == 0 || m->second.vtable != r.vtable || m->second.verts != r.vertices)) { g_merged.erase(m); m = g_merged.end(); ++g_mergedStale; }   // another object now lives at that address
        if (m == g_merged.end()) { if (mergeInstanced > 0) { ++scene.skipped[SKIP_MERGE_INSTANCED]; return; } hold.unlock(); goto plain; }
        CutRead cr = {}; bool cut = scene.cutouts && m->second.triUv && r.alpha && (r.alphaFlags & 0x200) && ReadCutout(static_cast<const char*>(geometry), &cr);
        if (cut) { ++scene.cutoutSeen; t_touch.alphaRef = (cr.ref ? cr.ref : 128) / 255.0f; t_touch.tile = TileFor(cr.key, nullptr, cr.gtex); }
        if (scene.known.find(m->second.key) == scene.known.end()) {   // first sight, or its structure was dropped after long disuse
            scene.known[m->second.key] = 1;
            MeshCpu c; c.key = m->second.key; c.format = DXGI_FORMAT_R32G32B32_FLOAT; c.stride = 12; c.positions = *m->second.positions; if (cut) c.triUv = *m->second.triUv; if (cut && m->second.triAlpha && AlphaByCorners(r.flags)) { c.triAlpha = *m->second.triAlpha; ++g_alphaMeshes; CullClearTriangles(c.triAlpha, cr.ref ? cr.ref : 128, c.positions, c.stride, c.indices); } c.once = cut && RtTransmit(); memcpy(c.at, r.xf + 12, sizeof c.at);   // hitch: at
            scene.pending.push_back(std::move(c));
        }
        SceneTouch(geometry, m->second.key, r.xf, hints);
        return;
    }
plain:
    ++scene.typeSeen[r.type & 15];
    if (r.skinned) { if (r.alpha && (r.alphaFlags & 1)) { Skip(SKIP_ALPHA, geometry, r); return; } SceneSkinned(geometry, r, hints); return; }
    bool glass = false;
    if (r.alpha && (r.alphaFlags & 1) && !(scene.cutouts && (r.alphaFlags & 0x200))) {   // blended surfaces are left out (or, with F4RHI_RTGLASS, taken as glass); alpha-tested ones are cut out by their texture (below)
        GlassRead gr;
        if (!(RtNextFlags() & 4) || !ReadGlass(static_cast<const char*>(geometry), r.alphaFlags, &gr)) { Skip(SKIP_ALPHA, geometry, r); return; }
        glass = true; t_touch.glass = true; memcpy(t_touch.tint, gr.tint, sizeof t_touch.tint); t_touch.alphaRef = gr.opacity; ++scene.glassSeen;
    }
    if (r.type != 3 && r.type != 8 && r.type != 5) { Skip(SKIP_TYPE, geometry, r); return; }   // BSTriShape, BSSubIndexTriShape, BSMeshLODTriShape
    if (r.type == 5 && r.lod0 && r.lod0 <= r.triangles) r.triangles = r.lod0;   // the finest level's triangles come first
    // vertex descriptor: stride in the low nibble (x4); bit 44: position in this buffer, at byte 0; bit 54: full floats, else halves
    UINT stride = (UINT)(r.desc & 0xf) * 4; bool full = (r.desc >> 54) & 1; UINT take = full ? 12 : 8;
    if (!((r.desc >> 44) & 1) || stride < take || !r.vertices || !r.triangles || r.triangles > 2000000) { Skip(SKIP_LAYOUT, geometry, r); return; }
    std::shared_ptr<Readback> keep;
    if (!EnsureCpuData(r, keep)) { Skip(SKIP_NO_DATA, geometry, r); return; }
    if (keep && keep->vertices.size() < (size_t)stride * r.vertices) { Skip(SKIP_LAYOUT, geometry, r); return; }
    if (!(hints & (3u << 25))) ++scene.acceptedWithoutDepthHint;
    if (renderMode < 40) ++scene.modeTaken[renderMode];
    MeshKey key = { r.shape, r.vdata, r.vertices, r.triangles * 3 };
    // alpha-tested (NiAlphaProperty flag bit 9) with texture coordinates in the vertex (descriptor bit 45, offset in bits 8-11, x4)
    bool cut = false; CutRead cr = {}; UINT uvOffset = (UINT)((r.desc >> 8) & 0xf) * 4;
    if (scene.cutouts && r.alpha && (r.alphaFlags & 0x200) && ((r.desc >> 45) & 1) && uvOffset + 4 <= stride && ReadCutout(static_cast<const char*>(geometry), &cr)) {
        cut = true; ++scene.cutoutSeen; t_touch.alphaRef = (cr.ref ? cr.ref : 128) / 255.0f; t_touch.glass = false;
        static std::atomic<int> said{ 0 }; if (said++ < 6) { char name[64]; Log("cut-outs: '%s' alpha flags 0x%x threshold %u", ReadName(static_cast<const char*>(geometry), name, sizeof name) ? name : "?", r.alphaFlags, cr.ref); }
    }
    {   // the usual case, with the lock only shared: a mesh seen before (and its tile, if it is a cut-out, already asked for)
        bool have = false; int state = 0; UINT tile = 0;
        scene.lock.lock_shared();
        { auto it = scene.known.find(key); if (it != scene.known.end()) { state = it->second; have = true; if (cut) { auto t = scene.tiles.find(cr.key); if (t != scene.tiles.end()) tile = t->second + 1; else have = false; } } }
        scene.lock.unlock_shared();
        if (have) { t_touch.tile = tile; if (state > 0) SceneTouch(geometry, key, r.xf, hints); return; }
    }
    {
        std::lock_guard<SceneLock> hold(scene.lock);
        if (cut) t_touch.tile = TileFor(cr.key, nullptr, cr.gtex);
        auto it = scene.known.find(key);
        if (it != scene.known.end()) {
            if (it->second > 0) SceneTouch(geometry, key, r.xf, hints);
            return;
        }
        scene.known[key] = 1;
    }
    MeshCpu m; m.key = key; m.format = full ? DXGI_FORMAT_R32G32B32_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT; m.stride = take; m.glass = glass; m.once = RtTransmit() && (cut || t_touch.backLight > 0); memcpy(m.at, r.xf + 12, sizeof m.at);   // hitch: at
    m.positions.resize((size_t)take * r.vertices); m.indices.resize(key.indices);
    int bad = CopyMesh(&r, stride, take, m.positions.data(), m.indices.data());
    if (cut && !bad) { m.triUv.resize(key.indices); if (!CopyUv(r.vdata, (const unsigned short*)r.idata, r.vertices, key.indices, stride, uvOffset, m.triUv.data())) m.triUv.clear(); }
    if (cut && !bad && !m.triUv.empty() && CornerAlphaOn() && AlphaByCorners(r.flags)) if (const UINT at = ColorOffset(r.desc, stride)) {
        m.triAlpha.resize(r.triangles); if (!CopyAlpha(r.vdata, (const unsigned short*)r.idata, r.vertices, r.triangles, stride, at, m.triAlpha.data())) m.triAlpha.clear();
        else { ++g_alphaMeshes; static std::atomic<int> said{ 0 }; if (said++ < 12) { char name[64]; Log("cut-outs: vertex alpha in the test: '%s', %u triangles, alpha flags 0x%x threshold %u", ReadName(static_cast<const char*>(geometry), name, sizeof name) ? name : "?", r.triangles, r.alphaFlags, cr.ref); } }
    }
    const int insane = bad ? 0 : MeshWhyNot(m.positions.data(), take, full, r.vertices, m.indices.data(), key.indices);   // hitch-s1b: F4RHI_GEOCHECK
    if (!bad && !insane && !m.triAlpha.empty()) CullClearTriangles(m.triAlpha, cr.ref ? cr.ref : 128, m.positions, m.stride, m.indices);
    std::lock_guard<SceneLock> hold(scene.lock);
    if (bad) { scene.known[key] = -1; ++scene.skipped[bad == 1 ? SKIP_FAULT : SKIP_BAD_INDEX]; return; }
    if (insane) {   // hitch-s1b: not a mesh; asked for again later (the 300-frame sweep forgets the refusal after 600 frames)
        scene.known[key] = -1; g_geoRetry.push_back({ scene.frameNow.load(), key }); const long n = ++g_geoRejected[insane - 1];
        if (n <= 12) { char name[64] = "?"; ReadName(static_cast<const char*>(geometry), name, sizeof name); Log("ray view: mesh refused (F4RHI_GEOCHECK %d): '%s' %p, %u vertices, %u indices, %s; at %.0f %.0f %.0f", GeoCheck(), name, geometry, r.vertices, key.indices, insane == 1 ? "a position is not a number or out of range" : "its triangles are as large as the mesh (random positions)", r.xf[12], r.xf[13], r.xf[14]); }
        return;
    }
    scene.pending.push_back(std::move(m));
    SceneTouch(geometry, key, r.xf, hints);
}

// hitch-s1b: has the object moved since its instance's transform was kept? The game's NiTransform is 64 bytes: three
// rotation rows of four floats (the fourth of each is padding nothing reads), the translation, the scale. Comparing all
// 64 bytes also compares the padding, which the game's vector code is free to leave different each time it works the
// world transform out again. F4RHI_MOVEDTOL unset: the bytes, as before. F4RHI_MOVEDTOL=0: the thirteen numbers that
// mean something, exactly. F4RHI_MOVEDTOL=<units> (e.g. 0.01): the translation may differ by that much, rotation and
// scale by 1e-4 (an object the game re-derives with other rounding stays; one that really moves is far over it).
static float MovedTol() { static const float v = [] { char e[32]; if (!GetEnvironmentVariableA("F4RHI_MOVEDTOL", e, sizeof e)) return -1.0f; const float f = (float)atof(e); return f >= 0 && f < 100 ? f : -1.0f; }(); return v; }
static inline bool SameTransform(const char* now, const float* kept)   // (plain reads: called inside the callers' __try)
{
    const float tol = MovedTol(); if (tol < 0) return memcmp(now, kept, 64) == 0;
    float a[16]; memcpy(a, now, 64); const float small_ = tol > 0 ? 1e-4f : 0;
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) if (!(fabsf(a[r * 4 + c] - kept[r * 4 + c]) <= small_)) return false;
    for (int e = 12; e < 15; ++e) if (!(fabsf(a[e] - kept[e]) <= tol)) return false;
    return fabsf(a[15] - kept[15]) <= small_;
}
// Is the geometry an instance was listed for still the same object, in the same place, attached and shown? (Reads game
// memory that may have been freed.) NiAVObject: parent +0x28, world transform +0x70, flags +0x108 (bit 0: hidden).
static bool GeometryStill(const void* geometry, const void* vtable, const float* xf, const void* shape)
{
    __try { const char* g0 = static_cast<const char*>(geometry);
            return *(const void* const*)g0 == vtable && *(const void* const*)(g0 + 0x28) != nullptr && !(*(const UINT64*)(g0 + 0x108) & 1) &&
                   (shape == geometry || *(const void* const*)(g0 + 0x148) == shape) && SameTransform(g0 + 0x70, xf); }   // hitch-s1b: SameTransform
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// Why an instance no view registers any more cannot be kept: 0 it can (still the same object, in place, attached, shown),
// 2 another object (or none) is at the address, 3 detached from its parent, 4 hidden (the object's own flag), 5 another mesh, 6 moved.
static int GeometryWhyNot(const void* geometry, const void* vtable, const float* xf, const void* shape)
{
    __try { const char* g0 = static_cast<const char*>(geometry);
            if (*(const void* const*)g0 != vtable) return 2;
            if (*(const void* const*)(g0 + 0x28) == nullptr) return 3;
            if (*(const UINT64*)(g0 + 0x108) & 1) return 4;
            if (!(shape == geometry || *(const void* const*)(g0 + 0x148) == shape)) return 5;
            return SameTransform(g0 + 0x70, xf) ? 0 : 6; }   // hitch-s1b: SameTransform
    __except (EXCEPTION_EXECUTE_HANDLER) { LifeFault(); return 2; }
}
static bool ReadWorldBound(const void* geometry, float* bound)   // NiAVObject world bound +0xf0: centre, radius
{
    __try { memcpy(bound, static_cast<const char*>(geometry) + 0xf0, 16); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool ReadWorldTransform(const void* geometry, float* xf)   // NiAVObject world transform +0x70, 64 bytes
{
    __try { memcpy(xf, static_cast<const char*>(geometry) + 0x70, 64); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// F4RHI_MOVEKEEP=1: an instance no view registers any more whose object has only moved (a weapon on a person's back, a
// hanging chain, a body under physics) stays in the scene with the object's transform of now. Without it the instance
// left as "moved" and came back when the caster feed next looked: for those frames it cast no shadow, 4,000 to 7,000
// such departures every 600 frames at Faneuil Hall (BASELINE_CHECKS R, 2026-12-24). Returns whether it was kept.
// F4RHI_MOVEKEEP=2 (a candidate, 2026-12-25): as 1, but an instance under the player's third-person or first-person
// node, one hidden by a node above it or off the scene root (GeometryWhyNot looks at the object's own flag and parent only), or one whose transform of now has a scale outside 0.01 to 100, leaves and returns as it did without the
// switch. With 1 a street-size sun shadow flipped on and off at one facing by Faneuil Hall (BASELINE_CHECKS R4).
// F4RHI_MOVEKEEP_LOG=1: every 600 frames the eight largest kept instances, the eight with the largest change of
// transform in one step, and the eight largest that 2 turned away (with 1: would turn away).
static std::atomic<long long> g_moveKept{ 0 }, g_moveNo[8];   // g_moveNo[why]: turned away by 2 (1 third-person node, 2 first-person node, 3 scale, 4 hidden above, 5 off the scene root, 6 larger than 500, 7 moved by more than its size in one step)
static void SceneSkipNote(const void* geometry, const SceneInstance& i);
static int MovedLook(const void* geometry);   // after casters.inl: bit 0 attached to the scene root, bit 1 hidden by itself or by a node above
// F4RHI_KEEPABOVE (default on): an instance no view registers any more is kept only while every node above it is shown and
// leads to the scene root. GeometryWhyNot looks at the object's own flag and parent alone, and on entering an interior the
// game hides or detaches the outdoors at a node far above its shapes: until 2026-12-26 the whole of it - distant land blocks
// of 12,000 units among them - stayed in the ray scene of every interior entered from outdoors, unseen, in the way of the
// lamps' shadow rays and of the indirect light. The walk up is made when the instance has just lost its views and every
// 64th frame after that (every eighth in the 240 frames after a change of space). And the scene starts empty in every new
// space (an interior entered, or outdoors again): what nothing has registered since then leaves, and the views and the
// caster feed, which looks for what the scene lacks, bring back what is there. 0: keep, 3: from the space before, 4: hidden
// by a node above, or outdoors seen from indoors.
static bool OptionApply(int, const char* name, const char* value);   // options\options_glue.inl (the console's "opt")
static UINT64 g_spaceFrame = 0;   // the scene frame the player came into this interior, or went outdoors (SpaceNote)
static int KeepAbove(const void* geometry, const SceneInstance& i, UINT64 frame);
// F4RHI_SCENEHOLD (default on, live): the large pieces of the city stay in the ray scene for a while after a view last drew them. The game's
// merged buildings (500 to 1,500 units) are not of a kind the caster feed takes: they are in the scene because a view draws them, and in
// a street the game shows and hides them (its visibility data, other buildings in front) many times a second. They left the scene at once
// when farther than 6,000 units or hidden by a node above, and came back with the next view: 36,700 such returns in a walk of 88 s, some
// pieces 27 times in 5 s, and with each their shadow, the beams of light past them and the bounced light went out and on again (2026-12-27).
static bool SceneHold(const SceneInstance& i, UINT64 frame)
{
    static std::atomic<int> on{ -1 }; static std::atomic<UINT64> readAt{ 0 }; if (on.load(std::memory_order_relaxed) < 0 || frame - readAt.load(std::memory_order_relaxed) >= 30) { readAt = frame; on = EnvIs("F4RHI_SCENEHOLD", "0") ? 0 : 1; }
    return on.load(std::memory_order_relaxed) == 1 && i.lastSeen > g_spaceFrame + 2 && i.radius * i.xf[15] >= 60 && i.lastSeen + 900 >= frame;   // (900 frames: 6 to 10 s; never from the space before)
}
static const float kHoldReach = 14000;
struct MoveKeptRow { const void* geometry; char name[48]; float score, size, radius, scale, was[3], now[3], jump, turn; int player, why; unsigned times, vertices; int type; bool caster; };
static MoveKeptRow g_moveRows[3][48]; static int g_moveRowCount[3] = {}; static std::mutex g_moveRowLock;   // [0] kept, largest; [1] kept, largest change of transform in one step; [2] turned away (with 1: kept although 2 would turn it away), largest
static int MovedUnderPlayer(const void* geometry)   // 0 no, 1 under the third-person root, 2 under the first-person root
{
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const char* player = *reinterpret_cast<const char* const*>(exe + RVA(0x5aa4388)); if (!player) return 0;
        const char* loaded = *(const char* const*)(player + 0xf0); const char* third = loaded ? *(const char* const*)(loaded + 8) : nullptr;
        const char* first = *(const char* const*)(player + 0xb78);
        const char* n = static_cast<const char*>(geometry);
        for (int depth = 0; n && depth < 64; ++depth, n = *(const char* const*)(n + 0x28)) { if (n == third) return 1; if (n == first) return 2; }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// ---- the player's own light in the lamp pass (F4RHI_PIPBOYSHADOW=1, F4RHI_PIPBOYLIGHT_MODE; docs\port\rt_pipboy.md) ----
// The light: PlayerCharacter::ShowPipboyLight (0x140eb9410) makes it with TESObjectLIGH::GenDynamic and keeps its BSLight
// at player +0xc38, its NiLight at +0xc40 - from the light form of an addon node on what the player wears (form flag
// bit 5: a mining helmet), else the power armour's override light (worn keyword; spots of 70 degrees with a projected
// texture), else the default object PipboyLight (a sphere of radius 800, also with a projected texture, coloured by the
// Pip-Boy's colour setting). In third person it hangs on the body (the addon node or the light attach node); in first
// person it hangs nowhere and PlayerCharacter::UpdateActor3DPosition (0x140ebe600) puts it each frame at
// Location + the light attach node of the first-person arms. Every one of them has a projected texture, so without the
// switch the lamp pass declines it (LW_GOBO) and the game draws it itself, unshadowed.
//   F4RHI_PIPBOYLIGHT_MODE   0 / unset / pipboy: as F4RHI_PIPBOYSHADOW says; 1 / shadows: taken with the game's own shape; 2 / flashlight:
//                            taken as a cone ahead. The options table's row (live). Both need F4RHI_LIGHTSHADOWS=1.
//   F4RHI_PIPBOYSHADOW       1: taken with the game's own shape, shadowed (default 0: nothing here does anything)
//   F4RHI_PIPBOYLIGHT_OFFSET first person: its place from the eye, "right,up,ahead" in units (-10,-8,0)
//   F4RHI_PIPBOYLIGHT_SIZE   radius of its source, for soft edges (3; 0..63)
//   F4RHI_PIPBOYLIGHT_ANGLE / _INNER / _SPILL / _REACH / _GAIN / _FOLLOW   the flashlight: half angle of the cone's edge (35) and of its
//                            full middle (22), level of the dim light over the half space ahead (0.005), radius over the game's (2),
//                            most strength over the game's (4), seconds the axis lags the view (0.07)
//   F4RHI_PIPBOYLIGHT_WIDTH  the flashlight's circle on a wall, in % of what the two angles give (100; 25..250; the menu's "Flashlight size", live).
//                            In flashlight mode a power armour's headlamp is widened by it too
//   F4RHI_PIPBOYSHADOW_HEADLAMP  0: a spot with a projected texture (the power armour's headlamps) is left to the game, pattern and all, unshadowed (default 1: taken as a plain spot)
// What it changes while the light is on: the light's projected texture is not drawn (the pass has no such thing); the
// instances under the player's two root nodes carry rtp::MASK_PLAYER alone (met by every ray but this light's own).
struct PipboyLight {
    rtp::PipboyParams p; bool read = false, headlamp = true; UINT64 modeAt = 0;
    int fp = 1, stride = 1; bool testSphere = false;                        // F4RHI_PIPBOYLIGHT_FP, _RAYS, _TEST
    rtp::Light game = {};                                                   // this frame: the light where and as the game has it (what first-person pixels are lit by; the test switch applied)
    const void* light = nullptr; bool third = false; int rec = -1;         // this frame: the player's BSLight, whether the third-person model is shown, its record among the lamp pass's
    UINT64 takenAt = 0; float world[3] = {}, placed[3] = {}; bool torch = false; float gain = 1, cosOuter = 0, reach = 1;   // the last frame it was in the pass: where the game has it and where the pass put it (world space), and what of a torch the indirect light's list needs
    float axis[3] = {}; double axisAt = 0; float outer = 35, inner = 22, width = 1, spill = 0;   // F4RHI_PIPBOYLIGHT_ANGLE and _INNER as set, F4RHI_PIPBOYLIGHT_WIDTH over 100; p.outerDeg and p.innerDeg are the angles in use
    long onFrames = 0, spotFrames = 0, thirdFrames = 0; float lastPos[3] = {}, lastOffset = 0, lastGame = 0, lastRadius = 0, spotTurn = 0; rtp::Light spot = {}; double ms = 0;
};
static PipboyLight pip; static std::atomic<long> g_pipTagged{ 0 }; static long g_pipTaggedLast = 0; static bool g_pipTagNow = false;   // g_pipTagNow: this frame's scene marks the player's instances (RayViewBuild sets it; hitch\scene_jobs.inl reads it)
static void PipboySettings()
{
    if (!pip.read) { pip.read = true; char e[64];
        auto num = [&](const char* name, float def) { return GetEnvironmentVariableA(name, e, sizeof e) ? (float)atof(e) : def; };
        if (GetEnvironmentVariableA("F4RHI_PIPBOYLIGHT_OFFSET", e, sizeof e)) { float v[3]; if (sscanf_s(e, "%f,%f,%f", &v[0], &v[1], &v[2]) == 3 && fabsf(v[0]) <= 64 && fabsf(v[1]) <= 64 && fabsf(v[2]) <= 64) memcpy(pip.p.offset, v, 12); }
        pip.p.size = num("F4RHI_PIPBOYLIGHT_SIZE", 3); if (!(pip.p.size >= 0 && pip.p.size <= 63)) pip.p.size = 3;
        pip.p.outerDeg = num("F4RHI_PIPBOYLIGHT_ANGLE", 35); if (!(pip.p.outerDeg >= 5 && pip.p.outerDeg <= 85)) pip.p.outerDeg = 35;
        pip.p.innerDeg = num("F4RHI_PIPBOYLIGHT_INNER", 22); if (!(pip.p.innerDeg >= 1 && pip.p.innerDeg < pip.p.outerDeg)) pip.p.innerDeg = pip.p.outerDeg * 0.6f;
        pip.outer = pip.p.outerDeg; pip.inner = pip.p.innerDeg;
        pip.spill = pip.p.spill;
        pip.p.reach = num("F4RHI_PIPBOYLIGHT_REACH", 2); if (!(pip.p.reach >= 1 && pip.p.reach <= 8)) pip.p.reach = 2;
        pip.p.gain = num("F4RHI_PIPBOYLIGHT_GAIN", 4); if (!(pip.p.gain > 0 && pip.p.gain <= 64)) pip.p.gain = 4;
        pip.p.follow = num("F4RHI_PIPBOYLIGHT_FOLLOW", 0.07f); if (!(pip.p.follow >= 0 && pip.p.follow <= 2)) pip.p.follow = 0.07f;
        pip.fp = (int)num("F4RHI_PIPBOYLIGHT_FP", 1); if (pip.fp < 0 || pip.fp > 2) pip.fp = 1;
        pip.stride = (int)num("F4RHI_PIPBOYLIGHT_RAYS", 1); pip.stride = pip.stride >= 2 ? 2 : 1;
        pip.testSphere = GetEnvironmentVariableA("F4RHI_PIPBOYLIGHT_TEST", e, sizeof e) && !_stricmp(e, "sphere");
        if (pip.testSphere) Log("pip-boy light: TEST SWITCH F4RHI_PIPBOYLIGHT_TEST=sphere: a spot of the player (a power armour's headlamp) is taken as a sphere of radius 800, as the Pip-Boy's own light is - not for play");
        pip.headlamp = num("F4RHI_PIPBOYSHADOW_HEADLAMP", 1) != 0; pip.modeAt = 0; pip.p.mode = -1; }
    if (pip.p.mode >= 0 && g_presentIndex - pip.modeAt < 30) return;   // (the row of the options table is live: looked at twice a second)
    pip.modeAt = g_presentIndex; char e[32]; int mode = 0;
    if (f4opt::Env("F4RHI_PIPBOYLIGHT_MODE", e, sizeof e)) mode = !_stricmp(e, "flashlight") || !strcmp(e, "2") ? 2 : !_stricmp(e, "shadows") || !strcmp(e, "1") ? 1 : 0;
    if (!mode && EnvIs("F4RHI_PIPBOYSHADOW", "1")) mode = 1;
    pip.p.spill = GetEnvironmentVariableA("F4RHI_PIPBOYLIGHT_SPILL", e, sizeof e) ? (float)atof(e) : pip.spill; if (!(pip.p.spill >= 0 && pip.p.spill <= 0.9f)) pip.p.spill = pip.spill;   // (live too: tests)
    float width = f4opt::Env("F4RHI_PIPBOYLIGHT_WIDTH", e, sizeof e) ? (float)atof(e) / 100 : 1; if (!(width >= 0.25f && width <= 2.5f)) width = 1;
    pip.width = width; pip.p.outerDeg = (std::min)(rtp::PipboyWidenDeg(pip.outer, width), 85.f); pip.p.innerDeg = rtp::PipboyWidenDeg(pip.inner, width);
    if (mode != pip.p.mode) { const rtp::PipboyParams& p = pip.p;
        if (mode || p.mode > 0) Log("pip-boy light: mode %d (%s); first person: at %.0f right, %.0f up, %.0f ahead of the eye; source radius %.1f; flashlight: cone %.0f degrees with a full middle of %.0f, spill %.3f, reach x %.1f, strength x %.2f (at most %.1f), axis follows in %.2f s; headlamps with a projected texture %s; the arms and the weapon: %s; where it is a pixel's main lamp its ray is sent every %d frame(s)%s",
            mode, mode == 2 ? "a flashlight, shadowed" : mode == 1 ? "the game's shape, shadowed" : "the game's own, as without the switch", p.offset[0], p.offset[1], p.offset[2], p.size, p.outerDeg, p.innerDeg, p.spill, p.reach, rtp::PipboyGain(p), p.gain, p.follow, pip.headlamp ? "taken as plain spots" : "left to the game",
            pip.fp == 1 ? "lit by it where and as the game has it, unshadowed" : pip.fp == 2 ? "lit by it from the pass's place beside the eye" : "not lit by it", pip.stride, pip.testSphere ? "; TEST: a spot taken as a sphere of radius 800" : "");
        pip.p.mode = mode; }
}
// The player's light this frame (null: none, or the switch is off), and whether the third-person model is shown (+0xdfe bit 4, as sun\casters.inl reads it).
static const void* PipboyRead(bool* third)
{
    __try {
        const char* player = *reinterpret_cast<const char* const*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x5aa4388)); if (!player) return nullptr;
        *third = (*(const unsigned char*)(player + 0xdfe) & 0x10) != 0;
        return *(const void* const*)(player + 0xc38);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static UINT64 g_armAt = 0; static float g_armPlace[3] = {}; static bool g_armBody = false;   // classic/armlight.inl: the last frame a light of ours on the player was in the pass, and where; whether his own body throws a shadow in it (if not, it is left out in the same way)
static bool PipboyTaken() { return pip.p.mode > 0 && pip.takenAt && g_presentIndex + 1 - pip.takenAt <= 2; }
static bool PipboyTagging() { return PipboyTaken() || (!g_armBody && g_armAt && g_presentIndex + 1 - g_armAt <= 2); }   // the light was in the pass a frame ago
// Whether the instance of `geometry` at `at` (world space; null: not known) is the player's own: under one of the
// player's two roots. Only what is near the light, or near the origin (where the first-person tree lives: its nodes
// are placed from the player's Location, 0x140ebe600), is looked at.
static bool PipboyOwn(const void* geometry, const float* at)
{
    if (at) { const float* const near_ = PipboyTaken() ? pip.world : g_armPlace; float a = 0, b = 0; for (int k = 0; k < 3; ++k) { const float d = at[k] - near_[k]; a += d * d; b += at[k] * at[k]; } if (a > 300.f * 300.f && b > 300.f * 300.f) return false; }
    if (!MovedUnderPlayer(geometry)) return false;
    g_pipTagged.fetch_add(1, std::memory_order_relaxed); return true;
}
static void MovedKeepNote(int table, const void* geometry, const SceneInstance& i, const float* now, int player, int why)
{
    float size = i.radius * fabsf(now[15]); if (!(size == size)) size = 0;
    const float m[3] = { now[12] - i.xf[12], now[13] - i.xf[13], now[14] - i.xf[14] }; const float jump = sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    float turn = 0; for (int e = 0; e < 12; ++e) turn = (std::max)(turn, fabsf(now[e] - i.xf[e]));
    const float score = table == 1 ? jump + turn * size : size;   // (a turn moves the rim of the object by about turn x size)
    std::lock_guard<std::mutex> hold(g_moveRowLock);
    MoveKeptRow* const rows = g_moveRows[table]; int& count = g_moveRowCount[table]; MoveKeptRow* row = nullptr;
    for (int k = 0; k < count; ++k) if (rows[k].geometry == geometry) { row = &rows[k]; break; }
    if (!row) {
        if (count < 48) row = &rows[count++];
        else { int least = 0; for (int k = 1; k < 48; ++k) if (rows[k].score < rows[least].score) least = k; if (!(score > rows[least].score)) return; row = &rows[least]; }
        row->geometry = geometry; row->times = 0; row->score = row->jump = row->turn = 0; memcpy(row->was, i.xf + 12, 12); if (!ReadName(static_cast<const char*>(geometry), row->name, sizeof row->name)) strcpy_s(row->name, "(no name)");
    }
    row->score = (std::max)(row->score, score); row->jump = (std::max)(row->jump, jump); row->turn = (std::max)(row->turn, turn);
    row->size = size; row->radius = i.radius; row->scale = now[15]; memcpy(row->now, now + 12, 12); row->player = player; row->why = why; ++row->times; row->vertices = i.key.vertices; row->type = i.type; row->caster = i.caster;
}
static void MovedKeepReport()   // (the 600-frame lines)
{
    static const bool log = EnvIs("F4RHI_MOVEKEEP_LOG", "1"); if (!log) return;
    static MoveKeptRow rows[3][48]; int count[3]; { std::lock_guard<std::mutex> hold(g_moveRowLock); memcpy(count, g_moveRowCount, sizeof count); memcpy(rows, g_moveRows, sizeof rows); memset(g_moveRowCount, 0, sizeof g_moveRowCount); }
    static long long was[8]; long long d[8]; for (int w = 1; w < 8; ++w) { const long long v = g_moveNo[w].load(); d[w] = v - was[w]; was[w] = v; }
    Log("move keep: turned away since the last line (F4RHI_MOVEKEEP=2; with 1 they were kept and only counted): %lld under the player's third-person node, %lld under the first-person node, %lld for their scale, %lld hidden by a node above, %lld off the scene root, %lld larger than 500, %lld moved by more than their size in one step", d[1], d[2], d[3], d[4], d[5], d[6], d[7]);
    static const char* const title[3] = { "kept, the largest", "kept, the largest change of transform in one step", "turned away, the largest" };
    static const char* const whys[9] = { "kept", "under the player's third-person node", "under the player's first-person node", "scale out of range", "hidden by a node above", "off the scene root", "larger than 500", "moved by more than its size in one step", "left as moved (F4RHI_MOVEKEEP is off)" };
    for (int t = 0; t < 3; ++t) {
        std::sort(rows[t], rows[t] + count[t], [](const MoveKeptRow& x, const MoveKeptRow& y) { return x.score > y.score; });
        Log("move keep: %s (%d):", title[t], count[t]);
        for (int k = 0; k < count[t]; ++k) { const MoveKeptRow& r = rows[t][k];
            const float c[3] = { r.now[0] - g_cameraPos[0], r.now[1] - g_cameraPos[1], r.now[2] - g_cameraPos[2] }, m[3] = { r.now[0] - r.was[0], r.now[1] - r.was[1], r.now[2] - r.was[2] };
            Log("move keep:   '%s' size %.0f (mesh radius %.0f x scale %.3f), from the camera %.0f %.0f %.0f (%.0f away), largest step: moved %.1f, matrix changed by %.3f; %.1f from where it was first seen in these 600 frames, %u times, type %d, %u vertices, %s, %s%s",
                r.name, r.size, r.radius, r.scale, c[0], c[1], c[2], sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]), r.jump, r.turn, sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]), r.times, r.type, r.vertices, r.caster ? "the caster feed's" : "a view's", whys[r.why < 9 ? r.why : 0],
                r.player && r.why > 2 ? " (and under the player)" : ""); }
    }
}
static bool MovedKeep(const void* geometry, SceneInstance& i)
{
    static const int mode = EnvIs("F4RHI_MOVEKEEP", "2") ? 2 : EnvIs("F4RHI_MOVEKEEP", "1") ? 1 : 0;
    static const bool log = EnvIs("F4RHI_MOVEKEEP_LOG", "1");
    if (!mode) { SceneSkipNote(geometry, i); if (log) { float now[16]; if (ReadWorldTransform(geometry, now)) MovedKeepNote(2, geometry, i, now, 0, 8); } return false; }
    float now[16]; if (!ReadWorldTransform(geometry, now)) return false;
    for (int e = 0; e < 16; ++e) if (!(now[e] == now[e]) || fabsf(now[e]) > 1e7f) return false;   // (a transform being written, or nonsense: let it go as before)
    int player = 0, why = 0;
    if (mode == 2 || log) {
        player = MovedUnderPlayer(geometry); const int look = player ? 1 : MovedLook(geometry);
        why = player ? player : !(now[15] >= 0.01f && now[15] <= 100.f) ? 3 : (look & 2) ? 4 : !(look & 1) ? 5 : 0;
        if (!why) { const float size = i.radius * fabsf(now[15]), m[3] = { now[12] - i.xf[12], now[13] - i.xf[13], now[14] - i.xf[14] }; why = size > 500.f ? 6 : m[0] * m[0] + m[1] * m[1] + m[2] * m[2] > size * size ? 7 : 0; }
        if (why) { g_moveNo[why].fetch_add(1, std::memory_order_relaxed); if (log) MovedKeepNote(2, geometry, i, now, player, why); if (mode == 2) return false; }
    }
    if (log) { MovedKeepNote(0, geometry, i, now, player, 0); MovedKeepNote(1, geometry, i, now, player, 0); }
    memcpy(i.xf, now, 64); g_moveKept.fetch_add(1, std::memory_order_relaxed); return true;
}
// F4RHI_SUNLINE_LOG=1 (a diagnostic, off by default): which scene instances stand between the camera and the sun, and
// the frames they enter and leave the scene. For a sun shadow over a whole street that comes and goes (2026-12-25).
static float g_sunLineDir[3] = {};   // to the sun, from the last frame
struct SunLineRow { char name[48]; float size, along, off; UINT64 last, va; float c[3], m[12]; UINT turned; bool caster; };
static std::unordered_map<const void*, SunLineRow> g_sunLine; static int g_sunLineSaid[2] = {}; static UINT64 g_sunLineEpoch = ~0ull;
static bool SunLineOn() { static const bool on = EnvIs("F4RHI_SUNLINE_LOG", "1"); return on; }
static void SunLineEnd(UINT64 frame);
static std::mutex g_sunLineLock; static UINT64 g_sunLineFrame = 0;
static void SunLineSee(const void* geometry, const SceneInstance& i, UINT64 frame, const float* toSun, const float* c, float size, UINT64 va = 0, const float* m12 = nullptr)   // c: the centre of the mesh's bound from the camera; size: its radius in the world   // from the fill chunks (several threads), for an instance that is in the ray scene this frame
{
    if (!SunLineOn()) return;
    std::lock_guard<std::mutex> hold(g_sunLineLock);
    if (g_sunLineFrame != frame) { g_sunLineFrame = frame; memcpy(g_sunLineDir, toSun, 12); SunLineEnd(frame); }
    if (frame % 300 == 150 && m12 && (!(size < 4000.f) || (!(size < 600.f) && fabsf(m12[3]) + fabsf(m12[7]) + fabsf(m12[11]) < 400.f))) {   // every 300th frame: the large instances around the camera (a caster that follows the camera shades by where the camera is)
        static UINT64 at = 0; static int said = 0; if (at != frame) { at = frame; said = 0; }
        if (said++ < 60) { char nm[48]; if (!ReadName(static_cast<const char*>(geometry), nm, sizeof nm)) strcpy_s(nm, "(no name)"); float col[3]; for (int r = 0; r < 3; ++r) col[r] = sqrtf(m12[r] * m12[r] + m12[4 + r] * m12[4 + r] + m12[8 + r] * m12[8 + r]);
            Log("sun line: frame %llu NEAR '%s' %p size %.0f (mesh radius %.0f), centre from the camera %.0f %.0f %.0f, origin from the camera %.0f %.0f %.0f, axis lengths %.3f %.3f %.3f, %u vertices, type %d flags %016llx, %s", (unsigned long long)frame, nm, geometry, size, i.radius, c[0], c[1], c[2], m12[3], m12[7], m12[11], col[0], col[1], col[2], i.key.vertices, (int)i.type, (unsigned long long)i.flags, i.caster ? "the caster feed's" : "a view's"); } }
    if (!(size >= 40.f)) return; const float* s = toSun;   // (every large instance, wherever it is: the street ahead has other sun lines than the camera)
    const float along = c[0] * s[0] + c[1] * s[1] + c[2] * s[2];
    const float o[3] = { c[0] - along * s[0], c[1] - along * s[1], c[2] - along * s[2] }; const float off = sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
    auto found = g_sunLine.find(geometry);
    if (found == g_sunLine.end()) { SunLineRow r = {}; if (!ReadName(static_cast<const char*>(geometry), r.name, sizeof r.name)) strcpy_s(r.name, "(no name)"); found = g_sunLine.emplace(geometry, r).first;
        found->second.va = va; memcpy(found->second.c, c, 12); if (m12) memcpy(found->second.m, m12, 48);
        if (g_sunLineSaid[0]++ < 150) Log("sun line: frame %llu ENTERS '%s' %p size %.0f (mesh radius %.0f x scale %.2f), %.0f towards the sun, %.0f off the line, %s, last listed %llu frames ago; type %d flags %016llx, %u vertices, origin from the camera %.0f %.0f %.0f", (unsigned long long)frame, found->second.name, geometry, size, i.radius, i.xf[15], along, off,
            i.caster ? "the caster feed's" : "a view's", (unsigned long long)(frame - i.lastSeen), (int)i.type, (unsigned long long)i.flags, i.key.vertices, i.xf[12] - g_cameraPos[0], i.xf[13] - g_cameraPos[1], i.xf[14] - g_cameraPos[2]); }
    { const float m = fabsf(c[0] - found->second.c[0]) + fabsf(c[1] - found->second.c[1]) + fabsf(c[2] - found->second.c[2]);
      if ((found->second.va != va || m > 1.f || fabsf(size - found->second.size) > 1.f) && found->second.last + 1 >= frame) { static int said = 0; static UINT64 epoch = 0; if (epoch != frame / 600) { epoch = frame / 600; said = 0; }
          if (size >= 150.f && said++ < 80) Log("sun line: frame %llu CHANGED '%s' %p size %.0f -> %.0f, centre moved %.1f, structure %llx -> %llx, %u vertices, from the camera %.0f %.0f %.0f", (unsigned long long)frame, found->second.name, geometry, found->second.size, size, m, (unsigned long long)found->second.va, (unsigned long long)va, i.key.vertices, c[0], c[1], c[2]); }
      if (m12) { float worst = 0; for (int e = 0; e < 12; ++e) if ((e & 3) != 3) worst = (std::max)(worst, fabsf(m12[e] - found->second.m[e]));
          if (worst > 1e-4f && found->second.last + 1 >= frame && size >= 100.f && found->second.turned++ < 4) Log("sun line: frame %llu TURNED '%s' %p size %.0f: matrix changed by %.4f, %u vertices, type %d flags %016llx, centre from the camera %.0f %.0f %.0f, %s", (unsigned long long)frame, found->second.name, geometry, size, worst, i.key.vertices, (int)i.type, (unsigned long long)i.flags, c[0], c[1], c[2], i.caster ? "the caster feed's" : "a view's");
          memcpy(found->second.m, m12, 48); }
      found->second.va = va; memcpy(found->second.c, c, 12); }
    found->second.size = size; found->second.along = along; found->second.off = off; found->second.last = frame; found->second.caster = i.caster;
}
static void SunLineEnd(UINT64 frame)   // before the loop of `frame`: what was there two frames ago and not in the last one has left
{
    if (!SunLineOn()) return;
    if (g_sunLineEpoch != frame / 600) { g_sunLineEpoch = frame / 600; g_sunLineSaid[0] = g_sunLineSaid[1] = 0;
        std::vector<const SunLineRow*> all; for (auto& e : g_sunLine) all.push_back(&e.second); std::sort(all.begin(), all.end(), [](const SunLineRow* x, const SunLineRow* y) { return x->size > y->size; });
        Log("sun line: frame %llu, %zu instances of size 60 or more between the camera and the sun (to the sun %.3f %.3f %.3f); the largest:", (unsigned long long)frame, all.size(), g_sunLineDir[0], g_sunLineDir[1], g_sunLineDir[2]);
        for (size_t k = 0; k < all.size() && k < 12; ++k) Log("sun line:   '%s' size %.0f, %.0f towards the sun, %.0f off the line, %s", all[k]->name, all[k]->size, all[k]->along, all[k]->off, all[k]->caster ? "the caster feed's" : "a view's"); }
    for (auto it = g_sunLine.begin(); it != g_sunLine.end();) {
        if (it->second.last + 1 < frame) { if (g_sunLineSaid[1]++ < 150) Log("sun line: frame %llu LEFT '%s' %p size %.0f, %.0f towards the sun, %.0f off the line, %s", (unsigned long long)(it->second.last + 1), it->second.name, it->first, it->second.size, it->second.along, it->second.off, it->second.caster ? "the caster feed's" : "a view's"); it = g_sunLine.erase(it); }
        else ++it; }
}
// F4RHI_SCENE_SKIP="moved:<name part>|<name part>" (a diagnostic, 2026-12-25; "*" for every name; a leading "!" turns
// the name test round): an instance that once left the scene as "moved" stays out of the ray scene from then on when its
// name passes the test. Each such object is logged once. To find which of them shades a whole street.
// F4RHI_REPORTS=1 (off): every 600 frames the log also counts what the scene holds against everything alive (sun\casters.inl,
// the census of check P5), lists the largest shadow-only instances, and says how many instances came, went and came back.
// 5 to 15 ms in the frame that does it, and 1 ms in every frame for the last: for test runs, not for play.
static bool SceneReports() { static const bool v = EnvIs("F4RHI_REPORTS", "1"); return v; }
// F4RHI_SCENE_DIAG=<bits> (a diagnostic, 2026-12-25): 1 no instance is a cut-out (all solid), 2 no skinned instance in the top-level structure.
static int SceneDiag() { static const int v = [] { char e[16]; const int d = GetEnvironmentVariableA("F4RHI_SCENE_DIAG", e, sizeof e) ? atoi(e) : 0; if (d) Log("ray view: F4RHI_SCENE_DIAG=%d (a diagnostic)", d); return d; }(); return v; }
static char g_skipList[256]; static const char* g_skipNames = nullptr; static std::mutex g_skipLock; static std::unordered_set<const void*> g_skipSet; static std::atomic<int> g_skipAny{ 0 };
static bool SceneSkipOn() { static const bool on = [] { if (!GetEnvironmentVariableA("F4RHI_SCENE_SKIP", g_skipList, sizeof g_skipList) || strncmp(g_skipList, "moved:", 6)) return false; g_skipNames = g_skipList + 6; Log("ray view: F4RHI_SCENE_SKIP: what left as moved and is named '%s' stays out (a diagnostic)", g_skipNames); return true; }(); return on; }
static void SceneSkipNote(const void* geometry, const SceneInstance& i)   // MovedKeep, switch off: it is leaving as moved
{
    if (!SceneSkipOn()) return;
    char name[64]; if (!ReadName(static_cast<const char*>(geometry), name, sizeof name)) strcpy_s(name, "(no name)");
    const char* names = g_skipNames; const bool turn = names[0] == '!'; if (turn) ++names; bool match = names[0] == '*';
    for (const char* p = names; !match && *p;) { const char* e = strchr(p, '|'); const size_t n = e ? (size_t)(e - p) : strlen(p); if (n && n < 48) { char part[48]; memcpy(part, p, n); part[n] = 0; if (strstr(name, part)) match = true; } if (!e) break; p = e + 1; }
    if (match == turn) return;
    std::lock_guard<std::mutex> hold(g_skipLock);
    if (g_skipSet.insert(geometry).second) { g_skipAny.store(1); if (g_skipSet.size() <= 600) Log("scene skip: '%s' %p type %d, %u vertices, %u indices, radius %.0f x scale %.2f, from the camera %.0f %.0f %.0f, %s", name, geometry, (int)i.type, i.key.vertices, i.key.indices, i.radius, i.xf[15],
        i.xf[12] - g_cameraPos[0], i.xf[13] - g_cameraPos[1], i.xf[14] - g_cameraPos[2], i.caster ? "the caster feed's" : "a view's"); }
}
static bool SceneSkip(const void* geometry, const SceneInstance&)
{
    if (!g_skipAny.load(std::memory_order_relaxed)) return false;
    std::lock_guard<std::mutex> hold(g_skipLock); return g_skipSet.count(geometry) != 0;
}
static FILE* g_frameList = nullptr;   // F4RHI_FRAMELIST (the console list's tick)
// Video memory of this process as the system counts it (DXGI, the adapter the Direct3D 12 device is on): the local
// segment is the card's own memory; the budget is what the system would let the process use now. Logged every 600
// frames and at each console shot, with the peak so far and the parts this DLL can name (the project's bound, 2026-12-24:
// the whole feature set within 8 GB). Process private bytes (the "memory:" line) is not this figure.
static UINT64 g_vramPeak = 0; static int g_vramCeilingMb = 0, g_vramBrake = 0; static unsigned long long g_vramBraked[3];   // (frames at each step of the brake: VramTick)
static bool VideoMemoryNow(DXGI_QUERY_VIDEO_MEMORY_INFO& local, DXGI_QUERY_VIDEO_MEMORY_INFO* other)
{
    static ComPtr<IDXGIAdapter3> adapter; static bool tried = false;
    if (!tried) { tried = true; if (!g.device12) { tried = false; return false; }
        const LUID id = g.device12->GetAdapterLuid(); ComPtr<IDXGIFactory4> factory;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) factory->EnumAdapterByLuid(id, IID_PPV_ARGS(&adapter)); }
    if (!adapter || FAILED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local))) return false;
    if (other) adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, other);
    if (local.CurrentUsage > g_vramPeak) g_vramPeak = local.CurrentUsage;
    return true;
}
static void VideoMemoryLog(const char* why)
{
    DXGI_QUERY_VIDEO_MEMORY_INFO local = {}, other = {}; if (!VideoMemoryNow(local, &other)) return;
    const double mb = 1048576.0;
    Log("video memory%s%s: %.0f MB in use on the card (peak %.0f, budget %.0f), %.0f MB shared; of it named by this DLL: ray tracing structures %.0f MB in %llu pool chunks of 64 MB (%.0f MB reserved); ceiling %d MB, texture brake %d (frames at step 1: %llu, 2: %llu)",
        why ? " at " : "", why ? why : "", local.CurrentUsage / mb, g_vramPeak / mb, local.Budget / mb, other.CurrentUsage / mb, scene.blasBytes / mb, g_blasPool.chunksMade - g_blasPool.chunksReleased, (g_blasPool.chunksMade - g_blasPool.chunksReleased) * 64.0,
        g_vramCeilingMb, g_vramBrake, g_vramBraked[1], g_vramBraked[2]);
}
static unsigned g_sceneTopNow = 0, g_sceneListedNow = 0;   // the last built scene: instances in the top-level structure, and those a view or the feed listed that frame (logged at each console shot)
static unsigned long long g_dropWhy[2][7];   // instances that left the scene, by reason ([1]: ones the caster feed registered): 0 no view and not keepable, 1 beyond range, 2 to 6 as GeometryWhyNot
static bool RayViewReady()
{
    if (scene.tried) return scene.ok;
    // hitch-s1b: asked before the first view has made the descriptor heap (F4RHI_LOADHOLD's build behind the very first
    // loading screen did): not a failure to remember. It used to end in "step 9, 0x8000ffff" with `tried` set, and the
    // ray tracing scene stayed off for the whole run (every F4RHI_LOADHOLD run of 2026-12-24).
    if (!dv.srvHeap || !g.device11) return false;
    scene.tried = true;
    HRESULT hr = S_OK; ComPtr<ID3DBlob> sig, err; int step = 0;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {};
    D3D12_DESCRIPTOR_RANGE range[2] = {};          // t0: depth; t2: the cut-out atlas
    D3D12_ROOT_PARAMETER param[5] = {};
    param[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; param[1].Descriptor.ShaderRegister = 1;                    // t1: the scene
    param[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; param[2].Constants.Num32BitValues = 32;   // (24 for most passes; 32 for the sun shafts with the haze)
    CutoutRoot(range, &param[0], &param[3]);       // t3, t4: per-instance and per-triangle cut-out data
    for (auto& p : param) p.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rs = {}; rs.NumParameters = 5; rs.pParameters = param;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {};
    p.VS = { kRayViewVs, sizeof kRayViewVs }; p.PS = { kRayViewPs, sizeof kRayViewPs };
    p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; p.SampleMask = ~0u;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; p.NumRenderTargets = 1; p.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM; p.SampleDesc.Count = 1;
    do {
        step = 1; if (FAILED(g.device12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5)) || o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) { hr = E_NOINTERFACE; break; }
        step = 2; if (FAILED(hr = g.device12.As(&rt.device)) || FAILED(hr = g.list.As(&rt.list))) break;
        step = 3; if (FAILED(hr = D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) break;
        step = 4; if (FAILED(hr = g.device12->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&scene.root)))) break;
        step = 5; p.pRootSignature = scene.root.Get(); if (FAILED(hr = g.device12->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&scene.pso)))) break;
        step = 6; if (FAILED(hr = Buffer12(kSceneUploadSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, scene.upload))) break;
        step = 7; if (FAILED(hr = scene.upload->Map(0, nullptr, reinterpret_cast<void**>(&scene.uploadAt)))) break;
        step = 8; if (FAILED(hr = Buffer12(kSceneScratchSize, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, scene.scratch))) break;
        // cut-outs: the atlas (drawn by Direct3D 11, read by Direct3D 12 through descriptor 3) and the pool of texture coordinates
        step = 9; if (!dv.srvHeap || !g.device11) { hr = E_UNEXPECTED; break; }
        D3D11_TEXTURE2D_DESC s = {}; s.Width = s.Height = kAtlasSize; s.MipLevels = 1; s.ArraySize = 1; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_DEFAULT; s.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        step = 10; if (FAILED(hr = ShareAs(s, scene.atlas11, scene.atlas12))) break;
        step = 11; if (FAILED(hr = g.device11->CreateRenderTargetView(scene.atlas11.Get(), nullptr, &scene.atlasRtv))) break;
        static const char kTile[] = "Texture2D<float4> t : register(t0); SamplerState s : register(s0);\nfloat4 ps(float4 pos : SV_Position) : SV_Target { return t.Sample(s, frac(pos.xy / 128.0)); }\n";   // tiles lie on a 128-pixel grid
        ComPtr<ID3DBlob> tilePs;
        step = 12; if (FAILED(hr = D3DCompile(kTile, sizeof kTile - 1, "tile", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &tilePs, &err))) break;
        step = 13; if (FAILED(hr = g.device11->CreatePixelShader(tilePs->GetBufferPointer(), tilePs->GetBufferSize(), nullptr, &scene.atlasPs))) break;
        D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = D3D11_FLOAT32_MAX; sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        step = 14; if (FAILED(hr = g.device11->CreateSamplerState(&sd, &scene.atlasSampler))) break;
        step = 15; if (FAILED(hr = Buffer12((UINT64)kUvPoolUints * 4, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON, scene.uvPool))) break;
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE at = dv.srvHeap->GetCPUDescriptorHandleForHeapStart(); at.ptr += (SIZE_T)g.device12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) * 3;
        g.device12->CreateShaderResourceView(scene.atlas12.Get(), &sv, at);
        scene.uvFree.assign(1, std::make_pair(0u, (UINT)kUvPoolUints)); scene.cutouts = !EnvIs("F4RHI_CUTOUTS", "0");
        if (RtNextFlags()) {   // the rhi\rt passes: their own attribute pool (a failure leaves them without triangle normals and cut-outs solid, nothing else)
            if (SUCCEEDED(Buffer12((UINT64)kAttrPoolUints * 4, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON, scene.attrPool))) scene.attrFree.assign(1, std::make_pair(0u, (UINT)kAttrPoolUints));
            else Log("rt passes: no attribute pool");
        }
        if (RtNextFlags() & (2 | 16)) {   // indirect light and reflections: the colour table (a failure leaves every surface the flat colour, nothing else)
            D3D11_TEXTURE2D_DESC ts = s; ts.Width = ts.Height = kTableSize; HRESULT th;
            // one texel: the texture's mean colour. 16 taps of a mip that is about 4 x 4 texels (its last ones are often
            // poor in block-compressed files); averaged as light (the game's textures are gamma-encoded) and weighted by
            // alpha, so that the cut-away part of a leaf texture does not grey its colour; stored gamma-encoded again.
            static const char kMean[] = "Texture2D<float4> t : register(t0); SamplerState s : register(s0);\n"
                "float4 ps(float4 pos : SV_Position) : SV_Target { uint w, h, m; t.GetDimensions(0, w, h, m); float lod = max(0.0, float(m) - 3.0);\n"
                "  float3 sum = 0, plain = 0; float a = 0;\n"
                "  for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) { float4 c = t.SampleLevel(s, (float2(x, y) + 0.5) / 4, lod); float3 l = pow(abs(c.rgb), 2.2); sum += l * c.a; a += c.a; plain += l; }\n"
                "  float3 mean = a > 0.5 ? sum / a : plain / 16; return float4(pow(saturate(mean), 1 / 2.2), 1); }\n";
            ComPtr<ID3DBlob> meanPs, meanErr;
            if (FAILED(th = ShareAs(ts, scene.table11, scene.table12)) || FAILED(th = g.device11->CreateRenderTargetView(scene.table11.Get(), nullptr, &scene.tableRtv)) ||
                FAILED(th = D3DCompile(kMean, sizeof kMean - 1, "mean", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &meanPs, &meanErr)) ||
                FAILED(th = g.device11->CreatePixelShader(meanPs->GetBufferPointer(), meanPs->GetBufferSize(), nullptr, &scene.tablePs))) {
                Log("rt passes: no colour table (0x%08lx %s); surfaces keep the flat colour", th, meanErr ? (const char*)meanErr->GetBufferPointer() : ""); scene.table11.Reset(); scene.table12.Reset(); scene.tableRtv.Reset(); scene.tablePs.Reset();
            } else { scene.colorReady.assign(kTableEntries, 0); const float grey[4] = { 0.5f, 0.5f, 0.5f, 1 }; g.context11->ClearRenderTargetView(scene.tableRtv.Get(), grey); scene.tableOn = true; }
        }
    } while (false);
    scene.ok = SUCCEEDED(hr);
    Log("ray view: pipeline and buffers -> 0x%08lx (step %d)", hr, step);
    return scene.ok;
}

static UINT64 Align(UINT64 v, UINT64 a) { return (v + a - 1) & ~(a - 1); }

// Root signature parts every tracing pass shares: the table (t0 depth at descriptor 0, t2 the atlas at descriptor 3) and
// the two buffers of shaders\cutout.hlsli as root views.
static void CutoutRoot(D3D12_DESCRIPTOR_RANGE* range2, D3D12_ROOT_PARAMETER* table, D3D12_ROOT_PARAMETER* two)
{
    range2[0].RangeType = range2[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range2[0].NumDescriptors = range2[1].NumDescriptors = 1;
    range2[1].BaseShaderRegister = 2; range2[1].OffsetInDescriptorsFromTableStart = 3;
    table->ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; table->DescriptorTable.NumDescriptorRanges = 2; table->DescriptorTable.pDescriptorRanges = range2;
    two[0].ParameterType = two[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; two[0].Descriptor.ShaderRegister = 3; two[1].Descriptor.ShaderRegister = 4;
}
static void CutoutsBind(UINT firstParam)
{
    D3D12_GPU_VIRTUAL_ADDRESS pool = scene.uvPool->GetGPUVirtualAddress();
    g.list->SetGraphicsRootShaderResourceView(firstParam, scene.infoBuffer ? scene.infoBuffer->GetGPUVirtualAddress() : pool);
    g.list->SetGraphicsRootShaderResourceView(firstParam + 1, pool);
}
static void AtlasUse(bool use)
{
    if (!scene.atlas12) return;
    if (use) Transition(scene.atlas12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    else Transition(scene.atlas12.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
}
static void AtlasService()
{
    if (!scene.ok || !scene.atlasRtv) return;
    std::vector<Scene::TileRequest> todo;
    {
        std::lock_guard<SceneLock> hold(scene.lock); if (scene.tileRequests.empty()) return;
        size_t n = scene.tileRequests.size() < 32 ? scene.tileRequests.size() : 32;   // a few a frame
        todo.assign(scene.tileRequests.begin(), scene.tileRequests.begin() + n); scene.tileRequests.erase(scene.tileRequests.begin(), scene.tileRequests.begin() + n);
    }
    ID3D11DeviceContext* c = dv.deferred.Get(); bool any = false;
    for (auto& q : todo) {
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {}; q.srv->GetDesc(&vd);
        if (vd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D) { ++scene.tilesFailed; continue; }
        if (!any) {
            any = true; ID3D11RenderTargetView* rt = scene.atlasRtv.Get(); ID3D11SamplerState* sm = scene.atlasSampler.Get();
            c->OMSetRenderTargets(1, &rt, nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(scene.atlasPs.Get(), nullptr, 0); c->PSSetSamplers(0, 1, &sm);
        }
        const UINT across = kAtlasSize / kTileSize;
        D3D11_VIEWPORT v = { (float)(q.tile % across * kTileSize), (float)(q.tile / across * kTileSize), (float)kTileSize, (float)kTileSize, 0, 1 };
        c->RSSetViewports(1, &v); c->PSSetShaderResources(0, 1, &q.srv); c->Draw(3, 0);
        scene.tileReady[q.tile] = 1; ++scene.tilesDrawn;
    }
    if (any) { ComPtr<ID3D11CommandList> cl; if (SUCCEEDED(c->FinishCommandList(FALSE, &cl))) g.context11->ExecuteCommandList(cl.Get(), TRUE); }
    for (auto& q : todo) q.srv->Release();
}
// The colour table's new entries, a few a frame (as AtlasService does the cut-out tiles).
static void TableService()
{
    if (!scene.ok || !scene.tableRtv) return;
    std::vector<Scene::TileRequest> todo;
    {
        AcquireSRWLockExclusive(&scene.colorLock);
        const size_t n = scene.colorRequests.size() < 64 ? scene.colorRequests.size() : 64;
        todo.assign(scene.colorRequests.begin(), scene.colorRequests.begin() + n); scene.colorRequests.erase(scene.colorRequests.begin(), scene.colorRequests.begin() + n);
        ReleaseSRWLockExclusive(&scene.colorLock);
    }
    if (todo.empty()) return;
    ID3D11DeviceContext* c = dv.deferred.Get(); bool any = false;
    for (auto& q : todo) {
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {}; q.srv->GetDesc(&vd);
        if (vd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D) { ++scene.colorsFailed; continue; }
        if (!any) {
            any = true; ID3D11RenderTargetView* rt = scene.tableRtv.Get(); ID3D11SamplerState* sm = scene.atlasSampler.Get();
            c->OMSetRenderTargets(1, &rt, nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(scene.tablePs.Get(), nullptr, 0); c->PSSetSamplers(0, 1, &sm);
        }
        D3D11_VIEWPORT v = { (float)(q.tile % kTableSize), (float)(q.tile / kTableSize), 1, 1, 0, 1 };
        c->RSSetViewports(1, &v); c->PSSetShaderResources(0, 1, &q.srv); c->Draw(3, 0);
        scene.colorReady[q.tile] = 1; ++scene.colorsDrawn;
    }
    if (any) { ComPtr<ID3D11CommandList> cl; if (SUCCEEDED(c->FinishCommandList(FALSE, &cl))) g.context11->ExecuteCommandList(cl.Get(), TRUE); }
    for (auto& q : todo) q.srv->Release();
}
// F4RHI_LODCASTERS_TREES=1: the LOD atlas the alpha-tested LOD shapes are cut out by, drawn once (and again when another
// world's atlas is asked for) into a texture of our own by Direct3D 11, as AtlasService draws the cut-out tiles; the
// rhi\rt passes read it as material texture 2. 2048 x 2048 RGBA8, 16 MB (F4RHI_LODCASTERS_TREES_TEX: 1024 to 4096).
// True when the texture has just been made: the caller binds it.
static bool LodAlphaService()
{
    LodAlpha& a = g_lodAlpha; if (!a.want) return false;
    ID3D11ShaderResourceView* srv = a.want; a.want = nullptr; bool made = false;
    struct Let { ID3D11ShaderResourceView* s; ~Let() { s->Release(); } } let = { srv };
    if (a.failed || !scene.ok || !g.device11 || !dv.deferred) { a.wantKey = nullptr; return false; }   // (asked for again at the next look)
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {}; srv->GetDesc(&vd); if (vd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D) { a.wantKey = nullptr; return false; }
    if (!a.t12) {
        char e[16]; if (GetEnvironmentVariableA("F4RHI_LODCASTERS_TREES_TEX", e, sizeof e)) { const int v = atoi(e); if (v == 1024 || v == 2048 || v == 4096) a.size = (UINT)v; }
        D3D11_TEXTURE2D_DESC s = {}; s.Width = s.Height = a.size; s.MipLevels = 1; s.ArraySize = 1; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_DEFAULT; s.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        char text[256]; sprintf_s(text, "Texture2D<float4> t : register(t0); SamplerState s : register(s0);\nfloat4 ps(float4 pos : SV_Position) : SV_Target { return t.Sample(s, pos.xy / %u.0); }\n", a.size);
        ComPtr<ID3DBlob> code, err; HRESULT hr = ShareAs(s, a.t11, a.t12);
        if (SUCCEEDED(hr)) hr = g.device11->CreateRenderTargetView(a.t11.Get(), nullptr, &a.rtv);
        if (SUCCEEDED(hr)) hr = D3DCompile(text, strlen(text), "lodalpha", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &code, &err);
        if (SUCCEEDED(hr)) hr = g.device11->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &a.ps);
        if (FAILED(hr)) { a.failed = true; a.t11.Reset(); a.t12.Reset(); a.rtv.Reset(); Log("lod casters: trees: no texture for the LOD atlas' alpha (0x%08x): the alpha-tested LOD shapes stay out of the scene", (unsigned)hr); return false; }
        made = true;
    }
    ID3D11DeviceContext* c = dv.deferred.Get(); ID3D11RenderTargetView* rt = a.rtv.Get(); ID3D11SamplerState* sm = scene.atlasSampler.Get();
    c->OMSetRenderTargets(1, &rt, nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(a.ps.Get(), nullptr, 0); c->PSSetSamplers(0, 1, &sm);
    D3D11_VIEWPORT v = { 0, 0, (float)a.size, (float)a.size, 0, 1 };
    c->RSSetViewports(1, &v); c->PSSetShaderResources(0, 1, &srv); c->Draw(3, 0);
    ComPtr<ID3D11CommandList> cl; if (FAILED(c->FinishCommandList(FALSE, &cl))) { a.wantKey = nullptr; return made; }
    g.context11->ExecuteCommandList(cl.Get(), TRUE);
    a.key = a.wantKey; a.wantKey = nullptr; ++a.draws; a.ready.store(true, std::memory_order_release);
    return made;
}
static bool UvAlloc(UINT count, UINT* base)
{
    for (auto& f : scene.uvFree) if (f.second >= count) { *base = f.first; f.first += count; f.second -= count; g_uvNow += count; if (g_uvNow > g_uvPeak) g_uvPeak = g_uvNow; return true; }
    return false;
}
// A freed range goes into its sorted list at its place and joins the neighbours it touches. (It was a sort and a
// merge pass of the whole list for every range: 66 to 77 ms in the frame that frees a cell's 8,000 to 10,000 meshes,
// the "rt-free" hitch of the Faneuil route, 2026-12-24.)
template <class V> static void RangeFree(V& v, UINT base, UINT count)
{
    auto at = std::lower_bound(v.begin(), v.end(), std::make_pair(base, 0u), [](const auto& a, const auto& b) { return a.first < b.first; });
    const bool withNext = at != v.end() && base + count == at->first, withPrev = at != v.begin() && (at - 1)->first + (at - 1)->second == base;
    if (withPrev && withNext) { (at - 1)->second += count + at->second; v.erase(at); }
    else if (withPrev) (at - 1)->second += count;
    else if (withNext) { at->first = base; at->second += count; }
    else v.insert(at, { base, count });
}
static void UvFree(UINT base, UINT count)
{
    if (!count) return;
    g_uvNow -= count; RangeFree(scene.uvFree, base, count);
}

// ---- scene data of the rhi\rt passes (F4RHI_SOFTSHADOWS / F4RHI_GI; rt_common.hlsli: g_triAttr, RtInstance) ----------
static bool AttrAlloc(UINT count, UINT* base)
{
    for (auto& f : scene.attrFree) if (f.second >= count) { *base = f.first; f.first += count; f.second -= count; g_attrNow += count; if (g_attrNow > g_attrPeak) g_attrPeak = g_attrNow; return true; }
    return false;
}
static void AttrFree(UINT base, UINT count)
{
    if (!count || base == ~0u) return;
    g_attrNow -= count; RangeFree(scene.attrFree, base, count);
}
// A unit vector as two 16-bit numbers (octahedral), the inverse of OctDecode in rt_common.hlsli.
static UINT OctEncode(const float* n)
{
    const float l = fabsf(n[0]) + fabsf(n[1]) + fabsf(n[2]); if (!(l > 0)) return 0x7fff7fffu;
    float x = n[0] / l, y = n[1] / l;
    if (n[2] < 0) { const float ox = (1 - fabsf(y)) * (x >= 0 ? 1.0f : -1.0f), oy = (1 - fabsf(x)) * (y >= 0 ? 1.0f : -1.0f); x = ox; y = oy; }
    const long ux = lroundf((x * 0.5f + 0.5f) * 65535.0f), uy = lroundf((y * 0.5f + 0.5f) * 65535.0f);
    return (UINT)(ux < 0 ? 0 : ux > 65535 ? 65535 : ux) | (UINT)(uy < 0 ? 0 : uy > 65535 ? 65535 : uy) << 16;
}
// Per triangle of a mesh as it was copied: its own normal in object space (one uint), after its three texture
// coordinates when `uv` (four uints a triangle). False when the mesh's arrays do not fit together.
static bool MeshAttributes(const MeshCpu& m, bool uv, std::vector<UINT>& out)
{
    const bool indexed = !m.indices.empty(); const UINT tris = (UINT)(indexed ? m.indices.size() / 3 : m.key.vertices / 3);
    const bool full = m.format == DXGI_FORMAT_R32G32B32_FLOAT; const size_t take = full ? 12 : 6, have = m.positions.size();
    if (!tris || !m.stride || (uv && m.triUv.size() < (size_t)tris * 3)) return false;
    out.resize((size_t)tris * (uv ? 4 : 1));
    for (UINT t = 0; t < tris; ++t) {
        float p[3][3];
        for (int k = 0; k < 3; ++k) {
            const size_t v = indexed ? m.indices[(size_t)t * 3 + k] : (size_t)t * 3 + k, at = v * m.stride;
            if (at + take > have) return false;
            const unsigned char* s = m.positions.data() + at;
            if (full) memcpy(p[k], s, 12); else { unsigned short h[3]; memcpy(h, s, 6); p[k][0] = HalfToFloat(h[0]); p[k][1] = HalfToFloat(h[1]); p[k][2] = HalfToFloat(h[2]); }
        }
        const float a[3] = { p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2] }, b[3] = { p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2] };
        const float n[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
        if (uv) { memcpy(&out[(size_t)t * 4], &m.triUv[(size_t)t * 3], 12); out[(size_t)t * 4 + 3] = OctEncode(n); } else out[t] = OctEncode(n);
    }
    return true;
}
// F4RHI_EMISSIVE_LIGHTS: a mesh's shape for the light it may become (rt\rt_emissive.h), in its own space: the centre
// and half extents of its box, its surface's area, and the area-weighted mean of its triangles' normals (length near 1:
// a flat shape that shows one side). out[6] (the area) 0: unknown (no triangles, arrays that do not fit, over 20,000 triangles).
static void MeshGlowShape(const MeshCpu& m, float* out)
{
    for (int k = 0; k < 10; ++k) out[k] = 0;
    const bool indexed = !m.indices.empty(); const UINT tris = (UINT)(indexed ? m.indices.size() / 3 : m.key.vertices / 3);
    const bool full = m.format == DXGI_FORMAT_R32G32B32_FLOAT; const size_t take = full ? 12 : 6, have = m.positions.size();
    if (!tris || tris > 20000 || !m.stride) return;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f }; double area = 0, ns[3] = {};
    for (UINT t = 0; t < tris; ++t) {
        float p[3][3];
        for (int k = 0; k < 3; ++k) {
            const size_t v = indexed ? m.indices[(size_t)t * 3 + k] : (size_t)t * 3 + k, at = v * m.stride;
            if (at + take > have) return;
            const unsigned char* s = m.positions.data() + at;
            if (full) memcpy(p[k], s, 12); else { unsigned short h[3]; memcpy(h, s, 6); p[k][0] = HalfToFloat(h[0]); p[k][1] = HalfToFloat(h[1]); p[k][2] = HalfToFloat(h[2]); }
            for (int r = 0; r < 3; ++r) { if (p[k][r] < lo[r]) lo[r] = p[k][r]; if (p[k][r] > hi[r]) hi[r] = p[k][r]; }
        }
        const float a[3] = { p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2] }, b[3] = { p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2] };
        const float n[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
        area += 0.5 * sqrt((double)n[0] * n[0] + (double)n[1] * n[1] + (double)n[2] * n[2]); for (int r = 0; r < 3; ++r) ns[r] += 0.5 * n[r];
    }
    if (!(area > 0 && area < 1e12)) return;
    for (int r = 0; r < 3; ++r) { out[r] = (lo[r] + hi[r]) / 2; out[3 + r] = (hi[r] - lo[r]) / 2; out[7 + r] = (float)(ns[r] / area); }
    out[6] = (float)area;
}
// F4RHI_RTTRANSMIT, a cut-out mesh's attributes (four uints a triangle): bit 0 of each triangle's normal word is set
// when the triangle belongs to a thin sheet and cleared when it is the skin of a body (rt\rt_thin.h: trunk and leaves
// share one material). The normal loses its last bit of sixteen in one coordinate.
static void MarkThin(const MeshCpu& m, std::vector<UINT>& attr)
{
    static const float flat = [] { char e[32]; float v = GetEnvironmentVariableA("F4RHI_RTTRANSMIT_FLAT", e, sizeof e) ? (float)atof(e) : 0.25f; return v >= 0 && v <= 1 ? v : 0.25f; }();
    const bool indexed = !m.indices.empty(), full = m.format == DXGI_FORMAT_R32G32B32_FLOAT; const UINT tris = (UINT)(attr.size() / 4);
    static std::vector<unsigned char> thin;
    rtp::ThinTriangles(tris, [&](unsigned i, float* o) { const size_t v = indexed ? m.indices[i] : i; const unsigned char* s = m.positions.data() + v * m.stride;   // (MeshAttributes has been over the same corners: they are inside the array)
        if (full) memcpy(o, s, 12); else { unsigned short h[3]; memcpy(h, s, 6); o[0] = HalfToFloat(h[0]); o[1] = HalfToFloat(h[1]); o[2] = HalfToFloat(h[2]); } }, flat, thin);
    long n = 0; for (UINT t = 0; t < tris; ++t) { UINT& w = attr[(size_t)t * 4 + 3]; w = (w & ~1u) | thin[t]; n += thin[t]; }
    scene.thinTris += n; scene.thinTrisOf += tris;
}

namespace gamemenu { static void Frame(); static void Test(); } extern "C" { namespace tint { static void Fill(bool on); } namespace armlight { static void Frame(bool on); static bool Console(const char* c); static const void* Key(); static float Size(); static bool Lit(); static UINT Append(rtp::Light* lights, UINT n, UINT room, const float* posAdjust, std::vector<const void*>* keys); } }   // classic/gamemenu.inl, classic/tint.inl
extern "C++" { namespace combat { static void Frame(); static bool Console(const char* c); static void Input(void* events); static void Draw(IDXGISwapChain* chain, int background); } namespace classic { static void Frame(); static bool Console(const char* c); static bool On(); static bool NoHaze(); } namespace world { static void Frame(); static void Level(int way); static void Walls(int n); static void SmallRoof(int v); static void Cut(const char* what, float v); static void Room(float h); static void Spread(); static void Inside(int); } namespace visibility { static void Frame(bool on); static bool Console(const char* c); } namespace ground { static void Take(ID3D11Texture2D* depth, UINT rw, UINT rh); static void Draw(IDXGISwapChain* chain, int background); } namespace hexmove { static void Frame(); static void Event(char* e, bool turning); static bool Console(const char* c); } namespace floattext { static void Frame(); static void Sample(); static bool Console(const char* c); static void Say(void* actor, const char* utf8, unsigned rgb, float seconds); static void Hud(int line, const char* utf8, unsigned rgb); } namespace aimed { static bool Console(const char* c); static void Frame(); } namespace outline { static void Frame(void* rendererData, void* renderTargetManager); static bool Console(const char* c); } }   // classic/camera.inl, classic/floattext.inl
#include "sun/casters.inl"   // the caster feed (F4RHI_CASTERS): CasterFeed, CasterFeedLanded, CasterFeedActive, F4RHI_GeometryLife
#include "sun/lodcensus.inl" // F4RHI_LODCENSUS=1: a count of the distant-LOD shapes (log only): LodCensus
#include "sun/lodcasters.inl" // F4RHI_LODCASTERS=1: the LOD stand-in shapes as casters for the sun's rays: LodCasters; F4RHI_LODDIST: export F4RHI_LodDistances
#include "burst.inl"   // "burst NAME N" in the console list (a diagnostic): BurstAsk, BurstFrame, BurstInstances, BurstSkinned, BurstLights
namespace extcache { static bool HoldExteriorBlas(); static bool FastRestoreHold(); static void ClearRestoreHold(); }   // Phase 3: hitch/ext_cell_cache.inl
#include "hitch/scene_jobs.inl"   // hitch: the scene's work off the main thread or inside a budget (F4RHI_SMOOTH and its parts; docs/port/hitches.md)
static int MovedLook(const void* geometry) { CasterLook o; if (!CasterRead(geometry, &o)) return 1; return (o.attached ? 1 : 0) | (o.hidden ? 2 : 0); }   // F4RHI_MOVEKEEP=2
static std::atomic<long> g_aboveGone[2]; static std::atomic<int> g_aboveSaid{ 0 };   // left by F4RHI_KEEPABOVE since the last log line: off the scene root, hidden by a node above; samples named
static void NodesAbove(const void* geometry, char* out, size_t size)   // the names up to the root, a hidden node's in brackets, for the log
{
    const char* n = static_cast<const char*>(geometry); size_t at = 0; out[0] = 0;
    for (int depth = 0; n && depth < 24 && at + 40 < size; ++depth) {
        char name[32]; UINT64 flags = 0; const void* up = nullptr; if (!ReadName(n, name, sizeof name)) strcpy_s(name, "-");
        __try { flags = *(const UINT64*)(n + 0x108); up = *(const void* const*)(n + 0x28); } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
        at += (size_t)sprintf_s(out + at, size - at, flags & 1 ? "%s[%s]" : "%s%s", depth ? " < " : "", name); n = static_cast<const char*>(up);
    }
}
static void SpaceNote(UINT64 frame)   // once a frame, before the instances are walked
{
    static UINT was = ~0u; UINT now = 0;
    __try { const char* const exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
            if (*reinterpret_cast<const unsigned char*>(exe + RVA(0x6721bc4))) { const char* player = *reinterpret_cast<const char* const*>(exe + RVA(0x5aa4388)); const char* cell = player ? *(const char* const*)(player + 0xb8) : nullptr; now = cell ? *(const UINT*)(cell + 0x14) : was; } }   // (indoors: the cell; outdoors: 0, whatever the cell)
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (now != was) { was = now; g_spaceFrame = frame; }
}
static int KeepAbove(const void* geometry, const SceneInstance& i, UINT64 frame)
{
    static const bool on = !EnvIs("F4RHI_KEEPABOVE", "0");
    const UINT64 every = frame - g_spaceFrame < 240 ? 7 : 63;   // often only just after a change of space: at a city view 7,500 instances are kept, and an eighth of them walked every frame cost 0.3 ms (2026-12-26)
    if (!on) return 0;
    if (i.lastSeen <= g_spaceFrame + 2) { g_aboveGone[0].fetch_add(1, std::memory_order_relaxed); return 3; }   // another space: the scene starts empty
    if (!(i.lastSeen + 5 >= frame || ((i.id + frame) & every) == 0)) return 0;
    if (!(MovedLook(geometry) & 2)) return 0;
    g_aboveGone[1].fetch_add(1, std::memory_order_relaxed);
    if (g_aboveSaid.fetch_add(1, std::memory_order_relaxed) < 12) { char way[512]; NodesAbove(geometry, way, sizeof way);
        Log("ray view: left as hidden by a node above: type %d, radius %.0f x %.2f, at %.0f %.0f %.0f: %s", (int)i.type, i.radius, i.xf[15], i.xf[12], i.xf[13], i.xf[14], way); }
    return 4;
}

// hitch-s1b: the geometries of `gone` (destroyed; LifeTake) leave the tables the feed does not keep: the flattened
// shapes, the flattening jobs still waiting, and (instances: the caller is not the feed, which does it itself) the
// instance table. An entry made after `seq` belongs to a newer object at the same address and stays.
static void LifeForget(const std::vector<const void*>& gone, unsigned long long seq, bool instances)
{
    if (gone.empty()) return;
    { std::lock_guard<SceneLock> hold(scene.lock); if (!g_merged.empty()) for (const void* p : gone) { auto it = g_merged.find(p); if (it != g_merged.end() && it->second.lifeSeq <= seq) { g_merged.erase(it); ++g_mergedStale; } } }
    if (scenejobs::g_flatWaitingCount.load(std::memory_order_relaxed)) { std::lock_guard<std::mutex> l(scenejobs::g_prep.m); for (const void* p : gone) if (scenejobs::g_flatWaiting.find(p) != scenejobs::g_flatWaiting.end()) scenejobs::g_flatGone[p] = seq; }
    if (instances) for (const void* p : gone) scene.instances.erase(p);
}
// hitch-s1b: F4RHI_SCENECHECK=1 (a debug mode; some tenths of a millisecond a frame at 12,000 meshes, it reads the
// instance buffer back). Before each top-level build it proves what the build and the lists after it rely on:
//   1. every structure of the scene lies where its table entry says: inside a chunk of the pool that still has its
//      buffer, at that chunk's address, or in a resource of its own; no two overlap; none lies in a resource that was
//      let go and waits for the GPU (g_sceneRetired);
//   2. every instance record written for this top-level build names the start of one of them (not a freed one, not a
//      range since given to another mesh, not 0);
//   3. the set of buffers being written (F4RHI_SCENERING) is not one a list in flight reads: the fence it was stamped
//      with when it was last put aside has been passed; and nothing in g_sceneRetired is released before its fence
//      (checked where they are released).
// A violation is logged (the first 20) and counted; F4RHI_HitchTest op 16 returns the count.
// w3-tlas: it also counts, between two of its log lines (600 frames), what is no violation but is what a stale
// reference would need (g_scCount; the line "scene check: in the last 600 frames"):
//   [0] instance records naming a structure whose build is recorded in this same list (new meshes: expected, small);
//   [1] instance records naming a pool range that was given back in this build or the one before and handed out again: the
//       quick reuse hypothesis A of the 2026-12-25 audit is about. With F4RHI_SCENEFIX=1 it is 0 by construction;
//   [2] instance records naming a skinned structure that has a place but has never been built (must be 0);
//   [3] builds that left no top-level structure (users of the frame then have none: the mask is not drawn);
// and what the sun's mask pass was handed (SceneCheckInputs, at the mask): [4] the camera entry picked from the game's
// cache changed, [5] the projection changed by more than 1 % (the size of the matrix's 3x3 part, which a turn of the
// camera leaves alone), [6] the rendered rectangle changed, [7] the game's dynamic-resolution ratio at the mask is not
// the one read at the frame's start (F4RHI_Frame), which is what RenderW / RenderH and DLSS use. Standing still with
// nothing open, [4] to [7] should all be 0; the first eight events of each are logged with the present's number.
static long long g_scCount[8] = {};
static std::atomic<long> g_sceneViolations{ 0 }; static long long g_sceneChecks = 0;
static void SceneViolation(const char* what, UINT64 a0, UINT64 a1, UINT64 a2) { if (g_sceneViolations++ < 20) Log("scene check: VIOLATION: %s (%llx, %llx, %llx) at scene frame %llu", what, (unsigned long long)a0, (unsigned long long)a1, (unsigned long long)a2, (unsigned long long)scene.frame); }
static void SceneCheck(UINT n)
{
    static std::vector<std::pair<UINT64, UINT64>> live; live.clear(); ++g_sceneChecks;
    for (auto& e : scene.blas) {
        const MeshGpu& m = e.second; live.push_back({ m.address, m.bytes });
        if (m.poolChunk != ~0u) {
            if (m.poolChunk >= g_blasPool.chunks.size() || !g_blasPool.chunks[m.poolChunk].buffer) SceneViolation("a structure in a pool chunk that was released", m.address, m.poolChunk, m.poolOffset);
            else if (g_blasPool.chunks[m.poolChunk].va + m.poolOffset != m.address || m.poolOffset + m.bytes > BlasPool::kChunk) SceneViolation("a structure whose address is not its chunk's", m.address, g_blasPool.chunks[m.poolChunk].va, m.poolOffset);
        } else if (!m.blas || m.blas->GetGPUVirtualAddress() != m.address) SceneViolation("a structure without its resource", m.address, m.bytes, 0);
    }
    // w3-tlas: the addresses the counts [0] to [2] are about (each list is short or empty on a quiet frame)
    static std::vector<UINT64> fresh, unbuilt; static std::vector<std::pair<UINT64, UINT64>> quick; fresh.clear(); unbuilt.clear(); quick.clear();
    for (auto& e : scene.blas) if (e.second.builtAt == scene.frame) fresh.push_back(e.second.address);
    for (const BlasPool::Freed& f : g_blasPool.freedLog) if (f.bytes && f.frame + 2 > scene.frame) quick.push_back({ f.va, f.bytes });
    std::sort(fresh.begin(), fresh.end());
    std::lock_guard<SceneLock> holdSkin(scene.skinLock);   // (registering threads add entries)
    for (auto& e : scene.skinned) if (e.second.blasVa && e.second.builtVersion == ~0ull) unbuilt.push_back(e.second.blasVa);
    for (auto& e : scene.skinned) if (e.second.blasVa) { live.push_back({ e.second.blasVa, e.second.blasSize }); if (e.second.inPool ? (e.second.pooled.poolChunk >= g_blasPool.chunks.size() || !g_blasPool.chunks[e.second.pooled.poolChunk].buffer || e.second.pooled.address != e.second.blasVa) : !e.second.blas) SceneViolation("a skinned structure without its place", e.second.blasVa, e.second.blasSize, e.second.inPool); }
    std::sort(live.begin(), live.end());
    for (size_t i = 1; i < live.size(); ++i) if (live[i - 1].first + live[i - 1].second > live[i].first) SceneViolation("two structures overlap", live[i - 1].first, live[i - 1].second, live[i].first);
    for (auto& r : g_sceneRetired) { const UINT64 va = r.second->GetGPUVirtualAddress(), size = r.second->GetDesc().Width; auto it = std::lower_bound(live.begin(), live.end(), std::make_pair(va, (UINT64)0)); if (it != live.end() && it->first < va + size) SceneViolation("a structure in a resource that was let go", it->first, va, size); }
    for (UINT i = 0; i < n; ++i) {
        D3D12_RAYTRACING_INSTANCE_DESC d; memcpy(&d, &scene.instanceAt[i], sizeof d);
        auto it = std::lower_bound(live.begin(), live.end(), std::make_pair((UINT64)d.AccelerationStructure, (UINT64)0));
        if (it == live.end() || it->first != d.AccelerationStructure) { SceneViolation("an instance names an address that is no structure of the scene", d.AccelerationStructure, i, d.InstanceID); continue; }
        if (!fresh.empty() && std::binary_search(fresh.begin(), fresh.end(), (UINT64)d.AccelerationStructure)) ++g_scCount[0];   // w3-tlas
        if (!quick.empty()) for (const auto& q : quick) if (d.AccelerationStructure >= q.first && d.AccelerationStructure < q.first + q.second) { if (g_scCount[1]++ < 8) Log("scene check: frame %llu: instance %u (id %06x) names %llx, inside a pool range (%llx, %llu bytes) given back in this build or the one before and handed out again", (unsigned long long)scene.frame, i, (unsigned)d.InstanceID, (unsigned long long)d.AccelerationStructure, (unsigned long long)q.first, (unsigned long long)q.second); break; }
        if (!unbuilt.empty() && std::find(unbuilt.begin(), unbuilt.end(), (UINT64)d.AccelerationStructure) != unbuilt.end()) { ++g_scCount[2]; SceneViolation("an instance names a skinned structure that was never built", d.AccelerationStructure, i, d.InstanceID); }
        bool fine = true; for (int r = 0; r < 3 && fine; ++r) for (int c = 0; c < 4; ++c) if (!(fabsf(d.Transform[r][c]) < 1e9f)) fine = false;
        if (!fine) SceneViolation("an instance's transform is not a number", d.AccelerationStructure, i, d.InstanceID);
    }
    if (scenejobs::g_ringNow >= 0 && g_sceneRingOn) {
        const UINT64 done = g.fence12->GetCompletedValue(); const scenejobs::RingSet& s = scenejobs::g_ring[scenejobs::g_ringNow];
        if (s.fence > done && s.upload.Get() == scene.upload.Get() && s.fence <= g.fenceValue) SceneViolation("the buffer set being written is still read by a list in flight", s.fence, done, scenejobs::g_ringNow);
    }
}
// F4RHI_PICK="x,y;x,y..." (a diagnostic, off): at each console entry "shot pick...", what the ray through those points of
// the picture (shares of its width and height) meets in the ray tracing scene's static meshes, nearest first, worked out on
// the CPU from the game's own data: names the mesh behind a wrong shadow.
struct PickHit { float t; const void* geometry; bool merged; UINT tri; float u, v; UINT uv[3], col[3]; };
static void PickTris(const void* geo, bool merged, const unsigned char* v, UINT stride, bool full, UINT verts, const unsigned short* idx, UINT tris, const float* xf, const float* o, const float* d, UINT uvOff, UINT colOff, const UINT* mergedUv, const UINT* mergedAlpha, std::vector<PickHit>* hits)
{
    __try {
        for (UINT t = 0; t < tris; ++t) { float p[3][3]; UINT iv[3];
            for (int k = 0; k < 3; ++k) { iv[k] = idx ? idx[(size_t)t * 3 + k] : t * 3 + k; if (iv[k] >= verts) return; const unsigned char* s = v + (size_t)iv[k] * stride; float q[3];
                if (full) memcpy(q, s, 12); else { const unsigned short* h = (const unsigned short*)s; for (int i = 0; i < 3; ++i) q[i] = HalfToFloat(h[i]); }
                for (int r = 0; r < 3; ++r) p[k][r] = (xf[r] * q[0] + xf[4 + r] * q[1] + xf[8 + r] * q[2]) * xf[15] + xf[12 + r] - o[r]; }
            float e1[3], e2[3], h[3], s[3], q[3]; for (int i = 0; i < 3; ++i) { e1[i] = p[1][i] - p[0][i]; e2[i] = p[2][i] - p[0][i]; s[i] = -p[0][i]; }
            h[0] = d[1] * e2[2] - d[2] * e2[1]; h[1] = d[2] * e2[0] - d[0] * e2[2]; h[2] = d[0] * e2[1] - d[1] * e2[0]; const float det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2]; if (fabsf(det) < 1e-9f) continue;
            const float u = (s[0] * h[0] + s[1] * h[1] + s[2] * h[2]) / det; if (u < 0 || u > 1) continue; q[0] = s[1] * e1[2] - s[2] * e1[1]; q[1] = s[2] * e1[0] - s[0] * e1[2]; q[2] = s[0] * e1[1] - s[1] * e1[0];
            const float w = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) / det; if (w < 0 || u + w > 1) continue; const float at = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) / det; if (at < 1 || at > 600) continue;
            PickHit x = { at, geo, merged, t, u, w }; for (int k = 0; k < 3; ++k) { x.uv[k] = mergedUv ? mergedUv[(size_t)t * 3 + k] : uvOff && !merged ? *(const UINT*)(v + (size_t)iv[k] * stride + uvOff) : 0; x.col[k] = mergedAlpha ? (mergedAlpha[t] >> (8 * k)) << 24 : colOff && !merged ? *(const UINT*)(v + (size_t)iv[k] * stride + colOff) : 0; }
            hits->push_back(x); }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void Pick(const RayViewArgs& a)
{
    static char list[256]; static const bool on = GetEnvironmentVariableA("F4RHI_PICK", list, sizeof list) > 0; static char last[64] = "";
    if (!on || strncmp(g_shotName, "pick", 4) || !strcmp(last, g_shotName)) return; strcpy_s(last, g_shotName);
    for (const char* s = list; s && *s; s = strchr(s, ';') ? strchr(s, ';') + 1 : nullptr) {
        float x = 0, y = 0; if (sscanf_s(s, "%f,%f", &x, &y) != 2) continue; float e[2][3];
        for (int k = 0; k < 2; ++k) { const float c[4] = { x * 2 - 1, 1 - y * 2, k ? 0.5f : 0.0f, 1 }; float w[4]; for (int r = 0; r < 4; ++r) w[r] = a.clipToWorld[r * 4] * c[0] + a.clipToWorld[r * 4 + 1] * c[1] + a.clipToWorld[r * 4 + 2] * c[2] + a.clipToWorld[r * 4 + 3] * c[3]; for (int i = 0; i < 3; ++i) e[k][i] = w[i] / w[3] + (scene.usePosAdjust ? a.posAdjust[i] : 0); }
        float d[3] = { e[1][0] - e[0][0], e[1][1] - e[0][1], e[1][2] - e[0][2] }; const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (float& q : d) q /= l;
        std::vector<PickHit> hits; LifeRead life;
        for (auto& it : scene.instances) { const float* xf = it.second.xf; if (LifeDead(it.first)) continue;
            auto m = g_merged.find(it.first); GeomRead r = {};
            if (m != g_merged.end()) { PickTris(it.first, true, m->second.positions->data(), 12, true, (UINT)(m->second.positions->size() / 12), nullptr, (UINT)(m->second.positions->size() / 36), xf, e[0], d, 0, 0, m->second.triUv ? m->second.triUv->data() : nullptr, m->second.triAlpha ? m->second.triAlpha->data() : nullptr, &hits); continue; }
            const float dx = xf[12] - e[0][0], dy = xf[13] - e[0][1]; if (dx * dx + dy * dy > 6000.f * 6000.f || !ReadGeometry((const char*)it.first, &r) || r.skinned) continue;
            std::shared_ptr<Readback> keep; if (!EnsureCpuData(r, keep)) continue; const UINT st = (UINT)(r.desc & 0xf) * 4; if (st < 8) continue; if (r.type == 5 && r.lod0 && r.lod0 <= r.triangles) r.triangles = r.lod0;
            PickTris(it.first, false, r.vdata, st, (r.desc >> 54) & 1, r.vertices, (const unsigned short*)r.idata, r.triangles, xf, e[0], d, (r.desc >> 45) & 1 ? (UINT)((r.desc >> 8) & 0xf) * 4 : 0, ColorOffset(r.desc, st), nullptr, nullptr, &hits); }
        std::sort(hits.begin(), hits.end(), [](const PickHit& p, const PickHit& q) { return p.t < q.t; });
        Log("pick %s at %.3f,%.3f: from %.1f %.1f %.1f along %.3f %.3f %.3f: %zu hits", g_shotName, x, y, e[0][0], e[0][1], e[0][2], d[0], d[1], d[2], hits.size());
        for (size_t i = 0; i < hits.size() && i < 14; ++i) { const PickHit& h = hits[i]; GeomRead r = {}; ReadGeometry((const char*)h.geometry, &r); char name[96] = "?"; ReadName((const char*)h.geometry, name, sizeof name); CutRead cr = {}; const bool rc = ReadCutout((const char*)h.geometry, &cr); const SceneInstance& si = scene.instances[h.geometry];
            auto bl = scene.blas.find(si.key); const float w0 = 1 - h.u - h.v; auto uvAt = [&](int c) { float s_ = 0; const float w[3] = { w0, h.u, h.v }; for (int k = 0; k < 3; ++k) s_ += w[k] * HalfToFloat((unsigned short)(h.uv[k] >> (16 * c))); return s_; };
            Log("pick   %.1f units: '%s' %p%s type %d, alpha %d flags 0x%x threshold %u (texture read %d), shader flags %016llx, desc %016llx, tile %u ready %d, coordinates %d, corner alpha words %u, uv %.3f %.3f, corner alphas %u %u %u -> %.0f, triangle %u of %u, caster %d", h.t, name, h.geometry, h.merged ? " (flattened)" : "", (int)r.type, (int)r.alpha, r.alphaFlags, cr.ref, (int)rc, r.flags, r.desc, si.tile, si.tile ? (int)scene.tileReady[si.tile - 1] : -1, bl == scene.blas.end() ? -1 : (int)(bl->second.uvBase != ~0u), bl == scene.blas.end() ? 0 : bl->second.attrPre, uvAt(0), uvAt(1), h.col[0] >> 24, h.col[1] >> 24, h.col[2] >> 24, w0 * (h.col[0] >> 24) + h.u * (h.col[1] >> 24) + h.v * (h.col[2] >> 24), h.tri, si.key.indices / 3, (int)si.caster); }
    }
}
static void RayViewBuild(const RayViewArgs& a)
{    // In the game the scene is built once per presented frame: by the shadow mask in the middle of the frame when that
    // is on, else by a debug view at Present. A second user in the same frame reuses the structures.
    if (a.fromGame) { if (scene.builtForPresent == g_presentIndex + 1) return; scene.builtForPresent = g_presentIndex + 1; }
    hitch::Scope hsBuild(hitch::kRtReadback, 0);   // hitch: this function's sections, one bucket after the other (To)
    // hitch: F4RHI_CASTER_THREAD, the instance table is shared with the feed's thread; held until the instance records are written.
    // hitch-s1c: taken first, before anything of this frame is touched, and not waited for without end: when the feed's
    // thread does not let go within 2 s (it never should take a millisecond) this frame builds nothing and every user
    // keeps the scene of the last build. (The very first build has no last scene: it waits.)
    scenejobs::TableHold table(scene.frame > 0);
    if (!table.got) return;
    if (!scenejobs::RingTake())   // hitch: F4RHI_SCENERING, another set of buffers in place of the wait
    WaitForD3D12(dv.lastSubmitted);   // the scene's upload buffers are rewritten below: whatever of ours read them (last frame's lists) has to be through. The one wait a frame (List12Allocator)
    struct GpuSpan { GpuSpan() { g_gpuTime.Begin(g.list.Get(), "scene build"); } ~GpuSpan() { g_gpuTime.End(g.list.Get(), "scene build"); } } gpuSpan;
    struct Timed { double t0 = NowMs(); ~Timed() { g_buildMs += NowMs() - t0; ++g_buildCount; } } timed;
    { const double t0 = NowMs(); ReadbackService(); g_cost[0] += NowMs() - t0; }
    ++scene.frame; const bool early = scenejobs::EarlyTake();   // F4RHI_SCENEEARLY: the registrations are applied and the table walked already
    g_blasPool.now = scene.frame; if (!g_blasPool.held.empty()) g_blasPool.Drain(g.fence12 ? g.fence12->GetCompletedValue() : ~0ull);   // w3-tlas: F4RHI_SCENEFIX
    std::vector<MeshCpu> pending; std::vector<SceneInstance> instances; size_t skinnedCount = 0; double tSection = NowMs();
    hsBuild.To(hitch::kRtFeed);   // hitch
    const bool logFrame = scene.frame == 30 || scene.frame % 600 == 0, jobs = scenejobs::Helpers() > 0;   // hitch: jobs: F4RHI_SCENEJOBS, the walk below and the instance records further down are WalkAndFill's
    if (jobs) scenejobs::g_pool.Warm();   // hitch: the helpers wake while the registrations are applied
    if (table.scanHere) { const double t0 = NowMs(); g_scanLate = jobs && table.on && scenejobs::LateOn(); CasterFeed(); g_scanLate = false; const double took = NowMs() - t0; scenejobs::g_feed.lateMs += took; scenejobs::g_feed.lateSum += took; }   // hitch: was unconditional; F4RHI_FEEDLATE
    if (jobs) scenejobs::RegWork();   // F4RHI_SCENEDEFER: what the early walk has not seen
    if (!early) LodCasters();   // F4RHI_LODCASTERS (off: returns at once); the table is held, the feed's thread is not in it
    if (!CasterFeedOn()) { static std::vector<const void*> gone; const unsigned long long seq = LifeTake(nullptr, &gone); LifeForget(gone, seq, true); }   // hitch-s1b: without the feed nobody else reads the destructions
    if (early) SceneApplyTouches(&scenejobs::g_early.late); else { SceneApplyTouches(); Pick(a); CasterFeedLanded(); } LodCensus(); g_cost[1] += NowMs() - tSection;
    { std::lock_guard<SceneLock> hold(scene.lock); pending.swap(scene.pending); }
    { scene.skinLock.lock_shared(); skinnedCount = scene.skinned.size(); scene.skinLock.unlock_shared(); }
    hsBuild.To(hitch::kRtGather);   // hitch
    // F4RHI_PIPBOYSHADOW: whether this frame's scene marks the player's instances, and how many the last one marked. Set
    // HERE, for both paths: until 2026-12-25 19:20 it was set inside the branch below, which does not run with
    // F4RHI_SCENEJOBS / F4RHI_RTWORKERS (the play configuration) - there nothing rigid was ever marked and the count read 0.
    if (!early) SpaceNote(scene.frame);   // F4RHI_KEEPABOVE
    const bool pipTag = early ? g_pipTagNow : (g_pipTagNow = PipboyTagging()); if (!early) g_pipTaggedLast = g_pipTagged.exchange(0, std::memory_order_relaxed);
    if (!jobs) {   // (the instance table is this thread's alone)   // hitch: was unconditional
        instances.reserve(scene.instances.size());
        const bool glowWanted = GlowWanted(); lcls.glow.clear(); lcls.glowKnown = glowWanted;   // (with F4RHI_SCENEJOBS: scenejobs::WalkAndFill collects them)
        LifeRead life; UINT lifeCount = 0;   // hitch-s1b: no geometry is destroyed while the loop looks at it; a waiting destructor is let through every 256 instances
        for (auto it = scene.instances.begin(); it != scene.instances.end();) {
            if ((++lifeCount & 255) == 0) life.Breath();
            // kept a few frames: shadow-map views are not all redone every frame. Past that, an object no view registers any
            // more (it left the camera's view; indoors nothing else looks at it) still casts shadows for as long as it is
            // still there, unmoved, shown, and near the camera. F4RHI_PERSIST=0: dropped after the few frames.
            static const bool persist = !EnvIs("F4RHI_PERSIST", "0");
            const SceneInstance& i = it->second; bool keep = i.lastSeen + 4 >= scene.frame;
            if (!keep && persist && i.vtable) {
                float d[3] = { i.xf[12] - g_cameraPos[0], i.xf[13] - g_cameraPos[1], i.xf[14] - g_cameraPos[2] };
                const bool hold = SceneHold(i, scene.frame); float reach = i.caster ? cf.range : 6000.f; if (hold && reach < kHoldReach) reach = kHoldReach;   // F4RHI_SCENEHOLD; (a caster the feed registered is kept as far as the feed registers)
                const bool near_ = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < reach * reach; int why = !near_ ? 1 : LifeDead(it->first) ? 2 /* hitch-s1b */ : GeometryWhyNot(it->first, i.vtable, i.xf, i.key.shape); if (why == 0 || why == 6) { const int above = KeepAbove(it->first, i, scene.frame); if (above && !(above == 4 && hold)) why = above; }   // F4RHI_KEEPABOVE
                keep = why == 0 || (why == 6 && MovedKeep(it->first, it->second));
                if (keep) ++scene.persisted; else ++g_dropWhy[i.caster ? 1 : 0][why];
                if (!keep && (why == 6 || why == 1)) {   // a sample of the ones that leave as "moved" or "beyond range": which they are and by how much
                    static UINT64 epoch = ~0ull; static int said = 0; if (epoch != scene.frame / 600) { epoch = scene.frame / 600; said = 0; }
                    if (said < 10) { ++said; char name[64] = "?"; ReadName(static_cast<const char*>(it->first), name, sizeof name); float now[16] = {}, worst = 0; int at = 0;
                        ReadWorldTransform(it->first, now);
                        for (int e = 0; e < 16; ++e) { const float dd = fabsf(now[e] - i.xf[e]); if (dd > worst) { worst = dd; at = e; } }
                        Log("ray view: left as %s: '%s' %p (%s), last listed %llu frames ago, at %.0f %.0f %.0f, %.0f units from the camera, radius %.0f; transform kept against the object's now: largest difference %g at element %d (kept %g, now %g)",
                            why == 6 ? "moved" : "beyond range", name, it->first, i.caster ? "the caster feed's" : "a view's", (unsigned long long)(scene.frame - i.lastSeen), i.xf[12], i.xf[13], i.xf[14], sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), i.radius, worst, at, i.xf[at], now[at]); }
                }
            } else if (!keep) ++g_dropWhy[i.caster ? 1 : 0][0];
            if (!keep) it = scene.instances.erase(it);
            else { if (glowWanted && 0.2126f * i.emissive[0] + 0.7152f * i.emissive[1] + 0.0722f * i.emissive[2] > lcls.emitMin) lcls.glow.push_back({ { i.xf[12], i.xf[13], i.xf[14] }, i.radius, it->first });
                   instances.push_back(i); if (!g_playerGeoms.empty() && g_playerGeoms.count(it->first)) instances.back().playerBody = true; if (pipTag && PipboyOwn(it->first, &i.xf[12])) instances.back().player = true; if (!g_lodGeoms.empty() && g_lodGeoms.count(it->first)) instances.back().lod = true; ++it; }
        }
        table.Release();   // hitch
    }
    scene.frameNow = scene.frame;   // hitch: moved out of the block
    hsBuild.To(hitch::kRtBlas);   // hitch
    if (scenejobs::PrepOn()) scenejobs::PrepExchange(pending);   // hitch: F4RHI_SCENEPREP, the new meshes go to the worker; what it has finished is what may be built
    g_sectionMs[0] += NowMs() - tSection; g_cost[2] += NowMs() - tSection; tSection = NowMs();
    // new meshes -> bottom-level structures, as many as this frame's upload and scratch space hold
    UINT64 up = 0, sc = 0; size_t done = 0; struct UvCopy { UINT64 to, from, bytes; }; std::vector<UvCopy> uvCopies, attrCopies; static std::vector<UINT> attr;
    static const size_t rate = [] { char e[16]; int v = GetEnvironmentVariableA("F4RHI_BLASRATE", e, sizeof e) ? atoi(e) : 0; return (size_t)(v > 0 ? v : 512); }();   // F4RHI_BLASRATE=N: at most N new structures a frame (512)
    const bool loadPump = scenejobs::g_loadPump;   // hitch: F4RHI_LOADHOLD, behind the loading screen neither cap applies
    const size_t rateNow = loadPump ? (size_t)1 << 20 : rate; const double blasMs = loadPump ? scenejobs::g_loadPumpMs : scenejobs::BlasMs();   // hitch: F4RHI_BLASMS
    if (scenejobs::BlasNear() && pending.size() > rateNow) scenejobs::NearestFirst(pending, rateNow);   // hitch: F4RHI_BLASNEAR
    for (; done < pending.size() && done < rateNow; ++done) {   // hitch: rateNow for rate
        if (blasMs > 0 && done >= 4 && (done & 3) == 0 && NowMs() - tSection > blasMs) break;   // hitch
        MeshCpu& m = pending[done];
        UINT64 pb = m.positions.size(), ib = m.indices.size() * 2;
        if (up + Align(pb, 16) + Align(ib, 16) > kSceneUploadSize) break;
        D3D12_GPU_VIRTUAL_ADDRESS base = scene.upload->GetGPUVirtualAddress();
        D3D12_RAYTRACING_GEOMETRY_DESC geo = {}; geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES; geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        if (m.glass || m.once) geo.Flags |= D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION;   // a ray through glass must meet each triangle once (rt_common.hlsli, Visibility)
        geo.Triangles.VertexBuffer.StartAddress = base + up; geo.Triangles.VertexBuffer.StrideInBytes = m.stride; geo.Triangles.VertexCount = m.key.vertices; geo.Triangles.VertexFormat = m.format;
        if (ib) { geo.Triangles.IndexBuffer = base + up + Align(pb, 16); geo.Triangles.IndexCount = m.key.indices; geo.Triangles.IndexFormat = DXGI_FORMAT_R16_UINT; }   // no indices: plain triangle list
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = {}; in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE; in.NumDescs = 1; in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; in.pGeometryDescs = &geo;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {};
        rt.device->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
        if (!info.ResultDataMaxSizeInBytes) continue;
        if (sc + Align(info.ScratchDataSizeInBytes, 256) > kSceneScratchSize) break;
        ComPtr<ID3D12Resource> result; MeshGpu made; ID3D12Resource* into = nullptr;
        if (BlasPool::On() && g_blasPool.Alloc(info.ResultDataMaxSizeInBytes, &made, &into)) {}
        else { if (FAILED(Buffer12(info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, result))) continue;
               made.blas = result; made.address = result->GetGPUVirtualAddress(); made.bytes = info.ResultDataMaxSizeInBytes; into = result.Get(); }
        memcpy(scene.uploadAt + up, m.positions.data(), (size_t)pb); if (ib) memcpy(scene.uploadAt + up + Align(pb, 16), m.indices.data(), (size_t)ib);
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC b = {}; b.Inputs = in;
        b.DestAccelerationStructureData = made.address; b.ScratchAccelerationStructureData = scene.scratch->GetGPUVirtualAddress() + sc;
        rt.list->BuildRaytracingAccelerationStructure(&b, 0, nullptr);
        if (!scenejobs::BlasBatch()) {   // hitch: F4RHI_BLASBATCH, no barrier between two builds (one before the top-level build)
        D3D12_RESOURCE_BARRIER u = {}; u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; u.UAV.pResource = into; rt.list->ResourceBarrier(1, &u);
        }
        made.lastSeen = scene.frame; made.builtAt = scene.frame;
        UINT64 used = Align(pb, 16) + Align(ib, 16), ub = (m.triUv.size() + m.triAlpha.size()) * 4;
        const UINT pre = (UINT)m.triAlpha.size(); auto alphaFront = [&](void* to) { UINT* w = (UINT*)to; for (UINT t = 0; t < pre; ++t) w[t] = m.triAlpha[pre - 1 - t]; };   // triangle t at base - 1 - t
        if (ub && up + used + Align(ub, 16) <= kSceneUploadSize && UvAlloc((UINT)(ub / 4), &made.uvBase)) {   // a cut-out mesh: its texture coordinates go to the pool
            made.uvCount = (UINT)(ub / 4); alphaFront(scene.uploadAt + up + used); memcpy(scene.uploadAt + up + used + (size_t)pre * 4, m.triUv.data(), m.triUv.size() * 4);
            uvCopies.push_back({ (UINT64)made.uvBase * 4, up + used, ub }); used += Align(ub, 16); made.uvPre = pre; made.uvBase += pre;
        } else if (ub) ++g_uvLost;
        if (m.boundDone) memcpy(made.bound, m.bound, sizeof made.bound); else if (scenejobs::CasterCull() || SunLineOn()) scenejobs::MeshBound(m, made.bound);   // hitch: F4RHI_CASTERCULL
        if (EmissiveLightsOn()) { if (m.shapeDone) memcpy(made.shape, m.shape, sizeof made.shape); else MeshGlowShape(m, made.shape); }
        if (m.attrDone) attr.swap(m.attr);   // hitch: worked out ahead by the worker
        if (scene.attrPool && (m.attrDone ? !attr.empty() : MeshAttributes(m, !m.triUv.empty(), attr))) {   // the rhi\rt passes: a normal a triangle (and the coordinates again, in their layout)   // hitch: attrDone
            if (m.once && !m.triUv.empty()) MarkThin(m, attr);   // (also on attributes the hitch worker made ahead: it leaves the thin bits to this thread)
            const UINT front = m.triUv.empty() ? 0 : pre; const UINT64 ab = ((UINT64)attr.size() + front) * 4;
            if (up + used + Align(ab, 16) <= kSceneUploadSize && AttrAlloc((UINT)(ab / 4), &made.attrBase)) {
                made.attrCount = (UINT)(ab / 4); made.attrUv = !m.triUv.empty(); if (front) alphaFront(scene.uploadAt + up + used); memcpy(scene.uploadAt + up + used + (size_t)front * 4, attr.data(), attr.size() * 4);
                attrCopies.push_back({ (UINT64)made.attrBase * 4, up + used, ab }); used += Align(ab, 16); made.attrPre = front; made.attrBase += front;
            } else ++g_attrLost;
        }
        up += used; sc += Align(info.ScratchDataSizeInBytes, 256);
        scene.blasBytes += made.bytes; hsBuild.Add(1, made.bytes);   // hitch
        { auto old = scene.blas.find(m.key); if (old != scene.blas.end()) { scenejobs::g_early.replaced = true; scene.blasBytes -= old->second.bytes; g_blasPool.Free(old->second); SceneRetire(old->second.blas); /* hitch */ if (SceneFixOn()) { UvFree(old->second.uvBase - old->second.uvPre, old->second.uvCount); AttrFree(old->second.attrBase - old->second.attrPre, old->second.attrCount); } /* w3-tlas: they were never given back */ } }   // (a key built twice: the first structure goes)
        scene.blas[m.key] = made; if (early) scenejobs::g_early.built.push_back(m.key);
    }
    for (auto& c : uvCopies) g.list->CopyBufferRegion(scene.uvPool.Get(), c.to, scene.upload.Get(), c.from, c.bytes);
    if (!uvCopies.empty()) Transition(scene.uvPool.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);   // (buffers fall back to the common state by themselves after the list has run)
    for (auto& c : attrCopies) g.list->CopyBufferRegion(scene.attrPool.Get(), c.to, scene.upload.Get(), c.from, c.bytes);
    if (!attrCopies.empty()) Transition(scene.attrPool.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    if (done < pending.size() && scenejobs::PrepOn()) scenejobs::g_ready.assign(std::make_move_iterator(pending.begin() + done), std::make_move_iterator(pending.end()));   // hitch: prepared ones wait on this thread's own list
    else   // hitch
    if (done < pending.size()) {   // the rest wait for the next frame
        std::lock_guard<SceneLock> hold(scene.lock);
        scene.pending.insert(scene.pending.begin(), std::make_move_iterator(pending.begin() + done), std::make_move_iterator(pending.end()));
    }
    scenejobs::g_waiting = pending.size() - done;   // hitch
    hsBuild.To(hitch::kRtInstances);   // hitch
    g_sectionMs[1] += NowMs() - tSection; g_cost[3] += NowMs() - tSection; g_cost[8] += (double)done; tSection = NowMs();
    // this frame's instances -> the top-level structure, in camera-relative space (world minus the game's PosAdjust)
    const size_t listedMost = jobs ? scene.instances.size() : instances.size();   // hitch: with F4RHI_SCENEJOBS the walk has not been done yet: room for every instance of the table
    scene.tlasAddress = 0; scene.liveInstances = 0; scene.listedInstances = (UINT)instances.size();
    if (listedMost + skinnedCount > scene.instanceCapacity) {   // hitch: listedMost for instances.size(), here and in the next line
        UINT cap = 4096; while (cap < listedMost + skinnedCount) cap *= 2;
        scene.instanceBuffer.Reset(); scene.instanceAt = nullptr; scene.instanceCapacity = 0; scene.infoBuffer.Reset(); scene.infoAt = nullptr; scene.instBuffer.Reset(); scene.instAt = nullptr;
        if (SUCCEEDED(Buffer12((UINT64)cap * sizeof(D3D12_RAYTRACING_INSTANCE_DESC), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, scene.instanceBuffer)) &&
            SUCCEEDED(scene.instanceBuffer->Map(0, nullptr, reinterpret_cast<void**>(&scene.instanceAt)))) scene.instanceCapacity = cap;
        if (scene.instanceCapacity && (FAILED(Buffer12((UINT64)cap * 16, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, scene.infoBuffer)) ||
            FAILED(scene.infoBuffer->Map(0, nullptr, reinterpret_cast<void**>(&scene.infoAt))))) { scene.infoBuffer.Reset(); scene.infoAt = nullptr; }
        if (scene.instanceCapacity && RtNextFlags() && (FAILED(Buffer12((UINT64)cap * sizeof(rtp::Instance), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, scene.instBuffer)) ||
            FAILED(scene.instBuffer->Map(0, nullptr, reinterpret_cast<void**>(&scene.instAt))))) { scene.instBuffer.Reset(); scene.instAt = nullptr; }   // the 64-byte records of the rhi\rt passes, one an instance
    }
    UINT n = 0; long cutNow = 0, glassNow = 0, emitNow = 0, tableNow = 0, thinNow = 0; const int transmit = scene.instAt ? RtTransmit() : 0; const bool geoCheck = GeoCheck() != 0;   // hitch-s1b: geoCheck
    const float rtAlbedo = scenejobs::RtAlbedo();   // the colour of every surface without a texture in the rhi\rt passes' table, until the colour table exists (rt_next.md 4.2)
    const float rtEmissive = scenejobs::RtEmissive();   // scale of what surfaces give off at hits (0: nothing)
    if (jobs) {   // hitch: F4RHI_SCENEJOBS, the walk and the records by several threads (the same rules: hitch\scene_jobs.inl, WalkAndFill)
        UINT listed = 0; n = scenejobs::WalkAndFill(a, early, &listed); scene.listedInstances = listed;
        cutNow = scene.cutoutInstances; glassNow = scene.glassInstances; emitNow = scene.emissiveInstances; tableNow = scene.tableInstances; thinNow = scene.thinInstances;
        if (SceneReports()) {   // which objects can be traced this frame (listed, and their structure is there), against the last frame: a shadow that goes and comes back
            struct Seen { UINT64 in = 0, out = 0; }; static std::unordered_map<const void*, Seen> seen; static long came = 0, went = 0, back = 0;
            for (auto& e : scene.instances) { if (scene.blas.find(e.second.key) == scene.blas.end()) continue; Seen& s = seen[e.first]; if (!s.in) ++came; else if (s.in + 1 < scene.frame && s.in + 600 >= scene.frame) ++back; s.in = scene.frame; }
            for (auto& s : seen) if (s.second.in + 1 == scene.frame) ++went;
            if (scene.frame % 600 == 0) { for (auto it = seen.begin(); it != seen.end();) if (it->second.in + 600 < scene.frame) it = seen.erase(it); else ++it;
                Log("ray view: instances that can be traced: %ld came, %ld went, %ld of them came back within 600 frames (since the last line)", came, went, back); came = went = back = 0; }
        }
        if (logFrame && SceneReports()) { instances.reserve(scene.instances.size()); for (auto& e : scene.instances) instances.push_back(e.second); }   // (the log lines below read the list)
        BurstInstances();   // the "burst" word (a diagnostic)
        table.Release();
    } else   // hitch
    for (size_t k = 0; k < instances.size() && n < scene.instanceCapacity; ++k) {
        // (the depth pre-pass hint counts for 8 frames: with the sun's cascades accumulated only every fourth frame, F4RHI_SUNCASCADES=15, the views that give it do not register every frame)
        if (scene.depthWritersOnly && !instances[k].glass && !instances[k].caster && !(instances[k].hints & (3u << 25)) && !(instances[k].depthHintAt && scene.frame + 1 - instances[k].depthHintAt <= 8)) continue;   // (glass has no depth pre-pass)
        if (geoCheck && !XfSane(instances[k].xf)) { ++g_geoRejected[3]; continue; }   // hitch-s1b: F4RHI_GEOCHECK (the same line is in scene_jobs.inl, FillChunk)
        auto it = scene.blas.find(instances[k].key);
        if (it == scene.blas.end()) continue;
        it->second.lastSeen = scene.frame;
        const float* xf = instances[k].xf; float s = xf[15];
        D3D12_RAYTRACING_INSTANCE_DESC d = {};   // filled here and copied in one go: the instance buffer is write-combined upload memory, and writing bit fields in place reads it back, which is slow
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) d.Transform[r][c] = (scene.transposeRotation ? xf[c * 4 + r] : xf[r * 4 + c]) * s;
            d.Transform[r][3] = xf[12 + r] - (scene.usePosAdjust ? a.posAdjust[r] : 0);
        }
        d.InstanceMask = instances[k].playerBody ? rtp::MASK_PLAYERBODY : instances[k].player ? rtp::MASK_PLAYER /* F4RHI_PIPBOYSHADOW: every ray but the player's own light's */ : instances[k].lod ? rtp::MASK_LOD /* F4RHI_LODCASTERS: sun shadow rays alone */ : 0xff; d.InstanceID = instances[k].id & 0xffffff; d.AccelerationStructure = it->second.address;   // the player's own body in first person: met only by rays that do not start on a first-person pixel (rt_common.hlsli)
        const bool lodCut = instances[k].lod && instances[k].alphaRef > 0;   // F4RHI_LODCASTERS_TREES=1: cut out by the LOD atlas copy, or not in the scene at all (never a solid sheet)
        if (lodCut) { if (!scene.instAt || !g_lodAlpha.ready.load(std::memory_order_relaxed) || it->second.attrBase == ~0u || !it->second.attrUv) { ++g_lodCutSkipped; continue; } d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE; }
        const UINT tile = instances[k].tile;
        if (tile && scene.cutouts && it->second.uvBase != ~0u && scene.tileReady[tile - 1] && scene.infoAt) {   // a cut-out: its triangles are tested against its texture
            const UINT across = kAtlasSize / kTileSize; UINT info[4] = { it->second.uvBase, ((tile - 1) % across * kTileSize) | ((tile - 1) / across * kTileSize) << 16, 0, it->second.uvPre ? 1u : 0u };
            memcpy(&info[2], &instances[k].alphaRef, 4); memcpy(scene.infoAt + (size_t)n * 4, info, sizeof info);
            d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE; ++cutNow;
        }
        if (instances[k].glass) { d.InstanceMask = 0x04; d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE; ++glassNow; }   // rtp::MASK_GLASS: only the rhi\rt shadow rays meet it (the older shaders trace with 0xfb)
        if (scene.instAt) {
            rtp::Instance rec = {}; rec.attrBase = it->second.attrBase; rec.tex = ~0u; rec.albedo[0] = rec.albedo[1] = rec.albedo[2] = rtAlbedo;
            if (instances[k].glass) { rec.flags = rtp::INST_GLASS; rec.alphaRef = instances[k].alphaRef; memcpy(rec.albedo, instances[k].tint, sizeof rec.albedo); }
            else if (lodCut) { rec.flags = rtp::INST_CUTOUT | rtp::INST_UV; rec.tex = 2; rec.alphaRef = instances[k].alphaRef; rec.albedo[0] = rec.albedo[1] = rec.albedo[2] = 1; rec.uvRect[2] = rec.uvRect[3] = 1; }   // the LOD atlas copy, whole
            else if (d.Flags & D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE) {   // a cut-out: the atlas (material texture 0) and its tile; without coordinates in the pool it stays solid
                if (it->second.attrBase != ~0u && it->second.attrUv) {
                    const float across = (float)(kAtlasSize / kTileSize), tx = (float)((tile - 1) % (kAtlasSize / kTileSize)), ty = (float)((tile - 1) / (kAtlasSize / kTileSize));
                    rec.flags = rtp::INST_CUTOUT | rtp::INST_UV | (it->second.attrPre ? rtp::INST_VALPHA : 0); rec.tex = 0; rec.alphaRef = instances[k].alphaRef; rec.albedo[0] = rec.albedo[1] = rec.albedo[2] = 1;
                    rec.uvRect[0] = tx / across; rec.uvRect[1] = ty / across; rec.uvRect[2] = rec.uvRect[3] = 1 / across;
                }
            } else if (it->second.attrUv) rec.flags = rtp::INST_UV;   // (the mesh carries coordinates although this instance is not cut out: the layout flag must still say so)
            if (!instances[k].glass) {   // indirect light: colour from the table, what the surface gives off, and whether its back is a surface too (shader flag 36)
                const SceneInstance& si = instances[k]; auto ready = [](UINT e) { return e && e <= kTableEntries && !scene.colorReady.empty() && scene.colorReady[e - 1]; };
                if (rec.tex == ~0u && ready(si.color)) { rec.tex = 1; rec.albedo[0] = rec.albedo[1] = rec.albedo[2] = 1; ++tableNow;
                    rec.uvRect[0] = ((si.color - 1) % kTableSize + 0.5f) / kTableSize; rec.uvRect[1] = ((si.color - 1) / kTableSize + 0.5f) / kTableSize; rec.uvRect[2] = rec.uvRect[3] = 0; }
                if (si.flags >> 36 & 1) rec.flags |= rtp::INST_TWOSIDED;
                if (rtEmissive > 0 && (si.emissive[0] > 0 || si.emissive[1] > 0 || si.emissive[2] > 0) && (!si.glow || ready(si.glow))) {   // (a glow map not in the table yet: dark until it is, rather than the whole surface alight)
                    for (int e = 0; e < 3; ++e) rec.emissive[e] = si.emissive[e] * rtEmissive;
                    if (si.glow) rec.glow = 1 + ((si.glow - 1) % kTableSize | (si.glow - 1) / kTableSize << 8);
                    if (EmissiveLit(si.id)) rec.flags |= rtp::INST_NOGLOW;   // F4RHI_EMISSIVE_LIGHTS: its light is in the lists
                    ++emitNow;
                }
            }
            if (transmit && !instances[k].glass) {   // thin things let a share of the light through (F4RHI_RTTRANSMIT)
                const SceneInstance& si = instances[k];
                // foliage: cut out by its texture, and either a tree material (shader flag 61) or one with back-light power
                const bool foliage = (rec.flags & rtp::INST_CUTOUT) && ((si.flags >> 61 & 1) || si.backLight > 0);
                // 2: a two-sided sheet with back-light power that is not cut out, and is not skin, a face or hair (flags 21, 10, 18).
                // It becomes a candidate surface for the ray queries; the older shaders (shaders\cutout.hlsli) read a record
                // for every such instance, so it gets one that says solid everywhere (threshold 0)
                const bool sheet = transmit == 2 && !d.Flags && scene.infoAt && si.backLight > 0 && (si.flags >> 36 & 1) && !(si.flags & (1ull << 10 | 1ull << 18 | 1ull << 21));
                if (sheet) { const UINT info[4] = { 0, 0, 0, 0 }; memcpy(scene.infoAt + (size_t)n * 4, info, sizeof info); d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE; }
                if (foliage || sheet) { rec.flags |= rtp::INST_THIN | (foliage ? rtp::INST_THIN_TRI : 0); rec.thin = RtTransmitStrength(); ++thinNow; }   // (foliage: a cut-out with coordinates, so its mesh went through MarkThin)
            }
            memcpy(&scene.instAt[n], &rec, sizeof rec);
        }
        memcpy(&scene.instanceAt[n++], &d, sizeof d);
    }
    scene.thinInstances = thinNow;
    scene.cutoutInstances = cutNow; scene.glassInstances = glassNow; scene.emissiveInstances = emitNow; scene.tableInstances = tableNow;
    g_sectionMs[2] += NowMs() - tSection; g_cost[4] += NowMs() - tSection; tSection = NowMs();
    hsBuild.To(hitch::kRtSkinned);   // hitch
    {   // skinned meshes: a bottom-level structure rebuilt in place from this frame's positions (already in world space)
        std::unique_ptr<LifeRead> burstLife; if (BurstOn()) burstLife.reset(new LifeRead);   // (before the lock, as the feed takes them)
        std::lock_guard<SceneLock> hold(scene.skinLock); UINT live = 0;
        for (auto it = scene.skinned.begin(); it != scene.skinned.end();) {
            SkinnedEntry& e = it->second; const auto skinKey = it->first;
            if (e.lastSeen + 300 < scene.frame) { scene.blasBytes -= e.blasSize; e.Drop(); it = scene.skinned.erase(it); continue; }
            ++it;
            if (e.lastSeen + 4 < scene.frame || e.world.empty() || !e.source) { if (!e.agedAt && e.lastSeen) e.agedAt = scene.frame; BurstSkinned(skinKey, e, 0); continue; }
            if (e.agedAt) { if (scene.frame - e.agedAt < 60) ++g_skinBlinks; e.agedAt = 0; }
            if (scene.depthWritersOnly && !(e.hints & (3u << 25)) && !(e.depthHintAt && scene.frame + 1 - e.depthHintAt <= 8)) { BurstSkinned(skinKey, e, 2); continue; }
            if (n >= scene.instanceCapacity) break;
            if (e.sourceChanged) { e.sourceChanged = false; scene.blasBytes -= e.blasSize; e.Drop(); e.blasSize = 0; e.builtVersion = ~0ull; }
            if (!e.blasVa || e.builtVersion != e.version) {
                UINT64 pb = e.world.size() * 4, ib = e.source->indices.size() * 2;
                const bool noRoom = up + Align(pb, 16) + Align(ib, 16) > kSceneUploadSize;
                if (noRoom && !(SceneFixOn() && e.blasVa && e.builtVersion != ~0ull)) continue;   // w3-tlas: with F4RHI_SCENEFIX a structure built before stays in with its last pose, as when the scratch space is full
                if (!noRoom) {   // w3-tlas
                D3D12_GPU_VIRTUAL_ADDRESS base = scene.upload->GetGPUVirtualAddress();
                D3D12_RAYTRACING_GEOMETRY_DESC geo = {}; geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES; geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
                geo.Triangles.VertexBuffer.StartAddress = base + up; geo.Triangles.VertexBuffer.StrideInBytes = 12; geo.Triangles.VertexCount = (UINT)(e.world.size() / 3); geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
                geo.Triangles.IndexBuffer = base + up + Align(pb, 16); geo.Triangles.IndexCount = (UINT)e.source->indices.size(); geo.Triangles.IndexFormat = DXGI_FORMAT_R16_UINT;
                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = {}; in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
                in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD | D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE; in.NumDescs = 1; in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; in.pGeometryDescs = &geo;
                static const bool noRefit = EnvIs("F4RHI_NOREFIT", "1"); bool refit = e.blasVa && e.builtVersion != ~0ull && e.updates < 120 && !noRefit;   // a new pose refits the structure; a full rebuild now and then keeps it tight
                if (!e.blasVa) {
                    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {}; rt.device->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
                    if (!info.ResultDataMaxSizeInBytes) continue;
                    if (BlasPool::On() && g_blasPool.Alloc(info.ResultDataMaxSizeInBytes, &e.pooled, &e.blasIn)) { e.inPool = true; e.blasVa = e.pooled.address; }
                    else { if (FAILED(Buffer12(info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, e.blas))) continue;
                           e.blasVa = e.blas->GetGPUVirtualAddress(); e.blasIn = e.blas.Get(); }
                    e.blasSize = info.ResultDataMaxSizeInBytes; e.scratchSize = Align((std::max)(info.ScratchDataSizeInBytes, info.UpdateScratchDataSizeInBytes), 256); /* hitch-s1d: a refit's scratch need is its own figure; nothing says it is the smaller one, and with F4RHI_BLASBATCH the builds of a list are not kept apart by barriers */ scene.blasBytes += e.blasSize;
                }
                if (sc + e.scratchSize > kSceneScratchSize) { if (e.builtVersion == ~0ull) continue; }   // no room to rebuild this frame: the last pose stays
                else {
                    memcpy(scene.uploadAt + up, e.world.data(), (size_t)pb); memcpy(scene.uploadAt + up + Align(pb, 16), e.source->indices.data(), (size_t)ib);
                    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC b = {}; b.Inputs = in;
                    if (refit) { b.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE; b.SourceAccelerationStructureData = e.blasVa; ++e.updates; ++scene.skinRefitted; }
                    else { e.updates = 0; ++scene.skinRebuilt; }
                    b.DestAccelerationStructureData = e.blasVa; b.ScratchAccelerationStructureData = scene.scratch->GetGPUVirtualAddress() + sc;
                    rt.list->BuildRaytracingAccelerationStructure(&b, 0, nullptr);
                    if (!scenejobs::BlasBatch()) {   // hitch: F4RHI_BLASBATCH
                    D3D12_RESOURCE_BARRIER u = {}; u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; u.UAV.pResource = e.blasIn; rt.list->ResourceBarrier(1, &u);
                    }
                    up += Align(pb, 16) + Align(ib, 16); sc += e.scratchSize; e.builtVersion = e.version;
                }
                }   // w3-tlas: !noRoom
            }
            D3D12_RAYTRACING_INSTANCE_DESC d = {};
            d.Transform[0][0] = d.Transform[1][1] = d.Transform[2][2] = 1;
            for (int r = 0; r < 3; ++r) d.Transform[r][3] = -(scene.usePosAdjust ? a.posAdjust[r] : 0);
            d.InstanceMask = !g_playerGeoms.empty() && g_playerGeoms.count(skinKey) ? rtp::MASK_PLAYERBODY : PipboyTagging() && PipboyOwn(skinKey, nullptr) ? rtp::MASK_PLAYER : 0xff; d.InstanceID = e.id & 0xffffff; d.AccelerationStructure = e.blasVa; ++live;
            if (SceneDiag() & 2) d.InstanceMask = 0;
            if (scene.instAt) { rtp::Instance rec = {}; rec.attrBase = rec.tex = ~0u; rec.albedo[0] = rec.albedo[1] = rec.albedo[2] = rtAlbedo; memcpy(&scene.instAt[n], &rec, sizeof rec); }   // no attributes: a hit is shaded as facing the ray
            memcpy(&scene.instanceAt[n++], &d, sizeof d); BurstSkinned(skinKey, e, 1);
        }
        scene.liveSkinned = live;
    }
    g_sectionMs[3] += NowMs() - tSection; g_cost[5] += NowMs() - tSection; tSection = NowMs();
    hsBuild.To(hitch::kRtTlas);   // hitch
    if (scenejobs::BlasBatch()) { D3D12_RESOURCE_BARRIER u = {}; u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; rt.list->ResourceBarrier(1, &u); }   // hitch: F4RHI_BLASBATCH, every bottom-level build of this list is finished before the top-level one reads them
    scene.liveInstances = n;
    if (SceneCheckOn()) { SceneCheck(n); if (!n) ++g_scCount[3]; }   // hitch-s1b: F4RHI_SCENECHECK   // w3-tlas: [3]
    if (n) {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = {}; in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        in.Flags = EnvIs("F4RHI_TLASTRACE", "0") ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;   // F4RHI_TLASTRACE=0: as before (docs/port/integration_switches.md)
        in.NumDescs = n; in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        in.InstanceDescs = scene.instanceBuffer->GetGPUVirtualAddress();
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {};
        rt.device->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
        bool ok = info.ResultDataMaxSizeInBytes != 0;
        if (ok && info.ResultDataMaxSizeInBytes > scene.tlasSize) {
            scene.tlasSize = info.ResultDataMaxSizeInBytes * 3 / 2; SceneRetire(scene.tlas);   // hitch: SceneRetire for Reset
            ok = SUCCEEDED(Buffer12(scene.tlasSize, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, scene.tlas));
            if (!ok) scene.tlasSize = 0;
        }
        if (ok && info.ScratchDataSizeInBytes > scene.tlasScratchSize) {
            scene.tlasScratchSize = info.ScratchDataSizeInBytes * 3 / 2; SceneRetire(scene.tlasScratch);   // hitch: SceneRetire for Reset
            ok = SUCCEEDED(Buffer12(scene.tlasScratchSize, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, scene.tlasScratch));
            if (!ok) scene.tlasScratchSize = 0;
        }
        if (ok) {
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC b = {}; b.Inputs = in;
            b.DestAccelerationStructureData = scene.tlas->GetGPUVirtualAddress(); b.ScratchAccelerationStructureData = scene.tlasScratch->GetGPUVirtualAddress();
            if (scene.tlasAsked) { scene.tlasAsked = false; D3D12_RESOURCE_BARRIER u[2] = {}; u[0].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; u[1].Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING; rt.list->ResourceBarrier(2, u); }   // this frame's g-buffer has read the one that is built over now (a UAV barrier alone does not hold draws and builds apart on every card: classic\objid\backs_test.cpp)
            rt.list->BuildRaytracingAccelerationStructure(&b, 0, nullptr);
            D3D12_RESOURCE_BARRIER u = {}; u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; u.UAV.pResource = scene.tlas.Get(); rt.list->ResourceBarrier(1, &u);
            scene.tlasAddress = scene.tlas->GetGPUVirtualAddress(); scene.tlasPresent = g_presentIndex; for (int i = 0; i < 3; ++i) scene.tlasFrom[i] = scene.usePosAdjust ? a.posAdjust[i] : 0;
        }
    }
    g_sectionMs[4] += NowMs() - tSection; g_cost[6] += NowMs() - tSection;
    hsBuild.To(hitch::kRtFree);   // hitch
    if (scenejobs::SweepMs() > 0) scenejobs::SweepStep();   // hitch: F4RHI_SWEEPMS, some of the listed structures freed each frame
    { static bool inWorld = false;   // a line for test scripts: the world (not the menu's few objects, not a loading screen) is being traced
      if (!inWorld && n >= 300) { inWorld = true; if (!g_worldInViewMs) g_worldInViewMs = NowMs(); Log("world: in view (%u objects in the ray tracing scene)", n); } else if (inWorld && n < 50) { inWorld = false; Log("world: out of view"); } }
    // meshes the game has not registered for a while are dropped (it may have freed them)
    if (scene.frame % 300 == 0 && !extcache::HoldExteriorBlas()) {
        LifeRead lifeSweep;   // hitch-s1b: for the flattened shapes below; taken before the scene's lock, as the feed takes them
        std::lock_guard<SceneLock> hold(scene.lock);
        if (scenejobs::SweepMs() > 0) scenejobs::SweepList(); else   // hitch: F4RHI_SWEEPMS, only listed here
        for (auto it = scene.blas.begin(); it != scene.blas.end();) {
            if (it->second.lastSeen + 600 < scene.frame) { hsBuild.Add(1, it->second.bytes); SceneRetire(it->second.blas); /* hitch */ scene.blasBytes -= it->second.bytes; g_blasPool.Free(it->second); UvFree(it->second.uvBase - it->second.uvPre, it->second.uvCount); AttrFree(it->second.attrBase - it->second.attrPre, it->second.attrCount); scene.known.erase(it->first); it = scene.blas.erase(it); } else ++it;
        }
        for (size_t k = 0; k < g_geoRetry.size();) {   // hitch-s1b: a mesh F4RHI_GEOCHECK refused may be asked for again
            if (g_geoRetry[k].first + 600 < scene.frame) { auto it = scene.known.find(g_geoRetry[k].second); if (it != scene.known.end() && it->second < 0) scene.known.erase(it); g_geoRetry[k] = g_geoRetry.back(); g_geoRetry.pop_back(); } else ++k;
        }
    }
    if (scene.frame % 300 == 150) {   // (in a frame of its own since 2026-12-27: with the sweep above up to 6 ms)
        LifeRead lifeSweep; std::lock_guard<SceneLock> hold(scene.lock);
        if (!extcache::HoldExteriorBlas()) {
            for (auto it = g_readback.begin(); it != g_readback.end();) { if (it->second->lastUsed + 900 < scene.frame && (it->second->ready || it->second->failed)) it = g_readback.erase(it); else ++it; }
        }
        // flattened merge-instanced shapes whose object is gone (freed, or its address given to something else) are let go
        for (auto it = g_merged.begin(); it != g_merged.end();) {
            if (scene.blas.find(it->second.key) == scene.blas.end() && (LifeDead(it->first) || !ShapeStill(it->first, it->second.vtable, it->second.verts))) { it = g_merged.erase(it); ++g_mergedStale; } else ++it;   // hitch-s1b: LifeDead; under lifeSweep
        }
    }
    scenejobs::FedAsk();   // F4RHI_FEEDLATE: the poses of the casters no view shows, on the feed's thread from here to the present
    g_sceneTopNow = n; g_sceneListedNow = scene.listedInstances;
    hsBuild.To(hitch::kRtPass);   // hitch
    if (logFrame) {   // hitch: was the same test written out
        scenejobs::LogLine(pending.size() - done);   // hitch
        { static long was[4] = {}; long now[4]; for (int i = 0; i < 4; ++i) now[i] = g_geoRejected[i].load();   // hitch-s1b
          if (GeoCheck() != 1 || now[0] || now[1] || now[2] || now[3]) Log("ray view: refused before any build (F4RHI_GEOCHECK=%d): meshes with a position that is not a number or out of range %ld, meshes of random positions %ld, skinned poses %ld (all three: so far); instances left out for their transform %.1f a frame since the last line", GeoCheck(), now[0], now[1], now[2], (now[3] - was[3]) / 600.0);
          memcpy(was, now, sizeof was);
          if (g_holdRefused.load()) Log("ray view: vertex or index buffers the game had already let go of when a read-back asked for them: %ld so far (not taken; before hitch-s1b each of these was a copy out of a destroyed resource)", g_holdRefused.load());
          if (SceneCheckOn()) { Log("scene check (F4RHI_SCENECHECK): %lld top-level builds checked, %ld violations", g_sceneChecks, g_sceneViolations.load());
              Log("scene check: in the last 600 frames: instance records naming a structure built in the same list %lld, naming a pool range given back in the same build or the one before and handed out again %lld (hypothesis A; 0 with F4RHI_SCENEFIX=1), naming a skinned structure never built %lld, builds that left no top-level structure %lld; the mask's inputs: camera entry changed %lld, projection changed by over 1 %% %lld, rendered rectangle changed %lld, the game's ratio at the mask not the frame's %lld; F4RHI_SCENEFIX %d: %zu pool ranges held back now, %llu so far",
                  g_scCount[0], g_scCount[1], g_scCount[2], g_scCount[3], g_scCount[4], g_scCount[5], g_scCount[6], g_scCount[7], (int)SceneFixOn(), g_blasPool.held.size(), (unsigned long long)g_blasPool.heldSoFar);
              memset(g_scCount, 0, sizeof g_scCount); } }
        char skips[400] = ""; size_t at = 0;
        for (int i = 0; i < SKIP_COUNT; ++i) at += snprintf(skips + at, sizeof skips - at, "%s %ld, ", kSkipNames[i], scene.skipped[i].exchange(0));
        char types[200] = ""; at = 0;
        for (int i = 0; i < 16; ++i) { long c = scene.typeSeen[i].exchange(0); if (c) at += snprintf(types + at, sizeof types - at, "%d: %ld, ", i, c); }
        Log("ray view: frame %llu: %u instances listed, %u in the top-level structure, %zu meshes (%.1f MB), %zu waiting; registrations since last line %ld",
            scene.frame, scene.listedInstances, n, scene.blas.size(), scene.blasBytes / 1048576.0, pending.size() - done, scene.seen.exchange(0));
        Log("ray view: skipped: %s", skips);
        if (BlasPool::On()) { size_t live = 0; UINT64 used = 0; for (auto& c : g_blasPool.chunks) if (c.buffer) { ++live; used += c.used; }
            Log("ray view: structure pool (F4RHI_BLASPOOL): %zu chunks of 64 MB holding %.1f MB in use, %zu free ranges; %llu structures placed and %llu freed so far, chunks made %llu, released %llu", live, used / 1048576.0, g_blasPool.bySize.size(), g_blasPool.allocs, g_blasPool.frees, g_blasPool.chunksMade, g_blasPool.chunksReleased); }
        { UINT freeUints = 0; for (auto& f : scene.uvFree) freeUints += f.second; size_t tiles, waiting; { std::lock_guard<SceneLock> hold(scene.lock); tiles = scene.tiles.size(); waiting = scene.tileRequests.size(); }
          Log("ray view: cut-outs %s: %ld instances in the structure, %zu textures (%ld tiles drawn, %ld not 2D, %zu waiting), registrations %ld (no texture view %ld), meshes with vertex alpha in the test %ld (%ld of their %ld triangles can never show and are left out), coordinate pool %.1f of %.1f MB used (most %.1f, meshes left without %ld), attribute pool %.1f of %.1f MB (most %.1f, left without %ld)",
              scene.cutouts ? "on" : "off", scene.cutoutInstances, tiles, scene.tilesDrawn, scene.tilesFailed, waiting, scene.cutoutSeen.exchange(0), scene.cutoutNoTexture.exchange(0), g_alphaMeshes.load(), g_culledTris.load(), g_alphaTris.load(), (kUvPoolUints - freeUints) / 262144.0, kUvPoolUints / 262144.0, g_uvPeak / 262144.0, g_uvLost, g_attrNow / 262144.0, kAttrPoolUints / 262144.0, g_attrPeak / 262144.0, g_attrLost); }
        Log("ray view: meshes read back from the GPU so far %ld (failed %ld), kept %zu", g_readbackDone.load(), g_readbackFailed.load(), g_readback.size());
        Log("ray view: scene build %.2f ms a frame on the CPU (%ld frames), whole shadow pass %.2f ms (%ld); flattened shapes kept %zu", g_buildCount ? g_buildMs / g_buildCount : 0.0, g_buildCount,
            g_maskCount ? g_maskMs / g_maskCount : 0.0, g_maskCount, g_merged.size());
        { long frames = g_buildCount ? g_buildCount : 1, meshes = scene.skinnedMeshes.exchange(0), verts = scene.skinnedVertices.exchange(0); long long us = scene.skinMicroseconds.exchange(0);
          Log("ray view: instances kept although no view registered them: %.1f a frame; left because a node above them is hidden %ld, because they are from the space before %ld (F4RHI_KEEPABOVE)", (double)scene.persisted / frames, g_aboveGone[1].exchange(0), g_aboveGone[0].exchange(0)); g_aboveSaid = 0; scene.persisted = 0; { static long long was; const long long k = g_moveKept.load(); if (k != was) Log("ray view: of them kept with a new transform because the object had only moved (F4RHI_MOVEKEEP): %lld since the last line", k - was); was = k; MovedKeepReport(); }
          { static unsigned long long was[2][7]; unsigned long long d[2][7]; for (int a = 0; a < 2; ++a) for (int b = 0; b < 7; ++b) { d[a][b] = g_dropWhy[a][b] - was[a][b]; was[a][b] = g_dropWhy[a][b]; }
            Log("ray view: instances that left the scene since the last line (casters the feed registered / others): not keepable %llu / %llu, beyond range %llu / %llu, object gone or replaced %llu / %llu, detached %llu / %llu, hidden %llu / %llu, other mesh %llu / %llu, moved %llu / %llu",
                d[1][0], d[0][0], d[1][1], d[0][1], d[1][2], d[0][2], d[1][3], d[0][3], d[1][4], d[0][4], d[1][5], d[0][5], d[1][6], d[0][6]); }
          Log("ray view: build parts, ms a frame: gather %.2f, new meshes %.2f, instances %.2f, skinned %.2f, top level %.2f", g_sectionMs[0] / frames, g_sectionMs[1] / frames, g_sectionMs[2] / frames, g_sectionMs[3] / frames, g_sectionMs[4] / frames);
          Log("ray view: skinned meshes in the scene %u; a frame: %.1f skinned (%.0f vertices, %.2f ms over the registering threads), %.1f not moved, %.1f structures rebuilt, %.1f refitted; dynamic shapes %.1f; posed again for a new frame before a build %.1f; failed %ld", scene.liveSkinned, (double)meshes / frames, (double)verts / frames, us / 1000.0 / frames,
              (double)scene.skinUnmoved.exchange(0) / frames, (double)scene.skinRebuilt.exchange(0) / frames, (double)scene.skinRefitted.exchange(0) / frames, (double)scene.skinDynamic.exchange(0) / frames, (double)g_poseAgain.exchange(0) / frames, scene.skinFailed.exchange(0));
          Log("ray view: bone matrices checked against the game's %ld, differing %ld (worst %.3f), bones with a per-axis scale %ld; bone translation mine less the game's %.2f %.2f %.2f", g_palChecked.exchange(0), g_palDiffer.exchange(0), g_palWorst, g_skinScaledBones.exchange(0), g_palShift[0], g_palShift[1], g_palShift[2]);
          if (g_palWorst > 0.05f) { Log("ray view:   worst bone, mine: %.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f", g_palSample[0], g_palSample[1], g_palSample[2], g_palSample[3], g_palSample[4], g_palSample[5], g_palSample[6], g_palSample[7], g_palSample[8], g_palSample[9], g_palSample[10], g_palSample[11]);
                                    Log("ray view:   worst bone, game: %.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f", g_palSample[12], g_palSample[13], g_palSample[14], g_palSample[15], g_palSample[16], g_palSample[17], g_palSample[18], g_palSample[19], g_palSample[20], g_palSample[21], g_palSample[22], g_palSample[23]); }
          g_palWorst = 0;
          for (double& m : g_sectionMs) m = 0; }
        g_buildMs = g_maskMs = 0; g_buildCount = g_maskCount = 0;
        if (SceneReports() || !jobs) {   // the largest objects that only the shadow-map views registered
            std::vector<const SceneInstance*> only; for (auto& i : instances) if (i.mainSeen + 8 < scene.frame) only.push_back(&i);
            std::sort(only.begin(), only.end(), [](const SceneInstance* x, const SceneInstance* y) { return x->radius * x->xf[15] > y->radius * y->xf[15]; });
            Log("ray view: %zu of %zu instances come from shadow-map views only; the largest:", only.size(), instances.size());
            if (EnvIs("F4RHI_DUMP", "1") && scene.frame >= 3000) {   // every instance, for looking up an ID read from the caster ID view
                char path[MAX_PATH]; HMODULE self = nullptr; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&RayViewBuild, &self); GetModuleFileNameA(self, path, MAX_PATH); char* slash = strrchr(path, '\\'); if (slash) strcpy(slash + 1, "f4rhi_instances.txt");
                if (FILE* f = fopen(path, "w")) {
                    for (auto& i : instances) fprintf(f, "%06x main %d hints %08x flags %016llx type %d radius %.0f scale %.2f vertices %u indices %u at %.0f %.0f %.0f shape %p\n", i.id & 0xffffff, (int)(i.mainSeen + 8 >= scene.frame), i.hints, i.flags,
                        (int)i.type, i.radius, i.xf[15], i.key.vertices, i.key.indices, i.xf[12] - a.posAdjust[0], i.xf[13] - a.posAdjust[1], i.xf[14] - a.posAdjust[2], i.key.shape);
                    fclose(f);
                }
            }
            for (size_t k = 0; k < only.size() && k < 14; ++k) { const SceneInstance* i = only[k];
                Log("ray view:   flags %016llx type %d, radius %.0f x scale %.2f, %u vertices, %u indices, from the camera %.0f %.0f %.0f, id %06x", i->flags, (int)i->type, i->radius, i->xf[15], i->key.vertices, i->key.indices,
                    i->xf[12] - a.posAdjust[0], i->xf[13] - a.posAdjust[1], i->xf[14] - a.posAdjust[2], i->id & 0xffffff); }
        }
        { char modes[400] = ""; size_t m = 0; for (int i = 0; i < 40; ++i) { long a = scene.modeSeen[i].exchange(0), b = scene.modeTaken[i].exchange(0); if (a) m += snprintf(modes + m, sizeof modes - m, "%d: %ld (%ld taken), ", i, a, b); }
          Log("ray view: registrations by render mode: %s", modes); }
        Log("ray view: merge-instanced shapes flattened so far %ld (%lld triangles), failed %ld, dropped because the address was reused %ld; registrations from shadow-map views %ld", g_mergedShapes.load(), g_mergedTriangles.load(), g_mergedFailed.load(), g_mergedStale.load(), scene.shadowSeen.exchange(0));
        char hintsLine[400] = ""; at = 0;
        for (int i = 0; i < 32; ++i) { long c = scene.hintSeen[i].exchange(0); if (c) at += snprintf(hintsLine + at, sizeof hintsLine - at, "%d: %ld, ", i, c); }
        Log("ray view: accumulation hints on main-accumulator geometry: %s accepted without a depth pre-pass hint: %ld; depth writers only: %d", hintsLine, scene.acceptedWithoutDepthHint.exchange(0), (int)scene.depthWritersOnly);
        Log("ray view: frames between registrations of the same geometry: 1: %ld, 2: %ld, 3-4: %ld, 5-8: %ld, more: %ld", scene.gapSeen[0].exchange(0), scene.gapSeen[1].exchange(0), scene.gapSeen[2].exchange(0), scene.gapSeen[3].exchange(0), scene.gapSeen[4].exchange(0));
        Log("ray view: main-accumulator geometry types: %s", types);
        std::lock_guard<SceneLock> hold(scene.lock);
        for (int i = 0; i < scene.accumulatorCount; ++i) Log("ray view: accumulator %p mode %u: %llu registrations", scene.accumulators[i].p, scene.accumulators[i].mode, scene.accumulators[i].count);
        scene.accumulatorCount = 0;
    }
}

// The scene is empty in the first frames after a loading screen: nothing has been drawn yet, and `scene.tlasAddress` is 0. A ray
// traced against address 0 hits nothing on an NVIDIA card; a Radeon RX 9070 XT stops (0x887a0006, issues 14 and 17: the sun shafts,
// the only pass that also traces where the sky is, on their first frame). So no pass traces then. What the scene build put into the
// list is still run.
static bool RayViewEmpty(const char* who)
{
    if (scene.tlasAddress) return false;
    static int said = 0; if (said < 8) { ++said; Log("%s: nothing is in the ray tracing scene yet, no ray is traced in this frame (present %llu)", who, (unsigned long long)g_presentIndex); }
    g_gpuTime.Resolve(g.list.Get()); HRESULT hr = g.list->Close(); if (FAILED(hr)) { Log("%s: list Close -> 0x%08lx", who, hr); return true; }
    ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists);
    const UINT64 drawn = ++g.fenceValue; subq::Signal(g.queue.Get(), g.fence12.Get(), drawn); dv.lastSubmitted = drawn; g_gpuTime.Submitted(drawn);
    return true;
}

static void RayViewBind(const RayViewArgs& a)
{
    float c[24]; memcpy(c, a.clipToWorld, 64); c[16] = (float)RenderW(); c[17] = (float)RenderH(); UINT mode = (UINT)a.shadows; memcpy(&c[18], &mode, 4); c[19] = a.bias;
    c[20] = a.toSun[0]; c[21] = a.toSun[1]; c[22] = a.toSun[2]; c[23] = a.depthMin;
    g.list->SetPipelineState(scene.pso.Get()); g.list->SetGraphicsRootSignature(scene.root.Get());
    g.list->SetGraphicsRootDescriptorTable(0, dv.srvHeap->GetGPUDescriptorHandleForHeapStart());
    g.list->SetGraphicsRootShaderResourceView(1, scene.tlasAddress);
    g.list->SetGraphicsRoot32BitConstants(2, 24, c, 0);
    CutoutsBind(3);
}

static bool Invert4(const double* m, double* out)   // Gauss-Jordan, row-major 4x4
{
    double a[4][8];
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int i = 0; i < 4; ++i) {
        int best = i; for (int r = i + 1; r < 4; ++r) if (fabs(a[r][i]) > fabs(a[best][i])) best = r;
        if (fabs(a[best][i]) < 1e-12) return false;
        if (best != i) for (int c = 0; c < 8; ++c) std::swap(a[i][c], a[best][c]);
        double d = a[i][i]; for (int c = 0; c < 8; ++c) a[i][c] /= d;
        for (int r = 0; r < 4; ++r) if (r != i) { double f = a[r][i]; for (int c = 0; c < 8; ++c) a[r][c] -= f * a[i][c]; }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r][c + 4];
    return true;
}

// The game's view-projection matrix -> the matrix the shader uses to go from clip space back to (camera-relative) world
// space, as world = M * clip with M in row-major order. Whether the game's matrix is meant for row or column vectors is
// decided here: the right reading sends the middle of the screen along the game's own view direction.
// Returns 0 when neither reading does, else 1 (as stored) or 2 (transposed), with the agreement in *match.
static int ClipToWorld(const float* viewProj, const float* viewDir, float* out, double* match)
{
    // The reading is a property of the game, not of the frame: once one frame has told the two apart (one reading agrees,
    // the other does not) it is kept. Asked every frame, a camera along a world axis (facing 0, 90, 180 or 270 with pitch 0)
    // makes both readings agree to within rounding, and the transposed matrix then won on some frames: every traced pass
    // of that frame started its rays from wrong places (a sun shadow over the whole street that came and went, 2026-12-25).
    static std::atomic<int> known{ 0 }; static std::atomic<long long> saved{ 0 }; double dots[3] = { 0, -2, -2 }; float outs[3][16];
    int best = 0; double bestDot = 0.9;
    for (int reading = 1; reading <= 2; ++reading) {
        double m[16], inv[16];
        for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) m[r * 4 + c] = reading == 1 ? viewProj[r * 4 + c] : viewProj[c * 4 + r];
        if (!Invert4(m, inv)) continue;
        double p[2][3]; bool finite = true;
        for (int k = 0; k < 2; ++k) {   // clip (0, 0, k, 1)
            double w = inv[12 + 2] * k + inv[12 + 3];
            if (fabs(w) < 1e-20) finite = false;
            for (int r = 0; r < 3; ++r) p[k][r] = (inv[r * 4 + 2] * k + inv[r * 4 + 3]) / w;
        }
        if (!finite) continue;
        double d[3] = { p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2] }, len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        double vl = sqrt((double)viewDir[0] * viewDir[0] + (double)viewDir[1] * viewDir[1] + (double)viewDir[2] * viewDir[2]);
        if (!(len > 0) || !(vl > 0)) continue;
        double dot = (d[0] * viewDir[0] + d[1] * viewDir[1] + d[2] * viewDir[2]) / (len * vl);
        dots[reading] = dot; for (int i = 0; i < 16; ++i) outs[reading][i] = (float)inv[i];
        if (dot > bestDot) { bestDot = dot; best = reading; for (int i = 0; i < 16; ++i) out[i] = (float)inv[i]; }
    }
    { int k = known.load(std::memory_order_relaxed);
      if (!k && best && dots[3 - best] < 0.9) { known = k = best; Log("camera: the game's view-projection matrix is read %s from now on (agreement %.5f against %.5f for the other reading)", best == 1 ? "as stored" : "transposed", dots[best], dots[3 - best]); }
      // (a game whose first pictures all look along a world axis - "coc" sets the player down facing exactly north - has not told
      //  the two apart yet, and the readings won in turn: the sun's shadows of the whole picture were others in every frame. Every
      //  log so far says "transposed": that until a frame decides)
      const bool open = !k && dots[1] > 0.9 && dots[2] > 0.9; if (open) k = 2;
      if (k && dots[k] > 0.9 && best != k) { best = k; bestDot = dots[k]; memcpy(out, outs[k], sizeof outs[k]); const long long n = ++saved; if (n <= 3 || n % 2000 == 0) Log("camera: a frame's matrix agreed better in the other reading (%.7f against %.7f); the known reading was kept (%lld such frames so far)", dots[3 - k], dots[k], n); } }
    if (match) *match = best ? bestDot : 0;
    return best;
}

static UINT64 Submit12()
{
    ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists);
    UINT64 v = ++g.fenceValue; subq::Signal(g.queue.Get(), g.fence12.Get(), v); dv.lastSubmitted = v; return v;
}

static int rtStep = 0;
static HRESULT RayTestSetup()
{
    HRESULT hr; ComPtr<ID3DBlob> vs, sig, err;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {};
    if (FAILED(g.device12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5)) || o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) return E_NOINTERFACE;
    if ((rtStep = 1) && FAILED(hr = g.device12.As(&rt.device)) || (rtStep = 2) && FAILED(hr = g.list.As(&rt.list))) return hr;
    // the scene: one triangle around the middle of the screen, at z = 0
    static const float tri[9] = { -0.5f, -0.5f, 0, 0.5f, -0.5f, 0, 0, 0.5f, 0 };
    if ((rtStep = 3) && FAILED(hr = Upload12(tri, sizeof tri, rt.testVb))) return hr;
    ComPtr<ID3D12Resource> scratch[2];
    WaitForD3D12(dv.lastSubmitted); g.allocator->Reset(); subq::BeforeReset(g.list.Get()); g.list->Reset(g.allocator.Get(), nullptr);
    if ((rtStep = 4) && FAILED(hr = BuildBlas(rt.testVb->GetGPUVirtualAddress(), 12, 3, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, DXGI_FORMAT_UNKNOWN, rt.testBlas, scratch[0]))) { g.list->Close(); return hr; }
    D3D12_RAYTRACING_INSTANCE_DESC inst = {}; inst.Transform[0][0] = inst.Transform[1][1] = inst.Transform[2][2] = 1; inst.InstanceMask = 0xff;
    inst.AccelerationStructure = rt.testBlas->GetGPUVirtualAddress();
    if ((rtStep = 5) && FAILED(hr = Upload12(&inst, sizeof inst, rt.testInstances))) { g.list->Close(); return hr; }
    if ((rtStep = 6) && FAILED(hr = BuildTlas(rt.testInstances->GetGPUVirtualAddress(), 1, rt.testTlas, scratch[1]))) { g.list->Close(); return hr; }
    if ((rtStep = 7) && FAILED(hr = g.list->Close())) return hr;
    WaitForD3D12(Submit12());   // the scratch buffers go away after this
    // the pass: a screen triangle whose pixel shader traces one ray per pixel
    if ((rtStep = 8) && FAILED(hr = D3DCompile(kDepthViewShader, sizeof kDepthViewShader - 1, "raytest", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, &err))) return hr;
    D3D12_ROOT_PARAMETER param[2] = {}; param[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; param[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    param[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; param[1].Constants.Num32BitValues = 2; param[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rs = {}; rs.NumParameters = 2; rs.pParameters = param;
    if ((rtStep = 9) && FAILED(hr = D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) return hr;
    if ((rtStep = 10) && FAILED(hr = g.device12->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rt.root)))) return hr;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {};
    p.pRootSignature = rt.root.Get(); p.VS = { kRayTestVs, sizeof kRayTestVs }; p.PS = { kRayTestPs, sizeof kRayTestPs };
    p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; p.SampleMask = ~0u;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; p.NumRenderTargets = 1; p.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM; p.SampleDesc.Count = 1;
    if ((rtStep = 11) && FAILED(hr = g.device12->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&rt.pso)))) return hr;
    D3D12_DESCRIPTOR_HEAP_DESC h = {}; h.NumDescriptors = 1; h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    return g.device12->CreateDescriptorHeap(&h, IID_PPV_ARGS(&rt.rtvHeap));
}

// Draws the ray tracing test picture into `backBuffer`: the triangle in blue-green where rays hit, dark red elsewhere.
static int RayTestDraw(ID3D11Texture2D* backBuffer)
{
    if (!Bridged() || !backBuffer) return 0;
    HRESULT hr;
    if (!rt.tried) { rt.tried = true; hr = RayTestSetup(); rt.ok = SUCCEEDED(hr); Log("ray test: acceleration structures and ray query pass -> 0x%08lx (last step %d)", hr, rtStep); LogD3D12Messages(); }
    if (!rt.ok) return 0;
    D3D11_TEXTURE2D_DESC bd; backBuffer->GetDesc(&bd);
    if (bd.Format != DXGI_FORMAT_R8G8B8A8_UNORM) return 0;
    if (bd.Width != rt.width || bd.Height != rt.height) {
        WaitForD3D12(dv.lastSubmitted); rt.out11.Reset(); rt.out12.Reset();
        if (FAILED(hr = CreateSharedTexture(bd, rt.out11, rt.out12))) { Log("ray test: shared output -> 0x%08lx", hr); rt.ok = false; return 0; }
        g.device12->CreateRenderTargetView(rt.out12.Get(), nullptr, rt.rtvHeap->GetCPUDescriptorHandleForHeapStart());
        rt.width = bd.Width; rt.height = bd.Height;
    }
    WaitForD3D12(dv.lastSubmitted); g.allocator->Reset(); subq::BeforeReset(g.list.Get()); g.list->Reset(g.allocator.Get(), rt.pso.Get());
    Transition(rt.out12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_VIEWPORT vp = { 0, 0, (float)rt.width, (float)rt.height, 0, 1 }; D3D12_RECT sc = { 0, 0, (LONG)rt.width, (LONG)rt.height };
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rt.rtvHeap->GetCPUDescriptorHandleForHeapStart(); float size[2] = { (float)rt.width, (float)rt.height };
    g.list->SetGraphicsRootSignature(rt.root.Get()); g.list->SetGraphicsRootShaderResourceView(0, rt.testTlas->GetGPUVirtualAddress());
    g.list->SetGraphicsRoot32BitConstants(1, 2, size, 0);
    g.list->RSSetViewports(1, &vp); g.list->RSSetScissorRects(1, &sc); g.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    g.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); g.list->DrawInstanced(3, 1, 0, 0);
    Transition(rt.out12.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
    if (FAILED(hr = g.list->Close())) { Log("ray test: list Close -> 0x%08lx", hr); rt.ok = false; return 0; }
    UINT64 drawn = Submit12();
    Wait11(drawn);
    g.context11->CopyResource(backBuffer, rt.out11.Get());
    if (FAILED(hr = g.device12->GetDeviceRemovedReason())) { Log("ray test: Direct3D 12 device lost, 0x%08lx", hr); rt.ok = false; return 0; }
    return 1;
}

extern "C" {

// For the test program: the ray tracing test picture.
__declspec(dllexport) int __stdcall F4RHI_RayTest(ID3D11Texture2D* backBuffer) { return RayTestDraw(backBuffer); }

// Algae mats for F4RHI_WAVES (docs\port\water.md). The game lays them as two flat shapes, a film just under the water and twigs
// just over it, cut out along an oily pattern. With the waves on both lie kMatSink lower, so that the water's shader draws
// all of it and can carry it with the waves, and the film's cut is as good as closed. Told by the material file's name. A shape
// whose height the game has set again is met with that height and moved again; the waves off: everything back.
static std::atomic<bool> g_wavesOn{ false };
struct MatShape { float own, now; unsigned char ref; };
static bool IsMat(const char* geo, bool& film)
{
    __try {
        const char* prop = *(const char* const*)(geo + 0x138); if (!prop) return false;
        const char* entry = *(const char* const*)(prop + 0x10); if (!entry) return false;
        // one answer a name entry; asked again every 512 frames, since an entry's memory can come to hold another name
        struct Known { const char* entry; UINT64 epoch; int is; }; static thread_local Known known[1024];
        Known& k = known[((uintptr_t)entry >> 4) & 1023]; const UINT64 epoch = (g_presentIndex >> 9) + 1;
        if (k.entry != entry || k.epoch != epoch) {
            char s[128]; size_t i = 0; for (; i + 1 < sizeof s && entry[0x18 + i]; ++i) s[i] = (char)tolower((unsigned char)entry[0x18 + i]); s[i] = 0;
            k.is = strstr(s, "marshscumlit") ? 2 : strstr(s, "marshhighground01_scum") ? 1 : 0; k.entry = entry; k.epoch = epoch;
        }
        film = k.is == 2; return k.is != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void PlaceMat(char* geo, bool film, MatShape& m, bool fresh, bool on)
{
    __try {
        float& z = *(float*)(geo + 0xa8); char* alpha = *(char**)(geo + 0x130);      // world place; NiAlphaProperty, threshold +0x2a
        if (fresh || z != m.now) { m.own = z; if (alpha && *(unsigned char*)(alpha + 0x2a) > 3) m.ref = *(unsigned char*)(alpha + 0x2a); }
        const float to = on ? m.own - 4.0f : m.own;
        if (z != to) { float& before = *(float*)(geo + 0xf8); if (before == z) before = to; *(float*)(geo + 0xb8) += to - z; z = to; }   // last frame's place, the bound
        m.now = z;
        if (film && alpha && m.ref) *(unsigned char*)(alpha + 0x2a) = on ? 3 : m.ref;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void AlgaeMat(char* geo)
{
    static std::atomic<bool> ever{ false }; const bool on = g_wavesOn.load(std::memory_order_relaxed);
    if (!on && !ever.load(std::memory_order_relaxed)) return;
    bool film = false; if (!IsMat(geo, film)) return;
    static std::mutex lock; static std::unordered_map<const void*, MatShape> mats; std::lock_guard<std::mutex> hold(lock);
    ever = true; if (mats.size() > 500000) return;      // (never cleared: a shape still sunk would be sunk again; addresses are used again, so it stays small)
    auto got = mats.try_emplace(geo, MatShape{}); PlaceMat(geo, film, got.first->second, got.second, on);
    static UINT64 said = 0; if (got.second && (mats.size() == 1 || g_presentIndex > said + 3000)) { said = g_presentIndex; Log("water: %zu algae shapes met (last: %s, height %.1f, now %.1f, cut-out threshold was %u)", mats.size(), film ? "film" : "twigs", got.first->second.own, got.first->second.now, got.first->second.ref); }
}

// Called by the game for every geometry registered for drawing (hook in BSShaderAccumulator::RegisterObject_Standard), on
// several threads. Does nothing unless the ray view is on.
__declspec(dllexport) void __cdecl F4RHI_Geometry(void* accumulator, void* geometry, void* mainAccumulator, unsigned int renderMode, int mergeInstanced, unsigned int hintMask)
{
    if (geometry) AlgaeMat(static_cast<char*>(geometry));
    if (!scene.on.load(std::memory_order_relaxed) || !geometry) return;
    scenejobs::FeedFirstRegistration();   // hitch: F4RHI_CASTER_THREAD, the frame's first registration starts the feed's scan
    hitch::Scope hsReg(hitch::kRtRegister);   // hitch
    static std::atomic<bool> said{ false };
    if (!said.exchange(true)) Log("F4RHI_Geometry: first call with the ray view on (accumulator %p, main %p, mode %u)", accumulator, mainAccumulator, renderMode);
    if (scenejobs::RegLater(accumulator, geometry, mainAccumulator, renderMode, mergeInstanced, hintMask)) return;   // F4RHI_SCENEDEFER
    SceneGeometry(accumulator, geometry, mainAccumulator, renderMode, mergeInstanced, hintMask);
}

// For the test program: the ray view with a one-triangle scene at z = 0.5 and a camera of the caller's own.
__declspec(dllexport) int __stdcall F4RHI_RayView(ID3D11Texture2D* depth, ID3D11Texture2D* backBuffer, const float* viewProj, const float* viewDir)
{
    static const float tri[9] = { -0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, 0, 0.5f, 0.5f }; static const unsigned short idx[3] = { 0, 1, 2 };
    static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };   // rotation rows, then translation 0 0 0 and scale 1
    MeshKey key = { tri, tri, 3, 3 };
    SceneAdd(key, DXGI_FORMAT_R32G32B32_FLOAT, 12, reinterpret_cast<const unsigned char*>(tri), idx, identity);
    RayViewArgs a = {};
    if (!ClipToWorld(viewProj, viewDir, a.clipToWorld, nullptr)) return 0;
    return DepthViewDraw(depth, backBuffer, 4, nullptr, nullptr, &a);
}

// For the test program: the sun shadow mask multiplied into a render target of the caller's own (same one-triangle scene).
__declspec(dllexport) int __stdcall F4RHI_SunMaskTest(ID3D11Texture2D* depth, ID3D11RenderTargetView* target, const float* viewProj, const float* viewDir, const float* toSun)
{
    static const float tri[9] = { -0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, 0, 0.5f, 0.5f }; static const unsigned short idx[3] = { 0, 1, 2 };
    static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    MeshKey key = { tri, tri, 3, 3 };
    SceneAdd(key, DXGI_FORMAT_R32G32B32_FLOAT, 12, reinterpret_cast<const unsigned char*>(tri), idx, identity);
    RayViewArgs a = {}; a.shadows = 2; a.bias = 0.001f; memcpy(a.toSun, toSun, sizeof a.toSun);
    if (!ClipToWorld(viewProj, viewDir, a.clipToWorld, nullptr)) return 0;
    ApplyTargets t = {}; t.rtv[0] = target; t.count = 1;
    return DepthViewDraw(depth, nullptr, 4, nullptr, nullptr, &a, &t);
}

// For the test program: the sun shadow view with the same one-triangle scene; toSun is the direction from a surface to the sun.
__declspec(dllexport) int __stdcall F4RHI_SunView(ID3D11Texture2D* depth, ID3D11Texture2D* backBuffer, const float* viewProj, const float* viewDir, const float* toSun)
{
    static const float tri[9] = { -0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, 0, 0.5f, 0.5f }; static const unsigned short idx[3] = { 0, 1, 2 };
    static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    MeshKey key = { tri, tri, 3, 3 };
    SceneAdd(key, DXGI_FORMAT_R32G32B32_FLOAT, 12, reinterpret_cast<const unsigned char*>(tri), idx, identity);
    RayViewArgs a = {}; a.shadows = 1; a.bias = 0.001f; memcpy(a.toSun, toSun, sizeof a.toSun);
    if (!ClipToWorld(viewProj, viewDir, a.clipToWorld, nullptr)) return 0;
    return DepthViewDraw(depth, backBuffer, 4, nullptr, nullptr, &a);
}

// For the test program: the sun shadow view with a square at z = 0.5 whose texture cuts it out (texture coordinate u runs
// left to right over it).
__declspec(dllexport) int __stdcall F4RHI_CutoutView(ID3D11Texture2D* depth, ID3D11Texture2D* backBuffer, const float* viewProj, const float* viewDir, const float* toSun, ID3D11ShaderResourceView* texture)
{
    static const float quad[12] = { -0.9f, -0.9f, 0.5f, 0.9f, -0.9f, 0.5f, 0.9f, 0.9f, 0.5f, -0.9f, 0.9f, 0.5f }; static const unsigned short idx[6] = { 0, 1, 2, 0, 2, 3 };
    static const UINT uv[4] = { 0, 0x3c00, 0x3c003c00, 0x3c000000 };   // halves: (0,0) (1,0) (1,1) (0,1)
    static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    MeshKey key = { quad, quad, 4, 6 };
    {
        std::lock_guard<SceneLock> hold(scene.lock);
        if (scene.known.find(key) == scene.known.end()) {
            scene.known[key] = 1;
            MeshCpu m; m.key = key; m.format = DXGI_FORMAT_R32G32B32_FLOAT; m.stride = 12; m.positions.assign((const unsigned char*)quad, (const unsigned char*)quad + sizeof quad); m.indices.assign(idx, idx + 6);
            for (unsigned short i : idx) m.triUv.push_back(uv[i]);
            scene.pending.push_back(std::move(m));
        }
        t_touch.tile = TileFor(texture, texture, nullptr); t_touch.alphaRef = 0.5f;
        SceneTouch(quad, key, identity, 1u << 25); t_touch.tile = 0;
    }
    RayViewArgs a = {}; a.shadows = 1; a.bias = 0.001f; memcpy(a.toSun, toSun, sizeof a.toSun);
    if (!ClipToWorld(viewProj, viewDir, a.clipToWorld, nullptr)) return 0;
    return DepthViewDraw(depth, backBuffer, 4, nullptr, nullptr, &a);
}

// For the test program: the depth view on textures of the caller's own.
__declspec(dllexport) int __stdcall F4RHI_DepthView(ID3D11Texture2D* depth, ID3D11Texture2D* backBuffer) { return DepthViewDraw(depth, backBuffer); }
__declspec(dllexport) int __stdcall F4RHI_GBufferView(int mode, ID3D11Texture2D* depth, ID3D11Texture2D* normals, ID3D11Texture2D* motion, ID3D11Texture2D* backBuffer) { return DepthViewDraw(depth, backBuffer, mode, normals, motion); }

// Called by the game once a frame, just before it presents (hook in FUN_141d0b670). The arguments are the game's
// BSGraphics::RendererData and RenderTargetManager. Numpad 1 toggles the depth view.
static int HoldSettingOn(char* setting, const char* expected);
static int g_cameraSource = 0;
static std::atomic<bool> g_ambientOcclusion{ false };   // ray-traced ambient occlusion on the game's ambient light (numpad /, or F4RHI_AO=1)
static std::atomic<bool> g_localShadows{ false };   // ray-traced shadows for local lights (numpad *, or F4RHI_LOCAL=1)
static std::atomic<bool> g_sunShadows{ false };   // ray-traced sun shadows in the game's lighting (numpad 5, or F4RHI_SHADOWS=1)
// Saves the picture the Direct3D 12 pass just drew, at a quarter of its size, as a BMP beside the DLL (f4rhi_shots\).
// The player reference's angles (radians, +0xc0) and position (+0xd0), 8 floats; player singleton *(0x145aa4388).
static bool ReadPlayerPlace(float* out)
{
    __try { const char* player = *reinterpret_cast<const char* const*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x5aa4388)); if (!player) return false; memcpy(out, player + 0xc0, 32); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// >>> F4RHI_HDR hunk 1 of 6: HDR output (docs/port/hdr_output.md; rhi/hdr/hdr_out.inl, included further down)
static ID3D11Texture2D* HdrOutShotSource(ID3D11Texture2D* source, const char* prefix, int number); static void HdrOutConsole(const char* arg);
// <<< F4RHI_HDR
// F4RHI_MASKSHOT=1 (a diagnostic, off by default): at each "shot NAME" of the console list the sun's mask target as the
// frame left it (the game's light target, R11G11B10 float; red x 255 as grey, every fourth pixel) goes to
// f4rhi_shots\mask_NAME.bmp, and its mean over the rendered rectangle to the log. Tells a dark mask from a mask not used.
static void MaskShot(const game::RendererData* rd, const void* renderTargetManager, const char* name)
{
    static int on = -1; if (on < 0) on = EnvIs("F4RHI_MASKSHOT", "1") ? 1 : 0; if (!on || !rd || !renderTargetManager) return;
    const UINT* rtIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds);
    for (int which = 0; which < 2; ++which) {
        const UINT a = rtIds[33 + which]; if (a >= 101 || !rd->renderTargets[a].texture) continue;
        ID3D11Texture2D* source = rd->renderTargets[a].texture; D3D11_TEXTURE2D_DESC d; source->GetDesc(&d); if (d.Format != DXGI_FORMAT_R11G11B10_FLOAT || d.SampleDesc.Count != 1) { Log("mask shot %s: target %d has format %d, not read", name, which, (int)d.Format); continue; }
        ComPtr<ID3D11Device> device; source->GetDevice(&device); ComPtr<ID3D11DeviceContext> context; if (device) device->GetImmediateContext(&context); if (!context) continue;
        D3D11_TEXTURE2D_DESC sd = d; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; sd.MiscFlags = 0; sd.MipLevels = 1; sd.ArraySize = 1;
        ComPtr<ID3D11Texture2D> staging; if (FAILED(device->CreateTexture2D(&sd, nullptr, &staging))) { Log("mask shot %s: no staging texture", name); continue; }
        context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, nullptr);
        D3D11_MAPPED_SUBRESOURCE m = {}; if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) { Log("mask shot %s: the staging texture could not be read", name); continue; }
        const UINT step = 4, w = d.Width / step, h = d.Height / step; std::vector<unsigned char> px((size_t)w * h * 3); double sum = 0; unsigned long long n = 0;
        const UINT rw = Drawn(d.Width, g_renderRatio[0]), rh = Drawn(d.Height, g_renderRatio[1]);
        for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x) {
            const UINT v = *(const UINT*)((const unsigned char*)m.pData + (size_t)(y * step) * m.RowPitch + (size_t)(x * step) * 4);
            const UINT r11 = v & 0x7ff, e = r11 >> 6, mant = r11 & 63; const float red = e == 0 ? mant / 64.0f / 16384.0f : e == 31 ? 65504.0f : (1 + mant / 64.0f) * powf(2.0f, (float)e - 15);
            const UINT g11 = (v >> 11) & 0x7ff, ge = g11 >> 6, gm = g11 & 63; const float green = ge == 0 ? gm / 64.0f / 16384.0f : ge == 31 ? 65504.0f : (1 + gm / 64.0f) * powf(2.0f, (float)ge - 15);
            const unsigned char c = (unsigned char)(red >= 1 ? 255 : red <= 0 ? 0 : red * 255), c2 = (unsigned char)(green >= 1 ? 255 : green <= 0 ? 0 : green * 255);
            unsigned char* o = &px[((size_t)(h - 1 - y) * w + x) * 3]; o[0] = c; o[1] = c2; o[2] = c;
            if (x * step < rw && y * step < rh) { sum += red > 1 ? 1 : red; ++n; }
        }
        context->Unmap(staging.Get(), 0);
        char path[MAX_PATH]; sprintf_s(path, "f4rhi_shots\\mask%d_%s.bmp", which, name); CreateDirectoryA("f4rhi_shots", nullptr);
        FILE* f = nullptr; if (!fopen_s(&f, path, "wb") && f) {
            const UINT row = (w * 3 + 3) & ~3u; BITMAPFILEHEADER fh = {}; BITMAPINFOHEADER ih = {}; fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + row * h;
            ih.biSize = sizeof ih; ih.biWidth = (LONG)w; ih.biHeight = (LONG)h; ih.biPlanes = 1; ih.biBitCount = 24; fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
            const unsigned char pad[3] = {}; for (UINT y = 0; y < h; ++y) { fwrite(&px[(size_t)y * w * 3], 1, w * 3, f); fwrite(pad, 1, row - w * 3, f); } fclose(f); }
        Log("mask shot %s: target %d (slot %u, %ux%u): mean red %.4f over the rendered rectangle %ux%u (%llu samples)", name, which, a, d.Width, d.Height, n ? sum / n : 0.0, rw, rh, n);
    }
}
static void LoadScaleAsk(int on);   // dlss/load_scale.inl: F4RHI_LOADSCALE taken as 0 or 1 from here on (F4RHI_MENUSHOTS)
static void SaveShot(int number, UINT64 frame, ID3D11Texture2D* source = nullptr, const char* prefix = "shot")
{
    if (!source) source = dv.out11.Get();
    static ComPtr<ID3D11Texture2D> staging; D3D11_TEXTURE2D_DESC d; source->GetDesc(&d);
    if (d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) { source = HdrOutShotSource(source, prefix, number); if (!source) return; source->GetDesc(&d); }   // F4RHI_HDR hunk 2 of 6: the float back buffer as an 8-bit picture
    ComPtr<ID3D11Device> device; source->GetDevice(&device); ComPtr<ID3D11DeviceContext> context; if (device) device->GetImmediateContext(&context); if (!context) return;   // the texture's own device: there is no g.device11 in Direct3D 11 only mode
    if (d.Format != DXGI_FORMAT_R8G8B8A8_UNORM || d.SampleDesc.Count != 1) return;
    D3D11_TEXTURE2D_DESC have = {}; if (staging) staging->GetDesc(&have);
    if (!staging || have.Width != d.Width || have.Height != d.Height || have.Format != d.Format) {
        D3D11_TEXTURE2D_DESC sd = d; sd.MipLevels = 1; sd.ArraySize = 1; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.MiscFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging.Reset(); if (FAILED(device->CreateTexture2D(&sd, nullptr, &staging))) return;
    }
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, nullptr);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return;
    static UINT k = 0; if (!k) { char v[8]; k = GetEnvironmentVariableA("F4RHI_SHOTSCALE", v, sizeof v) && v[0] >= '1' && v[0] <= '8' ? (UINT)(v[0] - '0') : 4; }   // one pixel in k each way is kept
    UINT w = d.Width / k, h = d.Height / k, row = (w * 3 + 3) & ~3u; std::vector<unsigned char> px((size_t)row * h);
    for (UINT y = 0; y < h; ++y) {
        const unsigned char* src = static_cast<const unsigned char*>(m.pData) + (size_t)m.RowPitch * (y * k); unsigned char* dst = px.data() + (size_t)row * (h - 1 - y);
        for (UINT x = 0; x < w; ++x) { dst[x * 3] = src[x * k * 4 + 2]; dst[x * 3 + 1] = src[x * k * 4 + 1]; dst[x * 3 + 2] = src[x * k * 4]; }
    }
    context->Unmap(staging.Get(), 0);
    char path[MAX_PATH]; HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&SaveShot, &self);
    GetModuleFileNameA(self, path, sizeof path); char* slash = strrchr(path, '\\'); if (!slash) return;
    strcpy_s(slash + 1, sizeof path - (slash + 1 - path), "f4rhi_shots"); CreateDirectoryA(path, nullptr);
    size_t at = strlen(path); snprintf(path + at, sizeof path - at, "\\%s_%02d.bmp", prefix, number);
    BITMAPFILEHEADER fh = {}; BITMAPINFOHEADER ih = {}; fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + (DWORD)px.size();
    ih.biSize = sizeof ih; ih.biWidth = (LONG)w; ih.biHeight = (LONG)h; ih.biPlanes = 1; ih.biBitCount = 24;
    FILE* file = nullptr; if (fopen_s(&file, path, "wb") || !file) return;
    fwrite(&fh, sizeof fh, 1, file); fwrite(&ih, sizeof ih, 1, file); fwrite(px.data(), 1, px.size(), file); fclose(file);
    Log("ray view: %s %02d at frame %llu: %u instances, sun shadows %d", prefix, number, frame, scene.liveInstances, (int)g_sunShadows.load());
}

// The sun: BSShaderManager::State (0x146721b70) starts with the ShadowSceneNode array; the world node's sun BSLight is at
// +0x1f8, its NiDirectionalLight at +0xb8, and that light's world direction (from the sun toward the scene) at +0x170.
// This is the direction the game's own lighting uses (already clamped by the game at low sun angles).
static bool ReadSun(float* toSun)
{
    __try {
        const char* node = *(const char* const*)(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x6721b70));
        if (!node) return false;
        const char* light = *(const char* const*)(node + 0x1f8); if (!light) return false;
        const char* ni = *(const char* const*)(light + 0xb8); if (!ni) return false;
        const float* d = (const float*)(ni + 0x170);
        float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); if (!(len > 0.5f && len < 2.0f)) return false;
        toSun[0] = -d[0] / len; toSun[1] = -d[1] / len; toSun[2] = -d[2] / len;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// The camera, read from a BSGraphics::RendererShadowState the game owns. Plain data only: an unreadable pointer is caught.
struct CameraRead { float viewProj[16]; float viewDir[4]; float posAdjust[4]; };
static bool ReadCamera(const void* shadowState, CameraRead* o)
{
    __try {
        const game::RendererShadowState* ss = static_cast<const game::RendererShadowState*>(shadowState);
        memcpy(o->viewProj, ss->cameraData.viewProjMat, 64); memcpy(o->viewDir, ss->cameraData.viewDir.v, 16); memcpy(o->posAdjust, ss->posAdjust.v, 16);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The game's per-camera cache: BSGraphics::State (0x146541ef0) keeps a BSTArray<CameraStateData> at +0x140
// (src/f4staging/f4blk_141d20000_3_o2.cpp). An entry: ViewData, PosAdjust +0x210, reference camera +0x238, UseJitter +0x240.
// The world camera is taken to be the entry rendered with jitter, else the first with a non-zero PosAdjust.
struct CameraPick { int count, picked; bool jitter[16]; const void* reference[16]; float posAdjust[16][3]; float viewDir[16][3]; };
// g_cameraSource (declared above SaveShot): which of the entry's matrices and offsets is used; numpad 9 cycles (to find the pair that matches the depth buffer)
static const struct { size_t matrix, posAdjust; const char* name; } kCameraSources[4] = {
    { 0xd0, 0x210, "viewProjMat + PosAdjust" }, { 0x110, 0x210, "viewProjUnjittered + PosAdjust" },
    { 0x150, 0x21c, "currentViewProjUnjittered + CurrentPosAdjust" }, { 0x190, 0x228, "previousViewProjUnjittered + PreviousPosAdjust" } };
static bool ReadCameraCache(CameraRead* o, CameraPick* pick)
{
    __try {
        const char* state = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x6541ef0);
        const char* data = *(const char* const*)(state + 0x140); UINT count = *(const UINT*)(state + 0x150);
        pick->count = (int)count; pick->picked = -1;
        if (!data || count > 64) return false;
        // Seen in game: the cache holds the interface camera (PosAdjust 0, with and without jitter), the first-person
        // camera (jitter only) and the world camera (with and without jitter). The world camera is the jittered entry
        // that has an unjittered twin for the same NiCamera; of those, one with a non-zero PosAdjust wins.
        int fallback = -1, twin = -1;
        for (UINT i = 0; i < count; ++i) {
            const char* e = data + (size_t)i * 0x250; const float* pa = (const float*)(e + 0x210); bool jitter = *(const bool*)(e + 0x240);
            const void* reference = *(void* const*)(e + 0x238); bool placed = pa[0] != 0 || pa[1] != 0 || pa[2] != 0;
            if (i < 16) { pick->jitter[i] = jitter; pick->reference[i] = reference; memcpy(pick->posAdjust[i], pa, 12); memcpy(pick->viewDir[i], e + 0x40, 12); }
            if (!jitter) continue;
            bool hasTwin = false;
            for (UINT k = 0; k < count && !hasTwin; ++k) { const char* o2 = data + (size_t)k * 0x250; hasTwin = k != i && *(void* const*)(o2 + 0x238) == reference && !*(const bool*)(o2 + 0x240); }
            if (hasTwin && placed) pick->picked = (int)i;
            else if (hasTwin && twin < 0) twin = (int)i;
            else if (placed) fallback = (int)i;
        }
        if (pick->picked < 0) pick->picked = twin >= 0 && fallback < 0 ? twin : fallback;
        if (pick->picked < 0) return false;
        const char* e = data + (size_t)pick->picked * 0x250;
        memcpy(o->viewProj, e + kCameraSources[g_cameraSource].matrix, 64); memcpy(o->viewDir, e + 0x40, 16); memcpy(o->posAdjust, e + kCameraSources[g_cameraSource].posAdjust, 12); o->posAdjust[3] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// w3-tlas: F4RHI_SCENECHECK, at the sun's mask: what the pass is handed this frame against the last (g_scCount[4..7]).
static void SceneCheckInputs(const CameraPick& pick, const CameraRead& cam, const void* renderTargetManager)
{
    static bool have = false; static int lastPick = -1, lastCount = 0; static double lastSize = 0; static UINT lastW = 0, lastH = 0; static float lastPos[3] = {}; static int said[4] = {};
    double size = 0; for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) size += (double)cam.viewProj[r * 4 + c] * cam.viewProj[r * 4 + c]; size = sqrt(size);
    const UINT w = RenderW(), h = RenderH(); float now[2] = { 0, 0 }; bool readRatio = false;
    __try { if (renderTargetManager) { memcpy(now, static_cast<const char*>(renderTargetManager) + VER(0xf88, 0xfb8), sizeof now); readRatio = true; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    const unsigned long long p = (unsigned long long)g_presentIndex;
    if (have) {
        if (pick.picked != lastPick) { ++g_scCount[4]; if (said[0]++ < 8) Log("scene check: present %llu: the camera entry picked from the game's cache changed, %d of %d -> %d of %d (PosAdjust %.1f %.1f %.1f -> %.1f %.1f %.1f)", p, lastPick, lastCount, pick.picked, pick.count, lastPos[0], lastPos[1], lastPos[2], cam.posAdjust[0], cam.posAdjust[1], cam.posAdjust[2]); }
        if (lastSize > 0 && fabs(size - lastSize) > 0.01 * lastSize) { ++g_scCount[5]; if (said[1]++ < 8) Log("scene check: present %llu: the projection changed: size of the view-projection matrix's 3x3 part %.5f -> %.5f (camera entry %d -> %d)", p, lastSize, size, lastPick, pick.picked); }
        if (w != lastW || h != lastH) { ++g_scCount[6]; if (said[2]++ < 8) Log("scene check: present %llu: the rendered rectangle changed, %ux%u -> %ux%u of %ux%u", p, lastW, lastH, w, h, dv.width, dv.height); }
    }
    if (readRatio && (fabsf(now[0] - g_renderRatio[0]) > 1e-4f || fabsf(now[1] - g_renderRatio[1]) > 1e-4f) && now[0] > 0.3f && now[0] <= 1 && now[1] > 0.3f && now[1] <= 1) { ++g_scCount[7];
        if (said[3]++ < 8) Log("scene check: present %llu: the game's dynamic-resolution ratio at the mask is %.4f %.4f, the one read at the frame's start (the traced passes' and DLSS's rectangle) %.4f %.4f", p, now[0], now[1], g_renderRatio[0], g_renderRatio[1]); }
    have = true; lastPick = pick.picked; lastCount = pick.count; lastSize = size; lastW = w; lastH = h; memcpy(lastPos, cam.posAdjust, sizeof lastPos);
}
const size_t kContextShadowState = 0x1b70;   // BSGraphics::Context::shadowState (static_assert in src/f4global/f4g_142863c20.cpp)

// F4RHI_PROFILE=1: a sampling profiler of the game's main thread (which also renders). About 1000 samples a second; every
// 8000 samples the log gets, as shares of the samples: the module the thread was in, and for functions of the executable
// and of this DLL how often each was anywhere on the stack (inclusive). devtools\addr2func.ps1 and rhi\out\f4rhi.map name them.
namespace prof {
static HANDLE target; static uintptr_t exeLo, exeHi, dllLo, dllHi;
static std::atomic<int> ask{ 0 }; static char label[64];   // "profile NAME N" in the F4RHI_CONSOLE list: 1 start counting afresh under that name, 2 write what was counted now
static bool Sample(uintptr_t* frames, int& n, HANDLE of = nullptr)   // of: another thread than `target` (loadprof.h)
{
    CONTEXT c; c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER; n = 0; const HANDLE target = of ? of : prof::target;
    if (SuspendThread(target) == (DWORD)-1) return false;
    if (GetThreadContext(target, &c)) __try {
        while (n < 40 && c.Rip) {
            frames[n++] = (uintptr_t)c.Rip; DWORD64 base = 0; PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
            if (!fe) {   // no unwind data (the functions custom_exe.py adds have none): the stack is searched upwards for the next address that is code
                DWORD64 v = 0; for (int pops = 0; pops < 600; ++pops) { v = *(DWORD64*)c.Rsp; c.Rsp += 8; DWORD64 b2 = 0; if ((v >= exeLo && v < exeHi) || (v > 0x10000 && RtlLookupFunctionEntry(v, &b2, nullptr))) break; v = 0; }
                c.Rip = v;
            }
            else { void* handler = nullptr; DWORD64 establisher = 0; RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, fe, &c, &handler, &establisher, nullptr); }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    ResumeThread(target); return n > 0;
}
// Functions the executable was rebuilt with (devtools\build_custom.ps1) sit in added space without unwind data, and the
// original begins with a jump to the new code. An address in such code is named by the original function: the jumps are
// collected once from the executable's function table.
static std::vector<std::pair<uintptr_t, uintptr_t>> g_moved;   // (start of the new code, the original function), sorted
static void FindMoved()
{
    __try {
        auto* dos = (IMAGE_DOS_HEADER*)exeLo; auto* nt = (IMAGE_NT_HEADERS*)((char*)exeLo + dos->e_lfanew);
        const IMAGE_DATA_DIRECTORY& d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
        const RUNTIME_FUNCTION* rf = (const RUNTIME_FUNCTION*)(exeLo + d.VirtualAddress); const size_t count = d.Size / sizeof(RUNTIME_FUNCTION);
        const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt); const unsigned secs = nt->FileHeader.NumberOfSections;
        auto sectionOf = [&](uintptr_t rva) { for (unsigned k = 0; k < secs; ++k) if (rva >= sec[k].VirtualAddress && rva < sec[k].VirtualAddress + sec[k].Misc.VirtualSize) return (int)k; return -1; };
        for (size_t i = 0; i < count; ++i) {   // a function that begins with a jump into another section
            const unsigned char* p = (const unsigned char*)(exeLo + rf[i].BeginAddress); if (p[0] != 0xE9) continue;
            const uintptr_t to = (uintptr_t)p + 5 + (intptr_t)*(const int*)(p + 1); if (to < exeLo || to >= exeHi) continue;
            const int from = sectionOf(rf[i].BeginAddress), into = sectionOf(to - exeLo); if (from < 0 || into < 0 || from == into) continue;
            g_moved.push_back({ to, (uintptr_t)p });
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    std::sort(g_moved.begin(), g_moved.end());
}
static uintptr_t FunctionOf(uintptr_t a)
{
    if (a < exeHi && !g_moved.empty() && a >= g_moved.front().first) {   // in the added space: the moved function that starts last before it
        auto it = std::upper_bound(g_moved.begin(), g_moved.end(), std::make_pair(a, ~(uintptr_t)0));
        if (it != g_moved.begin()) { --it; if (a - it->first < 0x8000) return it->second; }
    }
    DWORD64 base = 0; PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(a, &base, nullptr); return fe ? (uintptr_t)base + fe->BeginAddress : a;
}
static void Top(const char* what, std::unordered_map<uintptr_t, unsigned>& m, uintptr_t lo, unsigned total, int count)
{
    std::vector<std::pair<unsigned, uintptr_t>> v; for (auto& e : m) v.push_back({ e.second, e.first }); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
    for (int i = 0; i < count && i < (int)v.size(); ++i) Log("profile: %5.1f%%  %s+0x%llx", 100.0 * v[i].first / total, what, (unsigned long long)(v[i].second - lo));
}
// F4RHI_PROFILE_RAW=1 (with F4RHI_PROFILE=1): every sample as it is, to f4rhi_prof.bin in the game's folder, for devtools\\prof_raw.py: the callers of anything, a function's own share, and what
// the long frames were doing. A record: double milliseconds, u64 present index, u32 frames, then for each u32 module (0 the executable, 1 this DLL, 2.. in the order of f4rhi_prof.txt), u32 start of the function (executable and DLL; else 0), u32 offset.
static FILE* g_raw = nullptr; static std::vector<HMODULE> g_rawMods;
static void (*second)() = nullptr;   // hitch\job_log.inl: called after each sample of the main thread
static void RawSample(const uintptr_t* frames, int n, FILE* to = nullptr, UINT64 mark = 0)
{
    struct { double ms; UINT64 present; UINT n; UINT f[40][3]; } r; r.ms = NowMs(); r.present = g_presentIndex + mark; r.n = (UINT)n; FILE* const g_raw = to ? to : prof::g_raw;
    for (int i = 0; i < n; ++i) { const uintptr_t a = frames[i]; UINT mod = 0; uintptr_t base = exeLo, fn = 0;
        if (a >= exeLo && a < exeHi) fn = FunctionOf(a) - exeLo; else if (a >= dllLo && a < dllHi) { mod = 1; base = dllLo; fn = FunctionOf(a) - dllLo; }
        else { HMODULE m = nullptr; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m); size_t k = 0; while (k < g_rawMods.size() && g_rawMods[k] != m) ++k;
            if (k == g_rawMods.size()) { g_rawMods.push_back(m); char name[MAX_PATH] = "?"; if (m) GetModuleFileNameA(m, name, sizeof name); FILE* t = nullptr; if (!fopen_s(&t, "f4rhi_prof.txt", k ? "a" : "w") && t) { const char* s = strrchr(name, '\\'); fprintf(t, "%zu %s\n", k + 2, s ? s + 1 : name); fclose(t); } }
            mod = (UINT)k + 2; base = (uintptr_t)m; }
        r.f[i][0] = mod; r.f[i][1] = (UINT)fn; r.f[i][2] = (UINT)(a - base); }
    fwrite(&r, 20, 1, g_raw); fwrite(r.f, 12, n, g_raw); static double flushed = 0; if (!to && r.ms - flushed > 2000) { flushed = r.ms; fflush(g_raw); }
}
static DWORD WINAPI Run(void*)
{
    std::unordered_map<uintptr_t, unsigned> exeIn, dllIn, dllSelf, viaDll; /* dllSelf: the sample was in this function of the DLL itself; viaDll: in another module (the driver, Direct3D) called from it */ std::unordered_map<std::string, unsigned> leaf, leafAt; unsigned total = 0; uintptr_t frames[40]; int n;   // leafAt: where in other modules the thread was (an address in a system DLL names the call it waits in)
    // F4RHI_PROFILE_BUCKETS="0x284f350,0x1d13a10,...;0x28c9800,...": sets (separated by ;) of functions of the executable
    // (offsets from its base). Within a set every sample goes to the innermost of its functions on the stack (so a set's
    // rows add up to 100% and each row is the function less the listed ones it calls), split by where the thread was:
    // game code, this DLL, another module (driver, Direct3D), or a system wait.
    struct BucketSet { std::vector<uintptr_t> fn; std::vector<std::array<unsigned, 4>> n; }; std::vector<BucketSet> sets;
    { static char e[4096]; if (GetEnvironmentVariableA("F4RHI_PROFILE_BUCKETS", e, sizeof e)) for (char* s = e; s && *s; ) { char* semi = strchr(s, 0x3b); if (semi) *semi = 0; BucketSet bs;
          for (char* c = s; c && *c; ) { bs.fn.push_back(exeLo + (uintptr_t)_strtoui64(c, nullptr, 16)); c = strchr(c, 0x2c); if (c) ++c; }
          bs.n.assign(bs.fn.size() + 1, std::array<unsigned, 4>{}); if (!bs.fn.empty()) sets.push_back(std::move(bs)); s = semi ? semi + 1 : nullptr; } }
    const uintptr_t ntLo = (uintptr_t)GetModuleHandleA("ntdll.dll"), w32Lo = (uintptr_t)GetModuleHandleA("win32u.dll"), kbLo = (uintptr_t)GetModuleHandleA("KERNELBASE.dll");
    auto sizeOf = [](uintptr_t m) { if (!m) return (uintptr_t)0; auto* dos = (IMAGE_DOS_HEADER*)m; auto* nt = (IMAGE_NT_HEADERS*)((char*)m + dos->e_lfanew); return (uintptr_t)nt->OptionalHeader.SizeOfImage; };
    const uintptr_t ntHi = ntLo + sizeOf(ntLo), w32Hi = w32Lo + sizeOf(w32Lo), kbHi = kbLo + sizeOf(kbLo);
    for (;;) {
        Sleep(1); const int asked = ask.exchange(0);
        if (asked == 1) { exeIn.clear(); dllIn.clear(); dllSelf.clear(); viaDll.clear(); leaf.clear(); leafAt.clear(); total = 0; for (auto& bs : sets) for (auto& r : bs.n) r = {}; }
        if (!Sample(frames, n)) continue; ++total; if (g_raw) RawSample(frames, n); if (second) second();
        if (!sets.empty()) {
            const uintptr_t l = frames[0]; const int where = l >= exeLo && l < exeHi ? 0 : l >= dllLo && l < dllHi ? 1 : (l >= ntLo && l < ntHi) || (l >= w32Lo && l < w32Hi) || (l >= kbLo && l < kbHi) ? 3 : 2;
            uintptr_t fns[40]; for (int i = 0; i < n; ++i) fns[i] = frames[i] >= exeLo && frames[i] < exeHi ? FunctionOf(frames[i]) : 0;
            for (auto& bs : sets) { size_t b = bs.fn.size(); for (int i = 0; i < n && b == bs.fn.size(); ++i) if (fns[i]) for (size_t k = 0; k < bs.fn.size(); ++k) if (bs.fn[k] == fns[i]) { b = k; break; } ++bs.n[b][where]; }
        }
        { HMODULE m = nullptr; char name[MAX_PATH] = "?"; if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)frames[0], &m) && m) GetModuleFileNameA(m, name, sizeof name);
          const char* b = strrchr(name, '\\'); b = b ? b + 1 : name; ++leaf[b]; if (m && (uintptr_t)m != exeLo && (uintptr_t)m != dllLo) { char at[MAX_PATH + 32]; snprintf(at, sizeof at, "%s+0x%llx", b, (unsigned long long)(frames[0] - (uintptr_t)m)); ++leafAt[at]; } }
        { int k = 0; while (k < n && !(frames[k] >= dllLo && frames[k] < dllHi) && !(frames[k] >= exeLo && frames[k] < exeHi)) ++k; if (k < n && frames[k] >= dllLo && frames[k] < dllHi) ++(k ? viaDll : dllSelf)[FunctionOf(frames[k])]; }
        uintptr_t seen[40]; int ns = 0;
        for (int i = 0; i < n; ++i) { uintptr_t a = frames[i]; bool inExe = a >= exeLo && a < exeHi, inDll = a >= dllLo && a < dllHi; if (!inExe && !inDll) continue;
            uintptr_t fn = FunctionOf(a); bool dup = false; for (int k = 0; k < ns; ++k) dup |= seen[k] == fn; if (dup) continue; seen[ns++] = fn; ++(inExe ? exeIn : dllIn)[fn]; }
        if ((total >= 8000 && !label[0]) || (asked == 2 && total > 100)) {
            Log("profile: %u samples of the main thread%s%s%s", total, label[0] ? " [" : "", label, label[0] ? "]" : "");
            { std::vector<std::pair<unsigned, std::string>> v; for (auto& e : leaf) v.push_back({ e.second, e.first }); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
              for (size_t i = 0; i < v.size() && i < 10; ++i) Log("profile: %5.1f%%  in %s", 100.0 * v[i].first / total, v[i].second.c_str()); }
            { std::vector<std::pair<unsigned, std::string>> v; for (auto& e : leafAt) v.push_back({ e.second, e.first }); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
              for (size_t i = 0; i < v.size() && i < 6; ++i) Log("profile: %5.1f%%  at %s", 100.0 * v[i].first / total, v[i].second.c_str()); }
            for (size_t s = 0; s < sets.size(); ++s) { auto& bs = sets[s]; for (size_t k = 0; k < bs.n.size(); ++k) { const auto& r = bs.n[k]; const unsigned all = r[0] + r[1] + r[2] + r[3]; char nm[40]; if (k < bs.fn.size()) snprintf(nm, sizeof nm, "exe+0x%llx", (unsigned long long)(bs.fn[k] - exeLo)); else strcpy_s(nm, "(none of them)");
                Log("profile: set %zu bucket %5.1f%%  %s: game %.1f, f4rhi %.1f, other modules %.1f, system (waits) %.1f", s, 100.0 * all / total, nm, 100.0 * r[0] / total, 100.0 * r[1] / total, 100.0 * r[2] / total, 100.0 * r[3] / total); }
              for (auto& r : bs.n) r = {}; }
            Top("f4rhi.dll", dllIn, dllLo, total, 30); Top("self f4rhi.dll", dllSelf, dllLo, total, 16); Top("below f4rhi.dll", viaDll, dllLo, total, 10); Top("exe", exeIn, exeLo, total, 70);
            if (asked == 2) label[0] = 0;
            exeIn.clear(); dllIn.clear(); dllSelf.clear(); viaDll.clear(); leaf.clear(); leafAt.clear(); total = 0;
        }
    }
}
static void Start()
{
    HMODULE exe = GetModuleHandleA(nullptr), dll = nullptr; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)&Run, &dll);
    auto size = [](HMODULE m) { auto* dos = (IMAGE_DOS_HEADER*)m; auto* nt = (IMAGE_NT_HEADERS*)((char*)m + dos->e_lfanew); return (uintptr_t)nt->OptionalHeader.SizeOfImage; };
    exeLo = (uintptr_t)exe; exeHi = exeLo + size(exe); dllLo = (uintptr_t)dll; dllHi = dllLo + size(dll);
    target = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, GetCurrentThreadId());
    FindMoved(); if (EnvIs("F4RHI_PROFILE_RAW", "1")) { fopen_s(&g_raw, "f4rhi_prof.bin", "wb"); if (g_raw) setvbuf(g_raw, nullptr, _IOFBF, 1 << 20); }
    if (target) { CloseHandle(CreateThread(nullptr, 0, Run, nullptr, 0, nullptr)); Log("profile: sampling the main thread (exe at %p, f4rhi.dll at %p; %zu functions of the executable moved by the rebuild)", exe, dll, g_moved.size()); }
}
// F4RHI_STACKS=<seconds>: every so many seconds the log gets the call stack of every thread of the process, as module+offset
// (for a game that hangs with no debugger at hand).
// The call stack of every thread but the caller's, once, as module+offset (also used by loadprof.h for a load that does not end).
static void DumpAllStacks()
{
    DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId(); if (!exeLo) exeLo = (uintptr_t)GetModuleHandleA(nullptr);
    {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); if (snap == INVALID_HANDLE_VALUE) return;
        THREADENTRY32 te = { sizeof te }; Log("stacks: every thread (present %llu)", (unsigned long long)g_presentIndex);
        for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
            HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID); if (!t) continue;
            uintptr_t frames[40]; int n = 0; bool got = Sample(frames, n, t); CloseHandle(t); if (!got) continue;
            std::string line;
            for (int i = 0; i < n && i < 28; ++i) {
                HMODULE m = nullptr; char name[MAX_PATH] = "?"; if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)frames[i], &m) && m) GetModuleFileNameA(m, name, sizeof name);
                const char* b = strrchr(name, '\\'); b = b ? b + 1 : name; char at[MAX_PATH + 32]; snprintf(at, sizeof at, "%s%.12s+0x%llx", i ? " < " : "", (uintptr_t)m == exeLo ? "exe" : b, (unsigned long long)(frames[i] - (uintptr_t)m)); line += at;
            }
            Log("stacks: [%lu] %s", te.th32ThreadID, line.c_str());
        }
        CloseHandle(snap);
    }
}
static DWORD WINAPI Stacks(void* every) { for (;;) { Sleep((DWORD)(uintptr_t)every * 1000); DumpAllStacks(); } }
static void StartStacks(int every)
{
    exeLo = (uintptr_t)GetModuleHandleA(nullptr); CloseHandle(CreateThread(nullptr, 0, Stacks, (void*)(uintptr_t)every, 0, nullptr)); Log("stacks: every %d s", every);
}
}
extern "C++" {
#include "hitch/job_log.inl"        // F4RHI_GAME_JOBLOG: the game's frame jobs timed
#include "hitch/standstill.inl"     // F4RHI_STANDSTILL: a report in the log when the game stands still
}
#include "loadprof.h"   // F4RHI_LOADPROF (where a load's time goes) and F4RHI_LOAD (load-time switches)

static void RtNextEndOfFrame(void* rendererData, void* renderTargetManager);
static void FwdClear();   // forward surfaces (F4RHI_DXIL_RT), further down
static void FogTick();   // F4RHI_FOG_FAR, further down
namespace metal { static void Start(); static bool Marks(); static void Tick(); static float knobs[4]; } static void ColourTick(); static float g_bounceGrey = 0; static float g_rrHue = 1;   // F4RHI_HDR_COLOUR, F4RHI_FAR_COLOUR, F4RHI_GI_COLOUR (1 - the share), further down
namespace fovopt { static void Tick(); }      // F4RHI_FOV_FIRST, F4RHI_FOV_THIRD: camera/fov.inl
namespace bumps { static void Tick(); } namespace doorstep { static void Tick(); }   // F4RHI_SPRINTCAM: camera/bumps.inl; F4RHI_DOORSTEP: camera/doorstep.inl
namespace stuck { static void Tick(); } namespace tpose { static void Tick(); } namespace walk { static void Tick(); } namespace menuaa { static void Tick(); } namespace reload { static void Tick(); } namespace landed { static void Tick(); } namespace twice { static void Tick(); }   // faults of the original game: gamefix/
namespace fargrass { static void Tick(); }   // F4RHI_GRASS_FAR: grass/far_grass.inl
extern "C++" { namespace campath { static void Tick(); static void Counter(const game::RendererData* rd); static bool WalkTo(const char* s); static bool Holding(); } namespace optwin { static void Frame(const game::RendererData* rd); static void FrameStart(); static bool Console(const char* c); static void TestKey(int device, int code); } }   // F4RHI_PATH, F4RHI_COUNTER: camera/path.inl; options/options_window.inl
static void MvTick(); static void TexDetailTick(); static void TexRangeTick(); static void VramTick();   // F4RHI_TEX_RANGE and F4RHI_VRAM_MB, further down
extern "C++" { namespace meter { static bool Console(const char* c); } namespace roomthings { static bool Ready(int* things); } namespace cutobj { static void Frame(); } namespace byobjects { static void Frame(); static bool LogConsole(const char* c); static bool LogStopped(); static bool LogHolds(); } namespace persons { static void Frame(); static bool Console(const char* c); } namespace parts { static bool Console(const char* c); static void Begin(); static void End(const char* name, size_t frames); } } namespace objcut { static void Asked(double* ms, unsigned long long* frames); } namespace cutaway { static void Frame(void* rendererData, void* renderTargetManager); }   // F4RHI_CUT_TEST and the classic mode: classic/cutaway.inl
#include "cull/f4cull_glue.inl"   // F4RHI_CullBatch, F4RHI_CullEnd, F4RHI_CullMark; CullFrame, CullKeepApply

extern "C++" {   // hitch
#include "hitch/hitch_report.inl"   // hitch: the "hitch:" log lines (F4RHI_HITCH)
namespace hitchrep { size_t ScenePending() { return scenejobs::g_waiting + (scenejobs::PrepOn() ? scenejobs::PrepWaiting() : 0); } }
#include "hitch/ram_profile.inl"    // Phase 3: unified 16 GB / 32 GB+ RAM profile & telemetry: F4RHI_RAM_PROFILE
#include "hitch/load_hold.inl"      // hitch: F4RHI_LOADHOLD, F4RHI_LoadReady
#include "hitch/hitch_test.inl"     // hitch: F4RHI_HitchTest, for rhi\hitch\test
#include "hitch/game_load.inl"      // the game's own loading: F4RHI_GAME_TEXPACE, F4RHI_GAME_TEXSWAPS, F4RHI_GAME_LOADPOLL
#include "hitch/fast_transition.inl" // Phase 1 transition optimizations: F4RHI_FASTLOAD
#include "hitch/ext_cell_cache.inl" // Phase 3 exterior 5x5 grid + precombine + BLAS cache: F4RHI_EXTCACHE
namespace ba2ahead { static size_t TrimIdleBuffers(); }
#include "hitch/door_preload.inl"   // Phase 4 predictive door pre-streaming via ExtraTeleport: F4RHI_DOORPRELOAD
#include "hitch/tex_ahead.inl"      // streamed textures unpacked on several threads: F4RHI_TEX_THREADS
#include "hitch/ba2_ahead.inl"      // Phase 2: BA2 GNRL multi-threaded inflate + CSG fast inflate: F4RHI_BA2_THREADS
#include "hitch/umbra_query.inl"    // the game's Umbra visibility query: F4RHI_UMBRA_STATS / _NOSHADOW / _EARLY / _JOBS, export F4RHI_Umbra
}


extern "C" __declspec(dllexport) void __cdecl F4RHI_HookCheck(const char* when);   // hooks/patches.cpp
static void DlssHdrPresent();   // dlss/dlss_hdr.inl (F4RHI_DLSS_HDR): the switch again, and nothing left standing in for the game's targets
static void UpscalerLive();   // F4RHI_DLSS, F4RHI_UPSCALER, F4RHI_DLSS_RR, F4RHI_FG changed while the game runs (after DlssOnInit below)
static struct { float x = -1, y = 0; bool fresh = false, held = false; float ratios[4] = {}; char flags[5] = {}; } g_renderScale;   // the ratio held (0: none; below 0: to be read), and what the game had there before
static void PostScalePresent();   // dlss/menu_scale.inl (F4RHI_POSTSCALE, F4RHI_PIPBOYSCALE): a bracket that was left open
__declspec(dllexport) void __stdcall F4RHI_Frame(void* rendererData, void* renderTargetManager, void* mainContext)
{
    joblog::FrameMark jobFrame; hitchrep::Frame(); hitch::Scope hsFrame(hitch::kDllOther);   // hitch: the frame's line, then this function's own time
    scenejobs::FeedArm(); loadhold::Frame(); gameload::Frame(); if (!GameNew()) { fastload::Frame(); extcache::Frame(); doorpreload::Frame(); if (OnMainThread()) ba2ahead::FlushLogIfDue(); } FogTick(); ColourTick(); metal::Tick(); VramTick(); TexDetailTick(); MvTick(); TexRangeTick(); fargrass::Tick(); fovopt::Tick(); bumps::Tick(); doorstep::Tick(); stuck::Tick(); tpose::Tick(); walk::Tick(); menuaa::Tick(); reload::Tick(); landed::Tick(); twice::Tick(); campath::Tick(); if (!GameNew()) classic::Frame();   // hitch
    { static bool profAsked = false; if (!profAsked && OnMainThread()) { profAsked = true; standstill::Start(); if (EnvIs("F4RHI_PROFILE", "1")) prof::Start(); } }
    { static bool stacksAsked = false; if (!stacksAsked) { stacksAsked = true; char t[16]; if (GetEnvironmentVariableA("F4RHI_STACKS", t, sizeof t) && atoi(t) > 0) prof::StartStacks(atoi(t)); } }
    static int on = 0; static bool wasDown = false, said = false, envRead = false;
    ++g_presentIndex; loadprof::OnFrame(g.mode == 3);
    RtNextEndOfFrame(rendererData, renderTargetManager);   // indirect light: keeps the frame's diffuse light for next frame's hits (nothing unless F4RHI_GI_LIT=1)
    GpuTimeFrame();   // GPU time of the ray tracing passes: what the GPU has finished is added up; a log line every 600 frames
    PoseCheckFrame();   // F4RHI_POSECHECK (diagnostic)
    FwdClear();
    Ggx_Frame();   // GGX lighting: numpad + in comparison mode (F4RHI_GGX=2), and the "n of m expected shaders seen" log line; nothing when off
    if (!envRead) {   // F4RHI_VIEW=1..5 starts with that view on (for unattended test runs)
        envRead = true; char v[8] = "";
        if (EnvIs("F4RHI_SHADOWS", "1")) { g_sunShadows = true; Log("ray-traced sun shadows on from F4RHI_SHADOWS"); }
        if (GetEnvironmentVariableA("F4RHI_VIEW", v, sizeof v) && v[0] >= '1' && v[0] <= '9') { on = v[0] - '0'; Log("view: %d from F4RHI_VIEW", on); }
    }
    if (!said) { said = true; Log("F4RHI_Frame: called by the game (renderer data %p, target manager %p)", rendererData, renderTargetManager); }
    if (renderTargetManager) { const float* r = reinterpret_cast<const float*>(static_cast<const char*>(renderTargetManager) + VER(0xf88, 0xfb8));
        bool ok = r[0] > 0.3f && r[0] <= 1 && r[1] > 0.3f && r[1] <= 1; g_renderRatio[0] = ok ? r[0] : 1; g_renderRatio[1] = ok ? r[1] : 1; TellDrawn(); }
    TestSettings(false);
    if (g.mode == 3) {   // the final light pass (rhi/lighting/df_composite.hlsl): the whole view over the part of it that is drawn. F4RHI_COMPOSITEVIEW=0: as the game has it (tests)
        static float told[2] = { -1, -1 }; const bool as = EnvIs("F4RHI_COMPOSITEVIEW", "0"); for (int i = 0; i < 2; ++i) { const float v = as ? 1 : 1 / g_renderRatio[i]; if (v != told[i]) { told[i] = v; N11_SetTuning(10 + i, v); } } }
    if (g.mode == 3 && N11_GpuProf()) {   // [gpu4k] F4RHI_GPUPROF: a new frame starts in stage "world"; now and then the game's targets are named again (they are made anew on a resize)
        N11_GpuProfStage("world");
        if (rendererData && g_presentIndex % 120 == 1) {
            static const struct { int id; const char* name; } known[] = { { 1, "RT1 scene" }, { 2, "RT2 swap" }, { 14, "RT14 refraction" }, { 26, "RT26 albedo" }, { 27, "RT27 normals" }, { 28, "RT28 pooled" }, { 29, "RT29 envmap" }, { 30, "RT30 ambient/mask" }, { 31, "RT31 emissive" },
                { 32, "RT32 motion" }, { 33, "RT33 diffuse" }, { 34, "RT34 specular" }, { 35, "RT35 tiled diff" }, { 36, "RT36 tiled spec" }, { 37, "RT37 AO" }, { 39, "RT39 AO half" }, { 40, "RT40 SAO depth" }, { 58, "RT58 TAA history" }, { 59, "RT59 TAA history" } };
            const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData); char name[24];
            for (int i = 0; i < 101; ++i) if (rd->renderTargets[i].texture) { const char* n = nullptr; for (const auto& k : known) if (k.id == i) n = k.name; if (!n) { sprintf_s(name, "RT%d", i); n = name; } N11_GpuProfLabel(rd->renderTargets[i].texture, n); }
            for (int i = 0; i < 13; ++i) if (rd->depthStencilTargets[i].texture) { sprintf_s(name, i == 1 ? "DS1 scene" : i == 6 ? "DS6 shadow maps" : i == 10 ? "DS10 god rays" : "DS%d", i); N11_GpuProfLabel(rd->depthStencilTargets[i].texture, name); }
            if (rd->renderWindow[0].swapChainRenderTarget.texture) N11_GpuProfLabel(rd->renderWindow[0].swapChainRenderTarget.texture, "RT0 back buffer");
        }
    }
    if (!GameNew()) {   // (the classic mode: 1.10.163 only)
    gamemenu::Frame(); visibility::Frame(classic::On()); { hitch::Scope hsMap(hitch::kCutMap); const double t = g_cutTimed ? NowMs() : 0; if (classic::On()) world::Frame(); if (g_cutTimed) g_cutMs = NowMs() - t; } { hitch::Scope hsClassic(hitch::kClassic); hexmove::Frame(); floattext::Frame(); tint::Fill(classic::On()); armlight::Frame(classic::On()); aimed::Frame(); outline::Frame(rendererData, renderTargetManager); }
    { hitch::Scope hsCut(hitch::kCutThings); const double t = g_cutTimed ? NowMs() : 0; cutobj::Frame(); persons::Frame(); hsCut.To(hitch::kCutPlan, 1); byobjects::Frame(); cutaway::Frame(rendererData, renderTargetManager); if (g_cutTimed) g_cutMs += NowMs() - t; } }
    cullglue::CullFrame(rendererData, renderTargetManager);   // F4RHI_CULL: the frame's test if the game gave no mark, the log line
    if (OnMainThread()) {   // game speed (check P8): the application timer's real delta (exe+0x5b5b6d4, seconds) summed per present of the main thread, against the performance counter
        static double game = 0, wallStart = 0; static int n = 0; double nowMs = NowMs(); if (!wallStart) wallStart = nowMs;
        game += *reinterpret_cast<const float*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x5b5b6d4));
        if (g_rampLogUntil > nowMs) {   // console entry `ramplog N` (P8, frame-time bit 2): for N seconds, a line whenever the time multiplier (scaled delta / real delta of the application timer) passes a tenth
            const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)); const float scaled = *reinterpret_cast<const float*>(exe + RVA(0x5b5b6d0)), real = *reinterpret_cast<const float*>(exe + RVA(0x5b5b6d4));
            static int was = -1; static double t0 = 0; if (g_rampLogStart) { was = -1; t0 = nowMs; g_rampLogStart = false; }
            if (real > 0) { const float m = scaled / real; const int step = (int)(m * 20.0f + 0.5f); if (step != was) { Log("ramp: %.3f s after the entry the time multiplier is %.3f", (nowMs - t0) / 1000.0, m); was = step; } }
        }        if (++n == 600) { double wall = (nowMs - wallStart) / 1000.0; Log("game speed: %.3f s of game time in %.3f s (600 presents of the main thread, %.1f a second): ratio %.3f; frame time flags 0x%x, cap %d", game, wall, wall > 0 ? 600 / wall : 0, wall > 0 ? game / wall : 0, g_frameTimeFlags.load(), g_fpsCap.load()); game = 0; n = 0; wallStart = nowMs; }
    }
    if (g_presentIndex == 300) F4RHI_HookCheck("main menu");   // (for the log: which of our places other plugins changed after us)
    if (g_presentIndex % 600 == 300) VideoMemoryLog(nullptr);
    if (g_presentIndex % 600 == 300) { PROCESS_MEMORY_COUNTERS_EX pm = {}; pm.cb = sizeof pm; if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm), sizeof pm)) Log("memory: process private bytes %.0f MB, working set %.0f MB (present %llu)", pm.PrivateUsage / 1048576.0, pm.WorkingSetSize / 1048576.0, (unsigned long long)g_presentIndex); }
    DlssHdrPresent();
    if (renderTargetManager) {   // F4RHI_RENDERSCALE=0.67: the engine's own dynamic resolution, held at one ratio (an experiment toward DLSS upscaling, check D3)
        // BSGraphics::RenderTargetManager: current ratios +0xf88 (x) +0xf8c (y), wanted ratios +0xf90 +0xf94, frozen +0xfa5, in use +0xfa7
        UpscalerLive(); auto& held = g_renderScale; float& scale = held.x; float& scaleY = held.y;
        if (scale < 0) { char e[16]; scaleY = 0; held.fresh = true; scale = GetEnvironmentVariableA("F4RHI_RENDERSCALE", e, sizeof e) ? (float)atof(e) : 0;
            // F4RHI_DLSS=quality | balanced | performance: DLSS on with the render size of that mode (0.667, 0.58, 0.5 of the output); dlaa or 1: full size
            // The ratio is the render width NGX names for the mode over the output width, a quarter pixel up: the game takes
            // floor(size x ratio) (0.667 gave 2561 x 1440 at 3840 x 2160, where DLSS's quality mode is 2560 x 1440).
            if (scale == 0) { int mode = EnvIs("F4RHI_DLSS", "quality") ? 1 : EnvIs("F4RHI_DLSS", "balanced") ? 2 : EnvIs("F4RHI_DLSS", "performance") ? 3 : 0;
                if (mode && !g_dlss) { mode = 0; Log("render scale: none: F4RHI_DLSS asks for a DLSS mode but DLSS is not available here (the \"DLSS:\" lines above say why); the world is drawn at the output size with the game's own anti-aliasing"); }   // (it used to render small with nothing to upscale it)
                if (mode) { scale = g_dlssOptimal[mode][0] && g_dlssOptimal[4][0] ? (float)g_dlssOptimal[mode][0] / g_dlssOptimal[4][0] : mode == 1 ? 0.6667f : mode == 2 ? 0.58f : 0.5f;
                    if (g_dlssOptimal[mode][1] && g_dlssOptimal[4][1]) scaleY = (float)g_dlssOptimal[mode][1] / g_dlssOptimal[4][1]; } }
            if (scale < 0.3f || scale > 1) scale = 0; if (scaleY < 0.3f || scaleY > 1) scaleY = scale;
            // The game keeps its ratios in steps of 1/1024 (it clears the low 14 bits of the float, FUN_141d31b90) and takes
            // floor(size x ratio): the ratio written here is the next step up, so that what is written and what the game
            // makes of it are the same number all frame long. (At 3840 x 2160 quality is therefore 2561 x 1440: 683/1024.)
            if (scale > 0 && GameNew()) {   // 1.11.240 goes on from there: the nearest multiple of 8 pixels, less 0.00001 (FUN_141839ed0). So again what it makes of it is written here
                const UINT* size = reinterpret_cast<const UINT*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x6541ef0) + 0x78); auto eight = [](float s, UINT n) { const float r = n ? floorf(s * n / 8 + 0.5f) * 8 / n : s; return r < 1 ? r - 0.00001f : 1.0f; };
                scale = eight(scale, size[0]); scaleY = eight(scaleY, size[1]); Log("render scale: %.6f x %.6f of the output size (%u x %u of %u x %u)", scale, scaleY, Drawn(size[0], scale), Drawn(size[1], scaleY), size[0], size[1]);
            } else if (scale > 0) { scale = ceilf(scale * 1024 - 0.001f) / 1024; scaleY = ceilf(scaleY * 1024 - 0.001f) / 1024; if (scale > 1) scale = 1; if (scaleY > 1) scaleY = 1;
                Log("render scale: %.6f x %.6f of the output size (steps of 1/1024)", scale, scaleY); } }
        char* m = static_cast<char*>(renderTargetManager); float* f = reinterpret_cast<float*>(m + VER(0xf88, 0xfb8));
        if (scale > 0) {
            PostScalePresent();
            if (!held.held) { held.held = true; memcpy(held.ratios, f, sizeof held.ratios); memcpy(held.flags, m + VER(0xfa4, 0xfe0), VER(4, 5)); Log("render scale: what the game had: ratios %.3f %.3f, lowest %.3f %.3f, flags %d %d %d %d", f[0], f[1], f[2], f[3], m[VER(0xfa4, 0xfe0)], m[VER(0xfa5, 0xfe1)], m[VER(0xfa6, 0xfe3)], m[VER(0xfa7, 0xfe4)]); }
            if (g_presentIndex % 600 == 50) Log("render scale: before this frame's write: ratios %.3f %.3f, wanted %.3f %.3f, flags %d %d %d %d, pause %d", f[0], f[1], f[2], f[3], m[VER(0xfa4, 0xfe0)], m[VER(0xfa5, 0xfe1)], m[VER(0xfa6, 0xfe3)], m[VER(0xfa7, 0xfe4)], *(int*)(m + VER(0xfac, 0xfd0)));
            f[0] = scale; f[1] = scaleY; f[2] = GameNew() && scale < 1 ? scale + 0.5f / 1024 : scale; f[3] = GameNew() && scaleY < 1 ? scaleY + 0.5f / 1024 : scaleY; m[VER(0xfa5, 0xfe1)] = 1; m[VER(0xfa7, 0xfe4)] = 1;   // (the wanted ratio: rounded down to 1/1024 first, then to 8 pixels: half a step up so that it lands on ours)
        } else if (held.held) {   // switched off, or to the output size, while the game runs: the game's own values back
            held.held = false; PostScalePresent(); memcpy(f, held.ratios, sizeof held.ratios); memcpy(m + VER(0xfa4, 0xfe0), held.flags, VER(4, 5)); m[VER(0xfa8, 0xfe5)] = f[0] != 1 || f[1] != 1; Log("render scale: none from here on: ratios %.3f %.3f, flags %d %d %d %d again", f[0], f[1], m[VER(0xfa4, 0xfe0)], m[VER(0xfa5, 0xfe1)], m[VER(0xfa6, 0xfe3)], m[VER(0xfa7, 0xfe4)]);
        }
        if (held.fresh) { held.fresh = false; g_renderRatio[0] = scale > 0 ? scale : f[0] > 0.3f && f[0] <= 1 ? f[0] : 1; g_renderRatio[1] = scale > 0 ? scaleY : f[1] > 0.3f && f[1] <= 1 ? f[1] : 1; TellDrawn(); }   // (read above from the frame that ended; the next one is drawn at the new size)
    }
    if (g.mode == 3) { static int first = 1; auto& b = g_geoBuckets; if (first) { first = 0; b.on = EnvIs("F4RHI_GEOSTATS", "1"); }
        if (b.on && b.packets) { ++b.frames; b.sumPackets += b.packets; b.sumState += b.state.size(); b.sumFull += b.full.size(); b.packets = 0; b.state.clear(); b.full.clear(); } }
    if (g.mode == 3 && rendererData) {   // native mode: frame captures (F4RHI_FRAMESHOTS=1) and the "in the world" line the test script waits for
        static UINT64 lastDraws = 0; static bool inWorld = false;
        { bool* nvapi = reinterpret_cast<bool*>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x61e2ec8)); if (*nvapi) { *nvapi = false; Log("native: NvAPI calls switched off (RendererData.bNvAPIInitialized): they take the device as a driver object"); } }
        if (g_presentIndex % 60 == 0) { UINT64 d = N11_Draws(), per = (d - lastDraws) / 60; lastDraws = d; if (!inWorld && per > 1200) { inWorld = true; g_worldInViewMs = NowMs(); Log("world: in view (native mode, %llu draws a frame)", per); } }
        if (g_presentIndex % 600 == 0) {   // how the draws reach the layer: as packets from the game's geometry loops, or as Direct3D 11 Draw calls
            static unsigned long long was[4] = {}; unsigned long long now[4]; N11_GeoStats(now); const double f = 600.0;
            Log("native: draws a frame over the last 600: %.0f through packets (%.0f packets in %.0f runs), %.0f through Draw / DrawIndexed calls", (now[2] - was[2]) / f, (now[1] - was[1]) / f, (now[0] - was[0]) / f, ((now[3] - was[3]) - (now[2] - was[2])) / f);
            memcpy(was, now, sizeof was);
            static unsigned long long soWas = 0; if (now[1]) Log("native: draw packets so far: most textures in one %u (of 16), most buffer views %u (of 8), state-only packets %llu (%llu in the last 600 frames)", g_geoMaxTex, g_geoMaxRes, g_geoStateOnly, g_geoStateOnly - soWas); soWas = g_geoStateOnly;
            {   // runs of packets by length over the last 600 frames
                static unsigned long long was[10], wasP[10], wasE; char line[400]; int at = 0; static const char* names[10] = { "1", "2-3", "4-7", "8-15", "16-31", "32-63", "64-127", "128-255", "256-511", "512+" };
                for (int i = 0; i < 10; ++i) { unsigned long long r = g_runBins[i], p = g_runBinPackets[i]; if (r != was[i]) at += sprintf_s(line + at, sizeof line - at, " %s: %.1f (%.0f)", names[i], (r - was[i]) / 600.0, (p - wasP[i]) / 600.0); was[i] = r; wasP[i] = p; }
                unsigned long long e = g_runEmpty; if (at) Log("native: runs of packets a frame by length, runs (packets):%s; empty runs %.1f", line, (e - wasE) / 600.0); wasE = e;
            }
            if (g_geoBuckets.on && g_geoBuckets.frames) { auto& b = g_geoBuckets; double fr = (double)b.frames;
                Log("native: packet buckets a frame (main thread, %llu frames): %.0f packets with draws; %.0f different run + layout + blend + raster + depth-stencil + stencil reference (%.1f packets each); %.0f with the textures and views as well (%.1f packets each)",
                    b.frames, b.sumPackets / fr, b.sumState / fr, b.sumState ? (double)b.sumPackets / b.sumState : 0, b.sumFull / fr, b.sumFull ? (double)b.sumPackets / b.sumFull : 0);
                b.frames = b.sumState = b.sumFull = b.sumPackets = 0; }
            static unsigned long long wwas[7] = {}; unsigned long long w[7]; N11_GeoWorkerStats(w);   // packets recorded on worker threads (F4RHI_GEO_WORKERS)
            if (w[6]) Log("native: of those packets a frame %.0f went to %u worker threads in %.1f lists (%.1f recorded by the game's thread while it waited); %.1f lists closed for them, %.1f of these for a call inside a run; %.1f submits a frame carried such lists", (w[0] - wwas[0]) / f, (unsigned)w[6], (w[1] - wwas[1]) / f, (w[2] - wwas[2]) / f, (w[3] - wwas[3]) / f, (w[4] - wwas[4]) / f, (w[5] - wwas[5]) / f);
            memcpy(wwas, w, sizeof wwas);
        }
    }
    if (OnMainThread() && g_worldInViewMs) {   // F4RHI_TESTMENU=PauseMenu (test, default off): the pause menu opened without the keyboard N seconds after the world is in view (F4RHI_TESTMENU_AFTER, default 10), a picture 3 s later (f4rhi_shots\testmenu_pause_nn.bmp); it stays open
        static int st = -1; static double after = 10000, openedAt = 0; if (st < 0) { st = EnvIs("F4RHI_TESTMENU", "PauseMenu") ? 1 : 0; char e[16]; if (GetEnvironmentVariableA("F4RHI_TESTMENU_AFTER", e, sizeof e) && atof(e) > 0) after = atof(e) * 1000; }
        const double nowT = NowMs();
        if (st == 1 && nowT - g_worldInViewMs > after) { st = 2; openedAt = nowT; reinterpret_cast<void (*)()>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0xb7f980))(); Log("test menu: PauseMenu::TogglePauseMenu called %.0f s after the world came into view (F4RHI_TESTMENU=PauseMenu); a picture follows in 3 s", after / 1000); }
        else if (st == 2 && nowT - openedAt > 3000) { st = 3; strncpy_s(g_shotName, "testmenu_pause", _TRUNCATE); Log("test menu: picture testmenu_pause asked for"); }
    }
    IntroSkip("at a present");
    {   // Unattended tests without the keyboard. F4RHI_CONSOLE_MENU="load <save>": console commands run at the main menu (8 s after game data is loaded).
        // F4RHI_CONSOLE="tai|set gamehour to 12": commands run once the save is in the world. Console::ExecuteCommand (exe+0x125b4a0) queues the text;
        // Main::OnIdle runs the queue on this, the main, thread. "In the world" is taken from frame times: 200 of the last 300 frames over 8 ms
        // (menus and loading screens run at the display's rate), or in native mode from the draw count ("world: in view", 4 s before), since frames in the
        // world can be shorter than 8 ms there; no sooner than 15 s after the menu commands.
        static int state = 0; static char menu[512], text[32000]; static double last = 0, loadedAt = 0, menuAt = 0; static unsigned char ring[300]; static int at = 0, slow = 0;
        if (state == 0) { bool m = GetEnvironmentVariableA("F4RHI_CONSOLE_MENU", menu, sizeof menu) != 0, w = GetEnvironmentVariableA("F4RHI_CONSOLE", text, sizeof text) != 0; state = m ? 1 : w ? 2 : 3; }
        if (state < 3 && OnMainThread()) {
            char* exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); double now = NowMs(), dt = now - last; last = now;
            bool loaded = *reinterpret_cast<void**>(exe + RVA(0x5adb420)) && *reinterpret_cast<bool*>(exe + RVA(0x5aa425d));
            auto run = [exe](char* list) { int n = 0; for (char* c = list; c && *c; ) { char* bar = strchr(c, '|'); if (bar) *bar = 0; if (*c) { int kd = 0, kc = 0; if (!strncmp(c, "options ", 8)) optwin::Console(c + 8); else if (sscanf_s(c, "key %d %x", &kd, &kc) == 2) optwin::TestKey(kd, kc); else if (!strncmp(c, "shot ", 5)) strncpy_s(g_shotName, c + 5, _TRUNCATE); else reinterpret_cast<void (*)(const char*)>(exe + RVA(0x125b4a0))(c); ++n; } c = bar ? bar + 1 : nullptr; } return n; };
            if (loaded && !loadedAt) loadedAt = now;
            {   // F4RHI_MENUSHOTS=1 (test): two pictures of the main menu, with F4RHI_LOADSCALE off (3 s after game data is loaded) and on (6.5 s after); needs any F4RHI_CONSOLE_MENU
                static const bool shots = EnvIs("F4RHI_MENUSHOTS", "1"); static int at2 = 0; const double t = loadedAt ? now - loadedAt : 0;
                if (shots && !t && at2 == 0) LoadScaleAsk(0);
                if (shots && at2 == 0 && t > 3000) { at2 = 1; strcpy_s(g_shotName, "menu_was"); }
                else if (shots && at2 == 1 && t > 4000) { at2 = 2; LoadScaleAsk(1); }
                else if (shots && at2 == 2 && t > 6500) { at2 = 3; strcpy_s(g_shotName, "menu_full"); }
                else if (shots && at2 == 3 && t > 7500) { at2 = 4; Log("menu shots: done"); }
            }
            {   // F4RHI_FIRSTSHOTS=1 (test): what is seen 1 s and 5 s after the first arrival, before the list has set anything: two pictures, and the lists of what is gone (f4rhi_gone_1.txt, _5.txt)
                static const bool first = EnvIs("F4RHI_FIRSTSHOTS", "1"); static int at3 = 0; const double t = first && g_worldInViewMs ? now - g_worldInViewMs : 0;
                if (t > (at3 ? 5000 : 1000) && at3 < 2) { char c[24]; sprintf_s(c, "classic objgone %d", at3 ? 5 : 1); run(c); strcpy_s(g_shotName, at3 ? "quick_first_5" : "quick_first_1"); ++at3; }
            }
            static char* left = menu; static double till = 0; static int ranAll = 0;   // "wait N" between them: N seconds; "key DEVICE CODE": a key of the menu's (options/options_window.inl)
            if (state == 1 && loaded && now - loadedAt > 8000 && now >= till) { bool held = false; while (left && *left && !held) { char* bar = strchr(left, '|'); if (bar) *bar = 0; char* const c = left; left = bar ? bar + 1 : nullptr; if (!strncmp(c, "wait ", 5)) { till = now + atof(c + 5) * 1000; held = true; } else ranAll += run(c); } if (!held) { const int n = ranAll; menuAt = now; state = text[0] ? 2 : 3; Log("console: ran %d command(s) from F4RHI_CONSOLE_MENU; the list for the world has %zu characters", n, strlen(text)); } }
            else if (state == 2 && loaded) {
                unsigned char v = dt > 8.0; slow += v - ring[at]; ring[at] = v; at = (at + 1) % 300;
                // F4RHI_CONSOLE_AFTER=N (test): start N seconds after the menu commands whatever the frame times are (outside native mode a fast card stays under 8 ms in the world)
                static double after = -1; if (after < 0) { char e[16]; after = GetEnvironmentVariableA("F4RHI_CONSOLE_AFTER", e, sizeof e) ? atof(e) * 1000 : 0; }
                if ((slow >= 200 || (g_worldInViewMs && now - g_worldInViewMs > 4000) || (after > 0 && menuAt && now - menuAt > after)) && now - menuAt > 15000) { state = 4; Log("console: ran 0 command(s) from F4RHI_CONSOLE (in the world): starting"); }
                else if (menuAt && now - menuAt > 25000) { static bool said = false; if (!said) { said = true; Log("console: the list of F4RHI_CONSOLE (%zu characters) has not begun: %d of 300 frames were slow, the world has been in view for %.1f s", strlen(text), slow, g_worldInViewMs ? (now - g_worldInViewMs) / 1000 : 0.0); } }
            }
        }
        if (state == 4 && OnMainThread()) {   // the list, one entry at a time; "wait N" holds the rest back N seconds
            // Entries of the list that are not console commands (all count frames of the main thread only, so loading screens, which another thread draws, do not count):
            //   wait N           the rest is held back N seconds
            //   settle           held back until the draw count of five half-second stretches in a row is over 100 a frame and within 3% (30 s at most): the cell is loaded and shown
            //   things N         held back until the single things of a true interior are worked out (roomthings.inl), N seconds at most; the log says how long it took
            //   shot NAME        this frame is saved as f4rhi_shots\NAME_nn.bmp
            //   measure NAME N   frame times and draw counts over the next N seconds go to the log under NAME; the rest is held back meanwhile
            //   measure& NAME N  the same, and the rest goes on (a walk with several goals); besides, how he went and what the cutaway takes of the game's thread
            static char* next = text; static double holdUntil = 0, clock = 0, prev = 0; double real = NowMs(), dtReal = prev ? real - prev : 0; clock += dtReal < 100 ? dtReal : 100; prev = real; double now = clock; char* exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr));   // a clock that stands still while the main thread is busy loading
            static UINT64 drawsWas = 0; UINT64 drawsNow = g.mode == 3 ? N11_Draws() : 0; double frameDraws = (double)(drawsNow - drawsWas); drawsWas = drawsNow;
            static bool settling = false; static int winN = 0, good = 0; static double winSum = 0, winPrev = 0, settleEnd = 0;
            static double settleFrom = 0, awayMs = 0; static char settleTrail[400]; static size_t trailAt = 0;   // diagnostics: when the settle began, the longest stretch without a main-thread present since then, the windows' averages
            static bool waitLoad = false; if (dtReal > 1000) { Log("console: the main thread presented again after %.1f s (a load)", dtReal / 1000); if (settling && dtReal > awayMs) awayMs = dtReal; waitLoad = false; }
            static double waitLoadEnd = 0; if (waitLoad && real > waitLoadEnd) { waitLoad = false; Log("console: loaded: no load seen in 15 s (it took under a second, or there was none); the list goes on"); }
            // `loaded` in the list: the rest waits for this (so that `profile` and `measure` can cover the first seconds after a load)
            // F4RHI_FRAMELIST=1: every frame of the main thread while the console list is alive, in ms, one a line, into f4rhi_frames.txt in the game's folder; "# command" lines mark the list's game commands (hitch counts over a fixed route)
            { static bool asked = false; if (!asked) { asked = true; if (EnvIs("F4RHI_FRAMELIST", "1")) fopen_s(&g_frameList, "f4rhi_frames.txt", "w"); }
              if (g_frameList) { static unsigned n = 0; fprintf(g_frameList, "%.2f\n", dtReal); if ((++n & 255) == 0) fflush(g_frameList); } }
            static std::vector<float> settleMs;   // the frames of the settle (the load itself left out): where the time after a load goes
            static double costWas[9]; double costNow[9]; for (int i = 0; i < 9; ++i) { costNow[i] = g_cost[i] - costWas[i]; costWas[i] = g_cost[i]; }
            if (settling) {
                if (dtReal <= 1000) settleMs.push_back((float)dtReal); else settleMs.clear();
                static int slowSaid = 0; static const bool slowLog = EnvIs("F4RHI_SLOWLOG", "1"); if (settleMs.size() <= 1) slowSaid = 0;
                if (slowLog && dtReal > 30 && dtReal <= 1000 && slowSaid++ < 60) Log("console: settle: frame %zu took %.0f ms; the DLL's ray tracing scene in it: read-backs %.1f, caster feed %.1f, rest of the gather %.1f, new structures %.1f (%.0f built), instances %.1f, skinned %.1f, top level %.1f, waits for its own lists %.1f ms",
                    settleMs.size(), dtReal, costNow[0], costNow[1], costNow[2] - costNow[1], costNow[3], costNow[8], costNow[4], costNow[5], costNow[6], costNow[7]);
                winSum += frameDraws;
                if (++winN == 80) {
                    double a = winSum / winN; bool ok = a > 100 && winPrev > 0 && fabs(a - winPrev) <= 0.03 * a; good = ok ? good + 1 : 0; winPrev = a; winSum = 0; winN = 0;
                    if (trailAt + 12 < sizeof settleTrail) trailAt += snprintf(settleTrail + trailAt, sizeof settleTrail - trailAt, " %.0f", a);
                    if (good >= 5 || now > settleEnd) { settling = false; loadprof::Settled(); Log("console: settle: %.0f draws a frame%s", a, good >= 5 ? "" : " (not steady; gave up at the cap, 30 s unless \"settle N\" named another)"); Log("console: settle took %.1f s, of which %.1f s without a present of the main thread; 80-frame windows, draws a frame:%s", (real - settleFrom) / 1000, awayMs / 1000, settleTrail);
                        if (!settleMs.empty()) {
                            std::vector<float> s = settleMs; std::sort(s.begin(), s.end()); double sum = 0, slow = 0; size_t n = s.size(), slowN = 0; const float med = s[n / 2];
                            for (float v : s) { sum += v; if (v > 30) { slow += v; ++slowN; } }
                            Log("console: settle: %zu frames after the load took %.2f s: median %.2f ms (%.2f s at the median), %zu frames over 30 ms took %.2f s, the five longest %.0f %.0f %.0f %.0f %.0f ms",
                                n, sum / 1000, med, med * n / 1000, slowN, slow / 1000, s[n - 1], n > 1 ? s[n - 2] : 0.f, n > 2 ? s[n - 3] : 0.f, n > 3 ? s[n - 4] : 0.f, n > 4 ? s[n - 5] : 0.f);
                            settleMs.clear();
                        } }
                }
            }
            static struct { bool on; char name[64]; double until; std::vector<float> ms; std::vector<unsigned char> kind; unsigned long long geo[4], stateOnly; long late; double lateMs; bool goesOn; std::vector<float> cut, at; double asked; unsigned long long askedN; } meas;   // cut: the cutaway's part of the game's thread, a frame; at: where he was, x y z
            const int sunKind = g_sunKind; g_sunKind = 0;
            if (meas.on) {
                meas.ms.push_back((float)dtReal); meas.kind.push_back((unsigned char)sunKind); if (meas.goesOn) { float p[8] = {}; ReadPlayerPlace(p); meas.at.insert(meas.at.end(), p + 4, p + 7); meas.cut.push_back((float)g_cutMs); }
                if (now >= meas.until && !meas.ms.empty()) {
                    meas.on = false; std::vector<float> s = meas.ms; std::sort(s.begin(), s.end()); double sum = 0; for (float v : s) sum += v; size_t n = s.size();
                    unsigned long long q[4] = {}; if (g.mode == 3) N11_GeoStats(q); double f = (double)n;
                    Log("measure %s: %zu frames, average %.2f ms, median %.2f ms, 1%% low %.2f ms, worst %.2f ms; draws a frame: %.0f through packets (%.0f packets in %.0f runs, %.2f of them state only), %.0f through calls",
                        meas.name, n, sum / n, s[n / 2], s[(size_t)(n * 0.99)], s[n - 1], (q[2] - meas.geo[2]) / f, (q[1] - meas.geo[1]) / f, (q[0] - meas.geo[0]) / f, (g_geoStateOnly - meas.stateOnly) / f, ((q[3] - meas.geo[3]) - (q[2] - meas.geo[2])) / f);
                    { size_t over = 0; for (float v : s) if (v > s[n / 2] * 1.5f) ++over; const long late = scenejobs::g_feed.onFrameThread.load() - meas.late; Log("measure %s: %zu frames over 1.5 x the median; %ld builds came before the feed's thread, %.2f ms each on the frame thread", meas.name, over, late, late > 0 ? (scenejobs::g_feed.lateSum - meas.lateMs) / late : 0.0); }
                    {   // by what the sun's cascades did on the frame (F4RHI_SUNCASCADES): are the long frames the ones that accumulate?
                        double ks[4] = {}; size_t kn[4] = {}, kslow[4] = {}; const float lim = s[n / 2] * 1.5f; bool any = false;
                        for (size_t i = 0; i < n && i < meas.kind.size(); ++i) { const int k = meas.kind[i] & 3; ks[k] += meas.ms[i]; ++kn[k]; if (meas.ms[i] > lim) ++kslow[k]; any |= k >= 2; }
                        if (any) Log("measure %s: by the sun's cascades on the frame, frames / average ms / frames over 1.5 x the median: all drawn %zu / %.2f / %zu; accumulated but not drawn %zu / %.2f / %zu; left out %zu / %.2f / %zu; not asked %zu / %.2f / %zu",
                            meas.name, kn[1], kn[1] ? ks[1] / kn[1] : 0, kslow[1], kn[2], kn[2] ? ks[2] / kn[2] : 0, kslow[2], kn[3], kn[3] ? ks[3] / kn[3] : 0, kslow[3], kn[0], kn[0] ? ks[0] / kn[0] : 0, kslow[0]);
                    }
                    if (g_cutTimed = false; meas.goesOn) {   // the frames on which he was on his way (over 60 units a second, looked at over ten frames), how far he came, and what the cutaway took of the game's thread
                        const auto pct = [](std::vector<float> v, double k) { if (v.empty()) return 0.f; std::sort(v.begin(), v.end()); return v[(std::min)(v.size() - 1, (size_t)(v.size() * k))]; };
                        std::vector<float> way, cutWay; double far_ = 0, clock_ = 0, stop = 0, stopped = 0, cutSum = 0; std::vector<double> at_(n); bool began = false;
                        for (size_t i = 0; i < n; ++i) { clock_ += meas.ms[i]; at_[i] = clock_; cutSum += meas.cut[i]; const float* p = &meas.at[i * 3]; if (i) far_ += sqrt((double)(p[0] - p[-3]) * (p[0] - p[-3]) + (double)(p[1] - p[-2]) * (p[1] - p[-2]) + (double)(p[2] - p[-1]) * (p[2] - p[-1]));
                            if (i < 10) continue; const float* o = &meas.at[(i - 10) * 3]; const bool goes = hypot(p[0] - o[0], p[1] - o[1]) / (at_[i] - at_[i - 10]) * 1000 > 60;
                            if (goes) { way.push_back(meas.ms[i]); cutWay.push_back(meas.cut[i]); if (began) stopped = (std::max)(stopped, stop); began = true; stop = 0; } else stop += meas.ms[i]; }
                        double asked = 0; unsigned long long askedN = 0; objcut::Asked(&asked, &askedN);
                        Log("measure %s: on his way %zu frames, median %.2f ms, 99th %.2f ms, worst %.2f ms; he went %.0f units, the longest stop %.2f s", meas.name, way.size(), pct(way, 0.5), pct(way, 0.99), pct(way, 1), far_, stopped / 1000);
                        Log("measure %s: the game's thread, the cutaway alone: average %.4f ms, median %.4f, 99th %.4f, worst %.4f; on his way median %.4f, 99th %.4f, worst %.4f; its answers to the draws besides: %.4f ms a frame", meas.name, cutSum / n, pct(meas.cut, 0.5), pct(meas.cut, 0.99), pct(meas.cut, 1), pct(cutWay, 0.5), pct(cutWay, 0.99), pct(cutWay, 1), askedN > meas.askedN ? (asked - meas.asked) / (askedN - meas.askedN) : 0.0); parts::End(meas.name, n);
                    }
                    PROCESS_MEMORY_COUNTERS_EX pm = {}; pm.cb = sizeof pm; if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm), sizeof pm)) Log("measure %s: process private bytes %.0f MB, working set %.0f MB", meas.name, pm.PrivateUsage / 1048576.0, pm.WorkingSetSize / 1048576.0);
                }
            }
            static double profUntil = 0; if (profUntil && now >= profUntil) { profUntil = 0; prof::ask = 2; }
            static double thingsFrom = 0, thingsCap = 0, thingsSince = 0, thingsWorst = 0; static int thingsFrames = 0, thingsLong = 0; if (thingsCap) { int things = 0; ++thingsFrames; if (dtReal > thingsWorst) thingsWorst = dtReal; if (dtReal > 30) ++thingsLong; if (!roomthings::Ready(&things)) thingsSince = 0; else if (!thingsSince) thingsSince = real; const bool ok = thingsSince && real - thingsSince > 1200; if (ok || real > thingsCap) { Log("console: things: %s %.1f s after the word (%d things); frames meanwhile and 1.2 s after: %d, the longest %.1f ms, %d over 30 ms", ok ? "ready" : "NOT READY, gave up", ((ok ? thingsSince : real) - thingsFrom) / 1000, things, thingsFrames, thingsWorst, thingsLong); thingsCap = 0; } }
            while (state == 4 && (now >= holdUntil || byobjects::LogStopped()) && !settling && !waitLoad && !thingsCap && (!meas.on || meas.goesOn) && !BurstOn() && !g_shotName[0] && !campath::Holding() && !byobjects::LogHolds()) {   // (a shot waits a few frames for its jitter step: the list waits with it)
                if (!next || !*next) { state = 3; Log("console: list finished"); break; }
                char* bar = strchr(next, '|'); if (bar) *bar = 0; char* c = next; next = bar ? bar + 1 : nullptr;
                if (byobjects::LogStopped() && strncmp(c, "classic cutlog", 14)) { holdUntil = 0; continue; }   // (tests: a walk that has ended early: classic/cutlog.inl)
                if (!strncmp(c, "wait ", 5)) holdUntil = now + atof(c + 5) * 1000;
                else if (!strcmp(c, "settle") || !strncmp(c, "settle ", 7)) { const double settleCap = c[6] && atof(c + 7) > 0 ? atof(c + 7) : 30; if (g.mode == 3) { settling = true; winN = good = 0; winSum = winPrev = 0; settleEnd = now + settleCap * 1000;   /* "settle N": gives up after N seconds instead of 30 */ settleFrom = real; awayMs = 0; trailAt = 0; settleMs.clear(); settleTrail[0] = 0; } else holdUntil = now + 5000; }
                else if (!strncmp(c, "walk ", 5)) { if (!campath::WalkTo(c + 5)) Log("console: walk %s: no recorded walk is played (F4RHI_PATH=play)", c + 5); }   // camera/path.inl: the played walk stands still at that second ("walk go": on)
                else if (!strncmp(c, "options ", 8)) { if (!optwin::Console(c + 8)) Log("console: %s: not done", c); }   // options/options_window.inl (tests)
                else if (!strncmp(c, "shot ", 5)) { strncpy_s(g_shotName, c + 5, _TRUNCATE); }
                else if (!strncmp(c, "step ", 5)) {   // "step AHEAD RIGHT UP": the player moved by so many units as seen from where they look (tests)
                    float p[8] = {}, by[3] = {}; char line[96]; sscanf_s(c + 5, "%f %f %f", &by[0], &by[1], &by[2]);
                    if (ReadPlayerPlace(p)) { const float sn = sinf(p[2]), cs = cosf(p[2]); const float to[3] = { p[4] + sn * by[0] + cs * by[1], p[5] + cs * by[0] - sn * by[1], p[6] + by[2] };
                        for (int k = 0; k < 3; ++k) { snprintf(line, sizeof line, "player.setpos %c %.1f", "xyz"[k], to[k]); reinterpret_cast<void (*)(const char*)>(exe + RVA(0x125b4a0))(line); } Log("console: %s: now at %.1f %.1f %.1f", c, to[0], to[1], to[2]); } }
                else if (!strncmp(c, "burst ", 6)) { BurstAsk(c + 6); holdUntil = now + 1500; }   // burst.inl: N consecutive frames of a part of the picture, and what the ray scene held in each
                else if (!strcmp(c, "pipboylight")) {   // test: the player's Pip-Boy light (or headlamp) switched without the key: PlayerCharacter::TogglePipboyLight 0x140eb9380 (the sound, ShowPipboyLight(!on, false), the HUD's note), as the game's own handler calls it
                    void* player = *reinterpret_cast<void**>(exe + RVA(0x5aa4388));
                    if (player) { reinterpret_cast<void (*)(void*)>(exe + RVA(0xeb9380))(player); Log("console: pipboylight: PlayerCharacter::TogglePipboyLight called; the light is now %s", *reinterpret_cast<void**>(reinterpret_cast<char*>(player) + 0xc38) ? "on" : "off"); }
                    else Log("console: pipboylight: no player yet"); }
                else if (!strncmp(c, "env ", 4)) { char* eq = strchr(c, '='); if (eq) { *eq = 0; SetEnvironmentVariableA(c + 4, eq + 1); Log("console: env %s=%s", c + 4, eq + 1); } }   // test: a tuning switch that is read again while the game runs
                else if (!strncmp(c, "opt ", 4)) {   // test: "opt F4RHI_NAME=VALUE": a live option changed for this run as the menu would, without writing f4rhi.ini
                    char* eq = strchr(c + 4, '='); if (eq) { *eq = 0; SetEnvironmentVariableA(c + 4, eq + 1); const bool took = OptionApply(0, c + 4, eq + 1); Log("console: opt %s = %s%s", c + 4, eq + 1, took ? "" : " (not a live option)"); } }
                else if (!strcmp(c, "pagetest")) { if (!GameNew()) gamemenu::Test(); }
                else if (!strcmp(c, "pausemenu")) { reinterpret_cast<void (*)()>(exe + RVA(0xb7f980))(); Log("console: pausemenu: PauseMenu::TogglePauseMenu called (the menu opens, or closes when it is up, at the next processing of the interface's messages)"); }   // test: the pause menu without the keyboard (F4RHI_MENUSCALE)
                else if (!strncmp(c, "things ", 7)) { thingsFrom = real; thingsSince = thingsWorst = 0; thingsFrames = thingsLong = 0; thingsCap = real + (std::max)(1.0, atof(c + 7)) * 1000; }
                else if (!strcmp(c, "loaded")) { waitLoad = true; waitLoadEnd = real + 15000; }   // (a load shorter than a second is not seen: after 15 s the list goes on)
                else if (!strncmp(c, "dlssdump", 8)) { strncpy_s(g_dlssDump, c[8] == ' ' ? c + 9 : "dlss", _TRUNCATE); }   // DLSS's inputs of the next frame as pictures (F4RHI_DlssGame)
                else if (!strncmp(c, "profile ", 8)) { char* sp = strrchr(c, ' '); double secs = sp > c + 8 ? atof(sp + 1) : 10; if (sp > c + 8) *sp = 0; strncpy_s(prof::label, c + 8, _TRUNCATE); prof::ask = 1; profUntil = now + secs * 1000; holdUntil = profUntil; }
                else if (!strncmp(c, "geo ", 4)) { g_geoHold = atoi(c + 4) == 0; Log("console: draw packets %s", g_geoHold ? "refused from here on" : "taken again"); }
                else if (!strncmp(c, "split ", 6)) { g_geoSplit = atoi(c + 6); Log("console: draw packets split after %d textures or views", g_geoSplit); }
                else if (!strncmp(c, "classic ", 8)) { if (GameNew()) Log("console: %s: only in 1.10.163", c); else if (!meter::Console(c + 8) && !armlight::Console(c + 8) && !floattext::Console(c + 8) && !aimed::Console(c + 8) && !outline::Console(c + 8) && !visibility::Console(c + 8) && !byobjects::LogConsole(c + 8) && !persons::Console(c + 8) && !parts::Console(c + 8)) classic::Console(c + 8); }
                else if (!strncmp(c, "turn ", 5)) holdUntil = now + cullglue::TurnStart(c + 5) * 1000;   // turn FROM TO SECONDS: player.setangle z every frame (culling tests)
                else if (!strcmp(c, "feedtrace")) scenejobs::g_feedMarkCount = 0;   // hitch\scene_jobs.inl
                else if (!strncmp(c, "spin ", 5)) cullglue::TurnStart(c + 5);   // the same turn, and the list goes on at once ("spin 0 360 6|measure NAME 6")
                else if (!strncmp(c, "loadprof ", 9)) loadprof::Mark(c + 9);
                else if (!strncmp(c, "doortest ", 9)) { if (GameNew()) Log("console: doortest: only in 1.10.163"); else doorpreload::Console(c + 9); }
                else if (!strncmp(c, "ramplog ", 8)) { g_rampLogStart = true; g_rampLogUntil = real + atof(c + 8) * 1000.0; }   // the present-time block compares with NowMs, not with this list's clock
                else if (!strncmp(c, "loadflags ", 10)) { loadprof::g_loadFlags = (unsigned)strtoul(c + 10, nullptr, 0) & 1u; Log("console: load flags 0x%x", loadprof::g_loadFlags.load()); }
                else if (!strncmp(c, "fpscap ", 7)) { g_fpsCap = atoi(c + 7) > 0 ? atoi(c + 7) : 0; Log("console: presents held to %d a second (0: not held)", g_fpsCap.load()); }
                else if (!strncmp(c, "reflex", 6)) ReflexConsole(c);
        else if (!strncmp(c, "fgshot ", 7)) FgShotAsk(c + 7);   // a generated picture and its two neighbours (F4RHI_FG)
                else if (!strncmp(c, "hdrdebug ", 9)) HdrOutConsole(c + 9);   // F4RHI_HDR hunk 3 of 6
                else if (!strncmp(c, "frametime ", 10)) { g_frameTimeFlags = (unsigned)strtoul(c + 10, nullptr, 0) & 0xff7fu; Log("console: frame time flags 0x%x", g_frameTimeFlags.load()); }
                else if (!strncmp(c, "suncascades ", 12)) { g_sunPlan = atoi(c + 12) & 0x5f; if (!(g_sunPlan & 1)) g_sunPlan = 0; Log("console: sun cascades plan %d", g_sunPlan); }
                // A7 tests of the window, done from a thread of their own so that the window's messages reach the game where it
                // reads its messages (not in the middle of this call):
                //   window W H       the window gets a client area of W x H (Win32), then the game is asked to take the new size (RendererData.requestWindowSizeChange, which its Begin acts on: WindowSizeChanged, ResizeBuffers(0, 0), its targets made again)
                //   fullscreen 0|1   SetFullscreenState on the game's swap chain, then the same request (the game sees the changed state)
                //   minimise, restore
                else if (rendererData && (!strncmp(c, "window ", 7) || !strncmp(c, "fullscreen ", 11) || !strcmp(c, "minimise") || !strcmp(c, "restore"))) {
                    auto* rd = static_cast<game::RendererData*>(rendererData); HWND w = g_gameWindow; IDXGISwapChain* sc = rd->renderWindow[0].swapChain;
                    int kind = c[0] == 'w' ? 0 : c[0] == 'f' ? 1 : c[0] == 'm' ? 2 : 3, a = 0, b = 0; if (kind == 0) sscanf_s(c + 7, "%d %d", &a, &b); else if (kind == 1) a = atoi(c + 11);
                    Log("console: %s (window %dx%d as the game has it, fullScreen %d)", c, rd->renderWindow[0].width, rd->renderWindow[0].height, rd->fullScreen);
                    std::thread([=] {
                        if (kind == 0 && a > 0 && b > 0) {
                            RECT r = { 0, 0, a, b }; AdjustWindowRectEx(&r, (DWORD)GetWindowLongPtrA(w, GWL_STYLE), FALSE, (DWORD)GetWindowLongPtrA(w, GWL_EXSTYLE));
                            BOOL ok = SetWindowPos(w, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                            RECT cr = {}; GetClientRect(w, &cr); Log("test: window resized (%d), client area now %ldx%ld", ok, cr.right, cr.bottom);
                            rd->newWidth = (unsigned)cr.right; rd->newHeight = (unsigned)cr.bottom; rd->requestWindowSizeChange = true;
                        } else if (kind == 1 && g_background) { Log("test: fullscreen left out (F4RHI_BACKGROUND: it would cover the desktop)");
                        } else if (kind == 1 && sc) {
                            HRESULT hr = sc->SetFullscreenState(a != 0, nullptr); Sleep(300);
                            RECT cr = {}; GetClientRect(w, &cr); Log("test: SetFullscreenState(%d) -> 0x%08lx, client area now %ldx%ld", a, hr, cr.right, cr.bottom);
                            rd->newWidth = (unsigned)cr.right; rd->newHeight = (unsigned)cr.bottom; rd->requestWindowSizeChange = true;
                        } else if (kind == 2) { ShowWindow(w, g_background ? SW_SHOWMINNOACTIVE : SW_MINIMIZE); Log("test: window minimised (iconic %d)", IsIconic(w)); }
                        else if (kind == 3) { ShowWindow(w, g_background ? SW_SHOWNOACTIVATE : SW_RESTORE); Log("test: window restored (iconic %d)", IsIconic(w)); }
                    }).detach();
                }
                else if (!strncmp(c, "lightcensus", 11)) { strncpy_s(g_lightCensusName, c[11] == ' ' ? c + 12 : "", _TRUNCATE); g_lightCensusAsk = 1; Log("console: lightcensus %s (the next frame the lamps' pass runs)", g_lightCensusName); }   // docs/port/rt_lights.md 8
                else if (!strncmp(c, "measure ", 8) || !strncmp(c, "measure& ", 9)) { g_cutTimed = meas.goesOn = c[7] == '&'; g_cutMs = 0; if (meas.goesOn) { ++c; meas.cut.clear(); meas.at.clear(); objcut::Asked(&meas.asked, &meas.askedN); parts::Begin(); } char* sp = strrchr(c, ' '); double secs = sp > c + 8 ? atof(sp + 1) : 5; if (sp > c + 8) *sp = 0; strncpy_s(meas.name, c + 8, _TRUNCATE); meas.ms.clear(); meas.kind.clear(); meas.until = now + secs * 1000; meas.on = true; memset(meas.geo, 0, sizeof meas.geo); if (g.mode == 3) N11_GeoStats(meas.geo); meas.stateOnly = g_geoStateOnly; meas.late = scenejobs::g_feed.onFrameThread.load(); meas.lateMs = scenejobs::g_feed.lateSum; }
                else if (*c) { reinterpret_cast<void (*)(const char*)>(exe + RVA(0x125b4a0))(c); Log("console: %s", c); if (g_frameList) { fprintf(g_frameList, "# %s\n", c); fflush(g_frameList); } }
            }
        }
    }
    {   // F4RHI_FREEZE=1 (a diagnostic, off, live): one finished picture is shown again and again while the game goes on drawing at its own pace. What still flickers then is not in the picture: it is the display's doing
        static bool on = false; static UINT64 readAt = 0; static ComPtr<ID3D11Texture2D> kept; if (g_presentIndex - readAt >= 15) { readAt = g_presentIndex; on = EnvIs("F4RHI_FREEZE", "1"); if (!on) kept.Reset(); }
        const game::RendererData* r = static_cast<const game::RendererData*>(rendererData); ComPtr<ID3D11Texture2D> bb;
        if (on && r && r->renderWindow[0].swapChain && SUCCEEDED(r->renderWindow[0].swapChain->GetBuffer(0, IID_PPV_ARGS(&bb)))) { ComPtr<ID3D11Device> dev; bb->GetDevice(&dev); ComPtr<ID3D11DeviceContext> cx; dev->GetImmediateContext(&cx);
            if (!kept) { D3D11_TEXTURE2D_DESC d; bb->GetDesc(&d); d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.MiscFlags = 0; d.Usage = D3D11_USAGE_DEFAULT; d.CPUAccessFlags = 0; if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &kept))) cx->CopyResource(kept.Get(), bb.Get()); }
            else cx->CopyResource(bb.Get(), kept.Get()); }
    }
    campath::Counter(static_cast<const game::RendererData*>(rendererData)); optwin::Frame(static_cast<const game::RendererData*>(rendererData));
    if (BurstOn() && rendererData) { const game::RendererData* r = static_cast<const game::RendererData*>(rendererData); ComPtr<ID3D11Texture2D> bb; if (r->renderWindow[0].swapChain && SUCCEEDED(r->renderWindow[0].swapChain->GetBuffer(0, IID_PPV_ARGS(&bb)))) BurstFrame(bb.Get()); }
    if (g_shotName[0] && !rendererData) g_shotName[0] = 0;
    if (g_shotName[0]) {   // "shot NAME" in the F4RHI_CONSOLE list (in every mode, Direct3D 11 only included)
        // Taken at one fixed step of the game's eight-step temporal jitter (DAT_146541ef4, the largest x of eight frames), so that two shots of a
        // still scene are the same picture and not two phases of the anti-aliasing.
        static int named = 0, nSeen = 0; static float seen[8]; const float jx = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x6541ef4)); bool fire = false;
        if (nSeen < 8) seen[nSeen++] = jx; else { float mx = seen[0]; for (float v : seen) if (v > mx) mx = v; fire = jx >= mx || ++nSeen > 24; }
        { static const bool dumps = EnvIs("F4RHI_DLSS_RR_DUMP", "1") || GetEnvironmentVariableA("F4RHI_DUMPRT", nullptr, 0) > 0; if (dumps) fire = g_shotDumped || ++nSeen > 60; g_shotDumped = false; }   // with a dump asked for: the frame that was dumped, whatever its jitter step
        { static const bool any = EnvIs("F4RHI_SHOTANY", "1"); if (any) fire = true; }   // whatever the jitter step: to see what changes with it
        if (fire) {
            const game::RendererData* r = static_cast<const game::RendererData*>(rendererData); ComPtr<ID3D11Texture2D> bb;
            if (r->renderWindow[0].swapChain && SUCCEEDED(r->renderWindow[0].swapChain->GetBuffer(0, IID_PPV_ARGS(&bb)))) SaveShot(named++, g_presentIndex, bb.Get(), g_shotName);
            { float p[8] = {}; if (ReadPlayerPlace(p)) Log("shot %s: the player stands at %.1f %.1f %.1f (player.setpos x/y/z), facing %.1f degrees (player.setangle z), pitch %.1f", g_shotName, p[4], p[5], p[6], p[2] * 57.29578f, p[0] * 57.29578f);
          VideoMemoryLog(g_shotName);
          MaskShot(r, renderTargetManager, g_shotName);   // F4RHI_MASKSHOT=1 (a diagnostic; nothing when unset)
          Log("shot %s: sun mask of this frame: %s (soft on %llu frames so far, one-ray on %llu); to the sun %.3f %.3f %.3f (read %d), z so far %.3f to %.3f", g_shotName, g_sunMaskPath == 1 ? "soft" : g_sunMaskPath == 2 ? "ONE-RAY" : "none", g_sunMaskSoft, g_sunMaskHard, g_rtToSun[0], g_rtToSun[1], g_rtToSun[2], (int)g_rtToSun[3], g_rtSunZ[0], g_rtSunZ[1]);
            if (g_sceneTopNow) Log("shot %s: the ray tracing scene holds %u instances, %u of them listed this frame by a view or the caster feed", g_shotName, g_sceneTopNow, g_sceneListedNow); }
            g_shotName[0] = 0; nSeen = 0;
        }
    }
    if (!Bridged() || !rendererData || !renderTargetManager) return;
    bool down = (KeyDownState(VK_NUMPAD1) & 0x8000) != 0;
    if (down && !wasDown) { static const char* names[] = { "off", "depth", "normals", "motion vectors", "ray-traced alignment", "ray-traced sun shadows", "sun shadow causes", "alignment offset", "sun shadow caster IDs", "traced scene by object" }; on = (on + 1) % 10; Log("view: %s", names[on]); }
    {
        static bool was5 = false; bool d5 = (KeyDownState(VK_NUMPAD5) & 0x8000) != 0;
        if (d5 && !was5) { g_sunShadows = !g_sunShadows; Log("ray-traced sun shadows %s", g_sunShadows ? "on" : "off"); }
        was5 = d5;
        // numpad * / F4RHI_LOCAL=1: ray-traced shadows for local lights. While they are on, the game's tiled lighting
        // (a compute pass that shades most unshadowed lights in one go, where no mask can be applied) is held off.
        static bool was6 = false, envLocal = false; bool d6 = (KeyDownState(VK_MULTIPLY) & 0x8000) != 0;   // numpad *
        if (!envLocal) { envLocal = true; if (EnvIs("F4RHI_LOCAL", "1")) { g_localShadows = true; Log("ray-traced local light shadows on (F4RHI_LOCAL)"); }
            if (EnvIs("F4RHI_AO", "1")) { g_ambientOcclusion = true; Log("ray-traced ambient occlusion on (F4RHI_AO)"); } }
        static bool was4 = false; bool d4 = (KeyDownState(VK_DIVIDE) & 0x8000) != 0;   // numpad /
        if (d4 && !was4) { g_ambientOcclusion = !g_ambientOcclusion; Log("ray-traced ambient occlusion %s", g_ambientOcclusion ? "on" : "off"); }
        was4 = d4;
        if (d6 && !was6) { g_localShadows = !g_localShadows; Log("ray-traced local light shadows %s", g_localShadows ? "on" : "off"); }
        was6 = d6;
        unsigned char* tiled = reinterpret_cast<unsigned char*>(GetModuleHandleA(nullptr)) + RVA(0x672327c); static int tiledWas = -1;
        // The flag alone is not enough: the game writes it again every frame while it culls the lights (0x142813990:
        // on when its setting at 0x1438c9410 is on and the view holds at least DAT_1438c9428 lights), after this point
        // and before the lights are drawn. So a view with enough lights in it got the tiled pass back, and with it the
        // game's own ambient and unshadowed lights: found at Faneuil Hall, where the whole picture changed between
        // facing 84 and 85 degrees. The setting is what has to be held off (F4RHI_TILEDHOLD=0: the flag only, as before).
        unsigned char* tiledSetting = reinterpret_cast<unsigned char*>(GetModuleHandleA(nullptr)) + RVA(0x38c9410); static int settingWas = -1;
        static const bool holdSetting = !EnvIs("F4RHI_TILEDHOLD", "0"); static long tiledSeen = 0, tiledFrames = 0;
        if (Bridged() && !BadRead(tiled, 1) && !BadRead(tiledSetting, 1)) {
            if (g_localShadows || g_ambientOcclusion || (RtNextFlags() & 8)) {
                if (*tiled) { ++tiledSeen; if (tiledWas < 0) { tiledWas = *tiled; Log("local lights: the game's tiled lighting was on; held off while ray-traced local shadows or ambient occlusion are on"); } *tiled = 0; }
                if (holdSetting && *tiledSetting) { if (settingWas < 0) { settingWas = *tiledSetting; Log("local lights: the game's tiled lighting setting was %d; held at 0 so that the light culling cannot turn the tiled pass back on", settingWas); } *tiledSetting = 0; }
                if (++tiledFrames % 600 == 0) { Log("local lights: the game's tiled lighting flag was found set on %ld of the last 600 frames%s", tiledSeen, holdSetting ? "" : " (the game drew those with its tiled pass; F4RHI_TILEDHOLD=0)"); tiledSeen = 0; }
            }
            else {
                if (tiledWas > 0) { *tiled = (unsigned char)tiledWas; tiledWas = -1; Log("local lights: tiled lighting back on"); }
                if (settingWas > 0) { *tiledSetting = (unsigned char)settingWas; settingWas = -1; }
            }
        }
        // F4RHI_SAO=0: the game's own screen-space ambient obscurance (DrawWorld::ImagespaceSAO 0x142851540) is held off
        // through its setting, bSAOEnable:Display (the value of the setting object at 0x1438c9b20), for this run only.
        // Nothing is written to the user's files. For comparing the picture and the GPU time with and without it.
        {   static const bool saoOff = EnvIs("F4RHI_SAO", "0");
            if (saoOff && Bridged()) {
                unsigned char* sao = reinterpret_cast<unsigned char*>(GetModuleHandleA(nullptr)) + RVA(0x38c9b28); static bool said = false;
                if (!BadRead(sao, 1) && *sao) { if (!said) { said = true; Log("ambient obscurance: the game's own (bSAOEnable:Display) was %d; held at 0 (F4RHI_SAO=0)", *sao); } *sao = 0; }
            }
        }
        // F4RHI_CHARLIGHT (the menu's "NPC self-lighting", live; 0 in the play configuration, 1: the game's own): the game adds
        // one more light to every actor (DrawWorld::DeferredLightsImpl 0x1428529b0, technique 0x4000000, console "cl"), with no shadow
        // and hardly weaker in a dark room than in a lit one, so people seem to glow there, with ray tracing on or off. At 0
        // the game's own switch for it (0x146721bd0, what "cl off" clears) is held off and the game leaves the pass out.
        // Set to 1 it is held on, so that the menu's "On" is true for players with "cl off" in their ini (sStartingConsoleCommand) too.
        // Not set at all: the game's switch is left alone. Nothing is written to the user's files.
        {   static int want = -1, was = -1; static bool asked = false; static UINT64 readAt = 0;
            if (want < 0 || g_presentIndex - readAt >= 30) { char e[8]; readAt = g_presentIndex; asked = f4opt::Env("F4RHI_CHARLIGHT", e, sizeof e) != 0; want = !asked || atoi(e) ? 1 : 0; }
            unsigned char* light = reinterpret_cast<unsigned char*>(GetModuleHandleA(nullptr)) + RVA(0x6721bd0);
            if (Bridged() && !BadRead(light, 1)) {
                if (!want && *light) { if (was < 0) Log("character light: the game's extra light on characters is held off (F4RHI_CHARLIGHT=0)"); was = *light; *light = 0; }
                else if (want && !*light && (was > 0 || asked)) { *light = 1; was = -1; Log("character light: the game's own is on (F4RHI_CHARLIGHT=1)"); }
            }
        }
    }
    g_viewOn = on; scene.on = (on >= 4 || g_sunShadows || g_localShadows || g_ambientOcclusion || (RtNextFlags() & (2 | 8 | 16))) && !(scene.tried && !scene.ok);   // (not once the scene's pipeline has failed for good, e.g. a card without DXR 1.1: nothing would ever take the meshes F4RHI_Geometry queues)   // F4RHI_GI alone needs the scene too (found in the first in-game run: without this the pass never ran)
    { static bool read = false; if (!read) { read = true; char t[32]; if (GetEnvironmentVariableA("F4RHI_MODES", t, sizeof t)) { scene.modeMask = (UINT)strtoul(t, nullptr, 0); Log("shadow-view render modes let in: mask 0x%x", scene.modeMask); } } }
    {   // F4RHI_ALWAYSACTIVE=1 (unattended test runs): the game's own setting bAlwaysActive:General is held on, so the game
        // keeps running, and does not open its pause menu, when its window loses the keyboard
        static int always = -1; if (always < 0) always = EnvIs("F4RHI_ALWAYSACTIVE", "1") ? 1 : 0;
        if (always == 1) {
            char* setting = reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x378e610);   // SettingT at 0x14378e610: value at +8, name at +0x10
            int r = HoldSettingOn(setting, "bAlwaysActive:General");
            if (r == 1) Log("bAlwaysActive:General switched on (F4RHI_ALWAYSACTIVE)");
            if (r < 0) { always = 0; Log("F4RHI_ALWAYSACTIVE: the setting was not found where expected (%d); left alone", r); }
        }
    }
    {   // F4RHI_FRAMESHOTS=1: the finished frame is saved every 240 frames; with F4RHI_AB=1 the sun shadows are switched after each save, so
        // consecutive files show the same view with and without them
        static int shots = -1, ab = 0, number = 0;
        if (shots < 0) { shots = EnvIs("F4RHI_FRAMESHOTS", "1") ? 1 : EnvIs("F4RHI_FRAMESHOTS", "2") ? 4 : 0;   /* 2: four frames in a row each time, to see what changes from one frame to the next */ ab = EnvIs("F4RHI_AB", "1") ? 1 : EnvIs("F4RHI_AB", "2") ? 2 : EnvIs("F4RHI_AB", "3") ? 3 : 0; }   // AB 3: ambient occlusion   // AB 2: the local light shadows are the ones switched
        if (shots && g_presentIndex % 240 >= 100 && g_presentIndex % 240 < 100 + (UINT64)shots) {
            const game::RendererData* r = static_cast<const game::RendererData*>(rendererData); ComPtr<ID3D11Texture2D> bb;
            if (r->renderWindow[0].swapChain && SUCCEEDED(r->renderWindow[0].swapChain->GetBuffer(0, IID_PPV_ARGS(&bb)))) { SaveShot(number % (shots > 1 ? 400 : 40), g_presentIndex, bb.Get(), ab == 3 ? (g_ambientOcclusion ? "frame_ao" : "frame_na") : ab == 2 ? (g_localShadows ? "frame_ll" : "frame_nl") : g_sunShadows ? "frame_rt" : "frame_sm"); ++number; }
        }
        if (ab == 1 && g_presentIndex % 240 == 110) g_sunShadows = !g_sunShadows;
        if (ab == 2 && g_presentIndex % 240 == 110) g_localShadows = !g_localShadows;
        if (ab == 3 && g_presentIndex % 240 == 110) g_ambientOcclusion = !g_ambientOcclusion;
        g_statBucket = ab == 3 ? (g_ambientOcclusion ? 1 : 0) : ab == 2 ? (g_localShadows ? 1 : 0) : (g_sunShadows ? 1 : 0);
    }
    {   // while the ray view is on: numpad 3 switches the reading of the game's rotation matrices, numpad 7 the use of PosAdjust
        static bool was3 = false, was7 = false;
        bool d3 = (KeyDownState(VK_NUMPAD3) & 0x8000) != 0, d7 = (KeyDownState(VK_NUMPAD7) & 0x8000) != 0;
        if (on >= 4 && d3 && !was3) { scene.transposeRotation = !scene.transposeRotation; Log("ray view: rotations %s", scene.transposeRotation ? "transposed" : "as stored"); }
        if (on >= 4 && d7 && !was7) { scene.usePosAdjust = !scene.usePosAdjust; Log("ray view: PosAdjust %s", scene.usePosAdjust ? "subtracted" : "ignored"); }
        static bool was9 = false; bool d9 = (KeyDownState(VK_NUMPAD9) & 0x8000) != 0;
        if (on >= 4 && d9 && !was9) { scene.depthWritersOnly = !scene.depthWritersOnly; Log("ray view: depth writers only: %d", (int)scene.depthWritersOnly); }
        was3 = d3; was7 = d7; was9 = d9;
    }
    wasDown = down;
    if (!on) return;
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    const UINT* dsIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kDepthStencilTargetIds);
    UINT slot = dsIds[game::DS_MAIN];
    static bool described = false;
    if (!described) {   // once, at the first use: what the game's tables hold, so a wrong layout shows in the log
        described = true;
        Log("depth view: ids at +%u: %u %u %u %u; window 0 swap chain %p, back buffer texture %p view %p",
            (unsigned)game::kDepthStencilTargetIds, dsIds[0], dsIds[1], dsIds[2], dsIds[3],
            rd->renderWindow[0].swapChain, rd->renderWindow[0].swapChainRenderTarget.texture, rd->renderWindow[0].swapChainRenderTarget.rtView);
        for (int i = 0; i < 13; ++i) {
            const game::DepthStencilTarget& t = rd->depthStencilTargets[i];
            D3D11_TEXTURE2D_DESC d = {}; if (t.texture) t.texture->GetDesc(&d);
            Log("depth view: slot %d texture %p %ux%u format %u, view %p, depth srv %p", i, t.texture, d.Width, d.Height, d.Format, t.dsView[0], t.srViewDepth);
        }
    }
    ComPtr<ID3D11Texture2D> back = rd->renderWindow[0].swapChainRenderTarget.texture;
    if (!back && rd->renderWindow[0].swapChain) rd->renderWindow[0].swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
    if (slot >= 13 || !back) return;
    ComPtr<ID3D11Texture2D> depth = rd->depthStencilTargets[slot].texture;
    if (!depth && rd->depthStencilTargets[slot].dsView[0]) {   // the game may keep only the view
        ComPtr<ID3D11Resource> r; rd->depthStencilTargets[slot].dsView[0]->GetResource(&r); if (r) r.As(&depth);
    }
    const UINT* rtIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds);
    UINT ns = rtIds[game::RT_NORMALS], ms = rtIds[game::RT_MOTION];
    static bool describedRt = false;
    if (!describedRt) { describedRt = true; Log("view: normals (target %d) in slot %u, motion vectors (target %d) in slot %u", (int)game::RT_NORMALS, ns, (int)game::RT_MOTION, ms); }
    RayViewArgs ray = {}; ray.fromGame = true; ray.depthMin = GameDepthMin();
    if (on >= 4) {
        static int logged = 0; static int lastReading = -1;
        int reading = 0; double match = 0; CameraRead cam = {}; CameraPick pick = {}; int used = -1;
        if (ReadCameraCache(&cam, &pick)) { reading = ClipToWorld(cam.viewProj, cam.viewDir, ray.clipToWorld, &match); used = pick.picked; }
        if (logged < 3 || reading != lastReading) {
            Log("ray view: camera cache holds %d entries (main context %p)", pick.count, mainContext);
            for (int i = 0; i < pick.count && i < 16; ++i)
                Log("ray view:   entry %d: camera %p jitter %d PosAdjust %.1f %.1f %.1f view direction %.3f %.3f %.3f", i, pick.reference[i], (int)pick.jitter[i],
                    pick.posAdjust[i][0], pick.posAdjust[i][1], pick.posAdjust[i][2], pick.viewDir[i][0], pick.viewDir[i][1], pick.viewDir[i][2]);
        }
        memcpy(ray.posAdjust, cam.posAdjust, sizeof ray.posAdjust); memcpy(g_cameraPos, cam.posAdjust, sizeof g_cameraPos);
        if (logged < 3 || reading != lastReading) {
            if (reading != lastReading) logged = 0;
            ++logged; lastReading = reading;
            Log("ray view: camera from candidate %d: reading %d (0 none, 1 as stored, 2 transposed), agreement %.4f", used, reading, match);
            Log("ray view: PosAdjust %.1f %.1f %.1f, view direction %.3f %.3f %.3f", cam.posAdjust[0], cam.posAdjust[1], cam.posAdjust[2], cam.viewDir[0], cam.viewDir[1], cam.viewDir[2]);
            for (int r = 0; r < 4; ++r) Log("ray view: viewProj row %d: %12.5f %12.5f %12.5f %12.5f", r, cam.viewProj[r * 4], cam.viewProj[r * 4 + 1], cam.viewProj[r * 4 + 2], cam.viewProj[r * 4 + 3]);
        }
        if (!reading) return;
        if (on >= 5) {
            ray.shadows = on == 9 ? 6 : on == 8 ? 5 : on == 7 ? 4 : on == 6 ? 3 : 1; ray.bias = 2.0f;
            if (on == 7 && EnvIs("F4RHI_NUMBERS", "1")) ray.bias = 1000.0f;
            static int sunLogged = 0; bool have = ReadSun(ray.toSun);
            if (sunLogged < 2 || !have) { if (sunLogged < 6) Log("ray view: sun %s, direction to the sun %.3f %.3f %.3f", have ? "found" : "NOT found", ray.toSun[0], ray.toSun[1], ray.toSun[2]); ++sunLogged; }
            if (!have) return;
        }
    }
    int drew = DepthViewDraw(depth.Get(), back.Get(), on >= 4 ? 4 : on, ns < 101 ? rd->renderTargets[ns].texture : nullptr, ms < 101 ? rd->renderTargets[ms].texture : nullptr, on >= 4 ? &ray : nullptr);
    // while the ray view is on: three consecutive frames are saved every 240 frames (36 files, then the oldest are overwritten)
    if (drew && on >= 4 && scene.frame > 120 && scene.frame % 240 < 3) {
        static int shot = 0; SaveShot(shot % 36, scene.frame); ++shot;
        Log("ray view:   view %d, camera PosAdjust %.2f %.2f %.2f", on, ray.posAdjust[0], ray.posAdjust[1], ray.posAdjust[2]);
    }
}

// A game setting (SettingT: value at +8, name at +0x10) set to true. 0 already on, 1 switched on, -1 another name there, -2 unreadable.
static int HoldSettingOn(char* setting, const char* expected)
{
    __try {
        const char* name = *reinterpret_cast<const char**>(setting + 0x10);
        if (!name || strcmp(name, expected)) return -1;
        if (setting[8]) return 0;
        setting[8] = 1; return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}
static int HoldSettingOn(char* setting, const char* expected);
static int RtNextSunMask(const game::RendererData* rd, const UINT* rtIds, const UINT* dsIds, const ApplyTargets& t);   // the soft mask of the rhi\rt passes (F4RHI_SOFTSHADOWS=1), further down
static bool ReadableUint(const unsigned* p) { __try { return *p != 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }   // (the test program is not the game: the address may not be there)
static bool GodraysOn();   // F4RHI_GODRAYS=1: the DLL draws the sun's shafts itself (sun\godrays.inl, further down)
// ---------------------------------------------------------------------------------------------------------------------
// Forward-lit surfaces under the ray-traced sun (checks R8, L6; docs/port/rt_forward.md). F4RHI_DXIL_RT=1, and only when
// the layer's device has the extra bindings (a package with marked entries, inline ray tracing): after the sun's mask
// was drawn (F4RHI_SunShadows stage 1) the scene, its instance records and one block of constants are handed to the
// layer, and the game's rebuilt effect and water pixel shaders trace toward the sun from then on. Taken away again
// before the menus and at the end of the frame, so that only the world's own camera is ever traced for.
//   F4RHI_FWD_FLOOR_EFFECT (0.35) / _WATER (0) / _LIGHTING (0): the share of its sun term a shadowed pixel keeps
//   F4RHI_FWD_BIAS (2) + F4RHI_FWD_SLOPE (0.002) x distance: where the ray starts; F4RHI_FWD_MAXDIST (0: no limit)
//   F4RHI_FWD_CUTOUT=0: alpha-tested casters (leaves, fences) are left out; default 1: they shadow as solid cards
// ---------------------------------------------------------------------------------------------------------------------
#include "fwd/fwd_rt.h"
extern "C" int N11_Extras(); extern "C" void N11_SetExtra(unsigned slot, unsigned long long address);
struct FwdGlue { int on = -1; ComPtr<ID3D12Resource> ring; unsigned char* at = nullptr; UINT next = 0; bool set = false; DWORD thread = 0; unsigned long long sets = 0, clears = 0;
                 float floorEffect = 0.35f, floorWater = 0, floorLighting = 0, bias = 2.0f, slope = 0.002f, maxDist = 0; bool cutSolid = true; };
static FwdGlue fw;
const UINT kFwdBlocks = 64;   // one 256-byte block a frame; a block is written again 64 frames later
static bool FwdOn()
{
    if (fw.on >= 0) return fw.on != 0;
    fw.on = 0;
    if (!EnvIs("F4RHI_DXIL_RT", "1") || g.mode != 3) return false;
    if (!N11_Extras()) { Log("forward surfaces: F4RHI_DXIL_RT is set but the layer has no extra bindings (no package with marked entries, or no inline ray tracing): off"); return false; }
    auto num = [](const char* name, float v) { char t[32]; return GetEnvironmentVariableA(name, t, sizeof t) ? (float)atof(t) : v; };
    fw.floorEffect = num("F4RHI_FWD_FLOOR_EFFECT", fw.floorEffect); fw.floorWater = num("F4RHI_FWD_FLOOR_WATER", fw.floorWater); fw.floorLighting = num("F4RHI_FWD_FLOOR_LIGHTING", fw.floorLighting);
    fw.bias = num("F4RHI_FWD_BIAS", fw.bias); fw.slope = num("F4RHI_FWD_SLOPE", fw.slope); fw.maxDist = num("F4RHI_FWD_MAXDIST", fw.maxDist); fw.cutSolid = !EnvIs("F4RHI_FWD_CUTOUT", "0");
    if (FAILED(Buffer12(kFwdBlocks * 256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, fw.ring)) || FAILED(fw.ring->Map(0, nullptr, reinterpret_cast<void**>(&fw.at)))) { fw.ring.Reset(); Log("forward surfaces: no constants buffer: off"); return false; }
    memset(fw.at, 0, kFwdBlocks * 256);
    Log("forward surfaces: effect and water shaders trace toward the sun (F4RHI_DXIL_RT): floors effect %.2f water %.2f lighting %.2f, bias %.2f + %.4f x distance, cut-outs %s", fw.floorEffect, fw.floorWater, fw.floorLighting, fw.bias, fw.slope, fw.cutSolid ? "solid" : "left out");
    fw.on = 1; return true;
}
static void FwdClear()
{
    if (!fw.set || GetCurrentThreadId() != fw.thread) return;   // N11_SetExtra belongs to the drawing thread
    fw.set = false; ++fw.clears; for (unsigned i = 0; i < 3; ++i) N11_SetExtra(i, 0);
}
// What is cut open in true interiors asks the scene whether something is before the back of a wall (classic\cut.hlsli, F4CutBack). The g-buffer is drawn before this frame's scene is built: it gets the last one, which the
// graphics card has still whole (what a structure was made of is given back two frames later), with a block of constants of its own: where the player's feet are in it, and flag 128. Flag 1 stays off: nobody else traces by it.
// Called from the layer inside the first draw of the world's camera (cutaway::Refresh). Without a scene of the frame before: nothing, and the shader leaves the strips out.
static void CutSceneSet(const float* feet)
{
    static UINT64 at = ~0ull; if (at == g_presentIndex) return; at = g_presentIndex;
    if (!FwdOn() || !scene.tlasAddress || g_presentIndex - scene.tlasPresent > 1) { FwdClear(); return; }
    fwd::Constants c = {}; for (int i = 0; i < 3; ++i) c.toSun[i] = feet[i] - scene.tlasFrom[i]; c.flags = 128;
    const UINT block = fw.next++ % kFwdBlocks; memcpy(fw.at + block * 256, &c, sizeof c); N11_SetExtra(fwd::SLOT_SCENE, scene.tlasAddress); N11_SetExtra(fwd::SLOT_INSTANCES, 0); N11_SetExtra(fwd::SLOT_CONSTANTS, fw.ring->GetGPUVirtualAddress() + block * 256);
    fw.set = true; fw.thread = GetCurrentThreadId(); scene.tlasAsked = true; static bool said = false; if (!said) { said = true; Log("cut: the backs of walls ask the scene what is before them"); }
}
// F4RHI_FOG_FAR (live; 1: the game's fog): outdoors, how much of the game's distance fog is kept. Every shader takes the fog
// from six rows of the per-frame constant buffer (47 rows; Renderer::SetPerFrameConstants 0x141d11160, rows 41 to 46), so
// they are changed there, on the way to the card (N11_SetConstantsHook). Fog = min(limit, t^power) with t = distance x
// row41.x - row41.z; the weather's limit (row43.w) holds up to t = 0.75 only and rises to all fog at t = 1, which is what
// bleaches the far city: the fog's far end is moved out, t x F4RHI_FOG_FAR, and the weather keeps its colours and limit.
extern "C" void N11_SetConstantsHook(unsigned bytes, void (*hook)(void*)); extern "C" void N11_CutStale();
// F4RHI_FOG_BRIGHT (live; 1: the game's): outdoors, the brightness of the fog's own colours (rows 42 to 45, near and far, low and
// high), whatever the weather makes them; how thick the fog is stays as it is.
static float g_fogFar = 1, g_fogBright = 1;
// F4RHI_FOG_STYLE (live; 0): 1 is the outdoor air of version 1.0: no traced haze, the distance fog at 0.12. The rows F4RHI_AIR and F4RHI_FOG_FAR keep their values and rest.
// F4RHI_AIR (live; 0: off): the traced haze of rhi\sun\godrays.inl, in units of the weather's own fog. The weather's fog rows are kept here for it.
static float g_air = 0, g_airFog[24]; static UINT64 g_airFogAt = 0;
static void FogConstants(void* data)
{
    static const unsigned char* const interior = reinterpret_cast<const unsigned char*>(GetModuleHandleA(nullptr)) + RVA(0x6721bc4);
    N11_CutStale();   // a camera was set: what is cut open is worked out again from it (classic\cutaway.inl)
    if (classic::NoHaze()) { float* f = static_cast<float*>(data) + 41 * 4; f[0] = f[2] = 0; return; }   // seen from so far away the fog between the camera and the player would only hide him
    if (g_fogFar >= 0.999f && g_fogBright == 1 && !(g_air > 0)) return; __try { if (*interior) return; } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    float* range = static_cast<float*>(data) + 41 * 4; const float x = range[0], z = range[2];
    if (g_air > 0 && x > 0) { memcpy(g_airFog, range, sizeof g_airFog); for (int row = 1; row <= 4; ++row) for (int i = 0; i < 3; ++i) g_airFog[row * 4 + i] *= g_fogBright; g_airFogAt = g_presentIndex + 1; }
    range[0] = x * g_fogFar; range[2] = z * g_fogFar;
    if (g_fogBright != 1) for (int row = 1; row <= 4; ++row) for (int i = 0; i < 3; ++i) { const float c = range[row * 4 + i]; range[row * 4 + i] = c * g_fogBright; }
}
static void FogTick()   // once a frame
{
    static UINT64 at = 0; static bool hooked = false; if (g.mode != 3 || (at && g_presentIndex - at < 30)) return; at = g_presentIndex;
    char e[32]; const bool clear = f4opt::Env("F4RHI_FOG_STYLE", e, sizeof e) && e[0] == '1'; const float v = clear ? 0.12f : f4opt::Env("F4RHI_FOG_FAR", e, sizeof e) ? (float)atof(e) : 1.0f; const float n = v >= 0.035f && v <= 1 ? v : 1.0f;
    if (!hooked) { hooked = true; N11_SetConstantsHook(47 * 16, FogConstants); }
    const float w = f4opt::Env("F4RHI_FOG_BRIGHT", e, sizeof e) ? (float)atof(e) : 1.0f, bright = w >= 0.05f && w <= 2 ? w : 1.0f;
    const float a = clear ? 0.0f : f4opt::Env("F4RHI_AIR", e, sizeof e) ? (float)atof(e) : 0.0f, air = a > 0 && a <= 20 ? a : 0.0f;
    if (air != g_air) { g_air = air; Log("outdoor haze (F4RHI_AIR): %.2f of the weather's fog", air); }
    if (bright != g_fogBright) { g_fogBright = bright; Log("distance fog (F4RHI_FOG_BRIGHT): %.2f of the game's brightness", bright); }
    if (n != g_fogFar) { g_fogFar = n; Log("distance fog (F4RHI_FOG_FAR): %.2f of the game's", n); }
}
// Two values the replacement shaders read from the layer's own constants (pixel shader b11), both live:
// F4RHI_HDR_COLOUR (0 to 100, 100): how far a highlight keeps the hue and saturation of the game's own picture (kHdrTonemap).
// F4RHI_FAR_COLOUR (0.5 to 1.5, 1.25; 1: the game's): saturation of sunlit surfaces from 7,000 units on (df_light.hlsl).
// F4RHI_GI_COLOUR (0 to 100, live as well, in the ray passes' own constants): how much of its colour a surface gives the light it throws back, and how much bounced sunlight keeps of the sun's own colour against the ambient's (rt_gi.hlsl, Thrown, SunTint).
// F4RHI_DLSS_RR_HUE (0 to 100, live): Ray Reconstruction averages light in the surface's own colour (rr_guides.hlsl, ToLinear).
extern "C" void N11_SetTuning(int index, float value);
static void HdrOutLive(bool say); static std::atomic<bool> g_hdrAgain{ false };   // (hdr/hdr_out.inl; set by OptionApply: the slider is followed frame by frame)
static void ColourTick()   // once a frame
{
    if (g_hdrAgain.exchange(false)) HdrOutLive(false);
    static UINT64 at = 0; if (g.mode != 3 || (at && g_presentIndex - at < 30)) return; at = g_presentIndex; HdrOutLive(true);
    static float keep = -1, distant = -1, thrown = -1; char e[32];
    const float k = f4opt::Env("F4RHI_HDR_COLOUR", e, sizeof e) ? (float)atof(e) : 100.0f, kn = k < 0 ? 0 : k > 100 ? 100 : k;
    const float f = f4opt::Env("F4RHI_FAR_COLOUR", e, sizeof e) ? (float)atof(e) : 1.25f, fn = f >= 0.5f && f <= 1.5f ? f : 1.25f;
    if (kn != keep) { keep = kn; N11_SetTuning(0, 1 + kn / 100); Log("colours (F4RHI_HDR_COLOUR): under HDR bright colours keep %.0f %% of the hue and saturation of the game's own picture", kn); }
    const float b = f4opt::Env("F4RHI_GI_COLOUR", e, sizeof e) ? (float)atof(e) : 50.0f, bn = b < 0 ? 0 : b > 100 ? 100 : b;
    if (bn != thrown) { thrown = bn; g_bounceGrey = 1 - bn / 100; Log("colours (F4RHI_GI_COLOUR): bounced light has %.0f %% of its own colour, the rest is the hue the game gives the shade", bn); }
    static float hue = -1; float h = f4opt::Env("F4RHI_DLSS_RR_HUE", e, sizeof e) ? (float)atof(e) : 60.0f; h = h < 0 ? 0 : h > 100 ? 100 : h;
    if (h != hue) { hue = h; g_rrHue = h / 100; Log("colours (F4RHI_DLSS_RR_HUE): Ray Reconstruction takes a pixel to linear light %.0f %% by one factor for its three channels, the rest each channel by itself (0: the older way, bounced light leans to the surface's strongest channel)", h); }
    if (fn != distant) { distant = fn; N11_SetTuning(1, fn); Log("colours (F4RHI_FAR_COLOUR): distant sunlit surfaces at %.2f of the game's saturation", fn); }
}
// F4RHI_TEX_RANGE (live, 1 to 40; 1: the game's): how far the game keeps its textures sharp. The game picks a texture's
// level by the distance to the nearest surface that uses it (GetDesiredDegradeLevel 0x140d6a5b0): the whole texture within
// 800 units (11 m), half its size within 1500 (21 m), a quarter of it beyond, whatever the screen's resolution. Both
// distances are multiplied (the two floats at 0x145ac65a8, set once by Main::InitTextureUpdate from iTextureDegradeDistance0/1).
// F4RHI_TEX_STATS=1: every 60 frames, how many streamed textures are at each level and how many wait for another one.
// F4RHI_TEX_DETAIL (0 to 100, live): how much finer than the size of the picture asks for the world's textures are read while an upscaler runs. NVIDIA's guide
// (3.5) recommends log2(render / output) - 1; DlssMipBias above gives the first part, which is the least sharp the guide allows, and 100 here is the 1.
static void TexDetailTick()   // once a frame
{
    static UINT64 at = 0; static float now = 0; if (g.mode != 3 || (at && g_presentIndex - at < 30)) return; at = g_presentIndex; char e[32];
    const float v = f4opt::Env("F4RHI_TEX_DETAIL", e, sizeof e) ? (float)atof(e) : 0.0f, n = g_dlss && !EnvIs("F4RHI_DLSS", "0") && v > 0 && v <= 200 ? v : 0.0f;
    if (n == now) return; now = n; N11_SetTextureBias(-n / 100); static int said = 0; if (said++ < 40) { unsigned most = 0; const unsigned count = N11_AnisotropicSamplers(&most); Log("textures (F4RHI_TEX_DETAIL): read %.2f levels finer than the picture's size asks for; anisotropic filtering up to %u x (%u samplers)", n / 100, most, count); }
}
static float g_texRangeBrake = 1;   // (VramTick)
static void TexRangeTick()   // once a frame
{
    static UINT64 at = 0; static float brake = 1; if (at && g_presentIndex - at < 30 && brake == g_texRangeBrake) return; at = g_presentIndex; brake = g_texRangeBrake;
    static float base[2]; static float now = 1; char* const exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr));
    __try {
        float* const range = reinterpret_cast<float*>(exe + RVA(0x5ac65a8));
        if (!base[0]) { if (!(range[0] > 0 && range[1] >= range[0] && range[1] < 1e6f)) return; base[0] = range[0]; base[1] = range[1]; }   // (zero until the game has set them)
        char e[32]; const float v = f4opt::Env("F4RHI_TEX_RANGE", e, sizeof e) ? (float)atof(e) : 1.0f, n = (v >= 1 && v <= 40 ? v : 1.0f) * brake;
        if (n != now) { now = n; range[0] = base[0] * n; range[1] = base[1] * n; static int said = 0; if (said++ < 60) Log("textures (F4RHI_TEX_RANGE%s): whole within %.0f units, half within %.0f (the game's %.0f and %.0f)", brake != 1 ? ", video memory near its ceiling" : "", range[0], range[1], base[0], base[1]); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    static int stats = -1; if (stats < 0) { char e[8]; stats = GetEnvironmentVariableA("F4RHI_TEX_STATS", e, sizeof e) ? atoi(e) : 0; }
    static int turn = 0; if (stats <= 0 || (++turn & 1)) return;
    int level[4] = {}, up = 0, down = 0, listed = 0;   // (the list is the game's and is walked without its lock: for measuring only)
    __try {
        for (const char* p = *reinterpret_cast<char* const*>(exe + RVA(0x5c08f60)); p && listed < 200000; p = *reinterpret_cast<char* const*>(p + 0x28)) {
            ++listed; const UINT flags = *reinterpret_cast<const UINT*>(p + 0x18); const char* tex = *reinterpret_cast<char* const*>(p + 0x38);
            if (!tex) continue; const int is = (unsigned char)tex[0x3d], want = (unsigned char)p[0x40]; if (!(flags & 0x40) && !is) continue;
            ++level[is > 3 ? 3 : is]; if (flags & 0x10) { if (want < is) ++up; else if (want > is) ++down; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("textures: the list changed under the count"); return; }
    Log("textures: %d whole, %d half, %d quarter, %d less; waiting to be sharpened %d, lowered %d; %d listed", level[0], level[1], level[2], level[3], up, down, listed);
    if (!(turn & 7)) VideoMemoryLog("texture count");
}
// F4RHI_VRAM_MB (unset: by the card, 16384 at most; less by hand): the ceiling for all video memory of the process. On the
// recorded walk the game uses 12.5 GB at 3840 x 2160, but in one of ten walks its streamer raised hundreds of textures to full size
// within seconds and took 18 GB, to lower them again at once. So, every 8 frames: what is in use, less what the heap pool holds
// empty (new textures go there), against two marks under the ceiling. Past the first the distances within which the game keeps
// textures sharp shrink in small steps; past the second it also raises none but the player's (its own switch for fast travel over
// land, fTextureUpgradeDisabledMinSpeed at 0x143791ea8, read at the start of each of its rounds into 0x145ac65dc). Both are let go
// a little lower. The heap pool makes no heap past the ceiling and gives empty ones back after 2 s while near it.
extern "C" int N11_VideoMemory(unsigned long long usage, unsigned long long ceiling, int nearIt, unsigned long long* out);
extern "C" int N11_VideoCeilingMb(double cardMb);
static void VramTick()   // once a frame
{
    ++g_vramBraked[g_vramBrake]; static UINT64 at = 0; if (at && g_presentIndex - at < 8) return; at = g_presentIndex;
    DXGI_QUERY_VIDEO_MEMORY_INFO v = {}; if (!VideoMemoryNow(v, nullptr)) return;
    const int ceiling = N11_VideoCeilingMb(v.Budget / 1048576.0), was = g_vramBrake, margin = ceiling / 8 > 1024 ? ceiling / 8 : 1024, first = ceiling - margin, second = ceiling - margin * 5 / 8;
    if (!g_vramCeilingMb) Log("video memory: ceiling %d MB for everything (F4RHI_VRAM_MB; Windows gives this program %.0f MB); the texture brake's marks: %d and %d MB", ceiling, v.Budget / 1048576.0, first, second);
    g_vramCeilingMb = ceiling;
    unsigned long long pool[3]; N11_VideoMemory(v.CurrentUsage, (unsigned long long)(ceiling - 192) << 20, v.CurrentUsage > (UINT64)first << 20, pool);
    const UINT64 empty = pool[0] > pool[1] ? pool[0] - pool[1] : 0; const int used = (int)((v.CurrentUsage > empty ? v.CurrentUsage - empty : 0) >> 20);
    // The distances come down by steps of 15 % a second while past the first mark (never under 0.4), and go up again by 10 % every
    // four seconds once 1 GB below it: one large step let 900 MB go at once, came back, and went four times a second.
    static double stepAt = 0; const double now = NowMs(); static double hardUntil = 0;
    if (used > second) hardUntil = now + 2000;
    if (used > first && now - stepAt > 1000 && g_texRangeBrake > 0.4f) { g_texRangeBrake = g_texRangeBrake * 0.85f < 0.4f ? 0.4f : g_texRangeBrake * 0.85f; stepAt = now; }
    else if (used < first - 1024 && now - stepAt > 4000 && g_texRangeBrake < 1) { g_texRangeBrake = g_texRangeBrake * 1.1f > 0.98f ? 1.0f : g_texRangeBrake * 1.1f; stepAt = now; }
    g_vramBrake = now < hardUntil ? 2 : g_texRangeBrake < 1 ? 1 : 0;
    char* const exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); static float speed = -1;
    __try {
        float* const least = reinterpret_cast<float*>(exe + RVA(0x3791ea8));
        if (g_vramBrake == 2) { if (speed < 0) { if (!(*least >= 0 && *least < 1e7f)) return; speed = *least; } *least = -1; *reinterpret_cast<unsigned char*>(exe + RVA(0x5ac65dc)) = 1; }
        else if (speed >= 0) { *least = speed; speed = -1; }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    static int said = 0; if (g_vramBrake != was && said++ < 60) Log("video memory: texture brake %d -> %d: %d MB in use (and %llu MB of empty room in the heaps), ceiling %d, distances x %.2f", was, g_vramBrake, used, empty >> 20, ceiling, g_texRangeBrake);
}
// F4RHI_WATER (live): the water shaders' GGX sun glint and depth colour (rhi\fwd\fwd_water.hlsli; docs\port\water.md); 0: the
// game's own terms, shadowed. Works through the rebuilt shaders, so it needs F4RHI_DXIL_RT=1 and a package with them.
//   F4RHI_WATER_GLINT (1), _PEAK (24 sun colours), _DEPTH (0.5), _ALPHA (0.03), _BEND (1; how far ripples shift the bed)
static float g_waterBend = 1;
static bool WaterLook(float w[4])
{
    static float v[4]; static int on = -1; static UINT64 at = 0;
    if (on < 0 || g_presentIndex - at >= 30) {
        at = g_presentIndex; char e[32]; const int now = f4opt::Env("F4RHI_WATER", e, sizeof e) && atoi(e) > 0;
        auto num = [](const char* name, float d, float lo, float hi) { char t[32]; const float f = GetEnvironmentVariableA(name, t, sizeof t) ? (float)atof(t) : d; return f >= lo && f <= hi ? f : d; };
        v[0] = num("F4RHI_WATER_GLINT", 1, 0, 100); v[1] = num("F4RHI_WATER_PEAK", 24, 0, 10000); v[2] = num("F4RHI_WATER_DEPTH", 0.5f, 0, 10); v[3] = num("F4RHI_WATER_ALPHA", 0.03f, 0.001f, 1);
        g_waterBend = num("F4RHI_WATER_BEND", 1, 0, 100);
        if (now != on) Log("water: own sun glint and depth colour (F4RHI_WATER) %s: glint %.2f, peak %.1f, depth %.2f, least alpha %.3f", now ? "on" : "off", v[0], v[1], v[2], v[3]);
        on = now;
    }
    memcpy(w, v, sizeof v); return on != 0;
}
// F4RHI_WAVES (live): waves on the outdoor water, followed by the near water's pixel shaders (rhi\fwd\fwd_waves.hlsli); needs
// what F4RHI_WATER needs. F4RHI_WAVES_HEIGHT (36 units crest to trough; 0.5 m), _LENGTH (700 units, 10 m: the longest), _HEADING (degrees; open
// water only, the Commonwealth's rivers run their own way: rhi\fwd\fwd_river.hlsli).
// The clock is the application timer's, so that the waves run in real seconds and stop when the game does.
static bool WaveLook(float w[4])
{
    static float v[3]; static int on = -1; static UINT64 at = 0, seen = 0; static double seconds = 0;
    if (on < 0 || g_presentIndex - at >= 30) {
        at = g_presentIndex; char e[32]; const int now = f4opt::Env("F4RHI_WAVES", e, sizeof e) && atoi(e) > 0;
        auto num = [](const char* name, float d, float lo, float hi) { char t[32]; const float f = GetEnvironmentVariableA(name, t, sizeof t) ? (float)atof(t) : d; return f >= lo && f <= hi ? f : d; };
        v[0] = num("F4RHI_WAVES_HEIGHT", 36, 1, 400); v[1] = num("F4RHI_WAVES_LENGTH", 700, 50, 10000); v[2] = num("F4RHI_WAVES_HEADING", 200, 0, 360) * 0.01745329f;
        if (now != on) Log("water: waves (F4RHI_WAVES) %s: %.0f units crest to trough, longest %.0f", now ? "on" : "off", v[0], v[1]);
        on = now;
    }
    if (seen != g_presentIndex) { const float dt = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x5b5b6d4)); seen = g_presentIndex; if (dt > 0 && dt < 0.25f) seconds += dt; }
    w[0] = (float)fmod(seconds, 36000.0); w[1] = v[0]; w[2] = v[1]; w[3] = v[2]; return on != 0;
}
static bool InCommonwealth()      // the player's cell belongs to world space 0000003C
{
    static UINT64 at = 0; static UINT id = ~0u; if (id != ~0u && g_presentIndex - at < 30) return id == 0x3C;
    at = g_presentIndex; UINT now = 0;
    __try { const char* player = *reinterpret_cast<const char* const*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x5aa4388));
        const char* cell = player ? *reinterpret_cast<const char* const*>(player + 0xb8) : nullptr; const char* world = cell ? *reinterpret_cast<const char* const*>(cell + 0xc8) : nullptr;
        if (world) now = *reinterpret_cast<const UINT*>(world + 0x14); } __except (EXCEPTION_EXECUTE_HANDLER) { now = 0; }
    if (now != id) Log("water: world space %08X", now);
    id = now; return id == 0x3C;
}
static void FwdSet(const RayViewArgs& ray)
{
    if (!FwdOn()) return;
    if (!scene.tlasAddress) { FwdClear(); return; }
    fwd::Constants c = {};
    fwd::PixelToScene(c.pixelToScene, ray.clipToWorld, 0, 0, (float)RenderW(), (float)RenderH(), ray.depthMin);
    const float* m = ray.clipToWorld; const float w = fabsf(m[14]) > 1e-20f ? m[14] : 1.0f;   // the centre of projection, as RtNextRun has it
    c.cameraPos[0] = m[2] / w; c.cameraPos[1] = m[6] / w; c.cameraPos[2] = m[10] / w;
    memcpy(c.toSun, ray.toSun, sizeof c.toSun); c.depthMin = ray.depthMin;
    const bool glass = (RtNextFlags() & 4) && scene.instBuffer;   // the 64-byte records exist only with the rhi\rt passes
    c.flags = fwd::FLAG_ON | (glass ? fwd::FLAG_GLASS : 0) | (fw.cutSolid ? fwd::FLAG_CUTOUT_SOLID : 0);
    c.bias = fw.bias; c.biasSlope = fw.slope; c.rayLength = 1e6f; c.maxDistance = fw.maxDist;
    c.floorLighting = fw.floorLighting; c.floorEffect = fw.floorEffect; c.floorWater = fw.floorWater;
    if (WaterLook(c.water)) c.flags |= fwd::FLAG_WATER;
    { static const unsigned char* const interior = reinterpret_cast<const unsigned char*>(GetModuleHandleA(nullptr)) + RVA(0x6721bc4);
      c.waterBend = g_waterBend; const bool waves = WaveLook(c.wave) && !*interior; g_wavesOn = waves; if (waves) c.flags |= fwd::FLAG_WAVES | (InCommonwealth() ? fwd::FLAG_RIVER : 0); }
    const UINT block = fw.next++ % kFwdBlocks; memcpy(fw.at + block * 256, &c, sizeof c);
    N11_SetExtra(fwd::SLOT_SCENE, scene.tlasAddress);
    N11_SetExtra(fwd::SLOT_INSTANCES, glass ? scene.instBuffer->GetGPUVirtualAddress() : 0);
    N11_SetExtra(fwd::SLOT_CONSTANTS, fw.ring->GetGPUVirtualAddress() + block * 256);
    fw.set = true; fw.thread = GetCurrentThreadId();
    if (++fw.sets % 1200 == 60) Log("forward surfaces: handed to the layer on %llu frames, taken away %llu times; glass %d", fw.sets, fw.clears, (int)glass);
}

// Called by the game from DrawWorld::DeferredLightsImpl. stage 0, before the sun is drawn: returns 1 when the game should
// draw the sun unshadowed because stage 1 will supply the shadows. stage 1, right after the sun was drawn into the light
// targets (33, and 34 when `secondTarget`): traces the sun shadow mask and multiplies it into them. Returns 1 when done.
__declspec(dllexport) int __cdecl F4RHI_SunShadows(int stage, void* rendererData, void* renderTargetManager, int secondTarget)
{
    if (!g_sunShadows.load(std::memory_order_relaxed) || !Bridged() || dv.failed) return 0;
    if (scene.tried && !scene.ok) return 0;   // no ray tracing on this card (RayViewReady failed for good): the game draws the sun with its own shadows. Stage 0 used to answer 1 all the same, and the sun then had no shadows at all.
    // Stage 2 (docs/port/main_thread_cost.md 9.2), asked with both pointers null before stage 0: what of the sun's cascade
    // work may this frame leave out? Bits: 1 the draw, 2 the accumulation as well, 4 the sun's god-ray volume may go with
    // them. F4RHI_SUNCASCADES=0 (default: nothing left out), 1, 5, 7 or 15, plus 16 and 64 (below). Answered only while
    // the mask is really being supplied: the scene's pipeline exists and the last stage 1 succeeded, no more than a few
    // frames ago (so the first frames, and the frame after a failure, draw the cascades).
    if (stage == 2) {
        g_sunAskedAt = g_presentIndex + 1; int& plan = g_sunPlan; if (plan < 0) { char e[8]; plan = f4opt::Env("F4RHI_SUNCASCADES", e, sizeof e) ? atoi(e) & 0x5f : 0; if (!(plan & 1)) plan = 0; Log("sun cascades: plan %d (F4RHI_SUNCASCADES; 1 not drawn, 2 not accumulated, 4 god rays may go, 8 accumulated every fourth frame all the same, 16 also on frames with focused shadow lights, 64 never accumulated while the caster feed runs)", plan); }
        bool supplying = plan && scene.ok && g_sunMaskDoneAt && g_presentIndex + 1 - g_sunMaskDoneAt <= 3;
        static unsigned long long asked = 0, yes = 0, fed = 0; ++asked; if (supplying) ++yes;
        if (asked % 1200 == 600) Log("sun cascades: plan %d, asked %llu times, left out on %llu (on %llu of them not accumulated because the caster feed runs)", plan, asked, yes, fed);
        g_sunKind = 1; if (!supplying) return 0;
        // A frame with focused shadow lights (the game's count, DAT_1467231d0): left alone unless the plan has bit 16. A game
        // built before that bit does not ask on such a frame at all; one built after ignores an answer without it.
        if (!(plan & 16)) { static const unsigned* const focus = reinterpret_cast<const unsigned*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x67231d0));
            static unsigned long long kept = 0; if (ReadableUint(focus)) { if (kept++ % 1200 == 0) Log("sun cascades: frames with focused shadow lights keep their cascades (plan %d has no 16); %llu so far", plan, kept); --yes; return 0; } }
        // Plan 15 (7 + 8): as 7, but every fourth frame the cascades are still accumulated (answer 5), which is how the ray
        // tracing scene hears of casters the camera does not see; an instance is kept 4 frames after it was last shown.
        // Bit 64: while the caster feed runs (F4RHI_CASTERS=1 and the game's geometry hooks are heard: sun\casters.inl) it is
        // the feed that tells the scene of those casters, and no frame accumulates; without the feed the rest of the plan stands.
        int answer = plan & 7; bool everyFourth = false;
        if ((plan & 64) && CasterFeedActive()) { answer = (plan & 7) | 2; ++fed; }
        else if (plan & 8) { answer = (asked & 3) ? 7 : 5; everyFourth = true; }
        // Bit 16 of the answer: the game may leave the cascades out on a frame with focused shadow lights too (a game that
        // does not know the bit never asks on such a frame). Their pass reads its own map only: main_thread_cost.md 9.10.
        if (plan & 16) answer |= 16;
        // F4RHI_GODRAYS=1: the sun's god-ray volume may always go with the cascades, because the DLL draws the shafts itself.
        if (GodraysOn()) answer |= 4;
        g_sunKind = (answer & 2) ? 3 : 2;
        umbraq::SunPlanAnswered(answer, everyFourth);   // F4RHI_UMBRA_NOSHADOW: the next frame's shadow-caster query has no reader
        return answer;
    }
    if (stage == 0) FwdClear();
    if (stage == 0) {   // a frame on which the game did not ask stage 2 first: which of its conditions kept it from asking (logged now and then)
        if (g_sunAskedAt != g_presentIndex + 1) { static unsigned long long n = 0; if (n++ % 1200 == 100) { const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
            Log("sun cascades: not asked on %llu frames so far; now: focused shadow lights %u, batched culling %d, sun not drawn %d, sun shadows on %d", n, *reinterpret_cast<const unsigned*>(exe + RVA(0x67231d0)), (int)*(exe + RVA(0x384e778)), (int)*(exe + RVA(0x6721f58)), (int)*(exe + RVA(0x38c938c))); } }
        return 1;
    }
    if (!rendererData || !renderTargetManager) return 0;
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    const UINT* dsIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kDepthStencilTargetIds);
    const UINT* rtIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds);
    UINT ds = dsIds[game::DS_MAIN], a = rtIds[33], b = rtIds[34];
    static int said = 0;
    RayViewArgs ray = {}; ray.fromGame = true; ray.depthMin = GameDepthMin(); ray.shadows = 2; ray.bias = 2.0f;
    CameraRead cam = {}; CameraPick pick = {};
    bool ok = ds < 13 && a < 101 && rd->depthStencilTargets[ds].texture && rd->renderTargets[a].rtView && ReadCameraCache(&cam, &pick) &&
              ClipToWorld(cam.viewProj, cam.viewDir, ray.clipToWorld, nullptr) && ReadSun(ray.toSun);
    if (!ok) { if (said < 3) { ++said; Log("shadow mask: not applied (depth slot %u, light target slot %u, camera entry %d of %d)", ds, a, pick.picked, pick.count); } return 0; }
    if (SceneCheckOn()) SceneCheckInputs(pick, cam, renderTargetManager);   // w3-tlas
    memcpy(ray.posAdjust, cam.posAdjust, sizeof ray.posAdjust); memcpy(g_cameraPos, cam.posAdjust, sizeof g_cameraPos);
    ApplyTargets t = {}; t.rtv[0] = rd->renderTargets[a].rtView; t.count = 1;
    if (secondTarget && b < 101 && rd->renderTargets[b].rtView) { t.rtv[1] = rd->renderTargets[b].rtView; t.count = 2; }
    // F4RHI_MASKDEBUG=n: the pass draws view mode n (4: alignment offset as numbers) in place of the mask, and the picture is saved
    static int debugMode = -1; if (debugMode < 0) { char e[8]; debugMode = GetEnvironmentVariableA("F4RHI_MASKDEBUG", e, sizeof e) ? atoi(e) : 0; }
    if (debugMode) { ray.shadows = debugMode; if (debugMode == 4) ray.bias = 1000.0f; }
    double t0 = NowMs();
    // F4RHI_SOFTSHADOWS=1: the mask comes from the rhi\rt passes (a ray into the sun's disc, denoised; coloured through glass).
    // When they cannot run this frame the one-ray mask below is drawn as before.
    int done = (RtNextFlags() & 1) && !debugMode ? RtNextSunMask(rd, rtIds, dsIds, t) : 0;
    g_sunMaskPath = done ? 1 : 2; if (done) ++g_sunMaskSoft; else { ++g_sunMaskHard; static unsigned long long said = 0; if (said++ % 600 == 0) Log("shadow mask: the one-ray mask stood in for the soft one on %llu frames so far (soft on %llu); present %llu", g_sunMaskHard, g_sunMaskSoft, (unsigned long long)g_presentIndex); }
    if (!done) done = DepthViewDraw(rd->depthStencilTargets[ds].texture, nullptr, 4, nullptr, nullptr, &ray, &t);
    g_maskMs += NowMs() - t0; ++g_maskCount;
    if (debugMode && done && g_presentIndex % 240 == 90) { static int n = 0; SaveShot(n++ % 20, g_presentIndex, nullptr, "mask"); }
    static bool first = true;
    if (first) { first = false; D3D11_TEXTURE2D_DESC d = {}; if (rd->renderTargets[a].texture) rd->renderTargets[a].texture->GetDesc(&d);
        Log("shadow mask: first use -> %d (light target slot %u %ux%u format %d, %d target(s), to the sun %.3f %.3f %.3f)", done, a, d.Width, d.Height, (int)d.Format, t.count, ray.toSun[0], ray.toSun[1], ray.toSun[2]); }
    if (done && !debugMode) g_sunMaskDoneAt = g_presentIndex + 1; else g_sunMaskDoneAt = 0;
    if (done && !debugMode) FwdSet(ray); else FwdClear();   // forward surfaces: the same sun, the same scene (F4RHI_DXIL_RT)
    return done;
}

// ---------------------------------------------------------------------------------------------------------------------
// Ray-traced shadows for local lights (point and spot lights; check R4 indoors). The game adds each light into its two
// light targets, which have no alpha channel to hold a mask, so: before the lights are drawn, one Direct3D 12 pass traces
// a ray from every pixel toward every light in range and writes one bit per light (stage 0). The game then draws each
// light into scratch targets instead (stage 1), and a small pass adds the scratch picture, where the light's bit is set,
// to the real targets (stage 2). Up to 32 lights a frame; the rest are drawn as before.
// BSLight: NiLight* at +0xb8. NiLight: world position at +0xa0, radius at +0x138.
// ---------------------------------------------------------------------------------------------------------------------
#include "out/lightmask_ps.h"
struct LocalLights {
    bool tried = false, ok = false;
    ComPtr<ID3D12RootSignature> root; ComPtr<ID3D12PipelineState> pso; ComPtr<ID3D12DescriptorHeap> rtvHeap; ComPtr<ID3D12Resource> lightsCb; float* lightsAt = nullptr;
    ComPtr<ID3D11Texture2D> mask11; ComPtr<ID3D12Resource> mask12; ComPtr<ID3D11ShaderResourceView> maskSrv;
    ComPtr<ID3D11Texture2D> scratch[2]; ComPtr<ID3D11RenderTargetView> scratchRtv[2]; ComPtr<ID3D11ShaderResourceView> scratchSrv[2];
    ComPtr<ID3D11PixelShader> psAdd; ComPtr<ID3D11BlendState> add; ComPtr<ID3D11Buffer> cb;
    UINT width = 0, height = 0; DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    const void* lights[32] = {}; int count = 0; UINT64 forPresent = 0;          // this frame's lights, in bit order
    D3D11_RECT rect[32] = {}; ComPtr<ID3D11RasterizerState> scissor; ComPtr<ID3D11DeviceContext1> context1;   // rect: the part of the screen a light can reach
    ID3D11RenderTargetView* saved[2] = {}; ID3D11DepthStencilView* savedDs = nullptr; int current = -1;   // between stages 1 and 2
    double ms = 0; long frames = 0, lightsSum = 0, drawn = 0;
};
static LocalLights ll;
struct LightRead { float pos[3]; float radius; float near8[8]; };
static bool ReadLight(const void* bsLight, LightRead* o)
{
    __try { const char* ni = *(const char* const*)((const char*)bsLight + 0xb8); if (!ni) return false;
            memcpy(o->pos, ni + 0xa0, 12); o->radius = *(const float*)(ni + 0x138); memcpy(o->near8, ni + 0x128, 32); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool LocalLightsReady(ID3D11Texture2D* lightTarget)
{
    HRESULT hr = S_OK; int step = 0;
    if (!ll.tried) {
        ll.tried = true; ComPtr<ID3DBlob> sig, err, ps;
        D3D12_DESCRIPTOR_RANGE range[2] = {};
        D3D12_ROOT_PARAMETER param[6] = {};
        CutoutRoot(range, &param[0], &param[4]);
        param[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; param[1].Descriptor.ShaderRegister = 1;
        param[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; param[2].Constants.Num32BitValues = 24;
        param[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; param[3].Descriptor.ShaderRegister = 1;
        for (auto& p : param) p.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rs = {}; rs.NumParameters = 6; rs.pParameters = param;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {};
        p.VS = { kRayViewVs, sizeof kRayViewVs }; p.PS = { kLightMaskPs, sizeof kLightMaskPs };
        p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; p.SampleMask = ~0u;
        p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; p.NumRenderTargets = 1; p.RTVFormats[0] = DXGI_FORMAT_R32_UINT; p.SampleDesc.Count = 1;
        static const char kAdd[] =
            "Texture2D<float4> a : register(t0); Texture2D<float4> b : register(t1); Texture2D<uint> m : register(t2);\n"
            "cbuffer c : register(b0) { uint bit; uint debug; }\n"
            "struct O { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
            "O ps(float4 pos : SV_Position) { int3 p = int3(pos.xy, 0); float v = float((m.Load(p) >> bit) & 1); O o; o.a = a.Load(p) * v; o.b = b.Load(p) * v;\n"
            "  if (debug && v == 0) o.a = float4(dot(a.Load(p).rgb, 1) * 2 + 0.002, 0, 0, 0);\n"   // F4RHI_LOCALDEBUG=1: light that was blocked shows red
            "  return o; }\n";
        do {
            step = 1; if (!RayViewReady()) { hr = E_FAIL; break; }
            step = 2; if (FAILED(hr = D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) break;
            step = 3; if (FAILED(hr = g.device12->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&ll.root)))) break;
            step = 4; p.pRootSignature = ll.root.Get(); if (FAILED(hr = g.device12->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&ll.pso)))) break;
            step = 5; D3D12_DESCRIPTOR_HEAP_DESC h = {}; h.NumDescriptors = 1; h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; if (FAILED(hr = g.device12->CreateDescriptorHeap(&h, IID_PPV_ARGS(&ll.rtvHeap)))) break;
            step = 6; if (FAILED(hr = Buffer12(1024, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, ll.lightsCb))) break;
            step = 7; if (FAILED(hr = ll.lightsCb->Map(0, nullptr, reinterpret_cast<void**>(&ll.lightsAt)))) break;
            step = 8; if (FAILED(hr = D3DCompile(kAdd, sizeof kAdd - 1, "lightadd", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &err))) break;
            step = 9; if (FAILED(hr = g.device11->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ll.psAdd))) break;
            D3D11_BLEND_DESC bl = {}; bl.IndependentBlendEnable = FALSE; bl.RenderTarget[0].BlendEnable = TRUE;   // target = target + picture
            bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bl.RenderTarget[0].DestBlend = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            step = 10; if (FAILED(hr = g.device11->CreateBlendState(&bl, &ll.add))) break;
            D3D11_BUFFER_DESC cd = {}; cd.ByteWidth = 16; cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            step = 11; if (FAILED(hr = g.device11->CreateBuffer(&cd, nullptr, &ll.cb))) break;
            D3D11_RASTERIZER_DESC rd11 = {}; rd11.FillMode = D3D11_FILL_SOLID; rd11.CullMode = D3D11_CULL_NONE; rd11.DepthClipEnable = TRUE; rd11.ScissorEnable = TRUE;
            step = 12; if (FAILED(hr = g.device11->CreateRasterizerState(&rd11, &ll.scissor))) break;
            g.context11.As(&ll.context1);   // optional: ClearView clears a rectangle
            ll.ok = true;
        } while (false);
        Log("local lights: pipeline -> 0x%08lx (step %d) %s", hr, step, err ? (const char*)err->GetBufferPointer() : "");
    }
    if (!ll.ok) return false;
    D3D11_TEXTURE2D_DESC td; lightTarget->GetDesc(&td);
    if (td.Width != ll.width || td.Height != ll.height || td.Format != ll.format) {
        WaitForD3D12(dv.lastSubmitted);
        ll.mask11.Reset(); ll.mask12.Reset(); ll.maskSrv.Reset();
        D3D11_TEXTURE2D_DESC s = {}; s.Width = td.Width; s.Height = td.Height; s.MipLevels = 1; s.ArraySize = 1; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_DEFAULT;
        s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE; s.Format = DXGI_FORMAT_R32_UINT; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        do {
            step = 20; if (FAILED(hr = ShareAs(s, ll.mask11, ll.mask12))) break;
            step = 21; if (FAILED(hr = g.device11->CreateShaderResourceView(ll.mask11.Get(), nullptr, &ll.maskSrv))) break;
            g.device12->CreateRenderTargetView(ll.mask12.Get(), nullptr, ll.rtvHeap->GetCPUDescriptorHandleForHeapStart());
            s.MiscFlags = 0; s.Format = td.Format;
            for (int i = 0; i < 2 && SUCCEEDED(hr); ++i) {
                ll.scratch[i].Reset(); ll.scratchRtv[i].Reset(); ll.scratchSrv[i].Reset();
                step = 22 + i; if (FAILED(hr = g.device11->CreateTexture2D(&s, nullptr, &ll.scratch[i]))) break;
                if (FAILED(hr = g.device11->CreateRenderTargetView(ll.scratch[i].Get(), nullptr, &ll.scratchRtv[i]))) break;
                hr = g.device11->CreateShaderResourceView(ll.scratch[i].Get(), nullptr, &ll.scratchSrv[i]);
            }
        } while (false);
        Log("local lights: light targets %ux%u format %d; mask and scratch targets -> 0x%08lx (step %d)", td.Width, td.Height, (int)td.Format, hr, step);
        if (FAILED(hr)) { ll.ok = false; return false; }
        ll.width = td.Width; ll.height = td.Height; ll.format = td.Format;
    }
    return true;
}
// stage 0: `lights` is an array of `count` BSLight*; returns 1 when their visibility was traced. stage 1: `lights` points at
// one BSLight* about to be drawn; returns 1 when the light targets were switched to the scratch targets. stage 2: after
// that light was drawn; the masked picture is added to the real targets and they are bound again. stage 3: 1 when the
// light at `lights` is among those traced by the last stage 0 (the game then draws it with its unshadowed technique).
// The game binds render targets lazily, from its own table, whenever its state is marked changed; binding the scratch
// targets behind its back lasts only until then. So while a draw is redirected, the table's views for the two light
// targets are the scratch views too. PointLightTargets(false) puts the game's views back.
static struct { game::RendererData* rd; UINT id[2]; ID3D11RenderTargetView* view[2]; bool on; } g_pointed;
static void PointLightTargets(bool toScratch, const game::RendererData* rd = nullptr, UINT a = 0, UINT b = 0, bool second = false)
{
    if (g_pointed.on) { for (int i = 0; i < 2; ++i) if (g_pointed.view[i]) g_pointed.rd->renderTargets[g_pointed.id[i]].rtView = g_pointed.view[i]; g_pointed.on = false; }
    if (!toScratch || !rd) return;
    g_pointed.rd = const_cast<game::RendererData*>(rd); g_pointed.id[0] = a; g_pointed.id[1] = b;
    g_pointed.view[0] = g_pointed.rd->renderTargets[a].rtView; g_pointed.view[1] = second ? g_pointed.rd->renderTargets[b].rtView : nullptr;
    g_pointed.rd->renderTargets[a].rtView = ll.scratchRtv[0].Get(); if (second) g_pointed.rd->renderTargets[b].rtView = ll.scratchRtv[1].Get();
    g_pointed.on = true;
}
__declspec(dllexport) int __cdecl F4RHI_LocalLights(int stage, void* lights, int count, void* rendererData, void* renderTargetManager, int secondTarget)
{
    if (!Bridged() || dv.failed || !lights || !rendererData || !renderTargetManager) return 0;
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    const UINT* rtIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds);
    UINT a = rtIds[33], b = rtIds[34];
    if (stage == 0) {
        ll.count = 0; ll.current = -1;
        if (!g_localShadows.load(std::memory_order_relaxed) || count <= 0 || (RtNextFlags() & 8)) return 0;   // (with F4RHI_LIGHTSHADOWS the lights are that pass's)
        const UINT* dsIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kDepthStencilTargetIds);
        UINT ds = dsIds[game::DS_MAIN];
        RayViewArgs ray = {}; ray.fromGame = true; ray.depthMin = GameDepthMin(); ray.bias = 2.0f;
        CameraRead cam = {}; CameraPick pick = {};
        if (!(ds < 13 && a < 101 && rd->depthStencilTargets[ds].texture && rd->renderTargets[a].rtView && rd->renderTargets[a].texture &&
              ReadCameraCache(&cam, &pick) && ClipToWorld(cam.viewProj, cam.viewDir, ray.clipToWorld, nullptr))) return 0;
        memcpy(ray.posAdjust, cam.posAdjust, sizeof ray.posAdjust); memcpy(g_cameraPos, cam.posAdjust, sizeof g_cameraPos);
        ID3D11Texture2D* depth = rd->depthStencilTargets[ds].texture;
        if (!DepthViewPrepare(depth, rd->renderTargets[a].texture, true) || !LocalLightsReady(rd->renderTargets[a].texture)) return 0;
        if (ll.width != dv.width || ll.height != dv.height) return 0;
        double t0 = NowMs(); HRESULT hr;
        float rel[32 * 4]; int n = 0; void* const* list = static_cast<void* const*>(lights);
        static int described = 0;
        for (int i = 0; i < count && n < 32; ++i) {
            LightRead r; if (!list[i] || !ReadLight(list[i], &r) || !(r.radius > 1 && r.radius < 100000)) continue;
            if (described < 6) { ++described; Log("local lights: light %p at %.0f %.0f %.0f from the camera, radius %.0f (floats from +0x128: %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f)", list[i],
                r.pos[0] - cam.posAdjust[0], r.pos[1] - cam.posAdjust[1], r.pos[2] - cam.posAdjust[2], r.radius, r.near8[0], r.near8[1], r.near8[2], r.near8[3], r.near8[4], r.near8[5], r.near8[6], r.near8[7]); }
            rel[n * 4] = r.pos[0] - cam.posAdjust[0]; rel[n * 4 + 1] = r.pos[1] - cam.posAdjust[1]; rel[n * 4 + 2] = r.pos[2] - cam.posAdjust[2]; rel[n * 4 + 3] = r.radius;
            ll.lights[n++] = list[i];
        }
        if (!n) return 0;
        {   // the screen rectangle each light's sphere can reach (the whole screen when the sphere crosses the eye plane)
            double m[16], inv[16]; for (int i = 0; i < 16; ++i) m[i] = ray.clipToWorld[i];
            static const bool rects = !EnvIs("F4RHI_LLRECT", "0"); bool have = rects && Invert4(m, inv);
            static int saidRect = 0;
            for (int k = 0; k < n; ++k) {
                D3D11_RECT full = { 0, 0, (LONG)dv.width, (LONG)dv.height }; ll.rect[k] = full; if (!have) continue;
                double lo[2] = { 1e30, 1e30 }, hi[2] = { -1e30, -1e30 }; bool behind = false; double r = rel[k * 4 + 3];
                for (int corner = 0; corner < 8 && !behind; ++corner) {
                    double p[4] = { rel[k * 4] + ((corner & 1) ? r : -r), rel[k * 4 + 1] + ((corner & 2) ? r : -r), rel[k * 4 + 2] + ((corner & 4) ? r : -r), 1 }, c4[4];
                    for (int i = 0; i < 4; ++i) c4[i] = inv[i * 4] * p[0] + inv[i * 4 + 1] * p[1] + inv[i * 4 + 2] * p[2] + inv[i * 4 + 3] * p[3];
                    if (c4[3] <= 1e-3) { behind = true; break; }
                    double x = (c4[0] / c4[3] * 0.5 + 0.5) * RenderW(), y = (0.5 - c4[1] / c4[3] * 0.5) * RenderH();
                    if (x < lo[0]) lo[0] = x; if (x > hi[0]) hi[0] = x; if (y < lo[1]) lo[1] = y; if (y > hi[1]) hi[1] = y;
                }
                if (behind) continue;
                D3D11_RECT q = { (LONG)floor(lo[0]) - 2, (LONG)floor(lo[1]) - 2, (LONG)ceil(hi[0]) + 2, (LONG)ceil(hi[1]) + 2 };
                if (q.left < 0) q.left = 0; if (q.top < 0) q.top = 0; if (q.right > (LONG)dv.width) q.right = (LONG)dv.width; if (q.bottom > (LONG)dv.height) q.bottom = (LONG)dv.height;
                if (q.right <= q.left || q.bottom <= q.top) { q.left = q.top = 0; q.right = q.bottom = 1; }   // off the screen: next to nothing to do
                ll.rect[k] = q;
                if (saidRect < 8) { ++saidRect; Log("local lights: light %d at %.0f %.0f %.0f radius %.0f -> screen rectangle %ld %ld %ld %ld", k, rel[k * 4], rel[k * 4 + 1], rel[k * 4 + 2], r, q.left, q.top, q.right, q.bottom); }
            }
        }
        AtlasService();
        // Direct3D 11: copy the depth, signal
        if (dv.src != depth || !dv.srcSrv) {
            D3D11_SHADER_RESOURCE_VIEW_DESC v = {}; v.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels = 1;
            dv.srcSrv.Reset(); dv.src = depth;
            if (FAILED(g.device11->CreateShaderResourceView(depth, &v, &dv.srcSrv))) return 0;
        }
        {
            ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)dv.width, (float)dv.height, 0, 1 };
            ID3D11RenderTargetView* rtv = dv.depthRtv11.Get(); ID3D11ShaderResourceView* sr = dv.srcSrv.Get();
            c->OMSetRenderTargets(1, &rtv, nullptr); c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(dv.ps11.Get(), nullptr, 0); c->PSSetShaderResources(0, 1, &sr); c->Draw(3, 0);
            ComPtr<ID3D11CommandList> cl; if (FAILED(c->FinishCommandList(FALSE, &cl))) return 0;
            g.context11->ExecuteCommandList(cl.Get(), TRUE);
        }
        UINT64 copied = ++g.fenceValue; Signal11(copied); g.context11->Flush();
        // Direct3D 12: wait for it, build the scene if this frame has not yet, trace, signal
        WaitForD3D12(dv.lastSubmitted);
        subq::Wait(g.queue.Get(), g.fence12.Get(), copied);
        memcpy(ll.lightsAt, rel, sizeof(float) * 4 * n);
        g.allocator->Reset(); subq::BeforeReset(g.list.Get()); g.list->Reset(g.allocator.Get(), ll.pso.Get());
        RayViewBuild(ray); if (RayViewEmpty("local lights")) return 0;   // (the lights are drawn as the game draws them)
        Transition(dv.depth12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        Transition(ll.mask12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET); AtlasUse(true);
        D3D12_VIEWPORT vp = { 0, 0, (float)dv.width, (float)dv.height, 0, 1 }; D3D12_RECT sc = { 0, 0, (LONG)RenderW(), (LONG)RenderH() };
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = ll.rtvHeap->GetCPUDescriptorHandleForHeapStart(); ID3D12DescriptorHeap* heaps[] = { dv.srvHeap.Get() };
        g.list->SetDescriptorHeaps(1, heaps);
        static float lightNear = -1; if (lightNear < 0) { char e[32]; lightNear = GetEnvironmentVariableA("F4RHI_LIGHTNEAR", e, sizeof e) ? (float)atof(e) : 16.0f; }
        float c[24]; memcpy(c, ray.clipToWorld, 64); c[16] = (float)RenderW(); c[17] = (float)RenderH(); UINT un = (UINT)n; memcpy(&c[18], &un, 4); c[19] = ray.bias;
        c[20] = lightNear; c[21] = c[22] = 0; c[23] = ray.depthMin;
        g.list->SetPipelineState(ll.pso.Get()); g.list->SetGraphicsRootSignature(ll.root.Get());
        g.list->SetGraphicsRootDescriptorTable(0, dv.srvHeap->GetGPUDescriptorHandleForHeapStart());
        g.list->SetGraphicsRootShaderResourceView(1, scene.tlasAddress);
        g.list->SetGraphicsRoot32BitConstants(2, 24, c, 0);
        g.list->SetGraphicsRootConstantBufferView(3, ll.lightsCb->GetGPUVirtualAddress()); CutoutsBind(4);
        g.list->RSSetViewports(1, &vp); g.list->RSSetScissorRects(1, &sc); g.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        g.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); g.list->DrawInstanced(3, 1, 0, 0);
        Transition(dv.depth12.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
        Transition(ll.mask12.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON); AtlasUse(false);
        if (FAILED(hr = g.list->Close())) { Log("local lights: list Close -> 0x%08lx", hr); ll.ok = false; return 0; }
        ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists);
        UINT64 drawn = ++g.fenceValue; subq::Signal(g.queue.Get(), g.fence12.Get(), drawn); dv.lastSubmitted = drawn;
        Wait11(drawn);
        if (FAILED(hr = g.device12->GetDeviceRemovedReason())) { Log("local lights: Direct3D 12 device lost, 0x%08lx", hr); dv.failed = true; return 0; }
        ll.count = n; ll.forPresent = g_presentIndex + 1; ll.ms += NowMs() - t0; ll.lightsSum += n;
        static UINT64 countedPresent = ~0ull; bool newFrame = countedPresent != g_presentIndex; if (newFrame) { countedPresent = g_presentIndex; ++ll.frames; }   // the pass runs twice a frame: plain lights, then shadow-casting ones
        if (newFrame && ll.frames % 600 == 30) { Log("local lights: %.1f lights a frame traced, %.1f drawn through the mask, %.2f ms a frame for the trace pass (%ld frames); tiled lighting flag %d",
            (double)ll.lightsSum / 600, (double)ll.drawn / 600, ll.ms / 600, ll.frames, (int)*((const unsigned char*)GetModuleHandleA(nullptr) + RVA(0x672327c))); ll.ms = 0; ll.lightsSum = 0; ll.drawn = 0; }
        return 1;
    }
    if (ll.forPresent != g_presentIndex + 1 || !ll.ok) return 0;
    const void* light = *static_cast<void* const*>(lights);
    if (stage == 3) { for (int i = 0; i < ll.count; ++i) if (ll.lights[i] == light) return 1; return 0; }   // was this light traced? (nothing is changed)
    if (stage == 1) {
        if (ll.current >= 0) return 0;
        int bit = -1; for (int i = 0; i < ll.count; ++i) if (ll.lights[i] == light) { bit = i; break; }
        if (bit < 0) return 0;
        ID3D11RenderTargetView* now[2] = {}; ID3D11DepthStencilView* dsv = nullptr;
        g.context11->OMGetRenderTargets(2, now, &dsv);
        bool expected = a < 101 && now[0] && now[0] == rd->renderTargets[a].rtView && (!now[1] || (secondTarget && b < 101 && now[1] == rd->renderTargets[b].rtView));
        if (!expected) {
            static int said = 0; if (said++ < 3) Log("local lights: the light targets are not the ones bound (%p %p, expected %p %p); light drawn unshadowed", now[0], now[1], rd->renderTargets[a].rtView, b < 101 ? rd->renderTargets[b].rtView : nullptr);
            for (auto* v : now) if (v) v->Release(); if (dsv) dsv->Release(); return 0;
        }
        const float zero[4] = { 0, 0, 0, 0 };
        // the whole target is cleared: ID3D11DeviceContext1::ClearView with the light's rectangle left it uncleared here
        g.context11->ClearRenderTargetView(ll.scratchRtv[0].Get(), zero); if (now[1]) g.context11->ClearRenderTargetView(ll.scratchRtv[1].Get(), zero);
        ID3D11RenderTargetView* to[2] = { ll.scratchRtv[0].Get(), now[1] ? ll.scratchRtv[1].Get() : nullptr };
        g.context11->OMSetRenderTargets(now[1] ? 2 : 1, to, dsv);
        PointLightTargets(true, rd, a, b, now[1] != nullptr); ll.saved[0] = now[0]; ll.saved[1] = now[1]; ll.savedDs = dsv; ll.current = bit;   // the references are kept until stage 2
        return 1;
    }
    if (stage == 2) {
        if (ll.current < 0) return 0;
        int targets = ll.saved[1] ? 2 : 1; PointLightTargets(false);
        {   // is the scratch target still the one bound? (the game must not have put its own back for the draw)
            static int said = 0;
            if (said < 4) { ++said; ID3D11RenderTargetView* now[2] = {}; g.context11->OMGetRenderTargets(2, now, nullptr);
                Log("local lights: after the light's draw the bound targets are %p %p (scratch %p %p, the game's %p %p)", now[0], now[1], ll.scratchRtv[0].Get(), ll.scratchRtv[1].Get(), ll.saved[0], ll.saved[1]);
                for (auto* v : now) if (v) v->Release(); }
        }
        {
            ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)ll.width, (float)ll.height, 0, 1 };
            ID3D11ShaderResourceView* sr[3] = { ll.scratchSrv[0].Get(), targets == 2 ? ll.scratchSrv[1].Get() : nullptr, ll.maskSrv.Get() }; const float factor[4] = { 1, 1, 1, 1 };
            static const UINT debugTint = EnvIs("F4RHI_LOCALDEBUG", "1") ? 1u : 0u; UINT bits[4] = { (UINT)ll.current, debugTint, 0, 0 }; ID3D11Buffer* cb = ll.cb.Get();
            c->UpdateSubresource(cb, 0, nullptr, bits, 0, 0);
            c->OMSetRenderTargets((UINT)targets, ll.saved, nullptr); c->OMSetBlendState(ll.add.Get(), factor, ~0u);
            c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->RSSetState(ll.scissor.Get()); c->RSSetScissorRects(1, &ll.rect[ll.current]);
            c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(ll.psAdd.Get(), nullptr, 0); c->PSSetShaderResources(0, 3, sr); c->PSSetConstantBuffers(0, 1, &cb); c->Draw(3, 0);
            ComPtr<ID3D11CommandList> cl;
            // the scratch targets must not be bound for output while the list reads them
            g.context11->OMSetRenderTargets((UINT)targets, ll.saved, ll.savedDs);
            if (SUCCEEDED(c->FinishCommandList(FALSE, &cl))) g.context11->ExecuteCommandList(cl.Get(), TRUE);
        }
        for (auto*& v : ll.saved) if (v) { v->Release(); v = nullptr; }
        if (ll.savedDs) { ll.savedDs->Release(); ll.savedDs = nullptr; }
        ll.current = -1; ++ll.drawn;
        return 1;
    }
    return 0;
}

// One full-screen ray tracing pass in the middle of the game's frame: Direct3D 11 copies the depth and signals, Direct3D 12
// builds the scene (if this frame has not yet), draws with `pso` into `target12`, signals; Direct3D 11 waits for it.
// `c24`: the 24 root constants (b0). The root signature is the scene's (depth table, scene, constants).
// `compute`: the pass is a compute shader; then its root signature has the same five parameters and u0 in the table (descriptor 4,
// a view of `target12`), and `rtv` is not used.
struct TraceCompute { ID3D12RootSignature* root; UINT groups[2]; };
static bool TracePass(ID3D11Texture2D* depth, const RayViewArgs& ray, ID3D12PipelineState* pso, ID3D12Resource* target12, D3D12_CPU_DESCRIPTOR_HANDLE rtv, const float* c24, const char* gpuName = "trace pass", const D3D12_RECT* runOn = nullptr, UINT constants = 24, const TraceCompute* compute = nullptr)   // runOn: the pixels the pass is run for when not the rendered rectangle (the sun shafts' packed trace)
{
    HRESULT hr;
    AtlasService();
    if (dv.src != depth || !dv.srcSrv) {
        D3D11_SHADER_RESOURCE_VIEW_DESC v = {}; v.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels = 1;
        dv.srcSrv.Reset(); dv.src = depth;
        if (FAILED(g.device11->CreateShaderResourceView(depth, &v, &dv.srcSrv))) return false;
    }
    {
        ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)dv.width, (float)dv.height, 0, 1 };
        ID3D11RenderTargetView* rt11 = dv.depthRtv11.Get(); ID3D11ShaderResourceView* sr = dv.srcSrv.Get();
        c->OMSetRenderTargets(1, &rt11, nullptr); c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(dv.ps11.Get(), nullptr, 0); c->PSSetShaderResources(0, 1, &sr); c->Draw(3, 0);
        ComPtr<ID3D11CommandList> cl; if (FAILED(c->FinishCommandList(FALSE, &cl))) return false;
        g.context11->ExecuteCommandList(cl.Get(), TRUE);
    }
    UINT64 copied = ++g.fenceValue; Signal11(copied); g.context11->Flush();
    subq::Wait(g.queue.Get(), g.fence12.Get(), copied);
    subq::BeforeReset(g.list.Get()); g.list->Reset(List12Allocator(), pso);   // (no wait for our previous list: RayViewBuild waits for last frame's when it builds)
    RayViewBuild(ray); if (RayViewEmpty(gpuName)) return false;
    g_gpuTime.Begin(g.list.Get(), gpuName);
    if (compute) {
        const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, rest = D3D12_RESOURCE_STATE_COMMON, write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        Transition(dv.depth12.Get(), rest, read); Transition(target12, rest, write); if (scene.atlas12) Transition(scene.atlas12.Get(), rest, read);
        ID3D12DescriptorHeap* heaps[] = { dv.srvHeap.Get() }; g.list->SetDescriptorHeaps(1, heaps);
        g.list->SetPipelineState(pso); g.list->SetComputeRootSignature(compute->root);
        g.list->SetComputeRootDescriptorTable(0, dv.srvHeap->GetGPUDescriptorHandleForHeapStart());
        g.list->SetComputeRootShaderResourceView(1, scene.tlasAddress);
        g.list->SetComputeRoot32BitConstants(2, constants, c24, 0);
        const D3D12_GPU_VIRTUAL_ADDRESS pool = scene.uvPool->GetGPUVirtualAddress();   // as CutoutsBind
        g.list->SetComputeRootShaderResourceView(3, scene.infoBuffer ? scene.infoBuffer->GetGPUVirtualAddress() : pool); g.list->SetComputeRootShaderResourceView(4, pool);
        g.list->Dispatch(compute->groups[0], compute->groups[1], 1);
        Transition(dv.depth12.Get(), read, rest); Transition(target12, write, rest); if (scene.atlas12) Transition(scene.atlas12.Get(), read, rest);
    } else {
    Transition(dv.depth12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(target12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET); AtlasUse(true);
    D3D12_VIEWPORT vp = { 0, 0, (float)dv.width, (float)dv.height, 0, 1 }; D3D12_RECT sc = { 0, 0, (LONG)RenderW(), (LONG)RenderH() };
    if (runOn) sc = *runOn;   // (the triangle covers the viewport and the shaders read SV_Position only, so the scissor alone says where they run; a target smaller than the viewport is clipped to its own size)
    ID3D12DescriptorHeap* heaps[] = { dv.srvHeap.Get() };
    g.list->SetDescriptorHeaps(1, heaps);
    g.list->SetPipelineState(pso); g.list->SetGraphicsRootSignature(scene.root.Get());
    g.list->SetGraphicsRootDescriptorTable(0, dv.srvHeap->GetGPUDescriptorHandleForHeapStart());
    g.list->SetGraphicsRootShaderResourceView(1, scene.tlasAddress);
    g.list->SetGraphicsRoot32BitConstants(2, constants, c24, 0); CutoutsBind(3);
    g.list->RSSetViewports(1, &vp); g.list->RSSetScissorRects(1, &sc); g.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    g.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); g.list->DrawInstanced(3, 1, 0, 0);
    Transition(dv.depth12.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    Transition(target12, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON); AtlasUse(false);
    }
    g_gpuTime.End(g.list.Get(), gpuName); g_gpuTime.Resolve(g.list.Get());
    if (FAILED(hr = g.list->Close())) { Log("trace pass: list Close -> 0x%08lx", hr); return false; }
    ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists);
    UINT64 drawn = ++g.fenceValue; subq::Signal(g.queue.Get(), g.fence12.Get(), drawn); dv.lastSubmitted = drawn; g_gpuTime.Submitted(drawn);
    Wait11(drawn);
    if (FAILED(hr = g.device12->GetDeviceRemovedReason())) { Log("trace pass: Direct3D 12 device lost, 0x%08lx", hr); dv.failed = true; return false; }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// The rhi\rt passes in the game's frame (docs/port/rt_next.md section 7; checks R6, R8, R10): soft sun shadows with
// their denoiser (F4RHI_SOFTSHADOWS=1, used by F4RHI_SunShadows stage 1 in place of the one-ray mask) and one-bounce
// indirect light (F4RHI_GI=1, used by F4RHI_Ambient in place of the traced occlusion). Both off in the code; the play configuration switches F4RHI_GI on.
// One Begin .. End a frame, run by whichever of the two stages comes first (the sun's is first when the sun is drawn);
// the other finds the result. Direct3D 11 side: normals (target 27), motion vectors (target 32) and depth are copied
// as for the debug views; Direct3D 12 side: the scene is built, the passes run as compute on g.list, and the results
// are copied into two shared half-float textures the Direct3D 11 passes read.
// Written for native mode (one device); it uses only what the older passes use to cross devices, so two-device mode
// runs the same code, with two more texture copies before the fence. Not run in the game yet.
//   F4RHI_SUNRADIUS   angular radius of the sun in degrees (default 0.27; 0 gives hard shadows through the new plumbing)
//   F4RHI_RTDENOISE   0: the raw traces (default 1); nrd: NVIDIA's NRD (SIGMA for the sun's shadows, ReLAX for the
//                     indirect light) in place of the passes' own denoiser, in a build made with rhi\build.ps1 -Nrd;
//                     in any other build, or when NRD fails, the own denoiser runs and the log says so (docs/port/rt_nrd.md)
//   F4RHI_RTSPP       shadow rays a pixel (1); F4RHI_GI_SPP indirect rays a traced pixel (1)
//   F4RHI_GI_BLEND    0..1 between the game's ambient and the traced light (1); F4RHI_GI_DEBUG=1 shows the traced light alone
//   F4RHI_GI_SUNSCALE multiplies the sun's colour at hits (1); F4RHI_GI_AMBSCALE the ambient returned by misses (1)
//   F4RHI_GI_FLOOR    share of the ambient given to hits with no light from last frame (default 0.5 indoors, 0 outdoors)
//   F4RHI_GI_SUN      0 / 1 forces the sun off / on at hits (default: on outdoors, off in interiors)
//   F4RHI_GI_ALBEDO   colour of surfaces whose texture is not (yet) in the colour table (0.5)
//   F4RHI_GI_EMISSIVE scale of what surfaces give off at hits (1; 0: none)
//   F4RHI_GI_LIGHTS   local lights at hits: 0 none, 1 the shadow-casting ones, 2 all, each with a shadow ray (default),
//                     3 all, the game's unshadowed ones without a shadow ray (as the game draws them)
//   F4RHI_GI_LIT      1: hits that were on screen last frame take their light from last frame's diffuse light target
//                     (33, copied at Present) instead of being lit again (default 0 until checked in the game)
//   F4RHI_GI_BACKFACE 1: a ray that meets the back of a one-sided surface sees darkness (default 0: lit like a front)
//   F4RHI_BACKSUN     surfaces facing away from the sun in the soft mask: 0 no sun, 1 (default) leaves and other cut-outs get
//                     what reaches their sunward side, 2 every thin sheet does (as before 2026-12-26: walls glowed)
//   F4RHI_RTBIASMAX   the ray start's offset grows with distance up to this many times its base of 2 units (16)
//   F4RHI_RTGEONORMAL 0: the denoiser's edge tests use the G-buffer's bump-mapped normal, as they did (default 1: the
//                     surface's own normal rebuilt from depth; with a jittered projection the bump-mapped one changes
//                     every frame at a pixel and the history was thrown away all over rough surfaces: rt_scale.md)
//   F4RHI_RTRESCUE    0: no 3x3 search for history when the reprojected taps fail (default 1)
//   F4RHI_RTJITTEREXACT 1: history fetched where the point was drawn last frame (default 0; measured worse: rt_scale.md)
//   F4RHI_RTSKIPFLAT  0: the shadow filter works on fully lit and fully dark pixels too (default 1: they pass through; rt_scale.md)
//   F4RHI_GI_BOUNCES  1 (default): one bounce and what last frame's picture adds; 2: a radiance cache holding one bounce;
//                     3 and more, or "all": the cache holds every bounce (docs/port/rt_bounces.md). Both indirect passes.
//   F4RHI_GI_CACHE    1: the cache only at hits the screen has no answer for; 2: at every hit (default when
//                     F4RHI_GI_BOUNCES is 2 or more). Set alone it means every bounce.
//   F4RHI_GI_CACHE_SCALE  look control, not physical: multiplies what hits take from the cache (1)
//   F4RHI_GI_CACHE_AMB    with the cache on, multiplies the ambient at misses and the share of it given to hits without
//                     an answer (1: unchanged; 0: the cache and the lamps are all the light the trace has)
//   F4RHI_GI_CACHE_HISTORY updates a cell is averaged over (4); _CELL smallest cell's edge in units (16); _BUDGET rays a
//                     frame (65536); _CELLS log2 of the table's cells (19: 24 MB); _JITTER (0.5); _VIS 0: no anchor test
//                     (leaks, for comparison), 2: the anchor ray at every hit; _DEBUG 1: show the cache's light
//   F4RHI_RTTRANSMIT  1 / 2: thin things let a tinted share of the light through (default 0; RtTransmit above, rt_transmission.md)
// ---------------------------------------------------------------------------------------------------------------------
// hitch-s1d: the local lights' two upload buffers (the list and its grid), in turn. The processor rewrites them every
// frame and the passes' lists read them on the GPU. That was safe while RayViewBuild waited for last frame's lists once
// a frame; with F4RHI_SCENERING it no longer waits, and a list still in flight read a grid being overwritten: offsets
// of two different grids, a cell "count" of up to four billion, a dispatch that never ended (the device lost on a
// driver time-out with no page fault, 2026-12-25, museum stands; BASELINE_CHECKS P10). Now the set written is one no
// list in flight reads, as the scene's own buffers are (hitch\scene_jobs.inl, RingTake). Only while the scene's ring is
// on (without it the wait is there). F4RHI_LIGHTRING=0: the wait for our lists instead of the sets.
struct LightSets { enum { kSets = 3 }; struct Set { ComPtr<ID3D12Resource> light, grid; void* lightAt = nullptr; void* gridAt = nullptr; UINT64 fence = 0; bool made = false; }; Set s[kSets]; int now = -1; long taken = 0, waits = 0; };
static std::atomic<long> g_lightSetWaits{ 0 }, g_lightSetTaken{ 0 };
static void LightSetsTake(LightSets& t, UINT64 lightBytes, UINT64 gridBytes, ComPtr<ID3D12Resource>& light, rtp::Light*& lightAt, ComPtr<ID3D12Resource>& grid, UINT*& gridAt)
{
    if (!g_sceneRingOn || !light || !grid) return;   // (RayViewBuild has waited for last frame's lists)
    static const bool off = EnvIs("F4RHI_LIGHTRING", "0");
    if (off) { WaitForD3D12(dv.lastSubmitted); return; }
    if (t.now < 0) { t.now = 0; LightSets::Set& first = t.s[0]; first.light = light; first.grid = grid; first.lightAt = lightAt; first.gridAt = gridAt; first.made = true; }
    t.s[t.now].fence = g.fenceValue;   // every list that reads the set written last time has been submitted by now
    const UINT64 done = g.fence12->GetCompletedValue(); int pick = -1;
    for (int k = 1; k < LightSets::kSets && pick < 0; ++k) { const int i = (t.now + k) % LightSets::kSets; if (!t.s[i].made || t.s[i].fence <= done) pick = i; }
    if (pick < 0) { pick = (t.now + 1) % LightSets::kSets; WaitForD3D12(t.s[pick].fence); ++t.waits; ++g_lightSetWaits; }
    LightSets::Set& s = t.s[pick];
    if (!s.made) {
        if (FAILED(Buffer12(lightBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, s.light)) || FAILED(s.light->Map(0, nullptr, &s.lightAt)) ||
            FAILED(Buffer12(gridBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, s.grid)) || FAILED(s.grid->Map(0, nullptr, &s.gridAt))) {
            s = LightSets::Set(); WaitForD3D12(dv.lastSubmitted); return;   // no other set: the one in use, once nothing reads it
        }
        s.made = true;
    }
    light = s.light; lightAt = static_cast<rtp::Light*>(s.lightAt); grid = s.grid; gridAt = static_cast<UINT*>(s.gridAt); t.now = pick; ++t.taken; ++g_lightSetTaken;
}
struct RtNext {
    bool failed = false; UINT width = 0, height = 0;
    rtp::Passes passes;
    rtnrd::Denoiser nrd; bool nrdLost = false; UINT nrdW = 0, nrdH = 0;   // F4RHI_RTDENOISE=nrd; nrdW, nrdH: the rendered rectangle NRD's textures were made for (0: NRD is not running)
    rtp::RadianceCache cache; bool useCache = false, cacheSaid = false, indoorCache = false; float cacheAmb = 1, cacheLook = 1; UINT64 cacheSpace = 0;   // F4RHI_GI_BOUNCES / F4RHI_GI_CACHE: the further bounces from a world-space cache, for both indirect passes
    rtp::RestirGi restir; bool useRestir = false;   // F4RHI_GI=restir: the indirect light comes from restir.Render instead of passes.Gi
    bool sunDark = false;   // the sun gives no light this frame: its shadows are not traced
    ComPtr<ID3D11Texture2D> mask11, gi11; ComPtr<ID3D12Resource> mask12, gi12; ComPtr<ID3D11ShaderResourceView> maskSrv, giSrv;
    ComPtr<ID3D11PixelShader> psMask, psAddGi;
    UINT64 ranAt = 0, okAt = 0; int result = 0; UINT frame = 0;
    bool havePrev = false; double prevClip[16] = {}; float prevPosAdjust[3] = {}, prevEye[3] = {};   // last frame: unjittered view-projection (clip = M x scene position), PosAdjust, eye in that frame's scene space
    float sunRadius = 0.27f, blend = 1, sunScale = 1, ambScale = 1, floorIn = -1; int forceSun = -1; UINT shadowSpp = 1, giSpp = 1; bool debugGi = false;
    int lightMode = 2; bool useLit = false, backBlack = false, backSun = true, backSheets = false; float biasMax = 16; float thinLayers = 3, thinTint = 1; bool thinDebug = false;
    bool geoNormal = true, rescue = true, jitterExact = false; float prevJitter[2] = {}, jitterMost = 0; UINT renderW = 0, renderH = 0; double recordMs = 0;   // rt_scale.md: jitter in pixels of the rendered rectangle; recordMs: the CPU's part that is the passes themselves
    // local lights at hits: this frame's list and its grid, in two upload buffers
    ComPtr<ID3D12Resource> lightBuf, gridBuf; rtp::Light* lightAt = nullptr; UINT* gridAt = nullptr; UINT lightCount = 0; LightSets lightSets; /* hitch-s1d */ std::vector<UINT> grid; rtp::Constants gridC = {};
    long lightsSum = 0, lightsBusy = 0, lightsBox = 0, lightsLast = 0; float sunImageScale = 1;
    // for the local lights' pass (F4RHI_LIGHTSHADOWS), which runs later in the frame: this frame's constants and inputs as Begin had them
    rtp::Frame kept; UINT64 preparedAt = 0; int cameraEntry = -1; float eyeNow[3] = {}, posAdjustNow[3] = {};
    // last frame's diffuse light (the game's target 33 as it stood at Present), for F4RHI_GI_LIT
    ComPtr<ID3D11Texture2D> lit11; ComPtr<ID3D12Resource> lit12; UINT64 litAt = 0; long litFrames = 0; bool litFailed = false;
    double ms = 0; long frames = 0, shadowFrames = 0, giFrames = 0;
};
static RtNext rn;
static void Crumb(ID3D12GraphicsCommandList* l, const char* name);   // (hitch-s1d, defined above RtNextRun: the reflection pass names its dispatches too)
#include "rt/rt_reflect_game.inl"   // ray-traced reflections (F4RHI_RTREFLECT): ReflectInputs11, ReflectRun12, ReflectCompose, ReflectKeepScene
#include "rt/rt_rayregen_game.inl"  // AMD's Ray Regeneration as the denoiser (F4RHI_RAYREGEN): RayRegenInputs11, RayRegenBegin, RayRegenEnd, RayRegenLamps
#include "options/cards.inl"   // which maker's denoiser this card can run, for the options' rows
struct CameraMore { float viewMat[16]; float unjittered[16]; };
static bool ReadCameraMore(int entry, CameraMore* o)   // the same cache entry ReadCameraCache picked: its view matrix (+0x50) and unjittered view-projection (+0x110)
{
    __try {
        const char* state = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x6541ef0);
        const char* data = *(const char* const*)(state + 0x140); const UINT count = *(const UINT*)(state + 0x150);
        if (!data || entry < 0 || (UINT)entry >= count) return false;
        const char* e = data + (size_t)entry * 0x250; memcpy(o->viewMat, e + 0x50, 64); memcpy(o->unjittered, e + 0x110, 64);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The sun's colour as the deferred light shader uses it (pow(diffuse, 2.2) x dimmer; NiLight diffuse +0x12c, dimmer
// +0x144: docs/port/rt_next.md 4.3), the game's directional ambient (NiTransform at 0x146721c30: three rows and the
// translation) and whether the cell is an interior (byte 0x146721bc4). From the source; to be checked in the game.
struct LightRead2 { float sun[3]; float amb[4][3]; bool interior; };
static bool ReadSunAndAmbient(LightRead2* o)
{
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        o->sun[0] = o->sun[1] = o->sun[2] = 0;
        const char* node = *(const char* const*)(exe + RVA(0x6721b70));
        const char* light = node ? *(const char* const*)(node + 0x1f8) : nullptr; const char* ni = light ? *(const char* const*)(light + 0xb8) : nullptr;
        if (ni) { const float* d = (const float*)(ni + 0x12c); const float dim = *(const float*)(ni + 0x144);
                  for (int i = 0; i < 3; ++i) { const float v = d[i] > 0 && d[i] < 64 ? powf(d[i], 2.2f) * dim : 0; o->sun[i] = v >= 0 && v < 1000 ? v : 0; } }
        const float* m = (const float*)(exe + RVA(0x6721c30));
        for (int r = 0; r < 4; ++r) for (int c = 0; c < 3; ++c) { const float v = m[r * 4 + c]; if (!(v > -1000 && v < 1000)) return false; o->amb[r][c] = v; }
        o->interior = *(exe + RVA(0x6721bc4)) != 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// What can be read of a light for its class (rt_lightclass.h; offsets from the decompiled source, none compared with the
// running game yet - the census prints every one of them so that they can be). BSLight (ctor 0x14285a930): NiLight
// +0xb8, projected texture +0x158, ambient +0x171, dynamic +0x172, portal-strict +0x173, specular +0x178, attenuation
// only +0x179, temporary +0x17e (the muzzle flash, 0x140fc7950), lens flare +0x188. There is no pointer to an owner in
// it: the owner is found as TESObjectREFR::FindReferenceFor3D (0x140408580) finds it, up the NiLight's parents
// (NiAVObject +0x28) to the first fade node (flags +0x108 bit 14) whose user data (+0x110) is a reference. Reference:
// form id +0x14, form type +0x1a (0x40 a placed reference, 0x41 an actor, above that projectiles and hazards), base form
// +0xe0. TESObjectLIGH (form type 0x22; Load 0x14031fec0, GenDynamic 0x140320a60): model path +0x70 (a BSFixedString:
// an entry whose text starts at +0x18), flags +0x154, sound +0x188, projected texture: a TESTexture at +0x190 whose name
// (a BSFixedString) is at +0x198, lens flare +0x1b0, god rays +0x1b8. The player (pointer at 0x145aa4388) keeps its Pip-Boy light's BSLight at +0xc38. NiNode: children +0x128,
// their count +0x132; NiNode's vtable 0x142e14818, BSFadeNode's 0x143085ee8.
struct LightRaw { rtp::LightFacts f; const void* ni; float pos[3]; float color[3]; const void* leaves[48]; UINT leafCount;
                  UINT64 rawSound, rawFlare, rawGodRays, rawBsFlare, rawBsTexture; char texture[40]; };   // the values behind the signs, as read (the census prints them)
static bool LightFactsRead(const void* bl, bool shadow, LightRaw* o)
{
    o->ni = nullptr; o->leafCount = 0; o->pos[0] = o->pos[1] = o->pos[2] = 0; o->color[0] = o->color[1] = o->color[2] = 0;
    o->rawSound = o->rawFlare = o->rawGodRays = o->rawBsFlare = o->rawBsTexture = 0; o->texture[0] = 0;
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const char* b = static_cast<const char*>(bl); const char* ni = *(const char* const*)(b + 0xb8); if (!ni) return false;
        rtp::LightFacts& f = o->f; o->ni = ni;
        f.temporary = b[0x17e] != 0; f.ambientOnly = b[0x171] != 0; f.dynamic = b[0x172] != 0; f.portalStrict = b[0x173] != 0; f.specular = b[0x178] != 0; f.attenuationOnly = b[0x179] != 0;
        o->rawBsFlare = *(const UINT64*)(b + 0x188); o->rawBsTexture = *(const UINT64*)(b + 0x158);
        f.lensFlare = o->rawBsFlare != 0; f.gobo = o->rawBsTexture != 0; f.shape = *(const UINT*)(b + 0x180); f.shadowInGame = shadow;
        f.radius = *(const float*)(ni + 0x138); memcpy(o->pos, ni + 0xa0, 12);
        { const float* d = (const float*)(ni + 0x12c); const float dimmer = *(const float*)(ni + 0x144), fade = *(const float*)(b + 0x10); const float k = dimmer >= 0 && dimmer < 1000 && fade >= 0 && fade < 1000 ? dimmer * fade : 0;
          for (int i = 0; i < 3; ++i) o->color[i] = d[i] >= 0 && d[i] < 1000 ? powf(d[i], 2.2f) * k : 0;
          f.intensity = 0.2126f * o->color[0] + 0.7152f * o->color[1] + 0.0722f * o->color[2]; }
        const char* player = *(const char* const*)(exe + RVA(0x5aa4388));
        if (player && *(const void* const*)(player + 0xc38) == bl) f.playerLight = true;
        const char* p = *(const char* const*)(ni + 0x28); f.parentKnown = p != nullptr; const char* root = nullptr; const char* ref = nullptr;
        for (int depth = 0; p && depth < 48; ++depth) {
            if ((*(const UINT64*)(p + 0x108) >> 14) & 1) { const char* r = *(const char* const*)(p + 0x110); if (r) { ref = r; root = p; break; } }
            p = *(const char* const*)(p + 0x28);
        }
        if (!ref) return true;
        f.ownerKnown = true; f.refFormId = *(const UINT*)(ref + 0x14); f.refFormType = *(const unsigned char*)(ref + 0x1a);
        if (const char* base = *(const char* const*)(ref + 0xe0)) {
            f.baseFormId = *(const UINT*)(base + 0x14); f.baseFormType = *(const unsigned char*)(base + 0x1a);
            if (f.baseFormType == rtp::FORM_LIGH) {
                f.lighKnown = true; f.lighFlags = *(const UINT*)(base + 0x154);
                const char* model = *(const char* const*)(base + 0x70); f.lighModel = model && model[0x18] != 0;
                // (the projected texture is a TESTexture at +0x190: its vtable there - set on every light form, which the first
                //  version took for "has a texture" and so called every light a fixture - and the name, a BSFixedString, at +0x198.
                //  The game asks for its length: TESObjectREFR's queueing code at 0x1400e1ac0, BSFixedString::QLength.)
                const char* tex = *(const char* const*)(base + 0x198); f.lighGobo = tex && tex[0x18] != 0;
                if (f.lighGobo) { for (int i = 0; i < 39 && tex[0x18 + i]; ++i) { const char ch = tex[0x18 + i]; o->texture[i] = ch >= 32 && ch < 127 ? ch : '?'; o->texture[i + 1] = 0; } }
                o->rawSound = *(const UINT64*)(base + 0x188); o->rawFlare = *(const UINT64*)(base + 0x1b0); o->rawGodRays = *(const UINT64*)(base + 0x1b8);
                f.lighSound = o->rawSound != 0; f.lighLensFlare = o->rawFlare != 0; f.lighGodRays = o->rawGodRays != 0;
            }
        }
        // what hangs under the owner's root beside the light: the caller looks each up among the scene's drawn shapes
        const char* const nodeVt = exe + RVA(0x2e14818); const char* const fadeVt = exe + RVA(0x3085ee8);
        const char* stack[32]; int sp = 0, visited = 0; stack[sp++] = root;
        while (sp && visited < 96) {
            const char* node = stack[--sp]; ++visited;
            const char* const* kids = *(const char* const* const*)(node + 0x128); const UINT count = *(const unsigned short*)(node + 0x132);
            if (!kids || count > 512) continue;
            for (UINT i = 0; i < count; ++i) { const char* k = kids[i]; if (!k || k == ni) continue; const char* vt = *(const char* const*)k;
                if (vt == nodeVt || vt == fadeVt) { if (sp < 32) stack[sp++] = k; } else if (o->leafCount < 48) o->leaves[o->leafCount++] = k; }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The class of a light the game is about to draw (the frame thread, after the scene of the frame was put together).
// Kept per BSLight and worked out again every 90 frames or so (8 while unknown): a light is not called a fill before it
// was seen for lcls.settle frames, and one found to be a fixture by a glowing shape stays one when that shape leaves the scene.
// *skipOut (in units of 4): how far from the light its shadow rays stop when a glowing shape - the lamp's own bulb or
// shade - is within the reach that makes it a fixture: past that shape's far side, F4RHI_LIGHTSHADOWS_SHADE at most.
static unsigned char LightClassOf(const void* bl, bool shadow, LightRaw* rawOut = nullptr, int* ruleOut = nullptr, float* glowOut = nullptr, unsigned char* skipOut = nullptr)
{
    if (skipOut) *skipOut = 0;
    if (!LightClassWanted() || !bl) return rtp::LC_UNKNOWN;
    std::lock_guard<std::mutex> hold(lcls.lock);
    const UINT64 now = g_presentIndex; auto it = lcls.cache.find(bl);
    if (it != lcls.cache.end() && !rawOut) {
        LightClasses::Entry& e = it->second; e.seen = now;
        const UINT64 period = e.cls == rtp::LC_UNKNOWN ? 8 : 90 + (((size_t)bl >> 4) & 31);
        if (now - e.at < period) { if (ruleOut) *ruleOut = e.rule; if (skipOut) *skipOut = e.skip; return e.cls; }
    }
    LightRaw raw; if (!LightFactsRead(bl, shadow, &raw)) { if (rawOut) *rawOut = raw; if (ruleOut) *ruleOut = 0; return rtp::LC_UNKNOWN; }
    rtp::LightFacts& f = raw.f; const void* nearest = nullptr; float nearestRadius = 0;
    f.emissiveKnown = lcls.glowKnown;
    { const float d = LightGlowNearest(raw.pos, &nearest, &nearestRadius); if (d < f.emissiveDistance) f.emissiveDistance = d; else { nearest = nullptr; nearestRadius = 0; } }
    unsigned char skip = 0;
    if (nearest && lcls.shade > 0 && f.emissiveDistance <= rtp::LightEmissiveReach(f.radius, lcls.rules)) { float v = f.emissiveDistance + 2 * nearestRadius + 4; if (v > lcls.shade) v = lcls.shade; skip = (unsigned char)(v / 4 > 63 ? 63 : v / 4); }
    for (UINT i = 0; i < raw.leafCount; ++i) { auto found = scene.instances.find(raw.leaves[i]); if (found == scene.instances.end()) continue;
        ++f.ownerGeometry; const SceneInstance& si = found->second;
        if (0.2126f * si.emissive[0] + 0.7152f * si.emissive[1] + 0.0722f * si.emissive[2] > lcls.emitMin || raw.leaves[i] == nearest) f.ownerEmissive = true; }
    int rule = 0; unsigned char cls = rtp::ClassifyLight(f, lcls.rules, lcls.list.data(), lcls.list.size(), &rule);
    const bool same = it != lcls.cache.end() && it->second.ni == raw.ni && it->second.refId == f.refFormId;
    const UINT64 first = same ? it->second.first : now;
    if (same && it->second.cls == rtp::LC_FIXTURE && (it->second.rule == rtp::LR_EMISSIVE_NEAR || it->second.rule == rtp::LR_OWN_EMISSIVE || it->second.rule == rtp::LR_MODEL) &&
        (rule == rtp::LR_BARE || rule == rtp::LR_NO_EMISSIVE_DATA || rule == rtp::LR_TOO_SMALL_OR_BRIGHT)) { cls = rtp::LC_FIXTURE; rule = it->second.rule; }
    if (cls == rtp::LC_FILL && rule == rtp::LR_BARE && now - first < lcls.settle) cls = rtp::LC_UNKNOWN;   // (asked again in 8 frames)
    if (same && it->second.skip > skip) skip = it->second.skip;   // (the shape may leave the scene; the lamp is still inside it)
    LightClasses::Entry e = { raw.ni, f.refFormId, f, cls, (unsigned char)rule, now, now, first, skip }; lcls.cache[bl] = e;
    if (skipOut) *skipOut = skip;
    if (lcls.cache.size() > 8192) for (auto c = lcls.cache.begin(); c != lcls.cache.end();) { if (now - c->second.seen > 600) c = lcls.cache.erase(c); else ++c; }
    if (rawOut) *rawOut = raw; if (ruleOut) *ruleOut = rule; if (glowOut) *glowOut = f.emissiveDistance;
    return cls;
}
// ---- F4RHI_EMISSIVE_LIGHTS: this frame's lights from the glowing shapes (the frame thread) ------------------------------
// The game's own lights that can be a shape's lamp (l[i].pos is relative to posAdjust; cls: their classes when they are
// not in the flags). A muzzle flash, the Pip-Boy's light or a fill is nobody's lamp.
static void EmissiveNote(std::vector<EmissiveLights::Near>& to, const rtp::Light* l, const unsigned char* cls, UINT n, const float* posAdjust)
{
    to.clear();
    for (UINT i = 0; i < n; ++i) {
        const UINT c = cls ? cls[i] : (l[i].flags >> rtp::LIGHT_CLASS_SHIFT) & 3; if (c == rtp::LC_EFFECT || c == rtp::LC_FILL) continue;
        to.push_back({ { l[i].pos[0] + posAdjust[0], l[i].pos[1] + posAdjust[1], l[i].pos[2] + posAdjust[2] }, rtp::LightEmissiveReach(l[i].radius, lcls.rules) * em.match });
    }
}
// What the scene knows of a glowing shape: its colour (the emit colour x scale the walk kept; a glow map counts as a fixed
// share, its mean being on the GPU alone) and its box in the world (the mesh's, MeshGlowShape; else a third of its bound).
static void EmissiveRead(const EmissiveShape& g, EmissiveLights::Shape& s, UINT64 now)
{
    const float was[3] = { s.in.centre[0], s.in.centre[1], s.in.centre[2] }; const bool had = s.known;
    auto it = scene.instances.find(g.geometry); if (it == scene.instances.end()) return;
    const SceneInstance& si = it->second; s.id = si.id; s.bound = g.radius;
    const float k = (si.flags >> 38 & 1) ? em.glowMap : 1.0f; for (int c = 0; c < 3; ++c) s.target[c] = si.emissive[c] * k;
    if (!s.known) memcpy(s.colour, s.target, sizeof s.colour);
    const float* xf = si.xf; const float sc = xf[15] > 0 && xf[15] < 1000 ? xf[15] : 1.0f; float m[3][3];
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) m[r][c] = scene.transposeRotation ? xf[c * 4 + r] : xf[r * 4 + c];
    rtp::EmissiveShapeIn& in = s.in; auto b = scene.blas.find(si.key);
    const float* sh = b != scene.blas.end() && b->second.shape[6] > 0 ? b->second.shape : nullptr; s.mesh = sh != nullptr;
    if (sh) {
        const float nl = sqrtf(sh[7] * sh[7] + sh[8] * sh[8] + sh[9] * sh[9]); const bool one = nl > 0.7f && !(si.flags >> 36 & 1);   // (a two-sided material shows both faces)
        for (int r = 0; r < 3; ++r) { in.centre[r] = (m[r][0] * sh[0] + m[r][1] * sh[1] + m[r][2] * sh[2]) * sc + xf[12 + r]; in.half[r] = sh[3 + r] * sc;
            for (int c = 0; c < 3; ++c) in.axis[r][c] = m[c][r];
            in.normal[r] = one ? (m[r][0] * sh[7] + m[r][1] * sh[8] + m[r][2] * sh[9]) / nl : 0.0f; }
        in.area = sh[6] * sc * sc;
    } else {
        const float h = g.radius * 0.33f;
        for (int r = 0; r < 3; ++r) { in.centre[r] = g.pos[r]; in.half[r] = h; in.normal[r] = 0; for (int c = 0; c < 3; ++c) in.axis[r][c] = r == c ? 1.0f : 0.0f; }
        in.area = 12.566f * h * h;
    }
    // (a shape that moves - an actor's lamp, a robot's eye, what the player carries - is left alone: its light would swing through the room)
    if (had) { float d2 = 0; for (int r = 0; r < 3; ++r) { const float d = in.centre[r] - was[r]; d2 += d * d; } if (d2 > 1.0f) s.movedAt = now; }
    s.known = true;
}
// now: the frame, counted from 1 (g_presentIndex + 1 in the game); a second call for the same frame does nothing.
static void EmissiveLightsBuild(const float* eyeWorld, UINT64 now)
{
    if (em.builtAt == now) return; em.builtAt = now;
    const double t0 = NowMs(); const float step = 1.0f / em.fade;
    struct Pick { EmissiveLights::Shape* s; }; static std::vector<Pick> cand; cand.clear(); size_t glowing = 0; long why[7] = {};
    {
        std::lock_guard<std::mutex> hold(lcls.lock); glowing = lcls.glow.size();
        for (const EmissiveShape& g : lcls.glow) {
            EmissiveLights::Shape& s = em.shapes[g.geometry]; if (!s.first) s.first = now; s.seen = now;
            const bool turn = ((now + ((size_t)g.geometry >> 4)) & 15) == 0;
            if (!s.known || s.level > 0 || turn) EmissiveRead(g, s, now);
            if (s.known && (turn || !s.readAt)) {   // has it a lamp? (as the light classes ask it: from the lamp to the shape's origin or its middle, less its radius)
                s.readAt = now; const float off = s.bound < lcls.shapeMax ? s.bound : lcls.shapeMax; bool lamp = false;
                for (int pass = 0; pass < 2 && !lamp; ++pass) for (const EmissiveLights::Near& n : pass ? em.gameLamp : em.gameAll) {
                    const float reach = n.reach + off; float d0 = 0, d1 = 0;
                    for (int k = 0; k < 3; ++k) { const float a = n.pos[k] - g.pos[k], b = n.pos[k] - s.in.centre[k]; d0 += a * a; d1 += b * b; }
                    if ((d0 < d1 ? d0 : d1) <= reach * reach) { lamp = true; break; } }
                if (lamp) s.matchedAt = now;
            }
        }
    }
    for (auto it = em.shapes.begin(); it != em.shapes.end();) {
        EmissiveLights::Shape& s = it->second; const bool was = s.lit; s.lit = false; s.score = 0; s.why = 0;
        const bool here = now - s.seen <= 120;   // (a shape not drawn for two seconds is still where it was; then its light goes)
        if (!here && s.level <= 0 && now - s.seen > 600) { it = em.shapes.erase(it); continue; }
        if (here && s.known) {
            for (int c = 0; c < 3; ++c) s.colour[c] += (s.target[c] - s.colour[c]) * 0.08f;   // (a flicker of the emit scale is followed slowly: a steady light)
            if (s.matchedAt && now - s.matchedAt < 900) s.why = 1;
            else if (now - s.first < em.settle) s.why = 2;   // (a cell that has just loaded has its shapes before its lights)
            else if ((s.movedAt && now - s.movedAt < 300) || (!g_playerGeoms.empty() && g_playerGeoms.count(it->first))) s.why = 6;
            else {
                if (!s.tried || s.level > 0 || ((now + ((size_t)it->first >> 4)) & 15) == 0) {   // (its lights worked out afresh: every frame while it is lit, else when its turn comes)
                    rtp::EmissiveShapeIn in = s.in; memcpy(in.emissive, s.colour, sizeof in.emissive); rtp::Light made[4]; int w = 0; float radius = 0;
                    const UINT count = rtp::EmissiveLightsFor(in, em.rules, made, &w, &radius); s.tried = true; s.can = count ? 0 : 2 + w;
                    if (count) { s.count = count; s.radius = radius; memcpy(s.made, made, sizeof made); }
                }
                if (s.can) s.why = s.can;
                else { float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = s.in.centre[k] - eyeWorld[k]; d2 += d * d; }
                       s.score = s.radius * s.radius / (d2 + 300.0f * 300.0f) * (was ? 2.0f : 1.0f); cand.push_back({ &s }); }
            }
            ++why[s.why];
        }
        ++it;
    }
    std::sort(cand.begin(), cand.end(), [](const Pick& a, const Pick& b) { return a.s->score > b.s->score; });
    UINT used = 0; for (const Pick& p : cand) { if (used + p.s->count <= em.maxLights) { p.s->lit = true; used += p.s->count; } else { p.s->why = 5; ++why[5]; --why[0]; } }
    em.lights.clear(); em.keys.clear(); static std::vector<UINT> ids; ids.clear(); long split = 0;
    for (auto& e : em.shapes) {
        EmissiveLights::Shape& s = e.second; s.level += s.lit ? step : -step; if (s.level > 1) s.level = 1; if (s.level < 0) s.level = 0;
        if (!(s.level > 0) || !s.count || em.lights.size() + s.count > em.maxLights + 32) continue;
        const float f = s.level * s.level * (3 - 2 * s.level);
        for (UINT k = 0; k < s.count; ++k) { rtp::Light l = s.made[k]; for (float& c : l.color) c *= f; l.flags |= (UINT)rtp::LC_FIXTURE << rtp::LIGHT_CLASS_SHIFT;
            em.lights.push_back(l); em.keys.push_back(static_cast<const char*>(e.first) + k); }
        if (s.count > 1) split += s.count; if (s.level >= 0.5f && (RtNextFlags() & 8)) ids.push_back(s.id);   // (only while the lamp pass brings its light to the pixel itself)
    }
    std::sort(ids.begin(), ids.end());
    if (ids != em.litIds) { AcquireSRWLockExclusive(&em.litLock); em.litIds = ids; ReleaseSRWLockExclusive(&em.litLock); }
    em.shapesSum += (long)glowing; em.freeSum += (long)cand.size(); em.madeSum += (long)em.lights.size(); em.splitSum += split; for (int k = 0; k < 7; ++k) em.why[k] += why[k];
    em.lastMs = NowMs() - t0; em.ms += em.lastMs;
    if (++em.frames % 600 == 0) {
        const EmissiveLights::Shape* best = nullptr; const void* bestGeo = nullptr;
        for (auto& e : em.shapes) if (e.second.level > 0 && e.second.count && (!best || e.second.radius * e.second.count > best->radius * best->count)) { best = &e.second; bestGeo = e.first; }
        char name[64] = "?", line[200] = "none"; float d2 = 0;
        if (best) { if (now - best->seen > 2 || !ReadName(static_cast<const char*>(bestGeo), name, sizeof name)) strcpy_s(name, "?"); for (int k = 0; k < 3; ++k) { const float d = best->in.centre[k] - eyeWorld[k]; d2 += d * d; }
            sprintf_s(line, "\"%s\" %u light%s reaching %.0f units, colour %.2f %.2f %.2f, %s, %.0f units from the camera", name, best->count, best->count > 1 ? "s" : "", best->radius, best->made[0].color[0], best->made[0].color[1], best->made[0].color[2],
                      (best->made[0].flags & rtp::LIGHT_HEMI) ? "one-sided" : "all round", sqrtf(d2)); }
        const double fr = 600;
        Log("emissive lights: %.1f shapes glowing, %.1f of them without a lamp, %.1f lights made (%.1f of split shapes), refused: %.1f have a lamp, %.1f settling, %.1f dark, %.1f too small, %.1f moving, %.1f over the %u a frame; brightest %s; CPU %.4f ms a frame (%zu shapes remembered, the game's lights known: %zu + %zu)",
            em.shapesSum / fr, em.freeSum / fr, em.madeSum / fr, em.splitSum / fr, em.why[1] / fr, em.why[2] / fr, em.why[3] / fr, em.why[4] / fr, em.why[6] / fr, em.why[5] / fr, em.maxLights, line, em.ms / fr, em.shapes.size(), em.gameAll.size(), em.gameLamp.size());
        if (em.list) for (auto& e : em.shapes) { const EmissiveLights::Shape& s = e.second; if (now - s.seen > 2) continue; if (!ReadName(static_cast<const char*>(e.first), name, sizeof name)) strcpy_s(name, "?");
            static const char* const whys[7] = { "lit", "has a lamp", "settling", "dark", "too small", "over the cap", "moving" };
            Log("emissive lights: \"%s\" %s (level %.2f) | emit %.3f %.3f %.3f | box %.0f x %.0f x %.0f, area %.0f, %s%s | at %.0f %.0f %.0f | %u light%s reach %.0f colour %.2f %.2f %.2f", name, whys[s.why < 7 ? s.why : 0], s.level, s.colour[0], s.colour[1], s.colour[2],
                2 * s.in.half[0], 2 * s.in.half[1], 2 * s.in.half[2], s.in.area, s.mesh ? "from its mesh" : "from its bound", (s.in.normal[0] != 0 || s.in.normal[1] != 0 || s.in.normal[2] != 0) ? ", one-sided" : "", s.in.centre[0], s.in.centre[1], s.in.centre[2],
                s.count, s.count == 1 ? "" : "s", s.radius, s.made[0].color[0], s.made[0].color[1], s.made[0].color[2]); }
        em.ms = 0; em.shapesSum = em.freeSum = em.madeSum = em.splitSum = 0; for (long& v : em.why) v = 0;
    }
}
// This frame's lights behind the n already in `lights` (relative to posAdjust, as those are); returns the new count.
static UINT EmissiveAppend(rtp::Light* lights, UINT n, UINT room, const float* posAdjust, std::vector<const void*>* keys)
{
    for (size_t i = 0; i < em.lights.size() && n < room; ++i) { rtp::Light l = em.lights[i]; for (int k = 0; k < 3; ++k) l.pos[k] -= posAdjust[k]; lights[n++] = l; if (keys) keys->push_back(em.keys[i]); }
    return n;
}
// The cell the player is in (PlayerCharacter +0xb8 -> TESObjectCELL, form id +0x14): the census runs once for each.
static UINT LightCensusCell()
{
    __try { const char* player = *(const char* const*)(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x5aa4388)); if (!player) return 0;
            const char* cell = *(const char* const*)(player + 0xb8); return cell ? *(const UINT*)(cell + 0x14) : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// F4RHI_GI_INDOORS (the menu's "Indoor light bounces", live): 0 one bounce, as outdoors; 1 every bounce, from the radiance
// cache (rt\rt_cache.h), inside interiors only, on top of the share of the level designers' ambient a hit has anyway (0.25);
// 2 the same, brighter: the whole ambient at a hit, and the cache's part multiplied by F4RHI_GI_INDOORS_BRIGHT (2).
// F4RHI_GI_BOUNCES / F4RHI_GI_CACHE, when set, decide for every place and this is not looked at.
static int GiIndoors()
{
    static int v = -1; static UINT64 at = 0; if (v >= 0 && g_presentIndex - at < 30) return v;
    char e[16]; at = g_presentIndex; const int now = f4opt::Env("F4RHI_GI_INDOORS", e, sizeof e) ? atoi(e) : 0; const int n = now < 0 || now > 2 ? 0 : now;
    if (n != v) Log("rt passes: indoor light bounces (F4RHI_GI_INDOORS): %s", n == 0 ? "one" : n == 1 ? "every bounce" : "every bounce, the bounced part brightened"); return v = n;
}
// F4RHI_CLASSIC_BOUNCES (live; 0 is the default): the classic view, outdoors: the light that falls into a building through its windows, doors and holes, and that of its lamps, bounces on in there as often as
// it does (the cache); 0: once, and further only by way of what last frame's picture shows, which the ceilings and walls cut away are not in; 2: what the further bounces bring times 3 (F4RHI_CLASSIC_BOUNCES_BRIGHT). Nothing is added: no source, no light.
// Only where something is overhead (classic\\covered.h): the street's shade stays as it is. The ray scene has the whole building, whatever is cut away in the picture.
static int ClassicBounces()
{
    static int v = -1; static UINT64 at = 0; if (v < 0 || g_presentIndex - at >= 30) { char e[16]; at = g_presentIndex; rn.debugGi = f4opt::Env("F4RHI_GI_DEBUG", e, sizeof e) && !strcmp(e, "1"); int n = f4opt::Env("F4RHI_CLASSIC_BOUNCES", e, sizeof e) ? atoi(e) : 0; if (n < 0 || n > 2) n = 0; if (n != v) Log("rt passes: classic view, buildings outdoors (F4RHI_CLASSIC_BOUNCES): %s", n == 0 ? "one bounce" : n == 1 ? "every bounce" : "every bounce, the further ones brighter"); v = n; }
    return covered::now.any && g_presentIndex - covered::now.at <= 2 ? v : 0;
}
static float ClassicBright() { static float v = 3; static UINT64 at = 0; if (g_presentIndex - at >= 30) { char e[16]; at = g_presentIndex; const float f = f4opt::Env("F4RHI_CLASSIC_BOUNCES_BRIGHT", e, sizeof e) ? (float)atof(e) : 3.0f; v = f >= 1 && f <= 10 ? f : 3.0f; } return v; }   // F4RHI_CLASSIC_BOUNCES=2: the further bounces times this (live, 3)
static float GiIndoorsBright() { static const float v = [] { char e[16]; const float f = GetEnvironmentVariableA("F4RHI_GI_INDOORS_BRIGHT", e, sizeof e) ? (float)atof(e) : 2.0f; return f >= 1 && f <= 10 ? f : 2.0f; }(); return v; }
// The world's local lights for the indirect light's hits (docs/port/rt_next.md 4.4; offsets from the decompiled source,
// none compared with the running game yet). ShadowSceneNode (the pointer at 0x146721b70): BSTArray<BSLight*> at +0x158
// (lights the game draws without shadows) and +0x170 (shadow-casting ones) - data +0, count +0x10; ambient lights
// (+0x188) are left out. The game changes these lists under the spin lock at +0x1d0 (owner +0, count +4); this only
// reads, so it looks at the count before and after and gives up for the frame (-1: keep last frame's list) if the lock
// was held at either moment. BSLight: fade +0x10, cull state +0x18 (0: in view), NiLight +0xb8, spot exponent +0xa0 and
// cosine of the half angle +0xa4, attenuation-only +0x179, occluded +0x17c, shape +0x180 (2 sphere, 3 hemisphere, 5 box,
// 6 cone). NiLight: world rotation +0x70 (row 0: the spot's / hemisphere's axis), position +0xa0, flags +0x108 (bit 0:
// switched off), diffuse +0x12c, radius +0x138, dimmer +0x144, falloff a0..a2 +0x170. Colour as the deferred shader's:
// pow(diffuse, 2.2) x fade x dimmer (BSDFLightShader::SetupGeometry 0x1428c0780); the fade of a light outside the view is
// stale (the game leaves it when it culls), so it counts as 1 there. Box lights are counted and left out.
enum { kRtMaxLights = 1024, kRtGridUints = 1 << 20 };
static int ReadLights(rtp::Light* out, const float* posAdjust, int mode, long* boxes)
{
    int n = 0;
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const char* node = *(const char* const*)(exe + RVA(0x6721b70)); if (!node) return 0;
        if (*(const volatile UINT*)(node + 0x1d0 + 4)) return -1;
        for (int list = mode == 1 ? 1 : 0; list < 2; ++list) {
            const char* const* data = *(const char* const* const*)(node + (list ? 0x170 : 0x158)); const UINT count = *(const UINT*)(node + (list ? 0x170 : 0x158) + 0x10);
            if (!data || count > 8192) continue;
            for (UINT i = 0; i < count && n < kRtMaxLights; ++i) {
                const char* bl = data[i]; if (!bl) continue;
                const char* ni = *(const char* const*)(bl + 0xb8); if (!ni) continue;
                if ((*(const UINT*)(ni + 0x108) & 1) || *(const unsigned char*)(bl + 0x17c) || *(const unsigned char*)(bl + 0x171)) continue;   // switched off, occluded, an ambient light
                const UINT shape = *(const UINT*)(bl + 0x180);
                if (shape == 5) { ++*boxes; continue; }
                if (shape != 2 && shape != 3 && shape != 6) continue;
                const float* d = (const float*)(ni + 0x12c); const float radius = *(const float*)(ni + 0x138), dimmer = *(const float*)(ni + 0x144);
                if (!(radius > 1 && radius < 1e5f) || !(dimmer > 0 && dimmer < 1000)) continue;
                const float fade = *(const unsigned char*)(bl + 0x18) == 0 ? *(const float*)(bl + 0x10) : 1.0f; if (!(fade > 0)) continue;
                rtp::Light l = {}; bool lit = false;
                for (int k = 0; k < 3; ++k) { const float v = d[k]; if (!(v >= 0 && v < 64)) { lit = false; break; } l.color[k] = powf(v, 2.2f) * (fade < 1 ? fade : 1.0f) * dimmer; if (l.color[k] > 1e-4f) lit = true; }   // (a negative colour is the game's "negative light": left out)
                if (!lit) continue;
                const float* p = (const float*)(ni + 0xa0); bool ok = true;
                for (int k = 0; k < 3; ++k) { l.pos[k] = p[k] - posAdjust[k]; if (!(l.pos[k] > -1e6f && l.pos[k] < 1e6f)) ok = false; }
                if (!ok) continue;
                l.radius = radius;
                const float* a = (const float*)(ni + 0x170);
                if (a[0] >= 0 && a[0] <= 1 && a[1] >= 0 && a[1] < 100 && a[2] >= 0 && a[2] < 32) memcpy(l.atten, a, 12); else { l.atten[0] = 0; l.atten[1] = 1; l.atten[2] = 1; }
                const float* ax = (const float*)(ni + 0x70); const float len = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
                if (len > 0.5f && len < 2) { l.axis[0] = ax[0] / len; l.axis[1] = ax[1] / len; l.axis[2] = ax[2] / len; } else l.axis[0] = 1;
                if (shape == 3) l.flags |= rtp::LIGHT_HEMI;
                if (shape == 6) { const float e = *(const float*)(bl + 0xa0), c = *(const float*)(bl + 0xa4);
                                  if (e >= 0 && e < 128 && c > -1 && c < 1) { l.flags |= rtp::LIGHT_SPOT; l.exponent = e < 1 ? 1.0f : e; l.cosOuter = c; } }
                if (*(const unsigned char*)(bl + 0x179)) l.flags |= rtp::LIGHT_FLAT;
                if (!list && mode == 3) l.flags |= rtp::LIGHT_NOSHADOW;
                if (bl == pip.light && PipboyTaken()) {   // F4RHI_PIPBOYSHADOW: the player's own light where the lamp pass has it, and its flashlight cone (the game's cone formula stands in for the pass's)
                    for (int k = 0; k < 3; ++k) l.pos[k] = pip.placed[k] - posAdjust[k];
                    if (pip.torch && !(l.flags & (rtp::LIGHT_SPOT | rtp::LIGHT_HEMI))) { l.flags |= rtp::LIGHT_SPOT; memcpy(l.axis, pip.axis, 12); l.cosOuter = pip.cosOuter; l.exponent = 1.5f; l.radius *= pip.reach; for (int k = 0; k < 3; ++k) l.color[k] *= pip.gain; }
                    else if (pip.p.mode == 2 && (l.flags & rtp::LIGHT_SPOT)) l.cosOuter = rtp::PipboyWiden(l.cosOuter, pip.width);
                }
                if (LightClassWanted()) {   // the fills (rt_lightclass.h): out of the hits' lights too, or dimmed there, unless F4RHI_LIGHTFILL_GI=0
                    const unsigned char cls = LightClassOf(bl, list == 1); l.flags |= (UINT)cls << rtp::LIGHT_CLASS_SHIFT;
                    if (cls == rtp::LC_FILL && lcls.fillGi) { if (lcls.fill == 3) continue; if (lcls.fill == 2 || lcls.fill == 4) for (int k = 0; k < 3; ++k) l.color[k] *= lcls.fillScale; }
                }
                out[n++] = l;
            }
        }
        if (*(const volatile UINT*)(node + 0x1d0 + 4)) return -1;
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
// The image-space "sunlight scale" the deferred shader multiplies into the sun's colour, and into nothing else
// (ImageSpaceManager, the pointer at 0x1467220e8, +0x98: BSDFLightShader::SetupGeometry 0x1428c0780).
static float ReadSunImageScale()
{
    __try { const char* mgr = *(const char* const*)(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x67220e8));
            if (!mgr) return 1; const float v = *(const float*)(mgr + 0x98); return v > 0 && v < 100 ? v : 1.0f; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
}
// Present: the frame's diffuse light target, complete (every light the game drew, and the indirect light these passes
// added), is copied for next frame's hits. Only with F4RHI_GI_LIT=1. Whether the target still holds that at Present
// (nothing later in the frame is known to reuse it) has to be seen in the game: F4RHI_GI_DEBUG shows what hits get.
static void RtNextEndOfFrame(void* rendererData, void* renderTargetManager)
{
    if (!(RtNextFlags() & 2) || !rn.useLit || rn.litFailed || rn.failed || !rendererData || !renderTargetManager || !dv.width) return;
    if (rn.okAt != g_presentIndex) return;   // the passes did not run in the frame that just ended
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    const UINT a = (reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds))[33];
    ID3D11Texture2D* src = a < 101 ? rd->renderTargets[a].texture : nullptr; if (!src) return;
    D3D11_TEXTURE2D_DESC sd = {}, have = {}; src->GetDesc(&sd); if (rn.lit11) rn.lit11->GetDesc(&have);
    if (sd.Width != dv.width || sd.Height != dv.height || sd.SampleDesc.Count != 1 || sd.MipLevels != 1 || sd.ArraySize != 1) return;
    if (!rn.lit11 || have.Format != sd.Format || have.Width != sd.Width || have.Height != sd.Height) {
        WaitForD3D12(dv.lastSubmitted); rn.lit11.Reset(); rn.lit12.Reset();
        D3D11_TEXTURE2D_DESC s = sd; s.Usage = D3D11_USAGE_DEFAULT; s.CPUAccessFlags = 0; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        const HRESULT hr = ShareAs(s, rn.lit11, rn.lit12);
        Log("rt passes: copy of the diffuse light target %ux%u format %d -> 0x%08lx", sd.Width, sd.Height, (int)sd.Format, hr);
        if (FAILED(hr)) { rn.lit11.Reset(); rn.lit12.Reset(); rn.litFailed = true; return; }
    }
    g.context11->CopyResource(rn.lit11.Get(), src); rn.litAt = g_presentIndex;
}

// Runs the passes for this frame if they have not run yet. Returns bit 0: the soft shadow mask is in rn.mask11,
// bit 1: the indirect light is in rn.gi11.
// hitch-s1d: with N11_DRED=1 (the layer's command history) a name goes into the list as a marker, so that the history
// printed on a lost device says which list it is and which pass each dispatch was (a pass's name follows its dispatch).
static void Crumb(ID3D12GraphicsCommandList* l, const char* name)
{
    static const bool on = EnvIs("N11_DRED", "1"); if (!on || !l || !name) return;
    wchar_t w[64]; int n = 0; for (; name[n] && n < 63; ++n) w[n] = (wchar_t)(unsigned char)name[n]; w[n] = 0;
    l->SetMarker(0, w, (UINT)((n + 1) * sizeof(wchar_t)));   // (0: a wide string, as PIX writes them)
}
static int RtNextRun(const game::RendererData* rd, const UINT* rtIds, const UINT* dsIds)
{
    int want = RtNextFlags() & (3 | 16); const bool lamps = (RtNextFlags() & 8) != 0;   // 16: reflections (rt_reflect_game.inl). lamps: the geometry texture alone is wanted too (the local lights' pass)
    if ((!want && !lamps) || rn.failed || !Bridged() || dv.failed) return 0;
    if (rn.ranAt == g_presentIndex + 1) return rn.result;
    rn.ranAt = g_presentIndex + 1; rn.result = 0;
    const double t0 = NowMs();
    const UINT ds = dsIds[game::DS_MAIN], a = rtIds[33], nId = rtIds[game::RT_NORMALS], mId = rtIds[game::RT_MOTION];
    if (!(ds < 13 && a < 101 && nId < 101 && mId < 101)) return 0;
    ID3D11Texture2D* depth = rd->depthStencilTargets[ds].texture; ID3D11Texture2D* light = rd->renderTargets[a].texture;
    ID3D11Texture2D* extraSrc[2] = { rd->renderTargets[nId].texture, rd->renderTargets[mId].texture };
    if (!depth || !light || !extraSrc[0] || !extraSrc[1]) return 0;
    CameraRead cam = {}; CameraPick pick = {}; CameraMore more = {}; LightRead2 lr = {};
    RayViewArgs ray = {}; ray.fromGame = true; ray.depthMin = GameDepthMin(); ray.shadows = 2; ray.bias = 2.0f;
    if (!ReadCameraCache(&cam, &pick)) return 0;
    const int reading = ClipToWorld(cam.viewProj, cam.viewDir, ray.clipToWorld, nullptr);
    if (!reading || !ReadCameraMore(pick.picked, &more)) return 0;
    const bool haveSun = ReadSun(ray.toSun), haveLight = ReadSunAndAmbient(&lr);
    if (!haveSun) want &= ~1;
    // A sun that gives no light at all (most interiors): the mask would be multiplied into light that is black. Nothing is traced for it (RtNextSunMask then says "done").
    { const bool dark = haveSun && haveLight && !(lr.sun[0] > 0 || lr.sun[1] > 0 || lr.sun[2] > 0) && !EnvIs("F4RHI_RTSUNSKIP", "0"); static UINT64 n = 0;
      if (dark != rn.sunDark || n++ % 1200 == 100) Log("rt passes: sun colour %.5f %.5f %.5f, interior %d: %s", lr.sun[0], lr.sun[1], lr.sun[2], (int)lr.interior, dark ? "no sun shadows traced" : "sun shadows traced");
      rn.sunDark = dark; if (dark) want &= ~1; }
    if (!haveLight) want &= ~(2 | 16);
    if (!want && !lamps) return 0;
    memcpy(ray.posAdjust, cam.posAdjust, sizeof ray.posAdjust); memcpy(g_cameraPos, cam.posAdjust, sizeof g_cameraPos);
    if (!DepthViewPrepare(depth, light, true) || !RayViewReady()) return 0;
    HRESULT hr = S_OK;
    // NVIDIA's NRD (F4RHI_RTDENOISE=nrd), its textures as large as the RENDERED rectangle (224 MiB at 2560x1440, 489 at
    // 3840x2160; the passes' own are as large as the targets). Called when the targets or the rectangle change, with
    // nothing of the old textures in flight. Whatever fails leaves the passes' own denoiser.
    //   F4RHI_NRDJITTER   what NRD is told of the projection's jitter: -1 (default: minus the passes' jitter, which is where
    //                     NRD's convention puts the sample), 0 nothing, 1 the other sign (docs/port/integration_w3.md)
    //   F4RHI_NRDNORMAL   which of NRD's normal guides carry the G-buffer's bump-mapped normal: bit 0 SIGMA's (shadows), bit 1 ReLAX's
    //                     (indirect light); the others the surface's own, from depth. Default 2; 0, 1, 3 for comparison
    auto startNrd = [&]() {
        rn.passes.nrd = nullptr; rn.passes.settings.nrdShadow = rn.passes.settings.nrdGi = false; rn.nrdLost = false; rn.nrdW = rn.nrdH = 0;
        if (!EnvIs("F4RHI_RTDENOISE", "nrd")) return;
        const rtnrd::Signal sig[2] = { { rtnrd::SIGMA_SHADOW_TRANSLUCENCY, 1 }, { rtnrd::RELAX_DIFFUSE, 2 } };   // the sun at full resolution, the indirect light at half
        UINT w = RenderW(), h = RenderH(); if (!w || w > dv.width) w = dv.width; if (!h || h > dv.height) h = dv.height;
        if (!rtnrd::Denoiser::Available()) { Log("rt passes: F4RHI_RTDENOISE=nrd, but this build has no NRD (rhi\\build.ps1 -Nrd); the passes' own denoiser runs"); return; }
        if (!rn.nrd.Init(rt.device.Get(), w, h, sig, 2)) { Log("rt passes: NRD failed to start (%s); the passes' own denoiser runs", rn.nrd.Error()); return; }
        rn.passes.nrd = &rn.nrd; rn.passes.nrdShadowSignal = 0; rn.passes.nrdGiSignal = 1; rn.passes.settings.nrdShadow = rn.passes.settings.nrdGi = true; rn.nrdW = w; rn.nrdH = h;
        char e[16]; if (GetEnvironmentVariableA("F4RHI_NRDJITTER", e, sizeof e)) { const float j = (float)atof(e); rn.passes.settings.nrdJitter = j > 0 ? 1.0f : j < 0 ? -1.0f : 0.0f; }
        if (GetEnvironmentVariableA("F4RHI_NRDNORMAL", e, sizeof e)) rn.passes.settings.nrdShadingNormal = (UINT)atoi(e) & 3;
        Log("rt passes: NRD %s denoises the sun's shadows (SIGMA) and the indirect light (ReLAX) at %ux%u of %ux%u; %.0f MiB of textures beside the passes' %.0f; jitter told %+.0f, bump-mapped normal in guides %u", rtnrd::Denoiser::Version(), w, h, dv.width, dv.height,
            rn.nrd.TextureBytes() / 1048576.0, rn.passes.TextureBytes() / 1048576.0, rn.passes.settings.nrdJitter, rn.passes.settings.nrdShadingNormal);
    };
    if (rn.width != dv.width || rn.height != dv.height) {
        WaitForD3D12(dv.lastSubmitted);
        rn.width = rn.height = 0; g_lodAlpha.bind = true; rn.mask11.Reset(); rn.mask12.Reset(); rn.gi11.Reset(); rn.gi12.Reset(); rn.maskSrv.Reset(); rn.giSrv.Reset();
        rn.useRestir = false;
        if (RtNextRestir()) {   // (a failure leaves the indirect light to rn.passes)
            if (!rn.restir.Init(rt.device.Get(), dv.width, dv.height, 16)) Log("rt passes: ReSTIR GI: Init failed (%s); the plain indirect pass is used", rn.restir.Error());
            else {
                rn.useRestir = true;
                rn.restir.denoiser = [](ID3D12GraphicsCommandList4* l, const rtp::RestirDenoise& io) { return rn.passes.NrdRadiance(l, io.noisy, io.dest, io.reset); };   // NRD's ReLAX while F4RHI_RTDENOISE=nrd is running (false: the own denoiser of rtp::RestirGi takes the frame)
                rn.restir.mark = [](ID3D12GraphicsCommandList4* l, const char* name) { Crumb(l, name); g_gpuTime.Mark(l, strstr(name, "upsample") ? "gi upsample" : strstr(name, "temporal") || strstr(name, "atrous") ? "gi denoise" : "gi trace"); };   // (prep, sample, spatial: the trace)
                rn.restir.SetMaterialTexture(0, scene.atlas12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM); if (scene.table12) rn.restir.SetMaterialTexture(1, scene.table12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM);
                rtp::RestirSettings& s = rn.restir.settings; char e[32];   // the peel-back switches (docs/port/rt_restir_gi.md section 6)
                s.temporal = !EnvIs("F4RHI_GI_RESTIR_TEMPORAL", "0"); s.spatial = !EnvIs("F4RHI_GI_RESTIR_SPATIAL", "0"); s.visibility = !EnvIs("F4RHI_GI_RESTIR_VISIBILITY", "0"); s.denoise = !EnvIs("F4RHI_RTDENOISE", "0");
                if (GetEnvironmentVariableA("F4RHI_GI_RESTIR_VALIDATE", e, sizeof e)) { const int v = atoi(e); s.validate = v > 0; if (v > 1 && v <= 64) s.validateEvery = (UINT)v; }
                if (GetEnvironmentVariableA("F4RHI_GI_RESTIR_RATE", e, sizeof e)) { const int v = atoi(e); s.rate = v >= 4 ? 4 : v >= 2 ? 2 : 1; }
                if (GetEnvironmentVariableA("F4RHI_GI_RESTIR_NEIGHBOURS", e, sizeof e)) { const int v = atoi(e); if (v >= 0 && v <= 8) s.spatialCount = (UINT)v; }
                if (GetEnvironmentVariableA("F4RHI_GI_RESTIR_HISTORY", e, sizeof e)) { const int v = atoi(e); if (v >= 1 && v <= 250) s.maxHistory = (UINT)v; }
                if (GetEnvironmentVariableA("F4RHI_GI_RESTIR_DENOISE_HISTORY", e, sizeof e)) { const int v = atoi(e); if (v >= 1 && v <= 250) s.history = (UINT)v; }
                if (GetEnvironmentVariableA("F4RHI_GI_RESTIR_DEBUG", e, sizeof e)) { const int v = atoi(e); if (v >= 0 && v <= 4) s.debug = (UINT)v; }
                Log("rt passes: ReSTIR GI ready: trace grid 1/2, %.0f MB of textures; temporal %d, spatial %d (%u neighbours), validation %d (every %u), visibility ray %d, a ray every %u frame(s), history %u, denoiser history %u, debug view %u",
                    rn.restir.TextureBytes() / 1048576.0, (int)s.temporal, (int)s.spatial, s.spatialCount, (int)s.validate, s.validateEvery, (int)s.visibility, s.rate, s.maxHistory, s.history, s.debug);
            }
        }
        rn.passes.settings.giTextures = !rn.useRestir;   // (the plain indirect pass's own textures: not made when ReSTIR has the indirect light)
        if (RtNextFlags() & (3 | 8)) {   // (reflections alone have their own textures: these passes' are not made)
        if (!rn.passes.Init(rt.device.Get(), dv.width, dv.height, 16)) { Log("rt passes: Init failed (%s); off", rn.passes.Error()); rn.failed = true; return 0; }
        rn.passes.SetMaterialTexture(0, scene.atlas12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM);   // the cut-out atlas; RtInstance.uvRect picks the tile
        if (scene.table12) rn.passes.SetMaterialTexture(1, scene.table12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM);   // the colour table; uvRect is one texel
        startNrd();
        }
        if ((RtNextFlags() & 2) && !rn.cacheSaid) {   // once: the table does not depend on the picture's size (a failure leaves the indirect light as it was)
            rn.cacheSaid = true; char e[32]; int bounces = 1, mode = 0;
            if (GetEnvironmentVariableA("F4RHI_GI_BOUNCES", e, sizeof e)) bounces = (e[0] == 'a' || e[0] == 'A') ? 1000 : atoi(e);
            if (GetEnvironmentVariableA("F4RHI_GI_CACHE", e, sizeof e)) mode = atoi(e);
            if (mode < 0 || mode > 2) mode = 0; if (mode && bounces < 2) bounces = 1000; if (bounces >= 2 && !mode) mode = 2;
            rn.indoorCache = !mode; if (!mode) { mode = 2; bounces = 1000; }   // not asked for everywhere: made for F4RHI_GI_INDOORS, which may be switched on at any time (GiIndoors)
            if (mode) {
                rtp::CacheSettings& s = rn.cache.settings; UINT log2Cells = 19; s.mode = (UINT)mode; s.everyBounce = bounces > 2;
                if (GetEnvironmentVariableA("F4RHI_GI_CACHE_SCALE", e, sizeof e)) { const float v = (float)atof(e); if (v >= 0 && v <= 100) s.scale = v; } rn.cacheLook = s.scale;
                if (GetEnvironmentVariableA("F4RHI_GI_CACHE_AMB", e, sizeof e)) { const float v = (float)atof(e); if (v >= 0 && v <= 100) rn.cacheAmb = v; }
                if (GetEnvironmentVariableA("F4RHI_GI_CACHE_HISTORY", e, sizeof e)) { const int v = atoi(e); if (v >= 1 && v <= 1024) s.history = (UINT)v; }
                if (GetEnvironmentVariableA("F4RHI_GI_CACHE_CELL", e, sizeof e)) { const float v = (float)atof(e); if (v >= 1 && v <= 1024) s.cell = v; }
                if (GetEnvironmentVariableA("F4RHI_GI_CACHE_BUDGET", e, sizeof e)) { const int v = atoi(e); if (v >= 1024 && v <= (1 << 22)) s.budget = (UINT)v; }
                if (GetEnvironmentVariableA("F4RHI_GI_CACHE_CELLS", e, sizeof e)) { const int v = atoi(e); if (v >= 14 && v <= 23) log2Cells = (UINT)v; }
                if (GetEnvironmentVariableA("F4RHI_GI_CACHE_JITTER", e, sizeof e)) { const float v = (float)atof(e); if (v >= 0 && v <= 1) s.jitter = v; }
                if (GetEnvironmentVariableA("F4RHI_GI_CACHE_VIS", e, sizeof e)) { s.visibility = e[0] != '0'; s.checkEveryHit = e[0] == '2'; }
                s.debug = EnvIs("F4RHI_GI_CACHE_DEBUG", "1") ? 1u : 0u;
                if (!rn.cache.Init(rt.device.Get(), rn.passes.RootSignature(), log2Cells)) Log("rt passes: radiance cache: Init failed (%s); one bounce as before", rn.cache.Error());
                else { rn.useCache = true;
                    Log("rt passes: radiance cache ready: %s, at %s; table %.0f MB (%u cells of %.0f units), history %u, %u rays a frame, look scale %.2f, ambient scale %.2f, anchor test %d%s, debug %u",
                        s.everyBounce ? "every bounce" : "one bounce held (two in all)", s.mode == 2 ? "every hit" : "hits the screen has no answer for", rn.cache.Bytes() / 1048576.0, rn.cache.Cells(), s.cell, s.history, s.budget, s.scale, rn.cacheAmb,
                        (int)s.visibility, s.checkEveryHit ? " (a ray at every hit)" : "", s.debug); }
            }
        }
        if ((RtNextFlags() & (2 | 16)) && !rn.lightBuf) {   // (a failure leaves the hits without local lights)
            if (FAILED(Buffer12((UINT64)kRtMaxLights * sizeof(rtp::Light), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, rn.lightBuf)) || FAILED(rn.lightBuf->Map(0, nullptr, reinterpret_cast<void**>(&rn.lightAt))) ||
                FAILED(Buffer12((UINT64)kRtGridUints * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, rn.gridBuf)) || FAILED(rn.gridBuf->Map(0, nullptr, reinterpret_cast<void**>(&rn.gridAt)))) {
                Log("rt passes: no light buffers; hits get no local lights"); rn.lightBuf.Reset(); rn.gridBuf.Reset(); rn.lightAt = nullptr; rn.gridAt = nullptr; }
        }
        D3D11_TEXTURE2D_DESC s = {}; s.Width = dv.width; s.Height = dv.height; s.MipLevels = 1; s.ArraySize = 1; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_DEFAULT;
        s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE; s.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(hr = ShareAs(s, rn.mask11, rn.mask12)) || FAILED(hr = ShareAs(s, rn.gi11, rn.gi12)) ||
            FAILED(hr = g.device11->CreateShaderResourceView(rn.mask11.Get(), nullptr, &rn.maskSrv)) || FAILED(hr = g.device11->CreateShaderResourceView(rn.gi11.Get(), nullptr, &rn.giSrv))) {
            Log("rt passes: shared result textures -> 0x%08lx; off", hr); rn.failed = true; return 0;
        }
        if (!rn.psMask) {
            // the mask keeps its colour (sunlight through glass); both light targets get it, as with the one-ray mask
            static const char kMask[] = "Texture2D<float4> m : register(t0);\nstruct O { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
                "O ps(float4 pos : SV_Position) { float3 v = saturate(m.Load(int3(pos.xy, 0)).rgb); O o; o.a = o.b = float4(v, 1); return o; }\n";
            // the ambient's place (rt_next.md 4.6): diffuse = traced light / 3 instead of the game's ambient; specular = the game's
            // ambient specular, dimmed where the traced light is darker than the game's ambient. Where the trace has no
            // answer (its alpha is 0: sky) the game's ambient goes through as it is. `blend` mixes the two.
            static const char kAdd[] =
                "Texture2D<float4> a : register(t0); Texture2D<float4> b : register(t1); Texture2D<float4> g : register(t2);\n"
                // >>> F4RHI_DLSS_RR hunk 5 of 8 (this shader and the constant `raw`, set where the shader is drawn): with raw one-sample
                // light the specular's dimming factor must stay (nearly) linear in it, or the noise turns into a darker mean:
                // min(1, x) of a noisy x averages well below min(1, mean x). The cap is 4 instead of 1 then.
                "cbuffer c : register(b0) { uint bit; uint debug; float blend; uint raw; }\n"
                "struct O { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
                "O ps(float4 pos : SV_Position) { int3 p = int3(pos.xy, 0); float4 A = a.Load(p), B = b.Load(p), G = g.Load(p);\n"
                "  const float3 w = float3(0.2126, 0.7152, 0.0722); float k = G.a > 0.5 ? blend : 0; G.rgb = max(G.rgb, 0);\n"
                "  float la = dot(A.rgb, w) * 3, lg = dot(G.rgb, w);\n"
                "  O r; r.a = float4(lerp(A.rgb, G.rgb / 3, k), A.a); r.b = float4(B.rgb * lerp(1, min(raw ? 4.0 : 1.0, lg / max(la, 1e-5)), k), B.a);\n"
                // <<< F4RHI_DLSS_RR
                "  if (debug) { r.a = float4(G.rgb / 3, 0); r.b = 0; } return r; }\n";
            ComPtr<ID3DBlob> p1, p2, err;
            if (FAILED(hr = D3DCompile(kMask, sizeof kMask - 1, "rtmask", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &p1, &err)) || FAILED(hr = D3DCompile(kAdd, sizeof kAdd - 1, "rtgiadd", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &p2, &err)) ||
                FAILED(hr = g.device11->CreatePixelShader(p1->GetBufferPointer(), p1->GetBufferSize(), nullptr, &rn.psMask)) || FAILED(hr = g.device11->CreatePixelShader(p2->GetBufferPointer(), p2->GetBufferSize(), nullptr, &rn.psAddGi))) {
                Log("rt passes: Direct3D 11 shaders -> 0x%08lx %s; off", hr, err ? (const char*)err->GetBufferPointer() : ""); rn.failed = true; return 0;
            }
            char e[32];
            if (GetEnvironmentVariableA("F4RHI_SUNRADIUS", e, sizeof e)) rn.sunRadius = (float)atof(e); if (!(rn.sunRadius >= 0 && rn.sunRadius < 10)) rn.sunRadius = 0.27f;
            if (EnvIs("F4RHI_RTDENOISE", "0")) rn.passes.settings.denoise = false;
            if (GetEnvironmentVariableA("F4RHI_RTSPP", e, sizeof e)) rn.shadowSpp = (UINT)atoi(e); if (rn.shadowSpp < 1 || rn.shadowSpp > 16) rn.shadowSpp = 1;
            if (GetEnvironmentVariableA("F4RHI_GI_SPP", e, sizeof e)) rn.giSpp = (UINT)atoi(e); if (rn.giSpp < 1 || rn.giSpp > 16) rn.giSpp = 1;
            if (GetEnvironmentVariableA("F4RHI_GI_BLEND", e, sizeof e)) rn.blend = (float)atof(e); if (!(rn.blend >= 0 && rn.blend <= 1)) rn.blend = 1;
            if (GetEnvironmentVariableA("F4RHI_GI_SUNSCALE", e, sizeof e)) rn.sunScale = (float)atof(e); if (!(rn.sunScale >= 0 && rn.sunScale < 100)) rn.sunScale = 1;
            if (GetEnvironmentVariableA("F4RHI_GI_AMBSCALE", e, sizeof e)) rn.ambScale = (float)atof(e); if (!(rn.ambScale >= 0 && rn.ambScale < 100)) rn.ambScale = 1;
            if (GetEnvironmentVariableA("F4RHI_GI_FLOOR", e, sizeof e)) rn.floorIn = (float)atof(e);
            if (GetEnvironmentVariableA("F4RHI_GI_SUN", e, sizeof e)) rn.forceSun = e[0] == '0' ? 0 : 1;
            rn.debugGi = EnvIs("F4RHI_GI_DEBUG", "1");
            if (GetEnvironmentVariableA("F4RHI_GI_LIGHTS", e, sizeof e)) rn.lightMode = atoi(e); if (rn.lightMode < 0 || rn.lightMode > 3) rn.lightMode = 2;
            rn.useLit = EnvIs("F4RHI_GI_LIT", "1"); rn.backBlack = EnvIs("F4RHI_GI_BACKFACE", "1"); rn.backSun = !EnvIs("F4RHI_BACKSUN", "0"); rn.backSheets = EnvIs("F4RHI_BACKSUN", "2");
            if (GetEnvironmentVariableA("F4RHI_RTBIASMAX", e, sizeof e)) rn.biasMax = (float)atof(e); else if (LodCastersMode()) rn.biasMax = 64; /* F4RHI_LODCASTERS: a ray from a pixel 30,000 units and more away starts up to 128 units off its surface (the depth buffer is that coarse there); nearer than 7,500 units nothing changes */ if (!(rn.biasMax >= 1 && rn.biasMax <= 1000)) rn.biasMax = 16;
            rn.passes.settings.denoise = !EnvIs("F4RHI_RTDENOISE", "0");
            if (RtTransmit()) {   // light through thin things: the leaf a pixel lies on must not shadow its own back, so surfaces facing away are traced whatever F4RHI_BACKSUN says
                if (GetEnvironmentVariableA("F4RHI_RTTRANSMIT_LAYERS", e, sizeof e)) rn.thinLayers = (float)atoi(e); if (!(rn.thinLayers >= 1 && rn.thinLayers <= 16)) rn.thinLayers = 3;
                if (GetEnvironmentVariableA("F4RHI_RTTRANSMIT_TINT", e, sizeof e)) rn.thinTint = (float)atof(e); if (!(rn.thinTint >= 0 && rn.thinTint <= 1)) rn.thinTint = 1;
                rn.thinDebug = EnvIs("F4RHI_RTTRANSMIT_DEBUG", "1"); rn.backSun = true;
                Log("rt passes: light through thin things: mode %d (1 foliage, 2 and two-sided sheets with back-light power), %.2f of the light a layer, at most %.0f layers, tint %.2f%s", RtTransmit(), RtTransmitStrength(), rn.thinLayers, rn.thinTint, rn.thinDebug ? ", shown magenta" : "");
            }
            rn.geoNormal = !EnvIs("F4RHI_RTGEONORMAL", "0"); rn.rescue = !EnvIs("F4RHI_RTRESCUE", "0"); rn.jitterExact = EnvIs("F4RHI_RTJITTEREXACT", "1"); rn.passes.settings.atrousSkipFlat = !EnvIs("F4RHI_RTSKIPFLAT", "0");
            // GPU time: prep, nrd guides, shadow trace, shadow denoise (temporal + atrous) or shadow denoise (nrd) (SIGMA and the two passes around it), gi trace, gi denoise or gi denoise (nrd), gi upsample: the same names whichever denoiser runs (docs/port/integration_w3.md)
            rn.passes.mark = [](ID3D12GraphicsCommandList4* l, const char* name) { Crumb(l, name); /* hitch-s1d */ g_gpuTime.Mark(l, !strcmp(name, "shadow trace") || !strcmp(name, "gi trace") || !strcmp(name, "prep") || !strcmp(name, "gi upsample") || !strcmp(name, "gi feedback") ? name : !strncmp(name, "nrd guides", 10) ? "nrd guides" : !strncmp(name, "shadow nrd", 10) ? "shadow denoise (nrd)" : !strncmp(name, "gi nrd", 6) ? "gi denoise (nrd)" : !strncmp(name, "gi cache", 8) ? "gi cache" : !strncmp(name, "shadow", 6) ? "shadow denoise" : !strncmp(name, "gi", 2) ? "gi denoise" : !strncmp(name, "lights", 6) && (strstr(name, "temporal") || strstr(name, "atrous") || strstr(name, "down")) ? "lights denoise" : name); };   // (the others of the lamps: "lights trace", "lights accumulate", "lights resolve")
        }
        rn.passes.ResetHistory(); rn.restir.ResetHistory(); rn.havePrev = false; rn.width = dv.width; rn.height = dv.height;
        Log("rt passes: ready at %ux%u (soft sun shadows %d, indirect light %d, glass %d; sun radius %.2f degrees, denoiser %d, %u + %u rays, attribute pool %s)", dv.width, dv.height,
            RtNextFlags() & 1, (RtNextFlags() >> 1) & 1, (RtNextFlags() >> 2) & 1, rn.sunRadius, (int)rn.passes.settings.denoise, rn.shadowSpp, rn.giSpp, scene.attrPool ? "made" : "missing");
    }
    // Direct3D 11: normals, motion vectors, the atlas' new tiles, depth; signal
    for (int i = 0; i < 2; ++i) {
        static const DXGI_FORMAT fallback[2] = { DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_R16G16_FLOAT };
        if (!dv.extraSet[i] || dv.extraKnown[i] != extraSrc[i]) { dv.extraUsable[i] = ExtraCopy(i, extraSrc[i], fallback[i]); dv.extraKnown[i] = extraSrc[i]; dv.extraSet[i] = true; }
        if (!dv.extraUsable[i]) { static int said = 0; if (said++ < 3) Log("rt passes: no shared copy of the %s target; not run", i ? "motion vector" : "normal"); return 0; }
        g.context11->CopyResource(dv.extra11[i].Get(), extraSrc[i]);
    }
    if ((want & 16) && !ReflectInputs11(rd, rtIds)) want &= ~16;
    RayRegenInputs11(rd, rtIds, want);
    AtlasService(); TableService();
    if (LodAlphaService()) g_lodAlpha.bind = true;   // F4RHI_LODCASTERS_TREES
    if (dv.src != depth || !dv.srcSrv) {
        D3D11_SHADER_RESOURCE_VIEW_DESC v = {}; v.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels = 1;
        dv.srcSrv.Reset(); dv.src = depth;
        if (FAILED(g.device11->CreateShaderResourceView(depth, &v, &dv.srcSrv))) return 0;
    }
    {
        ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)dv.width, (float)dv.height, 0, 1 };
        ID3D11RenderTargetView* rt11 = dv.depthRtv11.Get(); ID3D11ShaderResourceView* sr = dv.srcSrv.Get();
        c->OMSetRenderTargets(1, &rt11, nullptr); c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(dv.ps11.Get(), nullptr, 0); c->PSSetShaderResources(0, 1, &sr); c->Draw(3, 0);
        ComPtr<ID3D11CommandList> cl; if (FAILED(c->FinishCommandList(FALSE, &cl))) return 0;
        g.context11->ExecuteCommandList(cl.Get(), TRUE);
    }
    const UINT64 copied = ++g.fenceValue; Signal11(copied); g.context11->Flush();
    subq::Wait(g.queue.Get(), g.fence12.Get(), copied);
    subq::BeforeReset(g.list.Get()); g.list->Reset(List12Allocator(), nullptr);   // (no wait for our previous list: RayViewBuild waits for last frame's when it builds)
    Crumb(g.list.Get(), "LIST rt passes (scene build first)");   // hitch-s1d
    RayViewBuild(ray);
    Crumb(g.list.Get(), "scene build recorded");   // hitch-s1d
    int got = 0; const double tRecord = NowMs();
    if (scene.tlasAddress && scene.instBuffer) {
        // constants
        rtp::Frame f; rtp::Constants& c = f.c;
        rn.passes.settings.giChecker = EnvIs("F4RHI_GI_CHECKER", "1");   // half the rays of the bounced light (own filter only); live
        rn.passes.settings.scatter = !EnvIs("F4RHI_RTSCATTER", "0");   // the light's filters in grass and other tangles (rt_denoise.hlsl); live, so that one launch can show both
        { char e[16]; const int k = GetEnvironmentVariableA("F4RHI_GI_YOUNG", e, sizeof e) ? atoi(e) : 12; rn.passes.settings.giYoung = k >= 0 && k < 256 ? k : 12; }   // for so many frames after a surface comes into view the bounced light is smoothed without regard to its brightness (0: as until 1.4.5-beta1)
        { char e[16]; const float k = GetEnvironmentVariableA("F4RHI_GI_SPOTS", e, sizeof e) ? (float)atof(e) : 1.0f; rn.passes.settings.giSpots = k >= 0 && k < 1000 ? k : 1.0f; }   // rare bright samples of the bounced light are shared out over their neighbours (0: off); live too
        memcpy(c.clipToWorld, ray.clipToWorld, 64);
        // view space of the normal target -> scene space: the transpose of the rotation in the game's view matrix, read the
        // way its view-projection matrix was (reading 1: as stored, for column vectors; 2: transposed)
        for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) c.viewToWorld[r * 4 + k] = reading == 1 ? more.viewMat[k * 4 + r] : more.viewMat[r * 4 + k];
        c.viewToWorld[15] = 1;
        const float* m = ray.clipToWorld; const float w = fabsf(m[14]) > 1e-20f ? m[14] : 1.0f; const float eye[3] = { m[2] / w, m[6] / w, m[10] / w };   // the centre of projection (rt_next.md section 7; checked in rt_test)
        memcpy(c.cameraPos, eye, sizeof eye);
        double nowClip[16]; for (int r = 0; r < 4; ++r) for (int k = 0; k < 4; ++k) nowClip[r * 4 + k] = reading == 1 ? more.unjittered[r * 4 + k] : more.unjittered[k * 4 + r];
        const bool continued = rn.havePrev && rn.okAt == g_presentIndex;   // the last frame ran too
        float delta[3] = {}; if (continued) for (int i = 0; i < 3; ++i) delta[i] = cam.posAdjust[i] - rn.prevPosAdjust[i];   // a point of this frame's scene space + delta = the same point in last frame's
        const bool jumped = delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2] > 4000.0f * 4000.0f;
        // The projection's jitter in pixels of the rendered rectangle, from the two matrices themselves (so no sign or
        // unit is assumed): the point drawn at the middle of the picture, put through the matrix without jitter, lands
        // where it would have been drawn without. clipToWorld has the jitter in (it rebuilds positions from the depth
        // buffer, which was drawn with it); the motion vectors and worldToPrevClip do not.
        float jitter[2] = { 0, 0 };
        { double p[4], q[4]; for (int r = 0; r < 4; ++r) p[r] = m[r * 4 + 2] * 0.5 + m[r * 4 + 3];
          if (fabs(p[3]) > 1e-20) { for (int r = 0; r < 3; ++r) p[r] /= p[3]; p[3] = 1; for (int r = 0; r < 4; ++r) q[r] = nowClip[r * 4] * p[0] + nowClip[r * 4 + 1] * p[1] + nowClip[r * 4 + 2] * p[2] + nowClip[r * 4 + 3];
              if (fabs(q[3]) > 1e-20) { jitter[0] = (float)(-q[0] / q[3] * 0.5 * RenderW()); jitter[1] = (float)(q[1] / q[3] * 0.5 * RenderH()); } }
          if (!(fabsf(jitter[0]) <= 2 && fabsf(jitter[1]) <= 2)) { static int said = 0; if (said++ < 3) Log("rt passes: the two view-projection matrices differ by %.2f %.2f pixels, more than a jitter: taken as none", jitter[0], jitter[1]); jitter[0] = jitter[1] = 0; }
          const float most = fabsf(jitter[0]) > fabsf(jitter[1]) ? fabsf(jitter[0]) : fabsf(jitter[1]); if (most > rn.jitterMost) rn.jitterMost = most; }
        if (rn.renderW != RenderW() || rn.renderH != RenderH()) {   // the game's render scale changed (the passes start their history afresh on their own: rt_passes.cpp, Bind)
            if (rn.renderW) Log("rt passes: rendered rectangle %ux%u -> %ux%u of %ux%u; history starts afresh", rn.renderW, rn.renderH, RenderW(), RenderH(), dv.width, dv.height);
            rn.renderW = RenderW(); rn.renderH = RenderH(); rn.passes.ResetHistory();
            if (rn.nrdW && (rn.nrdW != RenderW() || rn.nrdH != RenderH())) { WaitForD3D12(dv.lastSubmitted); startNrd(); } }   // NRD's textures follow the rectangle (the list being recorded has not used them yet; everything submitted has finished)
        if (jumped && rn.useCache) rn.cache.Reset();   // (a frame missed is not a reason: the cache is in world space and its cells age by themselves)
        if (!continued || jumped) { rn.passes.ResetHistory(); rn.restir.ResetHistory(); memcpy(rn.prevClip, nowClip, sizeof nowClip); memcpy(rn.prevEye, eye, sizeof eye); delta[0] = delta[1] = delta[2] = 0; memcpy(rn.prevJitter, jitter, sizeof jitter); }
        for (int r = 0; r < 4; ++r) {
            const double* p = rn.prevClip + r * 4;
            c.worldToPrevClip[r * 4 + 0] = (float)p[0]; c.worldToPrevClip[r * 4 + 1] = (float)p[1]; c.worldToPrevClip[r * 4 + 2] = (float)p[2];
            c.worldToPrevClip[r * 4 + 3] = (float)(p[3] + p[0] * delta[0] + p[1] * delta[1] + p[2] * delta[2]);
        }
        for (int i = 0; i < 3; ++i) c.prevCameraPos[i] = rn.prevEye[i] - delta[i];
        c.depthMin = ray.depthMin; c.frame = rn.frame++;
        memcpy(c.toSun, ray.toSun, sizeof c.toSun); c.sunTanRadius = tanf(rn.sunRadius * 3.14159265f / 180.0f);
        memcpy(g_rtToSun, ray.toSun, 12); g_rtToSun[3] = haveSun ? 1.f : 0.f; if (ray.toSun[2] < g_rtSunZ[0]) g_rtSunZ[0] = ray.toSun[2]; if (ray.toSun[2] > g_rtSunZ[1]) g_rtSunZ[1] = ray.toSun[2];
        rn.sunImageScale = ReadSunImageScale();   // the deferred shader's sun colour is pow(diffuse, 2.2) x dimmer x this
        { static UINT64 seen = 0; if (g_presentIndex - seen >= 30) { seen = g_presentIndex; char v[32]; float s = f4opt::Env("F4RHI_GI_SUNSCALE", v, sizeof v) ? (float)atof(v) : 1, a = GetEnvironmentVariableA("F4RHI_GI_AMBSCALE", v, sizeof v) ? (float)atof(v) : lr.interior || s <= 1 ? 1 : 0.9f; if (!(s >= 0 && s < 100)) s = 1; if (!(a >= 0 && a < 100)) a = 1;
            if (s != rn.sunScale || a != rn.ambScale) { rn.sunScale = s; rn.ambScale = a; Log("indirect light: sun at hits %.2f (F4RHI_GI_SUNSCALE), sky light of misses %.2f (F4RHI_GI_AMBSCALE)", s, a); } } }   // read again while the game runs
        for (int i = 0; i < 3; ++i) c.sunColor[i] = lr.sun[i] * rn.sunImageScale * rn.sunScale;
        const bool sunAtHits = rn.forceSun >= 0 ? rn.forceSun != 0 : !lr.interior;
        const bool litNow = rn.useLit && rn.lit12 && rn.litAt == g_presentIndex && continued && !jumped;   // the copy made at the Present just before this frame
        c.flags = (haveSun && sunAtHits ? rtp::FLAG_SUN : 0) | rtp::FLAG_FEEDBACK | rtp::FLAG_AMB_GAMMA | rtp::FLAG_TEX_GAMMA | (litNow ? rtp::FLAG_LIT : 0) | (rn.backSun ? rtp::FLAG_BACKSUN : 0) | (rn.backSheets ? rtp::FLAG_BACK_SHEETS : 0) | (rn.backBlack ? rtp::FLAG_BACK_BLACK : 0);
        c.flags |= (rn.geoNormal ? rtp::FLAG_GEO_NORMAL : 0) | (rn.rescue ? 0 : rtp::FLAG_NO_RESCUE) | (rn.jitterExact ? rtp::FLAG_JITTER_EXACT : 0);
        if (RtTransmit()) { c.flags |= rtp::FLAG_TRANSMIT | (rn.thinDebug ? rtp::FLAG_TRANSMIT_DEBUG : 0); c.thinLayers = rn.thinLayers; c.thinTint = rn.thinTint; }
        if (RtContact()) {
            static const float len = [] { char e[32]; return GetEnvironmentVariableA("F4RHI_CONTACTSHADOWS_LEN", e, sizeof e) ? (float)atof(e) : 0.0f; }(), reach = [] { char e[32]; return GetEnvironmentVariableA("F4RHI_CONTACTSHADOWS_REACH", e, sizeof e) ? (float)atof(e) : 1000.0f; }();
            c.flags |= rtp::FLAG_CONTACT; c.contactLen = len > 0 ? (len < 64 ? len : 64.0f) : 0.0f; c.contactReach = reach > 0 ? reach : 1000.0f;
            static bool said = false; if (!said) { said = true; if (c.contactLen > 0) Log("contact shadows (F4RHI_CONTACTSHADOWS): on, 8 steps through the depth buffer over %.2f units, for pixels within %.0f units", c.contactLen, c.contactReach); else Log("contact shadows (F4RHI_CONTACTSHADOWS): on, 8 steps through the depth buffer over 1.25 x the rays' start offset, for pixels within %.0f units", c.contactReach); }
        }
        memcpy(c.jitter, jitter, sizeof jitter); memcpy(c.prevJitter, rn.prevJitter, sizeof rn.prevJitter);
        if (litNow) ++rn.litFrames;
        memcpy(c.ambX, lr.amb[0], 12); memcpy(c.ambY, lr.amb[1], 12); memcpy(c.ambZ, lr.amb[2], 12); memcpy(c.ambT, lr.amb[3], 12); c.ambT[3] = rn.ambScale;
        c.size[0] = (float)RenderW(); c.size[1] = (float)RenderH(); c.invSize[0] = 1.0f / c.size[0]; c.invSize[1] = 1.0f / c.size[1];
        c.shadowSpp = rn.shadowSpp; c.giSpp = rn.giSpp; c.lightCount = 0; c.rayBias = 2.0f; c.biasGrow = 0.002f; c.biasMax = rn.biasMax;
        c.giRayLength = c.shadowRayLength = 1e6f; c.giClamp = 8.0f; c.offscreenBounce = rn.floorIn >= 0 ? rn.floorIn : lr.interior ? 0.25f : 0.0f;
        c.tableTex = scene.table12 ? 1u : ~0u; c.pad2 = g_bounceGrey; c.litScale = 3.0f; c.lightEven = 0.25f;   // (the game's light targets hold a third of the light: its composite multiplies by 3)
        if ((want & (2 | 16)) && rn.lightMode && rn.lightAt && rn.gridAt) {   // local lights for the hits: read into the upload buffer, then their grid
            static rtp::Light lights[kRtMaxLights]; long boxes = 0;
            int read = ReadLights(lights, cam.posAdjust, rn.lightMode, &boxes);
            if (read >= 0 && EmissiveLightsOn()) {   // glowing shapes without a lamp light the hits too (and are found here: this list has every light of the game, in view or not)
                EmissiveNote(em.gameAll, lights, nullptr, (UINT)read, cam.posAdjust); const float ew[3] = { eye[0] + cam.posAdjust[0], eye[1] + cam.posAdjust[1], eye[2] + cam.posAdjust[2] };
                EmissiveLightsBuild(ew, g_presentIndex + 1); if (em.gi) read = (int)EmissiveAppend(lights, (UINT)read, kRtMaxLights, cam.posAdjust, nullptr); }
            if (read >= 0) read = (int)armlight::Append(lights, (UINT)read, kRtMaxLights, cam.posAdjust, nullptr);   // classic/armlight.inl: the light the character carries indoors
            if (read >= 0) {
                LightSetsTake(rn.lightSets, (UINT64)kRtMaxLights * sizeof(rtp::Light), (UINT64)kRtGridUints * 4, rn.lightBuf, rn.lightAt, rn.gridBuf, rn.gridAt);   // hitch-s1d: a set no list in flight reads
                rn.lightCount = (UINT)read; rn.lightsBox = boxes; if (read) memcpy(rn.lightAt, lights, (size_t)read * sizeof(rtp::Light));
                rtp::BuildLightGrid(lights, rn.lightCount, eye, 6000.0f, rn.gridC, rn.grid);
                if (rn.grid.size() > kRtGridUints) { rn.grid.clear(); rn.gridC.gridDim[0] = rn.gridC.gridDim[1] = rn.gridC.gridDim[2] = 0; }   // (cannot happen with the builder's cap; then every light is a candidate everywhere)
                if (!rn.grid.empty()) memcpy(rn.gridAt, rn.grid.data(), rn.grid.size() * 4);
            } else ++rn.lightsBusy;   // the game was changing its lists (or they could not be read): last frame's stay
            c.lightCount = rn.lightCount; memcpy(c.gridMin, rn.gridC.gridMin, sizeof c.gridMin); c.gridInvCell = rn.gridC.gridInvCell; memcpy(c.gridDim, rn.gridC.gridDim, sizeof c.gridDim);
            f.lights = rn.lightBuf->GetGPUVirtualAddress(); f.lightGrid = c.gridDim[0] ? rn.gridBuf->GetGPUVirtualAddress() : 0;
            rn.lightsSum += rn.lightCount; rn.lightsLast = rn.lightCount;
        }
        f.depth = dv.depth12.Get(); f.normal = dv.extra12[0].Get(); f.motion = dv.extra12[1].Get();
        f.tlas = scene.tlasAddress; f.instances = scene.instBuffer->GetGPUVirtualAddress(); f.triAttr = scene.attrPool ? scene.attrPool->GetGPUVirtualAddress() : 0; if (litNow) f.lit = rn.lit12.Get();
        { static bool said = false; if (!said) { said = true;   // one line for the first in-game check: these have only been read from the source
            const float z[3] = { c.viewToWorld[2], c.viewToWorld[6], c.viewToWorld[10] }; const float vl = sqrtf(cam.viewDir[0] * cam.viewDir[0] + cam.viewDir[1] * cam.viewDir[1] + cam.viewDir[2] * cam.viewDir[2]);
            Log("rt passes: first frame: rendered rectangle %ux%u of %ux%u, jitter %.3f %.3f pixels; normals from depth for the denoiser %d, 3x3 history search %d, flat pixels skipped %d", RenderW(), RenderH(), dv.width, dv.height, jitter[0], jitter[1], (int)rn.geoNormal, (int)rn.rescue, (int)rn.passes.settings.atrousSkipFlat);
            Log("rt passes: first frame: matrix reading %d; view z axis in scene space %.3f %.3f %.3f against the game's view direction %.3f %.3f %.3f (dot %.3f); eye %.1f %.1f %.1f; sun colour %.3f %.3f %.3f; ambient rows %.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f + %.3f %.3f %.3f; interior %d",
                reading, z[0], z[1], z[2], cam.viewDir[0], cam.viewDir[1], cam.viewDir[2], vl > 0 ? (z[0] * cam.viewDir[0] + z[1] * cam.viewDir[1] + z[2] * cam.viewDir[2]) / vl : 0.0f, eye[0], eye[1], eye[2], c.sunColor[0], c.sunColor[1], c.sunColor[2],
                lr.amb[0][0], lr.amb[0][1], lr.amb[0][2], lr.amb[1][0], lr.amb[1][1], lr.amb[1][2], lr.amb[2][0], lr.amb[2][1], lr.amb[2][2], lr.amb[3][0], lr.amb[3][1], lr.amb[3][2], (int)lr.interior); } }
        const D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        if (g_lodAlpha.bind && g_lodAlpha.t12) { g_lodAlpha.bind = false; rn.passes.SetMaterialTexture(2, g_lodAlpha.t12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM); if (rn.useRestir) rn.restir.SetMaterialTexture(2, g_lodAlpha.t12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM); }   // F4RHI_LODCASTERS_TREES: the LOD atlas copy (also after the passes were made again: bind is set there)
        ID3D12Resource* in[7] = { dv.depth12.Get(), dv.extra12[0].Get(), dv.extra12[1].Get(), scene.atlas12.Get(), scene.table12.Get(), litNow ? rn.lit12.Get() : nullptr, g_lodAlpha.t12.Get() };
        for (ID3D12Resource* r : in) if (r) Transition(r, D3D12_RESOURCE_STATE_COMMON, kRead);
        g_gpuTime.Mark(g.list.Get(), "rt inputs");
        // >>> F4RHI_DLSS_RR hunk 4 of 8: Ray Reconstruction denoises, so the passes hand over what they traced: no temporal
        // or spatial filter of their own, independent random numbers a pixel, the indirect light at every pixel
        { static const bool denoiseAsked = !EnvIs("F4RHI_RTDENOISE", "0"), giSplit = EnvIs("F4RHI_RR_GIHALF", "2"), giHalf = EnvIs("F4RHI_RR_GIHALF", "1") || giSplit; static bool was = false; const bool rr = RrActive();
          if (rr != was) { was = rr; rn.passes.ResetHistory(); rn.restir.ResetHistory(); Log("rt passes: %s", rr ? "raw traces for DLSS Ray Reconstruction (own denoiser off)" : "own denoiser"); }
          rn.passes.settings.denoise = denoiseAsked && !rr; rn.restir.settings.denoise = denoiseAsked && !rr; rn.passes.settings.giFull = rr && !giHalf; rn.passes.settings.giHalfSplit = rr && giSplit ? 4u : 0u; if (rr) f.c.flags |= rtp::FLAG_WHITE_NOISE; }
        // <<< F4RHI_DLSS_RR
        const bool own = (RtNextFlags() & (3 | 8)) != 0;   // rn.passes exists (with reflections alone it was never made)
        const int indoorsAsked = rn.indoorCache ? GiIndoors() : 0, openAsked = rn.indoorCache && !lr.interior ? ClassicBounces() : 0; const bool cacheNow = rn.useCache && (want & 2) && (!rn.indoorCache || (lr.interior ? indoorsAsked != 0 : openAsked != 0)), outdoors = cacheNow && rn.indoorCache && !lr.interior;
        if (rn.indoorCache) { rn.cache.settings.scale = rn.cacheLook * (outdoors ? (openAsked == 2 ? ClassicBright() : 1.0f) : indoorsAsked == 2 ? GiIndoorsBright() : 1.0f); rn.cache.settings.addToAmbient = true;   // (the level designers' ambient stays: a room no lamp reaches would go black under true bounces alone, Monsignor Plaza 2026-12-25)
            if (cacheNow && !outdoors && indoorsAsked == 2 && rn.floorIn < 0) c.offscreenBounce = 1.0f; }
        { rtp::CacheSettings& s = rn.cache.settings; s.nearOn = s.placesOn = outdoors; if (outdoors) { const covered::Places& p = covered::now; for (int i = 0; i < 3; ++i) s.nearAt[i] = p.feet[i] - cam.posAdjust[i]; memcpy(s.placesAt, p.corner, sizeof s.placesAt); s.placesCell = p.cell; memcpy(s.places, p.bits, sizeof s.places); } }
        if (cacheNow && rn.cacheSpace != g_spaceFrame + 1) { rn.cacheSpace = g_spaceFrame + 1; rn.cache.Reset(); }   // another interior: its cells lie in the same numbers as the last one's
        if (cacheNow) { c.ambT[3] *= rn.cacheAmb; c.offscreenBounce *= rn.cacheAmb; rn.cache.Attach(f, cam.posAdjust); }   // (scene space + PosAdjust = the world, where the cells stay put)
        if (own) RayRegenBegin(rt.list.Get(), want);
        if (own) rn.passes.Begin(rt.list.Get(), f);
        if (cacheNow) rn.cache.Update(rt.list.Get(), rn.passes);   // before either indirect pass shades a hit
        if (want & 1) rn.passes.Shadow(rt.list.Get());
        if ((want & 2) && !rn.useRestir) rn.passes.Gi(rt.list.Get());
        if ((want & 2) && rn.useRestir) {   // ReSTIR GI in place of Gi(), before End: with NRD on, its denoiser hook hands the reservoirs' light to rn.passes.NrdRadiance
            rtp::RestirView v; v.jitter[0] = f.c.jitter[0]; v.jitter[1] = f.c.jitter[1]; v.clipHasJitter = true;   // rtp::Constants' jitter as it is (integration_w3.md section 3)
            rn.restir.Render(rt.list.Get(), f, v);
        }
        const bool held = own && rn.passes.settings.giHold;   // Ray Regeneration takes the indirect light and the reflections in one call: the first waits for the second's rays
        if (own && !held) rn.passes.End(rt.list.Get());
        if (rn.passes.nrd && !rn.nrd.Ready() && !rn.nrdLost) { rn.nrdLost = true; Log("rt passes: NRD stopped (%s); the passes' own denoiser runs from here", rn.nrd.Error()); }
        rn.kept = f; rn.preparedAt = g_presentIndex + 1; rn.cameraEntry = pick.picked; memcpy(rn.eyeNow, eye, sizeof eye); memcpy(rn.posAdjustNow, cam.posAdjust, sizeof rn.posAdjustNow);
        if ((want & 16) && !ReflectRun12(f, !continued || jumped)) want &= ~16;   // reflections: on this list, after the other passes; the jitter is f.c.jitter (one convention: integration_w3.md section 3)
        if (held) { rn.passes.GiFinish(rt.list.Get()); rn.passes.End(rt.list.Get()); }
        RayRegenEnd();
        auto out = [&](ID3D12Resource* from, ID3D12Resource* to) {   // the results stay the passes' own (history); the Direct3D 11 side reads a copy
            Transition(from, kRead, D3D12_RESOURCE_STATE_COPY_SOURCE); Transition(to, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {}; dst.pResource = to; src.pResource = from; const D3D12_BOX box = { 0, 0, 0, RenderW(), RenderH(), 1 };   // only what was rendered (the rest of both textures is never looked at)
            g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
            Transition(to, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON); Transition(from, D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
        };
        if (want & 1) out(rn.passes.ShadowResult(), rn.mask12.Get());
        if (want & 2) out(rn.useRestir ? rn.restir.Result() : rn.passes.GiResult(), rn.gi12.Get());
        for (ID3D12Resource* r : in) if (r) Transition(r, kRead, D3D12_RESOURCE_STATE_COMMON);
        g_gpuTime.Mark(g.list.Get(), "rt results copied");
        got = want;
        memcpy(rn.prevClip, nowClip, sizeof nowClip); memcpy(rn.prevPosAdjust, cam.posAdjust, sizeof rn.prevPosAdjust); memcpy(rn.prevEye, eye, sizeof eye); rn.havePrev = true; memcpy(rn.prevJitter, jitter, sizeof jitter);
    }
    g_gpuTime.Resolve(g.list.Get()); rn.recordMs += NowMs() - tRecord;
    if (FAILED(hr = g.list->Close())) { Log("rt passes: list Close -> 0x%08lx; off", hr); rn.failed = true; return 0; }
    ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists);
    const UINT64 drawn = ++g.fenceValue; subq::Signal(g.queue.Get(), g.fence12.Get(), drawn); dv.lastSubmitted = drawn; g_gpuTime.Submitted(drawn);
    Wait11(drawn);
    if (FAILED(hr = g.device12->GetDeviceRemovedReason())) { Log("rt passes: Direct3D 12 device lost, 0x%08lx", hr); dv.failed = true; rn.failed = true; return 0; }
    rn.result = got; if (got || rn.preparedAt == g_presentIndex + 1) rn.okAt = g_presentIndex + 1;
    rn.ms += NowMs() - t0; if (got & 1) ++rn.shadowFrames; if (got & 2) ++rn.giFrames;
    if (++rn.frames % 600 == 30) { Log("rt passes: %.2f ms a frame on the CPU, waits included (%ld frames: soft shadows on %ld, indirect light on %ld); glass instances %ld (registrations %ld); thin instances %ld (F4RHI_RTTRANSMIT %d; of %ld triangles of cut-out meshes built so far %ld are sheets)", rn.ms / (rn.frames < 600 ? 30 : 600), rn.frames, rn.shadowFrames, rn.giFrames, scene.glassInstances, scene.glassSeen.exchange(0), scene.thinInstances, RtTransmit(), scene.thinTrisOf, scene.thinTris); rn.ms = 0;
        Log("rt passes: of that, %.2f ms recording the passes (the rest: the copies before them and the scene build with its one wait for last frame's lists); rendered rectangle %ux%u of %ux%u, largest jitter seen %.3f pixels", rn.recordMs / (rn.frames < 600 ? 30 : 600), RenderW(), RenderH(), dv.width, dv.height, rn.jitterMost); rn.recordMs = 0; rn.jitterMost = 0;
        if (g_lightSetTaken.load()) Log("rt passes: light buffers in turn (hitch-s1d; F4RHI_LIGHTRING=0 waits instead): %ld sets taken without a wait, %ld that waited for the oldest", g_lightSetTaken.load() - g_lightSetWaits.load(), g_lightSetWaits.load());
        if (RtNextFlags() & 2) { Log("rt passes: indirect light: %ld local lights now (mean %.1f; box lights left out %ld; frames the game's light lists were busy %ld), grid %ux%ux%u; colour table %zu textures (%ld drawn, %ld not 2D, %ld without a view), %ld instances coloured by it, %ld giving off light; sun image scale %.3f; last frame's lit picture used on %ld frames",
            rn.lightsLast, rn.lightsSum / 600.0, rn.lightsBox, rn.lightsBusy, rn.gridC.gridDim[0], rn.gridC.gridDim[1], rn.gridC.gridDim[2], scene.colors.size(), scene.colorsDrawn, scene.colorsFailed, scene.colorNoTexture.load(), scene.tableInstances, scene.emissiveInstances, rn.sunImageScale, rn.litFrames); rn.lightsSum = 0; rn.litFrames = 0; } }
    return got;
}
// The soft mask multiplied into the game's light targets (what DepthViewDraw does with the one-ray mask). 1 when done.
static int RtNextSunMask(const game::RendererData* rd, const UINT* rtIds, const UINT* dsIds, const ApplyTargets& t)
{
    const int ran = RtNextRun(rd, rtIds, dsIds); if (rn.sunDark && rn.okAt == g_presentIndex + 1) return 1;
    if (!(ran & 1)) return 0;
    ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)dv.width, (float)dv.height, 0, 1 };
    ID3D11ShaderResourceView* sr = rn.maskSrv.Get(); const float factor[4] = { 1, 1, 1, 1 };
    c->OMSetRenderTargets((UINT)t.count, t.rtv, nullptr); c->OMSetBlendState(dv.multiply11.Get(), factor, ~0u);
    c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(rn.psMask.Get(), nullptr, 0); c->PSSetShaderResources(0, 1, &sr); c->Draw(3, 0);
    ComPtr<ID3D11CommandList> cl;
    if (FAILED(c->FinishCommandList(FALSE, &cl))) return 0;
    g.context11->ExecuteCommandList(cl.Get(), TRUE);
    return 1;
}

// ---------------------------------------------------------------------------------------------------------------------
// F4RHI_LIGHTSHADOWS=1 (check R11; docs/port/rt_lights.md): the local lights - point, hemisphere and spot lamps, with or
// without a shadow map in the game - are lit by rhi\rt's Lights pass with the game's own lamp maths and shadowed with
// one ray a pixel; the game leaves their draws out (DrawWorld::DeferredLightsImpl 0x1428529b0 asks per light).
//   stage 0, before the local lights: the frame's plan. 0: not this frame (everything as before). Bit 0: stage 1 is to
//            be asked; bit 1: a taken shadow light's maps need not be drawn; bit 2: nor accumulated.
//   stage 1, light = BSLight*, technique = what the game would draw it with (bit 31: a shadow-casting light):
//            1 when the pass takes it: point, spot, hemisphere and box lights (LightShadowsRead). Declined - the game
//            then draws it as without the switch, a shadow-casting light with its shadow map and any other unshadowed
//            (the older F4RHI_LocalLights tracing stands down while a plan is active): a projected texture (0x1000),
//            a negative colour, a shape that is no light volume (none, screen, custom), further than the grid
//            reaches, more than 1,000 lights, or values that cannot be read. The "lamps: kinds" log line counts each.
//   stage 2, after the last light: the pass runs and its two pictures are added to the light targets (33 and 34).
// Sub-switches (environment):
//   F4RHI_LIGHTSHADOWS_MAPS      what of a taken shadow light's own shadow maps the game may leave out: 0 nothing (default,
//                                until checked in the game), 1 their draws, 3 their accumulation too while the caster
//                                feed runs (F4RHI_CASTERS=1; without it off-screen casters would leave the scene)
//   F4RHI_LIGHTSHADOWS_RAYS      0: no rays, every light arrives (the look alone, against the switch off)
//   F4RHI_LIGHTSHADOWS_CANDIDATES most lights of a grid cell looked at a pixel (32; 1..128)
//   F4RHI_LIGHTSHADOWS_TEMPORAL  1: last frame's reservoirs are reused where a cell has more lights than that (default 0)
//   F4RHI_LIGHTSHADOWS_SPATIAL   0: neighbours' reservoirs are not (default 1)
//   F4RHI_LIGHTSHADOWS_DENOISE   0: raw - the one-ray shares applied as they are, nothing carried from frame to frame (for a
//                                denoiser of the composed frame); 1: one chain (the specular share follows the diffuse); 2: both (default)
//   F4RHI_LIGHTSHADOWS_HALF      0: the shares are denoised at full resolution (default 1: at half, a quarter of the denoiser's cost)
//   F4RHI_LIGHTSHADOWS_ATROUS    filter steps of the denoiser (3; 1..5)
// The game's render scale: the pass works on the top-left RenderW() x RenderH() of the targets (rn.kept's c.size), its
// textures have that size, and its two pictures are added to that corner of the light targets alone.
//   F4RHI_LIGHTSHADOWS_HISTORY   most frames accumulated (24)
//   F4RHI_LIGHTSHADOWS_SIZE      radius of a lamp's source in units, for soft edges (0: points)
//   F4RHI_LIGHTSHADOWS_NEAR      a shadow ray stops this far short of the lamp (16, as F4RHI_LIGHTNEAR)
//   F4RHI_LIGHTSHADOWS_FP        1: first-person pixels get shadow rays too (default 0: lit unshadowed)
//   F4RHI_LIGHTSHADOWS_BODYSIZE  radius of the source the player's own body (F4RHI_PLAYERSHADOW) is shadowed with while the
//                                lamps' is smaller (8; 0: as everything else). One more ray a pixel, which can meet the body alone
//   F4RHI_LIGHTSHADOWS_SHADE     a lamp with a glowing shape near it (its bulb, its shade: what makes it a fixture, rt_lightclass.h)
//                                stops its shadow rays past that shape's far side, this many units from the light at most (64; 0: off,
//                                only _NEAR applies). Without it a bulb modelled inside its shade lights only what the shade lets through
//   F4RHI_LIGHTSHADOWS_BOX       box lights: 1 taken, lit only inside their box (default); 0 left to the game; 2 taken as plain point lights
//   F4RHI_LIGHTSHADOWS_RANGE     lights up to this far from the camera are taken (8000; 1000..60000: the grid's cells grow with it)
//   F4RHI_LIGHTSHADOWS_GGX       1 / 0: the lamps use the GGX replacement or the game's model (default: as F4RHI_GGX)
//   F4RHI_LIGHTSHADOWS_DEBUG     1 the shares alone, 2 unshadowed, 3 lights a grid cell (red; green: more than are looked at),
//                                4 the class of the light that gives each pixel most (green fixture, blue effect, red fill, grey unknown)
// The fills among them (F4RHI_LIGHTFILL, F4RHI_LIGHTCENSUS, F4RHI_LIGHTCLASS_*): see "Light classes" further up.
// ---------------------------------------------------------------------------------------------------------------------
enum { kLsMaxLights = 1000, kLsBoxBase = kLsMaxLights + 24, kLsBufferLights = kLsBoxBase + kLsMaxLights };   // the light buffers: the lights (and up to 24 gone ones' entries), then one record a box light (rtp::LightBoxRecord)
// Why stage 1 declines a light. Every declined light is drawn by the game as it would be without this switch.
enum { LW_NONE, LW_NO_NILIGHT, LW_NEGATIVE, LW_GOBO, LW_OVER, LW_RANGE, LW_SHAPE, LW_RADIUS, LW_POSITION, LW_ATTEN, LW_SPOT, LW_BOX, LW_FAULT, LW_COUNT };
struct LightShadows {
    bool read = false, failed = false; int maps = 0; UINT view = 0, candidates = 32, lsFlags = 0, denoise = 2, history = 24, atrous = 3; bool half = true; float lightNear = 16, lightSize = 0, bodySize = 8, range = 8000; bool rays = true; int box = 1;
    UINT64 planAt = 0; int plan = 0;
    struct Rec { const void* light; UINT technique; unsigned char cls, skip; rtp::Light l, box; }; Rec recs[kLsMaxLights]; UINT count = 0;   // l, box: as read when the light was taken (stage 2 uses them: a light the game no longer draws cannot drop out)
    long kind[4][2] = {}, declinedShadow[LW_COUNT] = {}, shapeSeen[8] = {}; int fpSource = -1; long fpBy[3] = {};   // kind: taken point / spot / hemisphere / box lights, without and with a shadow in the game; shapeSeen: declined for their shape, by its value (7: any other)
    // the census (docs/port/rt_lights.md 8): asked in one frame, read and logged in the next
    struct CensusRow { LightRaw raw; unsigned char cls, rule; float eye; }; std::vector<CensusRow> censusRows; bool censusSent = false; char censusName[64] = "";
    ComPtr<ID3D12Resource> censusBuf; rtp::Light* censusAt = nullptr; UINT censusCell = 0; UINT64 censusDueAt = 0; long classSum[4] = {}, fillActed = 0, skipSum = 0;
    std::vector<const void*> prevKeys; UINT prevCount = 0;
    ComPtr<ID3D12Resource> lightBuf, gridBuf; rtp::Light* lightAt = nullptr; UINT* gridAt = nullptr; LightSets lightSets; /* hitch-s1d */ std::vector<UINT> grid; rtp::Constants gridC = {};
    ComPtr<ID3D11Texture2D> in11[2], out11[2]; ComPtr<ID3D12Resource> in12[2], out12[2]; ComPtr<ID3D11ShaderResourceView> outSrv[2];
    ID3D11Texture2D* inKnown[2] = {}; DXGI_FORMAT albedoView = DXGI_FORMAT_UNKNOWN; UINT width = 0, height = 0;
    ComPtr<ID3D11PixelShader> psAdd; ComPtr<ID3D11BlendState> add;
    long frames = 0, taken = 0, declined[LW_COUNT] = {}, shadowTaken = 0, mostCell = 0, estimateFrames = 0, fpFrames = 0; double ms = 0;
};
static LightShadows ls;
// A BSLight as the pass's light. The shapes (BSLight +0x180, set by TESObjectLIGH::GenDynamic through BSLight::SetShape
// 0x14285cd80): 2 sphere (a point light), 3 hemisphere, 6 cone (a spot), 5 box - a point light for a reference that is
// linked to a box primitive: the game draws it with the point light's shader through a box-shaped stencil volume, and
// its own CPU test (0x14285be50) is |dot(p - centre, rotation row k)| <= half extent k, centre and half extents at
// +0xa0 / +0xac (where a spot keeps its exponent and cosine), the rows at +0x60 / +0x70 / +0x80. 0 none, 1 screen and
// 4 custom are not lights this pass can stand in for. *shape: what +0x180 held (~0: not read).
// box: 1 box lights are taken with their box, 0 declined, 2 taken as plain point lights (F4RHI_LIGHTSHADOWS_BOX).
static bool LightShadowsRead(const void* bl, UINT technique, const float* posAdjust, int boxMode, rtp::Light* o, rtp::Light* boxOut, int* why, UINT* shapeOut)
{
    *shapeOut = ~0u;
    __try {
        const char* b = static_cast<const char*>(bl); const char* ni = *(const char* const*)(b + 0xb8); if (!ni) { *why = LW_NO_NILIGHT; return false; }
        const UINT shape = *(const UINT*)(b + 0x180); *shapeOut = shape;
        if (shape != 2 && shape != 3 && shape != 6 && !(shape == 5 && boxMode)) { *why = LW_SHAPE; return false; }
        const float* d = (const float*)(ni + 0x12c); const float radius = *(const float*)(ni + 0x138), dimmer = *(const float*)(ni + 0x144), fade = *(const float*)(b + 0x10);
        if (!(radius > 0.01f && radius < 1e5f)) { *why = LW_RADIUS; return false; }   // (a light form with no radius gets 0.1 from the game: a light of nothing, taken as that)
        rtp::Light l = {};
        // colour as BSDFLightShader::SetupPointLightGeometry 0x1428c37a0 sets it: pow(diffuse, 2.2) x the light's fade x its dimmer, unclamped
        for (int k = 0; k < 3; ++k) { const float v = d[k]; if (!(v >= 0 && v < 1000) || !(fade >= 0 && fade < 1000) || !(dimmer >= 0 && dimmer < 1000)) { *why = LW_NEGATIVE; return false; } l.color[k] = powf(v, 2.2f) * fade * dimmer; }
        const float* p = (const float*)(ni + 0xa0);
        for (int k = 0; k < 3; ++k) { l.pos[k] = p[k] - posAdjust[k]; if (!(l.pos[k] > -1e6f && l.pos[k] < 1e6f)) { *why = LW_POSITION; return false; } }
        l.radius = radius;
        const float* a = (const float*)(ni + 0x170);
        if (!(a[0] > -1e4f && a[0] < 1e4f && a[1] > -1e4f && a[1] < 1e4f && a[2] > -1e4f && a[2] < 1e4f)) { *why = LW_ATTEN; return false; }
        memcpy(l.atten, a, 12);
        const float* ax = (const float*)(ni + 0x70); const float len = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
        if (len > 0.5f && len < 2) { l.axis[0] = ax[0] / len; l.axis[1] = ax[1] / len; l.axis[2] = ax[2] / len; } else l.axis[0] = 1;
        if (shape == 3) l.flags |= rtp::LIGHT_HEMI;
        if (shape == 5) {
            if (boxMode == 1) {
                const float* ce = (const float*)(b + 0xa0); float centre[3], half[3], rows[9];
                for (int k = 0; k < 3; ++k) { centre[k] = ce[k] - posAdjust[k]; half[k] = ce[3 + k]; memcpy(rows + 3 * k, b + 0x60 + 0x10 * k, 12);
                    if (!(centre[k] > -1e6f && centre[k] < 1e6f && half[k] >= 0 && half[k] < 1e6f)) { *why = LW_BOX; return false; } }
                for (float v : rows) if (!(v > -100 && v < 100)) { *why = LW_BOX; return false; }
                l.flags |= rtp::LIGHT_BOX; *boxOut = rtp::LightBoxRecord(centre, half, rows);
            }
        } else if (technique & 0x400) {   // the game draws it with the spot technique: the cone from fSpotParam (exponent +0xa0 - never under 1 -, cosine of the half angle +0xa4)
            float e = *(const float*)(b + 0xa0), c = *(const float*)(b + 0xa4);
            if (!(e >= 0 && e < 1e6f && c >= -1 && c <= 1)) { *why = LW_SPOT; return false; }
            if (e > 1000) e = 1000; if (c > 0.9999f) c = 0.9999f; if (c < -0.9999f) c = -0.9999f;   // (a cone of no width, or of the whole sphere: the shader divides by 1 - c)
            l.flags |= rtp::LIGHT_SPOT; l.exponent = e; l.cosOuter = c;
        }
        if (technique & 0x800) l.flags |= rtp::LIGHT_FLAT; else if (technique & 0x200) l.flags |= rtp::LIGHT_SPECULAR;
        if (technique & 0x4000) l.flags |= rtp::LIGHT_NOROUGH;
        if (technique & 0x8000) l.flags |= rtp::LIGHT_NORIM;
        *o = l; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { *why = LW_FAULT; return false; }
}
// The first-person inverse projection and the hair constants, as the game's per-frame constant buffer (cb12) gets them.
// The matrix: Renderer::SetPerFrameConstants 0x141d11160 copies rows 24..27 from the renderer shadow state's camera data
// (kInv1stPersonProjMat, +0x8a0 of the state), where DrawWorld::DeferredPrePass 0x142850cb0 put the transposed inverse
// of the first-person camera's projection earlier in the frame. (The per-camera cache's entries have the same field at
// +0x1d0, but the game never writes it there: that is what was read before, and it was zero on every frame.)
//   1  the shadow state of the context the calling thread renders with (DAT_146a8cb20, a thread-local of the
//      executable, when set), 2 of the default context
//      (DAT_1461ddc68), each at +0x1b70 + 0x8a0;
//   3  worked out here: the cache entry of the first-person camera (*(NiCamera**)0x1467232f8), the transposed inverse
//      of its projection (+0x90), as DeferredPrePass does it.
// 0: none of them is a usable matrix; the pass then lights first-person pixels from a place at arm's length, unshadowed.
static_assert(offsetof(game::RendererShadowState, cameraData) + offsetof(game::ViewData, inv1stPersonProjMat) == 0x8a0 && offsetof(game::ViewData, projMat) == 0x90, "the first-person inverse projection in the shadow state");
// A pointer the executable keeps in a thread-local variable (__declspec(thread)), for the calling thread: offset is the
// variable's place in the executable's thread-local template. Null when it cannot be found. Called inside __try.
static void* GameThreadLocal(const char* exe, size_t offset)
{
    const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exe); if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    const IMAGE_NT_HEADERS64* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS]; if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_TLS_DIRECTORY64)) return nullptr;
    const IMAGE_TLS_DIRECTORY64* tls = reinterpret_cast<const IMAGE_TLS_DIRECTORY64*>(exe + dir.VirtualAddress);
    const ULONGLONG at = tls->StartAddressOfRawData + offset;
    if (at < tls->StartAddressOfRawData || at + sizeof(void*) > tls->EndAddressOfRawData + tls->SizeOfZeroFill || !tls->AddressOfIndex) return nullptr;
    const DWORD index = *reinterpret_cast<const DWORD*>(tls->AddressOfIndex);
    char** blocks = reinterpret_cast<char**>(__readgsqword(0x58)); if (!blocks || index > 1088) return nullptr;   // TEB::ThreadLocalStoragePointer
    char* block = blocks[index]; if (!block) return nullptr;
    return *reinterpret_cast<void**>(block + (at - tls->StartAddressOfRawData));
}
static bool FpMatrixUsable(const float* m)
{
    float sum = 0; for (int i = 0; i < 16; ++i) { if (!(m[i] > -1e6f && m[i] < 1e6f)) return false; sum += fabsf(m[i]); }
    if (!(sum > 0.01f)) return false;
    // the middle of the picture, halfway through the first-person depth range, must be a point at some distance
    float v[4]; for (int r = 0; r < 4; ++r) v[r] = m[r * 4 + 2] * 0.5f + m[r * 4 + 3];
    if (!(fabsf(v[3]) > 1e-9f)) return false;
    const float d = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) / fabsf(v[3]);
    return d > 0.01f && d < 1e5f;
}
static int LightShadowsFrameData(rtp::Constants* c)
{
    int source = 0;
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const float* h = (const float*)(exe + RVA(0x38c4d60));   // six floats 0x18 apart (f4blk_141d10000_1_f2.cpp: HairLightingShift, HairLightingParams)
        c->hairScale[0] = h[0]; c->hairScale[1] = h[6]; c->hairScale[2] = h[18]; c->hairScale[3] = h[24]; c->hairShift[0] = h[12]; c->hairShift[1] = h[30]; c->hairShift[2] = c->hairShift[3] = 0;
        float m[16];
        const char* ctx[2] = { static_cast<const char*>(GameThreadLocal(exe, 0xb20)), *(const char* const*)(exe + RVA(0x61ddc68)) };
        for (int i = 0; i < 2 && !source; ++i) { if (!ctx[i]) continue; memcpy(m, ctx[i] + kContextShadowState + 0x8a0, 64); if (FpMatrixUsable(m)) source = 1 + i; }
        if (!source) {
            const void* fpCamera = *(void* const*)(exe + RVA(0x67232f8));
            const char* state = exe + RVA(0x6541ef0); const char* data = *(const char* const*)(state + 0x140); const UINT count = *(const UINT*)(state + 0x150);
            if (fpCamera && data && count <= 64) for (UINT i = 0; i < count && !source; ++i) {
                const char* e = data + (size_t)i * 0x250; if (*(void* const*)(e + 0x238) != fpCamera) continue;
                float p[16]; memcpy(p, e + 0x90, 64); double pd[16], inv[16]; bool ok = true; for (int k = 0; k < 16; ++k) { if (!(p[k] > -1e6f && p[k] < 1e6f)) ok = false; pd[k] = p[k]; }
                if (!ok || !Invert4(pd, inv)) continue;
                for (int r = 0; r < 4; ++r) for (int k = 0; k < 4; ++k) m[r * 4 + k] = (float)inv[k * 4 + r];
                if (FpMatrixUsable(m)) source = 3;
            }
        }
        if (source) memcpy(c->fpInvProj, m, 64);
        return source;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static bool LightShadowsReady(const game::RendererData* rd, ID3D11Texture2D* albedo, ID3D11Texture2D* material)
{
    HRESULT hr = S_OK;
    if (!ls.psAdd) {
        static const char kAdd[] = "Texture2D<float4> d : register(t0); Texture2D<float4> s : register(t1);\nstruct O { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
            "O ps(float4 pos : SV_Position) { int3 p = int3(pos.xy, 0); O o; o.a = float4(max(d.Load(p).rgb, 0), 0); o.b = float4(max(s.Load(p).rgb, 0), 0); return o; }\n";
        ComPtr<ID3DBlob> ps, err;
        D3D11_BLEND_DESC bl = {}; bl.RenderTarget[0].BlendEnable = TRUE; bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bl.RenderTarget[0].DestBlend = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(hr = D3DCompile(kAdd, sizeof kAdd - 1, "lampadd", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &err)) || FAILED(hr = g.device11->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ls.psAdd)) ||
            FAILED(hr = g.device11->CreateBlendState(&bl, &ls.add)) ||
            FAILED(hr = Buffer12((UINT64)kLsBufferLights * sizeof(rtp::Light), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, ls.lightBuf)) || FAILED(hr = ls.lightBuf->Map(0, nullptr, reinterpret_cast<void**>(&ls.lightAt))) ||
            FAILED(hr = Buffer12((UINT64)kRtGridUints * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, ls.gridBuf)) || FAILED(hr = ls.gridBuf->Map(0, nullptr, reinterpret_cast<void**>(&ls.gridAt))) ||
            FAILED(hr = Buffer12((UINT64)kLsBufferLights * sizeof(rtp::Light), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, ls.censusBuf)) || FAILED(hr = ls.censusBuf->Map(0, nullptr, reinterpret_cast<void**>(&ls.censusAt)))) {
            Log("lamps: Direct3D 11 shader, blend state or light buffers -> 0x%08lx %s; off", hr, err ? (const char*)err->GetBufferPointer() : ""); ls.failed = true; return false;
        }
    }
    ID3D11Texture2D* src[2] = { albedo, material };
    // (the shared copies and results have the size of the rectangle the game renders into, not of its targets: at a
    //  render scale of two thirds that is under half the memory; they are made again when the scale changes)
    UINT rw = RenderW(), rh = RenderH(); if (rw < 1 || rw > dv.width) rw = dv.width; if (rh < 1 || rh > dv.height) rh = dv.height;
    if (ls.width != rw || ls.height != rh || ls.inKnown[0] != albedo || ls.inKnown[1] != material) {
        WaitForD3D12(dv.lastSubmitted);
        for (int i = 0; i < 2; ++i) { ls.in11[i].Reset(); ls.in12[i].Reset(); ls.out11[i].Reset(); ls.out12[i].Reset(); ls.outSrv[i].Reset(); }
        for (int i = 0; i < 2 && SUCCEEDED(hr); ++i) {
            D3D11_TEXTURE2D_DESC sd = {}; src[i]->GetDesc(&sd);
            if (sd.Width != dv.width || sd.Height != dv.height || sd.SampleDesc.Count != 1) { hr = E_INVALIDARG; break; }
            D3D11_TEXTURE2D_DESC s = sd; s.Width = rw; s.Height = rh; s.MipLevels = 1; s.ArraySize = 1; s.Usage = D3D11_USAGE_DEFAULT; s.CPUAccessFlags = 0; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
            if (FAILED(hr = ShareAs(s, ls.in11[i], ls.in12[i]))) break;
            if (!i) {   // the albedo target is read as the game's lamp shader reads it: through the view the game made (sRGB: linear colour comes out)
                D3D11_SHADER_RESOURCE_VIEW_DESC vd = {}; UINT id = ~0u; for (UINT k = 0; k < 101; ++k) if (rd->renderTargets[k].texture == albedo) { id = k; break; }
                ls.albedoView = sd.Format; if (id != ~0u && rd->renderTargets[id].srView) { rd->renderTargets[id].srView->GetDesc(&vd); if (vd.Format) ls.albedoView = vd.Format; }
                Log("lamps: albedo target format %d, read as %d; material target format follows", (int)sd.Format, (int)ls.albedoView);
            } else Log("lamps: material target format %d", (int)sd.Format);
            D3D11_TEXTURE2D_DESC o = {}; o.Width = rw; o.Height = rh; o.MipLevels = 1; o.ArraySize = 1; o.SampleDesc.Count = 1; o.Usage = D3D11_USAGE_DEFAULT; o.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            o.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; o.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
            if (FAILED(hr = ShareAs(o, ls.out11[i], ls.out12[i])) || FAILED(hr = g.device11->CreateShaderResourceView(ls.out11[i].Get(), nullptr, &ls.outSrv[i]))) break;
        }
        if (FAILED(hr)) { Log("lamps: shared copies of the albedo and material targets, or the result textures -> 0x%08lx; off", hr); ls.failed = true; return false; }
        ls.width = rw; ls.height = rh; ls.inKnown[0] = albedo; ls.inKnown[1] = material; ls.prevCount = 0; ls.prevKeys.clear();
    }
    return true;
}
// The census: asked by the console entry "lightcensus [NAME]", or with F4RHI_LIGHTCENSUS=1 three seconds' frames after
// the player is in another cell. LightCensusLog, a frame later: one line a light.
static bool LightCensusDue()
{
    if (ls.censusSent || !ls.censusRows.empty()) return false;
    if (g_lightCensusAsk.exchange(0)) { strncpy_s(ls.censusName, g_lightCensusName[0] ? g_lightCensusName : "asked", _TRUNCATE); return true; }
    if (!lcls.census) return false;
    const UINT cell = LightCensusCell(); if (cell && cell != ls.censusCell) { ls.censusCell = cell; ls.censusDueAt = g_presentIndex + 180; }
    if (ls.censusDueAt && g_presentIndex >= ls.censusDueAt) { ls.censusDueAt = 0; sprintf_s(ls.censusName, "cell %08x", ls.censusCell); return true; }
    return false;
}
static void LightCensusLog()
{
    const UINT n = (UINT)ls.censusRows.size(); std::vector<float> w(n), lit(n), reach((size_t)n * rtp::Passes::kCensusRows);
    WaitForD3D12(dv.lastSubmitted);
    const bool read = rn.passes.LightsCensusRead(w.data(), lit.data(), n, reach.data());
    double sum = 0; for (float v : w) sum += v; double byClass[4] = {}; int count[4] = {};
    const double points = (double)rtp::Passes::kCensusCols * rtp::Passes::kCensusRows;
    Log("lightcensus %s: %u local lights taken this frame, player cell %08x%s; classes: 0 unknown, 1 fixture, 2 effect, 3 fill; F4RHI_LIGHTFILL=%d", ls.censusName, n, LightCensusCell(), read ? "" : " (the shares could not be read: 0 below)", lcls.fill);
    for (UINT i = 0; i < n; ++i) {
        const LightShadows::CensusRow& r = ls.censusRows[i]; const rtp::LightFacts& f = r.raw.f; const double share = sum > 0 ? w[i] / sum : 0; byClass[r.cls & 3] += share; ++count[r.cls & 3];
        char signs[96]; rtp::LightSignNames(rtp::LightSigns(f), signs, sizeof signs);
        // how shut in the light is: one ray a census row from the light itself, to its radius (-1: nothing met)
        const int rows = (int)rtp::Passes::kCensusRows; float* at = reach.data() + (size_t)i * rows; std::sort(at, at + rows);
        const float stop = rtp::LightFillNear(f.radius, lcls.fillNear); int in16 = 0, inStop = 0; for (int k = 0; k < rows; ++k) { in16 += at[k] <= 16; inStop += at[k] <= stop; }
        Log("lightcensus %s: #%u %s (%s) | signs [%s] | ref %08x type %02x, base %08x type %02x | LIGH flags %x model %d sound %d (%llx) flare %d (%llx) texture %d (\"%s\") godrays %d (%llx) | BSLight flare %llx texture %llx | shape %u shadow %d dynamic %d ambient %d attenuation-only %d specular %d portal-strict %d temporary %d flare %d texture %d player %d | parent %d owner %d, %u drawn shapes under it (glowing %d) | radius %.0f colour %.3f %.3f %.3f | at %.0f %.0f %.0f, %.0f from the camera | nearest glowing shape %s%.0f (a fixture within %.0f) | %.2f %% of the local light on screen, lights %.1f %% of the picture | around it (%d rays): nearest surface %.0f, median %.0f, %d %% within 16, %d %% within its mode-4 stop of %.0f",
            ls.censusName, i, rtp::LightClassName(r.cls), rtp::LightRuleName(r.rule), signs, f.refFormId, f.refFormType, f.baseFormId, f.baseFormType,
            f.lighKnown ? f.lighFlags : 0, (int)f.lighModel, (int)f.lighSound, r.raw.rawSound, (int)f.lighLensFlare, r.raw.rawFlare, (int)f.lighGobo, r.raw.texture, (int)f.lighGodRays, r.raw.rawGodRays, r.raw.rawBsFlare, r.raw.rawBsTexture,
            f.shape, (int)f.shadowInGame, (int)f.dynamic, (int)f.ambientOnly, (int)f.attenuationOnly, (int)f.specular, (int)f.portalStrict, (int)f.temporary, (int)f.lensFlare, (int)f.gobo, (int)f.playerLight,
            (int)f.parentKnown, (int)f.ownerKnown, f.ownerGeometry, (int)f.ownerEmissive, f.radius, r.raw.color[0], r.raw.color[1], r.raw.color[2], r.raw.pos[0], r.raw.pos[1], r.raw.pos[2], r.eye,
            !f.emissiveKnown ? "unknown " : f.emissiveDistance > 1e29f ? "none " : "", !f.emissiveKnown || f.emissiveDistance > 1e29f ? -1.0f : f.emissiveDistance, rtp::LightEmissiveReach(f.radius, lcls.rules), share * 100, lit[i] / points * 100, rows, at[0] > 65000 ? -1.0f : at[0], at[rows / 2] > 65000 ? -1.0f : at[rows / 2], in16 * 100 / rows, inStop * 100 / rows, stop);
    }
    Log("lightcensus %s: of the local light on screen (unshadowed, at %d x %d points of the picture): %d fixtures %.1f %%, %d effects %.1f %%, %d fills %.1f %%, %d unknown %.1f %%; %zu glowing shapes in the scene",
        ls.censusName, (int)rtp::Passes::kCensusCols, (int)rtp::Passes::kCensusRows, count[1], byClass[1] * 100, count[2], byClass[2] * 100, count[3], byClass[3] * 100, count[0], byClass[0] * 100, lcls.glow.size());
    ls.censusRows.clear(); ls.censusSent = false;
}
// The player's own light as the lamp pass gets it (stage 2; `l` as stage 1 read it, c: this frame's constants, whose
// space the lights are in). First person: at its fixed place in the camera's frame. Flashlight mode: a sphere becomes
// the cone along the (followed) view direction. Third person: where the game has it, on the body.
static void PipboyApply(rtp::Light& l, const rtp::Constants& c, const float* eye, const float* posAdjust)
{
    const double t0 = NowMs(); const float* cam = c.cameraPos; (void)eye;
    if (pip.testSphere) rtp::PipboyTestSphere(l);   // F4RHI_PIPBOYLIGHT_TEST=sphere
    pip.game = l;                                   // (before the pass moves or reshapes it: what first-person pixels get, F4RHI_PIPBOYLIGHT_FP=1)
    auto un = [&c](float x, float y, float* o) { const float* m = c.clipToWorld; float v[4]; for (int r = 0; r < 4; ++r) v[r] = m[r * 4] * x + m[r * 4 + 1] * y + m[r * 4 + 2] + m[r * 4 + 3];   // (depth 1, as the shaders' ViewDir)
        const float w = fabsf(v[3]) > 1e-20f ? v[3] : 1e-20f; for (int k = 0; k < 3; ++k) o[k] = v[k] / w; };
    auto unit = [](float* v) { const float len = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (!(len > 1e-6f && len < 1e30f)) return false; for (int k = 0; k < 3; ++k) v[k] /= len; return true; };
    float a[3], b[3], ahead[3], right[3], up[3], game = 0;
    un(0, 0, a); for (int k = 0; k < 3; ++k) ahead[k] = a[k] - cam[k];
    un(1, 0, a); un(-1, 0, b); for (int k = 0; k < 3; ++k) right[k] = a[k] - b[k];
    un(0, 1, a); un(0, -1, b); for (int k = 0; k < 3; ++k) up[k] = a[k] - b[k];
    const bool ok = unit(ahead) && unit(right) && unit(up);
    for (int k = 0; k < 3; ++k) { pip.world[k] = l.pos[k] + posAdjust[k]; const float d = l.pos[k] - cam[k]; game += d * d; }
    if (game < 50.f * 50.f) pip.third = false;   // (whatever the flag says: a light this near the eye is the first-person one, riding on the arms)
    if (ok && !pip.third) rtp::PipboyPlace(l, cam, right, up, ahead, pip.p);
    pip.torch = false;
    if (ok && pip.p.mode == 2 && !(l.flags & (rtp::LIGHT_SPOT | rtp::LIGHT_HEMI | rtp::LIGHT_BOX))) {
        const double dt = (t0 - pip.axisAt) / 1000.0; if (!(dt >= 0 && dt < 0.5)) pip.axis[0] = pip.axis[1] = pip.axis[2] = 0;   // (the light was off: the axis starts at the view direction)
        rtp::PipboyAxis(pip.axis, ahead, (float)dt, pip.p); pip.axisAt = t0;
        const float was = l.radius; rtp::PipboyTorch(l, pip.axis, pip.p);
        pip.torch = true; pip.gain = rtp::PipboyGain(pip.p); pip.cosOuter = l.cosOuter; pip.reach = was > 0 ? l.radius / was : 1;
    }
    else if (pip.p.mode == 2 && (l.flags & rtp::LIGHT_SPOT) && !(l.flags & (rtp::LIGHT_HEMI | rtp::LIGHT_BOX))) l.cosOuter = rtp::PipboyWiden(l.cosOuter, pip.width);   // a headlamp: the game's cone, as wide as asked
    float off = 0; for (int k = 0; k < 3; ++k) { pip.placed[k] = l.pos[k] + posAdjust[k]; pip.lastPos[k] = pip.placed[k]; const float d = l.pos[k] - cam[k]; off += d * d; }
    pip.takenAt = g_presentIndex + 1; ++pip.onFrames; if (l.flags & rtp::LIGHT_SPOT) ++pip.spotFrames; if (pip.third) ++pip.thirdFrames;
    pip.lastOffset = sqrtf(off); pip.lastGame = sqrtf(game); pip.lastRadius = l.radius; if ((l.flags & rtp::LIGHT_SPOT) && !pip.torch) pip.spot = l; pip.spotTurn = l.axis[0] * ahead[0] + l.axis[1] * ahead[1] + l.axis[2] * ahead[2]; pip.ms += NowMs() - t0;
}
__declspec(dllexport) int __cdecl F4RHI_LightShadows(int stage, void* light, unsigned technique, void* rendererData, void* renderTargetManager, int secondTarget)
{
    if (!(RtNextFlags() & 8) || ls.failed || !Bridged() || dv.failed || !rendererData || !renderTargetManager) return 0;
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    const UINT* rtIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds);
    const UINT* dsIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kDepthStencilTargetIds);
    const UINT a = rtIds[33], b = rtIds[34], alb = rtIds[26], mat = rtIds[30];
    if (stage == 0) {
        ls.count = 0; ls.plan = 0; ls.planAt = g_presentIndex + 1;
        PipboySettings(); pip.rec = -1; pip.light = pip.p.mode > 0 ? PipboyRead(&pip.third) : nullptr;   // F4RHI_PIPBOYSHADOW / F4RHI_PIPBOYLIGHT_MODE: the player's own light this frame
        if (!ls.read) { ls.read = true; char e[32];
            auto num = [&](const char* name, double def) { return GetEnvironmentVariableA(name, e, sizeof e) ? atof(e) : def; };
            ls.maps = (int)num("F4RHI_LIGHTSHADOWS_MAPS", 0) & 3; if (ls.maps == 2) ls.maps = 0;
            ls.rays = num("F4RHI_LIGHTSHADOWS_RAYS", 1) != 0; ls.candidates = (UINT)num("F4RHI_LIGHTSHADOWS_CANDIDATES", 32); if (ls.candidates < 1 || ls.candidates > 128) ls.candidates = 32;
            ls.denoise = (UINT)num("F4RHI_LIGHTSHADOWS_DENOISE", 2); if (ls.denoise > 2) ls.denoise = 2; ls.history = (UINT)num("F4RHI_LIGHTSHADOWS_HISTORY", 24); if (ls.history < 1 || ls.history > 255) ls.history = 24;
            ls.half = num("F4RHI_LIGHTSHADOWS_HALF", 1) != 0; ls.atrous = (UINT)num("F4RHI_LIGHTSHADOWS_ATROUS", 3); if (ls.atrous < 1 || ls.atrous > 5) ls.atrous = 3;
            ls.lightSize = (float)num("F4RHI_LIGHTSHADOWS_SIZE", 0); if (!(ls.lightSize >= 0 && ls.lightSize < 1000)) ls.lightSize = 0;
            ls.lightNear = (float)num("F4RHI_LIGHTSHADOWS_NEAR", 16); if (!(ls.lightNear >= 0 && ls.lightNear < 10000)) ls.lightNear = 16;
            ls.bodySize = (float)num("F4RHI_LIGHTSHADOWS_BODYSIZE", 8); if (!(ls.bodySize >= 0 && ls.bodySize < 1000)) ls.bodySize = 8;
            ls.range = (float)num("F4RHI_LIGHTSHADOWS_RANGE", 8000); if (!(ls.range >= 1000 && ls.range <= 60000)) ls.range = 8000;
            ls.box = (int)num("F4RHI_LIGHTSHADOWS_BOX", 1); if (ls.box < 0 || ls.box > 2) ls.box = 1;
            ls.view = (UINT)num("F4RHI_LIGHTSHADOWS_DEBUG", 0); if (ls.view > 4) ls.view = 0;
            const bool ggx = GetEnvironmentVariableA("F4RHI_LIGHTSHADOWS_GGX", e, sizeof e) ? e[0] != '0' : EnvIs("F4RHI_GGX", "1");
            ls.lsFlags = rtp::LS_CENTRE | (num("F4RHI_LIGHTSHADOWS_TEMPORAL", 0) != 0 ? rtp::LS_TEMPORAL : 0) | (num("F4RHI_LIGHTSHADOWS_SPATIAL", 1) != 0 ? rtp::LS_SPATIAL : 0) |
                         (num("F4RHI_LIGHTSHADOWS_FP", 0) != 0 ? rtp::LS_FP_TRACE : 0) | (ggx ? rtp::LS_GGX : 0) | (ls.rays ? 0 : rtp::LS_NOSHADOW);
            Log("lamps: F4RHI_LIGHTSHADOWS on: the local lights are lit and shadowed by the ray tracing pass (rays %d, %u lights of a cell looked at, flags 0x%x, denoise %u%s, %u filter steps, history %u, source radius %.1f, the player's body through a source of radius %.1f, stop %.1f short, lights up to %.0f units away, box lights %s, shadow maps plan %d, model %s, view %u)",
                (int)ls.rays, ls.candidates, ls.lsFlags, ls.denoise, ls.denoise ? (ls.half ? " at half resolution" : " at full resolution") : " (raw)", ls.atrous, ls.history, ls.lightSize, ls.bodySize, ls.lightNear, ls.range, ls.box == 1 ? "taken with their box" : ls.box ? "taken as plain point lights" : "left to the game", ls.maps, ggx ? "GGX" : "the game's", ls.view); }
        if (!(a < 101 && alb < 101 && mat < 101 && rd->renderTargets[a].rtView && rd->renderTargets[alb].texture && rd->renderTargets[mat].texture)) return 0;
        RtNextRun(rd, rtIds, dsIds);                                    // the scene, the geometry texture and this frame's constants (and the sun's and the indirect light's passes if they are on and have not run)
        if (rn.preparedAt != g_presentIndex + 1 || rn.failed) return 0;
        if (!LightShadowsReady(rd, rd->renderTargets[alb].texture, rd->renderTargets[mat].texture)) return 0;
        ls.plan = 1 | ((ls.maps & 1) ? 2 : 0) | ((ls.maps & 2) && CasterFeedActive() ? 4 : 0);
        return ls.plan;
    }
    if (ls.planAt != g_presentIndex + 1 || !ls.plan) return 0;
    if (stage == 1) {
        if (!light) return 0;
        for (UINT i = 0; i < ls.count; ++i) if (ls.recs[i].light == light) return 1;   // (asked twice: once is enough)
        int why = 0; rtp::Light l = {}, box = {}; UINT shape = ~0u; const int shadowed = (technique & 0x80000000u) ? 1 : 0;
        const bool own = pip.light && light == pip.light;               // the player's own light with the switch on: taken although it has a projected texture (the pattern is lost; a headlamp's only with F4RHI_PIPBOYSHADOW_HEADLAMP=1)
        if ((technique & 0x1000) && !(own && (pip.headlamp || !(technique & 0x400)))) why = LW_GOBO;   // a projected texture: the game's own draw
        else if (ls.count >= kLsMaxLights) why = LW_OVER;
        else if (LightShadowsRead(light, technique, rn.posAdjustNow, ls.box, &l, &box, &why, &shape)) {
            float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = l.pos[k] - rn.eyeNow[k]; d2 += d * d; }
            if (d2 >= (ls.range + l.radius) * (ls.range + l.radius) * 0.98f) why = LW_RANGE;   // beyond the grid: BuildLightGrid would leave it out
        }
        if (why) { ++ls.declined[why]; ls.declinedShadow[why] += shadowed; if (why == LW_SHAPE) ++ls.shapeSeen[shape < 7 ? shape : 7]; return 0; }
        LightShadows::Rec& rec = ls.recs[ls.count]; rec.light = light; rec.technique = technique; rec.l = l; rec.box = box;
        rec.cls = LightClassOf(light, shadowed != 0, nullptr, nullptr, nullptr, &rec.skip); if (own) { pip.rec = (int)ls.count; rec.skip = 0; }   // (a fill F4RHI_LIGHTFILL=3 removes is taken too: the game must not draw it)
        ++ls.kind[(l.flags & rtp::LIGHT_BOX) ? 3 : (l.flags & rtp::LIGHT_SPOT) ? 1 : (l.flags & rtp::LIGHT_HEMI) ? 2 : 0][shadowed];
        ++ls.count; ++ls.taken; ls.shadowTaken += shadowed;
        return 1;
    }
    if (stage != 2) return 0;
    const double t0 = NowMs(); HRESULT hr = S_OK;
    static rtp::Light lights[kLsMaxLights + 24], boxes[kLsMaxLights]; static unsigned char cls[kLsMaxLights + 24]; static UINT tech[kLsMaxLights + 24]; UINT n = 0, nBox = 0; std::vector<const void*> keys;
    if (ls.censusSent) LightCensusLog();
    // (the lights as stage 1 read them. A box light's record keeps its place in `boxes` whatever a fill mode does to the list below.)
    for (UINT i = 0; i < ls.count; ++i) { const LightShadows::Rec& r = ls.recs[i]; lights[n] = r.l; lights[n].flags |= (UINT)(r.skip & 63) << rtp::LIGHT_SKIP_SHIFT; if (r.skip) ++ls.skipSum; if (r.l.flags & rtp::LIGHT_BOX) { lights[n].exponent = (float)(kLsBoxBase + nBox); boxes[nBox++] = r.box; }
        if ((int)i == pip.rec) PipboyApply(lights[n], rn.kept.c, rn.eyeNow, rn.posAdjustNow);   // F4RHI_PIPBOYSHADOW: its place in first person, the flashlight's cone
        keys.push_back(r.light); cls[n] = r.cls; tech[n] = r.technique; ++n; }
    if (EmissiveLightsOn()) EmissiveNote(em.gameLamp, lights, cls, n, rn.posAdjustNow);   // (before a fill mode acts: the lights as the game has them)
    if (n && LightClassWanted()) {
        if (LightCensusDue()) {   // every light as the game has it (before a fill mode acts), each looked at afresh
            ls.censusRows.resize(n);
            for (UINT i = 0; i < n; ++i) { LightShadows::CensusRow& r = ls.censusRows[i]; int rule = 0; r.cls = cls[i] = LightClassOf(keys[i], (tech[i] & 0x80000000u) != 0, &r.raw, &rule); r.rule = (unsigned char)rule;
                float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = lights[i].pos[k] - rn.eyeNow[k]; d2 += d * d; } r.eye = sqrtf(d2); }
            memcpy(ls.censusAt, lights, (size_t)n * sizeof(rtp::Light)); if (nBox) memcpy(ls.censusAt + kLsBoxBase, boxes, (size_t)nBox * sizeof(rtp::Light));
        }
        for (UINT i = 0; i < n; ++i) ++ls.classSum[cls[i] & 3];
        // (in the frame of a census removed fills stay in the list with no colour - the same picture - so that the pass runs whatever is left)
        const bool counting = !ls.censusRows.empty() && lcls.fill == 3;
        const UINT was = n; n = rtp::ApplyLightFill(lights, keys.data(), cls, n, counting ? 2 : lcls.fill, counting ? 0.0f : lcls.fillScale, lcls.fillNear); keys.resize(n);
        if (lcls.fill) for (UINT i = 0; i < was; ++i) if (cls[i] == rtp::LC_FILL) ++ls.fillActed;
    }
    if (EmissiveLightsOn()) {   // glowing shapes without a lamp: lights of the pass as any other (their key: the shape, so the reservoirs follow them)
        const float ew[3] = { rn.eyeNow[0] + rn.posAdjustNow[0], rn.eyeNow[1] + rn.posAdjustNow[1], rn.eyeNow[2] + rn.posAdjustNow[2] };
        EmissiveLightsBuild(ew, g_presentIndex + 1); n = EmissiveAppend(lights, n, kLsMaxLights, rn.posAdjustNow, &keys); }
    n = armlight::Append(lights, n, kLsMaxLights, rn.posAdjustNow, &keys);   // classic/armlight.inl
    if (meter::logging) { float sum = 0, most = 0; for (UINT i = 0; i < n; ++i) { const float* const k = lights[i].color; const float l = 0.2125f * k[0] + 0.7154f * k[1] + 0.0721f * k[2]; sum += l; most = (std::max)(most, l); } meter::lights = (int)n; meter::lightSum = sum; meter::lightMost = most; }   // "classic meter" (tests)
    const UINT span = n > ls.prevCount ? n : ls.prevCount;
    if (!span) { ls.prevKeys.clear(); return 0; }
    for (UINT i = n; i < span; ++i) lights[i] = {};
    for (UINT i = 0; i < span; ++i) {   // where last frame's light i is in this frame's list (the reservoirs hold last frame's indices)
        UINT now = 0; if (i < ls.prevKeys.size()) for (UINT k = 0; k < n; ++k) if (keys[k] == ls.prevKeys[i]) { now = k + 1; break; }
        lights[i].flags = (lights[i].flags & 0xffff) | (now << 16);
    }
    ls.prevKeys = keys; ls.prevCount = n > kLsMaxLights ? kLsMaxLights : n;
    if (!n) return 0;
    rtp::Frame f = rn.kept; rtp::Constants& c = f.c;
    LightSetsTake(ls.lightSets, (UINT64)kLsBufferLights * sizeof(rtp::Light), (UINT64)kRtGridUints * 4, ls.lightBuf, ls.lightAt, ls.gridBuf, ls.gridAt);   // hitch-s1d: a set no list in flight reads
    memcpy(ls.lightAt, lights, (size_t)span * sizeof(rtp::Light)); if (nBox) memcpy(ls.lightAt + kLsBoxBase, boxes, (size_t)nBox * sizeof(rtp::Light));
    if (BurstOn()) BurstLights(keys.data(), lights, cls, n, rn.posAdjustNow);   // the "burst" word (a diagnostic)
    rtp::BuildLightGrid(lights, n, rn.eyeNow, ls.range, ls.gridC, ls.grid, ls.candidates);
    if (ls.grid.size() > kRtGridUints) { ls.grid.clear(); ls.gridC.gridDim[0] = ls.gridC.gridDim[1] = ls.gridC.gridDim[2] = 0; }
    if (!ls.grid.empty()) memcpy(ls.gridAt, ls.grid.data(), ls.grid.size() * 4);
    c.lightCount = n; memcpy(c.gridMin, ls.gridC.gridMin, sizeof c.gridMin); c.gridInvCell = ls.gridC.gridInvCell; memcpy(c.gridDim, ls.gridC.gridDim, sizeof c.gridDim);
    f.lights = ls.lightBuf->GetGPUVirtualAddress(); f.lightGrid = c.gridDim[0] ? ls.gridBuf->GetGPUVirtualAddress() : 0;
    ls.gridC.lightCount = n; const UINT most = rtp::MaxCellLights(ls.gridC, ls.grid);
    const int fpSource = LightShadowsFrameData(&c); ++ls.fpBy[fpSource < 3 ? (fpSource ? 1 : 0) : 2];
    if (fpSource != ls.fpSource) { static int said = 0; ls.fpSource = fpSource; if (said++ < 8) Log("lamps: the first-person projection: %s", fpSource == 1 ? "from the shadow state of the context the game renders with (+0x8a0)" : fpSource == 2 ? "from the default context's shadow state (+0x8a0)" :
        fpSource == 3 ? "worked out from the first-person camera's cache entry (the shadow state holds no usable one)" : "not found - first-person pixels are lit from a place at arm's length, without shadow rays"); }
    c.lsFlags = ls.lsFlags | (fpSource ? rtp::LS_FP_MATRIX : 0);
    c.lsCandidates = ls.candidates; c.lsLightNear = ls.lightNear; c.lsLightSize = ls.lightSize; c.lsSpatialRadius = 24; c.lsMaxM = 20; c.lsSnap = 0.02f;
    c.pad2 = 0; c.pad1 = 0; if (pip.rec >= 0) for (UINT k = 0; k < n; ++k) if (keys[k] == pip.light) { c.pad2 = rtp::PipboyConstant(k, pip.p.size);
        // (the light as the game has it: one record after the box lights' - no cell's list holds it; without room for it first-person pixels get nothing of the light)
        const bool room = nBox < kLsMaxLights; if (room) ls.lightAt[kLsBoxBase + nBox] = pip.game;
        c.pad1 = rtp::PipboyOptions(pip.fp == 1 && !room ? 0 : pip.fp, pip.stride, room ? kLsBoxBase + nBox : 0); break; }   // (after the fill modes: the list's order as the pass gets it)
    if (c.pad2 == 0 && g_armAt == g_presentIndex + 1) for (UINT k = n; k-- > 0;) if (keys[k] == armlight::Key()) { c.pad2 = rtp::PipboyConstant(k, armlight::Size()); c.pad1 = rtp::PipboyOptions(0, 1, 0, g_armBody); break; }   // the light he carries: a source as large as the screen, for shadows that grow soft with the distance
    c.lsBodySize = g_playerGeoms.empty() ? 0.0f : ls.bodySize; c.lsFillSize = lcls.fill == 4 && LightClassWanted() ? lcls.fillSize : 0.0f;   // (the second ray is sent only while the player's body is in the scene)
    rn.passes.settings.lightsDenoise = ls.denoise != 0; rn.passes.settings.lightsSpecular = ls.denoise == 2; rn.passes.settings.lightsHistory = ls.history;
    rn.passes.settings.lightsHalf = ls.half; rn.passes.settings.lightsAtrous = ls.atrous;
    // Direct3D 11: the albedo and material targets as they stand (the G-buffer is complete; only the rectangle the game rendered into), signal
    { UINT cw = (UINT)c.size[0], ch = (UINT)c.size[1]; if (cw < 1 || cw > ls.width) cw = ls.width; if (ch < 1 || ch > ls.height) ch = ls.height; const D3D11_BOX box = { 0, 0, 0, cw, ch, 1 };
      c.size[0] = (float)cw; c.size[1] = (float)ch; c.invSize[0] = 1.0f / cw; c.invSize[1] = 1.0f / ch;   // (never more than the copies hold)
      g.context11->CopySubresourceRegion(ls.in11[0].Get(), 0, 0, 0, 0, rd->renderTargets[alb].texture, 0, &box); g.context11->CopySubresourceRegion(ls.in11[1].Get(), 0, 0, 0, 0, rd->renderTargets[mat].texture, 0, &box); }
    const UINT64 copied = ++g.fenceValue; Signal11(copied); g.context11->Flush();
    subq::Wait(g.queue.Get(), g.fence12.Get(), copied);
    subq::BeforeReset(g.list.Get()); g.list->Reset(List12Allocator(), nullptr);   // (no wait for our previous list: RayViewBuild, which RtNextRun ran above, waited for last frame's; F4RHI_LISTWAIT=1 waits here as before)
    Crumb(g.list.Get(), "LIST lamps");   // hitch-s1d
    const D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    ID3D12Resource* in[7] = { dv.depth12.Get(), dv.extra12[0].Get(), dv.extra12[1].Get(), scene.atlas12.Get(), ls.in12[0].Get(), ls.in12[1].Get(), g_lodAlpha.t12.Get() };
    for (ID3D12Resource* r : in) if (r) Transition(r, D3D12_RESOURCE_STATE_COMMON, kRead);
    g_gpuTime.Mark(g.list.Get(), "lights inputs");
    { const bool rr = RrActive(); rn.passes.settings.lightsRaw = rr; if (rr) f.c.flags |= rtp::FLAG_WHITE_NOISE; }   // Ray Reconstruction denoises the composed frame: the lamps hand over one-ray estimates, nothing carried between frames (as a hook answering DENOISE_RAW, from the first frame)
    rtp::LightsIn li; li.albedo = ls.in12[0].Get(); li.material = ls.in12[1].Get(); li.albedoFormat = ls.albedoView; li.estimate = most > ls.candidates; li.view = ls.view;
    RayRegenLamps(li.albedo, li.material, ls.albedoView);
    const bool ran = rn.passes.Lights(rt.list.Get(), f, li);
    if (!ls.censusRows.empty() && !ls.censusSent) {   // the census: its own list of lights (the fills a mode removed are in it), after the pass
        rtp::Frame fc = f; fc.lights = ls.censusBuf->GetGPUVirtualAddress(); fc.lightGrid = 0; fc.c.lightCount = (UINT)ls.censusRows.size();
        ls.censusSent = ran && rn.passes.LightsCensus(rt.list.Get(), fc, li);
        if (!ls.censusSent) { Log("lamps: lightcensus %s: the census pass did not run (%s)", ls.censusName, rn.passes.Error()); ls.censusRows.clear(); }
    }
    if (ran) for (int i = 0; i < 2; ++i) {
        ID3D12Resource* from = i ? rn.passes.LightsSpecular() : rn.passes.LightsDiffuse();
        Transition(from, kRead, D3D12_RESOURCE_STATE_COPY_SOURCE); Transition(ls.out12[i].Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        // (the pass's pictures have the rendered rectangle's size: they go into the top-left corner, which is all the draw below reads)
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {}; dst.pResource = ls.out12[i].Get(); src.pResource = from; const D3D12_RESOURCE_DESC fd = from->GetDesc();
        D3D12_BOX box = { 0, 0, 0, (UINT)fd.Width < ls.width ? (UINT)fd.Width : ls.width, fd.Height < ls.height ? fd.Height : ls.height, 1 };
        g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        Transition(ls.out12[i].Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON); Transition(from, D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
    }
    for (ID3D12Resource* r : in) if (r) Transition(r, kRead, D3D12_RESOURCE_STATE_COMMON);
    g_gpuTime.Mark(g.list.Get(), "lights results copied"); g_gpuTime.Resolve(g.list.Get());
    if (FAILED(hr = g.list->Close())) { Log("lamps: list Close -> 0x%08lx; off", hr); ls.failed = true; return 0; }
    ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists);
    const UINT64 drawn = ++g.fenceValue; subq::Signal(g.queue.Get(), g.fence12.Get(), drawn); dv.lastSubmitted = drawn; g_gpuTime.Submitted(drawn);
    Wait11(drawn);
    if (FAILED(hr = g.device12->GetDeviceRemovedReason())) { Log("lamps: Direct3D 12 device lost, 0x%08lx", hr); dv.failed = true; ls.failed = true; return 0; }
    if (!ran) { Log("lamps: the pass failed (%s); off - the lights taken this frame are missing from it", rn.passes.Error()); ls.failed = true; return 0; }
    {   // Direct3D 11: the two pictures added to the light targets
        ID3D11DeviceContext* cx = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)rn.passes.RenderWidth(), (float)rn.passes.RenderHeight(), 0, 1 };   // the rectangle the pass worked on: nothing outside it is written
        const bool two = secondTarget && b < 101 && rd->renderTargets[b].rtView;
        ID3D11RenderTargetView* to[2] = { rd->renderTargets[a].rtView, two ? rd->renderTargets[b].rtView : nullptr }; ID3D11ShaderResourceView* sr[2] = { ls.outSrv[0].Get(), ls.outSrv[1].Get() }; const float factor[4] = { 1, 1, 1, 1 };
        cx->OMSetRenderTargets(two ? 2 : 1, to, nullptr); cx->OMSetBlendState(ls.add.Get(), factor, ~0u);
        cx->RSSetViewports(1, &v); cx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cx->VSSetShader(dv.vs11.Get(), nullptr, 0); cx->PSSetShader(ls.psAdd.Get(), nullptr, 0); cx->PSSetShaderResources(0, 2, sr); cx->Draw(3, 0);
        ComPtr<ID3D11CommandList> cl;
        if (FAILED(cx->FinishCommandList(FALSE, &cl))) return 0;
        g.context11->ExecuteCommandList(cl.Get(), TRUE);
    }
    ls.ms += NowMs() - t0; if (most > ls.mostCell) ls.mostCell = most; if (li.estimate) ++ls.estimateFrames; if (c.lsFlags & rtp::LS_FP_MATRIX) ++ls.fpFrames;
    if (++ls.frames % 600 == 30) {
        const double fr = ls.frames < 600 ? 30 : 600;
        Log("lamps: %.1f lights a frame taken (%.1f of them shadow-casting in the game); most lights in a grid cell %ld (frames with more than %u: %ld); first-person projection: %ld frames from the game's shadow state, %ld worked out from the first-person camera, %ld without (arm's length, no rays); the body's source size %s; %.2f ms a frame on the CPU, waits included; plan %d; rectangle %ux%u of %ux%u, the pass's textures %.0f MB (and four shared ones of the rectangle's size)",
            ls.taken / fr, ls.shadowTaken / fr, ls.mostCell, ls.candidates, ls.estimateFrames, ls.fpBy[1], ls.fpBy[2], ls.fpBy[0], c.lsBodySize > 0 ? "in use (the body is in the scene)" : ls.bodySize > 0 ? "idle (no body in the scene)" : "off",
            ls.ms / fr, ls.plan, rn.passes.RenderWidth(), rn.passes.RenderHeight(), dv.width, dv.height, rn.passes.LightsBytes() / 1048576.0);
        {   // every kind by name, so that a run says what the scene's lights are (the second number of a pair: those with a shadow in the game)
            long dAll = 0, dSh = 0; for (int i = 1; i < LW_COUNT; ++i) { dAll += ls.declined[i]; dSh += ls.declinedShadow[i]; }
            Log("lamps: kinds a frame, all / shadow-casting in the game. Taken: point %.2f / %.2f, spot %.2f / %.2f, hemisphere %.2f / %.2f, box %.2f / %.2f. Declined (the game draws them as without this switch - a shadow-casting one with its shadow map, another unshadowed): %.2f / %.2f in all: projected texture %.2f / %.2f, negative colour or fade %.2f / %.2f, beyond %.0f units %.2f / %.2f, over %d lights %.2f / %.2f, another shape %.2f / %.2f (shape value 0 none %.2f, 1 screen %.2f, 4 custom %.2f, 5 box %.2f, 2 / 3 / 6 %.2f, other %.2f), unreadable: no NiLight %.2f, radius %.2f, position %.2f, attenuation %.2f, cone %.2f, box %.2f, fault %.2f",
                (ls.kind[0][0] + ls.kind[0][1]) / fr, ls.kind[0][1] / fr, (ls.kind[1][0] + ls.kind[1][1]) / fr, ls.kind[1][1] / fr, (ls.kind[2][0] + ls.kind[2][1]) / fr, ls.kind[2][1] / fr, (ls.kind[3][0] + ls.kind[3][1]) / fr, ls.kind[3][1] / fr,
                dAll / fr, dSh / fr, ls.declined[LW_GOBO] / fr, ls.declinedShadow[LW_GOBO] / fr, ls.declined[LW_NEGATIVE] / fr, ls.declinedShadow[LW_NEGATIVE] / fr, ls.range, ls.declined[LW_RANGE] / fr, ls.declinedShadow[LW_RANGE] / fr,
                (int)kLsMaxLights, ls.declined[LW_OVER] / fr, ls.declinedShadow[LW_OVER] / fr, ls.declined[LW_SHAPE] / fr, ls.declinedShadow[LW_SHAPE] / fr,
                ls.shapeSeen[0] / fr, ls.shapeSeen[1] / fr, ls.shapeSeen[4] / fr, ls.shapeSeen[5] / fr, (ls.shapeSeen[2] + ls.shapeSeen[3] + ls.shapeSeen[6]) / fr, ls.shapeSeen[7] / fr,
                ls.declined[LW_NO_NILIGHT] / fr, ls.declined[LW_RADIUS] / fr, ls.declined[LW_POSITION] / fr, ls.declined[LW_ATTEN] / fr, ls.declined[LW_SPOT] / fr, ls.declined[LW_BOX] / fr, ls.declined[LW_FAULT] / fr);
            memset(ls.kind, 0, sizeof ls.kind); memset(ls.declinedShadow, 0, sizeof ls.declinedShadow); memset(ls.shapeSeen, 0, sizeof ls.shapeSeen); memset(ls.fpBy, 0, sizeof ls.fpBy);
        }
        if (pip.onFrames) {
            Log("pip-boy light: on %ld frames of the last %.0f (%ld in third person: the game's place, on the body), position %.0f %.0f %.0f, offset from the eye %.1f (the game has it %.1f from the eye), taken as %s radius %.0f%s, source radius %.1f; rays excluded: player instances %ld; %.4f ms a frame on the CPU",
                pip.onFrames, fr, pip.thirdFrames, pip.lastPos[0], pip.lastPos[1], pip.lastPos[2], pip.lastOffset, pip.lastGame, pip.torch ? "a flashlight (cone)" : pip.spotFrames ? "spot" : "point", pip.lastRadius, pip.torch ? "" : pip.spotFrames ? " (the game's cone, without its projected pattern)" : " (without the game's projected pattern)", pip.p.size, g_pipTaggedLast, pip.ms / pip.onFrames);
            if (pip.spotFrames && !pip.torch) Log("pip-boy light: the headlamp as handed over: %.0f degrees off the view direction, cone %.0f degrees to each side, exponent %.2f, strength %.3f %.3f %.3f, falloff %.3f %.3f %.3f", acosf((std::max)(-1.f, (std::min)(1.f, pip.spotTurn))) * 57.29578f, acosf((std::max)(-1.f, (std::min)(1.f, pip.spot.cosOuter))) * 57.29578f, pip.spot.exponent, pip.spot.color[0], pip.spot.color[1], pip.spot.color[2], pip.spot.atten[0], pip.spot.atten[1], pip.spot.atten[2]);
            pip.onFrames = pip.spotFrames = pip.thirdFrames = 0; pip.ms = 0; }
        if (LightClassWanted()) Log("lamps: classes a frame: %.1f fixture, %.1f effect, %.1f fill, %.1f unknown; F4RHI_LIGHTFILL=%d acted on %.1f fills a frame (%s); %.1f lights a frame have a glowing shape near and stop their rays past it (F4RHI_LIGHTSHADOWS_SHADE=%.0f); %zu glowing shapes in the scene, %zu lights remembered",
            ls.classSum[1] / fr, ls.classSum[2] / fr, ls.classSum[3] / fr, ls.classSum[0] / fr, lcls.fill, ls.fillActed / fr, lcls.fill == 1 ? "lit, not shadowed" : lcls.fill == 2 ? "dimmed" : lcls.fill == 3 ? "removed" : lcls.fill == 4 ? "shadowed softly" : "nothing done", ls.skipSum / fr, lcls.shade, lcls.glow.size(), lcls.cache.size());
        for (long& v : ls.classSum) v = 0; ls.fillActed = 0; ls.skipSum = 0;
        ls.taken = ls.shadowTaken = 0; for (long& d : ls.declined) d = 0; ls.mostCell = 0; ls.estimateFrames = 0; ls.fpFrames = 0; ls.ms = 0;
    }
    return 1;
}
// ---------------------------------------------------------------------------------------------------------------------
// Ray-traced ambient occlusion (check R5). The game's ambient light is drawn on its own (DeferredLightsImpl keeps it out of
// the sun's draw while this is on) into the scratch targets, and added to the light targets multiplied by the traced
// occlusion, averaged over 4x4 pixels of like depth. Direct light is not touched (the game's own SSAO darkens everything).
// stage 0: is it on? stage 1, before the ambient passes: trace, switch to the scratch targets. stage 2, after them: add.
// ---------------------------------------------------------------------------------------------------------------------
#include "out/ao_ps.h"
struct AmbientOcclusion {
    bool tried = false, ok = false, active = false, gi = false;   // gi: this frame's ambient is replaced by the traced indirect light (F4RHI_GI), not multiplied by occlusion
    ComPtr<ID3D12PipelineState> pso; ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D11Texture2D> ao11; ComPtr<ID3D12Resource> ao12; ComPtr<ID3D11ShaderResourceView> aoSrv, depthSrv;
    ComPtr<ID3D11PixelShader> psAdd; UINT width = 0, height = 0;
    ID3D11RenderTargetView* saved[2] = {}; ID3D11DepthStencilView* savedDs = nullptr;
    double ms = 0; long frames = 0;
};
static AmbientOcclusion ao;
// The game asks for its lamps (F4RHI_LightShadows) only when it has one to draw (the counts at +0x148 and +0x14c of the scene it draws, 0x1467231b0): whether it will this frame
static bool GameLamps() { __try { const char* const s = *reinterpret_cast<const char* const*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + RVA(0x67231b0)); return !s || *reinterpret_cast<const UINT*>(s + 0x148) || *reinterpret_cast<const UINT*>(s + 0x14c); } __except (EXCEPTION_EXECUTE_HANDLER) { return true; } }
__declspec(dllexport) int __cdecl F4RHI_Ambient(int stage, void* rendererData, void* renderTargetManager, int secondTarget)
{
    const bool gi = (RtNextFlags() & 2) != 0;   // F4RHI_GI=1: the ambient is replaced by traced indirect light (the rhi\rt passes) instead of being multiplied by traced occlusion
    const bool reflect = (RtNextFlags() & 16) != 0;   // F4RHI_RTREFLECT=1: this is also where the traced reflections join the light targets
    if (!Bridged() || dv.failed || !(g_ambientOcclusion.load(std::memory_order_relaxed) || gi || reflect)) return 0;
    if (stage == 0) return 1;
    if (!rendererData || !renderTargetManager) return 0;
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    const UINT* rtIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds);
    UINT a = rtIds[33], b = rtIds[34];
    if (stage == 1) {
        if (ao.active) return 0;
        const UINT* dsIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kDepthStencilTargetIds);
        UINT ds = dsIds[game::DS_MAIN];
        if (reflect) {   // (the ambient itself is not touched by them: with nothing else on, the game draws it as it is)
            if (RtNextRun(rd, rtIds, dsIds) & 16) ReflectCompose(rd, rtIds, secondTarget);
            if (!gi && !g_ambientOcclusion.load(std::memory_order_relaxed)) return 0;
        }
        RayViewArgs ray = {}; ray.fromGame = true; ray.depthMin = GameDepthMin(); ray.bias = 1.0f;
        CameraRead cam = {}; CameraPick pick = {};
        if (!(ds < 13 && a < 101 && rd->depthStencilTargets[ds].texture && rd->renderTargets[a].rtView && rd->renderTargets[a].texture &&
              ReadCameraCache(&cam, &pick) && ClipToWorld(cam.viewProj, cam.viewDir, ray.clipToWorld, nullptr))) return 0;
        memcpy(ray.posAdjust, cam.posAdjust, sizeof ray.posAdjust); memcpy(g_cameraPos, cam.posAdjust, sizeof g_cameraPos);
        ID3D11Texture2D* depth = rd->depthStencilTargets[ds].texture;
        if (!DepthViewPrepare(depth, rd->renderTargets[a].texture, true) || !LocalLightsReady(rd->renderTargets[a].texture)) return 0;
        if (ll.width != dv.width || ll.height != dv.height) return 0;
        const bool giNow = gi && (RtNextRun(rd, rtIds, dsIds) & 2) != 0;   // (already run this frame when the sun's soft mask came first)
        if (!giNow && !g_ambientOcclusion.load(std::memory_order_relaxed)) return 0;   // no traced light this frame and occlusion not asked for: the game's ambient as it is
        ao.gi = giNow;
        if (!giNow) {
        HRESULT hr = S_OK; int step = 0;
        if (!ao.tried) {
            ao.tried = true; ComPtr<ID3DBlob> ps, err;
            D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {};
            p.pRootSignature = scene.root.Get(); p.VS = { kRayViewVs, sizeof kRayViewVs }; p.PS = { kAoPs, sizeof kAoPs };
            p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; p.SampleMask = ~0u;
            p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; p.NumRenderTargets = 1; p.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM; p.SampleDesc.Count = 1;
            // the add pass: the scratch picture times the occlusion, averaged over the 4x4 pixels of the trace's pattern whose depth is like this pixel's
            static const char kAdd[] =
                "Texture2D<float4> a : register(t0); Texture2D<float4> b : register(t1); Texture2D<float4> o : register(t2); Texture2D<float> z : register(t3);\n"
                "cbuffer c : register(b0) { uint bit; uint debug; }\n"
                "struct O { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
                "O ps(float4 pos : SV_Position) { int3 p = int3(pos.xy, 0); float zc = 1.0001 - z.Load(p); float sum = 0, n = 0;\n"
                "  for (int y = -2; y < 2; ++y) for (int x = -2; x < 2; ++x) { int3 q = p + int3(x, y, 0); float zq = 1.0001 - z.Load(q);\n"
                "    float w = abs(zq / zc - 1) < 0.03 ? 1 : 0; sum += o.Load(q).r * w; n += w; }\n"
                "  float v = n > 0 ? sum / n : o.Load(p).r;\n"
                "  O r; r.a = a.Load(p) * v; r.b = b.Load(p) * v; if (debug) { r.a = float4(v, v, v, 0) * 0.3; r.b = 0; } return r; }\n";
            do {
                step = 1; if (!RayViewReady()) { hr = E_FAIL; break; }
                step = 2; if (FAILED(hr = g.device12->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&ao.pso)))) break;
                step = 3; D3D12_DESCRIPTOR_HEAP_DESC h = {}; h.NumDescriptors = 1; h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; if (FAILED(hr = g.device12->CreateDescriptorHeap(&h, IID_PPV_ARGS(&ao.rtvHeap)))) break;
                step = 4; if (FAILED(hr = D3DCompile(kAdd, sizeof kAdd - 1, "aoadd", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &err))) break;
                step = 5; if (FAILED(hr = g.device11->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ao.psAdd))) break;
                ao.ok = true;
            } while (false);
            Log("ambient occlusion: pipeline -> 0x%08lx (step %d) %s", hr, step, err ? (const char*)err->GetBufferPointer() : "");
        }
        if (!ao.ok) return 0;
        if (ao.width != dv.width || ao.height != dv.height) {
            WaitForD3D12(dv.lastSubmitted);
            ao.ao11.Reset(); ao.ao12.Reset(); ao.aoSrv.Reset(); ao.depthSrv.Reset();
            D3D11_TEXTURE2D_DESC s = {}; s.Width = dv.width; s.Height = dv.height; s.MipLevels = 1; s.ArraySize = 1; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_DEFAULT;
            s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE; s.Format = DXGI_FORMAT_R8G8B8A8_UNORM; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(hr = ShareAs(s, ao.ao11, ao.ao12)) || FAILED(hr = g.device11->CreateShaderResourceView(ao.ao11.Get(), nullptr, &ao.aoSrv)) ||
                FAILED(hr = g.device11->CreateShaderResourceView(dv.depth11.Get(), nullptr, &ao.depthSrv))) { Log("ambient occlusion: textures -> 0x%08lx", hr); ao.ok = false; return 0; }
            g.device12->CreateRenderTargetView(ao.ao12.Get(), nullptr, ao.rtvHeap->GetCPUDescriptorHandleForHeapStart());
            ao.width = dv.width; ao.height = dv.height;
        }
        static float radius = -1, power = 1.5f; static UINT rays = 6, cull = 0x10;   // cull: ray flags, 0x10 skips triangles facing away from the ray, 0x20 those facing it
        if (radius < 0) { char e[32]; radius = GetEnvironmentVariableA("F4RHI_AORADIUS", e, sizeof e) ? (float)atof(e) : 200.0f;
            if (GetEnvironmentVariableA("F4RHI_AORAYS", e, sizeof e)) rays = (UINT)atoi(e); if (rays < 1 || rays > 64) rays = 6;
            if (GetEnvironmentVariableA("F4RHI_AOPOWER", e, sizeof e)) power = (float)atof(e); if (GetEnvironmentVariableA("F4RHI_AOCULL", e, sizeof e)) cull = e[0] == '0' ? 0u : e[0] == '2' ? 0x20u : 0x10u;
            Log("ambient occlusion: %u rays a pixel, %.0f units long, power %.2f", rays, radius, power); }
        double t0 = NowMs();
        float c[24]; memcpy(c, ray.clipToWorld, 64); c[16] = (float)RenderW(); c[17] = (float)RenderH(); memcpy(&c[18], &rays, 4); c[19] = ray.bias;
        c[20] = radius; c[21] = power; memcpy(&c[22], &cull, 4); c[23] = ray.depthMin;
        if (!TracePass(depth, ray, ao.pso.Get(), ao.ao12.Get(), ao.rtvHeap->GetCPUDescriptorHandleForHeapStart(), c, "ambient occlusion")) return 0;
        ao.ms += NowMs() - t0;
        if (++ao.frames % 600 == 30) { Log("ambient occlusion: trace pass %.2f ms a frame (%ld frames)", ao.ms / (ao.frames < 600 ? 30 : 600), ao.frames); ao.ms = 0; }
        }
        ID3D11RenderTargetView* now[2] = {}; ID3D11DepthStencilView* dsv = nullptr;
        g.context11->OMGetRenderTargets(2, now, &dsv);
        bool expected = now[0] && now[0] == rd->renderTargets[a].rtView && (!now[1] || (secondTarget && b < 101 && now[1] == rd->renderTargets[b].rtView));
        if (!expected) {
            static int said = 0; if (said++ < 3) Log("ambient occlusion: the light targets are not the ones bound (%p %p); ambient drawn as it was", now[0], now[1]);
            for (auto* v : now) if (v) v->Release(); if (dsv) dsv->Release(); return 0;
        }
        const float zero[4] = { 0, 0, 0, 0 };
        g.context11->ClearRenderTargetView(ll.scratchRtv[0].Get(), zero); if (now[1]) g.context11->ClearRenderTargetView(ll.scratchRtv[1].Get(), zero);
        ID3D11RenderTargetView* to[2] = { ll.scratchRtv[0].Get(), now[1] ? ll.scratchRtv[1].Get() : nullptr };
        g.context11->OMSetRenderTargets(now[1] ? 2 : 1, to, dsv);
        PointLightTargets(true, rd, a, b, now[1] != nullptr); ao.saved[0] = now[0]; ao.saved[1] = now[1]; ao.savedDs = dsv; ao.active = true;
        return 1;
    }
    if (stage == 2) {
        if (!ao.active) return 0;
        int targets = ao.saved[1] ? 2 : 1; PointLightTargets(false);
        static const bool debugViewAo = EnvIs("F4RHI_AODEBUG", "1");
        {   // did the game keep drawing into the scratch targets, or bind its own again?
            ID3D11RenderTargetView* now[2] = {}; g.context11->OMGetRenderTargets(2, now, nullptr);
            static long kept = 0, rebound = 0; (now[0] == ll.scratchRtv[0].Get() ? kept : rebound)++;
            if ((kept + rebound) % 600 == 60) Log("ambient occlusion: ambient drawn into the scratch targets %ld times, into the game's own %ld times", kept, rebound);
            for (auto* v : now) if (v) v->Release();
        }
        {
            ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)ll.width, (float)ll.height, 0, 1 };
            ID3D11ShaderResourceView* sr[4] = { ll.scratchSrv[0].Get(), targets == 2 ? ll.scratchSrv[1].Get() : nullptr, ao.aoSrv.Get(), ao.depthSrv.Get() }; const float factor[4] = { 1, 1, 1, 1 };
            static const UINT debugView = EnvIs("F4RHI_AODEBUG", "1") ? 1u : 0u; UINT bits[4] = { 0, debugView, 0, 0 }; ID3D11Buffer* cb = ll.cb.Get();
            if (ao.gi) { sr[2] = rn.giSrv.Get(); sr[3] = nullptr; bits[1] = rn.debugGi ? 1u : 0u; memcpy(&bits[2], &rn.blend, 4); bits[3] = RrActive() ? 1u : 0u /* F4RHI_DLSS_RR hunk 5: `raw` */; }   // the traced indirect light in the ambient's place
            c->UpdateSubresource(cb, 0, nullptr, bits, 0, 0);
            c->OMSetRenderTargets((UINT)targets, ao.saved, nullptr); c->OMSetBlendState(ll.add.Get(), factor, ~0u);
            c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(ao.gi ? rn.psAddGi.Get() : ao.psAdd.Get(), nullptr, 0); c->PSSetShaderResources(0, 4, sr); c->PSSetConstantBuffers(0, 1, &cb); c->Draw(3, 0);
            ComPtr<ID3D11CommandList> cl;
            g.context11->OMSetRenderTargets((UINT)targets, ao.saved, ao.savedDs);
            if (SUCCEEDED(c->FinishCommandList(FALSE, &cl))) g.context11->ExecuteCommandList(cl.Get(), TRUE);
        }
        if (debugViewAo && !ao.gi && ao.frames % 300 == 299) { static int n = 0; SaveShot(n++, (UINT64)ao.frames, ao.ao11.Get(), "ao"); }   // the raw traced picture
        for (auto*& v : ao.saved) if (v) { v->Release(); v = nullptr; }
        if (ao.savedDs) { ao.savedDs->Release(); ao.savedDs = nullptr; }
        ao.active = false;
        if (armlight::Lit() && !GameLamps()) { F4RHI_LightShadows(0, nullptr, 0, rendererData, renderTargetManager, secondTarget); F4RHI_LightShadows(2, nullptr, 0, rendererData, renderTargetManager, secondTarget); }   // the light the character carries, where no lamp of the game's burns
        return 1;
    }
    return 0;
}

#include "camera/fov.inl"        // F4RHI_FOV_FIRST, F4RHI_FOV_THIRD
#include "camera/bumps.inl"      // F4RHI_SPRINTCAM
#include "gamefix/stuck.inl"     // F4RHI_STUCKFIX
#include "gamefix/twice.inl"     // F4RHI_TWICEFIX
#include "gamefix/walk.inl"      // F4RHI_WALKFIX
#include "out/cut_depth_ps.h"
#include "out/cut_depth_obj_ps.h"
#include "classic/cutaway.inl"   // the classic mode: what is cut open between the camera and the player
#include "classic/objects_gpu.inl"   // ... by placed objects ("classic cut 5")
#include "camera/path.inl"       // F4RHI_PATH, F4RHI_COUNTER: a recorded walk for comparison films
#include "classic/camera.inl"    // the classic mode: its camera, mouse and ears
#include "classic/visibility.inl" // ... what the game leaves out because its own camera could not see it
#include "gamefix/tpose.inl"     // F4RHI_TPOSEFIX
#include "camera/doorstep.inl"  // F4RHI_DOORSTEP
#include "gamefix/reload.inl"    // F4RHI_RELOADFIX (enters a function as the file above does)
#include "materials/metal.inl"    // which materials are metal (F4RHI_METAL)
#include "classic/cutobj.inl"    // ... which placed object every drawn triangle belongs to
#include "classic/world.inl"     // ... the floors, ceilings and hexes round the player, and what is cut away
#include "grass/far_grass.inl"   // grass beyond the loaded cells (F4RHI_GRASS_FAR, F4RHI_GRASS_BUILD)
#include "sun/godrays.inl"   // sun shafts without the cascades (F4RHI_GODRAYS): F4RHI_SunGodrays, GodraysOn

// ---------------------------------------------------------------------------------------------------------------------
// DLSS (checks D1 to D3): one evaluate on the game's Direct3D 11 device, in place of the game's temporal anti-aliasing.
// The caller gives the jittered colour, the depth, the motion vectors and where the result goes. Jitter is in pixels of
// the input; mvScale turns a motion value into pixels of the input (current position minus previous position must come
// out negative-to-positive the way DLSS wants: value * scale = where the pixel was, relative to where it is).
// DLSS changes the context's state, and the game caches what it has set, so the state is saved before and put back after.
// flags: bit 0 the colour is HDR, bit 1 motion vectors include the jitter, bit 2 depth is inverted, bit 3 automatic exposure,
// bit 4 the motion vectors are at the render size (one per input pixel, in the same rectangle as the colour) and not at the output size.
// Returns 1 when the picture was written to `output`.
// ---------------------------------------------------------------------------------------------------------------------
// What the context had set, taken before a call that changes it behind the game's back and put back after. (Swapping the
// whole context state with SwapDeviceContextState crashed the game inside d3d11.dll as a save finished loading.)
struct ContextState11 {
    ID3D11DeviceContext* c; ID3D11RenderTargetView* rtv[8] = {}; ID3D11DepthStencilView* dsv = nullptr; ID3D11BlendState* blend = nullptr; float factor[4]; UINT mask = 0;
    ID3D11DepthStencilState* dss = nullptr; UINT stencilRef = 0; ID3D11RasterizerState* rs = nullptr; D3D11_VIEWPORT vp[4]; UINT vpCount = 4; D3D11_RECT sc[4]; UINT scCount = 4;
    ID3D11InputLayout* layout = nullptr; D3D11_PRIMITIVE_TOPOLOGY topology; ID3D11Buffer* vb[4] = {}; UINT vbStride[4], vbOffset[4]; ID3D11Buffer* ib = nullptr; DXGI_FORMAT ibFormat; UINT ibOffset = 0;
    ID3D11VertexShader* vs = nullptr; ID3D11PixelShader* ps = nullptr; ID3D11ComputeShader* cs = nullptr; ID3D11GeometryShader* gs = nullptr; ID3D11HullShader* hs = nullptr; ID3D11DomainShader* dsh = nullptr;
    ID3D11ShaderResourceView* psSrv[16] = {}; ID3D11SamplerState* psSamp[16] = {}; ID3D11Buffer* psCb[14] = {}; ID3D11Buffer* vsCb[14] = {};
    ID3D11ShaderResourceView* vsSrv[4] = {}; ID3D11ShaderResourceView* csSrv[16] = {}; ID3D11UnorderedAccessView* csUav[8] = {}; ID3D11Buffer* csCb[14] = {}; ID3D11SamplerState* csSamp[16] = {};
    explicit ContextState11(ID3D11DeviceContext* context) : c(context) {
        c->OMGetRenderTargets(8, rtv, &dsv); c->OMGetBlendState(&blend, factor, &mask); c->OMGetDepthStencilState(&dss, &stencilRef);
        c->RSGetState(&rs); c->RSGetViewports(&vpCount, vp); c->RSGetScissorRects(&scCount, sc);
        c->IAGetInputLayout(&layout); c->IAGetPrimitiveTopology(&topology); c->IAGetVertexBuffers(0, 4, vb, vbStride, vbOffset); c->IAGetIndexBuffer(&ib, &ibFormat, &ibOffset);
        c->VSGetShader(&vs, nullptr, nullptr); c->PSGetShader(&ps, nullptr, nullptr); c->CSGetShader(&cs, nullptr, nullptr); c->GSGetShader(&gs, nullptr, nullptr); c->HSGetShader(&hs, nullptr, nullptr); c->DSGetShader(&dsh, nullptr, nullptr);
        c->PSGetShaderResources(0, 16, psSrv); c->PSGetSamplers(0, 16, psSamp); c->PSGetConstantBuffers(0, 14, psCb); c->VSGetConstantBuffers(0, 14, vsCb); c->VSGetShaderResources(0, 4, vsSrv);
        c->CSGetShaderResources(0, 16, csSrv); c->CSGetUnorderedAccessViews(0, 8, csUav); c->CSGetConstantBuffers(0, 14, csCb); c->CSGetSamplers(0, 16, csSamp);
    }
    ~ContextState11() {
        c->CSSetShader(cs, nullptr, 0); c->CSSetUnorderedAccessViews(0, 8, csUav, nullptr); c->CSSetShaderResources(0, 16, csSrv); c->CSSetConstantBuffers(0, 14, csCb); c->CSSetSamplers(0, 16, csSamp);
        c->OMSetRenderTargets(8, rtv, dsv); c->OMSetBlendState(blend, factor, mask); c->OMSetDepthStencilState(dss, stencilRef);
        c->RSSetState(rs); c->RSSetViewports(vpCount, vp); c->RSSetScissorRects(scCount, sc);
        c->IASetInputLayout(layout); c->IASetPrimitiveTopology(topology); c->IASetVertexBuffers(0, 4, vb, vbStride, vbOffset); c->IASetIndexBuffer(ib, ibFormat, ibOffset);
        c->VSSetShader(vs, nullptr, 0); c->PSSetShader(ps, nullptr, 0); c->GSSetShader(gs, nullptr, 0); c->HSSetShader(hs, nullptr, 0); c->DSSetShader(dsh, nullptr, 0);
        c->PSSetShaderResources(0, 16, psSrv); c->PSSetSamplers(0, 16, psSamp); c->PSSetConstantBuffers(0, 14, psCb); c->VSSetConstantBuffers(0, 14, vsCb); c->VSSetShaderResources(0, 4, vsSrv);
        auto drop = [](IUnknown* p) { if (p) p->Release(); };
        for (auto* p : rtv) drop(p); drop(dsv); drop(blend); drop(dss); drop(rs); drop(layout); for (auto* p : vb) drop(p); drop(ib); drop(vs); drop(ps); drop(cs); drop(gs); drop(hs); drop(dsh);
        for (auto* p : psSrv) drop(p); for (auto* p : psSamp) drop(p); for (auto* p : psCb) drop(p); for (auto* p : vsCb) drop(p); for (auto* p : vsSrv) drop(p);
        for (auto* p : csSrv) drop(p); for (auto* p : csUav) drop(p); for (auto* p : csCb) drop(p); for (auto* p : csSamp) drop(p);
    }
};
#include "classic/ground.inl"    // the classic mode: lines on the ground
extern "C++" { namespace outline { static bool Lit(UINT handle, unsigned ink, float lit); } }   // classic/outline.inl, for look.inl
#include "classic/hexmove.inl"   // ... the arrow, and who walks where
#include "gamefix/landed.inl"    // F4RHI_LANDFIX (faults of the original game; it uses how the file above holds on to people)
#include "classic/floattext.inl" // ... what people say, over their heads; small lines at the lower left
#include "classic/bar.inl"       // ... the interface bar at the bottom
#include "classic/tint.inl"
#include "classic/armlight.inl"  // ... the light the character carries indoors
#include "classic/aimed.inl"     // ... the aimed shot: a target's body parts, their chances, the choice
extern "C++" { namespace aimed { static void Outline(void* const* actors, int n, unsigned seen = ~0u); } }
#include "classic/outline.inl"   // ... a red line round those who are being fought
#include "classic/combat_engine.inl" // ... the turn-based combat: what it needs of the game
#include "classic/turns.h"
#include "classic/combat_hits.inl"
#include "classic/combat_show.inl"
#include "classic/combat_cross.inl"
#include "classic/combat_move_stub.inl" // (until hexmove is merged)
#include "classic/combat.inl"    // ... and its turns
#include "classic/persons.inl"  // ... what hangs on people is cut as they are
#include "classic/sections_who.inl"
#include "classic/objects.inl"    // ... the cutaway by placed objects: its three parts put together
// >>> F4RHI_HDR hunk 4 of 6: HDR display output: the swap chain's encoding pass, the replacements of the game's tone-map and colour-table shaders, screenshots
#include "hdr/hdr_out.inl"
// <<< F4RHI_HDR
struct F4RHI_DlssArgs {
    ID3D11Texture2D* color; ID3D11Texture2D* depth; ID3D11Texture2D* motion; ID3D11Texture2D* output;
    float jitterX, jitterY, mvScaleX, mvScaleY; int reset; int flags; unsigned renderWidth, renderHeight;   // render size 0: the whole colour texture
};
static struct {
    NVSDK_NGX_Handle* handle; UINT inW, inH, outW, outH; int flags; bool failed;
    ComPtr<ID3DDeviceContextState> state; ComPtr<ID3D11DeviceContext1> context1; long frames; double ms; ComPtr<ID3D11Texture2D> writable; DXGI_FORMAT writableFor; UINT64 last12;   // last12: fence value of the last list DlssNative gave the queue
} g_dlssRun;
// >>> F4RHI_DLSS_RR hunk 6 of 8 (docs/port/dlss_rr.md): Ray Reconstruction in the upscaler's slot.
// The frame's G-buffer and camera, noted by F4RHI_DlssGame just before it calls F4RHI_Dlss (the guides are made from
// the game's own targets 26, 27 and 30 as they stand at that moment; the game's temporal pass reads 30 and 32 there
// too, so they have not been reused yet - to be confirmed by the first in-game run, see the log line below).
static struct RrFrame { bool valid = false; ID3D11Texture2D* albedo = nullptr; ID3D11Texture2D* normal = nullptr; ID3D11Texture2D* material = nullptr; f4rr::GuideSources camera; bool haveView = false; float worldToView[16] = {}, viewToClip[16] = {}; long frames = 0, failed = 0; double ms = 0; bool live = false; } g_rrFrame;
static void RrCollect(const game::RendererData* rd, const UINT* rtIds)
{
    g_rrFrame.valid = false;
    const UINT al = rtIds[26], no = rtIds[game::RT_NORMALS], ma = rtIds[30];
    if (al >= 101 || no >= 101 || ma >= 101) return;
    g_rrFrame.albedo = rd->renderTargets[al].texture; g_rrFrame.normal = rd->renderTargets[no].texture; g_rrFrame.material = rd->renderTargets[ma].texture;
    if (!g_rrFrame.albedo || !g_rrFrame.normal || !g_rrFrame.material) return;
    f4rr::GuideSources& s = g_rrFrame.camera; s = f4rr::GuideSources(); g_rrFrame.haveView = false;
    CameraRead cam = {}; CameraPick pick = {}; CameraMore more = {}; float clipToWorld[16];
    if (ReadCameraCache(&cam, &pick)) {   // the same reading RtNextRun makes (matrix reading 1: as stored, for column vectors; 2: transposed)
        const int reading = ClipToWorld(cam.viewProj, cam.viewDir, clipToWorld, nullptr);
        if (reading && ReadCameraMore(pick.picked, &more)) {
            memcpy(s.clipToWorld, clipToWorld, 64);
            for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) s.viewToWorld[r * 4 + k] = reading == 1 ? more.viewMat[k * 4 + r] : more.viewMat[r * 4 + k];
            s.viewToWorld[15] = 1;
            const float* m = clipToWorld; const float w = fabsf(m[14]) > 1e-20f ? m[14] : 1.0f; s.cameraPos[0] = m[2] / w; s.cameraPos[1] = m[6] / w; s.cameraPos[2] = m[10] / w;
            {   // for the reflections' hit distance: the camera as the model wants it, 4 x 4 for row vectors, without the jitter. The world's own space less a fixed corner near
                // by (the scene space the rest works in moves with the camera, and the model compares this frame's matrix with last frame's).
                static double corner[3] = {}; static bool have = false; double eye[3]; double far2 = 0; for (int i = 0; i < 3; ++i) { eye[i] = (double)s.cameraPos[i] + cam.posAdjust[i]; far2 += (eye[i] - corner[i]) * (eye[i] - corner[i]); }
                if (!have || far2 > 3e4 * 3e4) { have = true; memcpy(corner, eye, sizeof eye); }
                const float* R = s.viewToWorld; float* V = g_rrFrame.worldToView; float* P = g_rrFrame.viewToClip;
                for (int i = 0; i < 3; ++i) { for (int j = 0; j < 3; ++j) V[i * 4 + j] = R[i * 4 + j]; V[i * 4 + 3] = 0; V[12 + i] = (float)-((eye[0] - corner[0]) * R[i] + (eye[1] - corner[1]) * R[4 + i] + (eye[2] - corner[2]) * R[8 + i]); } V[15] = 1;
                for (int r = 0; r < 4; ++r) { double c4[4]; for (int k = 0; k < 4; ++k) c4[k] = reading == 1 ? more.unjittered[r * 4 + k] : more.unjittered[k * 4 + r];   // clip row r of the matrix without jitter, for column vectors in scene space
                    for (int k = 0; k < 3; ++k) P[k * 4 + r] = (float)(c4[0] * R[k] + c4[1] * R[4 + k] + c4[2] * R[8 + k]);
                    P[12 + r] = (float)(c4[0] * s.cameraPos[0] + c4[1] * s.cameraPos[1] + c4[2] * s.cameraPos[2] + c4[3]); }
                g_rrFrame.haveView = true;
                static bool said = false; if (!said) { said = true; Log("DLSS Ray Reconstruction: view to clip, row vectors: %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f; view of the world: %.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f | %.1f %.1f %.1f",
                    P[0], P[1], P[2], P[3], P[4], P[5], P[6], P[7], P[8], P[9], P[10], P[11], P[12], P[13], P[14], P[15], V[0], V[1], V[2], V[4], V[5], V[6], V[8], V[9], V[10], V[12], V[13], V[14]); }
            }
            s.haveCamera = true; { float w4[4]; s.water = WaterLook(w4) && !EnvIs("F4RHI_WATER_GUIDES", "0"); } memcpy(s.metal, metal::knobs, sizeof s.metal);
        }
    }
    g_rrFrame.valid = true;
}
// F4RHI_DLSS_RR_DUMP=1 (a diagnostic, off by default): at each "shot NAME" of the console list, once a name, what Ray
// Reconstruction was given and what it wrote on one and the same frame go to f4rhi_shots\rrdump_NAME_<what>.raw
// (24 bytes of header: "F4RD", width, height, DXGI format, bytes a row, rows; then the rows): the game's tone-mapped
// colour, that colour in linear light (the model's input), the three guides, depth, motion vectors and the model's
// output in linear light. One wait for the graphics card a dump: never in a timing run.
static void RrDump(const char* name, const f4dlss::Inputs& in, ID3D12Resource* color, ID3D12Resource* depth, ID3D12Resource* motion, const std::function<bool()>& begin, const std::function<bool()>& run, UINT64* last12)
{
    struct Item { ID3D12Resource* r; D3D12_RESOURCE_STATES state; const char* tag; ComPtr<ID3D12Resource> buf; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT rows; UINT64 rowBytes, total; };
    const D3D12_RESOURCE_STATES npr = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    Item items[] = { { color, D3D12_RESOURCE_STATE_COMMON, "colour" }, { in.hdr ? nullptr : g_rr.LinearColour(), npr, "linear_in" }, { in.hdr ? in.output : g_rr.LinearOutput(), in.hdr ? D3D12_RESOURCE_STATE_COMMON : npr, "linear_out" }, { g_rr.DiffuseAlbedo(), npr, "diffuse" },
        { g_rr.SpecularAlbedo(), npr, "specular" }, { g_rr.NormalRoughness(), npr, "normal" }, { depth, D3D12_RESOURCE_STATE_COMMON, "depth" }, { motion, D3D12_RESOURCE_STATE_COMMON, "motion" } };
    if (!begin()) return;
    for (Item& i : items) { if (!i.r) continue;
        const D3D12_RESOURCE_DESC d = i.r->GetDesc(); g.device12->GetCopyableFootprints(&d, 0, 1, 0, &i.fp, &i.rows, &i.rowBytes, &i.total);
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bd = {}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = i.total; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g.device12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&i.buf)))) { i.buf.Reset(); continue; }
        Transition(i.r, i.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = i.buf.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = i.fp;
        D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = i.r; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex = 0;
        g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        Transition(i.r, D3D12_RESOURCE_STATE_COPY_SOURCE, i.state);
    }
    if (!run()) return;
    WaitForD3D12(*last12);
    char dir[MAX_PATH]; HMODULE self = nullptr; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&RrDump, &self);
    GetModuleFileNameA(self, dir, sizeof dir); char* slash = strrchr(dir, '\\'); if (!slash) return; strcpy_s(slash + 1, sizeof dir - (slash + 1 - dir), "f4rhi_shots"); CreateDirectoryA(dir, nullptr);
    int wrote = 0;
    for (Item& i : items) { if (!i.buf) continue;
        void* at = nullptr; if (FAILED(i.buf->Map(0, nullptr, &at)) || !at) continue;
        char path[MAX_PATH]; snprintf(path, sizeof path, "%s\\rrdump_%s_%s.raw", dir, name, i.tag);
        FILE* f = nullptr; if (!fopen_s(&f, path, "wb") && f) { const UINT head[6] = { 0x44523446u, i.fp.Footprint.Width, i.fp.Footprint.Height, (UINT)i.fp.Footprint.Format, (UINT)i.rowBytes, i.rows }; fwrite(head, sizeof head, 1, f);
            for (UINT y = 0; y < i.rows; ++y) fwrite(static_cast<const unsigned char*>(at) + (size_t)y * i.fp.Footprint.RowPitch, 1, (size_t)i.rowBytes, f); fclose(f); ++wrote; }
        i.buf->Unmap(0, nullptr);
    }
    Log("DLSS Ray Reconstruction: dump %s: %d files (render %ux%u, output %ux%u, jitter %.3f %.3f, headroom %.3f, knee %.3f, reset %d)", name, wrote, in.renderW, in.renderH, in.outW, in.outH, in.jitterX, in.jitterY, in.rrHeadroom, in.rrKnee, (int)in.reset);
}
// 1: the picture was written; 0: not this frame (the game's own picture stays); -1: Ray Reconstruction cannot run, use Super Resolution.
// begin / run: DlssNative's (a list on an allocator of the ring; hand it to the queue).
static int RrNative(const F4RHI_DlssArgs* a, const D3D11_TEXTURE2D_DESC& out, UINT inW, UINT inH, ID3D12Resource* color, ID3D12Resource* depth, ID3D12Resource* motion, ID3D12Resource* target, const std::function<bool()>& begin, const std::function<bool()>& run, UINT64* last12)
{
    if (!g_rrFrame.valid) return -1;   // called without the game's hook (the test program): nothing to make guides from
    g_rrFrame.valid = false;
    const double t0 = NowMs();
    N11_Park(g_rrFrame.albedo); N11_Park(g_rrFrame.normal); N11_Park(g_rrFrame.material);
    f4rr::GuideSources src = g_rrFrame.camera; src.albedo = N11_Resource12(g_rrFrame.albedo); src.normal = N11_Resource12(g_rrFrame.normal); src.material = N11_Resource12(g_rrFrame.material);
    src.depth = depth; src.state = D3D12_RESOURCE_STATE_COMMON;
    if (!src.albedo || !src.normal || !src.material) return -1;
    f4dlss::Inputs in; in.color = color; in.depth = depth; in.motion = motion; in.output = target; in.renderW = inW; in.renderH = inH; in.outW = out.Width; in.outH = out.Height;
    in.jitterX = a->jitterX; in.jitterY = a->jitterY; in.mvScaleX = a->mvScaleX; in.mvScaleY = a->mvScaleY; in.reset = a->reset != 0;
    in.hdr = (a->flags & 1) != 0; in.mvJittered = (a->flags & 2) != 0; in.depthInverted = (a->flags & 4) != 0; in.mvAtOutputSize = false;   // the game's motion vectors are at render size
    { static const bool headroom = EnvIs("F4RHI_DLSS_RR_HEADROOM", "1");   // F4RHI_DLSS_RR_HEADROOM=1 (code default off; on in the play configuration, options.h PlaySwitches): with HDR output the round trip below keeps values above paper white up to the display's peak (it clipped at 0.996: no highlight over 198 nits)
      if (headroom && HdrOutOn() && g_out.peak > g_out.paper) { in.rrHeadroom = (float)pow(g_out.peak / g_out.paper, 1 / 2.2); static bool said = false; if (!said) { said = true; Log("DLSS Ray Reconstruction: headroom %.3f in the linearize round trip (F4RHI_DLSS_RR_HEADROOM=1): signal up to %.0f nits kept", in.rrHeadroom, pow(0.996 * in.rrHeadroom, 2.2) * g_out.paper); } } }
    { static float knee = -2; static UINT64 kneeAt = 0; if (knee < -1.5f || g_presentIndex - kneeAt >= 30) { kneeAt = g_presentIndex; const float was = knee; char e[16]; knee = GetEnvironmentVariableA("F4RHI_DLSS_RR_KNEE", e, sizeof e) ? (float)atof(e) : -1.0f; if (knee > 1) knee = 1; if (knee < 0) knee = -1; if (knee != was && (knee >= 0 || was >= 0)) Log("DLSS Ray Reconstruction: knee %.3f in the linearize round trip (F4RHI_DLSS_RR_KNEE; 1 = the old curve x / (1 - x), 0 = a plain power curve; below 0 = not set)", knee); }   // F4RHI_DLSS_RR_KNEE=<0..1> (default unset = the old curve): how far the stand-in for "tone mapping undone" expands values near white
      in.rrKnee = knee;
      static float firefly = -1; if (firefly < 0) { char e[16]; firefly = GetEnvironmentVariableA("F4RHI_DLSS_RR_FIREFLY", e, sizeof e) ? (float)atof(e) : 0.0f; if (firefly < 0) firefly = 0; if (firefly > 0) Log("DLSS Ray Reconstruction: firefly limit %.2f on the model's input (F4RHI_DLSS_RR_FIREFLY): a pixel is at most that many times the brightest of its eight neighbours", firefly); }   // F4RHI_DLSS_RR_FIREFLY=<k> (default 0 = off)
      in.rrFirefly = firefly; in.rrHue = g_rrHue; }
    { static bool on = true; static UINT64 readAt = 0; if (!readAt || g_presentIndex - readAt >= 30) { readAt = g_presentIndex; on = !EnvIs("F4RHI_DITHER", "0"); } in.dither = on ? (HdrOutOn() ? 0.0f : 1.0f / 255) : -1.0f; }   // F4RHI_DITHER (on unless 0): no contour lines in dark smooth areas
    in.rrLinearize = !in.hdr && !EnvIs("F4RHI_DLSS_RR_RAW", "1");   // the hook sits after the game's tone mapping and the model needs linear light: f4rr undoes a display transform around it (dlss_rr.md 3.4; rr_test: 24 grey levels of error without, 1.2 with)
    if (!g_rr.Fits(in)) {
        WaitForD3D12(*last12);   // nothing in flight uses the old feature or the old guide textures
        if (!begin()) return -1;
        const int made = g_rr.EnsureFeature(g.list.Get(), in); const bool ran = run();
        if (made < 0 || !ran) { Log("DLSS Ray Reconstruction: no feature (%s); Super Resolution from here on", g_rr.Why()); g_rr.Fail(g_rr.Why()); return -1; }
        in.reset = true;
        Log("DLSS Ray Reconstruction: %ux%u -> %ux%u; guides from targets 26 / 27 / 30 (formats %d / %d / %d), camera %s; colour is %s", inW, inH, out.Width, out.Height,
            (int)src.albedo->GetDesc().Format, (int)src.normal->GetDesc().Format, (int)src.material->GetDesc().Format, src.haveCamera ? "read (normals in world space)" : "not read (normals in view space)",
            in.hdr ? "linear, before tone mapping" : in.rrLinearize ? "tone-mapped, taken to linear light and back around the model (docs/port/dlss_rr.md 3.4)" : "tone-mapped and handed over as it is (F4RHI_DLSS_RR_RAW=1)");
    }
    if (!begin()) return -1;
    if (!g_rr.Guides(g.list.Get(), src, in)) { run(); g_rr.Fail("no guide textures"); Log("DLSS Ray Reconstruction: no guide textures; Super Resolution from here on"); return -1; }
    // this frame's reflections arrive raw: how far each ray went tells the model how what is seen in a surface moves (F4RHI_RTREFLECT_HIT=0: not told; read every frame, tests)
    if (g_rrFrame.haveView && rfl.hitAt == g_presentIndex + 1 && rfl.pass.HitDistance() && !EnvIs("F4RHI_RTREFLECT_HIT", "0")) {
        in.specularHitDistance = rfl.pass.HitDistance(); in.worldToView = g_rrFrame.worldToView; in.viewToClip = g_rrFrame.viewToClip;
        static bool said = false; if (!said) { said = true; Log("DLSS Ray Reconstruction: the reflections' hit distances go to the model as well"); } }
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Transition(color, D3D12_RESOURCE_STATE_COMMON, read); Transition(depth, D3D12_RESOURCE_STATE_COMMON, read); Transition(motion, D3D12_RESOURCE_STATE_COMMON, read);
    Transition(target, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const NVSDK_NGX_Result r = g_rr.Evaluate(g.list.Get(), in);
    Transition(color, read, D3D12_RESOURCE_STATE_COMMON); Transition(depth, read, D3D12_RESOURCE_STATE_COMMON); Transition(motion, read, D3D12_RESOURCE_STATE_COMMON);
    Transition(target, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    const bool ran = run();
    if (NVSDK_NGX_FAILED(r) || !ran) {
        if (g_rrFrame.failed < 5) Log("DLSS Ray Reconstruction: evaluate failed, 0x%08x", (unsigned)r);
        if (++g_rrFrame.failed >= 5) { g_rr.Fail("evaluate failed five times"); Log("DLSS Ray Reconstruction: given up; Super Resolution from here on"); }
        return 0;
    }
    { static const bool dump = EnvIs("F4RHI_DLSS_RR_DUMP", "1"); static char dumped[64] = "";   // F4RHI_DLSS_RR_DUMP=1 (diagnostic)
      if (dump && g_shotName[0] && strcmp(dumped, g_shotName)) { strncpy_s(dumped, g_shotName, _TRUNCATE); RrDump(dumped, in, color, depth, motion, begin, run, last12); g_shotDumped = true; } }
    g_rrFrame.live = true; g_rrFrame.ms += NowMs() - t0;
    if (++g_rrFrame.frames % 600 == 30) { Log("DLSS Ray Reconstruction: %.2f ms a frame on the CPU side (%ld frames, %ld failed), jitter %.3f %.3f, feature memory %.0f MB", g_rrFrame.ms / (g_rrFrame.frames < 600 ? 30 : 600), g_rrFrame.frames, g_rrFrame.failed, a->jitterX, a->jitterY, g_rr.VramBytes() / 1048576.0); g_rrFrame.ms = 0; }
    return 1;
}
// <<< F4RHI_DLSS_RR
// Native mode: the same evaluate through NGX's Direct3D 12 interface, on a command list of our own between two of the
// layer's lists. The game's colour, depth and motion textures are "parked" (the layer leaves them in the common state
// when it closes a list), so they can be handed over as they are; the context's state is not touched.
#define UP_GLUE_RUN
#include "upscale/upscale_glue.inl"   // F4RHI_UPSCALER, second part: the start and the frame
static int DlssNative(const F4RHI_DlssArgs* a, const D3D11_TEXTURE2D_DESC& in, const D3D11_TEXTURE2D_DESC& out, UINT inW, UINT inH, int test)
{
    double t0 = NowMs(); NVSDK_NGX_Result r = NVSDK_NGX_Result_Success; HRESULT hr;
    const bool direct = (out.BindFlags & D3D11_BIND_UNORDERED_ACCESS) && (out.MiscFlags & D3D11_RESOURCE_MISC_SHARED);   // a texture of ours that NGX can write as it is (F4RHI_DLSS_HDR's): no copy of our own, nothing to copy out
    D3D11_TEXTURE2D_DESC have = {}; if (g_dlssRun.writable) g_dlssRun.writable->GetDesc(&have);
    if (direct) g_dlssRun.writable.Reset();   // (the other order's, 66 MB at 3840x2160; made again if the switch goes back)
    else if (!g_dlssRun.writable || have.Width != out.Width || have.Height != out.Height || g_dlssRun.writableFor != out.Format) { g_dlssRun.writableFor = out.Format;
        D3D11_TEXTURE2D_DESC w = {}; w.Width = out.Width; w.Height = out.Height; w.MipLevels = 1; w.ArraySize = 1; w.SampleDesc.Count = 1;
        w.Format = out.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM : out.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ? DXGI_FORMAT_B8G8R8A8_UNORM : out.Format;
        w.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; w.MiscFlags = D3D11_RESOURCE_MISC_SHARED;   // "shared": parked by the layer
        g_dlssRun.writable.Reset(); hr = g.device11->CreateTexture2D(&w, nullptr, &g_dlssRun.writable);
        if (FAILED(hr)) { Log("DLSS: no writable copy of the output (format %d), 0x%08lx", (int)out.Format, hr); return 0; }
    }
    N11_Park(a->color); N11_Park(a->depth); N11_Park(a->motion);
    ID3D12Resource* color = N11_Resource12(a->color); ID3D12Resource* depth = N11_Resource12(a->depth); ID3D12Resource* motion = N11_Resource12(a->motion); ID3D12Resource* target = N11_Resource12(direct ? a->output : g_dlssRun.writable.Get());
    if (!color || !depth || !motion || !target) return 0;
    g.context11->Flush();   // what the game has drawn so far goes to the queue first
    // The list is recorded on an allocator of DLSS's own, taken from a small ring: one whose last list the queue has
    // finished (by fence value) is reset and used; no wait for the graphics card unless all of them are still in flight.
    // (One allocator shared with the tracing passes meant waiting here, every frame, for the shadow pass's list - and
    // with it for everything the game had drawn before that.) Nothing here is written by the processor and read by the
    // card, so the order of the queue is all the ordering these lists need.
    struct Ring { ComPtr<ID3D12CommandAllocator> a[4]; UINT64 fence[4] = {}; int now = -1; int made = 0; }; static Ring ring;
    auto begin = [&]() -> bool {
        UINT64 done = g.fence12->GetCompletedValue(); int pick = -1;
        for (int i = 0; i < ring.made && pick < 0; ++i) if (ring.fence[i] <= done) pick = i;
        if (pick < 0 && ring.made < 4 && SUCCEEDED(g.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&ring.a[ring.made])))) pick = ring.made++;
        if (pick < 0) { if (!ring.made) return false; pick = 0; for (int i = 1; i < ring.made; ++i) if (ring.fence[i] < ring.fence[pick]) pick = i; WaitForD3D12(ring.fence[pick]); }
        ring.now = pick; ring.fence[pick] = ~0ull;   // in use until its list is handed to the queue
        return SUCCEEDED(ring.a[pick]->Reset()) && SUCCEEDED((subq::BeforeReset(g.list.Get()), g.list)->Reset(ring.a[pick].Get(), nullptr)); };
    auto run = [&]() -> bool { if (FAILED(hr = g.list->Close())) { Log("DLSS: list Close -> 0x%08lx", hr); return false; }
        ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists); UINT64 v = ++g.fenceValue; subq::Signal(g.queue.Get(), g.fence12.Get(), v); g_dlssRun.last12 = v; if (ring.now >= 0) ring.fence[ring.now] = v; g_gpuTime.Submitted(v); return true; };
    if (UpKind()) return UpNative(a, out, inW, inH, color, depth, motion, target, begin, run, &g_dlssRun.last12, test);   // F4RHI_UPSCALER
    // >>> F4RHI_DLSS_RR hunk 7 of 8: Ray Reconstruction takes the slot; -1 from it means Super Resolution below runs as before.
    // One of the two features is held at a time (each is several hundred megabytes at 3840x2160).
    if (RrActive()) {
        const int rr = RrNative(a, out, inW, inH, color, depth, motion, target, begin, run, &g_dlssRun.last12);
        if (rr >= 0) {
            if (g_dlssRun.handle) { NVSDK_NGX_D3D12_ReleaseFeature(g_dlssRun.handle); g_dlssRun.handle = nullptr; }   // (RrNative waited for the queue when it made its feature)
            if (FAILED(hr = g.device12->GetDeviceRemovedReason())) { Log("DLSS Ray Reconstruction: Direct3D 12 device lost, 0x%08lx", hr); g_dlssRun.failed = true; return 0; }
            if (rr == 1 && test != 2 && !direct) g.context11->CopyResource(a->output, g_dlssRun.writable.Get());
            return rr;
        }
    }
    if (g_rrFrame.live) { g_rrFrame.live = false; WaitForD3D12(g_dlssRun.last12); g_rr.Release(); }
    // <<< F4RHI_DLSS_RR
    if (!g_dlssRun.handle || g_dlssRun.inW != inW || g_dlssRun.inH != inH || g_dlssRun.outW != out.Width || g_dlssRun.outH != out.Height || g_dlssRun.flags != a->flags) {
        if (g_dlssRun.handle) { WaitForD3D12(g_dlssRun.last12); NVSDK_NGX_D3D12_ReleaseFeature(g_dlssRun.handle); g_dlssRun.handle = nullptr; }
        NVSDK_NGX_DLSS_Create_Params c = {}; c.Feature.InWidth = inW; c.Feature.InHeight = inH; c.Feature.InTargetWidth = out.Width; c.Feature.InTargetHeight = out.Height;
        float ratio = (float)inH / (float)out.Height;
        c.Feature.InPerfQualityValue = ratio > 0.99f ? NVSDK_NGX_PerfQuality_Value_DLAA : ratio > 0.62f ? NVSDK_NGX_PerfQuality_Value_MaxQuality :
                                       ratio > 0.54f ? NVSDK_NGX_PerfQuality_Value_Balanced : NVSDK_NGX_PerfQuality_Value_MaxPerf;
        c.InFeatureCreateFlags = ((a->flags & 1) ? NVSDK_NGX_DLSS_Feature_Flags_IsHDR : 0) | ((a->flags & 2) ? NVSDK_NGX_DLSS_Feature_Flags_MVJittered : 0) |
                                 ((a->flags & 4) ? NVSDK_NGX_DLSS_Feature_Flags_DepthInverted : 0) | ((a->flags & 8) ? NVSDK_NGX_DLSS_Feature_Flags_AutoExposure : 0) |
                                 ((a->flags & 16) ? NVSDK_NGX_DLSS_Feature_Flags_MVLowRes : 0);
        if (!begin()) { Log("DLSS: no command allocator"); g_dlssRun.failed = true; return 0; }
        r = NGX_D3D12_CREATE_DLSS_EXT(g.list.Get(), 1, 1, &g_dlssRun.handle, g_ngx, &c); bool ran = run();
        { const int q = c.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_DLAA ? 0 : c.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_MaxQuality ? 1 : c.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_Balanced ? 2 : 3;
          static const char* const names[] = { "DLAA", "quality", "balanced", "performance" };
          Log("DLSS (Direct3D 12): feature %ux%u -> %ux%u, mode %s, model preset %c (- is NGX's default), flags 0x%x, colour format %d, output format %d: 0x%08x", inW, inH, out.Width, out.Height, names[q], g_dlssPreset[q], c.InFeatureCreateFlags, (int)in.Format, (int)out.Format, (unsigned)r); }
        g_dlssRun.inW = inW; g_dlssRun.inH = inH; g_dlssRun.outW = out.Width; g_dlssRun.outH = out.Height; g_dlssRun.flags = a->flags;
        if (NVSDK_NGX_FAILED(r) || !ran) { g_dlssRun.handle = nullptr; g_dlssRun.failed = true; return 0; }
    }
    if (!begin()) { Log("DLSS: no command allocator"); g_dlssRun.failed = true; return 0; }
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Transition(color, D3D12_RESOURCE_STATE_COMMON, read); Transition(depth, D3D12_RESOURCE_STATE_COMMON, read); Transition(motion, D3D12_RESOURCE_STATE_COMMON, read);
    Transition(target, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    NVSDK_NGX_D3D12_DLSS_Eval_Params e = {}; e.Feature.pInColor = color; e.Feature.pInOutput = target; e.pInDepth = depth; e.pInMotionVectors = motion;
    e.InJitterOffsetX = a->jitterX; e.InJitterOffsetY = a->jitterY; e.InRenderSubrectDimensions.Width = inW; e.InRenderSubrectDimensions.Height = inH;
    e.InReset = a->reset; e.InMVScaleX = a->mvScaleX; e.InMVScaleY = a->mvScaleY;
    g_gpuTime.Begin(g.list.Get(), "dlss"); r = NGX_D3D12_EVALUATE_DLSS_EXT(g.list.Get(), g_dlssRun.handle, g_ngx, &e); g_gpuTime.End(g.list.Get(), "dlss");
    Transition(color, read, D3D12_RESOURCE_STATE_COMMON); Transition(depth, read, D3D12_RESOURCE_STATE_COMMON); Transition(motion, read, D3D12_RESOURCE_STATE_COMMON);
    Transition(target, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    g_gpuTime.Resolve(g.list.Get());
    bool ran = run();
    if (NVSDK_NGX_FAILED(r)) { static int said = 0; if (said++ < 5) Log("DLSS: evaluate failed, 0x%08x", (unsigned)r); }
    if (ran && FAILED(hr = g.device12->GetDeviceRemovedReason())) { Log("DLSS: Direct3D 12 device lost, 0x%08lx", hr); g_dlssRun.failed = true; return 0; }
    if (ran && NVSDK_NGX_SUCCEED(r) && test != 2 && !direct) g.context11->CopyResource(a->output, g_dlssRun.writable.Get());
    g_dlssRun.ms += NowMs() - t0;
    if (++g_dlssRun.frames % 600 == 30) { Log("DLSS: %.2f ms a frame on the CPU side (%ld frames), jitter %.3f %.3f", g_dlssRun.ms / (g_dlssRun.frames < 600 ? 30 : 600), g_dlssRun.frames, a->jitterX, a->jitterY); g_dlssRun.ms = 0; }
    return ran && NVSDK_NGX_SUCCEED(r) ? 1 : 0;
}
__declspec(dllexport) int __cdecl F4RHI_Dlss(const F4RHI_DlssArgs* a)
{
    if (!g_dlss || (!g_ngx && !UpKind()) || !a || !a->color || !a->depth || !a->motion || !a->output || !g.device11 || !g.context11 || g_dlssRun.failed) return 0;
    D3D11_TEXTURE2D_DESC in, out; a->color->GetDesc(&in); a->output->GetDesc(&out);
    UINT inW = a->renderWidth ? a->renderWidth : in.Width, inH = a->renderHeight ? a->renderHeight : in.Height;
    double t0 = NowMs();
    static int test = -1; if (test < 0) { char e[8]; test = GetEnvironmentVariableA("F4RHI_DLSSTEST", e, sizeof e) ? atoi(e) : 0; }   // 1: no DLSS call at all; 2: DLSS runs, its picture is not copied out; 3: state not saved
    if (test == 1) return 0;
    if (g.mode == 3) return DlssNative(a, in, out, inW, inH, test);
    std::unique_ptr<ContextState11> kept; if (test != 3) kept.reset(new ContextState11(g.context11.Get()));   // put back when this function returns
    NVSDK_NGX_Result r = NVSDK_NGX_Result_Success;
    if (!g_dlssRun.handle || g_dlssRun.inW != inW || g_dlssRun.inH != inH || g_dlssRun.outW != out.Width || g_dlssRun.outH != out.Height || g_dlssRun.flags != a->flags) {
        if (g_dlssRun.handle) { NVSDK_NGX_D3D11_ReleaseFeature(g_dlssRun.handle); g_dlssRun.handle = nullptr; }
        NVSDK_NGX_DLSS_Create_Params c = {}; c.Feature.InWidth = inW; c.Feature.InHeight = inH; c.Feature.InTargetWidth = out.Width; c.Feature.InTargetHeight = out.Height;
        float ratio = (float)inH / (float)out.Height;
        c.Feature.InPerfQualityValue = ratio > 0.99f ? NVSDK_NGX_PerfQuality_Value_DLAA : ratio > 0.62f ? NVSDK_NGX_PerfQuality_Value_MaxQuality :
                                       ratio > 0.54f ? NVSDK_NGX_PerfQuality_Value_Balanced : NVSDK_NGX_PerfQuality_Value_MaxPerf;
        c.InFeatureCreateFlags = ((a->flags & 1) ? NVSDK_NGX_DLSS_Feature_Flags_IsHDR : 0) | ((a->flags & 2) ? NVSDK_NGX_DLSS_Feature_Flags_MVJittered : 0) |
                                 ((a->flags & 4) ? NVSDK_NGX_DLSS_Feature_Flags_DepthInverted : 0) | ((a->flags & 8) ? NVSDK_NGX_DLSS_Feature_Flags_AutoExposure : 0) |
                                 ((a->flags & 16) ? NVSDK_NGX_DLSS_Feature_Flags_MVLowRes : 0);
        r = NGX_D3D11_CREATE_DLSS_EXT(g.context11.Get(), &g_dlssRun.handle, g_ngx, &c);
        Log("DLSS: feature %ux%u -> %ux%u, flags 0x%x, colour format %d, output format %d (bind 0x%x): 0x%08x", inW, inH, out.Width, out.Height, c.InFeatureCreateFlags, (int)in.Format, (int)out.Format, out.BindFlags, (unsigned)r);
        g_dlssRun.inW = inW; g_dlssRun.inH = inH; g_dlssRun.outW = out.Width; g_dlssRun.outH = out.Height; g_dlssRun.flags = a->flags;
        if (NVSDK_NGX_FAILED(r)) { g_dlssRun.handle = nullptr; g_dlssRun.failed = true; }
    }
    if (g_dlssRun.handle) {
        NVSDK_NGX_D3D11_DLSS_Eval_Params e = {}; e.Feature.pInColor = a->color;
        // DLSS writes its output through an unordered-access view, so it gets a texture of its own in the output's format and the result is copied
        ID3D11Texture2D* target = a->output;
        {   // (always: handing DLSS the swap chain's buffer itself, which allows unordered access, crashed in the driver during a load)
            D3D11_TEXTURE2D_DESC have = {}; if (g_dlssRun.writable) g_dlssRun.writable->GetDesc(&have);
            if (!g_dlssRun.writable || have.Width != out.Width || have.Height != out.Height || g_dlssRun.writableFor != out.Format) { g_dlssRun.writableFor = out.Format;
                D3D11_TEXTURE2D_DESC w = {}; w.Width = out.Width; w.Height = out.Height; w.MipLevels = 1; w.ArraySize = 1; w.SampleDesc.Count = 1;
                w.Format = out.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM : out.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ? DXGI_FORMAT_B8G8R8A8_UNORM : out.Format;   // no unordered access to sRGB formats; the copy is bit for bit
                w.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                g_dlssRun.writable.Reset(); HRESULT hr = g.device11->CreateTexture2D(&w, nullptr, &g_dlssRun.writable);
                if (FAILED(hr)) Log("DLSS: no writable copy of the output (format %d), 0x%08lx", (int)out.Format, hr);
            }
            target = g_dlssRun.writable.Get();
        }
        e.Feature.pInOutput = target; e.pInDepth = a->depth; e.pInMotionVectors = a->motion;
        e.InJitterOffsetX = a->jitterX; e.InJitterOffsetY = a->jitterY; e.InRenderSubrectDimensions.Width = inW; e.InRenderSubrectDimensions.Height = inH;
        e.InReset = a->reset; e.InMVScaleX = a->mvScaleX; e.InMVScaleY = a->mvScaleY;
        r = target ? NGX_D3D11_EVALUATE_DLSS_EXT(g.context11.Get(), g_dlssRun.handle, g_ngx, &e) : NVSDK_NGX_Result_Fail;
        if (test == 4 && target) { ComPtr<ID3D11RenderTargetView> v; const float pink[4] = { 1, 0, 1, 1 }; D3D11_RECT half = { 0, 0, (LONG)out.Width / 2, (LONG)out.Height };   // the left half pink: does this output reach the screen?
            ComPtr<ID3D11DeviceContext1> c1; if (SUCCEEDED(g.device11->CreateRenderTargetView(target, nullptr, &v)) && SUCCEEDED(g.context11.As(&c1))) c1->ClearView(v.Get(), pink, &half, 1); }
        if (NVSDK_NGX_SUCCEED(r) && target != a->output && test != 2) g.context11->CopyResource(a->output, target);
        if (NVSDK_NGX_FAILED(r)) { static int said = 0; if (said++ < 5) Log("DLSS: evaluate failed, 0x%08x", (unsigned)r); }
    }
    g_dlssRun.ms += NowMs() - t0;
    if (++g_dlssRun.frames % 600 == 30) { Log("DLSS: %.2f ms a frame on the CPU side (%ld frames), jitter %.3f %.3f", g_dlssRun.ms / (g_dlssRun.frames < 600 ? 30 : 600), g_dlssRun.frames, a->jitterX, a->jitterY); g_dlssRun.ms = 0; }
    return g_dlssRun.handle && NVSDK_NGX_SUCCEED(r) ? 1 : 0;
}
// ---------------------------------------------------------------------------------------------------------------------
// Frame generation (rhi\fg\f4fg: DLSS-FG through NGX; docs\port\frame_generation.md and frame_generation_patch.md).
// F4RHI_FG: unset or 0 = off (nothing below runs: the layer's present hook stays null and no texture is copied);
// 2, 3, 4 = that many pictures presented per rendered frame (held to what the card offers); "auto" = as many as the
// card offers, under a ceiling of presents a second read from the display's refresh rate less 3% (F4RHI_FGCEILING=n
// names the ceiling instead, also with a fixed multiplier; 0 = none). Native mode (F4RHI_MODE=native) only: the
// module needs the Direct3D 12 swap chain. F4RHI_NOPRESENT=1 and frame generation exclude each other.
// What happens when on: the layer's Present hands the game's finished picture to FgPresentHook instead of copying and
// presenting it; f4fg::Present records the NGX evaluates and a thread of the module's own presents the generated
// pictures and then the rendered one. Depth and motion are copied where the in-world anti-aliasing pass runs
// (F4RHI_DlssGame), because Interface3D may draw into both later in the frame; the camera constants are taken at the
// same moment, with the bridge's own previous matrix. F4RHI_FGHUD=0 ignores the picture without the HUD
// (F4RHI_FgHudless, called by the game before the menus are drawn). The numpad decimal point switches generation off and on.
// Not checked in the game (checks F3 to F7): the matrix reading (F4RHI_FGMATRIX=1 hands the matrices over untransposed),
// the pause and loading fields, the depth format NGX is given, and everything that needs a picture on a display.
// ---------------------------------------------------------------------------------------------------------------------
extern "C" IDXGISwapChain3* N11_SwapChain12(IDXGISwapChain* layer); extern "C" int N11_Tearing(IDXGISwapChain* layer);
extern "C" void N11_SetPresentHook(HRESULT (*present)(ID3D12Resource*, UINT), void (*resize)(int, UINT, UINT));
static struct FgState {
    int most = 0, asked = 0; bool on = true, useHud = true, plainMatrices = false; double ceiling = 0;
    UINT width = 0, height = 0, renderW = 0, renderH = 0;                 // what the module was last told
    IDXGISwapChain* layerChain = nullptr;                                 // the layer's swap chain (not the proxy), no reference held: it outlives the hook (phase 2 clears it)
    ComPtr<ID3D11Texture2D> depthCopy, motionCopy, hudCopy;
    ID3D12Resource* depth = nullptr; ID3D12Resource* motion = nullptr; ID3D12Resource* hudless = nullptr;
    UINT takenW = 0, takenH = 0; UINT64 leftAt = ~0ull, hudlessAt = ~0ull, lastTake = 0; DWORD takeThread = 0;
    f4fg::Constants constants; bool reset = true, haveCamera = false;
    bool havePrev = false; double prevClip[16] = {}; float prevPos[3] = {};   // last evaluated frame: view-projection with the depth range (clip = M x position), camera position
    unsigned long long worldFrames = 0, otherFrames = 0, hudFrames = 0, hostFrames = 0; bool keyWas = false;
} fg;
static void FgLogLine(const char* line) { Log("%s", line); }
// 0 when off, else the multiplier asked for (99: "auto").
static int FgAsked()
{
    int& v = g_fgWant;
    if (v < 0) { char e[16] = ""; f4opt::Env("F4RHI_FG", e, sizeof e); v = !_stricmp(e, "auto") ? 99 : atoi(e) >= 2 ? atoi(e) : 0; }
    return v;
}
static bool FgCopyOf(ComPtr<ID3D11Texture2D>& copy, ID3D11Texture2D* source, const char* what)
{
    D3D11_TEXTURE2D_DESC want; source->GetDesc(&want); D3D11_TEXTURE2D_DESC have = {}; if (copy) copy->GetDesc(&have);
    if (copy && have.Width == want.Width && have.Height == want.Height && have.Format == want.Format && have.MipLevels == want.MipLevels) return true;
    want.Usage = D3D11_USAGE_DEFAULT; want.CPUAccessFlags = 0; want.MiscFlags = 0;
    copy.Reset(); HRESULT hr = g.device11->CreateTexture2D(&want, nullptr, &copy);
    if (FAILED(hr)) { static int said = 0; if (said++ < 4) Log("frame generation: no copy of the %s texture (format %d, %ux%u): 0x%08lx", what, (int)want.Format, want.Width, want.Height, hr); copy.Reset(); return false; }
    Log("frame generation: copy of the %s texture, format %d, %ux%u", what, (int)want.Format, want.Width, want.Height);
    return true;
}
// The world camera's cache entry (the one ReadCameraCache picks): axes +0x20/+0x30/+0x40, view +0x50, view-projection
// without jitter +0x110, position +0x210; near and far planes 0x14672325c and 0x146723260 (frame_generation.md 4.4).
struct FgCam { float up[3], right[3], dir[4], view[16], unjittered[16], pos[3], nearZ, farZ; };
static void UpCamera(const FgCam& c)   // F4RHI_UPSCALER: the lens for FSR, from the projection without jitter (whichever way round it is stored)
{
    const float* m = c.unjittered; const float w1 = m[12] * m[12] + m[13] * m[13] + m[14] * m[14], w2 = m[3] * m[3] + m[7] * m[7] + m[11] * m[11];
    const float y = fabsf(w1 - 1) < fabsf(w2 - 1) ? sqrtf(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]) : sqrtf(m[1] * m[1] + m[5] * m[5] + m[9] * m[9]);
    if (y > 0.2f && y < 100) g_upCamera.fovY = 2 * atanf(1 / y); if (c.nearZ > 0 && c.farZ > c.nearZ) { g_upCamera.nearZ = c.nearZ; g_upCamera.farZ = c.farZ; }
}
static bool FgReadCamera(int entry, FgCam* o)
{
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const char* state = exe + RVA(0x6541ef0);
        const char* data = *(const char* const*)(state + 0x140); const UINT count = *(const UINT*)(state + 0x150);
        if (!data || entry < 0 || (UINT)entry >= count) return false;
        const char* e = data + (size_t)entry * 0x250;
        memcpy(o->up, e + 0x20, 12); memcpy(o->right, e + 0x30, 12); memcpy(o->dir, e + 0x40, 12); o->dir[3] = 0;
        memcpy(o->view, e + 0x50, 64); memcpy(o->unjittered, e + 0x110, 64); memcpy(o->pos, e + 0x210, 12);
        o->nearZ = *(const float*)(exe + RVA(0x672325c)); o->farZ = *(const float*)(exe + RVA(0x6723260));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// 1 when the game is paused, frozen or loading (frame_generation.md 4.5): UI singleton *(0x1458d0898): count of pausing
// menus +0x1e0, freeze frame +0x1f0; Main singleton *(0x145aa4278): time frozen +0x2a; loading: 0x1465422a1, 0x145adbe0f.
// -1 when the fields cannot be read. From the source; not yet compared with the game (check F5).
static int FgPausedOrLoading()
{
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const char* ui = *(const char* const*)(exe + RVA(0x58d0898)); const char* mainObject = *(const char* const*)(exe + RVA(0x5aa4278));
        if (ui && (*(const UINT*)(ui + 0x1e0) != 0 || *(const unsigned char*)(ui + 0x1f0) != 0)) return 1;
        if (mainObject && *(const unsigned char*)(mainObject + 0x2a) != 0) return 1;
        if (*(const unsigned char*)(exe + RVA(0x65422a1)) != 0 || *(const unsigned char*)(exe + RVA(0x5adbe0f)) != 0) return 1;
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static void FgMul(const double* a, const double* b, double* out) { double t[16]; for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) { double v = 0; for (int k = 0; k < 4; ++k) v += a[r * 4 + k] * b[k * 4 + c]; t[r * 4 + c] = v; } memcpy(out, t, sizeof t); }
// The constants of this frame. Everything is worked out for column vectors (clip = M x position, the way the tracing
// passes read the game's matrices: ClipToWorld decides between "as stored" and "transposed") and handed to NGX
// transposed, since f4fg wants row vectors (clip = position x M):
//   R           the viewport's depth range, z' = (1 - d) z + d w with d = 0.01: the world is drawn into depth 0.01..1
//   viewToClip  = R x VP x inverse(V)            (so the jitter is not in it: VP is the unjittered one)
//   clipToPrev  = (R x prevVP) x translate(pos - prevPos) x inverse(R x VP)      the matrices are camera-relative
static void FgCamera(float offsetX, float offsetY, UINT renderW, UINT renderH)
{
    fg.haveCamera = false;
    CameraRead cam = {}; CameraPick pick = {}; FgCam c = {};
    if (!ReadCameraCache(&cam, &pick) || !FgReadCamera(pick.picked, &c)) return;
    float unused[16]; const int reading = ClipToWorld(c.unjittered, c.dir, unused, nullptr); if (!reading) return;
    double vp[16], v[16], vInv[16], p[16], R[16] = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1 };
    for (int r = 0; r < 4; ++r) for (int k = 0; k < 4; ++k) { vp[r * 4 + k] = reading == 1 ? c.unjittered[r * 4 + k] : c.unjittered[k * 4 + r]; v[r * 4 + k] = reading == 1 ? c.view[r * 4 + k] : c.view[k * 4 + r]; }
    const double d = GameDepthMin(); R[10] = 1.0 - d; R[11] = d;
    double clip[16], clipInv[16]; FgMul(R, vp, clip);
    if (!Invert4(v, vInv) || !Invert4(clip, clipInv)) return;
    FgMul(clip, vInv, p);
    double pInv[16]; if (!Invert4(p, pInv)) return;
    float delta[3] = { c.pos[0] - fg.prevPos[0], c.pos[1] - fg.prevPos[1], c.pos[2] - fg.prevPos[2] };
    const bool jumped = delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2] > 4000.0f * 4000.0f;
    if (!fg.havePrev || jumped) { fg.reset = true; memcpy(fg.prevClip, clip, sizeof clip); delta[0] = delta[1] = delta[2] = 0; }
    double T[16] = { 1, 0, 0, delta[0],  0, 1, 0, delta[1],  0, 0, 1, delta[2],  0, 0, 0, 1 }, toPrev[16], fromPrev[16];
    FgMul(fg.prevClip, T, toPrev); FgMul(toPrev, clipInv, toPrev);
    if (!Invert4(toPrev, fromPrev)) return;
    f4fg::Constants& o = fg.constants; const bool plain = fg.plainMatrices;
    for (int r = 0; r < 4; ++r) for (int k = 0; k < 4; ++k) { const int to = r * 4 + k, from = plain ? r * 4 + k : k * 4 + r;
        o.viewToClip[to] = (float)p[from]; o.clipToView[to] = (float)pInv[from]; o.clipToPrevClip[to] = (float)toPrev[from]; o.prevClipToClip[to] = (float)fromPrev[from]; }
    memcpy(o.cameraPos, c.pos, 12); memcpy(o.cameraUp, c.up, 12); memcpy(o.cameraRight, c.right, 12); memcpy(o.cameraFwd, c.dir, 12);
    // field of view and aspect from the projection itself (the game's field-of-view setting is not the vertical angle)
    const double sx = sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]), sy = sqrt(p[4] * p[4] + p[5] * p[5] + p[6] * p[6]);
    o.cameraFov = sy > 1e-6 ? (float)(2.0 * atan(1.0 / sy)) : 1.0f; o.cameraAspect = sx > 1e-6 ? (float)(sy / sx) : (float)renderW / (float)(renderH ? renderH : 1);
    o.cameraNear = c.nearZ > 0 && c.nearZ < 1000 ? c.nearZ : 15.0f; o.cameraFar = c.farZ > o.cameraNear && c.farZ < 1e9f ? c.farZ : 353840.0f;
    o.jitter[0] = offsetX * 0.5f * (float)renderW; o.jitter[1] = -offsetY * 0.5f * (float)renderH;   // the sign settled for Super Resolution
    o.mvecScale[0] = (float)renderW; o.mvecScale[1] = (float)renderH;                                // motion is previous UV minus current UV
    o.depthInverted = false; o.cameraMotionIncluded = true;
    memcpy(fg.prevClip, clip, sizeof clip); memcpy(fg.prevPos, c.pos, sizeof fg.prevPos); fg.havePrev = true; fg.haveCamera = true;
    static bool said = false; if (!said) { said = true; Log("frame generation: first camera: matrix reading %d (1 as stored, 2 transposed)%s, vertical field of view %.1f degrees, aspect %.3f, near %.1f far %.0f, depth range from %.3f, jitter %.3f %.3f pixels",
        reading, plain ? ", handed over untransposed (F4RHI_FGMATRIX=1)" : "", o.cameraFov * 57.29578f, o.cameraAspect, o.cameraNear, o.cameraFar, (float)d, o.jitter[0], o.jitter[1]); }
}
// From F4RHI_DlssGame, on a frame of the in-world chain: copies of depth and motion, and the camera.
static void FgTake(ID3D11Texture2D* depth, ID3D11Texture2D* motion, UINT renderW, UINT renderH, float offsetX, float offsetY)
{
    if (!fg.most || !depth || !motion) return;
    if (!FgCopyOf(fg.depthCopy, depth, "depth") || !FgCopyOf(fg.motionCopy, motion, "motion")) return;
    if (renderW != fg.renderW || renderH != fg.renderH) {   // the engine's dynamic resolution (F4RHI_RENDERSCALE) changed the used rectangle: a new feature
        Log("frame generation: render size %ux%u (was %ux%u)", renderW, renderH, fg.renderW, fg.renderH);
        f4fg::BeforeResize(); if (!f4fg::Resize(fg.width, fg.height, renderW, renderH)) Log("frame generation: the feature was not made again; no frames are generated");
        fg.renderW = renderW; fg.renderH = renderH; fg.reset = true;
    }
    g.context11->CopyResource(fg.depthCopy.Get(), depth); g.context11->CopyResource(fg.motionCopy.Get(), motion);
    N11_Park(fg.depthCopy.Get()); N11_Park(fg.motionCopy.Get());   // in the common state when the frame's last list is closed
    fg.depth = N11_Resource12(fg.depthCopy.Get()); fg.motion = N11_Resource12(fg.motionCopy.Get());
    if (g_presentIndex > fg.lastTake + 2) { fg.reset = true; fg.havePrev = false; }   // not called for a while (a menu, a loading screen): nothing to do with the last picture
    fg.lastTake = g_presentIndex; fg.takenW = renderW; fg.takenH = renderH; fg.takeThread = GetCurrentThreadId();
    FgCamera(offsetX, offsetY, renderW, renderH);
    if (fg.depth && fg.motion && fg.haveCamera) fg.leftAt = g_presentIndex;
}
// "fgshot NAME" in the F4RHI_CONSOLE list (test aid): the next world frame, the generated picture after it and the frame
// after that are written to f4rhi_shots as NAME_prev / _gen / _cur.raw: width, height, DXGI format, row bytes (four
// 32-bit numbers), then the rows as the swap chain holds them (HDR10 under F4RHI_HDR). Nothing else shows a generated
// picture: every other capture is of rendered frames.
static struct FgShot { char name[48] = ""; int step = 0; ComPtr<ID3D12Resource> buffer[3]; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[3] = {}; ComPtr<ID3D12CommandAllocator> alloc[3]; ComPtr<ID3D12GraphicsCommandList> list[3]; } fgShot;
static void FgShotAsk(const char* name) { if (!fgShot.step) { strncpy_s(fgShot.name, name, _TRUNCATE); fgShot.step = 1; } }
static bool FgShotCopy(int k, ID3D12Resource* from, D3D12_RESOURCE_STATES state)
{
    if (!from) return false; ID3D12Device* dev = g.device12.Get(); D3D12_RESOURCE_DESC td = from->GetDesc(); UINT64 total = 0; dev->GetCopyableFootprints(&td, 0, 1, 0, &fgShot.fp[k], nullptr, nullptr, &total);
    D3D12_HEAP_PROPERTIES heap = {}; heap.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = total; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&fgShot.buffer[k])))) return false;
    if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&fgShot.alloc[k]))) || FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, fgShot.alloc[k].Get(), nullptr, IID_PPV_ARGS(&fgShot.list[k])))) return false;
    ID3D12GraphicsCommandList* l = fgShot.list[k].Get(); D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = from; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = state; b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; l->ResourceBarrier(1, &b);
    D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {}; dst.pResource = fgShot.buffer[k].Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = fgShot.fp[k]; src.pResource = from; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    l->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b.Transition.StateAfter = state; l->ResourceBarrier(1, &b);
    if (FAILED(l->Close())) return false; ID3D12CommandList* lists[] = { l }; subq::Execute(g.queue.Get(), 1, lists); return true;
}
static void FgShotSave()
{
    ComPtr<ID3D12Fence> f; if (FAILED(g.device12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&f)))) return; subq::Signal(g.queue.Get(), f.Get(), 1); while (f->GetCompletedValue() < 1) Sleep(1);
    char path[MAX_PATH]; GetModuleFileNameA(nullptr, path, sizeof path); char* slash = strrchr(path, '\\'); if (!slash) return; strcpy_s(slash + 1, sizeof path - (slash + 1 - path), "f4rhi_shots"); CreateDirectoryA(path, nullptr); const size_t at = strlen(path);
    static const char* const kind[3] = { "prev", "gen", "cur" };
    for (int k = 0; k < 3; ++k) {
        void* p = nullptr; if (!fgShot.buffer[k] || FAILED(fgShot.buffer[k]->Map(0, nullptr, &p))) continue;
        snprintf(path + at, sizeof path - at, "\\%s_%s.raw", fgShot.name, kind[k]); FILE* file = nullptr; const D3D12_SUBRESOURCE_FOOTPRINT& t = fgShot.fp[k].Footprint;
        if (!fopen_s(&file, path, "wb") && file) { const UINT head[4] = { t.Width, t.Height, (UINT)t.Format, t.RowPitch }; fwrite(head, 4, 4, file); fwrite(static_cast<const char*>(p) + fgShot.fp[k].Offset, t.RowPitch, t.Height, file); fclose(file); }
        fgShot.buffer[k]->Unmap(0, nullptr);
    }
    Log("frame generation: %s_prev / _gen / _cur.raw saved", fgShot.name);
}
static void FgShotBefore(ID3D12Resource* picture, bool world)   // before the hand-over: the rendered picture, in the common state
{
    if (!fgShot.step) return;
    if (!world || fg.reset) { fgShot.step = 1; return; }
    if (fgShot.step == 1) { fgShot.step = FgShotCopy(0, picture, D3D12_RESOURCE_STATE_COMMON) ? 2 : 0; }
    else if (fgShot.step == 2) { fgShot.step = FgShotCopy(2, picture, D3D12_RESOURCE_STATE_COMMON) ? 3 : 0; }
}
static void FgShotAfter()
{
    if (fgShot.step != 3) return;
    f4fg::Flush(); ID3D12Resource* gen = nullptr; f4fg::DebugLast(&gen, nullptr);
    if (FgShotCopy(1, gen, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)) FgShotSave(); else Log("frame generation: no generated picture to save");
    fgShot = FgShot();
}
// The layer's Present, in place of its own copy and present (rhi\native\n11_device.h). F4RHI_Frame has run just before
// (F4RHI_CallFrame precedes the game's Present), so a frame FgTake saw is one present index back.
static HRESULT FgPresentHook(ID3D12Resource* picture, UINT sync)
{
    if (!fg.most) return S_FALSE;   // not initialised (or shut down): the layer presents
    { const bool down = (KeyDownState(VK_DECIMAL) & 0x8000) != 0; if (down && !fg.keyWas && OnMainThread()) { fg.on = !fg.on; f4fg::SetMultiplier(fg.on ? fg.asked : 1); Log("frame generation: %s (numpad decimal point)", fg.on ? "on" : "off"); } fg.keyWas = down; }
    f4fg::Frame f; f.final = { picture, D3D12_RESOURCE_STATE_COMMON };
    const bool world = fg.leftAt + 1 == g_presentIndex            // the in-world anti-aliasing pass ran this frame and left depth, motion and the camera
                    && GetCurrentThreadId() == fg.takeThread      // and this is the thread it ran on (loading screens present from another)
                    && FgPausedOrLoading() == 0;
    f.gameFrame = world; f.reset = fg.reset || !world;
    if (world) {
        f.depth = { fg.depth, D3D12_RESOURCE_STATE_COMMON }; f.motion = { fg.motion, D3D12_RESOURCE_STATE_COMMON };
        f.renderWidth = fg.takenW; f.renderHeight = fg.takenH; f.constants = fg.constants;
        if (fg.useHud && fg.hudless && fg.hudlessAt + 1 == g_presentIndex) { f.hudless = { fg.hudless, D3D12_RESOURCE_STATE_COMMON }; ++fg.hudFrames; }
        ++fg.worldFrames;
    } else ++fg.otherFrames;
    FgShotBefore(picture, world);
    fg.reset = !world;   // the frame after one without the world starts afresh
    const HRESULT hr = f4fg::Present(f, sync);
    FgShotAfter();
    if (++fg.hostFrames % 600 == 60) {
        f4fg::Stats s = {}; f4fg::GetStats(&s);
        Log("frame generation: %llu rendered frames (%llu in the world, %llu with the picture without the HUD, %llu menus, loading or paused), %llu presents of which %llu generated, %llu failed evaluates, %llu failed presents; %d picture(s) a frame now, rendered interval %.2f ms, %.2f ms in Present on this thread, held back %.2f ms",
            s.hostFrames, fg.worldFrames, fg.hudFrames, fg.otherFrames, s.presents, s.generated, s.evaluateFailed, s.presentFailed, s.multiplierNow, s.hostIntervalMs, s.evalCpuMs, s.heldMs);
        // pacing of the last presents (F5): intervals between presents, generated pictures included
        static double times[1024]; static unsigned char gen[1024]; const unsigned n = f4fg::PresentTimes(times, gen, 1024);
        if (n > 100) {
            std::vector<double> d; d.reserve(n); double sum = 0; unsigned made = 0;
            for (unsigned i = 1; i < n; ++i) { d.push_back((times[i] - times[i - 1]) * 1000.0); sum += d.back(); made += gen[i]; }
            const double mean = sum / d.size(); double var = 0; for (double v : d) var += (v - mean) * (v - mean);
            std::sort(d.begin(), d.end());
            Log("frame generation: pacing of the last %u presents (%u generated): interval mean %.2f ms, deviation %.2f ms (%.0f%% of the mean), 1%% %.2f, median %.2f, 99%% %.2f, longest %.2f ms",
                n, made, mean, sqrt(var / d.size()), mean > 0 ? 100.0 * sqrt(var / d.size()) / mean : 0.0, d[d.size() / 100], d[d.size() / 2], d[d.size() * 99 / 100], d.back());
        }
    }
    return hr;
}
static void FgStop(const char* why)   // its thread is stopped once it has shown what it holds, its memory is given back; the layer presents again
{
    f4fg::Shutdown(); N11_SetPresentHook(nullptr, nullptr); fg.most = 0; fg.depth = fg.motion = fg.hudless = nullptr; fg.depthCopy.Reset(); fg.motionCopy.Reset(); fg.hudCopy.Reset(); fg.layerChain = nullptr;
    fg.reset = true; fg.havePrev = false; fg.leftAt = fg.hudlessAt = ~0ull; Log("frame generation: %s", why);
}
// phase 0: before the real swap chain's buffers are released; 1: there are buffers again (of this size); 2: the swap
// chain is being released (the game is leaving): the module's thread is stopped and what the bridge holds is let go.
static void FgResizeHook(int phase, UINT w, UINT h)
{
    if (!fg.most) return;
    if (phase == 0) { f4fg::BeforeResize(); return; }
    if (phase == 1) {
        fg.width = w; fg.height = h; fg.renderW = w; fg.renderH = h;   // what Resize(w, h, 0, 0) below means; a different render size is told again by the next FgTake
        fg.hudCopy.Reset(); fg.hudless = nullptr; fg.reset = true; fg.havePrev = false; fg.leftAt = ~0ull; fg.hudlessAt = ~0ull;
        if (!f4fg::Resize(w, h, 0, 0)) Log("frame generation: not set up again after the resize to %ux%u; frames are presented without generated ones", w, h);
        return;
    }
    FgStop("shut down with the swap chain");
}
// The presents a second the display path takes: F4RHI_FGCEILING, else (only when asked for) the refresh rate of the
// display the window is on less 3% (a driver frame limit seen on the test machine: 161 of 165).
static double FgCeiling(HWND window, bool fromDisplay)
{
    char e[16]; if (GetEnvironmentVariableA("F4RHI_FGCEILING", e, sizeof e)) return atof(e) > 0 ? atof(e) : 0;
    if (!fromDisplay) return 0;
    MONITORINFOEXA mi; mi.cbSize = sizeof mi; DEVMODEA dm = {}; dm.dmSize = sizeof dm;
    if (!GetMonitorInfoA(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), reinterpret_cast<MONITORINFO*>(&mi)) || !EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) || dm.dmDisplayFrequency < 24) return 0;
    return dm.dmDisplayFrequency * 0.97;
}
static void FgAmount(int asked, HWND window) { fg.asked = asked > fg.most ? fg.most : asked; fg.on = true; f4fg::SetMultiplier(fg.asked); fg.ceiling = FgCeiling(window, asked == 99); f4fg::SetPresentCeiling(fg.ceiling); }
static void FgSlack()   // the room the presenting thread keeps for uneven frame times
{
    char e[16]; const bool set = GetEnvironmentVariableA("F4RHI_FGSLACK", e, sizeof e) && atof(e) > 0; const double slack = set ? atof(e) : 0.2; f4fg::SetSlack(slack); Log("frame generation: slack %.2f of a slot%s", slack, set ? " (F4RHI_FGSLACK)" : "");   // 0.2: 1.4 to 2 ms less delay than 0.5 at the same pacing (measured in the game)
}
// From F4RHI_CreateDeviceAndSwapChain in native mode, after ProbeDlss (NGX is then initialised on the Direct3D 12
// device) and before the layer's swap chain is wrapped; or from UpscalerLive, when it is switched on while the game runs.
static void FgInit(IDXGISwapChain* layerChain, HWND window)
{
    const int asked = FgAsked(); if (!asked) return;
    if (g.mode != 3 || !layerChain) { Log("frame generation: F4RHI_FG needs native mode (F4RHI_MODE=native); off"); return; }
    if (EnvIs("F4RHI_NOPRESENT", "1")) { Log("frame generation: off, since frames are not presented (F4RHI_NOPRESENT)"); return; }
    if (!g_ngx) { Log("frame generation: NGX is not initialised (see the DLSS lines above); off"); return; }
    IDXGISwapChain3* real = N11_SwapChain12(layerChain); DXGI_SWAP_CHAIN_DESC1 sd = {};
    if (!real || FAILED(real->GetDesc1(&sd))) { Log("frame generation: no Direct3D 12 swap chain; off"); return; }
    f4fg::InitDesc d; d.device = g.device12.Get(); d.queue = g.queue.Get(); d.swapChain = real; d.width = sd.Width; d.height = sd.Height; d.format = sd.Format;
    d.ngxReady = true; d.tearing = N11_Tearing(layerChain) != 0; d.log = FgLogLine; d.hdr = HdrOutOn();
    const float* ratio = g_renderRatio; const bool scaled = ratio[0] > 0.3f && ratio[0] < 1 && ratio[1] > 0.3f && ratio[1] < 1; d.renderWidth = scaled ? Drawn(sd.Width, ratio[0]) : sd.Width; d.renderHeight = scaled ? Drawn(sd.Height, ratio[1]) : sd.Height;   // (switched on in the game: the size FgTake would ask for a frame later)
    const int most = f4fg::Init(d);
    if (!most) { Log("frame generation: not available here (the lines above say why; nvngx_dlssg.dll must be beside the executable); frames are presented as without F4RHI_FG"); f4fg::Shutdown(); return; }
    fg.width = sd.Width; fg.height = sd.Height; fg.renderW = d.renderWidth; fg.renderH = d.renderHeight; fg.layerChain = layerChain; fg.useHud = !EnvIs("F4RHI_FGHUD", "0"); fg.plainMatrices = EnvIs("F4RHI_FGMATRIX", "1");
    fg.most = most; FgAmount(asked, window); N11_SetPresentHook(FgPresentHook, FgResizeHook); FgSlack();
    Log("frame generation: on, up to %dx here, %dx in use (%s), ceiling %.0f presents a second (0: none), swap chain %ux%u format %d, tearing %d, picture without the HUD %s",
        most, fg.asked, asked == 99 ? "F4RHI_FG=auto: the most the card offers, under the ceiling" : "fixed by F4RHI_FG", fg.ceiling, sd.Width, sd.Height, (int)sd.Format, d.tearing ? 1 : 0, fg.useHud ? "used when the game hands it over" : "ignored (F4RHI_FGHUD=0)");
}
// ---------------------------------------------------------------------------------------------------------------------
// Latency: NVIDIA Reflex through NvAPI (rhi\fg\f4reflex), stage 4 of docs\port\frame_generation.md (section 11).
// F4RHI_REFLEX: unset or 0, nothing (NvAPI is not loaded and no call of it is made); 1, low latency; 2, low latency
// with boost; m, the sleep point and the markers only (the driver's latency figures for the game as it is). Native mode
// (F4RHI_MODE=native) only. "reflex N" in the F4RHI_CONSOLE list changes the mode (0: as m) when it was on at the start.
// F4RHI_REFLEXFPS=n: pictures a second on the display, kept by the driver at the sleep point (so the wait is before the
// frame's input is read, where F4RHI_FPSCAP waits with the frame already drawn); 0, no limit; unset, from the
// refresh rate r of the display the window is on: r - r*r/3600 (157 of 165: what the driver itself uses with G-Sync).
// With frame generation the limit on rendered frames is that number divided by the pictures per rendered frame.
// "reflexfps N" in the console list. F4RHI_REFLEXMARKERS=1: the driver may use the markers to optimise (bUseMarkersToOptimize).
// F4RHI_FGSLACK=f (0.05 to 0.5, with F4RHI_FG): f4fg::SetSlack, the room the presenting thread keeps for uneven frame times.
// Where the driver is told what: the frame start (sleep point, then "simulation start") by the game from the top of
// Main::OnIdle through F4RHI_ReflexMark(0), where it also says when input is read (1) and when drawing begins (2); a
// game without those calls is noticed at the first Present, and the frame start is then taken right after each Present
// returns. "Submit end" and the present markers are put around the game's Present here (ProxySwapChain::Present), on the
// game's main thread only: the loading screen's thread presents unmarked. With frame generation on the same markers
// are sent around the hand-over to f4fg, and what its presenting thread does afterwards is not told to the driver (the
// driver refuses out-of-band present markers on a queue that also renders; section 11.3): the log line adds f4fg's own
// measurement. f4fg::FrameStart is called at the frame start whenever frame generation is on, with or without Reflex.
// Not checked in the game (check F8): everything here; the offline figures are in section 11.4.
// ---------------------------------------------------------------------------------------------------------------------
static struct ReflexState {
    bool on = false; int mode = 0; std::atomic<int> wantMode{ 0 }; std::atomic<double> shown{ 0 };   // shown: pictures a second on the display (0: no limit)
    std::atomic<unsigned long long> gameCalls{ 0 }; unsigned long long callsAtPresent = 0, frames = 0, presents = 0; bool drawingMarked = false; double hostLimit = 0;
} rx;
// The start of a frame on the game's main thread: frame generation's wait for the card, then the driver's sleep point.
static void ReflexFrameStart()
{
    if (fg.most) f4fg::FrameStart(rx.on && rx.mode >= 1);
    if (!rx.on) return;
    if (rx.frames++ % 30 == 0) {
        const int want = rx.wantMode.load(); if (want != rx.mode) { rx.mode = want; f4reflex::SetMode(want); }
        // The limit is on pictures shown. With frame generation: divided by the pictures per rendered frame; when f4fg
        // chooses that number itself under a ceiling, by one less, so the rendered rate can rise to where f4fg steps down.
        double host = rx.shown.load();
        if (host > 0 && fg.most && fg.on && !fg.reset) { f4fg::Stats s = {}; f4fg::GetStats(&s); const int m = s.multiplierNow < 1 ? 1 : s.multiplierNow; host /= fg.ceiling > 0 ? (m > 1 ? m - 1 : 1) : m; }
        rx.hostLimit = host; f4reflex::SetLimit(host); f4reflex::Poll();
    }
    f4reflex::BeginFrame(); rx.drawingMarked = false;
}
extern "C++" {
#include "fg/fresh.inl"   // F4RHI_FRESH: that wait is taken before the game sets the camera, and the mouse is read after it
}
static bool ReflexPresentBegin()
{
    if (!rx.on || !OnMainThread()) return false;
    if (!rx.drawingMarked) { f4reflex::Mark(f4reflex::SimulationEnd); f4reflex::Mark(f4reflex::RenderSubmitStart); }   // the game did not say when drawing began: the driver gets no drawing time of the program's own
    f4reflex::Mark(f4reflex::RenderSubmitEnd); f4reflex::Mark(f4reflex::PresentStart);
    return true;
}
static void ReflexPresentEnd(bool marked)
{
    if (marked) f4reflex::Mark(f4reflex::PresentEnd);
    if ((!rx.on && !fg.most) || !OnMainThread()) return;
    const unsigned long long calls = rx.gameCalls.load(); const bool untold = calls == rx.callsAtPresent; rx.callsAtPresent = calls;   // no F4RHI_ReflexMark(0) since the last Present: this game does not call in
    if (rx.on && !g_cutTimed && ++rx.presents % 600 == 100) {   // (a `measure&` has these figures for itself)
        f4reflex::Poll(); f4reflex::Latency l; f4reflex::Status st; const bool have = f4reflex::GetLatency(&l, true); f4reflex::GetStatus(&st); const double slept = f4reflex::SleepMs(true);
        if (have) Log("reflex: latency over %u frames, ms: PC %.1f (largest %.1f; from the input sample %.1f) = game %.1f + render %.1f; simulation %.1f, drawing %.1f, present call %.1f, driver %.1f, system queue %.1f, card %.1f (active %.1f), frame %.2f; sleep point %.2f a frame",
                      l.frames, l.pcMs, l.pcMaxMs, l.inputMs, l.gameMs, l.renderMs, l.simMs, l.submitMs, l.presentMs, l.driverMs, l.queueMs, l.gpuMs, l.gpuActiveMs, l.frameMs, slept);
        else Log("reflex: no frame reports from the driver yet");
        if (fg.most) { f4fg::Stats s = {}; f4fg::GetStats(&s); Log("reflex: with frame generation: the rendered picture is presented %.1f ms after its hand-over (the frame's first picture %.1f, the card done %.1f; %.1f ms waited for the card at the frame start): %.1f ms from the start of the simulation to the rendered picture's Present",
                                                                    s.shownAfterMs, s.firstAfterMs, s.readyAfterMs, s.startWaitMs, l.toPresentMs + s.shownAfterMs);
                       Log("reflex: with frame generation: making the pictures takes the card %.2f ms a rendered frame; a picture is on the display %.1f ms after its Present (longest %.1f; %u looked at, 0: no figures while the window is not in front)", s.makeGpuMs, s.onScreenMs, s.onScreenMostMs, s.onScreenSeen); }
        Log("reflex: mode %d, the driver says: low latency %d, G-Sync %d, vsync forced on %d, its sleep interval %u us; limit %.1f rendered frames a second (%.1f pictures; 0: none); the frame start is %s; NvAPI failures %llu",
            rx.mode, st.lowLatency, st.fsVrr, st.vsyncOn, st.sleepIntervalUs, rx.hostLimit, rx.shown.load(), untold ? "taken after Present (the game does not call F4RHI_ReflexMark)" : "told by the game (Main::OnIdle)", f4reflex::Failures());
    }
    if (untold) ReflexFrameStart();
}
static void ReflexGone() { if (rx.on) { rx.on = false; f4reflex::Shutdown(); Log("reflex: shut down with the swap chain"); } }
static void ReflexConsole(const char* c)
{
    if (!rx.on) { Log("console: %s: F4RHI_REFLEX was not on at the start", c); return; }
    if (!strncmp(c, "reflexfps ", 10)) { rx.shown = atof(c + 10) > 0 ? atof(c + 10) : 0; Log("console: reflex limit %.1f pictures a second (0: none)", rx.shown.load()); }
    else if (!strncmp(c, "reflex ", 7)) { const int m = atoi(c + 7); rx.wantMode = m < 0 ? 0 : m > 2 ? 2 : m; Log("console: reflex mode %d (0: markers only, 1: low latency, 2: with boost)", rx.wantMode.load()); }
}
// Once, from F4RHI_CreateDeviceAndSwapChain in native mode, after FgInit.
static void ReflexInit(HWND window)
{
    char e[16];
    if (!f4opt::Env("F4RHI_REFLEX", e, sizeof e) || !e[0] || e[0] == '0') return;
    const int mode = (e[0] == 'm' || e[0] == 'M') ? 0 : atoi(e) >= 2 ? 2 : 1;
    double shown = 0; const char* from = "F4RHI_REFLEXFPS";
    if (f4opt::Env("F4RHI_REFLEXFPS", e, sizeof e)) shown = atof(e) > 0 ? atof(e) : 0;
    else { MONITORINFOEXA mi; mi.cbSize = sizeof mi; DEVMODEA dm = {}; dm.dmSize = sizeof dm; from = "the display's refresh rate";
           if (GetMonitorInfoA(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), reinterpret_cast<MONITORINFO*>(&mi)) && EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 24) shown = dm.dmDisplayFrequency - dm.dmDisplayFrequency * (double)dm.dmDisplayFrequency / 3600.0; }
    f4reflex::InitDesc d; d.device = g.device12.Get(); d.queue = g.queue.Get(); d.mode = mode; d.limitFps = 0; d.markersOptimize = EnvIs("F4RHI_REFLEXMARKERS", "1"); d.log = FgLogLine;
    if (!f4reflex::Init(d)) { Log("reflex: not available (the lines above say why); the game runs as without F4RHI_REFLEX"); return; }
    rx.mode = mode; rx.wantMode = mode; rx.shown = shown; rx.on = true;
    Log("reflex: on, mode %d (0: sleep point and markers only, 1: low latency, 2: with boost), limit %.1f pictures a second from %s (0: none)%s", mode, shown, from,
        f4opt::Env("F4RHI_FPSCAP", e, sizeof e) && atoi(e) > 0 ? "; F4RHI_FPSCAP is set as well: it waits before Present with the frame already drawn, which the figures will show as latency" : "");
}
// Called by the game's main loop (Main::OnIdle, 0x140d38e60): 0 at the very start of a frame, 1 where input is about to
// be read, 2 where the simulation is done and drawing begins. Nothing unless F4RHI_REFLEX or F4RHI_FG is on.
extern "C" __declspec(dllexport) void __cdecl F4RHI_ReflexMark(int point)
{
    if (point == 0) optwin::FrameStart();   // our options window: whether time runs this frame
    if (point == 2 && !GameNew()) floattext::Sample();   // the classic mode: where the speakers' heads are, simulation done and drawing not begun
    const bool waited = point == 0 && fresh::FrameStart(); if (point == 2) fresh::DrawStart();
    if (!rx.on && !fg.most) return;
    if (point == 0) { rx.gameCalls.fetch_add(1, std::memory_order_relaxed); if (!waited) ReflexFrameStart(); }
    else if (!rx.on) return;
    else if (point == 1) { if (!fresh::on.load(std::memory_order_relaxed)) f4reflex::Mark(f4reflex::InputSample); }
    else if (point == 2) { f4reflex::Mark(f4reflex::SimulationEnd); f4reflex::Mark(f4reflex::RenderSubmitStart); rx.drawingMarked = true; }
}
// Called by the game from Main::DrawWorld_And_UI (0x140d3cbe0) just before the menus are drawn (UI::ScreenSpace_RenderMenus):
// the picture as it is without the HUD. background != 0: the world drawn behind a loading screen, from the serving
// thread: not taken. Does nothing unless frame generation is on and this frame's depth and motion were taken.
extern "C" __declspec(dllexport) void __cdecl F4RHI_FgHudless(int background)
{
    ground::Draw(fg.layerChain ? fg.layerChain : g_hdrChain, background);   // the classic mode's hexes: part of the world's picture
    N11_GpuProfStage("ui");   // [gpu4k] F4RHI_GPUPROF: the image-space effects are done, the menus follow (nothing unless that switch is on)
    FwdClear();   // the menus' own 3D scenes are not the world's camera (F4RHI_DXIL_RT)
    HdrOutBeforeMenus(fg.layerChain ? fg.layerChain : g_hdrChain, background);   // F4RHI_HDR hunk 5 of 6: debug view 3 (the interface only)
    if (!GameNew()) outline::Draw(fg.layerChain ? fg.layerChain : g_hdrChain, background);   // the classic mode's red lines: part of the picture for frame generation
    floattext::AtEnd words{ fg.layerChain ? fg.layerChain : g_hdrChain, background };   // the classic mode's text: at every way out of here
    if (!fg.most || !fg.useHud || background || !fg.layerChain || fg.leftAt != g_presentIndex || GetCurrentThreadId() != fg.takeThread) return;
    ComPtr<ID3D11Texture2D> back; if (FAILED(fg.layerChain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return;
    if (HdrOutOn()) { ID3D11Texture2D* e = HdrOutEncodedCopy(back.Get()); if (!e) return; N11_Park(e); fg.hudless = N11_Resource12(e); fg.hudlessAt = g_presentIndex; return; }   // F4RHI_HDR: in the swap chain's encoding, as the finished picture is
    if (!FgCopyOf(fg.hudCopy, back.Get(), "back buffer (the picture without the HUD)")) return;
    g.context11->CopyResource(fg.hudCopy.Get(), back.Get());
    N11_Park(fg.hudCopy.Get()); fg.hudless = N11_Resource12(fg.hudCopy.Get()); fg.hudlessAt = g_presentIndex;
}

// The game's side of DLSS: called from ImageSpaceEffectTemporalAA::Render (0x142874940) with the effect's source and
// destination render-target ids and the frame's jitter (BSGraphics::State fOffsetX/Y: the projection's shift in NDC units,
// so the picture moves by +x*W/2 pixels right and -y*H/2 pixels down). Called after the game's own pass has drawn (skipping that pass left
// the main menu unable to load a save: later drawing relies on the state it sets); DLSS writes over its output. Returns 1 when it did. At this point the colour is already tone-mapped (0..1 in an R11G11B10 target).
// Motion vectors (target 32): previous UV minus current UV, without jitter, so times the size they are pixels to DLSS's liking.
// Numpad minus or F4RHI_DLSS=1 switches it on. F4RHI_DLSSJITTER=-1 flips the jitter's sign, 0 reports none (for testing).
static std::atomic<bool> g_dlssOn{ false };
// >>> F4RHI_DLSS_RR hunk 8 of 8 (this, and the two marked lines in F4RHI_DlssGame)
static std::atomic<bool> g_rrOn{ true };   // numpad plus: Ray Reconstruction <-> own denoiser + Super Resolution, for looking at one against the other
static bool RrActive() { return RrAsked() && g.mode == 3 && g_dlss && g_dlssOn.load(std::memory_order_relaxed) && g_rrOn.load(std::memory_order_relaxed) && g_rr.Available() && !g_rr.Failed(); }
// <<< F4RHI_DLSS_RR
// The start-up value from F4RHI_DLSS, read once by whichever of the game's calls comes first (the jitter, the upscale before post-processing, the anti-aliasing slot).
static void DlssOnInit() { static bool first = true; if (first) { first = false; if (EnvIs("F4RHI_DLSS", "1") || EnvIs("F4RHI_DLSS", "dlaa") || EnvIs("F4RHI_DLSS", "quality") || EnvIs("F4RHI_DLSS", "balanced") || EnvIs("F4RHI_DLSS", "performance")) g_dlssOn = true; } }
// F4RHI_DLSS, F4RHI_UPSCALER, F4RHI_DLSS_RR and F4RHI_FG changed while the game runs. From F4RHI_Frame on the game's main thread: the
// frame's drawing is over and its Present not yet called, so no list of ours is being recorded. A quarter of a second after the last
// change, so that stepping through a row's choices loads only the one it stops at. What is no longer used is given back (Ray
// Reconstruction and frame generation hold several hundred megabytes each); what is new is loaded by the next frame that needs it,
// as after any change of the picture's size. The ratio of the render size is read again by the caller.
static void UpscalerLive()
{
    double at = g_upLiveAt.load(); if (at <= 0 || NowMs() < at || !OnMainThread() || !g_upLiveAt.compare_exchange_strong(at, 0.0) || g.mode != 3 || !g_hdrChain) return;
    DXGI_SWAP_CHAIN_DESC sd = {}; if (FAILED(g_hdrChain->GetDesc(&sd)) || !sd.BufferDesc.Width) return;
    const double t0 = NowMs(); DlssOnInit(); g_rrWant = g_fgWant = -1; const int fgAsked = FgAsked(); const bool ngxBefore = g_ngxStarted;
    const bool on = EnvIs("F4RHI_DLSS", "1") || EnvIs("F4RHI_DLSS", "dlaa") || EnvIs("F4RHI_DLSS", "quality") || EnvIs("F4RHI_DLSS", "balanced") || EnvIs("F4RHI_DLSS", "performance");
    const bool other = g_upAsked != UpAskedNow();   // another maker's (or none was started so far)
    g.context11->Flush(); WaitForD3D12(g_dlssRun.last12);
    if (fg.most && !fgAsked) FgStop("off (changed while the game runs)");
    if (!on || other) {
        if (g_dlssRun.handle) { NVSDK_NGX_D3D12_ReleaseFeature(g_dlssRun.handle); g_dlssRun.handle = nullptr; }
        g_rrFrame.live = false; g_rr.Release(); g_up.Release();
    }
    g_dlssRun.failed = false;
    if ((on && (other || !g_dlss)) || (fgAsked && !g_ngxStarted)) { g_upKind = -1; UpscalerStart(g.device11.Get(), sd.BufferDesc.Width, sd.BufferDesc.Height); }
    else if (on && g_ngx && RrAsked() && (!g_rr.Available() || g_rr.Failed())) RrStart();
    if (!on) g_dlss = 0;
    if (g_ngxStarted && !ngxBefore) cards::Ask(nullptr);   // NGX itself can now say what this card and driver run
    g_dlssOn = on; g_rrOn = true; g_renderScale.x = -1; DlssMipBias();
    if (fgAsked && fg.most) { FgAmount(fgAsked, g_gameWindow); Log("frame generation: %dx in use, ceiling %.0f presents a second (0: none)", fg.asked, fg.ceiling); } else if (fgAsked) FgInit(g_hdrChain, g_gameWindow);
    char mode[16] = ""; f4opt::Env("F4RHI_DLSS", mode, sizeof mode); static const char* const names[] = { "DLSS", "FSR", "XeSS" };
    Log("upscaling changed while the game runs: mode %s, %s%s, frame generation %s; made ready in %.0f ms, the rest is loaded with the next frames", mode, !on || !g_dlss ? "no upscaler" : names[UpKind()], on && g_dlss && UpKind() == f4up::kDlss ? RrAsked() ? " with Ray Reconstruction" : " without Ray Reconstruction" : "", fg.most ? "on" : "off", NowMs() - t0);
}
// The jitter sequence under DLSS. The game's own is Halton(2,3) over 8 frames, which is what DLSS wants at render size =
// output size; an upscaling mode needs about 8 x (output width / render width)^2 phases (guide 3.7: 18 for quality, 32
// for performance), or edges never collect enough distinct samples and stay aliased. Called by the game from
// BSGraphics::State::UpdateTemporalData (0x141d22a10) after it has set its own offsets: with DLSS on and the render size
// below the output size the offsets are replaced by Halton(2,3) over that many phases, in the game's units ((2h-1) /
// back-buffer size, i.e. +-half a render pixel once the game has rescaled it for the render size).
// F4RHI_DLSSPHASES=N names the count (8: the game's own sequence stays).
static struct { int phases = 0; unsigned index = 0; long frames = 0; } g_jitter;
static bool MenuAaKeeps();   // dlss/menu_scale.inl, F4RHI_MENUAA: a workbench is open and the upscaler goes on
static double HaltonAt(unsigned i, unsigned base) { double f = 1, r = 0; while (i) { f /= base; r += f * (i % base); i /= base; } return r; }
extern "C" __declspec(dllexport) void __cdecl F4RHI_Jitter(float* offsetX, float* offsetY, unsigned width, unsigned height)
{
    DlssOnInit();
    if (!g_dlssOn || !g_dlss || !offsetX || !offsetY || !width || !height || (*offsetX == 0 && *offsetY == 0 && !MenuAaKeeps())) return;   // zero: the game has anti-aliasing off for this frame
    static int asked = -1; static UINT64 askedAt = 0; if (asked < 0 || g_presentIndex - askedAt >= 30) { askedAt = g_presentIndex; char e[8]; asked = GetEnvironmentVariableA("F4RHI_DLSSPHASES", e, sizeof e) ? atoi(e) : 0; }
    const float rx = g_renderRatio[0] > 0.3f && g_renderRatio[0] <= 1 ? g_renderRatio[0] : 1;
    int phases = asked > 0 ? asked : (int)ceilf(8.0f / (rx * rx) - 0.01f); if (asked <= 0 && phases < 32 && rx < 1 && RrActive()) phases = 32; /* Ray Reconstruction wants at least 32 (its guide, 3.6; docs/port/dlss_rr.md 4.3) */ if (phases > 128) phases = 128;
    if (phases != g_jitter.phases) { g_jitter.phases = phases; Log("DLSS: jitter sequence of %d phases (render width %.4f of the output)%s", phases, rx, phases <= 8 ? ": the game's own" : ""); }
    if (phases <= 8 && (*offsetX != 0 || *offsetY != 0)) return;   // (zero here: the game left them out, MenuAaKeeps)
    const unsigned i = g_jitter.index++ % (unsigned)phases + 1;
    *offsetX = (float)((HaltonAt(i, 2) * 2 - 1) / width); *offsetY = (float)((HaltonAt(i, 3) * 2 - 1) / height);
}
// A DLSS input as a picture in f4rhi_shots (console entry `dlssdump NAME`): kind 0 the colour (R11G11B10 floats, shown
// as they are, 0..1), 1 the motion vectors (grey = none; red is x, green is y, 16 levels a pixel of motion, so +-8
// pixels span the range; blue marks more than 8), 2 the depth (24 bits, shown as (1-d)^(1/8) so the far range is visible).
// Only the rendered rectangle is saved, at full size.
#include "burst_src.inl"   // F4RHI_BURST_SRC: what the picture of a "burst" was made from
static void DlssDumpOne(ID3D11Texture2D* source, const char* name, const char* what, int kind, UINT w, UINT h, float sx, float sy)
{
    D3D11_TEXTURE2D_DESC d; source->GetDesc(&d); ComPtr<ID3D11Device> device; source->GetDevice(&device); ComPtr<ID3D11DeviceContext> context; if (device) device->GetImmediateContext(&context); if (!context) return;
    D3D11_TEXTURE2D_DESC sd = d; sd.MipLevels = 1; sd.ArraySize = 1; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.MiscFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging; HRESULT hr = device->CreateTexture2D(&sd, nullptr, &staging); if (FAILED(hr)) { Log("DLSS dump: no staging copy of the %s (format %d): 0x%08lx", what, (int)d.Format, hr); return; }
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, nullptr);
    D3D11_MAPPED_SUBRESOURCE m; if (FAILED(hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) { Log("DLSS dump: the %s cannot be read (format %d): 0x%08lx", what, (int)d.Format, hr); return; }
    if (w > d.Width) w = d.Width; if (h > d.Height) h = d.Height;
    if (m.RowPitch < d.Width * 4) { context->Unmap(staging.Get(), 0); Log("DLSS dump: the %s has less than four bytes a pixel (format %d): left out", what, (int)d.Format); return; }
    const UINT row = (w * 3 + 3) & ~3u; std::vector<unsigned char> px((size_t)row * h);
    auto half = [](unsigned v) -> float { int e = (v >> 10) & 31, mnt = v & 1023; float f = e == 0 ? ldexpf((float)mnt, -24) : e == 31 ? 65504.0f : ldexpf((float)(mnt + 1024), e - 25); return (v & 0x8000) ? -f : f; };
    auto shortFloat = [](unsigned v, int bits) -> float { int e = v >> bits, mnt = v & ((1 << bits) - 1); return e == 0 ? ldexpf((float)mnt, -14 - bits) : e == 31 ? 65504.0f : ldexpf((float)(mnt + (1 << bits)), e - 15 - bits); };
    auto toByte = [](float v) -> unsigned char { return (unsigned char)(v <= 0 ? 0 : v >= 1 ? 255 : v * 255.0f + 0.5f); };
    double sum[3] = {}, most = 0; unsigned long long moving = 0;
    for (UINT y = 0; y < h; ++y) {
        const unsigned char* src = static_cast<const unsigned char*>(m.pData) + (size_t)m.RowPitch * y; unsigned char* dst = px.data() + (size_t)row * (h - 1 - y);
        for (UINT x = 0; x < w; ++x) { float r = 0, gr = 0, b = 0;
            if (kind == 0 && d.Format == DXGI_FORMAT_R11G11B10_FLOAT) { unsigned v; memcpy(&v, src + x * 4, 4); r = shortFloat(v & 0x7ff, 6); gr = shortFloat((v >> 11) & 0x7ff, 6); b = shortFloat(v >> 22, 5); sum[0] += r; sum[1] += gr; sum[2] += b; if (r > most) most = r; }
            else if (kind == 0 && d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) { unsigned short v[4]; memcpy(v, src + x * 8, 8); r = half(v[0]); gr = half(v[1]); b = half(v[2]); sum[0] += r; sum[1] += gr; sum[2] += b; if (r > most) most = r; }
            else if (kind == 0) { r = src[x * 4] / 255.0f; gr = src[x * 4 + 1] / 255.0f; b = src[x * 4 + 2] / 255.0f; }
            else if (kind == 1) { unsigned short v[2]; memcpy(v, src + x * 4, 4); float mx = half(v[0]) * sx, my = half(v[1]) * sy; float len = sqrtf(mx * mx + my * my); if (len > 0.05f) ++moving; if (len > most) most = len;
                r = 0.5f + mx / 16.0f; gr = 0.5f + my / 16.0f; b = len > 8 ? 1.0f : 0.5f; sum[0] += mx; sum[1] += my; }
            else if (kind == 3) { if (d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) { unsigned short v; memcpy(&v, src + x * 8 + 6, 2); r = half(v); } else if (d.Format == DXGI_FORMAT_R10G10B10A2_UNORM) r = (src[x * 4 + 3] >> 6) / 3.0f; else r = src[x * 4 + 3] / 255.0f; gr = b = r; sum[0] += r; }   // the fourth channel
            else { unsigned v; memcpy(&v, src + x * 4, 4); float z = (v & 0xffffff) / 16777215.0f; r = gr = b = powf(1 - z, 0.125f); sum[0] += z; }
            dst[x * 3] = toByte(b); dst[x * 3 + 1] = toByte(gr); dst[x * 3 + 2] = toByte(r); }
    }
    std::vector<unsigned char> raw; if (kind == 1 || kind == 2) { raw.resize((size_t)w * h * 4); for (UINT y = 0; y < h; ++y) memcpy(raw.data() + (size_t)w * 4 * y, static_cast<const unsigned char*>(m.pData) + (size_t)m.RowPitch * y, (size_t)w * 4); }   // motion (two halves) and depth (24 bits) as they are, beside the picture
    context->Unmap(staging.Get(), 0);
    char path[MAX_PATH]; GetModuleFileNameA(nullptr, path, sizeof path); char* slash = strrchr(path, '\\'); if (!slash) return;
    strcpy_s(slash + 1, sizeof path - (slash + 1 - path), "f4rhi_shots"); CreateDirectoryA(path, nullptr);
    size_t at = strlen(path);
    if (!raw.empty()) { snprintf(path + at, sizeof path - at, "\\%s_%s.raw", name, what); FILE* rf = nullptr; if (!fopen_s(&rf, path, "wb") && rf) { fprintf(rf, "RAW %u %u\n", w, h); fwrite(raw.data(), 1, raw.size(), rf); fclose(rf); } } snprintf(path + at, sizeof path - at, "\\%s_%s.bmp", name, what);
    BITMAPFILEHEADER fh = {}; BITMAPINFOHEADER ih = {}; fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + (DWORD)px.size();
    ih.biSize = sizeof ih; ih.biWidth = (LONG)w; ih.biHeight = (LONG)h; ih.biPlanes = 1; ih.biBitCount = 24;
    FILE* file = nullptr; if (fopen_s(&file, path, "wb") || !file) return;
    fwrite(&fh, sizeof fh, 1, file); fwrite(&ih, sizeof ih, 1, file); fwrite(px.data(), 1, px.size(), file); fclose(file);
    const double n = (double)w * h;
    if (kind == 0) Log("DLSS dump: %s_%s.bmp, %ux%u of a %ux%u texture (format %d): mean %.3f %.3f %.3f, greatest red %.2f", name, what, w, h, d.Width, d.Height, (int)d.Format, sum[0] / n, sum[1] / n, sum[2] / n, most);
    else if (kind == 1) Log("DLSS dump: %s_%s.bmp, %ux%u (format %d): %.1f%% of the pixels move more than 0.05 pixels, mean motion %.3f %.3f pixels, longest %.1f", name, what, w, h, (int)d.Format, 100.0 * moving / n, sum[0] / n, sum[1] / n, most);
    else Log("DLSS dump: %s_%s.bmp, %ux%u (format %d): mean %s %.5f", name, what, w, h, (int)d.Format, kind == 3 ? "fourth channel" : "depth", sum[0] / n);
}
// [mv hook 1 of 4] motion-vector debug views, the camera-motion fill and the export F4RHI_MvFlags (docs/port/motion_vectors.md)
#include "mv/mv_debug.inl"
#include "mv/mv_hook.inl"
// >>> F4RHI_DLSS_HDR hunk 1 of 2: DLSS on the linear scene colour before the image-space effects; export F4RHI_DlssHdr (docs/port/dlss_hdr.md)
static int MenuScaleBegin(void* rendererData, char* mgr); static int MenuScaleEnd(void* rendererData, char* mgr); static void MenuScaleOutput(void* rendererData, char* mgr);   // dlss/menu_scale.inl: F4RHI_MENUSCALE, the pause menu at the output size
static int PostScaleRestore(char* mgr);   // dlss/menu_scale.inl: F4RHI_POSTSCALE put back at F4RHI_DlssHdr stage 2
// F4RHI_DUMPRT="5,7,13" (a diagnostic, off): at each "shot NAME" these render targets (the game's numbers, taken through its table), as they are when the upscaler runs, as f4rhi_shots\NAME_rt<id>.bmp, and their fourth
// channel as NAME_rt<id>a.bmp, of the frame the shot shows
static void DumpTargets(const game::RendererData* rd, const UINT* rtIds, ID3D11Texture2D* colour, UINT width, UINT height)
{
    static char ids[64]; static const bool want = GetEnvironmentVariableA("F4RHI_DUMPRT", ids, sizeof ids) > 0; static char last[64] = "";
    if (!want || !g_shotName[0] || !strcmp(last, g_shotName)) return;
    strcpy_s(last, g_shotName); g_shotDumped = true; DlssDumpOne(colour, last, "in", 0, width, height, 0, 0);
    for (const char* c = ids; c && *c; c = strchr(c, ',') ? strchr(c, ',') + 1 : nullptr) { const int asked = atoi(c); if (asked < 0 || asked >= 101) continue; const UINT id = rtIds[asked]; if (id >= 101 || !rd->renderTargets[id].texture) { Log("target %d of the game: none (%u)", asked, id); continue; }
        char what[16]; sprintf_s(what, "rt%02d", asked); D3D11_TEXTURE2D_DESC td; rd->renderTargets[id].texture->GetDesc(&td); DlssDumpOne(rd->renderTargets[id].texture, last, what, 0, td.Width, td.Height, 0, 0); strcat_s(what, "a"); DlssDumpOne(rd->renderTargets[id].texture, last, what, 3, td.Width, td.Height, 0, 0); }
}
#include "dlss/dlss_hdr.inl"
// <<< F4RHI_DLSS_HDR
#include "dlss/load_scale.inl"   // F4RHI_LOADSCALE: loading screens drawn at the output size; export F4RHI_LoadScale
#include "dlss/menu_scale.inl"   // F4RHI_PIPBOYSCALE: the render scale kept with the Pip-Boy open, export F4RHI_PipboyScale; F4RHI_POSTSCALE: effects after DLSS at the output size
extern "C++" {   // (this stretch of the file is inside an extern "C" block; OptionsLog was declared outside it)
#include "options/options_glue.inl"   // the settings store inside this file: live changes, the "options:" log line, exports F4RHI_OptionCount / Info / Get / Set / Find
#include "classic/gamemenu.inl"      // ... and our rows on the Gameplay page of the settings
#include "classic/parts.inl"      // ... tests: whether a part of a list counts, what the cutaway costs
#include "options/options_window.inl"   // our options in a window of their own, drawn into the picture: Settings > Display > Ray tracing options, or F10
}
__declspec(dllexport) int __cdecl F4RHI_DlssGame(void* rendererData, void* renderTargetManager, unsigned sourceId, unsigned destId, float offsetX, float offsetY)
{
    static bool was = false; bool down = (KeyDownState(VK_SUBTRACT) & 0x8000) != 0;
    DlssOnInit();
    if (down && !was) { g_dlssOn = !g_dlssOn; Log("DLSS in place of the game's anti-aliasing: %s", g_dlssOn ? "on" : "off"); }
    was = down;
    if (RrAsked()) { static bool wasPlus = false; const bool plus = (KeyDownState(VK_ADD) & 0x8000) != 0;   // F4RHI_DLSS_RR hunk 8
        if (plus && !wasPlus) { g_rrOn = !g_rrOn; Log("DLSS Ray Reconstruction: %s", g_rrOn ? "on" : "off (own denoiser and Super Resolution)"); } wasPlus = plus; }
    if (!rendererData || !renderTargetManager || sourceId >= 101 || destId >= 101) return 0;
    if (LoadScaleInside()) return 0;   // F4RHI_LOADSCALE: a loading screen drawn at the output size: the game's own pass stands, nothing of ours runs or keeps history
    // >>> F4RHI_DLSS_HDR hunk 2 of 2: this frame's colour was upscaled before post-processing (depth and motion were taken there): the slot only passes its source on
    if (DlssHdrInside()) { const UINT* ids = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds);
        return ids[sourceId] < 101 && ids[destId] < 101 ? DlssHdrPassThrough(static_cast<const game::RendererData*>(rendererData), ids[sourceId], ids[destId], destId, ids[32]) : 0; }
    // <<< F4RHI_DLSS_HDR
    const bool wantFg = fg.most && sourceId == 2, wantSr = g_dlssOn && g_dlss;   // frame generation takes its depth and motion here whether or not Super Resolution is on
    const bool wantMv = MvWanted();   // [mv hook 2 of 4] the views and the fill work without DLSS and frame generation too
    if (!wantFg && !wantSr && !wantMv) return 0;
    // Menus and loading screens run this pass too (source target 1, from another thread, with the UI renderer active around
    // it): DLSS there crashed the game in Scaleform's end-of-frame query. Only the in-world chain (colour LUT into target 2) is taken.
    static const bool menusToo = EnvIs("F4RHI_DLSSMENUS", "1");
    if (sourceId != 2 && !menusToo) return 0;
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    const UINT* rtIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds);
    const UINT* dsIds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kDepthStencilTargetIds);
    UINT s = rtIds[sourceId], d = rtIds[destId], m = rtIds[32], ds = dsIds[game::DS_MAIN];
    if (s >= 101 || d >= 101 || m >= 101 || ds >= 13) return 0;
    F4RHI_DlssArgs a = {}; a.color = rd->renderTargets[s].texture; a.output = rd->renderTargets[d].texture; a.motion = rd->renderTargets[m].texture; a.depth = rd->depthStencilTargets[ds].texture;
    ComPtr<ID3D11Texture2D> fromView;   // the back buffer is known to the game by its view only
    if (!a.output) { ID3D11RenderTargetView* v = rd->renderTargets[d].rtView ? rd->renderTargets[d].rtView : destId == 0 ? rd->renderWindow[0].swapChainRenderTarget.rtView : nullptr;
        if (v) { ComPtr<ID3D11Resource> r; v->GetResource(&r); if (r) r.As(&fromView); a.output = fromView.Get(); } }
    static int said = 0;
    if (!a.color || !a.output || !a.motion || !a.depth) { if (said++ < 3) Log("DLSS: a texture is missing (source %u -> %u %p, destination %u -> %u %p, motion %p, depth %p)", sourceId, s, a.color, destId, d, a.output, a.motion, a.depth); return 0; }
    D3D11_TEXTURE2D_DESC in; a.color->GetDesc(&in);
    static float sign = 0; if (sign == 0) { char e[8]; sign = GetEnvironmentVariableA("F4RHI_DLSSJITTER", e, sizeof e) ? (float)atof(e) : 1.0f; if (sign == 0) sign = 1e-9f; }
    // Sign settled by measurement (2026-12-24, still view by day): this way round the picture is 10% sharper and changes 0.22
    // grey levels from one frame to the next; the other way round 1.03; the game's own pass 3.21.
    a.jitterX = offsetX * 0.5f * in.Width * sign; a.jitterY = -offsetY * 0.5f * in.Height * sign;
    // The engine's dynamic resolution (held by F4RHI_RENDERSCALE) draws the scene into the top-left ratio x size of its targets:
    // that rectangle is DLSS's input and the whole destination its output. Motion vectors are fractions of the rectangle.
    { const float* ratio = reinterpret_cast<const float*>(static_cast<const char*>(renderTargetManager) + VER(0xf88, 0xfb8));
      if (ratio[0] > 0.3f && ratio[0] < 1 && ratio[1] > 0.3f && ratio[1] < 1) { a.renderWidth = Drawn(in.Width, ratio[0]); a.renderHeight = Drawn(in.Height, ratio[1]); } }
    a.mvScaleX = (float)(a.renderWidth ? a.renderWidth : in.Width); a.mvScaleY = (float)(a.renderHeight ? a.renderHeight : in.Height);
    // Create flags. The motion vectors are one per render pixel, in the same top-left rectangle as the colour (target 32 is
    // drawn with the scene), so DLSS must be told they are "low resolution": without the flag it reads them at output
    // positions, which is the same thing only when the render size is the output size. Colour is tone-mapped (not HDR),
    // depth is not inverted, the vectors carry no jitter. F4RHI_DLSSFLAGS=<number> names the bits instead (for comparison).
    static int flags = -1; if (flags < 0) { char e[8]; flags = GetEnvironmentVariableA("F4RHI_DLSSFLAGS", e, sizeof e) ? atoi(e) : 16; }
    a.flags = flags;
    MvFrame mvf; if (wantMv) mvf = MvBefore(a.color, a.depth, a.motion, a.output, a.renderWidth, a.renderHeight);   // [mv hook 3 of 4] before anything reads the motion
    ground::Take(a.depth, a.renderWidth ? a.renderWidth : in.Width, a.renderHeight ? a.renderHeight : in.Height);
    if (wantFg) FgTake(a.depth, a.motion, a.renderWidth ? a.renderWidth : in.Width, a.renderHeight ? a.renderHeight : in.Height, offsetX, offsetY);
    if (!wantSr) { if (wantMv) MvAfter(mvf); return 0; }   // [mv hook 4 of 4, with the line after F4RHI_Dlss below]
    static UINT64 last = 0; a.reset = g_presentIndex > last + 2; last = g_presentIndex;   // not called for a while (a menu, a loading screen): the history is stale
    {   // a camera cut (a fast travel without a loading screen, a console move, a change of view): the history is of another place
        static float was[6]; static bool have = false; static long cuts = 0; CameraRead cam; CameraPick pick; FgCam c;
        if (ReadCameraCache(&cam, &pick) && FgReadCamera(pick.picked, &c)) {
            const float dx = c.pos[0] - was[0], dy = c.pos[1] - was[1], dz = c.pos[2] - was[2], turn = c.dir[0] * was[3] + c.dir[1] * was[4] + c.dir[2] * was[5];
            if (have && !a.reset && (dx * dx + dy * dy + dz * dz > (classic::On() ? 4000.0f * 4000.0f : 400.0f * 400.0f) || turn < 0.5f)) { a.reset = 1; if (cuts++ < 20) Log("DLSS: camera cut (moved %.0f units, turned to %.2f of the old direction): history dropped", sqrtf(dx * dx + dy * dy + dz * dz), turn); }
            memcpy(was, c.pos, 12); memcpy(was + 3, c.dir, 12); have = true;
            UpCamera(c);
        }
    }
    if (g_dlssDump[0]) { const UINT w = a.renderWidth ? a.renderWidth : in.Width, h = a.renderHeight ? a.renderHeight : in.Height; char name[48]; strcpy_s(name, g_dlssDump); g_dlssDump[0] = 0;
        Log("DLSS dump %s: render %ux%u, jitter %.4f %.4f pixels, motion scale %.0f %.0f, reset %d", name, w, h, a.jitterX, a.jitterY, a.mvScaleX, a.mvScaleY, a.reset);
        DlssDumpOne(a.color, name, "colour", 0, w, h, 0, 0); DlssDumpOne(a.motion, name, "motion", 1, w, h, a.mvScaleX, a.mvScaleY); DlssDumpOne(a.depth, name, "depth", 2, w, h, 0, 0); }
    DumpTargets(rd, rtIds, a.color, in.Width, in.Height);
    if (RrActive()) RrCollect(rd, rtIds);   // F4RHI_DLSS_RR hunk 8: this frame's G-buffer and camera for the guide pass
    if (a.color) { D3D11_TEXTURE2D_DESC bo; a.output->GetDesc(&bo); BurstSources(a.color, a.renderWidth ? a.renderWidth : in.Width, a.renderHeight ? a.renderHeight : in.Height, bo.Width, bo.Height); }   // F4RHI_BURST_SRC (a diagnostic, off)
    int ok = F4RHI_Dlss(&a);
    if (wantMv) MvAfter(mvf);   // [mv hook 4 of 4] the view is drawn over the output
    if (ok) MenuScaleDlssWrote();   // F4RHI_MENUSCALE part D2: this frame's picture was upscaled
    if (ok) SharpenAfter(a.output, rd->renderTargets[d].rtView ? rd->renderTargets[d].rtView : destId == 0 ? rd->renderWindow[0].swapChainRenderTarget.rtView : nullptr, rd, m, a.mvScaleX / in.Width, a.mvScaleY / in.Height);   // F4RHI_SHARPEN
    if (ok) PostScaleAfter(rd, renderTargetManager, destId, ds, a.renderWidth, a.renderHeight);   // F4RHI_POSTSCALE: an effect after this slot (bokeh: VATS, aiming, dialogue) reads an output-size picture
    static long done = 0, failed = 0; (ok ? done : failed)++;
    if ((done + failed) % 600 == 20) { D3D11_TEXTURE2D_DESC o; a.output->GetDesc(&o); Log("DLSS: in the game %ld frames, failed %ld; source target %u (format %d, %ux%u) to target %u (format %d), game jitter %.5f %.5f", done, failed, sourceId, (int)in.Format, in.Width, in.Height, destId, (int)o.Format, offsetX, offsetY); }
    return ok;
}

// Proves the two devices can hand a frame to each other: Direct3D 11 fills a shared texture with one colour, Direct3D 12
// copies it into a second shared texture on its own command list, Direct3D 11 copies that into `target`. The shared fence
// orders the three steps. Returns 1 when every call succeeded; the caller checks the colour that arrives.
__declspec(dllexport) int __stdcall F4RHI_BridgeSelfTest(ID3D11Texture2D* target, const float* colour)
{
    if (g.mode != 2 || !target || !colour) return 0;
    D3D11_TEXTURE2D_DESC d; target->GetDesc(&d);
    ComPtr<ID3D11Texture2D> a11, b11; ComPtr<ID3D12Resource> a12, b12; ComPtr<ID3D11RenderTargetView> rtv;
    HRESULT hr;
    if (FAILED(hr = CreateSharedTexture(d, a11, a12)) || FAILED(hr = CreateSharedTexture(d, b11, b12))) { Log("self test: shared texture -> 0x%08lx", hr); return 0; }
    if (FAILED(hr = g.device11->CreateRenderTargetView(a11.Get(), nullptr, &rtv))) return 0;
    // 1. Direct3D 11 draws, then signals
    g.context11->ClearRenderTargetView(rtv.Get(), colour);
    UINT64 drawn = ++g.fenceValue;
    if (FAILED(hr = Signal11(drawn))) { Log("self test: D3D11 Signal -> 0x%08lx", hr); return 0; }
    g.context11->Flush();
    // 2. Direct3D 12 waits for that, copies, then signals
    subq::Wait(g.queue.Get(), g.fence12.Get(), drawn);
    g.allocator->Reset(); subq::BeforeReset(g.list.Get()); g.list->Reset(g.allocator.Get(), nullptr);
    Transition(a12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(b12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    g.list->CopyResource(b12.Get(), a12.Get());
    Transition(a12.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    Transition(b12.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    if (FAILED(hr = g.list->Close())) { Log("self test: list Close -> 0x%08lx", hr); return 0; }
    ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists);
    UINT64 copied = ++g.fenceValue;
    if (FAILED(hr = subq::Signal(g.queue.Get(), g.fence12.Get(), copied))) { Log("self test: D3D12 Signal -> 0x%08lx", hr); return 0; }
    // 3. Direct3D 11 waits for that, then uses the result
    if (FAILED(hr = Wait11(copied))) { Log("self test: D3D11 Wait -> 0x%08lx", hr); return 0; }
    g.context11->CopyResource(target, b11.Get());
    g.context11->Flush();
    // the textures go out of scope here: let Direct3D 12 finish with them first
    HANDLE done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    g.fence12->SetEventOnCompletion(copied, done); WaitForSingleObject(done, 5000); CloseHandle(done);
    hr = g.device12->GetDeviceRemovedReason();
    Log("self test: %ux%u format %d shared both ways, fence at %llu, device state 0x%08lx", d.Width, d.Height, (int)d.Format, copied, hr);
    return SUCCEEDED(hr) ? 1 : 0;
}

// GGX lighting (F4RHI_GGX=1 or 2): the light and composite shaders the game creates on this device are recognised by
// hash and replaced (lighting/ggx_hook.cpp). Off in the code (then nothing is hooked), on in the play configuration. The hook sits in the function
// tables of the device and context the game is handed. Draw packets (F4RHI_GeoDraw) carry no shader: the shaders of a
// run are bound with PSSetShader before it, through the same table, so both modes reach packet draws as well.
static void GgxStart(ID3D11Device** device, ID3D11DeviceContext** context)
{
    { static bool once = false; if (!once) { once = true; metal::Start(); } }
    if (device && *device && Ggx_Init([](const char* line) { Log("%s", line); })) {
        Ggx_OnReplace(N11_PsoAlias);   // the pipeline plan names the game's shaders (rhi/native/n11_plan.h)
        Ggx_Attach(*device, context ? *context : nullptr);
        N11_SetTuning(9, GameNew() ? 1.0f : 0.0f);   // the game's order of the constants, for the shaders that serve both versions (rhi/lighting/df_light.hlsl)
    }
}

// Same parameters and meaning as D3D11CreateDeviceAndSwapChain.
__declspec(dllexport) HRESULT __stdcall F4RHI_CreateDeviceAndSwapChain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType, HMODULE software, UINT flags,
                                                                       const D3D_FEATURE_LEVEL* levels, UINT levelCount, UINT sdkVersion,
                                                                       const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain, ID3D11Device** device,
                                                                       D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
{
    if (desc) g_gameWindow = desc->OutputWindow;
    TestSettings(true);
    Log("F4RHI_CreateDeviceAndSwapChain: %ux%u, format %d, usage 0x%x, buffers %u, windowed %d, swap effect %d, flags 0x%x",
        desc ? desc->BufferDesc.Width : 0, desc ? desc->BufferDesc.Height : 0, desc ? (int)desc->BufferDesc.Format : 0, desc ? desc->BufferUsage : 0,
        desc ? desc->BufferCount : 0, desc ? desc->Windowed : 0, desc ? (int)desc->SwapEffect : 0, desc ? desc->Flags : 0);
    // F4RHI_MODE: unset = two devices (the default), "dx11" = Direct3D 11 only, "on12" = the game on D3D11On12
    if (desc && swapChain && device && context && EnvIs("F4RHI_MODE", "on12")) {
        HRESULT hr = CreateOn12(adapter, flags, desc, swapChain, device, level, context);
        if (SUCCEEDED(hr)) { Log("mode: Direct3D 12 (game calls via D3D11On12)"); GgxStart(device, context); return hr; }
        Log("Direct3D 12 path failed (0x%08lx); falling back to Direct3D 11", hr);
        g = State();
    }
    IDXGIAdapter* const gameAdapter = adapter;   // (the native block may name another; the Direct3D 11 path below starts from the game's again)
    if (desc && swapChain && device && context && EnvIs("F4RHI_MODE", "native")) {   // the game's Direct3D 11 calls carried out on Direct3D 12 by our own layer (rhi/native)
        N11_SetLog([](const char* line) { Log("%s", line); });
        if (EnvIs("F4RHI_D3D12_DEBUG", "1")) { ComPtr<ID3D12DeviceRemovedExtendedDataSettings> dred; if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dred)))) { dred->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON); dred->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON); Log("Direct3D 12 command history and page-fault records on"); } }
        if (EnvIs("F4RHI_D3D12_DEBUG", "1")) { ComPtr<ID3D12Debug> dbg; HRESULT dh = D3D12GetDebugInterface(IID_PPV_ARGS(&dbg));
            if (FAILED(dh)) { HRESULT first = dh; D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr); dh = D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)); Log("debug layer: first ask 0x%08lx, after the runtime was loaded 0x%08lx", first, dh); } if (SUCCEEDED(dh)) { dbg->EnableDebugLayer(); Log("Direct3D 12 debug layer on"); } else Log("Direct3D 12 debug layer not available (0x%08lx)", dh);
            char where[MAX_PATH] = "not loaded"; if (HMODULE core = GetModuleHandleA("D3D12Core.dll")) GetModuleFileNameA(core, where, sizeof where); Log("Direct3D 12 runtime: %s", where);
            const unsigned* ver = (const unsigned*)GetProcAddress(GetModuleHandleA(nullptr), "D3D12SDKVersion"); const char* const* sdkPath = (const char* const*)GetProcAddress(GetModuleHandleA(nullptr), "D3D12SDKPath");
            Log("executable exports: D3D12SDKVersion %u, D3D12SDKPath %s", ver ? *ver : 0, sdkPath && !BadRead(*sdkPath, 4) ? *sdkPath : "(none)"); }
        if (!EnvIs("F4RHI_PSOCACHE", "0")) {   // pipeline states kept on disk between runs, beside the executable (rhi/native/n11_cache.h); N11_Create reads the file
            wchar_t file[MAX_PATH + 32]; DWORD n = GetModuleFileNameW(nullptr, file, MAX_PATH); if (n >= MAX_PATH) n = 0;
            while (n && file[n - 1] != L'\\') --n;
            if (n) { wcscpy(file + n, L"f4rhi_pipelines.bin"); N11_SetPipelineCache(file); Log("pipeline cache file: %ls", file); }
        }
        // Replacement shaders (rhi/native/n11_dxil.h, docs/port/shaders_dxc_stage1.md): F4RHI_DXIL=1 names f4rhi_shaders.bin
        // beside the executable. Without it the layer still reads a package F4RHI_DXIL_PACKAGE names; F4RHI_DXIL=0: none.
        if (EnvIs("F4RHI_DXIL", "1") && !GetEnvironmentVariableW(L"F4RHI_DXIL_PACKAGE", nullptr, 0)) {
            wchar_t file[MAX_PATH + 32]; DWORD n = GetModuleFileNameW(nullptr, file, MAX_PATH); if (n >= MAX_PATH) n = 0;
            while (n && file[n - 1] != L'\\') --n;
            if (n) { wcscpy(file + n, L"f4rhi_shaders.bin"); N11_SetShaderPackage(file); Log("shader package file: %ls", file); }
            // The file is made from the shaders of the installed game. Steam can change the game's version afterwards: then it is the other version's (their numbers differ: 2013 and 2016)
            UINT32 head[4] = {}; if (FILE* f = n ? _wfopen(file, L"rb") : nullptr) { if (fread(head, 1, sizeof head, f) != sizeof head) head[3] = 0; fclose(f); }
            if (GameKnown() && head[3] == VER(2016u, 2013u)) {
                Log("shader package file: made from another version of the game (%u shaders): the setup has to run again", head[3]);
                if (!g_background) MessageBoxA(nullptr, "Your Fallout 4 has another version now than when the renderer was installed. The picture can be wrong and the game can stutter.\n\nClose the game, start Install.cmd again and click \"Install\".", "Fallout 4 RT", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
            }
        }
        // F4RHI_ADAPTER=<part of an adapter's name>: that adapter instead of the one the game chose. For unattended runs on
        // a machine with two GPUs: with no display attached the game's choice (adapter 0) can be the integrated one.
        // Not set (or "auto"): the adapter Windows ranks first for high performance (the discrete card of a machine that also
        // has an integrated one), software adapters left out. F4RHI_ADAPTER=game: the game's own choice, as before.
        ComPtr<IDXGIAdapter1> named; char want[64] = "";
        if (!GetEnvironmentVariableA("F4RHI_ADAPTER", want, sizeof want) || !want[0] || !_stricmp(want, "auto")) {
            want[0] = 0; ComPtr<IDXGIFactory6> f6; DXGI_ADAPTER_DESC1 d = {}; char name[128] = "";
            if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&f6))) && f6 && f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&named)) == S_OK && named &&
                SUCCEEDED(named->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                WideCharToMultiByte(CP_ACP, 0, d.Description, -1, name, sizeof name, nullptr, nullptr);
                Log("adapter (%s, %.0f MB) taken: Windows' first for high performance (F4RHI_ADAPTER is not set; =game keeps the game's choice, =<part of a name> picks one)", name, d.DedicatedVideoMemory / 1048576.0);
                adapter = named.Get();
            } else { named.Reset(); Log("adapter: no high-performance choice from Windows; the game's choice stays"); }
        } else if (!_stricmp(want, "game")) { want[0] = 0; Log("adapter: the game's choice (F4RHI_ADAPTER=game)"); }
        if (want[0]) {
            ComPtr<IDXGIFactory1> f; CreateDXGIFactory1(IID_PPV_ARGS(&f));
            for (UINT i = 0; f && !named && f->EnumAdapters1(i, &named) == S_OK; ++i) {
                DXGI_ADAPTER_DESC1 d = {}; named->GetDesc1(&d); char name[128] = ""; WideCharToMultiByte(CP_ACP, 0, d.Description, -1, name, sizeof name, nullptr, nullptr);
                bool match = false; for (const char* s = name; *s && !match; ++s) match = _strnicmp(s, want, strlen(want)) == 0;
                if (match) Log("adapter %u (%s) taken, from F4RHI_ADAPTER", i, name); else named.Reset();
            }
            if (named) adapter = named.Get(); else Log("F4RHI_ADAPTER=%s: no such adapter; the game's choice stays", want);
        }
        HdrOutBefore();   // F4RHI_HDR hunk 6 of 6: what is asked of the layer's swap chain; HdrOutAfter below reads what it became
        HRESULT hrn = EnvIs("F4RHI_TEST_NATIVEFAIL", "1") ? E_FAIL : N11_Create(adapter, flags, desc, swapChain, device, level, context);   // (the test switch: the fallback below without a machine that lacks Direct3D 12)
        if (FAILED(hrn)) {
            // No Direct3D 12 device or swap chain here (an old card or driver). The game does not look at the result of
            // this call, so a failure handed back is a fault a moment later: go on in plain Direct3D 11 instead, with
            // none of the play configuration's defaults (they all need native mode). What f4rhi.ini asks for stays asked.
            Log("native mode failed (0x%08lx): this machine cannot run the Direct3D 12 renderer. The game goes on in Direct3D 11 as without f4rhi.dll's features (no ray tracing, no DLSS, no HDR output)", hrn);
            f4opt::StopDefaults(); SetEnvironmentVariableA("F4RHI_MODE", "dx11"); g_frameTimeFlags.store(FrameTimeEnv());
            g = State(); adapter = gameAdapter; named.Reset();
            if (swapChain) *swapChain = nullptr; if (device) *device = nullptr; if (context) *context = nullptr;
            {   // The reason in plain words, in the log every time and in a message box once per install (f4opt::NoticeOnce
                // keeps "F4RHI_NOTICE_NATIVE=1" in f4rhi.ini). Never under F4RHI_BACKGROUND: nobody is there to press OK.
                const HRESULT probe = D3D12CreateDevice(gameAdapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr);   // (asks without making a device)
                const char* why = EnvIs("F4RHI_TEST_NATIVEFAIL", "1") ? "This is the test switch F4RHI_TEST_NATIVEFAIL=1; nothing is wrong with the machine."
                    : FAILED(probe) ? "The graphics card or its driver does not offer Direct3D 12 (feature level 11_0). A newer card or driver is needed."
                    : hrn == DXGI_ERROR_DEVICE_REMOVED || hrn == DXGI_ERROR_DRIVER_INTERNAL_ERROR ? "The graphics driver failed while the Direct3D 12 device was being set up. Updating the driver usually cures this."
                    : hrn == E_OUTOFMEMORY ? "There was not enough memory or video memory to set up Direct3D 12."
                    : "Direct3D 12 is available, but its device or swap chain could not be set up. Updating the graphics driver usually cures this.";
                Log("native mode: reason given to the player: %s (Direct3D 12 probe 0x%08lx)", why, probe);
                if (g_background) Log("native mode: no message box (F4RHI_BACKGROUND)");
                else if (f4opt::NoticeOnce("F4RHI_NOTICE_NATIVE")) {
                    char text[900]; sprintf_s(text, "f4rhi could not start its Direct3D 12 renderer (error 0x%08lx).\n\n%s\n\nThe game will run with its original Direct3D 11 renderer: no ray tracing, no DLSS, no HDR output. "
                        "Details are in f4rhi.log beside f4rhi.dll.\n\nThis message is shown once; delete the line F4RHI_NOTICE_NATIVE=1 from f4rhi.ini to see it again.", hrn, why);
                    MessageBoxA(nullptr, text, "Fallout 4 - f4rhi", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
                } else Log("native mode: no message box (shown before: F4RHI_NOTICE_NATIVE=1 in f4rhi.ini, or F4RHI_INI=0)");
            }
        } else {
        if (EnvIs("F4RHI_D3D12_DEBUG", "1")) N11_Trace(1);
        g.mode = 3; g.device11 = *device; g.context11 = *context;
        g.device12 = N11_Device12(); g.queue = N11_Queue12();   // the Direct3D 12 passes use the layer's own device and queue
        if (FAILED(hrn = g.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.allocator))) || FAILED(hrn = g.device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator.Get(), nullptr, IID_PPV_ARGS(&g.list))) ||
            FAILED(hrn = g.device12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence12)))) { Log("native mode: objects for the Direct3D 12 passes -> 0x%08lx", hrn); return hrn; }
        g.list->Close();
        { D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {}; if (SUCCEEDED(g.device12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5))) Log("raytracing tier: %d (11 = DXR 1.1, inline ray tracing)", (int)o5.RaytracingTier); } Log("mode: native Direct3D 12 (the game's Direct3D 11 calls carried out by rhi/native)");
        {   // Which Direct3D 12 runtime this is (rhi/loader/runtime12.inl): FSR 4 is offered from Shader Model 6.6 on
            char core[MAX_PATH] = "?", said[160] = ""; if (const HMODULE m = GetModuleHandleA("D3D12Core.dll")) GetModuleFileNameA(m, core, sizeof core); GetEnvironmentVariableA("F4RHI_RUNTIME_SAID", said, sizeof said);
            D3D12_FEATURE_DATA_SHADER_MODEL sm = { D3D_SHADER_MODEL_6_6 }; if (FAILED(g.device12->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof sm))) sm.HighestShaderModel = D3D_SHADER_MODEL_6_5;
            Log("Direct3D 12 runtime: %s, shader model %d.%d%s%s%s", core, sm.HighestShaderModel >> 4, sm.HighestShaderModel & 15, sm.HighestShaderModel < 0x66 ? " (FSR 4 needs 6.6)" : " or newer", said[0] ? "; loader: " : "", said); }
        if (desc && (!EnvIs("F4RHI_DLSS", "0") || FgAsked())) { UpscalerStart(*device, desc->BufferDesc.Width, desc->BufferDesc.Height); DlssMipBias(); }   // NGX on the Direct3D 12 device (frame generation needs it too; Super Resolution stays off with F4RHI_DLSS=0)
        cards::Ask(nullptr);
        g_hdrChain = *swapChain; HdrOutAfter(*swapChain, *device); HdrOutPlain(*device);   // F4RHI_HDR: before frame generation reads the swap chain's format
        FgInit(*swapChain, desc ? desc->OutputWindow : nullptr);   // F4RHI_FG: nothing unless set
        ReflexInit(desc ? desc->OutputWindow : nullptr);           // F4RHI_REFLEX: nothing unless set
        ComPtr<IDXGISwapChain> own; own.Attach(*swapChain); *swapChain = new ProxySwapChain(own);
        GgxStart(device, context);
        return hrn;
        }   // (native mode started)
    }
    ComPtr<IDXGIAdapter1> named11; { char want[64] = "";   // F4RHI_ADAPTER, as in native mode above (a named adapter goes with driver type "unknown")
        if (GetEnvironmentVariableA("F4RHI_ADAPTER", want, sizeof want) && want[0]) {
            ComPtr<IDXGIFactory1> f; CreateDXGIFactory1(IID_PPV_ARGS(&f));
            for (UINT i = 0; f && !named11 && f->EnumAdapters1(i, &named11) == S_OK; ++i) {
                DXGI_ADAPTER_DESC1 d = {}; named11->GetDesc1(&d); char name[128] = ""; WideCharToMultiByte(CP_ACP, 0, d.Description, -1, name, sizeof name, nullptr, nullptr);
                bool match = false; for (const char* s = name; *s && !match; ++s) match = _strnicmp(s, want, strlen(want)) == 0;
                if (match) Log("adapter %u (%s) taken, from F4RHI_ADAPTER", i, name); else named11.Reset();
            }
            if (named11) { adapter = named11.Get(); driverType = D3D_DRIVER_TYPE_UNKNOWN; } else Log("F4RHI_ADAPTER=%s: no such adapter; the game's choice stays", want);
        } }
    if (f4opt::Env("F4RHI_HDR", nullptr, 0)) Log("HDR output: F4RHI_HDR needs native mode (F4RHI_MODE=native); off");
    HRESULT hr = D3D11CreateDeviceAndSwapChain(adapter, driverType, software, flags, levels, levelCount, sdkVersion, desc, swapChain, device, level, context);
    Log("Direct3D 11 device and swap chain -> 0x%08lx", hr);
    if (FAILED(hr) || !swapChain || !*swapChain) return hr;
    if (device && context && *device && *context && !EnvIs("F4RHI_MODE", "dx11")) {
        HRESULT hr12 = CreateSecondDevice(*device, *context);
        if (SUCCEEDED(hr12)) { g.mode = 2; Log("mode: two devices (game on Direct3D 11, Direct3D 12 device beside it, shared fence)"); }
        else { Log("second device failed (0x%08lx); Direct3D 11 only", hr12); g = State(); }
    }
    if (g.mode == 0) Log("mode: Direct3D 11 only");
    if (device && *device && desc && !EnvIs("F4RHI_DLSS", "0")) ProbeDlss(*device, desc->BufferDesc.Width, desc->BufferDesc.Height);
    ComPtr<IDXGISwapChain> direct; direct.Attach(*swapChain);   // the proxy measures frame times in every mode
    *swapChain = new ProxySwapChain(direct);
    FgInit(nullptr, nullptr);   // F4RHI_FG outside native mode: one line in the log, nothing else
    GgxStart(device, context);
    return hr;
}

// For later stages and for tools: the D3D12 objects under the game's D3D11 device. Null in pass-through mode. No AddRef.
__declspec(dllexport) void* __stdcall F4RHI_GetD3D12Device() { return g.device12.Get(); }
__declspec(dllexport) void* __stdcall F4RHI_GetD3D12Queue() { return g.queue.Get(); }
__declspec(dllexport) int __stdcall F4RHI_DlssAvailable() { return g_dlss; }
__declspec(dllexport) int __stdcall F4RHI_Mode() { return g.mode; }   // 0 Direct3D 11 only, 1 D3D11On12, 2 two devices, 3 native Direct3D 12

// Draw packets (native/f4geo.h, docs/port/native_geometry.md): the game's geometry loops hand each draw over as one
// record. Native mode only; F4RHI_GEO=0 keeps the game on its Direct3D 11 calls (for comparison).
__declspec(dllexport) int __cdecl F4RHI_GeoBegin(const F4GeoRun* run)
{
    scenejobs::EarlyAsk();   // F4RHI_SCENEEARLY: the frame's registrations are in
    static int on = -1; if (on < 0) { on = g.mode == 3 && !EnvIs("F4RHI_GEO", "0"); Log("draw packets: %s", on ? "on (the game's command-buffer replay records straight into the Direct3D 12 list)" : g.mode == 3 ? "off (F4RHI_GEO=0)" : "off (not native mode)"); }
    int r = on && g.mode == 3 && !g_geoHold ? N11_GeoBegin(run) : 0;
    if (r) { t_runPackets = 0; ++t_runId; t_bucketState = 0; }
    return r;
}
__declspec(dllexport) void __cdecl F4RHI_GeoDraw(const F4GeoDraw* draw)
{
    if (!draw->drawCount) {   // a command with more than 16 textures or 8 buffer views sends the first ones ahead as a packet that only sets state
        if (!g_geoStateOnly++) Log("draw packets: first state-only packet (a command with more than 16 textures or 8 buffer views): %u textures, %u views", draw->texCount, draw->resCount);
    }
    // F4RHI_GEO_SPLIT=N (test only): a packet with more than N textures or N buffer views is sent the way the game sends one with more than
    // 16 or 8: what the game has gathered at that point (constants, pixel b2, the first N) ahead as a state-only packet, the rest with the draws.
    if (g_geoSplit < 0) { char t[8]; g_geoSplit = GetEnvironmentVariableA("F4RHI_GEO_SPLIT", t, sizeof t) ? atoi(t) : 0; if (g_geoSplit > 0) Log("draw packets: split after %d textures or views (F4RHI_GEO_SPLIT, test)", g_geoSplit); }
    const int split = g_geoSplit;
    if (split > 0 && draw->drawCount && (draw->texCount > (unsigned)split || draw->resCount > (unsigned)split)) {
        F4GeoDraw a, b = *draw; memset(&a, 0, offsetof(F4GeoDraw, res));
        a.bonesCur = b.bonesCur; a.bonesPrev = b.bonesPrev; a.bonesPrevBuffer = b.bonesPrevBuffer; a.boneBytes = b.boneBytes; a.vsGeom = b.vsGeom; a.vsGeomBytes = b.vsGeomBytes;
        a.psGeom = b.psGeom; a.psGeomData = b.psGeomData; a.psGeomBytes = b.psGeomBytes; a.set = b.set & F4GEO_SET_PS_B2;
        b.bonesCur = b.bonesPrev = nullptr; b.bonesPrevBuffer = nullptr; b.boneBytes = 0; b.vsGeom = nullptr; b.vsGeomBytes = 0; b.psGeom = nullptr; b.psGeomData = nullptr; b.psGeomBytes = 0; b.set &= ~(unsigned)F4GEO_SET_PS_B2;
        if (draw->texCount > (unsigned)split) {
            a.texCount = split; memcpy(a.tex, draw->tex, split * sizeof a.tex[0]); b.texCount = draw->texCount - split; memmove(b.tex, draw->tex + split, b.texCount * sizeof b.tex[0]);
        } else {
            a.texCount = draw->texCount; memcpy(a.tex, draw->tex, a.texCount * sizeof a.tex[0]); b.texCount = 0;
            a.resCount = split; memcpy(a.res, draw->res, split * sizeof a.res[0]); b.resCount = draw->resCount - split; memmove(b.res, draw->res + split, b.resCount * sizeof b.res[0]);
        }
        F4RHI_GeoDraw(&a); F4RHI_GeoDraw(&b); return;
    }
    if (draw->texCount > g_geoMaxTex) g_geoMaxTex = draw->texCount;
    if (draw->resCount > g_geoMaxRes) g_geoMaxRes = draw->resCount;
    ++t_runPackets;
    if (g_geoBuckets.on && OnMainThread()) {   // F4RHI_GEOSTATS=1: how many different "buckets" a frame's packets fall into (docs/port/native_culling.md)
        auto mix = [](unsigned long long h, unsigned long long v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); return h; };
        // state a packet does not name stays as the last packet of the run left it; the run itself stands for the technique (shaders, targets), which packets do not carry
        if (draw->set & (F4GEO_SET_LAYOUT | F4GEO_SET_BLEND | F4GEO_SET_RASTER | F4GEO_SET_DEPTH) || !t_bucketState) {
            static thread_local void* cur[4]; static thread_local unsigned ref; if (!t_bucketState) { memset(cur, 0, sizeof cur); ref = 0; }
            if (draw->set & F4GEO_SET_LAYOUT) cur[0] = draw->inputLayout; if (draw->set & F4GEO_SET_BLEND) cur[1] = draw->blend; if (draw->set & F4GEO_SET_RASTER) cur[2] = draw->raster;
            if (draw->set & F4GEO_SET_DEPTH) { cur[3] = draw->depthStencil; ref = draw->stencilRef; }
            unsigned long long h = mix(1, t_runId); for (void* p : cur) h = mix(h, (unsigned long long)(size_t)p); t_bucketState = mix(h, ref) | 1;
        }
        if (draw->texCount || draw->resCount || !t_bucketViews) {
            static thread_local unsigned long long tex[16], res[2][32]; static thread_local unsigned long long run = 0; if (run != t_runId) { run = t_runId; memset(tex, 0, sizeof tex); memset(res, 0, sizeof res); }
            for (unsigned i = 0; i < draw->texCount; ++i) if (draw->tex[i].slot < 16) tex[draw->tex[i].slot] = mix((unsigned long long)(size_t)draw->tex[i].srv, (unsigned long long)(size_t)draw->tex[i].sampler);
            for (unsigned i = 0; i < draw->resCount; ++i) if (draw->res[i].stage < 2 && draw->res[i].slot < 32) res[draw->res[i].stage][draw->res[i].slot] = (unsigned long long)(size_t)draw->res[i].srv;
            unsigned long long h = 7; for (auto v : tex) h = mix(h, v); for (auto& s : res) for (auto v : s) h = mix(h, v); t_bucketViews = h | 1;
        }
        if (draw->drawCount) { ++g_geoBuckets.packets; g_geoBuckets.state.insert(t_bucketState); g_geoBuckets.full.insert(mix(t_bucketState, t_bucketViews)); }
    }
    if (cutobj::stat.load(std::memory_order_relaxed)) cutobj::Drawn(draw);
    N11_GeoDraw(draw);
}
__declspec(dllexport) void __cdecl F4RHI_GeoEnd()
{
    N11_GeoEnd();
    unsigned n = t_runPackets, bin = 0; while (bin < 9 && (2u << bin) <= n) ++bin;   // 1, 2-3, 4-7, ... 256-511, 512 and more
    if (n) { g_runBins[bin].fetch_add(1, std::memory_order_relaxed); g_runBinPackets[bin].fetch_add(n, std::memory_order_relaxed); } else g_runEmpty.fetch_add(1, std::memory_order_relaxed);
    t_bucketViews = 0;
}

}   // extern "C"

// hitch-s1b: can [p, p + n) be read? Asked of the memory manager; nothing is touched (IsBadReadPtr finds out by faulting).
static bool BadRead(const void* p, size_t n)
{
    const char* at = static_cast<const char*>(p); const char* const end = at + n;
    while (at < end) {
        MEMORY_BASIC_INFORMATION m; if (!VirtualQuery(at, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !(m.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return true;
        at = static_cast<const char*>(m.BaseAddress) + m.RegionSize;
    }
    return false;
}
// Writes the first few access violations anywhere in the process to the log: where, in which module, reading what.
static LONG CALLBACK LogFault(EXCEPTION_POINTERS* e)
{
    static std::atomic<int> count{ 0 };
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    // hitch-s1b: this handler's own work must not come back into it (IsBadReadPtr probed the stack by faulting inside
    // KERNEL32, and every probe was logged as an access violation of its own: 11 lines after the one that mattered)
    static thread_local bool inside = false; if (inside) return EXCEPTION_CONTINUE_SEARCH;
    struct Inside { Inside() { inside = true; } ~Inside() { inside = false; } } guard;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && count.fetch_add(1) < 12) {
        HMODULE m = nullptr; char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)r->ExceptionAddress, &m) && m) GetModuleFileNameA(m, name, sizeof name);
        const char* base = strrchr(name, '\\');
        Log("access violation at %p (%s + 0x%llx), %s address %p, thread %lu", r->ExceptionAddress, base ? base + 1 : name,
            (unsigned long long)((const char*)r->ExceptionAddress - (const char*)m), r->ExceptionInformation[0] ? "writing" : "reading", (void*)r->ExceptionInformation[1], GetCurrentThreadId());
        void* frames[12]; USHORT n = CaptureStackBackTrace(0, 12, frames, nullptr);
        HMODULE exe = GetModuleHandleA(nullptr), self = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&LogFault, &self);
        char line[600] = ""; size_t at = 0;
        const CONTEXT* c = e->ContextRecord;
        at += snprintf(line + at, sizeof line - at, "rip exe+0x%llx dll+0x%llx; return addresses on the handler stack:", (unsigned long long)(c->Rip - (DWORD64)exe), (unsigned long long)(c->Rip - (DWORD64)self));
        for (USHORT i = 0; i < n && at < sizeof line - 40; ++i) at += snprintf(line + at, sizeof line - at, " %p", frames[i]);
        Log("  %s (exe base %p, f4rhi base %p)", line, exe, self);
        {   // the faulting thread's own stack: every value that points into the game or into this DLL (return addresses, mostly)
            auto sizeOf = [](HMODULE h) -> DWORD64 { if (!h) return 0; const IMAGE_DOS_HEADER* d = (const IMAGE_DOS_HEADER*)h; return ((const IMAGE_NT_HEADERS*)((const char*)h + d->e_lfanew))->OptionalHeader.SizeOfImage; };
            DWORD64 exeSize = sizeOf(exe), selfSize = sizeOf(self); at = 0; line[0] = 0; const DWORD64* sp = (const DWORD64*)c->Rsp;
            for (int i = 0; i < 400 && at < sizeof line - 40 && !BadRead(sp + i, 8); ++i) {
                if (sp[i] - (DWORD64)exe < exeSize) at += snprintf(line + at, sizeof line - at, " exe+0x%llx", (unsigned long long)(sp[i] - (DWORD64)exe));
                else if (sp[i] - (DWORD64)self < selfSize) at += snprintf(line + at, sizeof line - at, " dll+0x%llx", (unsigned long long)(sp[i] - (DWORD64)self));
            }
            Log("  stack:%s", line);
        }
        {   // the registers, and what the pointer-like ones and the first stack slots point at (which object was the null one's owner)
            Log("  registers: rax %llx rbx %llx rcx %llx rdx %llx rsi %llx rdi %llx rbp %llx rsp %llx r8 %llx r9 %llx r10 %llx r11 %llx r12 %llx r13 %llx r14 %llx r15 %llx",
                c->Rax, c->Rbx, c->Rcx, c->Rdx, c->Rsi, c->Rdi, c->Rbp, c->Rsp, c->R8, c->R9, c->R10, c->R11, c->R12, c->R13, c->R14, c->R15);
            auto dump = [&](const char* what, DWORD64 p) {
                if (p < 0x10000 || (p & 7) || BadRead((const void*)p, 0x50)) return;
                const DWORD64* q = (const DWORD64*)p; const DWORD64 vt = q[0] - (DWORD64)exe;
                Log("  %s %llx: %llx%s %llx %llx %llx %llx %llx %llx %llx %llx %llx", what, p, q[0], vt < 0x7000000 ? " (in the exe)" : "", q[1], q[2], q[3], q[4], q[5], q[6], q[7], q[8], q[9]);
            };
            dump("rbx ->", c->Rbx); dump("rsi ->", c->Rsi); dump("rdi ->", c->Rdi); dump("rcx ->", c->Rcx); dump("rdx ->", c->Rdx); dump("r14 ->", c->R14); dump("r15 ->", c->R15);
            const DWORD64* sp = (const DWORD64*)c->Rsp; char what[24];
            for (int i = 0; i < 16 && !BadRead(sp + i, 8); ++i) { snprintf(what, sizeof what, "[rsp+0x%x] ->", i * 8); dump(what, sp[i]); }
        }
        LogDrain();   // (this may be the process's end)
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// ---------------------------------------------------------------------------------------------------------------------
// F4RHI_BACKGROUND=1, for test runs while somebody is using the machine: the game must not take the keyboard, the mouse or
// the foreground. The game's own imports of the calls that do so are pointed at the functions below (its import table,
// before its entry point runs): the window is made WS_EX_NOACTIVATE, shown without activation and put behind every other
// window; focus, foreground, cursor clip / position / visibility calls do nothing; raw input is not registered and
// GetAsyncKeyState and XInputGetState report nothing, so what the user types or moves elsewhere does not reach the game.
// Rendering while not in the foreground is F4RHI_ALWAYSACTIVE (the game's bAlwaysActive held on in memory).
static HWND WINAPI Bg_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
    const bool top = !parent && !(style & WS_CHILD), visible = (style & WS_VISIBLE) != 0;
    if (!top) return CreateWindowExA(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
    HWND hw = CreateWindowExA(ex | WS_EX_NOACTIVATE, cls, name, style & ~WS_VISIBLE, x, y, w, h, parent, menu, inst, param);
    if (hw) { SetWindowPos(hw, g_backgroundOnTop ? HWND_TOP : HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); if (visible) ShowWindow(hw, SW_SHOWNOACTIVATE); }
    Log("background: window %p created without activation, behind the other windows (foreground window stays %p)", hw, GetForegroundWindow());
    return hw;
}
static BOOL WINAPI Bg_ShowWindow(HWND w, int cmd)
{
    if (cmd == SW_HIDE || cmd == SW_SHOWMINNOACTIVE || cmd == SW_SHOWNA || cmd == SW_SHOWNOACTIVATE) return ShowWindow(w, cmd);
    if (cmd == SW_MINIMIZE || cmd == SW_SHOWMINIMIZED || cmd == SW_FORCEMINIMIZE) return ShowWindow(w, SW_SHOWMINNOACTIVE);
    return ShowWindow(w, SW_SHOWNOACTIVATE);
}
static BOOL WINAPI Bg_SetWindowPos(HWND w, HWND, int x, int y, int cx, int cy, UINT flags) { return SetWindowPos(w, nullptr, x, y, cx, cy, flags | SWP_NOACTIVATE | SWP_NOZORDER); }
static HWND WINAPI Bg_SetFocus(HWND) { return nullptr; }
static BOOL WINAPI Bg_SetForegroundWindow(HWND) { return TRUE; }
static int WINAPI Bg_ShowCursor(BOOL show) { return show ? 0 : -1; }
static BOOL WINAPI Bg_SetCursorPos(int, int) { return TRUE; }
static BOOL WINAPI Bg_ClipCursor(const RECT*) { return TRUE; }
static SHORT WINAPI Bg_GetAsyncKeyState(int) { return 0; }
static BOOL WINAPI Bg_RegisterRawInputDevices(PCRAWINPUTDEVICE, UINT, UINT) { return TRUE; }
static DWORD WINAPI Bg_XInputGetState(DWORD, void*) { return ERROR_DEVICE_NOT_CONNECTED; }
// The module's own keys (numpad 1 3 5 7 9 * / + - and the decimal point: debug views, features toggled, GGX and DLSS
// comparisons) are a developer's tool. F4RHI_KEYS=1 turns them on, =0 off; not set: off when the play configuration is
// built in (a player's numpad must not switch ray-traced shadows off), on in the old "nothing set" state.
static SHORT KeyDownState(int vk)
{
    static int keys = -1; if (keys < 0) { char e[8]; keys = GetEnvironmentVariableA("F4RHI_KEYS", e, sizeof e) ? (e[0] == '1' ? 1 : 0) : f4opt::DefaultsOn() ? 0 : 1; }
    return g_background || !keys ? 0 : GetAsyncKeyState(vk);
}

static void BackgroundHooks()
{
    // F4RHI_BACKGROUND=2: the same, but the window is put in front of the others instead of behind them (still never activated). For timing runs on a
    // machine nobody is looking at: a window that other windows cover is composed by the desktop instead of being flipped to the screen directly.
    g_backgroundOnTop = EnvIs("F4RHI_BACKGROUND", "2"); g_background = g_backgroundOnTop || EnvIs("F4RHI_BACKGROUND", "1"); if (!g_background) return;
    static const struct { const char* dll; const char* name; void* to; } hooks[] = {
        { "user32.dll", "CreateWindowExA", Bg_CreateWindowExA }, { "user32.dll", "ShowWindow", Bg_ShowWindow }, { "user32.dll", "SetWindowPos", Bg_SetWindowPos },
        { "user32.dll", "SetFocus", Bg_SetFocus }, { "user32.dll", "SetForegroundWindow", Bg_SetForegroundWindow }, { "user32.dll", "ShowCursor", Bg_ShowCursor },
        { "user32.dll", "SetCursorPos", Bg_SetCursorPos }, { "user32.dll", "ClipCursor", Bg_ClipCursor }, { "user32.dll", "GetAsyncKeyState", Bg_GetAsyncKeyState },
        { "user32.dll", "RegisterRawInputDevices", Bg_RegisterRawInputDevices }, { "XINPUT1_3.dll", "XInputGetState", Bg_XInputGetState } };
    auto* base = (BYTE*)GetModuleHandleA(nullptr); auto* dos = (IMAGE_DOS_HEADER*)base; auto* nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT]; int done = 0, missed = 0;
    for (const auto& h : hooks) {
        HMODULE m = GetModuleHandleA(h.dll); void* real = m ? (void*)GetProcAddress(m, h.name) : nullptr; bool found = false;
        if (real && dir.VirtualAddress)
            for (auto* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name && !found; ++d) {
                if (_stricmp((const char*)(base + d->Name), h.dll)) continue;
                for (void** slot = (void**)(base + d->FirstThunk); *slot; ++slot)
                    if (*slot == real) { DWORD old; if (VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) { *slot = h.to; VirtualProtect(slot, sizeof *slot, old, &old); found = true; } break; }
            }
        if (found) ++done; else { ++missed; Log("background: the game's import of %s was not found", h.name); }
    }
    // The bridge is loaded when the game creates its device, and its window exists by then: the same treatment for it now.
    EnumWindows([](HWND w, LPARAM) -> BOOL {
        DWORD pid = 0; GetWindowThreadProcessId(w, &pid); if (pid != GetCurrentProcessId() || GetWindow(w, GW_OWNER)) return TRUE;
        SetWindowLongPtrA(w, GWL_EXSTYLE, GetWindowLongPtrA(w, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
        const bool fore = GetForegroundWindow() == w; BOOL ok = SetWindowPos(w, g_backgroundOnTop ? HWND_TOP : HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        char cls[64] = ""; GetClassNameA(w, cls, sizeof cls);
        if (IsWindowVisible(w)) Log("background: existing window %p (%s) made non-activating and put behind the other windows (%d); it %s the foreground window", w, cls, ok, fore ? "WAS" : "was not");
        return TRUE; }, 0);
    Log("background: F4RHI_BACKGROUND=1, %d of the game's input and window calls replaced (%d not found); foreground window now %p", done, missed, GetForegroundWindow());
}

// F4RHI_SKIPINTRO (default on; 0 = the game's behaviour): the start-up movie is not played. The main menu, when it is
// made (0x1412a1f90 region: `FUN_140044040(&videoToPlay, sIntroSequence, 0)`, played only when the text is not empty),
// and the loading menu (0x140bc5b70) read the text of the setting `sIntroSequence:General` (the object at
// exe+0x378a838, its text pointer at +8). The text is emptied in memory, from the DLL's load until the menu is up;
// the user's files are not touched. fChancesToPlayAlternateIntro only picks another file for the same movie slot, so
// it needs nothing once the text is empty. uMainMenuDelayBeforeAllowSkip (5 s before "press any button" is taken) is
// the game's and is left alone.
static void IntroSkip(const char* where)
{
    static const bool on = !EnvIs("F4RHI_SKIPINTRO", "0"); static int calls = 0, said = 0;
    if (!on || calls > 4000) return;
    ++calls;
    char** text = reinterpret_cast<char**>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x378a840));
    if (IsBadReadPtr(text, sizeof *text) || !*text || IsBadReadPtr(*text, 1) || !**text) return;
    char was[96]; strncpy_s(was, *text, _TRUNCATE);
    static char empty[8] = {};
    MEMORY_BASIC_INFORMATION mi = {};   // the text as the game ships it lies in the executable's read-only data: then the pointer is changed, not the text (IsBadWritePtr would raise a fault the log records)
    const bool writable = VirtualQuery(*text, &mi, sizeof mi) && mi.State == MEM_COMMIT && (mi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE)) && !(mi.Protect & PAGE_GUARD);
    if (writable) **text = 0; else *text = empty;
    if (said++ < 3) Log("intro: sIntroSequence:General was '%s'; emptied in memory %s (call %d), so the start-up movie is not played (F4RHI_SKIPINTRO=0 keeps it)", was, where, calls);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_DETACH && g_log) {   // the process ends, its other threads are gone: what the log's thread left is written here (if that thread went in the middle of a write, nothing can be done)
        g_logOwnThread = false; if (TryEnterCriticalSection(&g_logWrite)) { LogDrain(); LeaveCriticalSection(&g_logWrite); } g_log = nullptr;
    }
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        InitializeCriticalSection(&g_logLock); InitializeCriticalSection(&g_logWrite);
        char path[MAX_PATH]; DWORD n = GetModuleFileNameA(module, path, MAX_PATH);
        if (n > 4 && n < MAX_PATH) { strcpy_s(path + n - 4, 5, ".log"); g_log = _fsopen(path, "w", _SH_DENYNO); }   // readable while the game runs
        // Release defaults (options\options.h, docs/port/release_defaults.md): with nothing set, the play configuration.
        // Before anything else reads a switch. g_frameTimeFlags was initialised from the environment before DllMain ran:
        // read again now that F4RHI_FRAMETIME may have been given its play value.
        const bool defaults = f4opt::StartDefaults(); g_frameTimeFlags.store(FrameTimeEnv());
        Log("f4rhi " F4RHI_VERSION " loaded (%s%sbuilt " __DATE__ ")", F4RHI_COMMIT, F4RHI_COMMIT[0] ? ", " : ""); Log(defaults ? "defaults: the play configuration is built in (a switch set in the environment or in f4rhi.ini wins; F4RHI_DEFAULTS=0: everything off unless set)"
                                          : "defaults: none (F4RHI_DEFAULTS=0, or F4RHI_MODE names a mode other than native): only what is set is on");
        AddVectoredExceptionHandler(1, LogFault); BackgroundHooks(); IntroSkip("at the DLL's load"); joblog::Install();
        g_logWake = CreateEventA(nullptr, FALSE, FALSE, nullptr); if (g_logWake) if (HANDLE t = CreateThread(nullptr, 0, LogWriter, nullptr, 0, nullptr)) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); g_logOwnThread = true; }
    }
    return TRUE;
}
