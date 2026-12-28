// A red line round everybody the player is fighting, as in the old games (docs\classic\notes_aimed.md, section 6). Part of f4rhi.cpp.
//
//   namespace aimed { void Outline(void* const* actors, int n, unsigned seen = ~0u); }
//     main thread; each frame or when something changes; n = 0: nobody. seen: bit i: the player can see actors[i], and the line goes round all of
//     them, whatever stands in front; without the bit it is drawn only where they themselves are to be seen in the picture. Sixteen at most.
//
// Each mesh of theirs that the game draws into the world's g-buffer is drawn once more, with the game's own shaders, into a depth and stencil target
// of ours at the size of the finished picture (the layer, Context::MaskDraw): the stencil is the person's number, and the viewport takes the frame's
// jitter back out. After DLSS and the tone map, before frame generation takes its picture and before the words, one rectangle a person draws the line
// round that shape. So it is as sharp and as steady as the picture, of one width, and never in DLSS's history. Weapons in hand belong to the shape.
// The player is drawn into the mask too, without a line: who stands behind the player has no line across the player.
//
//   namespace outline { bool Lit(unsigned handle, unsigned colour, float lit); }
//     main thread, before Frame, every frame it is wanted: look.inl's highlight of a person (under the arrow, or while the key is held). The same line in
//     that colour, a glow outside it and a breath of the colour on the whole person, only where they are to be seen. False: no room or no mask.
extern "C" void N11_SetMask(int (*maskFor)(const void* ib, unsigned long long byte, const float* bones, const float* world, unsigned* ref, float* place), ID3D11DepthStencilView* view); extern "C" void N11_MaskOn(int on);
extern "C++" {
namespace outline {
using classic::At; using classic::Global; using floattext::Take; using floattext::Give; using floattext::HandleOf; using floattext::Slot;
enum { kMost = 16, kLit = 8, kAll = kMost + 1 + kLit, kPlayer = 255 };   // who: those with a red line, the player, those lit up (their numbers in the mask are their places + 1)
 static float width = 2.5f; static unsigned colour = 0xff3c28, selfColour = 0xffd21e;   // of 2160 lines; selfColour: the line round the player (F4RHI_CLASSIC_SELF, Settings > Gameplay)
struct Mesh { const void* ib; UINT64 from, to; const char* geo; UINT ref; };
struct Who { UINT handle = 0; bool seen = true; void* root = nullptr; double at = 0; std::vector<Mesh> mesh; float box[4] = {}; bool there = false, under = false; unsigned ink = 0; float lit = -1; UINT wanted = 0; };   // lit: -1 a line only; 0 .. 1: colour on the body too. wanted: the frame it was last asked for

static Who who[kAll]; static int count = 0; static UINT frameNow = 1; static std::mutex lock; static std::vector<Mesh> all; static std::atomic<UINT> drawn{ 0 }, asked{ 0 }, others{ 0 }; static float place[2] = {}; static UINT64 placeAt = ~0ull; static bool on = false;
static struct { bool tried = false, ok = false; UINT w = 0, h = 0; ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11DepthStencilView> dsv; ComPtr<ID3D11ShaderResourceView> z, s; ID3D11ShaderResourceView* scene = nullptr; ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps; ComPtr<ID3D11Buffer> cb; ComPtr<ID3D11RasterizerState> raster; ComPtr<ID3D11DepthStencilState> depth; ComPtr<ID3D11BlendState> blend; } gpu;
static std::map<const void*, std::pair<UINT, UINT>> tally; static bool tallying = false;   // tests ("classic outline who"): each mesh, how often a draw of it was asked about and how often it went into the mask
static double costMs = 0, worstMs = 0; static int frames = 0;

static void Walk(char* n, UINT ref, std::vector<Mesh>& to, int depth)
{
    if (!n || depth > 40 || to.size() >= 96) return;
    if (Slot<void* (*)(void*)>(n, 0x18)(n)) { char** kids = At<char**>(n, 0x128); const int c = At<unsigned short>(n, 0x132); for (int i = 0; kids && i < c; ++i) Walk(kids[i], ref, to, depth + 1); return; }
    if (!Slot<void* (*)(void*)>(n, 0x40)(n)) return; char* const shape = At<char*>(n, 0x148); char* const ib = shape ? At<char*>(shape, 0x10) : nullptr; const UINT tris = At<UINT>(n, 0x160); if (!ib || !At<void*>(ib, 0) || !tris || tris > 1000000) return;
    const UINT64 from = At<UINT>(ib, 0x48); to.push_back({ At<void*>(ib, 0), from, from + (UINT64)tris * 6, n, ref });
}
// Where the game has just put this mesh, in the world: the same numbers its constants are made of (they agree to a thousandth of a unit), so two people in the same coat are told apart.
static bool Where(const char* geo, bool skinned, float out[3])
{
    const char* skin = *reinterpret_cast<const char* const*>(geo + 0x140); if ((skin != nullptr) != skinned) return false; if (!skin) { memcpy(out, geo + 0xa0, 12); return true; }
    const float* const* bone = *reinterpret_cast<const float* const* const*>(skin + 0x28); const char* data = *reinterpret_cast<const char* const*>(skin + 0x40); if (!bone || !data || !bone[0]) return false; data = *reinterpret_cast<const char* const*>(data + 0x10); if (!data) return false;
    const float* const W = bone[0]; const float* const B = reinterpret_cast<const float*>(data + 0x10); for (int i = 0; i < 3; ++i) out[i] = W[15] * (W[i] * B[12] + W[4 + i] * B[13] + W[8 + i] * B[14]) + W[12 + i]; return true;
}
static void Camera(UINT64 frame)   // the jitter of this frame, in pixels of the mask
{
    if (placeAt == frame) return; CameraRead cam = {}; CameraPick pick = {}; CameraMore more = {}; if (!ReadCameraCache(&cam, &pick) || !ReadCameraMore(pick.picked, &more)) return; placeAt = frame; float best = 1e30f;
    for (int turned = 0; turned < 2; ++turned) { float d[2] = {}, l = 0, rest = 0; const auto el = [&](const float* m, int r, int c) { return turned ? m[c * 4 + r] : m[r * 4 + c]; }; for (int c = 0; c < 4; ++c) { const float w = el(cam.viewProj, 3, c); l += w * w; for (int r = 0; r < 2; ++r) d[r] += (el(cam.viewProj, r, c) - el(more.unjittered, r, c)) * w; }
        if (!(l > 1e-12f)) continue; for (int r = 0; r < 2; ++r) { d[r] /= l; for (int c = 0; c < 4; ++c) { const float e = el(cam.viewProj, r, c) - el(more.unjittered, r, c) - d[r] * el(cam.viewProj, 3, c); rest += e * e; } } if (rest < best && fabsf(d[0]) < 0.01f && fabsf(d[1]) < 0.01f) { best = rest; place[0] = -d[0] * gpu.w / 2; place[1] = d[1] * gpu.h / 2; } }
}
static const Mesh* Nearest(const Mesh* a, const Mesh* b, const float* m, bool skinned, float& best)
{
    const Mesh* hit = nullptr; best = 1e9f; __try { for (; a <= b; ++a) { float p[3]; if (!Where(a->geo, skinned, p)) continue; float e = 0; for (int i = 0; i < 3; ++i) { const float d = fabsf(p[i] - m[i * 4 + 3]); e = d > e ? d : e; } if (e < best) { best = e; hit = a; } } } __except (EXCEPTION_EXECUTE_HANDLER) { hit = nullptr; } return hit;
}
static int Ask(const void* ib, unsigned long long byte, const float* bones, const float* world, unsigned* ref, float* to)   // from the layer, at each draw into the world's g-buffer
{
    std::lock_guard<std::mutex> l(lock); asked.fetch_add(1, std::memory_order_relaxed); auto i = std::upper_bound(all.begin(), all.end(), std::make_pair(ib, (UINT64)byte), [](const std::pair<const void*, UINT64>& k, const Mesh& m) { return k.first != m.ib ? k.first < m.ib : k.second < m.from; });
    if (i == all.begin() || !(bones || world)) return 0; const UINT64 from = (i - 1)->from; if ((i - 1)->ib != ib || byte >= (i - 1)->to) return 0; Camera(g_presentIndex); const float* const m = bones ? bones : world; float best; const Mesh* const last = &*(i - 1); const Mesh* first = last; while (first != all.data() && (first - 1)->ib == ib && (first - 1)->from == from) --first; const Mesh* const hit = Nearest(first, last, m, bones != nullptr, best);
    static int said = 0; if (said < 24) { ++said; Log("outline: a %s mesh of %u triangles, %d with that mesh: number %u, off by %.3f", bones ? "skinned" : "rigid", (UINT)(((i - 1)->to - from) / 6), (int)(last - first + 1), hit ? hit->ref : 0, best); }
    if (tallying) { for (const Mesh* m = first; m <= last; ++m) ++tally[m->geo].first; if (hit && best <= 6) ++tally[hit->geo].second; }
    if (!hit || best > 6) { others.fetch_add(1, std::memory_order_relaxed); return 0; } *ref = hit->ref; to[0] = place[0]; to[1] = place[1]; to[2] = (float)gpu.w; to[3] = (float)gpu.h; drawn.fetch_add(1, std::memory_order_relaxed); return 1;
}
static const char kShader[] = R"(
struct Box { float4 at; uint id, seen, ink; float lit; }; cbuffer C : register(b0) { float4 size; float4 scene; float4 ink; Box box[25]; };
Texture2D<float> zm : register(t0); Texture2D<uint2> number : register(t1); Texture2D<float> zs : register(t2);
void vs(uint k : SV_VertexID, uint i : SV_InstanceID, out float4 at : SV_Position, nointerpolation out uint me : ME) { float2 p = lerp(box[i].at.xy, box[i].at.zw, float2(k & 1, k >> 1)); at = float4(p * size.zw * float2(2, -2) + float2(-1, 1), 0, 1); me = i; }
bool Hidden(int2 q, float z) { const float s = zs.Load(int3((q + 0.5) * scene.xy, 0)); return 1 - s > (1 - z) * 1.01; }   // the world stands before them there
float4 ps(float4 at : SV_Position, nointerpolation uint me : ME) : SV_Target
{
    const int2 p = int2(at.xy), last = int2(size.xy) - 1; const uint id = box[me].id, here = number.Load(int3(p, 0)).g; const float lit = box[me].lit; const float3 colour = float3(box[me].ink >> 16 & 255, box[me].ink >> 8 & 255, box[me].ink & 255) / 255.0;
    if (here == id) { if (lit < 0 || (!box[me].seen && Hidden(p, zm.Load(int3(p, 0))))) discard; const float a = 0.13 + 0.3 * lit; return float4(lerp(colour, 1, 0.3 * lit) * a, a); }   // the body itself
    const int r = (int)ink.w; float best = 1e9; int2 q = p;
    for (int y = -r; y <= r; ++y) for (int x = -r; x <= r; ++x) { const float d = x * x + y * y; const int2 o = p + int2(x, y); if (d < best && all(o >= 0) && all(o <= last) && number.Load(int3(o, 0)).g == id) { best = d; q = o; } }
    float a = saturate(scene.w + 1 - sqrt(best));
    if (lit >= 0 && a < 0.35) { static const int2 way[8] = { int2(8, 0), int2(6, 6), int2(0, 8), int2(-6, 6), int2(-8, 0), int2(-6, -6), int2(0, -8), int2(6, -6) }; int n = 0; int2 o = p; [unroll] for (int k = 0; k < 8; ++k) { const int2 w = p + int2(way[k] * size.y / 2160); if (all(w >= 0) && all(w <= last) && number.Load(int3(w, 0)).g == id) { ++n; o = w; } } const float glow = saturate(n / 6.0) * 0.35; if (glow > a) { a = glow; if (best > 1e8) q = o; } }   // the glow
    if (a <= 0) discard; bool4 shut = false;                                 // a small hole in them (a net, a strap): no line inside the body
    for (int k = 1; k <= 14; ++k) { const int e = k * ((int)ink.w + 1) / 2; shut.x = shut.x || number.Load(int3(p + int2(e, 0), 0)).g == id; shut.y = shut.y || number.Load(int3(p - int2(e, 0), 0)).g == id; shut.z = shut.z || number.Load(int3(p + int2(0, e), 0)).g == id; shut.w = shut.w || number.Load(int3(p - int2(0, e), 0)).g == id; } if (all(shut)) discard;
    const float z = zm.Load(int3(q, 0));
    if (here != 0 && zm.Load(int3(p, 0)) < z) discard;                                                                     // somebody else of the mask stands before them
    if (!box[me].seen && Hidden(q, z)) discard;                                                                            // the world does
    return float4(colour * a, a);
})";
struct Constants { float size[4], scene[4], ink[4]; struct { float at[4]; UINT id, seen, ink; float lit; } box[kAll]; }; static_assert(kAll == 25, "Box box[25] in the shader");
static bool Ready()
{
    if (gpu.tried) return gpu.ok; if (g.mode != 3 || !g.device11) return false; gpu.tried = true; ID3D11Device* d = g.device11.Get(); ComPtr<ID3DBlob> v, p, err; D3D11_BUFFER_DESC b = {}; b.ByteWidth = sizeof(Constants); b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_RASTERIZER_DESC r = {}; r.FillMode = D3D11_FILL_SOLID; r.CullMode = D3D11_CULL_NONE; r.DepthClipEnable = TRUE; D3D11_DEPTH_STENCIL_DESC z = {}; z.DepthFunc = D3D11_COMPARISON_ALWAYS; D3D11_BLEND_DESC bl = {}; auto& q = bl.RenderTarget[0]; q.BlendEnable = TRUE; q.SrcBlend = q.SrcBlendAlpha = D3D11_BLEND_ONE; q.DestBlend = q.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; q.BlendOp = q.BlendOpAlpha = D3D11_BLEND_OP_ADD; q.RenderTargetWriteMask = 7;
    gpu.ok = SUCCEEDED(D3DCompile(kShader, sizeof kShader - 1, "outline", nullptr, nullptr, "vs", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &v, &err)) && SUCCEEDED(D3DCompile(kShader, sizeof kShader - 1, "outline", nullptr, nullptr, "ps", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &p, &err)) && SUCCEEDED(d->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &gpu.vs)) && SUCCEEDED(d->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &gpu.ps)) && SUCCEEDED(d->CreateBuffer(&b, nullptr, &gpu.cb)) && SUCCEEDED(d->CreateRasterizerState(&r, &gpu.raster)) && SUCCEEDED(d->CreateDepthStencilState(&z, &gpu.depth)) && SUCCEEDED(d->CreateBlendState(&bl, &gpu.blend));
    if (!gpu.ok) Log("outline: its objects could not be made: %s", err ? (const char*)err->GetBufferPointer() : ""); return gpu.ok;
}
static bool Target(UINT w, UINT h)
{
    if (gpu.dsv && gpu.w == w && gpu.h == h) return true; if (!w || !h) return false; N11_MaskOn(0); gpu.dsv.Reset(); gpu.z.Reset(); gpu.s.Reset(); gpu.t.Reset(); ID3D11Device* d = g.device11.Get();
    D3D11_TEXTURE2D_DESC t = {}; t.Width = w; t.Height = h; t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_R24G8_TYPELESS; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE; D3D11_DEPTH_STENCIL_VIEW_DESC v = {}; v.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    D3D11_SHADER_RESOURCE_VIEW_DESC a = {}; a.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; a.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; a.Texture2D.MipLevels = 1; D3D11_SHADER_RESOURCE_VIEW_DESC s = a; s.Format = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    if (FAILED(d->CreateTexture2D(&t, nullptr, &gpu.t)) || FAILED(d->CreateDepthStencilView(gpu.t.Get(), &v, &gpu.dsv)) || FAILED(d->CreateShaderResourceView(gpu.t.Get(), &a, &gpu.z)) || FAILED(d->CreateShaderResourceView(gpu.t.Get(), &s, &gpu.s))) { Log("outline: no mask of %u x %u", w, h); gpu.ok = false; return false; }
    gpu.w = w; gpu.h = h; N11_SetMask(Ask, gpu.dsv.Get()); Log("outline: a mask of %u x %u, %.0f MB", w, h, w * (double)h * 4 / 1048576); return true;
}
static bool Upper(const float* feet) { return persons::Off(feet); }   // on a floor that is cut away
static bool Look(Who& w, UINT ref, double now, const view::Pose& pose)   // the meshes of one person, and where in the picture they are
{
    w.there = false; char* r = w.handle ? Take(w.handle) : nullptr; if (!r) { w.root = nullptr; w.mesh.clear(); return false; } void* const root = Slot<void* (*)(void*)>(r, 0x460)(r);
    if (!root || (ref != kPlayer && (Slot<bool (*)(void*, bool)>(r, 0x600)(r, false) || Upper(&At<float>(r, 0xd0))))) { w.root = nullptr; w.mesh.clear(); Give(r); return false; }   // dead, or not to be seen at all
    w.under = ref != kPlayer && world::Under(&At<float>(r, 0xd0), &pose.at.x);   // under the floor he stands on: a line only where they themselves are to be seen
    if (root != w.root || now - w.at > 250) { w.mesh.clear(); w.root = nullptr; Walk(static_cast<char*>(root), ref, w.mesh, 0); w.root = root; w.at = now + ref % 8 * 15; }
    const float* const b = &At<float>(root, 0xb0); const float k = std::max(60.f, std::min(b[3], 600.f)) * 1.15f; w.box[0] = w.box[1] = 1e9f; w.box[2] = w.box[3] = -1e9f; for (int i = 0; i < 8; ++i) { float x, y, z; view::Seen(pose, { b[0] + (i & 1 ? k : -k), b[1] + (i & 2 ? k : -k), b[2] + (i & 4 ? k : -k) }, x, y, &z); if (z <= 1) continue; w.box[0] = std::min(w.box[0], x * gpu.w); w.box[1] = std::min(w.box[1], y * gpu.h); w.box[2] = std::max(w.box[2], x * gpu.w); w.box[3] = std::max(w.box[3], y * gpu.h); }
    for (int i = 0; i < 4; ++i) w.box[i] = std::max(0.f, std::min(w.box[i], (float)(i & 1 ? gpu.h : gpu.w))); w.there = w.box[2] > w.box[0] && w.box[3] > w.box[1]; Give(r); return w.there;
}
static bool LookSafely(Who& w, UINT ref, double now, const view::Pose& pose) { __try { return Look(w, ref, now, pose); } __except (EXCEPTION_EXECUTE_HANDLER) { w.root = nullptr; w.there = false; w.mesh.clear(); return false; } }
static bool Self()   // the player has a line of his own, wherever he stands
{
    static int v = -1; static UINT n = 0; if (v < 0 || ++n % 15 == 0) { char e[16]; v = !f4opt::Env("F4RHI_CLASSIC_SELF", e, sizeof e) || atoi(e) > 0; } return v && classic::Hears();
}
static bool self = false;
#include "seen.inl"   // test word "classic seen NAME"
static bool Lit(UINT handle, unsigned ink, float lit)
{
    if (!handle || g.mode != 3 || (gpu.tried && !gpu.ok)) return false; Who* to = nullptr; for (int i = kMost + 1; i < kAll; ++i) { Who& w = who[i]; if (w.handle == handle) { to = &w; break; } if (w.wanted != frameNow && (!to || w.wanted < to->wanted)) to = &w; } if (!to) return false;
    if (to->handle != handle) { to->handle = handle; to->root = nullptr; to->mesh.clear(); } to->ink = ink; to->lit = lit; to->seen = false; to->wanted = frameNow; return true;
}
static void Off() { if (!on) return; on = false; N11_MaskOn(0); std::lock_guard<std::mutex> l(lock); all.clear(); }
static void Follow();
static void Frame(void* rendererData, void* renderTargetManager)   // main thread, before the world is drawn
{
    Follow();     self = classic::On() && Self(); int lit = 0; for (int i = 0; i < count; ++i) who[i].lit = -1; for (int i = kMost + 1; i < kAll; ++i) { Who& w = who[i]; w.there = false; if (w.wanted != frameNow) continue; bool twice = false; for (int k = 0; k < count; ++k) if (who[k].handle == w.handle) { who[k].lit = w.lit; twice = true; } if (twice) w.wanted = 0; else ++lit; } const UINT now = frameNow++;   // (who has a red line already keeps it, and is lit up)
    if ((!count && !self && !lit) || !classic::On() || !rendererData || !renderTargetManager || !OnMainThread() || floattext::outW <= 0) { Off(); return; } view::Pose pose; if (!Ready() || !Target((UINT)floattext::outW, (UINT)floattext::outH) || !classic::ReadPose(pose)) { Off(); return; }
    const double t = NowMs(); const UINT ds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kDepthStencilTargetIds)[game::DS_MAIN]; gpu.scene = ds < 13 ? static_cast<const game::RendererData*>(rendererData)->depthStencilTargets[ds].srViewDepth : nullptr;
    int n = 0; for (int i = 0; i < count; ++i) n += LookSafely(who[i], i + 1, t, pose); for (int i = kMost + 1; lit && i < kAll; ++i) if (who[i].wanted == now) n += LookSafely(who[i], i + 1, t, pose); who[kMost].handle = HandleOf(Global(classic::kPlayer)); if ((n || self) && LookSafely(who[kMost], kPlayer, t, pose)) { Who& p = who[kMost]; bool near_ = self; for (int i = 0; i < kAll; ++i) if (i < count || i > kMost) near_ = near_ || (who[i].there && who[i].box[0] < p.box[2] && p.box[0] < who[i].box[2] && who[i].box[1] < p.box[3] && p.box[1] < who[i].box[3]); p.there = near_; }   // some thirty draws: only where the player can stand before somebody
    { std::lock_guard<std::mutex> l(lock); if (self && who[kMost].there) ++n; all.clear(); if (n) for (int i = 0; i < kAll; ++i) if ((i < count || i >= kMost) && who[i].there) all.insert(all.end(), who[i].mesh.begin(), who[i].mesh.end()); std::sort(all.begin(), all.end(), [](const Mesh& a, const Mesh& b) { return a.ib != b.ib ? a.ib < b.ib : a.from < b.from; }); }
    if (!n) { Off(); return; } g.context11->ClearDepthStencilView(gpu.dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0); on = true; N11_MaskOn(1); const double ms = NowMs() - t; costMs += ms; worstMs = std::max(worstMs, ms);
    if (++frames >= 300) { Log("outline: %d of %d people (%d lit up), %zu meshes; a frame: %.1f draws into the mask of %.0f asked, %.1f of somebody else with the same mesh; main thread %.3f ms, worst %.3f; jitter %.2f %.2f", n, count + lit + self, lit, all.size(), (double)drawn.exchange(0) / frames, (double)asked.exchange(0) / frames, (double)others.exchange(0) / frames, costMs / frames, worstMs, place[0], place[1]); frames = 0; costMs = worstMs = 0; }
}
static void Draw(IDXGISwapChain* chain, int background)   // main thread, the picture finished but for the interface
{
    if (!on || background || !chain || !OnMainThread() || !gpu.dsv) return; N11_MaskOn(0); struct Stage { Stage() { N11_GpuProfStage("outline"); } ~Stage() { N11_GpuProfStage("ui"); } } stage; ID3D11DeviceContext* const c = g.context11.Get(); ComPtr<ID3D11Texture2D> back; if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return; D3D11_TEXTURE2D_DESC d; back->GetDesc(&d); ComPtr<ID3D11RenderTargetView> rtv; if (d.Width != gpu.w || d.Height != gpu.h || FAILED(g.device11->CreateRenderTargetView(back.Get(), nullptr, &rtv))) return;
    static Constants k; const float W = (float)gpu.w, H = (float)gpu.h, line = std::max(1.f, width * H / 2160); k.size[0] = W; k.size[1] = H; k.size[2] = 1 / W; k.size[3] = 1 / H; k.scene[0] = RenderW() / W; k.scene[1] = RenderH() / H; k.scene[3] = line; for (int i = 0; i < 3; ++i) k.ink[i] = (colour >> (16 - 8 * i) & 255) / 255.f; k.ink[3] = ceilf(line);
    UINT n = 0; if (self && who[kMost].there) { auto& b = k.box[n++]; memcpy(b.at, who[kMost].box, 16); b.id = kPlayer; b.seen = 1; b.ink = selfColour; b.lit = -1; } for (int i = 0; i < count; ++i) if (who[i].there) { auto& b = k.box[n++]; memcpy(b.at, who[i].box, 16); b.id = i + 1; b.seen = (who[i].seen && !who[i].under) || !gpu.scene; b.ink = colour; b.lit = who[i].lit; } for (int i = kMost + 1; i < kAll; ++i) if (who[i].there) { auto& b = k.box[n++]; memcpy(b.at, who[i].box, 16); b.id = i + 1; b.seen = !gpu.scene; b.ink = who[i].ink; b.lit = who[i].lit; } if (!n) return;
    ContextState11 saved(c); c->UpdateSubresource(gpu.cb.Get(), 0, nullptr, &k, 0, 0); const D3D11_VIEWPORT vp = { 0, 0, W, H, 0, 1 }; const D3D11_RECT sc = { 0, 0, (LONG)W, (LONG)H }; const float factor[4] = {}; ID3D11RenderTargetView* to = rtv.Get(); ID3D11ShaderResourceView* in[3] = { gpu.z.Get(), gpu.s.Get(), gpu.scene }; ID3D11ShaderResourceView* none[3] = {}; ID3D11Buffer* cb = gpu.cb.Get();
    c->OMSetRenderTargets(1, &to, nullptr); c->OMSetBlendState(gpu.blend.Get(), factor, ~0u); c->OMSetDepthStencilState(gpu.depth.Get(), 0); c->RSSetState(gpu.raster.Get()); c->RSSetViewports(1, &vp); c->RSSetScissorRects(1, &sc); c->IASetInputLayout(nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); c->VSSetShader(gpu.vs.Get(), nullptr, 0); c->VSSetConstantBuffers(0, 1, &cb); c->PSSetShader(gpu.ps.Get(), nullptr, 0); c->PSSetConstantBuffers(0, 1, &cb);
    c->GSSetShader(nullptr, nullptr, 0); c->HSSetShader(nullptr, nullptr, 0); c->DSSetShader(nullptr, nullptr, 0); c->PSSetShaderResources(0, 3, in); c->DrawInstanced(4, n, 0, 0); c->PSSetShaderResources(0, 3, none);
    if (seen::name[0] && self && who[kMost].there) seen::Take(gpu.scene, gpu.t.Get(), who[kMost].box, gpu.w, gpu.h);
}
// ---- tests ----
static void ListRaw(char* n, int depth, int& left, float& top)   // every shape of somebody, what becomes of it in the mask, and why not
{
    if (!n || depth > 40 || left <= 0) return;
    if (Slot<void* (*)(void*)>(n, 0x18)(n)) { char** kids = At<char**>(n, 0x128); const int c = At<unsigned short>(n, 0x132); for (int i = 0; kids && i < c; ++i) ListRaw(kids[i], depth + 1, left, top); return; }
    --left; const char* const name = At<const char*>(n, 0x10); char* const shape = At<char*>(n, 0x148); char* const ib = shape ? At<char*>(shape, 0x10) : nullptr; const UINT tris = At<UINT>(n, 0x160); const float* const b = &At<float>(n, 0xb0); const auto t = tally.find(n); const UINT a = t == tally.end() ? 0 : t->second.first, d = t == tally.end() ? 0 : t->second.second;
    const char* const no = !Slot<void* (*)(void*)>(n, 0x40)(n) ? "not a triangle shape: left out" : !ib || !At<void*>(ib, 0) ? "no index buffer: left out" : !tris || tris > 1000000 ? "no triangles: left out" : !a ? (At<UINT>(n, 0x108) & 1 ? "hidden by the game" : "no draw of it was asked about") : !d ? "taken for somebody else's" : "in the mask"; if (d && b[2] + b[3] > top) top = b[2] + b[3];
    Log("outline:     %-34.34s type %2u, %s, %5u triangles, middle at height %.0f, ball %.0f: asked %u, drawn %u: %s", name ? name + 0x18 : "?", At<unsigned char>(n, 0x158), At<void*>(n, 0x140) ? "skinned" : "rigid  ", tris, b[2], b[3], a, d, no);
}
static void List(UINT handle, const char* what)
{
    char* r = handle ? Take(handle) : nullptr; if (!r) return; __try { char* const root = static_cast<char*>(Slot<void* (*)(void*)>(r, 0x460)(r)); if (root) { const float* const b = &At<float>(root, 0xb0); const float feet = At<float>(r, 0xd8); int left = 96; float top = -1e9f; Log("outline: %s %08x: feet at height %.1f; the ball round him: middle %.1f over them, radius %.1f, so its top is %.1f over them", what, At<UINT>(r, 0x14), feet, b[2] - feet, b[3], b[2] + b[3] - feet); ListRaw(root, 0, left, top); } } __except (EXCEPTION_EXECUTE_HANDLER) { Log("outline: could not be listed"); } Give(r);
}
static UINT followed = 0; static float followUp = 60;   // "classic outline follow N [UP]": the arrow stays on the N-th nearest person who can be spoken to (#FORM: on that one), UP units over the feet; 0: no longer
static void Follow() { if (!followed) return; char* r = Take(followed); if (!r) { followed = 0; return; } view::Pose q; float x, y; const float* const p = &At<float>(r, 0xd0); if (classic::ReadPose(q) && view::Seen(q, { p[0], p[1], p[2] + followUp }, x, y)) { hexmove::ax = x; hexmove::ay = y; } Give(r); }
static bool Test(const char* c)
{
    int n = 0; float up = 60; unsigned form = 0; if (sscanf_s(c, "follow #%x %f", &form, &up) >= 1) { followed = 0; followUp = up; for (const auto& t : hexmove::use::things) if (t.form == form) followed = t.handle; Log("console: classic outline follow %08x: %s", form, followed ? "yes" : "cannot be spoken to now"); return true; }
    if (sscanf_s(c, "follow %d %f", &n, &up) >= 1) {
        followed = 0; followUp = up; float me[3]; if (n < 1 || !hexmove::Place(Global(classic::kPlayer), me)) return true; std::vector<const hexmove::use::Thing*> l; for (const auto& t : hexmove::use::things) if (t.person) l.push_back(&t); std::sort(l.begin(), l.end(), [&](const auto* a, const auto* b) { return hexmove::Away(&a->at.x, me) < hexmove::Away(&b->at.x, me); });
        if (n <= (int)l.size()) { followed = l[n - 1]->handle; Log("console: classic outline follow: %s (%08x), %.0f away, %zu people here", l[n - 1]->name, l[n - 1]->form, hexmove::Away(&l[n - 1]->at.x, me), l.size()); } else Log("console: classic outline follow: only %zu people here", l.size()); return true; }
    if (!strncmp(c, "count", 5)) { std::lock_guard<std::mutex> l(lock); tally.clear(); tallying = true; return true; }
    if (!strncmp(c, "who", 3)) { std::lock_guard<std::mutex> l(lock); const auto& p = hexmove::use::pointed; Log("outline: the arrow is at %.4f %.4f of the picture", hexmove::ax.load(), hexmove::ay.load()); if (p.on) Log("outline: under the arrow: %s (%08x), person %d, its box %.0f to %.0f over the feet, %.0f wide", p.t.name, p.t.form, p.t.person, p.t.lo.z, p.t.hi.z, p.t.hi.x - p.t.lo.x); else Log("outline: nobody under the arrow"); if (p.on) List(p.t.handle, "under the arrow"); for (int i = 0; i < count; ++i) if (!p.on || who[i].handle != p.t.handle) List(who[i].handle, "with a line"); List(HandleOf(Global(classic::kPlayer)), "the player"); tallying = false; return true; }
    return false;
}
static bool Console(const char* c)   // "classic outline count", then "classic outline who": whose meshes are in the mask, and why not; "classic outline N [SEEN]": the N nearest hostile people (tests; 0: nobody; -N: the N nearest, whoever they are); "classic outline width W"; "classic outline light R P": tint.inl, Fill
{
    if (!strncmp(c, "seen ", 5)) { if (c[5] == '!') cutaway::closed = !strcmp(c + 6, "off"); else strncpy_s(seen::name, c + 5, _TRUNCATE); return true; }
    if (strncmp(c, "outline ", 8)) return false; c += 8; if (Test(c)) return true; int n = 0; unsigned seen = ~0u; if (sscanf_s(c, "width %f", &width) == 1) return true; if (sscanf_s(c, "light %f %f", &tint::fill[0], &tint::fill[1]) >= 1) return true; if (sscanf_s(c, "%d %x", &n, &seen) < 1) return true; static floattext::Near near_[24]; const int m = floattext::People(near_, 24); void* a[kMost]; int k = 0; void* const p = Global(classic::kPlayer);
    for (int i = 0; i < m && k < std::min(abs(n), (int)kMost); ++i) if (char* r = Take(near_[i].handle)) { __try { if (r != p && !Slot<bool (*)(void*, bool)>(r, 0x600)(r, false) && (n < 0 || reinterpret_cast<bool (*)(void*, void*)>(classic::Exe() + 0xd91080)(r, p))) a[k++] = r; } __except (EXCEPTION_EXECUTE_HANDLER) {} Give(r); }
    aimed::Outline(a, k, seen); Log("console: classic outline: %d people", k); return true;
}
}   // namespace outline
namespace aimed { static void Outline(void* const* actors, int n, unsigned seen)
{
    n = n < 0 ? 0 : min(n, (int)outline::kMost); for (int i = 0; i < n; ++i) { const UINT h = HandleOf(actors[i]); outline::Who& w = outline::who[i]; if (w.handle != h) { w.handle = h; w.root = nullptr; w.there = false; w.mesh.clear(); } w.seen = seen >> i & 1; } outline::count = n;
} }
}   // extern "C++"
