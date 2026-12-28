// The classic mode's words: what people say stands over their heads, as in the old games, and a few small lines at the lower left
// (docs\classic\DESIGN.md; facts: docs\classic\notes_speech_ui.md). Part of f4rhi.cpp.
//
//   namespace floattext { void Say(void* actor, const char* utf8, unsigned rgb, float seconds); void Hud(int line, const char* utf8, unsigned rgb); }
//     Say: 0xRRGGBB (0: light yellow); seconds <= 0: 3.5 s and 1.4 s a line, as in the old games. Any thread. Does not replace what the person is saying: it stands right over the head, speech above it; four at most.
//     Hud: lines 0 to 7, from the top; null or "" takes the line away; the same words again cost nothing.
//
// Where the words come from: the game's three subtitle functions (show, hide, kill) are entered through detour::Entry. Show comes before the
// game looks at the player's subtitle settings, so every line arrives whatever they are; while the mode is on it goes no further, and the
// subtitle at the bottom of the screen never appears.
// Who does what: the game's threads put events in a list; the main thread, between simulation and drawing (F4RHI_ReflexMark(2)), keeps the
// lines and their places; a thread of our own breaks lines and makes the letters (GDI outlines of a Windows font, with a black rim) in an
// atlas; just before the game draws its menus (F4RHI_FgHudless) everything is one draw into the finished picture, at its full size, after
// DLSS and after frame generation has taken its picture without the interface. The menus come on top.
//   F4RHI_CLASSIC_TEXT=1.2 : the size of the letters (1: 40 of 2160 lines).   F4RHI_CLASSIC_HIDE=<sum of> 1 crosshair, 2 compass, 4 directional hits, 8 hit marker,
//     16 enemy health, 32 activation prompt and quick container, 64 floating quest markers, 128 health, action points, ammunition, radiation, effects, experience (with the bar 223, without it 1).
//   "classic say|tell|sayat|hudline|people|talk|answer|words|hide|pipboy|subs" in the F4RHI_CONSOLE list (tests).
extern "C++" {
#include "floattext_rules.h"
namespace aimed { static void Place(float w, float h); }   // aimed.inl: puts its marks where the target is now
namespace bar { static void Draw(IDXGISwapChain* chain, int background); static void Frame(float outH); static bool Console(const char* c); }   // bar.inl
namespace floattext {
using classic::Exe; using classic::At; using classic::Global; using floatrules::Text;
static const unsigned kYellow = 0xffff5a;
enum { kSpeech, kSaid, kHide, kKill };   // events
struct Event { int kind; UINT handle, form; std::string text; unsigned rgb; float seconds; void* scene; bool toPlayer, player; };
static std::mutex eventLock; static std::vector<Event> events; static std::atomic<bool> any{ false };
static void Push(Event&& e) { std::lock_guard<std::mutex> l(eventLock); if (events.size() < 256) events.push_back(std::move(e)); any = true; }

// ---- the game's objects: handles only are kept, never pointers ----
static UINT HandleOf(void* ref) { UINT h = 0; __try { if (ref) reinterpret_cast<UINT* (*)(void*, UINT*)>(Exe() + 0x411410)(ref, &h); if (h == *reinterpret_cast<UINT*>(Exe() + 0x38cce04)) h = 0; } __except (EXCEPTION_EXECUTE_HANDLER) { h = 0; } return h; }
static char* Take(UINT handle) { char* r = nullptr; if (!handle || !reinterpret_cast<bool (*)(UINT*, char**)>(Exe() + 0xac90)(&handle, &r)) return nullptr; return r; }   // counted: give it back
static void Give(char* r) { if (r && (InterlockedDecrement(&At<long>(r, 0x28)) & 0x3ff) == 0) { void* const o = r + 0x20; (*reinterpret_cast<void (***)(void*)>(o))[1](o); } }
template <class T> static T Slot(void* o, size_t at) { return *reinterpret_cast<T*>(*static_cast<char**>(o) + at); }
struct Spot { bool there, loaded; float feet[3], head[3]; };
static void Look(UINT handle, Spot& s)
{
    s = {}; char* r = nullptr;
    __try { r = Take(handle); if (r) { s.there = !(At<UINT>(r, 0x10) & 0x820); s.loaded = s.there && Slot<void* (*)(void*)>(r, 0x460)(r) != nullptr; memcpy(s.feet, &At<float>(r, 0xd0), 12); if (s.loaded) { alignas(16) float at[4] = {}; Slot<float* (*)(void*, float*)>(r, 0x3d8)(r, at); memcpy(s.head, at, 12); } } }
    __except (EXCEPTION_EXECUTE_HANDLER) { s = {}; }
    __try { Give(r); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (s.loaded && !(fabsf(s.head[0] - s.feet[0]) < 600 && fabsf(s.head[1] - s.feet[1]) < 600 && fabsf(s.head[2] - s.feet[2]) < 1500)) { memcpy(s.head, s.feet, 12); s.head[2] += 115; }
}
struct Said { UINT handle, form; float length; void* scene; bool player; char text[1200]; };
static bool Listen(void* speaker, const void* text, Said& s)   // what ShowSubtitle was given
{
    __try {
        s.text[0] = 0; const char* t = reinterpret_cast<const char* (*)(const void*)>(Exe() + 0x1b41fe0)(text); if (t) { size_t n = 0; for (; t[n] && n < sizeof s.text - 1; ++n) s.text[n] = t[n]; s.text[n] = 0; }
        s.handle = HandleOf(speaker); s.form = At<UINT>(speaker, 0x14); s.player = speaker == Global(classic::kPlayer); s.length = At<unsigned char>(speaker, 0x1a) == 0x41 ? At<float>(speaker, 0x390) : 0; if (!(s.length > 0 && s.length < 120)) s.length = 0;
        s.scene = Slot<void* (*)(void*)>(speaker, 0x2e0)(speaker); return s.handle != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// ---- the hooks (the game's threads) ----
using ShowFn = void (__fastcall*)(void* manager, void* speaker, const void* text, void* info, bool toPlayer); using HideFn = void (__fastcall*)(void* manager, void* speaker); using KillFn = void (__fastcall*)(void* manager);
using LensFn = bool (__fastcall*)(void* player, bool close); using PickFn = void (__fastcall*)(void* caster, void* world, const float* from, const float* dir, UINT group); using PartFn = void (__fastcall*)(void* modes, const void* list);
static ShowFn showWas = nullptr; static HideFn hideWas = nullptr; static KillFn killWas = nullptr; static LensFn lensWas = nullptr; static PickFn pickWas = nullptr; static PartFn partWas = nullptr;
static std::atomic<unsigned> shown{ 0 }, hidden{ 0 }, killed{ 0 }, lens{ 0 }, picks{ 0 }; static std::atomic<UINT> hide{ 0 };
static void __fastcall Show(void* manager, void* speaker, const void* text, void* info, bool toPlayer)
{
    if (!classic::On()) { showWas(manager, speaker, text, info, toPlayer); return; } Said s; if (!speaker || !Listen(speaker, text, s)) return;
    ++shown; static std::atomic<int> said{ 0 }; if (said++ < 60) Log("speech: %08x says for %.1f s%s, thread %lu%s: %.100s", s.form, s.length, toPlayer ? " to the player" : "", GetCurrentThreadId(), s.scene ? ", in a scene" : "", s.text);
    Push({ kSpeech, s.handle, s.form, s.text, 0, s.length, s.scene, toPlayer, s.player });
}
static void __fastcall Hide(void* manager, void* speaker) { if (classic::On()) if (const UINT h = HandleOf(speaker)) { ++hidden; Push({ kHide, h }); } hideWas(manager, speaker); }
static void __fastcall Kill(void* manager) { if (classic::On()) { ++killed; Push({ kKill }); } killWas(manager); }
// The dialogue's own lens. It turns the camera's field of view a step a call and says when it has arrived; ours is set every frame, it would
// never arrive, and a scene that waits for it would stand still. In this mode it has always arrived.
static bool __fastcall Lens(void* player, bool close)
{
    if (!classic::On()) return lensWas(player, close); ++lens; __try { if (close) if (void* m = Global(0x58ceb30)) At<bool>(m, 0x4d) = true; } __except (EXCEPTION_EXECUTE_HANDLER) {} return true;
}
// In a conversation the game wants to know that the player looks at the speaker: answers can only be given then. It casts a ray from the middle
// of the camera, which from up here ends in the ground. While the player is in a conversation (its menu open, or both in one scene) its result is simply the speaker.
// True: done, the ray is not needed. (For whoever puts something else in the ray's place: ask here first.)
static bool TalkPick(void* caster)
{
    __try {
        char* const m = static_cast<char*>(Global(0x58ceb30)); void* const player = Global(classic::kPlayer); if (!m || !player || !caster) return false; const UINT h = At<UINT>(m, 0x14), none = *reinterpret_cast<UINT*>(Exe() + 0x38cce04); if (!h || h == none) return false;
        void* const scene = Slot<void* (*)(void*)>(player, 0x2e0)(player); if (!At<bool>(m, 0x4c) && !scene) return false;
        float at[3]; char* r = Take(h); if (!r) return false; memcpy(at, &At<float>(r, 0xd0), 12); const bool his = At<bool>(m, 0x4c) || Slot<void* (*)(void*)>(r, 0x2e0)(r) == scene; Give(r); if (!his) return false;   // (the manager remembers the last speaker for good; another scene the player is in is none of his)
        struct { UINT activate, magnet, telekinesis, dialogue; void* object; void* cast; UINT group; UINT pad; } d = { h, none, none, h, nullptr, nullptr, 0, 0 }; static_assert(sizeof d == 0x28);
        reinterpret_cast<void (*)(void*, const void*, const float*)>(Exe() + 0x9de0b0)(caster, &d, at); ++picks; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("speech: the speaker could not be named as what the player looks at"); return false; }
}
static void __fastcall Pick(void* caster, void* world, const float* from, const float* dir, UINT group) { if (classic::On() && (TalkPick(caster) || hexmove::use::PointerPick(caster))) return; pickWas(caster, world, from, dir, group); }
// A part of the HUD works out whether the present mode of the HUD shows it (the game's own test); those that make no sense from above then do not.
static const struct { UINT bit; size_t table; } kParts[] = { { 1, 0x2d150f8 }, { 2, 0x2d14528 }, { 4, 0x2d1d608 }, { 8, 0x2d1d348 }, { 16, 0x2d15478 }, { 32, 0x2d185a8 }, { 32, 0x2d192c8 }, { 64, 0x2d15cd8 },
    { 128, 0x2d18018 }, { 128, 0x2d136d8 }, { 128, 0x2d13fb8 }, { 128, 0x2d14038 }, { 128, 0x2d14e88 }, { 128, 0x2d15a98 }, { 128, 0x2d13988 }, { 128, 0x2d18d98 }, { 128, 0x2d156f8 } };   // each part's function table
static void __fastcall Part(void* modes, const void* list) { partWas(modes, list); if (const UINT h = hide.load(std::memory_order_relaxed)) { __try { const char* t = *reinterpret_cast<char**>(static_cast<char*>(modes) - 0xc8); for (const auto& p : kParts) if ((h & p.bit) && t == Exe() + p.table) At<bool>(modes, 0x1c) = false; } __except (EXCEPTION_EXECUTE_HANDLER) {} } }
static void AskHud()   // the HUD's parts are asked again: a mode of ours is put on its list and taken off
{
    __try { static void* name = nullptr; if (!name) reinterpret_cast<void (*)(void**, const char*)>(Exe() + 0x1b41d40)(&name, "F4rhiClassicMode"); auto set = reinterpret_cast<void (*)(void**, bool)>(Exe() + 0xae2070); set(&name, true); set(&name, false); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("speech: the HUD could not be asked"); }
}
static void Hook()
{
    static bool done = false; if (done) return; done = true; static const unsigned char a[] = { 0x48, 0x89, 0x5c, 0x24, 0x18 }, b[] = { 0x48, 0x89, 0x5c, 0x24, 0x10 }, c[] = { 0x48, 0x89, 0x5c, 0x24, 0x08 };
    const bool s = detour::Entry("show subtitle", 0x12b2f70, a, 5, (void*)Show, (void**)&showWas), h = detour::Entry("hide subtitle", 0x12b3220, a, 5, (void*)Hide, (void**)&hideWas), k = detour::Entry("kill subtitles", 0x12b3310, b, 5, (void*)Kill, (void**)&killWas);
    const bool l = detour::Entry("dialogue lens", 0xeb91e0, c, 5, (void*)Lens, (void**)&lensWas), p = detour::Call("what the player looks at", 0xeb3ab4, 0x9de450, (void*)Pick, (void**)&pickWas), m = detour::Entry("HUD parts", 0xa4f390, b, 5, (void*)Part, (void**)&partWas);
    Log("speech: subtitles go over the heads: %s; dialogue lens: %s; the speaker is looked at: %s; HUD parts: %s", s && h && k ? "yes" : "NO", l ? "yes" : "NO", p ? "yes" : "NO", m ? "yes" : "NO");
}

// ---- the letters (a thread of our own) ----
enum { kW = 2048, kH = 1024, kFonts = 6 };
struct Quad { float x, y; unsigned short w, h, u, v; };
struct Laid { std::vector<Quad> quads; float w = 0, h = 0; int rows = 0; unsigned gen = 0, serial = 0; };
struct Job { int id, size; std::string text; };
static struct {
    std::mutex m; std::condition_variable wake; std::vector<Job> jobs; std::vector<std::pair<int, std::shared_ptr<Laid>>> done; int px[2] = { 0, 0 }; bool started = false;
    std::vector<unsigned short> pixels; int dirty0 = kH, dirty1 = 0; unsigned gen = 1, serial = 0;   // under `m`
    ComPtr<ID3DBlob> vs, ps; std::atomic<int> shaders{ 0 };
} work;
struct Letter { short x, y, w, h, u, v; float advance; };
struct Maker {
    HDC dc = nullptr; HFONT font[2][kFonts] = {}; int px[2] = { 0, 0 }, rim[2] = { 2, 2 }, ascent[2] = {}, line[2] = {}; std::unordered_map<unsigned, Letter> letters; std::unordered_map<unsigned, float> widths; int penX = 1, penY = 1, tall = 0; bool full = false; unsigned missing = 0;
    static const wchar_t* Name(int i) { static const wchar_t* const n[kFonts] = { L"Segoe UI Semibold", L"Yu Gothic UI Semibold", L"Microsoft JhengHei UI", L"Malgun Gothic", L"MS Gothic", L"Segoe UI Symbol" }; return n[i]; }
    void Sizes(const int* want)
    {
        if (want[0] == px[0] && want[1] == px[1]) return; if (!dc) dc = CreateCompatibleDC(nullptr);
        for (int s = 0; s < 2; ++s) { px[s] = want[s]; rim[s] = std::max(1, (int)(want[s] * 0.075f + 0.5f)); for (int i = 0; i < kFonts; ++i) { if (font[s][i]) DeleteObject(font[s][i]); font[s][i] = CreateFontW(-want[s], 0, 0, 0, i >= 2 && i <= 4 ? FW_BOLD : FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0, ANTIALIASED_QUALITY, 0, Name(i));
            SelectObject(dc, font[s][i]); wchar_t got[64] = L""; GetTextFaceW(dc, 64, got); if (_wcsicmp(got, Name(i))) { DeleteObject(font[s][i]); font[s][i] = nullptr; if (!s) Log("speech: this Windows has no font %ls", Name(i)); } else if (!line[s] || i == 0) { TEXTMETRICW t; GetTextMetricsW(dc, &t); ascent[s] = t.tmAscent; line[s] = (int)(want[s] * 1.16f); } }
            if (!font[s][0]) font[s][0] = CreateFontW(-want[s], 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Arial"); }
        Clear();
    }
    void Clear() { letters.clear(); widths.clear(); penX = penY = 1; tall = 0; full = false; std::lock_guard<std::mutex> l(work.m); work.pixels.assign((size_t)kW * kH, 0); for (int y = kH - 4; y < kH; ++y) for (int x = kW - 4; x < kW; ++x) work.pixels[(size_t)y * kW + x] = 0xffff;   /* full ink, for dots */ work.dirty0 = 0; work.dirty1 = kH; ++work.gen; }
    HFONT For(int s, unsigned c, bool* has = nullptr) { const wchar_t w = (wchar_t)c; for (int i = 0; i < kFonts; ++i) { if (!font[s][i]) continue; SelectObject(dc, font[s][i]); WORD g = 0xffff; if (c < 0xffff && GetGlyphIndicesW(dc, &w, 1, &g, GGI_MARK_NONEXISTING_GLYPHS) == 1 && g != 0xffff) { if (has) *has = true; return font[s][i]; } } if (has) *has = false; return nullptr; }
    const Letter* Get(int s, unsigned c)
    {
        const unsigned key = (unsigned)s << 24 | c; auto f = letters.find(key); if (f != letters.end()) return &f->second; bool has; HFONT h = For(s, c, &has); if (!has) { if (missing++ < 20) Log("speech: no font here has the character U+%04X", c); if (c == '?') return nullptr; const Letter* q = Get(s, '?'); if (!q) return nullptr; const Letter k = *q; return &(letters[key] = k); }
        SelectObject(dc, h); GLYPHMETRICS gm = {}; const MAT2 one = { { 0, 1 }, {}, {}, { 0, 1 } }; const DWORD n = GetGlyphOutlineW(dc, c, GGO_GRAY8_BITMAP, &gm, 0, nullptr, &one); if (n == GDI_ERROR) return nullptr; Letter o = {}; o.advance = gm.gmCellIncX;
        if (n && !floatrules::Space(c)) {
            std::vector<unsigned char> b(n); GetGlyphOutlineW(dc, c, GGO_GRAY8_BITMAP, &gm, n, b.data(), &one); const int bw = (int)gm.gmBlackBoxX, bh = (int)gm.gmBlackBoxY, pitch = (bw + 3) & ~3, r = rim[s] + 1, w = bw + 2 * r, h2 = bh + 2 * r; if ((size_t)pitch * bh > n || w > 300 || h2 > 300) return nullptr;
            if (penX + w + 1 > kW) { penX = 1; penY += tall + 1; tall = 0; } if (penY + h2 + 1 > kH) { full = true; return nullptr; } tall = std::max(tall, h2);
            o.x = (short)(gm.gmptGlyphOrigin.x - r); o.y = (short)(-gm.gmptGlyphOrigin.y - r); o.w = (short)w; o.h = (short)h2; o.u = (short)penX; o.v = (short)penY; penX += w + 1; std::vector<unsigned short> out((size_t)w * h2, 0);
            const float reach = rim[s] + 0.5f; for (int y = 0; y < h2; ++y) for (int x = 0; x < w; ++x) { float best = 0; for (int j = -r; j <= r; ++j) for (int i = -r; i <= r; ++i) { const int a = x - r + i, d = y - r + j; if (a < 0 || d < 0 || a >= bw || d >= bh) continue; const int v = b[(size_t)d * pitch + a]; if (!v) continue; const float e = std::min(1.f, reach - sqrtf((float)(i * i + j * j)) + 0.5f) * v; if (e > best) best = e; } const int a = x - r, d = y - r, fill = a >= 0 && d >= 0 && a < bw && d < bh ? b[(size_t)d * pitch + a] : 0; out[(size_t)y * w + x] = (unsigned short)(fill * 255 / 64 | (int)(best * 255 / 64) << 8); }
            std::lock_guard<std::mutex> l(work.m); for (int y = 0; y < h2; ++y) memcpy(&work.pixels[(size_t)(o.v + y) * kW + o.u], &out[(size_t)y * w], w * 2); work.dirty0 = std::min(work.dirty0, (int)o.v); work.dirty1 = std::max(work.dirty1, o.v + h2); ++work.serial;
        }
        return &(letters[key] = o);
    }
    float Advance(int s, unsigned c) { const unsigned key = (unsigned)s << 24 | c; auto f = widths.find(key); if (f != widths.end()) return f->second; const Letter* l = Get(s, c); return widths[key] = l ? l->advance : 0; }
    std::shared_ptr<Laid> Lay(int s, const Text& t)
    {
        auto o = std::make_shared<Laid>(); auto adv = [&](unsigned c) { return Advance(s, c); }; const float em = (float)px[s]; const auto rows = s ? floatrules::Break(t, em * 40, adv) : floatrules::Wrap(t, em * 15, em * 26, adv); if (full) return o; float widest = 0; for (const auto& r : rows) widest = std::max(widest, r.width);
        o->rows = (int)rows.size(); o->w = widest + 2.f * rim[s]; o->h = (float)(o->rows * line[s] + 2 * rim[s]); float y = (float)(rim[s] + ascent[s] - (px[s] * 0.12f));
        for (const auto& r : rows) { float x = rim[s] + (s ? 0.f : floorf((widest - r.width) / 2)); for (int i = r.from; i < r.to; ++i) { const Letter* l = Get(s, t[i]); if (!l) continue; if (l->w) o->quads.push_back({ floorf(x) + l->x, floorf(y) + l->y, (unsigned short)l->w, (unsigned short)l->h, (unsigned short)l->u, (unsigned short)l->v }); x += l->advance; } y += line[s]; }
        return o;
    }
};
static const char kShader[] =
    "Texture2D<float2> atlas : register(t0);\n"
    "struct V { float4 at : SV_Position; nointerpolation float4 rgb : COLOR; float2 uv : TEXCOORD; };\n"
    "V vs(uint k : SV_VertexID, float4 box : BOX, uint4 from : FROM, float4 rgb : COLOR) { V o; float2 c = float2(k & 1, k >> 1); o.at = float4(box.xy + box.zw * c, 0, 1); o.uv = from.xy + from.zw * c; o.rgb = rgb; return o; }\n"
    "float4 ps(V i) : SV_Target { float2 t = atlas.Load(int3(i.uv, 0)); return i.rgb.a > 0.5 ? float4(i.rgb.rgb * t.x, t.x) : float4(0, 0, 0, t.y); }\n";
static void Work()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); static Maker k; ComPtr<ID3DBlob> err;
    const bool ok = SUCCEEDED(D3DCompile(kShader, sizeof kShader - 1, "floattext", nullptr, nullptr, "vs", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &work.vs, &err)) && SUCCEEDED(D3DCompile(kShader, sizeof kShader - 1, "floattext", nullptr, nullptr, "ps", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &work.ps, &err)); if (!ok) Log("speech: the letters' shader does not compile: %s", err ? (const char*)err->GetBufferPointer() : ""); work.shaders = ok ? 1 : -1;
    for (;;) {
        std::vector<Job> jobs; int px[2]; bool fresh; { std::unique_lock<std::mutex> l(work.m); work.wake.wait(l, [] { return !work.jobs.empty() || work.px[0] != k.px[0] || work.px[1] != k.px[1]; }); jobs.swap(work.jobs); px[0] = work.px[0]; px[1] = work.px[1]; fresh = px[0] != k.px[0] || px[1] != k.px[1]; }
        if (fresh) { const double t = NowMs(); k.Sizes(px); for (int s = 0; s < 2; ++s) { for (unsigned c = 32; c < 127; ++c) k.Get(s, c); for (unsigned c = 0xa1; c < 0x100; ++c) k.Get(s, c); for (unsigned c : { 0x2013u, 0x2014u, 0x2018u, 0x2019u, 0x201cu, 0x201du, 0x2026u }) k.Get(s, c); } Log("speech: letters of %d and %d lines made in %.0f ms on our own thread (%zu, %d rows of the atlas)", px[0], px[1], NowMs() - t, k.letters.size(), k.penY + k.tall); }
        for (const Job& j : jobs) { const Text t = floatrules::Read(j.text.c_str()); auto o = k.Lay(j.size, t); if (k.full) { Log("speech: the atlas is full: begun again"); k.Clear(); o = k.Lay(j.size, t); } std::lock_guard<std::mutex> l(work.m); o->gen = work.gen; o->serial = work.serial; work.done.push_back({ j.id, o }); }
    }
}

// ---- the lines (main thread) ----
struct Line { int id; bool speech, player, toPlayer, ended; UINT handle, form; std::string text; unsigned rgb; double start, until; float length, asked; void* scene; std::shared_ptr<Laid> laid; bool counted, placed, see; float rel[3]; bool haveRel; float push, sx, sy; double goneAt; floatrules::Box box; };
static std::vector<Line> lines; static struct { std::string text; unsigned rgb; int id; std::shared_ptr<Laid> laid; } hud[8]; static std::mutex hudLock; static struct { std::string text; unsigned rgb; bool changed; } hudAsk[8]; static std::atomic<bool> hudAny{ false };
struct MarkLine { std::string text; unsigned rgb = 0; int id = 0, size = 1; std::shared_ptr<Laid> laid; float x = 0, y = 0, to[2] = {}; bool left = false, shown = false; }; static MarkLine marks[25];   // words at a place on the screen with a dotted line to a point (aimed.inl)
static double clock_ = 0; static int nextId = 1; static bool ready = false; static float outW = 0, outH = 0; static double placeMs = 0, drawMs = 0, worstMs = 0; static UINT placeN = 0, drawN = 0, letters = 0, talkedN = 0;
struct Voice { void* scene; UINT handle; int colour; double at; }; static std::vector<Voice> voices;
static unsigned Colour(const Event& e)   // in a conversation or a scene everybody keeps a colour; a remark in passing is yellow
{
    static const unsigned kColours[] = { kYellow, 0x7fd4ff, 0xffb060, 0xff9fd0, 0xc8b4ff, 0xffffff }; if (e.player) return 0x7dff7d; if (!e.scene) return kYellow;
    voices.erase(std::remove_if(voices.begin(), voices.end(), [](const Voice& v) { return clock_ - v.at > 300000; }), voices.end()); for (Voice& v : voices) if (v.scene == e.scene && v.handle == e.handle) { v.at = clock_; return kColours[v.colour]; }
    int c = 0; for (; c < 5; ++c) { bool taken = false; for (const Voice& v : voices) taken |= v.scene == e.scene && v.colour == c; if (!taken) break; } voices.push_back({ e.scene, e.handle, c, clock_ }); return kColours[c];
}
static void Ask(int id, int size, const std::string& t) { { std::lock_guard<std::mutex> l(work.m); work.jobs.push_back({ id, size, t }); } work.wake.notify_one(); }
static void Drain()
{
    std::vector<Event> now; { std::lock_guard<std::mutex> l(eventLock); now.swap(events); any = false; }
    for (Event& e : now) {
        if (e.kind == kKill) { for (Line& l : lines) if (l.speech) l.until = std::min(l.until, clock_); }
        else if (e.kind == kHide) { for (Line& l : lines) if (l.speech && l.handle == e.handle) { l.ended = true; const bool cut = l.length > 0 && clock_ < l.start + l.length * 1000 - 700; l.until = std::min(l.until, std::max(clock_, l.start + (cut ? 600 : 1800))); } }   // a very short line stays long enough to be read
        else {
            if (floatrules::Blank(floatrules::Read(e.text.c_str()))) continue; bool same = false; const bool speech = e.kind == kSpeech; int others = 0;
            if (speech) { for (Line& l : lines) if (l.speech && l.handle == e.handle && !l.ended && l.text == e.text && clock_ - l.start < 1500) same = true; if (same) continue; for (Line& l : lines) if (l.speech && l.handle == e.handle) l.until = 0; }   // one at a time: a new line takes the old one's place
            else { for (size_t i = lines.size(); i-- > 0; ) if (!lines[i].speech && lines[i].handle == e.handle && ++others >= 4) lines[i].until = 0; }
            Line l = {}; l.id = nextId++; l.speech = speech; l.player = e.player; l.toPlayer = e.toPlayer; l.handle = e.handle; l.form = e.form; l.text = e.text; l.rgb = e.rgb ? e.rgb : speech ? Colour(e) : kYellow; l.start = clock_; l.length = speech ? e.seconds : 0; l.asked = speech ? 0 : e.seconds; l.scene = e.scene; l.until = clock_ + 20000; Ask(l.id, 0, l.text); lines.push_back(std::move(l));
        }
    }
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](const Line& l) { return l.until <= clock_; }), lines.end()); if (lines.size() > 24) lines.erase(lines.begin(), lines.end() - 24);
}
#include "labels.inl"
static void Collect()   // what our thread has finished
{
    std::vector<std::pair<int, std::shared_ptr<Laid>>> got; { std::unique_lock<std::mutex> l(work.m, std::try_to_lock); if (!l) return; got.swap(work.done); }
    for (auto& d : got) { for (Line& l : lines) if (l.id == d.first) { l.laid = d.second; if (!l.counted) { l.counted = true; const double s = l.asked > 0 ? l.asked : l.length > 0 ? l.length + 0.5 : floatrules::Seconds(d.second->rows); l.until = std::min(l.until, l.start + 1000 * std::max(s, l.asked > 0 ? 0.0 : 1.8)); } } for (auto& h : hud) if (h.id == d.first) h.laid = d.second; for (auto& m : marks) if (m.id == d.first) m.laid = d.second; TagLaid(d.first, d.second); }
}
static void Talk(bool& open, UINT& speaker) { open = false; speaker = 0; __try { if (void* m = Global(0x58ceb30)) { open = At<bool>(m, 0x4c); speaker = At<UINT>(m, 0x14); } } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static bool Shown() { return classic::Hears() && !classic::MenuOpen(); }
static void Place(float dt)
{
    view::Pose p; float me[8]; if (!classic::ReadPose(p) || !ReadPlayerPlace(me)) { for (Line& l : lines) l.see = false; return; } const float W = outW, H = outH, edge = H * 0.025f; static std::vector<Line*> order; order.clear();
    for (Line& l : lines) {
        l.see = false; Spot s; Look(l.handle, s); if (!s.loaded) { if (!l.goneAt) l.goneAt = clock_; if (clock_ - l.goneAt > 400) l.until = 0; continue; } l.goneAt = 0; if (!l.laid || l.laid->quads.empty()) continue;
        const float k = l.haveRel ? 1 - expf(-dt * 5) : 1; for (int i = 0; i < 3; ++i) l.rel[i] += (s.head[i] - s.feet[i] - l.rel[i]) * k; l.haveRel = true;   // the head's nodding does not shake the words
        const float away = sqrtf((s.feet[0] - me[4]) * (s.feet[0] - me[4]) + (s.feet[1] - me[5]) * (s.feet[1] - me[5]) + (s.feet[2] - me[6]) * (s.feet[2] - me[6])); const bool talk = l.player || l.toPlayer; if (away > 2600) continue;
        if (!l.player) { if (!talk && persons::Off(s.feet)) continue; if (l.speech && !talk && world::Under(s.feet, &p.at.x)) continue; }   // on a floor that is cut away; or under the floor he stands on
        float x, y, depth; view::Seen(p, { s.feet[0] + l.rel[0], s.feet[1] + l.rel[1], s.feet[2] + l.rel[2] + 20 }, x, y, &depth); if (depth <= 1) continue; const float out = std::max(std::max(-x, x - 1), std::max(-y, y - 1)); if (out > 0.05f && !(talk && away < 1600)) continue;
        l.sx = x * W; l.sy = y * H; const float w = l.laid->w, h = l.laid->h; l.box = { std::min(std::max(l.sx - w / 2, edge), W - edge - w), std::min(std::max(l.sy - h, edge), H - edge - h), w, h }; l.see = true;
        auto after = [&](const Line& o) { if (o.speech != l.speech) return o.speech; if (o.handle == l.handle) return o.id > l.id; return o.sy < l.sy - (o.id < l.id ? 30 : -30); };   // Say's words first (a hit belongs right over the head), then speech; the lowest on the screen first; who was first stays first when it is close
        size_t at = order.size(); while (at > 0 && after(*order[at - 1])) --at; order.insert(order.begin() + at, &l);
    }
    static std::vector<floatrules::Box> b; b.clear(); bool open; UINT speaker; Talk(open, speaker); if (open) b.push_back({ W * 0.36f, H * 0.615f, W * 0.28f, H * 0.12f }); const size_t first = b.size();   // the four answers stand there: nothing over them
    for (Line* l : order) b.push_back(l->box); floatrules::Apart(b, H * 0.004f, edge, H - edge);
    for (size_t i = 0; i < order.size(); ++i) { Line& l = *order[i]; const float want = b[first + i].y - l.box.y; l.push = l.placed ? l.push + (want - l.push) * (1 - expf(-dt * 14)) : want; l.placed = true; l.box.y += l.push; }
}
static void Sample()   // main thread, the simulation done and drawing not begun
{
    if (!classic::On() || !OnMainThread()) return; const double t0 = NowMs(); static double last = 0; const float dt = (float)std::min(0.1, (t0 - last) / 1000); last = t0; ready = false; if (outW <= 0) return;
    if (!Shown()) { if (any) Drain(); return; } clock_ += dt * 1000;   // the words wait while a menu stops the game
    if (any || !lines.empty()) Drain();
    if (hudAny.exchange(false)) { std::lock_guard<std::mutex> l(hudLock); for (int i = 0; i < 8; ++i) if (hudAsk[i].changed) { hudAsk[i].changed = false; hud[i].rgb = hudAsk[i].rgb; if (hud[i].text != hudAsk[i].text) { hud[i].text = hudAsk[i].text; if (hud[i].text.empty()) { hud[i].laid.reset(); hud[i].id = 0; } else Ask(hud[i].id = nextId++, 1, hud[i].text); } } }
    aimed::Place(outW, outH); Collect(); unsigned gen; { std::lock_guard<std::mutex> l(work.m); gen = work.gen; } for (Line& l : lines) if (l.laid && l.laid->gen != gen) { l.laid.reset(); Ask(l.id, 0, l.text); } for (auto& h : hud) if (h.laid && h.laid->gen != gen) { h.laid.reset(); Ask(h.id, 1, h.text); } for (auto& m : marks) if (m.laid && m.laid->gen != gen) { m.laid.reset(); Ask(m.id, m.size, m.text); }
    if (!lines.empty()) Place(dt); PlaceTags(gen); ready = true; const double ms = NowMs() - t0; placeMs += ms; ++placeN; worstMs = std::max(worstMs, ms); if (!lines.empty()) ++talkedN;
}

// ---- drawing: one draw ----
struct Instance { float box[4]; unsigned short from[4]; UINT rgb; }; static_assert(sizeof(Instance) == 28);
static struct { bool tried = false, ok = false; ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps; ComPtr<ID3D11InputLayout> layout; ComPtr<ID3D11Buffer> vb; ComPtr<ID3D11Texture2D> atlas; ComPtr<ID3D11ShaderResourceView> srv; ComPtr<ID3D11RasterizerState> raster; ComPtr<ID3D11DepthStencilState> depth; ComPtr<ID3D11BlendState> blend; unsigned gen = 0, serial = 0; } gpu;
enum { kMost = 8000 };
static bool Ready()
{
    if (gpu.tried) return gpu.ok; if (work.shaders == 0) return false; gpu.tried = true; if (work.shaders < 0) return false; ID3D11Device* d = g.device11.Get();
    const D3D11_INPUT_ELEMENT_DESC in[] = { { "BOX", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 }, { "FROM", 0, DXGI_FORMAT_R16G16B16A16_UINT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 }, { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 24, D3D11_INPUT_PER_INSTANCE_DATA, 1 } };
    D3D11_BUFFER_DESC b = {}; b.ByteWidth = kMost * sizeof(Instance); b.Usage = D3D11_USAGE_DYNAMIC; b.BindFlags = D3D11_BIND_VERTEX_BUFFER; b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; D3D11_TEXTURE2D_DESC t = {}; t.Width = kW; t.Height = kH; t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_R8G8_UNORM; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_RASTERIZER_DESC r = {}; r.FillMode = D3D11_FILL_SOLID; r.CullMode = D3D11_CULL_NONE; r.DepthClipEnable = TRUE; D3D11_DEPTH_STENCIL_DESC z = {}; z.DepthFunc = D3D11_COMPARISON_ALWAYS; D3D11_BLEND_DESC bl = {}; auto& q = bl.RenderTarget[0]; q.BlendEnable = TRUE; q.SrcBlend = q.SrcBlendAlpha = D3D11_BLEND_ONE; q.DestBlend = q.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; q.BlendOp = q.BlendOpAlpha = D3D11_BLEND_OP_ADD; q.RenderTargetWriteMask = 7;
    HRESULT hr; if (FAILED(hr = d->CreateVertexShader(work.vs->GetBufferPointer(), work.vs->GetBufferSize(), nullptr, &gpu.vs)) || FAILED(hr = d->CreatePixelShader(work.ps->GetBufferPointer(), work.ps->GetBufferSize(), nullptr, &gpu.ps)) || FAILED(hr = d->CreateInputLayout(in, 3, work.vs->GetBufferPointer(), work.vs->GetBufferSize(), &gpu.layout)) || FAILED(hr = d->CreateBuffer(&b, nullptr, &gpu.vb)) || FAILED(hr = d->CreateTexture2D(&t, nullptr, &gpu.atlas)) || FAILED(hr = d->CreateShaderResourceView(gpu.atlas.Get(), nullptr, &gpu.srv)) || FAILED(hr = d->CreateRasterizerState(&r, &gpu.raster)) || FAILED(hr = d->CreateDepthStencilState(&z, &gpu.depth)) || FAILED(hr = d->CreateBlendState(&bl, &gpu.blend))) { Log("speech: objects for the letters -> 0x%08lx", hr); return false; }
    return gpu.ok = true;
}
static void Upload(ID3D11DeviceContext* c)   // new letters, 256 rows of the atlas a frame at most
{
    std::unique_lock<std::mutex> l(work.m, std::try_to_lock); if (!l || work.pixels.empty()) return; if (work.dirty0 >= work.dirty1) { gpu.gen = work.gen; gpu.serial = work.serial; return; }
    const int y0 = work.dirty0, y1 = std::min(work.dirty1, y0 + 256); const D3D11_BOX box = { 0, (UINT)y0, 0, kW, (UINT)y1, 1 }; c->UpdateSubresource(gpu.atlas.Get(), 0, &box, &work.pixels[(size_t)y0 * kW], kW * 2, 0); work.dirty0 = y1; if (y1 >= work.dirty1) { work.dirty0 = kH; work.dirty1 = 0; gpu.gen = work.gen; gpu.serial = work.serial; }
}
static void Draw(IDXGISwapChain* chain, int background)   // main thread, the world finished and the menus not begun
{
    if (!classic::On() || background || !chain || !OnMainThread()) return; const double t0 = NowMs(); ComPtr<ID3D11Texture2D> back;
    if (outW <= 0 || !ready) { static UINT n = 0; if (outW <= 0 || ++n % 60 == 0) { if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return; D3D11_TEXTURE2D_DESC d; back->GetDesc(&d); outW = (float)d.Width; outH = (float)d.Height; } if (!ready) return; } ready = false; if (!Ready()) return;
    ID3D11DeviceContext* const c = g.context11.Get(); if (gpu.gen != work.gen || gpu.serial != work.serial) Upload(c);
    static std::vector<Instance> v; v.clear(); auto usable = [](const std::shared_ptr<Laid>& l) { return l && !l->quads.empty() && l->gen == gpu.gen && l->serial <= gpu.serial; };
    auto put = [&](const Laid& l, float x, float y, unsigned rgb) { x = floorf(x + 0.5f); y = floorf(y + 0.5f); const float sx = 2 / outW, sy = -2 / outH; const UINT ink = (rgb >> 16 & 255) | (rgb & 0xff00) | (rgb & 255) << 16; for (int pass = 0; pass < 2; ++pass) for (const Quad& q : l.quads) if (v.size() < kMost) v.push_back({ { (x + q.x) * sx - 1, (y + q.y) * sy + 1, q.w * sx, q.h * sy }, { q.u, q.v, q.w, q.h }, pass ? ink | 0xff000000u : 0 }); };   // all rims first: a rim never covers its neighbour's letter
    for (const Line& l : lines) if (l.see && usable(l.laid)) put(*l.laid, l.box.x, l.box.y, l.rgb);
    DrawTags(put, usable);
    float high = 0; for (const auto& h : hud) if (usable(h.laid)) high += h.laid->h; float y = outH * (bar::Size() > 0 ? 0.84f : 0.80f) - high; for (const auto& h : hud) if (usable(h.laid)) { put(*h.laid, outW * 0.026f, y, h.rgb); y += h.laid->h; }
    for (const MarkLine& m : marks) if (m.shown) { const UINT ink = (m.rgb >> 16 & 255) | (m.rgb & 0xff00) | (m.rgb & 255) << 16; const float s = std::max(2.f, floorf(outH / 720)), dx = m.to[0] - m.x, dy = m.to[1] - m.y, l = sqrtf(dx * dx + dy * dy); const int n = std::min(400, (int)(l / (s * 2.5f)));   // the dotted line, then the words
        for (int pass = 0; pass < 2; ++pass) for (int i = 1; i <= n && v.size() < kMost; ++i) { const float e = i == n ? s * 2.2f : s * 0.5f, g = pass ? e : e + s * 0.5f, x = m.x + dx * i / n - g, y = m.y + dy * i / n - g; v.push_back({ { x * 2 / outW - 1, 1 - y * 2 / outH, 4 * g / outW, -4 * g / outH }, { kW - 2, kH - 2, 0, 0 }, pass ? ink | 0xff000000u : 0 }); }
        if (usable(m.laid)) put(*m.laid, m.left ? m.x - m.laid->w - 6 : m.x + 6, m.y - m.laid->h / 2, m.rgb); }
    static bool warm = false; if (!warm && gpu.serial) { warm = true; v.push_back({ { -1, 1, 0.001f, -0.001f }, { 0, 0, 1, 1 }, 0 }); }   // (the first draw makes the pipeline, some 10 ms: now, on entering, and not when somebody first speaks; texel 0,0 is empty)
    if (!v.empty()) {
        if (!back && (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back)) return; D3D11_TEXTURE2D_DESC d; back->GetDesc(&d); outW = (float)d.Width; outH = (float)d.Height; ComPtr<ID3D11RenderTargetView> rtv; if (FAILED(g.device11->CreateRenderTargetView(back.Get(), nullptr, &rtv))) return;
        ContextState11 saved(c); D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(c->Map(gpu.vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, v.data(), v.size() * sizeof(Instance)); c->Unmap(gpu.vb.Get(), 0); const D3D11_VIEWPORT vp = { 0, 0, outW, outH, 0, 1 }; const D3D11_RECT sc = { 0, 0, (LONG)outW, (LONG)outH }; const float factor[4] = {}; ID3D11RenderTargetView* to = rtv.Get(); ID3D11ShaderResourceView* in = gpu.srv.Get(); ID3D11ShaderResourceView* none = nullptr; ID3D11Buffer* vb = gpu.vb.Get(); const UINT stride = sizeof(Instance), zero = 0;
            c->OMSetRenderTargets(1, &to, nullptr); c->OMSetBlendState(gpu.blend.Get(), factor, ~0u); c->OMSetDepthStencilState(gpu.depth.Get(), 0); c->RSSetState(gpu.raster.Get()); c->RSSetViewports(1, &vp); c->RSSetScissorRects(1, &sc); c->IASetInputLayout(gpu.layout.Get()); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); c->IASetVertexBuffers(0, 1, &vb, &stride, &zero);
            c->VSSetShader(gpu.vs.Get(), nullptr, 0); c->PSSetShader(gpu.ps.Get(), nullptr, 0); c->GSSetShader(nullptr, nullptr, 0); c->HSSetShader(nullptr, nullptr, 0); c->DSSetShader(nullptr, nullptr, 0); c->PSSetShaderResources(0, 1, &in); c->DrawInstanced(4, (UINT)v.size(), 0, 0); c->PSSetShaderResources(0, 1, &none); letters = (UINT)v.size() / 2;
        }
        const double ms = NowMs() - t0; drawMs += ms; ++drawN; worstMs = std::max(worstMs, ms);
    }
}
struct AtEnd { IDXGISwapChain* chain; int background; ~AtEnd() { bar::Draw(chain, background); Draw(chain, background); combat::Draw(chain, background); ground::Paint(chain, background, true); } };   // F4RHI_FgHudless has several ways out: this draws at every one of them, after frame generation's copy

// ---- for everybody ----
static void Say(void* actor, const char* utf8, unsigned rgb, float seconds) { if (!classic::On() || !utf8) return; const UINT h = HandleOf(actor); if (h) Push({ kSaid, h, 0, utf8, rgb & 0xffffff, seconds, nullptr, false, false }); }
static void Hud(int line, const char* utf8, unsigned rgb) { if (line < 0 || line > 7 || !classic::On()) return; std::lock_guard<std::mutex> l(hudLock); auto& h = hudAsk[line]; if (h.text == (utf8 ? utf8 : "") && h.rgb == rgb) return; h.text = utf8 ? utf8 : ""; h.rgb = rgb; h.changed = true; hudAny = true; }

static void Mark(int i, const char* utf8, unsigned rgb, int size, float x, float y, float toX, float toY, bool left)   // main thread, every frame while it is to be seen; null: gone. size: 0 as speech, 1 as Hud. left: the words end at x
{
    if (i < 0 || i > 24) return; MarkLine& m = marks[i]; m.shown = utf8 != nullptr; if (!utf8) return; m.rgb = rgb; m.x = x; m.y = y; m.to[0] = toX; m.to[1] = toY; m.left = left; if (m.text != utf8 || m.size != size || !m.id) { m.text = utf8; m.size = size; Ask(m.id = nextId++, size, m.text); }   // (the old words stay until the new ones are made)
}
static void KillAll() { __try { if (void* m = Global(0x58d0ae0)) reinterpret_cast<KillFn>(Exe() + 0x12b3310)(m); } __except (EXCEPTION_EXECUTE_HANDLER) {} }   // the game's own subtitle goes
static void Frame()   // every frame, main thread
{
    static bool was = false; if (!was && !classic::On()) return; if (!OnMainThread()) return; const bool on = classic::On(); static UINT want = bar::Size() > 0 ? 223 : 1; static int height = 0;
    if (on != was) {
        was = on; if (on) { { std::lock_guard<std::mutex> l(eventLock); events.clear(); any = false; } Hook(); char e[16]; if (GetEnvironmentVariableA("F4RHI_CLASSIC_HIDE", e, sizeof e)) want = (UINT)atoi(e); KillAll(); } else { lines.clear(); ready = false; std::lock_guard<std::mutex> l(hudLock); for (int i = 0; i < 8; ++i) { hudAsk[i] = {}; hud[i] = {}; } }
        hide = on ? want : 0; AskHud();
    }
    if (!on) return; if (outH > 0 && (int)outH != height) { height = (int)outH; char e[16]; float k = GetEnvironmentVariableA("F4RHI_CLASSIC_TEXT", e, sizeof e) ? (float)atof(e) : 1; k = k > 0.4f && k < 3 ? k : 1; { std::lock_guard<std::mutex> l(work.m); work.px[0] = std::max(11, (int)(outH * 40 / 2160 * k + 0.5f)); work.px[1] = std::max(10, (int)(outH * 30 / 2160 * k + 0.5f)); } if (!work.started) { work.started = true; std::thread(Work).detach(); } else work.wake.notify_one(); }
    bar::Frame(outH); static UINT n = 0; if (++n % 1800 == 900) { Log("speech: %u lines came, %u ended, %u times all; the dialogue's lens asked %u times, the speaker named %u times; main thread: %.4f ms a frame to place (%u of %u frames with words), %.4f ms a frame to draw (%u frames, %u letters last), worst %.3f ms", shown.load(), hidden.load(), killed.load(), lens.load(), picks.load(), placeN ? placeMs / placeN : 0, talkedN, placeN, drawN ? drawMs / drawN : 0, drawN, letters, worstMs); placeMs = drawMs = worstMs = 0; placeN = drawN = talkedN = 0; }
}

// ---- tests ----
struct Near { UINT form, handle; float away, at[3]; };
static int People(Near* out, int most)   // everybody the game is moving, nearest first
{
    int n = 0; __try { char* p = static_cast<char*>(Global(0x58cee98)); const float* me = &At<float>(Global(classic::kPlayer), 0xd0); if (!p) return 0; const UINT* h = At<UINT*>(p, 0x40); const UINT count = At<UINT>(p, 0x50); if (!h || count > 4096) return 0;
        for (UINT i = 0; i < count; ++i) { char* r = Take(h[i]); if (!r) continue; Near o; o.form = At<UINT>(r, 0x14); o.handle = h[i]; memcpy(o.at, &At<float>(r, 0xd0), 12); const bool ok = Slot<void* (*)(void*)>(r, 0x460)(r) && !Slot<bool (*)(void*, bool)>(r, 0x600)(r, false); Give(r); if (!ok) continue; o.away = sqrtf((o.at[0] - me[0]) * (o.at[0] - me[0]) + (o.at[1] - me[1]) * (o.at[1] - me[1]) + (o.at[2] - me[2]) * (o.at[2] - me[2])); int k = n < most ? n++ : most; for (; k > 0 && out[k - 1].away > o.away; --k) if (k < most) out[k] = out[k - 1]; if (k < most) out[k] = o; } } __except (EXCEPTION_EXECUTE_HANDLER) {} return n;
}
static UINT FormOf(UINT handle) { UINT form = 0; __try { if (char* r = Take(handle)) { form = At<UINT>(r, 0x14); Give(r); } } __except (EXCEPTION_EXECUTE_HANDLER) {} return form; }
static void SayAt(UINT handle, const char* t, unsigned rgb, float seconds) { char* r = nullptr; __try { r = Take(handle); } __except (EXCEPTION_EXECUTE_HANDLER) {} Say(r, t, rgb, seconds); __try { Give(r); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static int Byte(size_t rva) { __try { return *reinterpret_cast<unsigned char*>(Exe() + rva); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
static void Subs(int v) { static int was[2] = { -1, -1 }; static const size_t at[2] = { 0x3809e40, 0x3809e28 }; __try { for (int i = 0; i < 2; ++i) { unsigned char& b = *reinterpret_cast<unsigned char*>(Exe() + at[i]); if (was[i] < 0) was[i] = b; b = (unsigned char)(v < 0 ? was[i] : v); } } __except (EXCEPTION_EXECUTE_HANDLER) {} }   // a test only: the player's subtitle settings, in memory; -1: as they were
static void Answer(int k) { __try { reinterpret_cast<void (*)(void*, int)>(Exe() + 0xca3160)(Global(0x58ceb30), k); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static void Pipboy() { __try { if (void* m = Global(0x59d9dd0)) reinterpret_cast<void (*)(void*, const void*)>(Exe() + 0xc1f010)(m, reinterpret_cast<const void* (*)()>(Exe() + 0x204bd30)()); } __except (EXCEPTION_EXECUTE_HANDLER) {} }   // as its key does
static bool Console(const char* c)
{
    auto rest = [](const char* p) { std::string o; for (; *p; ++p) { if (p[0] == '\\' && p[1] == 'u') { unsigned u = 0; int k = 0; if (sscanf_s(p + 2, "%4x%n", &u, &k) == 1 && k == 4) { if (u < 0x80) o += (char)u; else if (u < 0x800) { o += (char)(0xc0 | u >> 6); o += (char)(0x80 | (u & 63)); } else { o += (char)(0xe0 | u >> 12); o += (char)(0x80 | (u >> 6 & 63)); o += (char)(0x80 | (u & 63)); } p += 5; continue; } } o += *p; } return o; };
    int n = 0; UINT id = 0; float seconds = 0; static Near near_[16];
    auto who = [&](UINT i) -> UINT { if (i == 0x14) return HandleOf(Global(classic::kPlayer)); const int k = People(near_, 16); if (i >= 1 && (int)i <= k && i < 0x14) return near_[i - 1].handle; for (int j = 0; j < k; ++j) if (near_[j].form == i) return near_[j].handle; return 0; };   // 14: the player; 1 to 10 (hexadecimal): the first to the sixteenth nearest; else a form ID
    const bool tell = !strncmp(c, "tell ", 5);   // to the player: at the picture's edge when the speaker is outside it
    if ((tell || !strncmp(c, "say ", 4)) && sscanf_s(c + (tell ? 5 : 4), "%x %n", &id, &n) == 1 && n && (n += tell ? 5 : 4)) { const UINT h = who(id); const std::string t = rest(c + n); Log("console: classic say: %x (%08x): %.80s", id, h, t.c_str()); if (h) Push({ kSpeech, h, id, t, 0, 0, id == 0x14 ? nullptr : (void*)1, tell, id == 0x14 }); return true; }
    if (sscanf_s(c, "sayat %x %f %n", &id, &seconds, &n) == 2 && n) { const UINT h = who(id); SayAt(h, rest(c + n).c_str(), 0xff5040, seconds); return true; }
    if (sscanf_s(c, "hudline %u %n", &id, &n) == 1) { Hud((int)id, n ? rest(c + n).c_str() : "", 0x7dff7d); return true; }
    if (!strcmp(c, "people")) { const int k = People(near_, 16); view::Pose p; const bool ok = classic::ReadPose(p); for (int i = 0; i < k; ++i) { float x = 0, y = 0; if (ok) view::Seen(p, { near_[i].at[0], near_[i].at[1], near_[i].at[2] + 120 }, x, y); Log("console: people %x: %08x, %.0f away, at %.2f %.2f of the picture, %.0f %.0f %.0f", i + 1, near_[i].form, near_[i].away, x, y, near_[i].at[0], near_[i].at[1], near_[i].at[2]); } return true; }
    if (!strcmp(c, "people near")) {   // everybody within 1,500: how high against his feet, and what the cutaway makes of them there
        static Near all[64]; const int k = People(all, 64); view::Pose p; float me[8]; if (!classic::ReadPose(p) || !ReadPlayerPlace(me)) return true; int in = 0; for (int i = 0; i < k; ++i) in += all[i].away <= 1500; Log("console: people near: he stands at %.0f %.0f %.0f; %d within 1500, %d in all", me[4], me[5], me[6], in, k);
        for (int i = 0; i < k && all[i].away <= 1500; ++i) { const Near& o = all[i]; float x = 0, y = 0, level = world::kNone; view::Seen(p, { o.at[0], o.at[1], o.at[2] + 60 }, x, y); const bool known = world::Goes(o.at, level), up = persons::Off(o.at), under = world::Under(o.at, &p.at.x), out = x < 0 || x > 1 || y < 0 || y > 1; const float from[3] = { o.at[0], o.at[1], o.at[2] + 60 }, to[3] = { p.at.x, p.at.y, p.at.z }; const float hit = world::Pick(from, to, 41); char what[48] = "nothing"; if (hit <= 1) sprintf_s(what, "something %.0f over their feet", 60 + (to[2] - from[2]) * hit);
            Log("console: people near: %08x, %.0f away, feet %+.0f against his, at %.3f %.3f of the picture: %s; everything goes from %+.0f over their feet; between them and the eye: %s", o.form, o.away, o.at[2] - me[6], x, y, out ? "outside it" : up ? "on a floor that is cut away" : under ? "under the floor he stands on" : "drawn", known && level < world::kNone ? level - o.at[2] : 99999.f, what); } return true; }
    if (sscanf_s(c, "talk %x", &id) == 1) { const UINT h = who(id); const UINT form = FormOf(h); char t[64]; sprintf_s(t, "%x.activate player", form); if (form) reinterpret_cast<void (*)(const char*)>(Exe() + 0x125b4a0)(t); Log("console: classic talk: %s", t); return true; }
    if (sscanf_s(c, "answer %u", &id) == 1) { Answer((int)id); Log("console: classic answer %u", id); return true; }
    if (sscanf_s(c, "hide %u", &id) == 1) { hide = id; AskHud(); Log("console: classic hide %u", id); return true; }
    if (!strncmp(c, "bar ", 4)) { const bool ok = bar::Console(c + 4); Log("console: classic %s%s", c, ok ? "" : ": not known"); return true; }
    int v = 0; if (sscanf_s(c, "subs %d", &v) == 1) { Subs(v); Log("console: classic subs %d", v); return true; }
    if (!strcmp(c, "pipboy")) { Pipboy(); Log("console: classic pipboy"); return true; }
    if (!strcmp(c, "words")) { bool open; UINT sp; Talk(open, sp); Log("console: words: %zu lines, dialogue menu %d, speaker %08x, a menu that stops the game: %d, came %u, ended %u, lens %u, named %u", lines.size(), open, sp, classic::MenuOpen(), shown.load(), hidden.load(), lens.load(), picks.load()); Log("console: words: the player's own subtitle settings: dialogue %d, others %d", Byte(0x3809e40), Byte(0x3809e28));
        for (const Line& l : lines) Log("console: words:   %08x %s, %.1f s so far, %.1f to go, at %.0f %.0f, %.0f x %.0f, pushed %.0f: %.60s", l.form, l.see ? "seen" : "not seen", (clock_ - l.start) / 1000, (l.until - clock_) / 1000, l.box.x, l.box.y, l.box.w, l.box.h, l.push, l.text.c_str()); return true; }
    return false;
}
}   // namespace floattext
}
