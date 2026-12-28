// pieces_test: what is cut open by placed objects, from the numbers to the pixels, without the game: the layer (native\n11.cpp), classic\objects_gpu.inl and classic\cut.hlsli as they are.
// Meshes of the game's two kinds (indexed; merge-instanced, whose vertex shader fetches its indices itself), every triangle in a cell of its own, objects of random length and shares. Each way of
// drawing (plain calls, packets, packets on worker threads; depth alone, colour) has to give what every triangle drawn by itself with its object's state gives, bit for bit; and what goes, stays or
// fades has to be what the numbers say. pieces_test.exe [warp] [bones] [glow]; N11_DEBUG=1: debug layer. Built by build.ps1; run through a lock on the card if others use it.
#include "../../native/n11.cpp"
#include <d3dcompiler.h>
#include <cmath>
#include <random>
#include <string>
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
static void Log(const char* f, ...) { va_list a; va_start(a, f); printf("  "); vprintf(f, a); printf("\n"); va_end(a); }
static double NowMs() { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return t.QuadPart * 1000.0 / f.QuadPart; }
namespace objcut { static bool whole = false; } namespace cutaway { static bool Indoors() { return false; } static struct { float feet[3] = {}, zero = 0; bool objects = false, ground = false; float groundAt[2] = {}, groundCell = 64, groundHigh = 40; unsigned char under[4096] = {}; bool rises = false; float riseAt[2] = {}, riseTo[2] = {}, riseSteep = 0, riseHigh = 0; int wallN = 0; float wall[8][8]; } wish; }
#include "../cutobj.h"
static bool g_cutTimed = false;
#include "../objects_gpu.inl"
#include "ps_colour.h"
#include "ps_glow.h"
#include "vs_indexed.h"
#include "vs_bones.h"
#include "vs_pulled.h"
#include "../../out/cut_depth_obj_ps.h"
using Microsoft::WRL::ComPtr;
#define HR(x) do { const HRESULT hr_ = (x); if (FAILED(hr_)) { printf("%s: 0x%08lx (line %d)\n", #x, (unsigned long)hr_, __LINE__); exit(2); } } while (0)
enum { W = 1024, H = 768, kCells = 64 * 48 };
static bool g_glow = false;    // pieces_test glow: everything shines, as effects do: only what people hold is tried
static bool g_bones = false;   // pieces_test bones: the indexed meshes have bone numbers
static ComPtr<ID3DBlob> Old(const char* text, const char* entry, const char* target) { ComPtr<ID3DBlob> b, e; const D3D_SHADER_MACRO m[] = { { "OLD", "1" }, { g_bones ? "BONES" : "NOBONES", "1" }, {} }; if (FAILED(D3DCompile(text, strlen(text), "pieces_test.hlsl", m, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e))) { printf("%s\n", e ? (char*)e->GetBufferPointer() : "?"); exit(2); } return b; }
struct Mesh { bool pulled = false; UINT cell = 0, tris = 0, lod = 0; int whole = 0; std::vector<CutObjRun> runs; ComPtr<ID3D11Buffer> ib, vb, cb; ComPtr<ID3D11ShaderResourceView> v, i, look, shapes; UINT ibOffset = 0; float rows[48] = {}; };
static std::vector<Mesh> g_meshes; static bool g_byTriangle = false; static UINT g_state[kCells], g_calls = 0;
static unsigned Value(const F4GeoDraw* p, const void* key, unsigned long long byte, const float*)
{
    ++g_calls; for (size_t m = 0; m < g_meshes.size(); ++m) { const Mesh& q = g_meshes[m]; if (key != (q.pulled ? (void*)q.shapes.Get() : (void*)q.ib.Get())) continue; if (byte != q.ibOffset) { printf("FAIL: byte %llu instead of %u\n", byte, q.ibOffset); exit(1); } if (p && q.pulled != !p->ib) { printf("FAIL: another packet\n"); exit(1); } return q.whole >= 0 ? (unsigned)q.whole : 0x80000000u | (unsigned)m; }
    printf("FAIL: a draw nobody knows\n"); exit(1);
}
static unsigned Runs(unsigned value, const CutObjRun** r) { const Mesh& m = g_meshes[value & 0x7fffffff]; *r = m.runs.data(); return (unsigned)m.runs.size(); }
static const Mesh* g_drawing = nullptr; static int g_way = 0; static bool g_lit = false; static UINT g_hangs = 0; static bool Hangs(const Mesh& q) { return (&q - g_meshes.data()) % 3 == 1; }   // one mesh in three hangs on somebody
static int PersonFor(const F4GeoDraw* p, int depthAlone) { ++g_hangs; if (!g_drawing || (p != nullptr) != (g_way >= 2) || (depthAlone != 0) == g_lit || (g_bones && !g_drawing->pulled)) { printf("FAIL: asked about another draw, or about one with bones\n"); exit(1); } return Hangs(*g_drawing); }
static UINT g_one = 0; static unsigned One(const F4GeoDraw*, const void*, unsigned long long, const float*, const unsigned*, unsigned, unsigned, const N11ObjPart**, unsigned* s) { *s = g_one; return 0; }   // for the picture to compare with

int main(int argc, char** argv)
{
    bool warp = false; for (int i = 1; i < argc; ++i) { warp = warp || !strcmp(argv[i], "warp"); g_bones = g_bones || !strcmp(argv[i], "bones"); g_glow = g_glow || !strcmp(argv[i], "glow"); } static char text[65536]; { FILE* f = nullptr; fopen_s(&f, "pieces_test.hlsl", "rb"); if (!f) { printf("run it where it was built\n"); return 2; } fread(text, 1, sizeof text - 1, f); fclose(f); }
    ComPtr<ID3DBlob> vsI = Old(text, "VSIndexed", "vs_5_0"), vsP = Old(text, "VSPulled", "vs_5_0"), ps = Old(text, "PSColour", "ps_5_0"), light = Old(text, "PSLight", "ps_5_0");
    {   // a package of the three
        typedef n11::ShaderTable T; struct S { ID3DBlob* old; const void* dxil; UINT size; int stage; } in[] = { { vsI.Get(), g_bones ? kVsBones : kVsIndexed, g_bones ? (UINT)sizeof kVsBones : (UINT)sizeof kVsIndexed, 0 }, { vsP.Get(), kVsPulled, sizeof kVsPulled, 0 }, { ps.Get(), g_glow ? kPsGlow : kPsColour, g_glow ? (UINT)sizeof kPsGlow : (UINT)sizeof kPsColour, 1 } };
        std::sort(in, in + 3, [](const S& a, const S& b) { return n11::HashBytes(a.old->GetBufferPointer(), a.old->GetBufferSize()) < n11::HashBytes(b.old->GetBufferPointer(), b.old->GetBufferSize()); });
        std::vector<unsigned char> body(3 * sizeof(T::Entry)); for (int k = 0; k < 3; ++k) { const S& s = in[k]; T::Entry e = {}; const unsigned char* o = (const unsigned char*)s.old->GetBufferPointer(); e.key = n11::HashBytes(o, s.old->GetBufferSize()); e.originalSize = (UINT)s.old->GetBufferSize(); memcpy(e.originalSum, o + 4, 16); e.dxilOffset = (UINT)(sizeof(T::Header) + body.size()); e.dxilSize = s.size; e.stage = (unsigned char)s.stage;
            if (s.stage) { e.flags = T::kFlagExtra; e.extra = 8 | 16; } else if (s.old == vsP.Get()) { e.cbMask = 4; e.srvMask = 1 << 4 | 1 << 6 | 1 << 7 | 1 << 8; } memcpy(body.data() + k * sizeof e, &e, sizeof e); body.insert(body.end(), (const unsigned char*)s.dxil, (const unsigned char*)s.dxil + s.size); body.resize(body.size() + 7 & ~(size_t)7); }
        T::Header h = {}; memcpy(h.magic, "N11SHD\0", 8); h.version = T::kVersion; h.entries = 3; h.shaderModel = 0x65; h.contentHash = n11::HashWords(body.data(), body.size()); FILE* f = nullptr; fopen_s(&f, "pieces_test.bin", "wb"); fwrite(&h, sizeof h, 1, f); fwrite(body.data(), 1, body.size(), f); fclose(f);
    }
    SetEnvironmentVariableA("F4RHI_DXIL_RT", "1"); N11_SetLog([](const char* l) { if (strstr(l, "shader") || strstr(l, "lost") || strstr(l, "D3D12") || strstr(l, "fail")) printf("  %.180s\n", l); }); N11_SetShaderPackage(L"pieces_test.bin");
    char dbg[4] = ""; GetEnvironmentVariableA("N11_DEBUG", dbg, 4); if (dbg[0] == '1') { ComPtr<ID3D12Debug> d; if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&d)))) d->EnableDebugLayer(); else { printf("N11_DEBUG: no debug layer here (d3d12SDKLayers.dll: Windows' Graphics Tools)\n"); return 2; } }
    ComPtr<IDXGIFactory4> fac; HR(CreateDXGIFactory1(IID_PPV_ARGS(&fac))); ComPtr<IDXGIAdapter> ad; if (warp) HR(fac->EnumWarpAdapter(IID_PPV_ARGS(&ad))); else HR(fac->EnumAdapters(0, &ad)); DXGI_ADAPTER_DESC adesc = {}; ad->GetDesc(&adesc); printf("%ls\n", adesc.Description);
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; D3D_FEATURE_LEVEL level; HR(N11_Create(ad.Get(), 0, nullptr, nullptr, dev.GetAddressOf(), &level, ctx.GetAddressOf()));
    if (!N11_Objects()) { printf("FAIL: N11_Objects() is 0\n"); return 1; } N11_SetCutShader(kCutDepthObjPs, sizeof kCutDepthObjPs);
    ID3D12Device* d12 = n11::g_device->core.d12.Get(); ComPtr<ID3D12InfoQueue> iq; d12->QueryInterface(IID_PPV_ARGS(&iq));

    // targets
    D3D11_TEXTURE2D_DESC td = { W, H, 1, 1, DXGI_FORMAT_R32_UINT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0 }; ComPtr<ID3D11Texture2D> colour, depth, colourRead, depthRead; HR(dev->CreateTexture2D(&td, nullptr, &colour)); td.Format = DXGI_FORMAT_R32_TYPELESS; td.BindFlags = D3D11_BIND_DEPTH_STENCIL; HR(dev->CreateTexture2D(&td, nullptr, &depth));
    td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; HR(dev->CreateTexture2D(&td, nullptr, &depthRead)); td.Format = DXGI_FORMAT_R32_UINT; HR(dev->CreateTexture2D(&td, nullptr, &colourRead));
    ComPtr<ID3D11RenderTargetView> rtv; HR(dev->CreateRenderTargetView(colour.Get(), nullptr, &rtv)); D3D11_DEPTH_STENCIL_VIEW_DESC vd = { DXGI_FORMAT_D32_FLOAT, D3D11_DSV_DIMENSION_TEXTURE2D }; ComPtr<ID3D11DepthStencilView> dsv; HR(dev->CreateDepthStencilView(depth.Get(), &vd, &dsv));
    // states and shaders
    ComPtr<ID3D11VertexShader> si, sp; ComPtr<ID3D11PixelShader> pc; ComPtr<ID3D11InputLayout> lay; HR(dev->CreateVertexShader(vsI->GetBufferPointer(), vsI->GetBufferSize(), nullptr, &si)); HR(dev->CreateVertexShader(vsP->GetBufferPointer(), vsP->GetBufferSize(), nullptr, &sp)); HR(dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pc)); ComPtr<ID3D11PixelShader> pl; HR(dev->CreatePixelShader(light->GetBufferPointer(), light->GetBufferSize(), nullptr, &pl)); D3D11_DEPTH_STENCIL_DESC ld = {}; ld.DepthEnable = TRUE; ld.DepthFunc = D3D11_COMPARISON_ALWAYS; ComPtr<ID3D11DepthStencilState> lds; HR(dev->CreateDepthStencilState(&ld, &lds));
    const D3D11_INPUT_ELEMENT_DESC el[] = { { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }, { g_bones ? "BLENDINDICES" : "TEXCOORD", 0, DXGI_FORMAT_R32_UINT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 } }; HR(dev->CreateInputLayout(el, 2, vsI->GetBufferPointer(), vsI->GetBufferSize(), &lay));
    D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; ComPtr<ID3D11RasterizerState> rs; HR(dev->CreateRasterizerState(&rd, &rs)); D3D11_DEPTH_STENCIL_DESC dd = {}; dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL; ComPtr<ID3D11DepthStencilState> ds; HR(dev->CreateDepthStencilState(&dd, &ds));
    auto buffer = [&](const void* data, UINT bytes, UINT bind, UINT misc, UINT stride) { ComPtr<ID3D11Buffer> b; const D3D11_BUFFER_DESC bd = { bytes, D3D11_USAGE_DEFAULT, bind, 0, misc, stride }; const D3D11_SUBRESOURCE_DATA sd = { data, 0, 0 }; HR(dev->CreateBuffer(&bd, &sd, &b)); return b; };
    auto view = [&](const void* data, UINT bytes, UINT stride) { ComPtr<ID3D11Buffer> b = buffer(data, bytes, D3D11_BIND_SHADER_RESOURCE, stride ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, stride); D3D11_SHADER_RESOURCE_VIEW_DESC v = {}; ComPtr<ID3D11ShaderResourceView> s; if (stride) { v.Format = DXGI_FORMAT_UNKNOWN; v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; v.Buffer.NumElements = bytes / stride; } else { v.Format = DXGI_FORMAT_R32_TYPELESS; v.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX; v.BufferEx.NumElements = bytes / 4; v.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW; } HR(dev->CreateShaderResourceView(b.Get(), &v, &s)); return s; };
    ComPtr<ID3D11Buffer> geom; { const D3D11_BUFFER_DESC bd = { 192, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 }; HR(dev->CreateBuffer(&bd, nullptr, &geom)); }

    // meshes: whole ones of one object (or of none) between merged ones, over all the picture
    std::mt19937 rng(7); auto rnd = [&](UINT a, UINT b) { return a + rng() % (b - a + 1); }; UINT cell = 0, object = 1, owner[kCells] = {};
    for (int m = 0; cell < kCells; ++m) {
        g_meshes.emplace_back(); Mesh& q = g_meshes.back(); q.pulled = m & 1; q.cell = cell; const bool single = m % 5 == 3 || m % 5 == 4; const UINT block = 10; q.tris = single ? rnd(1, 9) * 5 : rnd(8, 60) * block; q.tris = (std::min)(q.tris, (UINT)kCells - cell); if (q.pulled) q.tris -= q.tris % block; if (!q.tris) { q.pulled = false; q.tris = kCells - cell; } q.lod = q.tris > 40 ? (q.pulled ? q.tris / 3 / block * block : q.tris / 3) : 0; q.whole = single ? m % 7 == 0 ? 0 : (int)object++ : -1;
        if (single) for (UINT i = 0; i < q.tris; ++i) owner[cell + i] = q.whole;
        else for (UINT i = 0; i < q.tris;) { UINT n = (std::min)(rnd(1, 40), q.tris - i); const UINT kind = rng() % 12, o = kind == 0 ? 0 : kind == 1 && i ? ~0u : object++; for (UINT k = 0; k < n; ++k) owner[cell + i + k] = o == ~0u ? owner[cell + i - 1] : o; i += n; q.runs.push_back({ i, o }); }
        if (q.pulled) {
            struct Vert { UINT n, z, corner, pad; }; std::vector<Vert> v; std::vector<unsigned short> ix, look; std::vector<UINT> shapes; for (UINT i = 0; i < block; ++i) for (UINT c = 0; c < 3; ++c) v.push_back({ i, 0, c, 0 }); for (UINT i = 0; i < q.tris; ++i) for (UINT c = 0; c < 3; ++c) ix.push_back((unsigned short)(i % block * 3 + c));
            const UINT blocks = q.tris / block; for (UINT b = 0; b < blocks; ++b) { look.push_back((unsigned short)(blocks - 1 - b)); } shapes.resize(blocks * 20); for (UINT b = 0; b < blocks; ++b) shapes[(blocks - 1 - b) * 20 + 3] = b * block; if (ix.size() & 1) ix.push_back(0); if (look.size() & 1) look.push_back(0);
            q.v = view(v.data(), (UINT)v.size() * 16, 0); q.i = view(ix.data(), (UINT)ix.size() * 2, 0); q.look = view(look.data(), (UINT)look.size() * 2, 0); q.shapes = view(shapes.data(), (UINT)shapes.size() * 4, 80); UINT* r = (UINT*)q.rows; r[0] = cell; r[32] = 16; r[33] = block; q.rows[44] = q.rows[45] = 1;
        } else {
            struct Vert { float x, y, c; UINT id; }; std::vector<Vert> v; std::vector<unsigned short> ix(8 + m % 3 * 4, 0); q.ibOffset = (UINT)ix.size() * 2; for (UINT i = 0; i < q.tris; ++i) for (UINT c = 0; c < 3; ++c) { v.push_back({ (float)((cell + i) % 64), (float)((cell + i) / 64), (float)c, cell + i + 1 }); ix.push_back((unsigned short)(i * 3 + c)); }
            q.vb = buffer(v.data(), (UINT)v.size() * 16, D3D11_BIND_VERTEX_BUFFER, 0, 0); q.ib = buffer(ix.data(), (UINT)ix.size() * 2, D3D11_BIND_INDEX_BUFFER, 0, 0);
        }
        cell += q.tris;
    }
    // what is cut: the map says everything goes, so that only what is known can stay
    struct Cut { float toLocal[16]; UINT flags; float level, soft, floor; float toEye[4]; float hole[8][4]; float over[8]; float map[4]; UINT heights[8192], floors[2048]; float fill[4]; float ground[4]; unsigned char under[4096]; float lean[4]; }; enum { kStride = (sizeof(Cut) + 255) & ~255 }; static Cut c; c.lean[0] = -0.5f; c.lean[2] = 256; c.lean[3] = 120; for (int i = 0; i < 2; ++i) c.toLocal[i * 5] = 1; c.toLocal[9] = 1; c.toLocal[15] = 1; c.flags = 1 | 2 | 64 | 256; c.level = 1e9f; c.floor = -1e9f; c.toEye[2] = 1; c.over[1] = 1; c.over[2] = 1; c.over[3] = 1; c.map[0] = 16; c.fill[3] = 1; for (UINT& h : c.heights) h = 0x001e001e; c.ground[0] = 1 / 16.0f; for (int i = 0; i < 4096; ++i) c.under[i] = i % 64 < 32 ? 255 : 0;   // the west half is dark
    ComPtr<ID3D12Resource> cb; UINT* cbAt = nullptr; { const D3D12_HEAP_PROPERTIES hp = { D3D12_HEAP_TYPE_UPLOAD }; D3D12_RESOURCE_DESC r = { D3D12_RESOURCE_DIMENSION_BUFFER, 0, 2 * kStride, 1, 1, 1, DXGI_FORMAT_UNKNOWN, { 1, 0 }, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE }; HR(d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &r, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&cb))); void* p; cb->Map(0, nullptr, &p); memcpy(p, &c, sizeof c); cbAt = (UINT*)((char*)p + offsetof(Cut, flags)); }
    N11_SetObjects(objcut::Of); objcut::Use(Value, Runs); objcut::Set(true); cutaway::wish.zero = 100;

    auto draw = [&](int way, bool lit) {   // way: 0 every triangle by itself, 1 calls, 2 packets, 3 packets on worker threads. lit: colour and depth; else depth alone
        const UINT zero[4] = {}; float black[4] = {}; ID3D11RenderTargetView* t = rtv.Get(); ctx->OMSetRenderTargets(lit ? 1 : 0, lit ? &t : nullptr, dsv.Get()); ctx->ClearRenderTargetView(rtv.Get(), black); ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0); (void)zero; const D3D11_VIEWPORT vp = { 0, 0, W, H, 0, 1 }; ctx->RSSetViewports(1, &vp); ctx->RSSetState(rs.Get()); ctx->OMSetDepthStencilState(ds.Get(), 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->PSSetShader(lit ? pc.Get() : nullptr, nullptr, 0); ID3D11Buffer* g = geom.Get(); ctx->VSSetConstantBuffers(2, 1, &g);
        N11_GeoWorkers(way == 3 ? 3 : 0, 0, 5, 0);
        for (int kind = 0; kind < 2; ++kind) {   // the game draws those of one vertex shader together
            ctx->VSSetShader(kind ? sp.Get() : si.Get(), nullptr, 0); ctx->IASetInputLayout(kind ? nullptr : lay.Get()); if (kind) ctx->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
            if (way >= 2) { F4GeoRun run = { 1, kind ? 0u : 1u, ctx.Get(), nullptr }; if (!N11_GeoBegin(&run)) { printf("FAIL: N11_GeoBegin\n"); exit(1); } }
            for (Mesh& q : g_meshes) if (q.pulled == (kind != 0)) {
                g_drawing = &q; g_way = way; g_lit = lit;
                const UINT counts[3] = { q.lod * 3, 0, (q.tris - q.lod) * 3 }, starts[3] = { 0, 0, q.lod * 3 }; ID3D11ShaderResourceView* sv[4] = { q.v.Get(), q.i.Get(), q.look.Get(), q.shapes.Get() }; const UINT slots[4] = { 4, 6, 7, 8 }; const UINT stride = 16, no = 0; auto constants = [&](UINT first) { D3D11_MAPPED_SUBRESOURCE map; HR(ctx->Map(geom.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map)); float r[48]; memcpy(r, q.rows, sizeof r); ((UINT*)r)[34] = first; memcpy(map.pData, r, sizeof r); ctx->Unmap(geom.Get(), 0); };
                if (way >= 2) for (int part = 0; part < (kind ? 3 : 1); ++part) {   // the game gives each level of a merge-instanced mesh its own constants
                    if (kind && !counts[part]) continue; F4GeoDraw p; memset(&p, 0, offsetof(F4GeoDraw, res)); float r[48]; memcpy(r, q.rows, sizeof r); ((UINT*)r)[34] = starts[part]; p.vsGeom = r; p.vsGeomBytes = sizeof r; p.set = F4GEO_SET_IB | F4GEO_SET_LAYOUT;
                    if (kind) { p.resCount = 4; for (int i = 0; i < 4; ++i) p.res[i] = { sv[i], 0, slots[i] }; p.drawCount = 1; p.indexCount = &counts[part]; } else { p.inputLayout = lay.Get(); p.vb0 = q.vb.Get(); p.vbStride0 = 16; p.ib = q.ib.Get(); p.ibFormat = DXGI_FORMAT_R16_UINT; p.ibOffset = q.ibOffset; p.drawCount = 3; p.indexCount = counts; p.startIndex = starts; }
                    N11_GeoDraw(&p);
                } else {
                    if (kind) for (int i = 0; i < 4; ++i) ctx->VSSetShaderResources(slots[i], 1, &sv[i]); else { ID3D11Buffer* v = q.vb.Get(); ctx->IASetVertexBuffers(0, 1, &v, &stride, &no); ctx->IASetIndexBuffer(q.ib.Get(), DXGI_FORMAT_R16_UINT, q.ibOffset); constants(0); }
                    if (way) { for (int part = 0; part < 3; ++part) if (counts[part]) { if (kind) { constants(starts[part]); ctx->Draw(counts[part], 0); } else ctx->DrawIndexed(counts[part], starts[part], 0); } }
                    else for (UINT i = 0; i < q.tris; ++i) { g_one = g_state[q.cell + i]; if (kind) { constants(i * 3); ctx->Draw(3, 0); } else ctx->DrawIndexed(3, i * 3, 0); }
                }
            }
            if (way >= 2) N11_GeoEnd();
        }
        N11_GeoWorkers(0, -1, -1, -1); std::vector<UINT> out((size_t)W * H * 2); ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource(colourRead.Get(), colour.Get()); ctx->CopyResource(depthRead.Get(), depth.Get());
        for (int k = 0; k < 2; ++k) { D3D11_MAPPED_SUBRESOURCE map; HR(ctx->Map(k ? depthRead.Get() : colourRead.Get(), 0, D3D11_MAP_READ, 0, &map)); for (UINT y = 0; y < H; ++y) memcpy(&out[(size_t)W * (H * k + y)], (char*)map.pData + y * map.RowPitch, W * 4); ctx->Unmap(k ? depthRead.Get() : colourRead.Get(), 0); } return out;
    };
    int bad = 0; static unsigned char share[kCells + 1], backs[kCells + 1], known[kCells + 1]; static float stump[kCells + 1]; std::vector<UINT> plain; const UINT one = 0x3f800000;
    static const char* const cases[] = { "nothing is cut", "all known ones stay", "a third goes, a third fades", "all go", "stumps", "stays again", "some are not judged yet", "all are again", "the ground is dark in the west", "low walls, dark to the ground, some higher in the west" }; static const char* const ways[] = { "each triangle alone", "calls", "packets", "packets on threads" };
    for (int cs = 0; cs < (g_glow ? 1 : 10); ++cs) {
        *cbAt = c.flags | (cs == 8 ? 512 : 0); N11_SetCut(cs ? cb->GetGPUVirtualAddress() : 0, cs ? depth.Get() : nullptr); for (UINT i = 1; i < object; ++i) { const UINT r = rng(); known[i] = (r >> 27) % 3 != 0; share[i] = cs == 2 || cs == 4 || cs == 6 || cs == 9 ? r % 3 == 0 ? 255 : r % 3 == 1 ? (unsigned char)(20 + (r >> 8) % 200) : 0 : cs == 3 ? 255 : 0; stump[i] = (r >> 20) % 4 ? (float)((r >> 8) % H) + 100 : -1e30f; backs[i] = cs == 5 ? (r >> 6) & 1 : cs == 9 ? (r >> 6) & 3 : 0; }   // (+ 100: heights of the world; the maps' height 0 is at 100)
        objcut::States(share, cs == 4 || cs == 9 ? stump : nullptr, cs == 5 || cs == 9 ? backs : nullptr, object, cs == 6 ? known : nullptr); UINT bony[kCells] = {}; if (g_bones) for (const Mesh& q : g_meshes) if (!q.pulled) for (UINT i = 0; i < q.tris; ++i) bony[q.cell + i] = 1; auto isKnown = [&](UINT o) { return o && (cs != 6 || known[o]); }; objcut::Frame(cs != 0);
        for (const Mesh& q : g_meshes) { bool going = false; for (UINT i = 0; i < q.tris; ++i) going = going || (isKnown(owner[q.cell + i]) && share[owner[q.cell + i]]); for (UINT i = 0; i < q.tris; ++i) { const UINT o = owner[q.cell + i]; UINT s = 0; if (isKnown(o)) { s = 256 | share[o]; if (backs[o] & 1) s |= 512; if ((cs == 4 || cs == 9) && stump[o] > -1e29f) s |= 1024 | ((backs[o] & 2) ? 2048 : 0) | (UINT)(floorf(stump[o] - 100) + 32768) << 16; if (q.whole < 0 && going && !share[o]) s |= 512; } g_state[q.cell + i] = s; } }
        N11_SetObjects(One); if (cs) N11_ObjectsOn(1); const std::vector<UINT> want = draw(0, true), wantDepth = draw(0, false); N11_SetObjects(objcut::Of); if (!cs) plain = want;
        UINT stays = 0, gone = 0, some = 0, wrong = 0; for (UINT n = 0; n < kCells; ++n) { UINT has = 0, all = 0; for (UINT y = 0; y < 16; ++y) for (UINT x = 0; x < 16; ++x) { const size_t i = (size_t)(n / 64 * 16 + y) * W + n % 64 * 16 + x; const bool was = plain[i] != 0, is = want[i] != 0; all += was; has += is; if ((want[i + W * H] != one) != is || (wantDepth[i + W * H] != one) != is || (is && (want[i] & 0xffffff) != n + 1)) ++wrong; if (is) { const UINT dark = want[i] >> 25, px = n % 64 * 16 + x; const bool border = px < 8 || n / 64 * 16 + y < 8;   // (the map ends there: it fades out)
                if (cs != 8 ? dark != 0 : border ? false : px < 504 ? dark != 63 : px >= 520 ? dark != 0 : dark == 63 && px > 506) ++wrong; } }
            const UINT o = owner[n], sh = !cs ? 0 : isKnown(o) && !(bony[n] && !share[o]) ? share[o] : 255; const bool low = (cs == 4 || cs == 9) && o && stump[o] > -1e29f;
            if (low && cs == 9 && share[o] == 255) for (UINT y = 0; y < 16; ++y) for (UINT x = 0; x < 16; ++x) { const UINT px = n % 64 * 16 + x, py = n / 64 * 16 + y; const size_t i = (size_t)py * W + px; const float up = (backs[o] & 2) ? (std::min)(120.f, (std::max)(0.f, 256 - 0.5f * (px + 0.5f))) : 0, top = floorf(stump[o] - 100) + up, z = py + 0.5f; const bool is = want[i] != 0; if (is != (plain[i] && z <= top) || (is && ((want[i] >> 24) & 1) != (UINT)(z > top - 24 || (backs[o] & 1)))) ++wrong; } if (all < 90) ++wrong; if (!low && (sh == 0 ? has != all : sh == 255 ? has != 0 : sh > 40 && sh < 180 && (has == 0 || has == all))) ++wrong; if (has == all) ++stays; else if (!has) ++gone; else ++some; }
        printf("%s: %u triangles stay, %u go, %u in part; depth and colour %s\n", cases[cs], stays, gone, some, wrong ? "DIFFER OR ARE WRONG" : "agree, as the numbers say"); bad += wrong != 0;
        for (int way = 1; way < 4; ++way) for (int lit = 0; lit < 2; ++lit) { UINT64 was[7], now[7]; N11_GeoWorkerStats(was); const auto before = objcut::stat; const std::vector<UINT> got = draw(way, lit != 0); N11_GeoWorkerStats(now); const std::vector<UINT>& ref = lit ? want : wantDepth; size_t off = 0; for (size_t i = lit ? 0 : W * H; i < ref.size(); ++i) off += ref[i] != got[i];
            printf("  %s, %s: %s (%llu pieces, %llu triangles not drawn, %llu packets on threads)\n", ways[way], lit ? "colour" : "depth alone", off ? "DIFFERS" : "the same", objcut::stat.pieces - before.pieces, objcut::stat.left - before.left, now[0] - was[0]); if (off) printf("    %zu pixels\n", off); bad += off != 0; if (way == 3 && now[0] == was[0]) { printf("    NOTHING went to the threads\n"); ++bad; } }
    }
    // What hangs on people has the constants of people (N11_SetPersons), which are the others with flag 8: they stand up to 200 over the floor, which is 100 high here, whatever is said of the object; everything else is cut as before.
    N11_SetCutSkinned(kStride); N11_SetPersons(PersonFor); static const char* const whom[] = { "people's things, all else goes", "people's things, all known ones stay", "the same, asked for nobody" };
    for (int cs = 0; cs < 3; ++cs) {
        Cut two = c; for (UINT& f : two.floors) f = 0x80648064; memcpy((char*)cbAt - offsetof(Cut, flags), &two, sizeof two); two.flags |= 8; memcpy((char*)cbAt - offsetof(Cut, flags) + kStride, &two, sizeof two); N11_SetCut(cb->GetGPUVirtualAddress(), depth.Get()); N11_PersonsOn(cs < 2);
        memset(share, cs ? 0 : 255, sizeof share); objcut::States(share, nullptr, nullptr, object); objcut::Frame(true); std::vector<UINT> first; UINT whole = 0, half = 0, none = 0;
        for (int way = 1; way < 4; ++way) for (int lit = 1; lit >= 0; --lit) {
            g_hangs = 0; const std::vector<UINT> got = draw(way, lit != 0); size_t off = 0; if (first.empty()) first = got; UINT n = 0; for (const Mesh& q : g_meshes) for (UINT t = 0; t < q.tris; ++t, ++n) {
                const bool bony = g_bones && !q.pulled, his = bony ? cs > 0 || !owner[n] /* (without a number the map answers for it) */ : cs < 2 && Hangs(q), stays = !his && !bony && cs > 0 && owner[n]; UINT has = 0, all = 0;
                for (UINT y = 0; y < 16; ++y) for (UINT x = 0; x < 16; ++x) { const size_t i = (size_t)(n / 64 * 16 + y) * W + n % 64 * 16 + x; const bool was = plain[i] != 0, is = got[i + W * H] != one, should = was && (his ? n / 64 * 16 + y < 200 + 100 : stays); all += was; has += is; off += is != should || (lit && ((got[i] != 0) != is || (is && (got[i] & 0xffffff) != n + 1) || got[i] != first[i])); }
                if (way == 1 && lit) ++(has == all ? whole : has ? half : none);
            }
            if (way == 1 && lit) printf("%s: %u triangles whole, %u in part, %u gone\n", whom[cs], whole, half, none);
            const bool asked = (g_hangs != 0) == (cs < 2); printf("  %s, %s: %s (asked about %u draws)\n", ways[way], lit ? "colour" : "depth alone", off ? "WRONG" : "as it should be", g_hangs); if (off) printf("    %zu pixels\n", off); bad += off != 0 || !asked;
        }
    }
    N11_PersonsOn(0); N11_SetCutSkinned(0);
    {   // the lights: with the world's depth bound, a shader nothing is cut in, everybody's share 255
        N11_SetCut(cb->GetGPUVirtualAddress(), depth.Get()); memset(share, 255, sizeof share); objcut::States(share, nullptr, nullptr, object); objcut::Frame(true); float black[4] = {}; ID3D11RenderTargetView* t = rtv.Get(); ctx->OMSetRenderTargets(1, &t, dsv.Get()); ctx->ClearRenderTargetView(t, black); const D3D11_VIEWPORT vp = { 0, 0, W, H, 0, 1 }; ctx->RSSetViewports(1, &vp); ctx->RSSetState(rs.Get()); ctx->OMSetDepthStencilState(lds.Get(), 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->PSSetShader(pl.Get(), nullptr, 0); ctx->VSSetShader(si.Get(), nullptr, 0); ctx->IASetInputLayout(lay.Get()); ID3D11Buffer* g = geom.Get(); ctx->VSSetConstantBuffers(2, 1, &g); const UINT stride = 16, no = 0; UINT tris = 0;
        for (Mesh& q : g_meshes) if (!q.pulled) { ID3D11Buffer* v = q.vb.Get(); ctx->IASetVertexBuffers(0, 1, &v, &stride, &no); ctx->IASetIndexBuffer(q.ib.Get(), DXGI_FORMAT_R16_UINT, q.ibOffset); ctx->DrawIndexed(q.tris * 3, 0, 0); tris += q.tris; }
        ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource(colourRead.Get(), colour.Get()); D3D11_MAPPED_SUBRESOURCE map; HR(ctx->Map(colourRead.Get(), 0, D3D11_MAP_READ, 0, &map)); UINT has = 0; for (UINT n = 0; n < kCells; ++n) has += ((UINT*)((char*)map.pData + (n / 64 * 16 + 4) * map.RowPitch))[n % 64 * 16 + 4] != 0; ctx->Unmap(colourRead.Get(), 0); printf("lights: %u of %u triangles drawn: %s\n", has, tris, has == tris ? "none is taken for an object" : "SOME ARE GONE"); bad += has != tris;
    }
    if (iq) { const UINT64 n = iq->GetNumStoredMessages(); printf("debug layer: %llu messages\n", n); for (UINT64 i = 0; i < n && i < 10; ++i) { SIZE_T s = 0; iq->GetMessage(i, nullptr, &s); std::vector<char> b(s); D3D12_MESSAGE* m = (D3D12_MESSAGE*)b.data(); iq->GetMessage(i, m, &s); printf("  %s\n", m->pDescription); if (m->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++bad; } }
    printf("%zu meshes, %u objects: %s\n", g_meshes.size(), object - 1, bad ? "FAILED" : "all ok"); fflush(stdout); _exit(bad ? 1 : 0);
}
