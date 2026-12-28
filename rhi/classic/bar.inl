// The classic mode's interface bar in the game (its picture: bar_paint.h; docs\classic\DESIGN.md section 8). Part of f4rhi.cpp.
//
//   namespace bar { void Log(utf8); void Fight(on, mine, ap, apMax); void Weapon(mode, cost); void Armour(ac); bool Point(x, y, pressed); bool (*fightPress)(int); }
//     Log: a line on the green screen, any thread. Point: the pointer, 0..1 from the left and the top; true: it is over the bar, and a press there is ours.
//     fightPress: 1 end turn, 2 end the fight, 3 next way to attack.
// The main thread looks at the player a few times a second; when a number has changed a thread of our own paints the bar again (20 ms), and the next
// frame puts the picture into a texture. The game's own meters are off meanwhile (floattext.inl, F4RHI_CLASSIC_HIDE); what it would say in a corner of the picture goes to the green screen.
//   F4RHI_CLASSIC_BAR=1.2 : its size (1: 300 of 2160 lines high; 1.25 when not set; 0: no bar, the game's own meters).   "classic bar press N|log TEXT" in the F4RHI_CONSOLE list (tests).
extern "C++" {
#include "bar_paint.h"
namespace bar {
using classic::Exe; using classic::At; using classic::Global;
static float Size() { static const float k = [] { char e[16]; const float v = GetEnvironmentVariableA("F4RHI_CLASSIC_BAR", e, sizeof e) ? (float)atof(e) : 1.25f; return v <= 0 ? 0 : v < 0.5f ? 0.5f : v > 2 ? 2.f : v; }(); return k; }
static struct { std::mutex m; std::condition_variable wake; barpaint::State want; bool changed = false, fresh = false, started = false; float scale = 0; std::vector<unsigned> picture; int w = 0, h = 0; } work;
static std::mutex logLock; static std::vector<std::wstring> lines; static std::atomic<bool> told{ false }; static std::atomic<int> modeCost{ 0 }, armour{ -1 }, over{ -1 }; static std::atomic<unsigned> fight{ 0 };   // fight: on, mine, points, most, one byte each
static std::mutex modeLock; static std::string modeName; static bool (*fightPress)(int) = nullptr;
static std::wstring Wide(const char* t) { std::wstring o; if (!t || !*t) return o; UINT page = CP_UTF8; int n = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, t, -1, nullptr, 0); if (n <= 0) { page = 1252; n = MultiByteToWideChar(page, 0, t, -1, nullptr, 0); } if (n > 1) { o.resize(n - 1); MultiByteToWideChar(page, 0, t, -1, &o[0], n); } return o; }
static void Log(const char* utf8)
{
    std::wstring t = Wide(utf8), o; for (size_t i = 0; i < t.size(); ++i) { if (t[i] == L'<') { const size_t e = t.find(L'>', i); if (e != std::wstring::npos) { i = e; continue; } } o += t[i] < 32 ? L' ' : t[i]; } if (!o.empty() && o[0] == L'$') { std::wstring r; for (wchar_t c : o) if (c != L'$') r += c == L'_' ? L' ' : r.empty() ? (wchar_t)towupper(c) : (wchar_t)towlower(c); o = r; }   // a word of the translation table ("$$YOU'VE_REACHED_LEVEL 2.")
    if (o.empty()) return; std::lock_guard<std::mutex> l(logLock); lines.push_back(o); if (lines.size() > 100) lines.erase(lines.begin()); told = true;
}
static void Fight(bool on, bool mine, int ap, int most) { auto c = [](int v) { return (unsigned)(v < 0 ? 0 : v > 255 ? 255 : v); }; fight = (on ? 1u : 0u) | (mine ? 0x100u : 0u) | c(ap) << 16 | c(most) << 24; }
static void Weapon(const char* mode, int cost) { std::lock_guard<std::mutex> l(modeLock); modeName = mode ? mode : ""; modeCost = cost; }
static void Armour(int ac) { armour = ac; }

// ---- what the game says and how the player is ----
using ShowFn = void (__fastcall*)(const char* text, const char* sound, bool throttle, bool warning); static ShowFn showWas = nullptr; using ItemFn = int (__fastcall*)(void* sink, const void* event, void* source); static ItemFn itemWas = nullptr; static bool hooked = false;
static bool Copy(const char* t, char* o, size_t n) { __try { size_t i = 0; if (t) for (; t[i] && i < n - 1; ++i) o[i] = t[i]; o[i] = 0; return i > 0; } __except (EXCEPTION_EXECUTE_HANDLER) { o[0] = 0; return false; } }
static void Sound(const char* name) { __try { if (name && *name) reinterpret_cast<void (*)(const char*)>(Exe() + 0x12be320)(name); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static bool Ours() { return classic::On() && Size() > 0; }
static void __fastcall Show(const char* text, const char* sound, bool throttle, bool warning) { char t[600]; if (!Ours() || !Copy(text, t, sizeof t)) { showWas(text, sound, throttle, warning); return; } static std::mutex m; static std::string last; static double at = 0; { std::lock_guard<std::mutex> l(m); if (last == t && NowMs() - at < 3000) return; last = t; at = NowMs(); } Sound(sound); Log(t); }
static bool ItemText(const void* event, char* name, size_t n, unsigned& count, unsigned& gone) { __try { void* const e = const_cast<void*>(event); count = At<unsigned>(e, 0x10); gone = At<unsigned>(e, 0x14); const char* t = At<void*>(e, 8) ? reinterpret_cast<const char* (*)(const void*)>(Exe() + 0x1b41fe0)(static_cast<char*>(e) + 8) : nullptr; if (!t || !*t) t = reinterpret_cast<const char* (*)(void*)>(Exe() + 0x1599b0)(At<void*>(e, 0)); return Copy(t, name, n); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static bool (*spends)() = nullptr;   // is he firing?
static bool Spent(const void* event) { __try { void* const f = At<void*>(const_cast<void*>(event), 0); return f && At<unsigned char>(f, 0x1a) == 44 && spends && spends(); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }   // ammunition (AMMO), from his own gun
static int __fastcall Item(void* sink, const void* event, void* source) { char name[200], t[260]; unsigned count = 0, gone = 0; if (!Ours() || !ItemText(event, name, sizeof name, count, gone)) return itemWas(sink, event, source); if (gone && Spent(event)) return 0; if (count > 1) sprintf_s(t, "%s %u x %s.", gone ? "You lost" : "You found", count, name); else sprintf_s(t, "%s: %s.", gone ? "You lost" : "You found", name); Log(t); return 0; }
static void Hook()
{
    if (hooked) return; hooked = true; static const unsigned char a[] = { 0x40, 0x53, 0x48, 0x83, 0xec, 0x50 }; const bool s = detour::Entry("HUD message", 0xae1e90, a, 6, (void*)Show, (void**)&showWas); bool i = false;
    __try { void** slot = reinterpret_cast<void**>(Exe() + 0x2d16b98 + 8); DWORD old; if (*slot > Exe() && *slot < Exe() + 0x2c00000 && VirtualProtect(slot, 8, PAGE_READWRITE, &old)) { itemWas = reinterpret_cast<ItemFn>(*slot); InterlockedExchangePointer(slot, (void*)Item); VirtualProtect(slot, 8, old, &old); i = true; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    ::Log("bar: the game's messages go to the green screen: %s; things picked up: %s", s ? "yes" : "NO", i ? "yes" : "NO");
}
static bool Carried(void* player, void* form, char* o, size_t n)   // the name of the one in hand as the inventory shows it ("Hardened 10mm Pistol"), not of its kind
{
    __try { char* const list = At<char*>(player, 0xf8); if (!list) return false; char* item = At<char*>(list, 0x58); const unsigned many = At<unsigned>(list, 0x68); if (!item || many > 5000) return false; for (unsigned i = 0; i < many; ++i, item += 0x10) if (At<void*>(item, 0) == form) { unsigned k = 0; for (char* s = At<char*>(item, 8); s && k < 200; s = At<char*>(s, 0x10), ++k) if (At<unsigned>(s, 0x24) & 7) return Copy(reinterpret_cast<const char* (*)(void*, unsigned)>(Exe() + 0x1a6510)(item, k), o, n); } } __except (EXCEPTION_EXECUTE_HANDLER) {} return false;
}
struct Person { float hp, hpMax, ac; int ammo, clip, type; bool automatic; char weapon[120]; };
static float Value(void* a, size_t rva, size_t which) { char* t = reinterpret_cast<char* (*)()>(Exe() + 0x6b1f0)(); void* info = t ? At<void*>(t, which) : nullptr; return info ? reinterpret_cast<float (*)(void*, void*)>(Exe() + rva)(static_cast<char*>(a) + 0x58, info) : 0; }
static bool Read(Person& p)
{
    p = {}; p.ammo = -1; p.type = -1; void* inst[2] = {}; bool ok = false;
    __try {
        void* const a = Global(classic::kPlayer); if (!a || !At<void*>(a, 0xb8)) return false; p.hp = Value(a, 0xdf6c50, 0xd8); p.hpMax = Value(a, 0xdf6dd0, 0xd8); p.ac = reinterpret_cast<float (*)(void*)>(Exe() + 0xdff8d0)(a);
        reinterpret_cast<void* (*)(void*, void*, unsigned)>(Exe() + 0xdffd00)(a, inst, 0); if (char* const f = static_cast<char*>(inst[0])) { char* d = inst[1] ? static_cast<char*>(inst[1]) : f + 0x198; p.type = At<signed char>(d, 0x137); p.automatic = (At<unsigned>(d, 0x110) >> 15) & 1; if (p.type > 6) { p.clip = At<unsigned short>(d, 0x130); p.ammo = (int)reinterpret_cast<unsigned (*)(void*, unsigned)>(Exe() + 0xd8ea40)(a, 0); } if (!Carried(a, f, p.weapon, sizeof p.weapon)) Copy(reinterpret_cast<const char* (*)(void*)>(Exe() + 0x1599b0)(f), p.weapon, sizeof p.weapon); }
        ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { if (inst[1] && !InterlockedDecrement(reinterpret_cast<volatile long*>(static_cast<char*>(inst[1]) + 8))) (*reinterpret_cast<void (__fastcall***)(void*, int)>(inst[1]))[0](inst[1], 1); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return ok;
}

// ---- the picture ----
static void Paint()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); static barpaint::Painter p; float have = 0; static int said = 0;
    for (;;) { barpaint::State s; float scale; { std::unique_lock<std::mutex> l(work.m); work.wake.wait(l, [] { return work.changed; }); work.changed = false; s = work.want; scale = work.scale; }
        const double t = NowMs(); if (scale != have) { if (!p.Base(scale)) { ::Log("bar: no picture"); return; } have = scale; } const auto& o = p.Compose(s); if (said++ < 2) ::Log("bar: %d x %d painted in %.0f ms on our own thread", p.w, p.h, NowMs() - t); std::lock_guard<std::mutex> l(work.m); work.picture = o; work.w = p.w; work.h = p.h; work.fresh = true; }
}
static void Frame(float outH)   // main thread, the mode on
{
    if (Size() <= 0 || outH <= 0) return; Hook(); static UINT n = 0; static barpaint::State s; static float scale = 0; static int overWas = -1; const float k = floorf(outH / 720 * Size() * 8 + 0.5f) / 8; static unsigned fightWas = ~0u;
    const unsigned f = fight; const bool now = told.exchange(false) || scale != k || over != overWas || f != fightWas; if (!now && ++n % 8) return; overWas = over; fightWas = f; barpaint::State t; Person p; if (!Read(p)) return;
    t.hp = (int)ceilf(p.hp); t.hpMax = (int)(p.hpMax + 0.5f); t.ac = armour >= 0 ? armour.load() : (int)(p.ac + 0.5f); t.fight = f & 1; t.mine = (f >> 8) & 1; t.ap = (int)(f >> 16 & 255); t.apMax = f ? (int)(f >> 24) : 10; t.over = over; t.weapon = p.weapon[0] ? Wide(p.weapon) : L"Bare hands"; t.ammo = p.clip > 0 ? p.ammo : -1; t.clip = p.clip;
    { std::lock_guard<std::mutex> l(modeLock); t.cost = modeCost; t.mode = modeName.empty() ? (p.type <= 6 ? L"MELEE" : p.automatic ? L"BURST" : L"SINGLE") : Wide(modeName.c_str()); } { std::lock_guard<std::mutex> l(logLock); t.log.assign(lines.size() > 8 ? lines.end() - 8 : lines.begin(), lines.end()); }
    if (t == s && scale == k) return; s = t; scale = k; { std::lock_guard<std::mutex> l(work.m); work.want = s; work.scale = k; work.changed = true; if (!work.started) { work.started = true; std::thread(Paint).detach(); } } work.wake.notify_one();
}
static struct { bool tried = false, ok = false; int w = 0, h = 0; ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps; ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11ShaderResourceView> srv; ComPtr<ID3D11Buffer> cb; ComPtr<ID3D11RasterizerState> raster; ComPtr<ID3D11DepthStencilState> depth; ComPtr<ID3D11BlendState> blend; } gpu;
static struct { float x0 = 0, y0 = 0, x1 = 0, y1 = 0; bool there = false; } place;   // 0..1
static const char kShader[] = "Texture2D<float4> t : register(t0); cbuffer C : register(b0) { float4 box; float4 size; };\nvoid vs(uint k : SV_VertexID, out float4 at : SV_Position, out float2 uv : TEXCOORD) { float2 c = float2(k & 1, k >> 1); at = float4(box.xy + box.zw * c, 0, 1); uv = c * size.xy; }\nfloat4 ps(float4 at : SV_Position, float2 uv : TEXCOORD) : SV_Target { return t.Load(int3(uv, 0)); }\n";
static bool Ready()
{
    if (gpu.tried) return gpu.ok; gpu.tried = true; ID3D11Device* d = g.device11.Get(); ComPtr<ID3DBlob> v, p, err; D3D11_BUFFER_DESC b = {}; b.ByteWidth = 32; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_RASTERIZER_DESC r = {}; r.FillMode = D3D11_FILL_SOLID; r.CullMode = D3D11_CULL_NONE; r.DepthClipEnable = TRUE; D3D11_DEPTH_STENCIL_DESC z = {}; z.DepthFunc = D3D11_COMPARISON_ALWAYS; D3D11_BLEND_DESC bl = {}; auto& q = bl.RenderTarget[0]; q.BlendEnable = TRUE; q.SrcBlend = q.SrcBlendAlpha = D3D11_BLEND_ONE; q.DestBlend = q.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; q.BlendOp = q.BlendOpAlpha = D3D11_BLEND_OP_ADD; q.RenderTargetWriteMask = 7;
    gpu.ok = SUCCEEDED(D3DCompile(kShader, sizeof kShader - 1, "bar", nullptr, nullptr, "vs", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &v, &err)) && SUCCEEDED(D3DCompile(kShader, sizeof kShader - 1, "bar", nullptr, nullptr, "ps", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &p, &err)) && SUCCEEDED(d->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &gpu.vs)) && SUCCEEDED(d->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &gpu.ps)) && SUCCEEDED(d->CreateBuffer(&b, nullptr, &gpu.cb)) && SUCCEEDED(d->CreateRasterizerState(&r, &gpu.raster)) && SUCCEEDED(d->CreateDepthStencilState(&z, &gpu.depth)) && SUCCEEDED(d->CreateBlendState(&bl, &gpu.blend));
    if (!gpu.ok) ::Log("bar: its objects could not be made: %s", err ? (const char*)err->GetBufferPointer() : ""); return gpu.ok;
}
static void Draw(IDXGISwapChain* chain, int background)   // main thread, under the words
{
    place.there = false; if (!Ours() || background || !chain || !OnMainThread() || !floattext::Shown() || !Ready()) return; ID3D11DeviceContext* const c = g.context11.Get(); ComPtr<ID3D11Texture2D> back; if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return; D3D11_TEXTURE2D_DESC d; back->GetDesc(&d);
    { std::unique_lock<std::mutex> l(work.m, std::try_to_lock); if (l && work.fresh) { if (gpu.w != work.w || gpu.h != work.h) { gpu.t.Reset(); gpu.srv.Reset(); D3D11_TEXTURE2D_DESC t = {}; t.Width = work.w; t.Height = work.h; t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_R8G8B8A8_UNORM; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_SHADER_RESOURCE; if (FAILED(g.device11->CreateTexture2D(&t, nullptr, &gpu.t)) || FAILED(g.device11->CreateShaderResourceView(gpu.t.Get(), nullptr, &gpu.srv))) { gpu.ok = false; return; } gpu.w = work.w; gpu.h = work.h; } c->UpdateSubresource(gpu.t.Get(), 0, nullptr, work.picture.data(), gpu.w * 4, 0); work.fresh = false; } }
    if (!gpu.srv) return; ComPtr<ID3D11RenderTargetView> rtv; if (FAILED(g.device11->CreateRenderTargetView(back.Get(), nullptr, &rtv))) return; const float W = (float)d.Width, H = (float)d.Height, x = floorf((W - gpu.w) / 2), y = H - gpu.h; place.x0 = x / W; place.y0 = y / H; place.x1 = (x + gpu.w) / W; place.y1 = 1; place.there = true;
    ContextState11 saved(c); const float k[8] = { x * 2 / W - 1, 1 - y * 2 / H, gpu.w * 2 / W, gpu.h * -2 / H, (float)gpu.w, (float)gpu.h, 0, 0 }; c->UpdateSubresource(gpu.cb.Get(), 0, nullptr, k, 0, 0); const D3D11_VIEWPORT vp = { 0, 0, W, H, 0, 1 }; const D3D11_RECT sc = { 0, 0, (LONG)W, (LONG)H }; const float factor[4] = {}; ID3D11RenderTargetView* to = rtv.Get(); ID3D11ShaderResourceView* in = gpu.srv.Get(); ID3D11ShaderResourceView* none = nullptr; ID3D11Buffer* cb = gpu.cb.Get();
    c->OMSetRenderTargets(1, &to, nullptr); c->OMSetBlendState(gpu.blend.Get(), factor, ~0u); c->OMSetDepthStencilState(gpu.depth.Get(), 0); c->RSSetState(gpu.raster.Get()); c->RSSetViewports(1, &vp); c->RSSetScissorRects(1, &sc); c->IASetInputLayout(nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); c->VSSetShader(gpu.vs.Get(), nullptr, 0); c->VSSetConstantBuffers(0, 1, &cb); c->PSSetShader(gpu.ps.Get(), nullptr, 0);
    c->GSSetShader(nullptr, nullptr, 0); c->HSSetShader(nullptr, nullptr, 0); c->DSSetShader(nullptr, nullptr, 0); c->PSSetShaderResources(0, 1, &in); c->Draw(4, 0); c->PSSetShaderResources(0, 1, &none);
}
// The Pip-Boy, opened on a page: 0 state, 1 things, 2 tasks, 3 map, 4 radio (0x5a68260 is where the game keeps the page; its own quick keys set it, 0xb957c0). Not where the game forbids it (0x1b20ce0, user event 0x100).
static void Page(int page)
{
    __try { void* const allowed = classic::Global(0x58d0780); if (allowed && !reinterpret_cast<bool (*)(void*, unsigned)>(Exe() + 0x1b20ce0)(allowed, 0x100)) { ::Log("bar: the game does not allow the Pip-Boy now"); return; } *reinterpret_cast<int*>(Exe() + 0x5a68260) = page; } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    floattext::Pipboy();
}
static void Press(int id)
{
    ::Log("bar: pressed %d", id); if (id == barpaint::kEnd || id == barpaint::kLeave || id == barpaint::kWeapon) { if (fightPress) fightPress(id == barpaint::kEnd ? 1 : id == barpaint::kLeave ? 2 : 3); } else if (id >= 0) Page(id == barpaint::kInv ? 1 : id == barpaint::kMap ? 3 : id == barpaint::kChar ? 0 : 2);
}
static bool Point(float x, float y, bool pressed)   // main thread
{
    if (!place.there || x < place.x0 || x >= place.x1 || y < place.y0) { over = -1; return false; } const int id = barpaint::Hit((x - place.x0) / (place.x1 - place.x0) * barpaint::kUnitsW, (y - place.y0) / (place.y1 - place.y0) * barpaint::kUnitsH, fight & 1); over = id; if (pressed && id >= 0) Press(id); return true;
}
static bool Console(const char* c) { int a = 0, b = 0, d = 0, e = 0; if (!strncmp(c, "log ", 4)) { Log(c + 4); return true; } if (!strcmp(c, "pipclose")) { __try { if (void* m = classic::Global(0x59d9dd0)) reinterpret_cast<void (*)(void*, bool)>(Exe() + 0xc1fa60)(m, false); } __except (EXCEPTION_EXECUTE_HANDLER) {} return true; } if (sscanf_s(c, "press %d", &a) == 1) { Press(a); return true; } if (sscanf_s(c, "fight %d %d %d %d", &a, &b, &d, &e) == 4) { Fight(a != 0, b != 0, d, e); Weapon(a ? "SINGLE" : "", a ? 5 : 0); return true; } return false; }
}   // namespace bar
}
