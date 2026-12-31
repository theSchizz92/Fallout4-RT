// Standalone test of the ray tracing passes in rhi\rt\ (checks R6, R8, R10): no game, no window.
// Builds a small scene on the NVIDIA adapter (a box open to the sky with a red and a green wall, a slanted bar, a card
// with holes cut by its texture, a pane of tinted glass, a glowing box), draws the G-buffer the game would hand over
// (rt_test.hlsl), runs the passes of rt_passes.h, writes pictures to .local\rt_test\ and checks numbers:
//   the penumbra widens with the distance to the occluder; the denoised shadows and indirect light come out at a
//   many-ray reference; the card's shadow has its holes, the glass's shadow its colour; indirect light takes the
//   walls' colours and never exceeds what went in; history follows a moving camera; a moved occluder leaves no ghost.
// A second scene is an interior (a closed room with a doorway onto sunlit ground, a glowing box, a lamp, a brighter lamp
// behind a thin wall): nothing leaks through the wall, mean colours from the colour table give the light the textures
// give, 4 / 64 / 512 lamps cost one shadow ray a hit, energy stays bounded with last frame's lit picture as the light at
// hits, a still view is steady, a lamp switched off is gone. Also: a moving object keeps its history, the back of a thin
// sheet keeps its sun.
// Then times each pass. Everything at 3840 x 2160 unless -size says otherwise. Exit code 0 when every check passes.
// Build: rhi\rt\test\build.ps1. Run: rhi\out\rt\rt_test.exe [output folder] [-size W H] [-render RW RH] [-inside TW TH] [-jitter] [-time] [-scale] [-nrd] [-combined] [-transmit [-nrd]]
//   -transmit: rt_test_transmit.inl (light through thin things, docs\port\rt_transmission.md)
//   -size: the targets (default 3840 x 2160, the project's baseline); -render: the top-left rectangle of them that is drawn
//   (the game under an upscaler: -size 3840 2160 -render 2560 1440; the same thing spelt -size 2560 1440 -inside 3840 2160);
//   -jitter: the projection shifts within the pixel each frame, eight steps, as the game's does (in the -nrd comparison;
//   -scale and -combined jitter by themselves); -time: the timing part only; -scale: rt_test_scale.inl;
//   -combined: rt_test_combined.inl (the table of docs\port\integration_w3.md)
// Built with -Nrd, rt_test.exe -nrd runs instead the checks of the NRD wrapper (rt_nrd.h) and the comparison of the
// passes' own denoiser with NRD's (docs\port\rt_nrd.md): the same scene, references, camera moves and timings.
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <vector>
#include <string>
#include <map>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstring>
static const wchar_t* TestAdapter() { static wchar_t w[64]; const char* e = getenv("RT_ADAPTER"); if (!e || !*e) return L"NVIDIA"; size_t i = 0; for (; e[i] && i < 63; ++i) w[i] = (unsigned char)e[i]; w[i] = 0; return w; }   // RT_ADAPTER=Radeon: another card by part of its name
#include "../rt_passes.h"
#include "../rt_nrd.h"
#include "../rt_thin.h"
#include "state_watch.h"
#include "rt_test_gbuffer_cs.h"
#include "rt_test_composite_cs.h"
#include "rt_test_godrays_cs.h"
#include "rt_test_godrays_apply_cs.h"

using Microsoft::WRL::ComPtr;
static UINT W = 3840, H = 2160;   // the size of the targets (the project's baseline)
static UINT RW = 0, RH = 0;           // the rectangle rendered into, the top-left of the targets (the game's render scale); main sets it to W, H unless -render gives another
static UINT gExtraFlags = 0;          // rtp::FLAG_* added to every frame's (rt_test_scale.inl: the variants compared)
static float gBump = 0;               // > 0: the stand-in G-buffer's normals are bump-mapped by this much (rt_test.hlsl)
static double gCpuMs = 0; static long gCpuFrames = 0;   // time the CPU spent recording Begin .. End
static bool gCropRead = false;        // ReadBack returns only the rendered corner of a texture (the -nrd comparison); else all of it
static bool gAutoJitter = false, jitterWanted = false;   // Frame shifts the projection of the cameras it is given by the game's eight-step sequence (-jitter, in the -nrd comparison)
static float gContactLen = 0, gContactReach = 1000;   // rt_test_contact.inl: rtp::Constants::contactLen / contactReach
static bool gOptNrd = false;          // what Opt::nrd starts as (rt_test_combined.inl)
static void HaltonJitter(int k, float* j);
static const float kPi = 3.14159265f;

// ---- small maths -----------------------------------------------------------------------------------------------------
struct V3 { float x, y, z; };
static V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
static float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static V3 Norm(V3 a) { float l = std::sqrt(Dot(a, a)); return a * (1 / l); }
static void Mul4(const double* a, const double* b, double* o) { for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) { double s = 0; for (int k = 0; k < 4; ++k) s += a[r * 4 + k] * b[k * 4 + c]; o[r * 4 + c] = s; } }
static bool Invert4(const double* m, double* out)
{
    double a[4][8];
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int i = 0; i < 4; ++i) {
        int p = i; for (int r = i + 1; r < 4; ++r) if (std::fabs(a[r][i]) > std::fabs(a[p][i])) p = r;
        if (std::fabs(a[p][i]) < 1e-12) return false;
        for (int c = 0; c < 8; ++c) std::swap(a[i][c], a[p][c]);
        double d = a[i][i]; for (int c = 0; c < 8; ++c) a[i][c] /= d;
        for (int r = 0; r < 4; ++r) if (r != i) { double f = a[r][i]; for (int c = 0; c < 8; ++c) a[r][c] -= f * a[i][c]; }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r][c + 4];
    return true;
}
static unsigned short ToHalf(float f)
{
    UINT x; memcpy(&x, &f, 4); UINT sign = (x >> 16) & 0x8000; int e = (int)((x >> 23) & 0xff) - 127 + 15; UINT m = x & 0x7fffff;
    if (e <= 0) { if (e < -10) return (unsigned short)sign; m = (m | 0x800000) >> (1 - e); return (unsigned short)(sign | ((m + 0x1000) >> 13)); }
    if (e >= 31) return (unsigned short)(sign | 0x7c00);
    return (unsigned short)(sign | (e << 10) | ((m + 0x1000) >> 13));
}
static float FromHalf(unsigned short h)
{
    UINT s = (h & 0x8000u) << 16, e = (h >> 10) & 31, m = h & 1023, x;
    if (e == 0) { if (!m) x = s; else { e = 1; while (!(m & 1024)) { m <<= 1; --e; } m &= 1023; x = s | ((e + 112) << 23) | (m << 13); } }
    else if (e == 31) x = s | 0x7f800000 | (m << 13);
    else x = s | ((e + 112) << 23) | (m << 13);
    float f; memcpy(&f, &x, 4); return f;
}
static UINT OctEncode(V3 n)
{
    float l = std::fabs(n.x) + std::fabs(n.y) + std::fabs(n.z); float x = n.x / l, y = n.y / l;
    if (n.z < 0) { float ox = (1 - std::fabs(y)) * (x >= 0 ? 1.f : -1.f), oy = (1 - std::fabs(x)) * (y >= 0 ? 1.f : -1.f); x = ox; y = oy; }
    UINT a = (UINT)std::lround((x * 0.5f + 0.5f) * 65535), b = (UINT)std::lround((y * 0.5f + 0.5f) * 65535);
    return a | (b << 16);
}

// ---- pictures --------------------------------------------------------------------------------------------------------
struct Img { int w = 0, h = 0; std::vector<float> p; float* at(int x, int y) { return &p[((size_t)y * w + x) * 4]; } const float* at(int x, int y) const { return &p[((size_t)y * w + x) * 4]; } };
static UINT Crc(const unsigned char* d, size_t n, UINT c = 0)
{
    static UINT t[256]; if (!t[1]) for (UINT i = 0; i < 256; ++i) { UINT k = i; for (int j = 0; j < 8; ++j) k = (k & 1) ? 0xedb88320u ^ (k >> 1) : k >> 1; t[i] = k; }
    c = ~c; for (size_t i = 0; i < n; ++i) c = t[(c ^ d[i]) & 255] ^ (c >> 8); return ~c;
}
// A PNG without compression (stored blocks), sRGB-ish: v^(1/2.2). `shrink` averages shrink x shrink pixels into one.
static void SavePng(const std::string& path, const Img& im, int shrink, float gain = 1)
{
    int w = im.w / shrink, h = im.h / shrink; std::vector<unsigned char> raw((size_t)h * (w * 3 + 1));
    for (int y = 0; y < h; ++y) { unsigned char* row = &raw[(size_t)y * (w * 3 + 1)]; *row++ = 0;
        for (int x = 0; x < w; ++x) { float c[3] = {};
            for (int j = 0; j < shrink; ++j) for (int i = 0; i < shrink; ++i) { const float* s = im.at(x * shrink + i, y * shrink + j); for (int k = 0; k < 3; ++k) c[k] += s[k]; }
            for (int k = 0; k < 3; ++k) { float v = c[k] / (shrink * shrink) * gain; v = v <= 0 ? 0 : std::pow(v > 1 ? 1 : v, 1 / 2.2f); *row++ = (unsigned char)(v * 255 + 0.5f); } } }
    std::vector<unsigned char> z; z.push_back(0x78); z.push_back(0x01);
    UINT a = 1, b = 0; for (unsigned char v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
    for (size_t at = 0; at < raw.size();) { size_t n = std::min<size_t>(65535, raw.size() - at); z.push_back(at + n == raw.size()); z.push_back(n & 255); z.push_back((unsigned char)(n >> 8)); z.push_back(~n & 255); z.push_back((unsigned char)((~n >> 8) & 255)); z.insert(z.end(), raw.begin() + at, raw.begin() + at + n); at += n; }
    UINT adler = (b << 16) | a; for (int i = 3; i >= 0; --i) z.push_back((unsigned char)(adler >> (i * 8)));
    FILE* f = fopen(path.c_str(), "wb"); if (!f) { printf("cannot write %s\n", path.c_str()); return; }
    auto chunk = [&](const char* type, const unsigned char* d, size_t n) { unsigned char len[4] = { (unsigned char)(n >> 24), (unsigned char)(n >> 16), (unsigned char)(n >> 8), (unsigned char)n }; fwrite(len, 1, 4, f);
        std::vector<unsigned char> t(type, type + 4); t.insert(t.end(), d, d + n); fwrite(t.data(), 1, t.size(), f); UINT c = Crc(t.data(), t.size()); unsigned char cb[4] = { (unsigned char)(c >> 24), (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c }; fwrite(cb, 1, 4, f); };
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 }; fwrite(sig, 1, 8, f);
    unsigned char hd[13] = { (unsigned char)(w >> 24), (unsigned char)(w >> 16), (unsigned char)(w >> 8), (unsigned char)w, (unsigned char)(h >> 24), (unsigned char)(h >> 16), (unsigned char)(h >> 8), (unsigned char)h, 8, 2, 0, 0, 0 };
    chunk("IHDR", hd, 13); chunk("IDAT", z.data(), z.size()); chunk("IEND", nullptr, 0); fclose(f);
}

// ---- Direct3D 12 -----------------------------------------------------------------------------------------------------
static ComPtr<ID3D12Device5> dev; static ComPtr<ID3D12CommandQueue> queue; static ComPtr<ID3D12CommandAllocator> alloc; static ComPtr<ID3D12GraphicsCommandList4> list;
static ComPtr<ID3D12Fence> fence; static UINT64 fenceValue = 0; static HANDLE fenceEvent;
static void Check(HRESULT hr, const char* what) { if (FAILED(hr)) { printf("FAILED: %s (0x%08lx)\n", what, hr); if (dev) printf("  device removed reason 0x%08lx\n", dev->GetDeviceRemovedReason()); exit(2); } }
static void Run()
{
    Check(list->Close(), "list Close"); ID3D12CommandList* l[] = { list.Get() }; queue->ExecuteCommandLists(1, l);
    queue->Signal(fence.Get(), ++fenceValue); fence->SetEventOnCompletion(fenceValue, fenceEvent); WaitForSingleObject(fenceEvent, INFINITE);
    Check(dev->GetDeviceRemovedReason(), "device lost"); alloc->Reset(); list->Reset(alloc.Get(), nullptr);
}
static ComPtr<ID3D12Resource> Buffer(UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = heap; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = flags; ComPtr<ID3D12Resource> r;
    Check(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r)), "buffer"); return r;
}
static ComPtr<ID3D12Resource> Upload(const void* data, size_t size, void** keepMapped = nullptr)
{
    ComPtr<ID3D12Resource> r = Buffer(size ? size : 16, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ); void* p = nullptr;
    Check(r->Map(0, nullptr, &p), "map"); if (size) memcpy(p, data, size); if (keepMapped) *keepMapped = p; else r->Unmap(0, nullptr); return r;
}
static ComPtr<ID3D12Resource> Texture(UINT w, UINT h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = f;
    d.SampleDesc.Count = 1; d.Flags = flags; ComPtr<ID3D12Resource> r;
    Check(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r)), "texture"); return r;
}
static void Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
{
    D3D12_RESOURCE_BARRIER x = {}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.pResource = r; x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    x.Transition.StateBefore = a; x.Transition.StateAfter = b; list->ResourceBarrier(1, &x);
}
const D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
// A texture (in the kRead state) back to the CPU as RGBA floats. Runs the command list.
static Img ReadBack(ID3D12Resource* tex)
{
    D3D12_RESOURCE_DESC d = tex->GetDesc(); D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT64 total = 0; dev->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    ComPtr<ID3D12Resource> rb = Buffer(total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    Transition(tex, kRead, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION src = {}, dst = {}; src.pResource = tex; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.pResource = rb.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = fp;
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); Transition(tex, D3D12_RESOURCE_STATE_COPY_SOURCE, kRead); Run();
    // only the drawn corner of a texture is kept (a texture 1 / n the size of the targets holds 1 / n of the drawn part)
    Img im; im.w = (int)d.Width; im.h = (int)d.Height; if (gCropRead && (RW < W || RH < H)) for (UINT n = 1; n <= 4; n *= 2) if (d.Width == (W + n - 1) / n && d.Height == (H + n - 1) / n) { im.w = (int)((RW + n - 1) / n); im.h = (int)((RH + n - 1) / n); break; } /* a texture of any other size is not the targets': NRD's guides are as large as the rendered rectangle */ im.p.assign((size_t)im.w * im.h * 4, 0.0f);
    unsigned char* p = nullptr; Check(rb->Map(0, nullptr, reinterpret_cast<void**>(&p)), "map readback");
    for (int y = 0; y < im.h; ++y) { const unsigned char* row = p + fp.Offset + (size_t)y * fp.Footprint.RowPitch;
        for (int x = 0; x < im.w; ++x) { float* o = im.at(x, y);
            if (d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) { const unsigned short* s = (const unsigned short*)row + x * 4; for (int k = 0; k < 4; ++k) o[k] = FromHalf(s[k]); }
            else if (d.Format == DXGI_FORMAT_R16G16_UNORM) { const unsigned short* s = (const unsigned short*)row + x * 2; o[0] = s[0] / 65535.0f; o[1] = s[1] / 65535.0f; }
            else if (d.Format == DXGI_FORMAT_R32_FLOAT) o[0] = ((const float*)row)[x];
            else if (d.Format == DXGI_FORMAT_R16_FLOAT) o[0] = FromHalf(((const unsigned short*)row)[x]);
            else if (d.Format == DXGI_FORMAT_R16G16_FLOAT) { const unsigned short* s = (const unsigned short*)row + x * 2; o[0] = FromHalf(s[0]); o[1] = FromHalf(s[1]); }
            else if (d.Format == DXGI_FORMAT_R10G10B10A2_UNORM) { UINT v = ((const UINT*)row)[x]; o[0] = (v & 1023) / 1023.0f; o[1] = ((v >> 10) & 1023) / 1023.0f; o[2] = ((v >> 20) & 1023) / 1023.0f; o[3] = (v >> 30) / 3.0f; } } }
    rb->Unmap(0, nullptr); return im;
}

// ---- the scene -------------------------------------------------------------------------------------------------------
struct Object { std::vector<V3> v; std::vector<float> uv; std::vector<unsigned short> idx; rtp::Instance inst; UINT mask; bool movable = false; int scene = 0; bool on = true; long thinTris = 0; ComPtr<ID3D12Resource> vb, ib, blas; };   // scene: 0 the open box, 1 the interior; on: in the top-level structure
static std::vector<Object> objects; static std::vector<UINT> triAttr;
static ComPtr<ID3D12Resource> instanceDescs, tlas, tlasScratch, instBuffer, attrBuffer, lightBuffer; static D3D12_RAYTRACING_INSTANCE_DESC* descAt; static rtp::Instance* instAt;
static std::vector<ComPtr<ID3D12Resource>> keep;

static void Quad(Object& o, V3 a, V3 b, V3 c, V3 d)   // a b c d around the face; texture coordinates 0,0 1,0 1,1 0,1
{
    unsigned short base = (unsigned short)o.v.size(); o.v.insert(o.v.end(), { a, b, c, d });
    const float uv[8] = { 0, 0, 0.999f, 0, 0.999f, 0.999f, 0, 0.999f }; o.uv.insert(o.uv.end(), uv, uv + 8);
    const unsigned short i[6] = { 0, 1, 2, 0, 2, 3 }; for (unsigned short k : i) o.idx.push_back(base + k);
}
static void Box(Object& o, V3 c, V3 ax, V3 ay, V3 az)   // centre and three half-extent vectors
{
    const size_t first = o.idx.size();
    for (int s = -1; s <= 1; s += 2) {
        Quad(o, c + ax * (float)s - ay - az, c + ax * (float)s + ay - az, c + ax * (float)s + ay + az, c + ax * (float)s - ay + az);
        Quad(o, c + ay * (float)s - az - ax, c + ay * (float)s + az - ax, c + ay * (float)s + az + ax, c + ay * (float)s - az + ax);
        Quad(o, c + az * (float)s - ax - ay, c + az * (float)s + ax - ay, c + az * (float)s + ax + ay, c + az * (float)s - ax + ay);
    }
    for (size_t t = first; t + 2 < o.idx.size(); t += 3) {   // every face wound so that its normal points out of the box
        V3 a = o.v[o.idx[t]], n = Cross(o.v[o.idx[t + 1]] - a, o.v[o.idx[t + 2]] - a); if (Dot(n, a - c) < 0) std::swap(o.idx[t + 1], o.idx[t + 2]); }
}
static Object& Add(float r, float g, float b, UINT mask = rtp::MASK_OPAQUE)
{
    objects.emplace_back(); Object& o = objects.back(); o.inst = {}; o.inst.tex = ~0u; o.inst.attrBase = ~0u; o.inst.uvRect[2] = o.inst.uvRect[3] = 1;
    o.inst.albedo[0] = r; o.inst.albedo[1] = g; o.inst.albedo[2] = b; o.mask = mask; return o;
}
// scene facts the checks use
static const V3 kToSun = Norm({ 0.45f, -0.35f, 0.82f });
static const float kSunRadius = 1.0f * kPi / 180;   // angular radius: about four times the real sun's, so the penumbra is easy to measure
static const V3 kBar0 = { -150, -120, 15 }, kBar1 = { 150, -120, 255 }; static const float kBarHalf = 12;
struct Pane { V3 o, u; float lu, lz; };   // an upright rectangle: a corner on the floor, the unit direction of its base, the base's length, its height
static const Pane kCard = { { 20, -290, 0 }, { 0.70710678f, 0.70710678f, 0 }, 100, 90 };
static const Pane kGlass = { { -270, -60, 0 }, { 1, 0, 0 }, 100, 150 }; static const float kGlassTint[3] = { 0.25f, 0.75f, 0.9f };
static float cardHoles = 0;   // share of the card's texture that is hole

// ---- the interior scene (scene 1), 4000 units along x from the first: a closed room 600 x 600 x 300 with walls 20
// thick, one doorway in its back wall onto sunlit ground, a glowing box, a lamp, and at x = 196..204 a thin wall
// (8 units) that closes off a closet in which a much brighter lamp hangs.
static const float kIx = 4000;
static size_t iFloor, iLeft, iPlug, iGlow, iThin;
static const float kDoorHalf = 60, kDoorTop = 220;
static rtp::Light PointLight(V3 p, float radius, float r, float g, float b) { rtp::Light l = {}; l.pos[0] = p.x; l.pos[1] = p.y; l.pos[2] = p.z; l.radius = radius; l.color[0] = r; l.color[1] = g; l.color[2] = b; l.atten[1] = 1; l.atten[2] = 1; l.axis[0] = 1; return l; }
static const V3 kLamp = { kIx - 100, -50, 250 }, kClosetLamp = { kIx + 250, 0, 150 };
static void BuildInterior()
{
    auto box = [](float r, float g, float b, float x0, float x1, float y0, float y1, float z0, float z1) -> Object& {
        Object& o = Add(r, g, b); o.scene = 1; Box(o, { kIx + (x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2 }, { (x1 - x0) / 2, 0, 0 }, { 0, (y1 - y0) / 2, 0 }, { 0, 0, (z1 - z0) / 2 }); return o; };
    iFloor = objects.size(); { Object& o = box(1, 1, 1, -320, 320, -320, 320, -20, 0); o.inst.tex = 1; o.inst.flags = rtp::INST_UV; }   // floor, checkered
    box(0.7f, 0.7f, 0.7f, -320, 320, -320, 320, 300, 320);                                                                   // ceiling
    iLeft = objects.size(); { Object& o = box(1, 1, 1, -320, -300, -320, 320, 0, 300); o.inst.tex = 3; o.inst.flags = rtp::INST_UV; }   // left wall, red and white stripes
    box(0.10f, 0.16f, 0.55f, 300, 320, -320, 320, 0, 300);                                                                   // right wall, blue (in the closet)
    box(0.7f, 0.7f, 0.7f, -320, 320, -320, -300, 0, 300);                                                                    // front wall
    box(0.7f, 0.7f, 0.7f, -320, -kDoorHalf, 300, 320, 0, 300); box(0.7f, 0.7f, 0.7f, kDoorHalf, 320, 300, 320, 0, 300);      // back wall, either side of the doorway
    box(0.7f, 0.7f, 0.7f, -kDoorHalf, kDoorHalf, 300, 320, kDoorTop, 300);                                                   // and over it
    iPlug = objects.size(); { Object& o = box(0.7f, 0.7f, 0.7f, -kDoorHalf, kDoorHalf, 300, 320, 0, kDoorTop); o.on = false; }   // the door, shut only for the closed-room checks
    box(0.6f, 0.6f, 0.6f, -1500, 1500, 320, 2500, -20, 0);                                                                   // the ground outside
    iThin = objects.size(); box(0.75f, 0.75f, 0.75f, 196, 204, -300, 300, 0, 300);                                           // the thin wall
    iGlow = objects.size(); { Object& o = box(0.1f, 0.1f, 0.1f, -265, -215, 195, 245, 0, 50); o.inst.emissive[0] = 1; o.inst.emissive[1] = 8; o.inst.emissive[2] = 2; o.inst.glow = 1 + 2; }   // a glowing box, green; its glow map's mean is table texel 2, 0 (one half)
}
// The floor and the striped wall either with their textures (true) or with one colour each from the colour table
static void InteriorTextures(bool full)
{
    rtp::Instance f = objects[iFloor].inst, l = objects[iLeft].inst;
    if (!full) { f.tex = l.tex = 2; f.uvRect[0] = 0.5f / 256; l.uvRect[0] = 1.5f / 256; f.uvRect[1] = l.uvRect[1] = 0.5f / 256; f.uvRect[2] = f.uvRect[3] = l.uvRect[2] = l.uvRect[3] = 0; }
    memcpy(&instAt[iFloor], &f, sizeof f); memcpy(&instAt[iLeft], &l, sizeof l);
}
static std::vector<UINT> gridData; static rtp::Constants gridConstants; static UINT lightsSet = 0; static rtp::Light* lightAt; static UINT* gridAt; static ComPtr<ID3D12Resource> gridBuffer;
static void SetLights(const std::vector<rtp::Light>& l, V3 centre)
{
    lightsSet = (UINT)l.size(); if (lightsSet) memcpy(lightAt, l.data(), l.size() * sizeof(rtp::Light));
    rtp::BuildLightGrid(l.data(), lightsSet, &centre.x, 8000, gridConstants, gridData);
    if (gridData.size() > (1u << 20)) { printf("FAILED: light grid of %zu entries\n", gridData.size()); exit(2); }
    if (!gridData.empty()) memcpy(gridAt, gridData.data(), gridData.size() * 4);
}
// n lamps spread through the room, of a reach and strength that keep the room's light of the same order whatever n
static std::vector<rtp::Light> ManyLights(UINT n)
{
    std::vector<rtp::Light> l; unsigned seed = 777; auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; };
    const float radius = n <= 4 ? 520.0f : n <= 64 ? 230.0f : 115.0f, power = n <= 4 ? 2.5f : n <= 64 ? 1.6f : 1.6f;
    for (UINT i = 0; i < n; ++i) { V3 p = { kIx - 280 + rnd() * 460, -280 + rnd() * 560, 40 + rnd() * 240 }; float h = rnd();
        l.push_back(PointLight(p, radius, power * (0.6f + 0.8f * h), power, power * (1.4f - 0.8f * h)));
        if (i % 5 == 4) { rtp::Light& s = l.back(); s.flags = rtp::LIGHT_SPOT; s.axis[0] = 0; s.axis[2] = -1; s.cosOuter = 0.6f; s.exponent = 1.5f; for (float& c : s.color) c *= 2; } }   // every fifth a spot pointing down
    return l;
}
#ifndef RT_TEST_NO_MAIN
static void RestirSceneObjects();   // restir_test.inl: a third, heavy scene (scene 2)
static void BounceSceneObjects();   // bounce_test.inl: two rooms and a doorway (scene 4)
static void BounceAttach(rtp::Frame& f);                  // bounce_test.inl: the radiance cache, when a check has switched it on
static void BounceUpdate(const rtp::Frame& f, bool begun);   // (begun: Passes::Begin has been given this frame)
#endif
static void BuildContactScene();   // scene 9: contact shadows (rt_test_contact.inl)
static void BuildThin();   // scenes 5 and 6: thin sheets and a canopy (rt_test_transmit.inl)
static void BuildScene()
{
    { Object& o = Add(1, 1, 1); Quad(o, { -300, -300, 0 }, { 300, -300, 0 }, { 300, 300, 0 }, { -300, 300, 0 }); o.inst.tex = 1; o.inst.flags = rtp::INST_UV; }   // floor, checkered
    { Object& o = Add(0.7f, 0.7f, 0.7f); Quad(o, { -300, 300, 0 }, { 300, 300, 0 }, { 300, 300, 400 }, { -300, 300, 400 }); }                                   // back wall
    { Object& o = Add(0.63f, 0.065f, 0.05f); Quad(o, { -300, -300, 0 }, { -300, 300, 0 }, { -300, 300, 400 }, { -300, -300, 400 }); }                            // left wall, red
    { Object& o = Add(0.14f, 0.45f, 0.091f); Quad(o, { 300, -300, 0 }, { 300, 300, 0 }, { 300, 300, 400 }, { 300, -300, 400 }); }                                // right wall, green
    { Object& o = Add(0.7f, 0.7f, 0.7f); Quad(o, { -300, 50, 400 }, { 300, 50, 400 }, { 300, 300, 400 }, { -300, 300, 400 }); }                                  // a roof over the back
    { Object& o = Add(0.5f, 0.5f, 0.5f); o.movable = true; V3 axis = Norm(kBar1 - kBar0), side = { 0, 1, 0 }, up = Cross(axis, side);
      Box(o, (kBar0 + kBar1) * 0.5f, (kBar1 - kBar0) * 0.5f, side * kBarHalf, up * kBarHalf); }                                                                   // the slanted bar
    { Object& o = Add(1, 1, 1, rtp::MASK_CUTOUT); Quad(o, kCard.o, kCard.o + kCard.u * kCard.lu, kCard.o + kCard.u * kCard.lu + V3{ 0, 0, kCard.lz }, kCard.o + V3{ 0, 0, kCard.lz });
      o.inst.tex = 0; o.inst.flags = rtp::INST_CUTOUT | rtp::INST_UV; o.inst.alphaRef = 0.5f; }                                                                  // the card with holes
    { Object& o = Add(kGlassTint[0], kGlassTint[1], kGlassTint[2], rtp::MASK_GLASS); Quad(o, kGlass.o, kGlass.o + kGlass.u * kGlass.lu, kGlass.o + kGlass.u * kGlass.lu + V3{ 0, 0, kGlass.lz }, kGlass.o + V3{ 0, 0, kGlass.lz });
      o.inst.flags = rtp::INST_GLASS; o.inst.alphaRef = 1; }                                                                                                     // the glass pane
    { Object& o = Add(0.1f, 0.1f, 0.1f); Box(o, { 220, 240, 40 }, { 20, 0, 0 }, { 0, 20, 0 }, { 0, 0, 40 }); o.inst.emissive[0] = 6; o.inst.emissive[1] = 3; o.inst.emissive[2] = 0.6f; }   // a glowing box

    BuildInterior();
#ifndef RT_TEST_NO_MAIN   // (the programs that include this file for its helpers do without the ReSTIR tests and their scene)
    RestirSceneObjects(); BounceSceneObjects();
#endif
    if (!getenv("RT_NOTHIN")) BuildThin();
#ifndef RT_TEST_NO_MAIN
    if (!getenv("RT_NOTHIN")) BuildContactScene();   // (after everything else: the other scenes' objects keep their numbers)
#endif   // (RT_NOTHIN=1: the scene as it was before rt_test_transmit.inl, object for object, to compare pictures with an older build; -transmit needs it unset)
    for (Object& o : objects) {
        o.inst.attrBase = (UINT)triAttr.size(); bool uv = (o.inst.flags & rtp::INST_UV) != 0;
        for (size_t t = 0; t + 2 < o.idx.size(); t += 3) {
            if (uv) for (int k = 0; k < 3; ++k) { const float* c = &o.uv[o.idx[t + k] * 2]; triAttr.push_back(ToHalf(c[0]) | ((UINT)ToHalf(c[1]) << 16)); }
            triAttr.push_back(OctEncode(Norm(Cross(o.v[o.idx[t + 1]] - o.v[o.idx[t]], o.v[o.idx[t + 2]] - o.v[o.idx[t]]))));
        }
        if (o.inst.flags & rtp::INST_THIN_TRI) {   // as f4rhi's MarkThin: bit 0 of each triangle's normal word says whether it is a sheet (rt_thin.h)
            std::vector<unsigned char> thin; rtp::ThinTriangles((unsigned)(o.idx.size() / 3), [&](unsigned i, float* p) { memcpy(p, &o.v[o.idx[i]], 12); }, 0.25f, thin);
            for (size_t t = 0; t < thin.size(); ++t) { UINT& w = triAttr[o.inst.attrBase + t * 4 + 3]; w = (w & ~1u) | thin[t]; o.thinTris += thin[t]; } }
        o.vb = Upload(o.v.data(), o.v.size() * sizeof(V3)); o.ib = Upload(o.idx.data(), o.idx.size() * 2);
        D3D12_RAYTRACING_GEOMETRY_DESC geo = {}; geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE | D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION;   // cut-outs and glass are made non-opaque per instance, as f4rhi does
        geo.Triangles.VertexBuffer.StartAddress = o.vb->GetGPUVirtualAddress(); geo.Triangles.VertexBuffer.StrideInBytes = 12; geo.Triangles.VertexCount = (UINT)o.v.size(); geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        geo.Triangles.IndexBuffer = o.ib->GetGPUVirtualAddress(); geo.Triangles.IndexCount = (UINT)o.idx.size(); geo.Triangles.IndexFormat = DXGI_FORMAT_R16_UINT;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = {}; in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL; in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        in.NumDescs = 1; in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; in.pGeometryDescs = &geo;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {}; dev->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
        o.blas = Buffer(info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        ComPtr<ID3D12Resource> scratch = Buffer(info.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); keep.push_back(scratch);
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC b = {}; b.Inputs = in; b.DestAccelerationStructureData = o.blas->GetGPUVirtualAddress(); b.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
        list->BuildRaytracingAccelerationStructure(&b, 0, nullptr);
    }
    Run();
    std::vector<rtp::Instance> inst; for (Object& o : objects) inst.push_back(o.inst);
    instBuffer = Upload(inst.data(), inst.size() * sizeof(rtp::Instance), reinterpret_cast<void**>(&instAt));
    attrBuffer = Upload(triAttr.data(), triAttr.size() * 4);
    lightBuffer = Buffer(1024 * sizeof(rtp::Light), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ); Check(lightBuffer->Map(0, nullptr, reinterpret_cast<void**>(&lightAt)), "map lights");
    gridBuffer = Buffer((1u << 20) * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ); Check(gridBuffer->Map(0, nullptr, reinterpret_cast<void**>(&gridAt)), "map grid");
    SetLights({ PointLight({ -150, 200, 300 }, 450, 4.0f, 3.2f, 2.0f) }, { 0, 0, 0 });
    instanceDescs = Buffer(objects.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    Check(instanceDescs->Map(0, nullptr, reinterpret_cast<void**>(&descAt)), "map instances");
}
// Records the top-level structure's build, with the bar moved by `barShift`.
static void BuildTlas(V3 barShift, int scene)
{
    for (size_t i = 0; i < objects.size(); ++i) {
        D3D12_RAYTRACING_INSTANCE_DESC d = {}; d.Transform[0][0] = d.Transform[1][1] = d.Transform[2][2] = 1;
        if (objects[i].movable) { d.Transform[0][3] = barShift.x; d.Transform[1][3] = barShift.y; d.Transform[2][3] = barShift.z; }
        d.InstanceMask = objects[i].scene == scene && objects[i].on ? objects[i].mask : 0; d.InstanceID = (UINT)i; d.AccelerationStructure = objects[i].blas->GetGPUVirtualAddress();
        if (objects[i].mask != rtp::MASK_OPAQUE) d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE;
        memcpy(&descAt[i], &d, sizeof d);
    }
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = {}; in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL; in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
    in.NumDescs = (UINT)objects.size(); in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; in.InstanceDescs = instanceDescs->GetGPUVirtualAddress();
    if (!tlas) { D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {}; dev->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
        tlas = Buffer(info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        tlasScratch = Buffer(info.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); }
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC b = {}; b.Inputs = in; b.DestAccelerationStructureData = tlas->GetGPUVirtualAddress(); b.ScratchAccelerationStructureData = tlasScratch->GetGPUVirtualAddress();
    list->BuildRaytracingAccelerationStructure(&b, 0, nullptr);
    D3D12_RESOURCE_BARRIER u = {}; u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; u.UAV.pResource = tlas.Get(); list->ResourceBarrier(1, &u);
}
static ComPtr<ID3D12Resource> MakeTexture(const std::vector<unsigned char>& rgba, UINT size)
{
    ComPtr<ID3D12Resource> t = Texture(size, size, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_RESOURCE_DESC d = t->GetDesc(); D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT64 total = 0; dev->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    std::vector<unsigned char> padded((size_t)total); for (UINT y = 0; y < size; ++y) memcpy(&padded[(size_t)y * fp.Footprint.RowPitch], &rgba[(size_t)y * size * 4], size * 4);
    ComPtr<ID3D12Resource> up = Upload(padded.data(), padded.size()); keep.push_back(up);
    D3D12_TEXTURE_COPY_LOCATION src = {}, dst = {}; dst.pResource = t.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.pResource = up.Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = fp;
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); Transition(t.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead); return t;
}

// ---- the camera and a frame ------------------------------------------------------------------------------------------
static const float kNear = 5, kFar = 5000, kDepthMin = 0.01f;
static bool gCentreTrace = false;   // (rt_test_scale.inl) the passes get the matrix without the jitter although the G-buffer was drawn with it: the convention that was measured against
struct Camera { V3 eye, target; double worldToClip[16], clipToWorld[16], clipToWorldCentre[16]; float viewToWorld[16]; double fov = 40;   // worldToClip: without the jitter (as the game's motion vectors and its "unjittered" matrices); clipToWorld: with it (what the depth buffer was drawn with)
    float jit[2] = { 0, 0 };   // the projection's shift in pixels of the rendered rectangle, x right, y down: a point at unjittered pixel position p is drawn at p + jit
    void Update() {
        V3 f = Norm(target - eye), r = Norm(Cross(f, { 0, 0, 1 })), u = Cross(r, f);
        double view[16] = { r.x, r.y, r.z, -Dot(r, eye), u.x, u.y, u.z, -Dot(u, eye), f.x, f.y, f.z, -Dot(f, eye), 0, 0, 0, 1 };
        double t = std::tan(fov * kPi / 180 / 2), a = (double)RW / RH;
        double proj[16] = { 1 / (a * t), 0, 0, 0, 0, 1 / t, 0, 0, 0, 0, kFar / (kFar - kNear), -kFar * kNear / (kFar - kNear), 0, 0, 1, 0 };
        Mul4(proj, view, worldToClip);
        double jittered[16]; memcpy(jittered, worldToClip, sizeof jittered);
        for (int k = 0; k < 4; ++k) { jittered[k] += 2.0 * jit[0] / RW * worldToClip[12 + k]; jittered[4 + k] -= 2.0 * jit[1] / RH * worldToClip[12 + k]; }
        Invert4(jittered, clipToWorld); Invert4(worldToClip, clipToWorldCentre);
        const float m[16] = { r.x, u.x, f.x, 0, r.y, u.y, f.y, 0, r.z, u.z, f.z, 0, 0, 0, 0, 1 }; memcpy(viewToWorld, m, sizeof m);
    }
    V3 Unproject(float px, float py, float depth) const {   // pixel centre and the game's depth value
        double d = (depth - kDepthMin) / (1 - kDepthMin), v[4] = { px / RW * 2 - 1, 1 - py / RH * 2, d, 1 }, o[4];
        for (int i = 0; i < 4; ++i) o[i] = clipToWorld[i * 4] * v[0] + clipToWorld[i * 4 + 1] * v[1] + clipToWorld[i * 4 + 2] * v[2] + clipToWorld[i * 4 + 3];
        return { (float)(o[0] / o[3]), (float)(o[1] / o[3]), (float)(o[2] / o[3]) };
    } };

static rtp::Passes passes; static ComPtr<ID3D12Resource> gDepth, gNormal, gMotion, gFinal, gLit, gGod, gGodOut; static ComPtr<ID3D12PipelineState> psoGbuffer, psoComposite, psoGodrays, psoGodraysApply;
static ComPtr<ID3D12QueryHeap> queryHeap; static ComPtr<ID3D12Resource> queryBuffer; static UINT queryCount = 0; static std::vector<std::string> queryNames; static bool timing = false;
static std::map<std::string, double> passMs, passLow; static std::map<std::string, std::vector<double>> passSamples; static std::vector<std::string> passOrder; static int timedFrames = 0;
static UINT frameIndex = 0;

struct Opt { UINT shadowSpp = 1, giSpp = 1, flags = rtp::FLAG_SUN, lights = 0, mode = 0; bool denoise = true, gi = true, furnace = false; V3 barShift = { 0, 0, 0 }, barWas = { 0, 0, 0 }; int scene = 0; float floorShare = 0;   // lights: how many of the lights last given to SetLights; barWas: the bar's shift last frame
    V3 toSun = kToSun; UINT godSteps = 0; bool godReference = false; float godReach = 12000; bool nrd = gOptNrd; bool godPacked = false, godHalf = false; UINT godStride = 2; float thinLayers = 3, thinTint = 1, bounceGrey = 0; };   // godPacked: the trace packed as F4RHI_GODRAYS_PACK does; godHalf: and dispatched over the packed rectangle only (for timing; without it the rest is written 0)   // thinLayers, thinTint: with rtp::FLAG_TRANSMIT (rt_test_transmit.inl)   // nrd: NRD denoises (when the passes have one: -nrd)   // godSteps: the sun-shaft passes run too (into gGod, gGodOut)
static void Frame(const Camera& camGiven, const Camera& prevGiven, const Opt& o)
{
    Camera cam = camGiven, prev = prevGiven;
    if (gAutoJitter) { HaltonJitter((int)frameIndex, cam.jit); HaltonJitter((int)frameIndex - 1, prev.jit); cam.Update(); prev.Update(); }   // as the game's temporal anti-aliasing: the G-buffer is drawn through a shifted projection
    BuildTlas(o.barShift, o.scene);
    rtp::Frame f; f.depth = gDepth.Get(); f.normal = gNormal.Get(); f.motion = gMotion.Get();
    f.tlas = tlas->GetGPUVirtualAddress(); f.instances = instBuffer->GetGPUVirtualAddress(); f.triAttr = attrBuffer->GetGPUVirtualAddress(); f.lights = lightBuffer->GetGPUVirtualAddress(); f.lightGrid = gridBuffer->GetGPUVirtualAddress(); f.lit = gLit.Get();
    rtp::Constants& c = f.c;
    for (int i = 0; i < 16; ++i) { c.clipToWorld[i] = (float)cam.clipToWorld[i]; c.worldToPrevClip[i] = (float)prev.worldToClip[i]; c.viewToWorld[i] = cam.viewToWorld[i]; }
    memcpy(c.cameraPos, &cam.eye, 12); memcpy(c.prevCameraPos, &prev.eye, 12); c.depthMin = kDepthMin; c.frame = frameIndex++;
    memcpy(c.toSun, &o.toSun, 12); c.sunTanRadius = std::tan(kSunRadius);
    c.sunColor[0] = 3.0f; c.sunColor[1] = 2.8f; c.sunColor[2] = 2.5f; c.flags = o.flags;
    const float ambT[4] = { 0.25f, 0.32f, 0.45f, 1 }, ambZ[4] = { 0.10f, 0.12f, 0.15f, 0 }; memcpy(c.ambT, ambT, 16); memcpy(c.ambZ, ambZ, 16);
    if (o.furnace) { c.ambT[0] = c.ambT[1] = c.ambT[2] = 1; c.ambZ[0] = c.ambZ[1] = c.ambZ[2] = 0; c.flags &= ~rtp::FLAG_SUN; }
    c.size[0] = (float)RW; c.size[1] = (float)RH; c.invSize[0] = 1.0f / RW; c.invSize[1] = 1.0f / RH;
    c.jitter[0] = cam.jit[0]; c.jitter[1] = cam.jit[1]; c.prevJitter[0] = prev.jit[0]; c.prevJitter[1] = prev.jit[1]; c.flags |= gExtraFlags; c.pad1 = gBump; c.thinLayers = o.thinLayers; c.thinTint = o.thinTint; c.pad2 = o.bounceGrey;
    c.shadowSpp = o.shadowSpp; c.giSpp = o.giSpp; c.lightCount = (std::min)(o.lights, lightsSet); c.rayBias = 1.0f;
    c.giRayLength = 1e5f; c.giClamp = 50; c.offscreenBounce = o.floorShare; c.shadowRayLength = 1e5f;
    memcpy(c.gridMin, gridConstants.gridMin, sizeof c.gridMin); c.gridInvCell = gridConstants.gridInvCell; memcpy(c.gridDim, gridConstants.gridDim, sizeof c.gridDim);
    if (c.lightCount != lightsSet) c.gridDim[0] = c.gridDim[1] = c.gridDim[2] = 0;   // (the grid lists all of them)
    c.tableTex = 2; c.litScale = 3; c.biasGrow = 0.002f; c.biasMax = 4; c.contactLen = gContactLen; c.contactReach = gContactReach;
    { static float even = -1; if (even < 0) { const char* e = getenv("RT_LIGHTEVEN"); even = e ? (float)atof(e) : 0.25f; if (const char* k = getenv("RT_GICLAMP")) passes.settings.giClamp = (float)atof(k); if (const char* k = getenv("RT_GISPOTS")) passes.settings.giSpots = (float)atof(k); } c.lightEven = even; }   // (environment: for trying values)
    c.ambX[3] = o.barShift.x - o.barWas.x; c.ambY[3] = o.barShift.y - o.barWas.y; c.ambZ[3] = o.barShift.z - o.barWas.z;   // (rt_test.hlsl: the bar's motion vectors)
    passes.settings.denoise = o.denoise; passes.settings.nrdShadow = passes.settings.nrdGi = o.nrd;
#ifndef RT_TEST_NO_MAIN
    BounceAttach(f);
#endif

    passes.Bind(list.Get(), f);
    ID3D12Resource* g[3] = { gDepth.Get(), gNormal.Get(), gMotion.Get() }; ID3D12Resource* none[6] = {};
    for (ID3D12Resource* r : g) Transition(r, kRead, kWrite);
    UINT nf[2]; memcpy(&nf[0], &kNear, 4); memcpy(&nf[1], &kFar, 4);
    passes.Custom(list.Get(), psoGbuffer.Get(), "(test) g-buffer", RW, RH, none, g, nf[0], nf[1], false);
    for (ID3D12Resource* r : g) Transition(r, kWrite, kRead);
    if (gCentreTrace) { for (int i = 0; i < 16; ++i) c.clipToWorld[i] = (float)cam.clipToWorldCentre[i]; passes.Bind(list.Get(), f); }
    if (timing && queryCount == 0) { list->EndQuery(queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, queryCount++); queryNames.clear(); }
    LARGE_INTEGER q0, q1, qf; QueryPerformanceCounter(&q0);
    passes.Begin(list.Get(), f);
#ifndef RT_TEST_NO_MAIN
    BounceUpdate(f, true);
#endif
    passes.Shadow(list.Get());
    if (o.gi) passes.Gi(list.Get());
    QueryPerformanceCounter(&q1); QueryPerformanceFrequency(&qf); gCpuMs += (q1.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart; ++gCpuFrames;
    if (o.godSteps) { ID3D12Resource* none6[6] = {}; ID3D12Resource* a[3] = { gGod.Get() }; ID3D12Resource* in[6] = { nullptr, nullptr, gGod.Get() }; ID3D12Resource* b[3] = { gGodOut.Get() }; UINT reach; memcpy(&reach, &o.godReach, 4);
        Transition(gGod.Get(), kRead, kWrite); passes.Custom(list.Get(), psoGodrays.Get(), "(test) sun shafts", o.godPacked && o.godHalf ? (RW + o.godStride - 1) / o.godStride : RW, o.godPacked && o.godHalf ? (RH + o.godStride - 1) / o.godStride : RH, none6, a, o.godSteps | (o.godReference ? 0x10000u : 0u) | (o.godPacked ? 0x20000u : 0u) | (o.godPacked && o.godStride == 4 ? 0x40000u : 0u), reach, true); Transition(gGod.Get(), kWrite, kRead);
        Transition(gGodOut.Get(), kRead, kWrite); passes.Custom(list.Get(), psoGodraysApply.Get(), "(test) sun shafts applied", RW, RH, in, b, (o.godReference ? 1u : 0u) | (o.godPacked ? 2u : 0u) | (o.godPacked && o.godStride == 4 ? 4u : 0u), reach, true); Transition(gGodOut.Get(), kWrite, kRead); }
    bool wasTiming = timing; timing = false;
    if (o.gi) { ID3D12Resource* in[6] = { nullptr, nullptr, passes.ShadowResult(), passes.GiResult() }; ID3D12Resource* out[3] = { gFinal.Get(), gLit.Get() };
        Transition(gFinal.Get(), kRead, kWrite); Transition(gLit.Get(), kRead, kWrite); passes.Custom(list.Get(), psoComposite.Get(), "(test) composite", RW, RH, in, out, o.mode, 0, true); Transition(gFinal.Get(), kWrite, kRead); Transition(gLit.Get(), kWrite, kRead); }
    passes.End(list.Get());
    if (wasTiming) list->ResolveQueryData(queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, queryCount, queryBuffer.Get(), 0);
    Run();
    if (wasTiming) {
        UINT64 freq = 0; queue->GetTimestampFrequency(&freq); UINT64* t = nullptr; Check(queryBuffer->Map(0, nullptr, reinterpret_cast<void**>(&t)), "map queries");
        for (UINT i = 1; i < queryCount; ++i) { const std::string& n = queryNames[i - 1]; if (!passSamples.count(n)) passOrder.push_back(n); passSamples[n].push_back((double)(t[i] - t[i - 1]) * 1000.0 / (double)freq); }
        queryBuffer->Unmap(0, nullptr); ++timedFrames; queryCount = 0; timing = true;
    }
}

// ---- checks ----------------------------------------------------------------------------------------------------------
static int failures = 0;
static void Expect(bool ok, const char* fmt, ...)
{
    char text[512]; va_list a; va_start(a, fmt); vsnprintf(text, sizeof text, fmt, a); va_end(a);
    printf("%s  %s\n", ok ? "pass" : "FAIL", text); if (!ok) ++failures;
}
static float Lum(const float* p) { return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]; }
static void Accumulate(Img& sum, const Img& a) { if (sum.p.empty()) { sum = a; return; } for (size_t i = 0; i < a.p.size(); ++i) sum.p[i] += a.p[i]; }
static void Scale(Img& a, float s) { for (float& v : a.p) v *= s; }
struct Err { double mae, maePen; long nPen; };
// mean absolute difference of the shadow value (mean of rgb) over drawn pixels, and over those where the reference is in a penumbra
static Err ShadowError(const Img& a, const Img& ref, const Img& depth)
{
    double s = 0, sp = 0; long n = 0, np = 0;
    for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) { if (depth.at(x, y)[0] >= 0.99999f) continue;
        const float* p = a.at(x, y); const float* r = ref.at(x, y); float d = std::fabs((p[0] + p[1] + p[2]) - (r[0] + r[1] + r[2])) / 3, rv = (r[0] + r[1] + r[2]) / 3;
        s += d; ++n; if (rv > 0.02f && rv < 0.98f) { sp += d; ++np; } }
    return { s / n, np ? sp / np : 0, np };
}
// sum |a - ref| / sum ref, of luma, over pixels the reference lights (half-resolution pictures)
static double RelError(const Img& a, const Img& ref)
{
    double s = 0, r = 0; for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) { float l = Lum(ref.at(x, y)); s += std::fabs(Lum(a.at(x, y)) - l); r += l; }
    return s / r;
}
// The width over which a shadow edge goes from 10 % to 90 % lit, on the floor, at the point of the bar `t` of the way
// along it (0..1), in scene units across the shadow. -1 when no clean edge is found.
struct Station { V3 centre, across; float theory; };
static Station BarStation(float t, V3 shift)
{
    V3 a = kBar0 + shift, b = kBar1 + shift; auto drop = [](V3 p) { float s = p.z / kToSun.z; return V3{ p.x - kToSun.x * s, p.y - kToSun.y * s, 0 }; };
    V3 s0 = drop(a), s1 = drop(b), along = Norm(s1 - s0), across = { -along.y, along.x, 0 }; V3 p = a + (b - a) * t; Station st; st.centre = drop(p); st.across = across;
    // theory: the sun's disc seen through a point at that height spreads over this much floor across the shadow; 10 % to 90 % of a disc's area lies within 0.687 of its width
    V3 tx = Norm(Cross(kToSun, { 0, 0, 1 })), ty = Cross(kToSun, tx); float lo = 1e9f, hi = -1e9f, r = std::tan(kSunRadius);
    for (int i = 0; i < 64; ++i) { float ang = i * 2 * kPi / 64; V3 d = Norm(kToSun + tx * (r * std::cos(ang)) + ty * (r * std::sin(ang))); float s = p.z / d.z; V3 q = { p.x - d.x * s, p.y - d.y * s, 0 };
        float v = Dot(q, across); lo = std::min(lo, v); hi = std::max(hi, v); }
    st.theory = (hi - lo) * 0.687f; return st;
}
static float EdgeWidth(const Img& shadow, const Img& depth, const Camera& cam, const Station& st)
{
    const float bin = 0.25f, reach = 30, halfStrip = 8; const int n = (int)(2 * reach / bin); std::vector<double> sum(n, 0.0); std::vector<int> cnt(n, 0);
    V3 along = { st.across.y, -st.across.x, 0 };
    for (int y = 0; y < shadow.h; ++y) for (int x = 0; x < shadow.w; ++x) { float d = depth.at(x, y)[0]; if (d >= 0.99999f) continue;
        V3 p = cam.Unproject(x + 0.5f, y + 0.5f, d); if (std::fabs(p.z) > 0.5f) continue; V3 rel = p - st.centre;
        if (std::fabs(Dot(rel, along)) > halfStrip) continue; float v = Dot(rel, st.across); if (v <= -reach || v >= reach) continue;
        int b = (int)((v + reach) / bin); const float* s = shadow.at(x, y); sum[b] += (s[0] + s[1] + s[2]) / 3; ++cnt[b]; }
    std::vector<float> prof(n, 1.0f); for (int i = 0; i < n; ++i) if (cnt[i]) prof[i] = (float)(sum[i] / cnt[i]); else if (i) prof[i] = prof[i - 1];
    // from the lit side inward: where the profile first falls under 0.9, then under 0.1 (linear between bins)
    auto cross = [&](float level) { for (int i = 1; i < n; ++i) if (prof[i - 1] >= level && prof[i] < level) return (i - 1 + (prof[i - 1] - level) / (prof[i - 1] - prof[i])) * bin; return -1.0f; };
    float a = cross(0.9f), b = cross(0.1f); return a < 0 || b < a ? -1 : b - a;
}
// mean rgb of a picture over the floor pixels for which `inside(point on the floor)` holds
template <class F> static void FloorMean(const Img& im, const Img& depth, const Camera& cam, F inside, double out[3], long* count = nullptr)
{
    double s[3] = {}; long n = 0; int step = (depth.w + im.w / 2) / im.w;
    for (int y = 0; y < im.h; ++y) for (int x = 0; x < im.w; ++x) { float d = depth.at(x * step, y * step)[0]; if (d >= 0.99999f) continue;
        V3 p = cam.Unproject(x * step + 0.5f, y * step + 0.5f, d); if (std::fabs(p.z) > 0.5f || !inside(p)) continue; const float* c = im.at(x, y); for (int k = 0; k < 3; ++k) s[k] += c[k]; ++n; }
    for (int k = 0; k < 3; ++k) out[k] = n ? s[k] / n : 0; if (count) *count = n;
}

static double MeanLum(const Img& a) { double s = 0; for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) s += Lum(a.at(x, y)); return s / ((double)a.w * a.h); }
// the largest difference between the means of two pictures over any 16 x 16 block, over the second's overall mean
static double WorstBlock(const Img& a, const Img& b)
{
    double worst = 0, mean = MeanLum(b);
    for (int y = 0; y + 16 <= a.h; y += 16) for (int x = 0; x + 16 <= a.w; x += 16) { double d = 0; for (int j = 0; j < 16; ++j) for (int i = 0; i < 16; ++i) d += Lum(a.at(x + i, y + j)) - Lum(b.at(x + i, y + j)); worst = std::max(worst, std::fabs(d / 256)); }
    return worst / mean;
}
static Camera InteriorCamera() { Camera c; c.fov = 75; c.eye = { kIx - 180, -270, 160 }; c.target = { kIx + 60, 200, 90 }; c.Update(); return c; }
// GPU time per pass over n frames (after 10 to warm up); the names in order are left in passOrder
static void Time(const Camera& cam, const Opt& r, int n)
{
    for (int i = 0; i < 10; ++i) Frame(cam, cam, r);
    passMs.clear(); passSamples.clear(); passOrder.clear(); timedFrames = 0; timing = true; for (int i = 0; i < n * 4; ++i) Frame(cam, cam, r); timing = false;
    for (auto& p : passSamples) { std::sort(p.second.begin(), p.second.end()); passMs[p.first] = p.second[p.second.size() / 2]; passLow[p.first] = p.second[p.second.size() / 10]; }   // the median: the machine is shared, and another program's work on the GPU lands in some frames' times
}
static void PrintTimes(const char* what)
{
    double total = 0, sh = 0, gi = 0, totalLow = 0, shLow = 0, giLow = 0; printf("    %s (median; in brackets the tenth of the frames least disturbed by other programs on the GPU)\n", what);
    for (const std::string& n : passOrder) { double ms = passMs[n], lo = passLow[n]; printf("        %-22s %6.3f ms  (%.3f)\n", n.c_str(), ms, lo); total += ms; totalLow += lo; if (!n.compare(0, 6, "shadow")) { sh += ms; shLow += lo; } if (!n.compare(0, 2, "gi")) { gi += ms; giLow += lo; } }
    printf("        shadows %.3f ms (%.3f), indirect light %.3f ms (%.3f), all passes %.3f ms (%.3f)\n", sh, shLow, gi, giLow, total, totalLow);
}
static void Timing(const Camera& cam)
{
    printf("\nGPU time per pass at %ux%u inside %ux%u targets, one ray a pixel (median of 240 frames after 10 to warm up; extra flags 0x%x, flat pixels skipped %d):\n", RW, RH, W, H, gExtraFlags, (int)passes.settings.atrousSkipFlat);
    { Opt r; r.flags |= rtp::FLAG_FEEDBACK; SetLights({ PointLight({ -150, 200, 300 }, 450, 4.0f, 3.2f, 2.0f) }, { 0, 0, 0 }); passes.ResetHistory(); Time(cam, r, 60); PrintTimes("the open box (sun, sky, last frame's indirect light at hits)"); }
    { Opt r; r.scene = 1; r.flags = rtp::FLAG_SUN | rtp::FLAG_FEEDBACK | rtp::FLAG_LIT | rtp::FLAG_BACKSUN; r.lights = 64; SetLights(ManyLights(64), { kIx, 0, 150 }); passes.ResetHistory(); Camera in = InteriorCamera();
      Time(in, r, 60); PrintTimes("the interior, 64 lamps, last frame's lit picture at hits");
      r.giSpp = 2; Time(in, r, 60); printf("        with 2 indirect rays a traced pixel: gi trace %.3f ms\n", passMs["gi trace"]);
      r.giSpp = 1; r.flags &= ~rtp::FLAG_LIT; Time(in, r, 60); printf("        without the lit picture (every hit lit by its own shadow rays): gi trace %.3f ms\n", passMs["gi trace"]); }
    { Opt r; r.gi = false; r.godSteps = 8; Time(cam, r, 60);
      printf("        sun shafts, 8 samples a ray on a quarter of the pixels (this scene has 9 objects; a game scene has thousands): trace %.3f ms, apply %.3f ms\n", passMs["(test) sun shafts"], passMs["(test) sun shafts applied"]);
      const double t0 = passMs["(test) sun shafts"], a0 = passMs["(test) sun shafts applied"], t0Low = passLow["(test) sun shafts"], a0Low = passLow["(test) sun shafts applied"];
      r.godPacked = r.godHalf = true; Time(cam, r, 60);   // F4RHI_GODRAYS_PACK: the same rays, the traced pixels side by side (check P12)
      const double t1 = passMs["(test) sun shafts"], a1 = passMs["(test) sun shafts applied"], t1Low = passLow["(test) sun shafts"], a1Low = passLow["(test) sun shafts applied"];
      printf("        sun shafts, the trace packed into a rectangle of half the width and height: trace %.3f ms (%.3f), apply %.3f ms (%.3f); spread over the full rectangle: trace %.3f ms (%.3f), apply %.3f ms (%.3f); trace x%.2f, both x%.2f (least disturbed tenth)\n",
          t1, t1Low, a1, a1Low, t0, t0Low, a0, a0Low, t1Low > 0 ? t0Low / t1Low : 0, t1Low + a1Low > 0 ? (t0Low + a0Low) / (t1Low + a1Low) : 0);
      for (UINT steps : { 6u, 4u }) { r.godSteps = steps; Time(cam, r, 60); printf("        packed, %u samples a ray (F4RHI_GODRAYS_STEPS=%u): trace %.3f ms (%.3f)\n", steps, steps, passMs["(test) sun shafts"], passLow["(test) sun shafts"]); } }
    {   // the sun low (12 degrees up, from behind the box toward the camera): spread, packed, and one pixel in 16 (F4RHI_GODRAYS_STRIDE=4)
      Opt r; r.gi = false; r.godSteps = 8; r.toSun = Norm({ 0.3f, 0.93f, 0.21f }); double t[3], a[3];
      Time(cam, r, 60); t[0] = passLow["(test) sun shafts"]; a[0] = passLow["(test) sun shafts applied"];
      r.godPacked = r.godHalf = true; Time(cam, r, 60); t[1] = passLow["(test) sun shafts"]; a[1] = passLow["(test) sun shafts applied"];
      r.godStride = 4; Time(cam, r, 60); t[2] = passLow["(test) sun shafts"]; a[2] = passLow["(test) sun shafts applied"];
      printf("        sun shafts, low sun (least disturbed tenth): spread trace %.3f apply %.3f ms; packed %.3f / %.3f; packed, one pixel in 16 %.3f / %.3f\n", t[0], a[0], t[1], a[1], t[2], a[2]); }
}

// The passes and the stand-in game targets at the size W x H (again for another size: rt_test_scale.inl).
static ComPtr<ID3D12Resource> gMat[4];
static void MakeTargets()
{
    if (!passes.Init(dev.Get(), W, H, 16)) { printf("FAILED: passes.Init: %s\n", passes.Error()); exit(2); }
    for (UINT i = 0; i < 4; ++i) if (gMat[i]) passes.SetMaterialTexture(i, gMat[i].Get());
    D3D12_COMPUTE_PIPELINE_STATE_DESC d = {}; d.pRootSignature = passes.RootSignature();
    d.CS.pShaderBytecode = kRtTestGbufferCs; d.CS.BytecodeLength = sizeof kRtTestGbufferCs; Check(dev->CreateComputePipelineState(&d, IID_PPV_ARGS(&psoGbuffer)), "g-buffer pipeline");
    d.CS.pShaderBytecode = kRtTestCompositeCs; d.CS.BytecodeLength = sizeof kRtTestCompositeCs; Check(dev->CreateComputePipelineState(&d, IID_PPV_ARGS(&psoComposite)), "composite pipeline");
    d.CS.pShaderBytecode = kRtTestGodraysCs; d.CS.BytecodeLength = sizeof kRtTestGodraysCs; Check(dev->CreateComputePipelineState(&d, IID_PPV_ARGS(&psoGodrays)), "sun shaft pipeline");
    d.CS.pShaderBytecode = kRtTestGodraysApplyCs; d.CS.BytecodeLength = sizeof kRtTestGodraysApplyCs; Check(dev->CreateComputePipelineState(&d, IID_PPV_ARGS(&psoGodraysApply)), "sun shaft apply pipeline");
    if (!queryHeap) { D3D12_QUERY_HEAP_DESC qh = {}; qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 64; Check(dev->CreateQueryHeap(&qh, IID_PPV_ARGS(&queryHeap)), "query heap");
        queryBuffer = Buffer(64 * 8, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST); }
    passes.mark = [](ID3D12GraphicsCommandList4* l, const char* name) { if (timing && queryCount && queryCount < 64) { l->EndQuery(queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, queryCount++); queryNames.push_back(name); } };
    gDepth = Texture(W, H, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, kRead); gNormal = Texture(W, H, DXGI_FORMAT_R16G16_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, kRead);
    gMotion = Texture(W, H, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, kRead); gFinal = Texture(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, kRead);
    gGod = Texture(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, kRead); gGodOut = Texture(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, kRead);
    gLit = Texture(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, kRead);
}
#include "rt_test_scale.inl"   // render scale and jitter (rt_test -scale): ScaleTests

// ---- NRD: the wrapper's checks and the comparison with the passes' own denoiser (rt_test.exe -nrd) -------------------
#ifndef F4RHI_NRD
static int NrdCompare(const Camera&, const std::string&) { printf("FAILED: this rt_test.exe was built without NRD (rhi\\rt\\test\\build.ps1 -Nrd)\n"); return 2; }
#else
#ifdef RTNRD_MOCK
static const bool kMock = true;    // the stand-in of nrd_mock.cpp is linked, not NVIDIA's library
#else
static const bool kMock = false;
#endif
static rtnrd::Denoiser nrdDen;
// Two kinds of check besides Expect (which always counts): Plumb is about the wrapper and holds for anything that obeys
// NRD's rules, but its thresholds were set with the stand-in, so with the real library it only prints; Quality is
// about what the denoiser achieves, so it counts only with the real library.
static void Note(bool counts, bool ok, const char* fmt, va_list a)
{
    char text[512]; vsnprintf(text, sizeof text, fmt, a);
    printf("%s  %s\n", !counts ? (ok ? "info" : "info (would fail)") : ok ? "pass" : "FAIL", text); if (counts && !ok) ++failures;
}
static void Plumb(bool ok, const char* fmt, ...) { va_list a; va_start(a, fmt); Note(kMock, ok, fmt, a); va_end(a); }
static void Quality(bool ok, const char* fmt, ...) { va_list a; va_start(a, fmt); Note(!kMock, ok, fmt, a); va_end(a); }
static bool Project(const Camera& c, V3 p, float* u, float* v, float* w)
{
    const double* m = c.worldToClip; double x = m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3], y = m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7], ww = m[12] * p.x + m[13] * p.y + m[14] * p.z + m[15];
    if (ww <= 1e-6) return false; *u = (float)(x / ww * 0.5 + 0.5); *v = (float)(0.5 - y / ww * 0.5); *w = (float)ww; return true;
}
static rtnrd::Camera NrdCamera(const Camera& now, const Camera& prev)
{
    rtnrd::Camera c; for (int i = 0; i < 16; ++i) { c.clipToWorld[i] = (float)now.clipToWorld[i]; c.worldToPrevClip[i] = (float)prev.worldToClip[i]; } return c;
}
static Img ShadowRef(const Camera& c, const Camera& p, Opt q) { q.denoise = false; q.shadowSpp = 64; q.gi = false; Img r; for (int i = 0; i < 4; ++i) { Frame(c, i ? c : p, q); Accumulate(r, ReadBack(passes.ShadowResult())); } Scale(r, 0.25f); return r; }
static Img GiRef(const Camera& c, Opt q) { q.denoise = false; q.giSpp = 32; Img r; for (int i = 0; i < 8; ++i) { Frame(c, c, q); Accumulate(r, ReadBack(passes.GiHalf())); } Scale(r, 0.125f); return r; }
static double MeanAlpha(const Img& a, const Img& depth) { double s = 0; long n = 0; int step = depth.w / a.w; for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) if (depth.at(x * step, y * step)[0] < 0.99999f) { s += a.at(x, y)[3]; ++n; } return n ? s / n : 0; }

struct NrdNumbers { Err sh[6]; double steady = 0, glass[3] = {}, holes = 0, gi[3] = {}, movePen = 0, moveFresh = 0, moveLen = 0, moveGi = 0, ghost[3] = {}, late[3] = {}, disSh = 0, disShRest = 0, disGi = 0, disGiRest = 0;
    float pen[4] = {}; double denoiseMs[2] = {}, allMs[2] = {}, shMs[2] = {}, giMs[2] = {}; };   // shMs, giMs: the denoising of the sun's shadows and of the indirect light

static int NrdCompare(const Camera& cam, const std::string& out)
{
    const rtnrd::Signal sig[2] = { { rtnrd::SIGMA_SHADOW_TRANSLUCENCY, 1 }, { rtnrd::RELAX_DIFFUSE, 2 } };
    gCropRead = true;   // every picture below is the rendered rectangle; NRD's textures are of that size, the passes' of the targets'
    gExtraFlags |= rtp::FLAG_GEO_NORMAL;   // as the game runs the passes (f4rhi's default): t_geo holds the surface's own normal, for either denoiser
    if (!nrdDen.Init(dev.Get(), RW, RH, sig, 2)) { printf("FAILED: rtnrd::Denoiser::Init: %s\n", nrdDen.Error()); return 2; }
    passes.nrd = &nrdDen; passes.nrdShadowSignal = 0; passes.nrdGiSignal = 1;
    if (const char* e = getenv("RT_NRDGI_FRAMES")) passes.settings.nrdGiFrames = (UINT)atoi(e); if (const char* e = getenv("RT_NRDGI_FAST")) passes.settings.nrdGiFastFrames = (UINT)atoi(e); if (const char* e = getenv("RT_NRDGI_PREPASS")) passes.settings.nrdGiPrepass = (float)atof(e); if (const char* e = getenv("RT_NRDGI_ATROUS")) passes.settings.nrdGiAtrous = (UINT)atoi(e); if (const char* e = getenv("RT_NRDSH_FRAMES")) passes.settings.nrdShadowFrames = (UINT)atoi(e);   // (environment: for trying values)
    printf("NRD %s%s\n%ux%u: sun shadows through SIGMA (with translucency) at full resolution, indirect light through ReLAX (diffuse) at half; NRD's textures, the guides and the signals' own: %.1f MB\n",
           rtnrd::Denoiser::Version(), kMock ? "  ** THE STAND-IN (rhi\\rt\\test\\nrd_mock.cpp), NOT NVIDIA's LIBRARY: what follows tests the wrapper; its denoising numbers say nothing about NRD **" : "", RW, RH, nrdDen.TextureBytes() / 1048576.0);
    if (W != RW || H != RH) printf("drawn into the top-left %ux%u of %ux%u textures%s\n", RW, RH, W, H, jitterWanted ? "; in the comparison the projection is shifted within the pixel each frame (eight steps), the references are not" : "");
    const V3 fwd = Norm(cam.target - cam.eye);

    // ---- A. the wrapper ---------------------------------------------------------------------------------------------
    printf("\nthe wrapper:\n");
    Camera c1 = cam; c1.eye = c1.eye + V3{ 6, 3, 1 }; c1.target = c1.target + V3{ 6, 3, 1 }; c1.Update();   // this frame's camera; `cam` is last frame's
    {   // the camera NRD is given, from the two matrices the passes have
        rtnrd::Denoiser::Views v; bool ok = rtnrd::Denoiser::Decompose(NrdCamera(c1, cam), v); double worst = 0, worstPrev = 0, p[16], q[16], big = 0;
        Mul4(v.viewToClip, v.worldToView, p); Mul4(v.viewToClipPrev, v.worldToViewPrev, q);
        for (int i = 0; i < 16; ++i) { big = std::max(big, std::fabs(c1.worldToClip[i])); worst = std::max(worst, std::fabs(p[i] * v.wScale - c1.worldToClip[i])); worstPrev = std::max(worstPrev, std::fabs(q[i] - cam.worldToClip[i])); }
        V3 r = Norm(Cross(fwd, { 0, 0, 1 })), u = Cross(r, fwd); const double* m = v.worldToView;
        double axes = std::max({ std::fabs(m[0] - r.x), std::fabs(m[1] - r.y), std::fabs(m[2] - r.z), std::fabs(m[4] - u.x), std::fabs(m[5] - u.y), std::fabs(m[6] - u.z), std::fabs(m[8] - fwd.x), std::fabs(m[9] - fwd.y), std::fabs(m[10] - fwd.z) });
        double t = std::tan(cam.fov * kPi / 180 / 2);
        Expect(ok && worst < 2e-4 * big && worstPrev < 2e-4 * big, "projection times view, as split for NRD, is the camera's matrix again: largest difference %.2g now, %.2g last frame (elements up to %.0f)", worst, worstPrev, big);
        Expect(ok && axes < 1e-4 && std::fabs(m[11] + Dot(fwd, c1.eye)) < 0.05 && std::fabs(v.wScale - 1) < 1e-4, "the view is right, up, forward (left-handed, depth positive in front): axes off by %.2g", axes);
        Expect(ok && v.viewToClip[0] > 0 && v.viewToClip[5] > 0 && std::fabs(v.viewToClip[5] * t - 1) < 1e-4 && std::fabs(v.viewToClip[0] * t * RW / RH - 1) < 1e-4 && std::fabs(v.viewToClip[14] - 1) < 1e-9,
               "the projection has positive scales (ReLAX assumes it) and the camera's field of view: %.4f, %.4f", v.viewToClip[0], v.viewToClip[5]);
    }
    {   // the passes' matrix has the projection's jitter in; NRD is given the one without (rtnrd::Denoiser::Unjitter)
        Camera cj = c1; cj.jit[0] = 0.37f; cj.jit[1] = -0.21f; cj.Update(); float in[16], un[16]; double left = 0, was = 0;
        for (int i = 0; i < 16; ++i) in[i] = (float)cj.clipToWorld[i];
        rtnrd::Denoiser::Unjitter(in, cj.jit, RW, RH, un);
        for (int i = 0; i < 16; ++i) { was = std::max(was, std::fabs(cj.clipToWorld[i] - cj.clipToWorldCentre[i])); left = std::max(left, std::fabs((double)un[i] - cj.clipToWorldCentre[i])); }
        Expect(was > 0 && left < 0.1 * was, "the jitter is taken out of the passes' clipToWorld for NRD: largest element difference from the unjittered matrix %.3g, %.3g before (jitter 0.37, -0.21 pixels)", left, was);
    }
    Opt on; on.nrd = true;
    {   // one frame with the camera moved: the guides NRD reads
        passes.ResetHistory(); Frame(c1, cam, on);
        Expect(passes.NrdRan() == 3 && nrdDen.Ready(), "both signals went through NRD (%u; dispatches of NRD's own this frame: %u)%s%s", passes.NrdRan(), nrdDen.Dispatches(), nrdDen.Ready() ? "" : " -- ", nrdDen.Ready() ? "" : nrdDen.Error());
        Img d = ReadBack(gDepth.Get()), z1 = ReadBack(nrdDen.Guide(1, 0)), z2 = ReadBack(nrdDen.Guide(2, 0)), mv = ReadBack(nrdDen.Guide(1, 2)), nr = ReadBack(nrdDen.Guide(1, 1));
        double ez = 0, ez2 = 0, emv = 0, mvMean = 0, rough = 0, floorOff = 0, wallOff = 0; long n = 0, n2 = 0, sky = 0, skyBad = 0, nFloor = 0, nWall = 0;
        for (int y = 0; y < (int)RH; y += 3) for (int x = 0; x < (int)RW; x += 3) { float dd = d.at(x, y)[0];
            if (dd >= 0.99999f) { ++sky; if (z1.at(x, y)[0] < 400000.0f) ++skyBad; continue; }
            V3 p = c1.Unproject(x + 0.5f, y + 0.5f, dd); float want = Dot(p - c1.eye, fwd); ez = std::max(ez, (double)std::fabs(z1.at(x, y)[0] - want) / want); ++n;
            if (!(x & 1) && !(y & 1)) { ez2 = std::max(ez2, (double)std::fabs(z2.at(x / 2, y / 2)[0] - want) / want); ++n2; }
            float u, v, w; if (Project(cam, p, &u, &v, &w)) { float mx = u - (x + 0.5f) / RW, my = v - (y + 0.5f) / RH; emv = std::max(emv, (double)std::max(std::fabs(mv.at(x, y)[0] - mx), std::fabs(mv.at(x, y)[1] - my))); mvMean += std::sqrt(mx * mx + my * my); }
            // NRD's R10G10B10A2 packing (_NRD_DecodeNormalRoughness101010): b = the roughness, signed by the normal's z; r, g = an octahedron's x and y, mixed
            const float* e = nr.at(x, y); float t = e[2] * 2 - 1, nx = e[0] - e[1], ny = e[0] + e[1] - 1, nz = (t < 0 ? -1.0f : 1.0f) * (1 - std::fabs(nx) - std::fabs(ny)); V3 N = Norm({ nx, ny, nz });
            rough = std::max(rough, (double)std::fabs(std::fabs(t) - 1));
            if (std::fabs(p.z) < 0.5f && std::fabs(p.x) < 250 && p.y < -150) { ++nFloor; if (std::max({ std::fabs(N.x), std::fabs(N.y), std::fabs(N.z - 1) }) > 0.03f) floorOff += 1; }   // (a few of these pixels are the feet of things standing on the floor)
            if (std::fabs(p.x + 300) < 0.5f && p.z > 20 && p.z < 200) { ++nWall; if (std::max({ std::fabs(N.x - 1), std::fabs(N.y), std::fabs(N.z) }) > 0.03f) wallOff += 1; } }
        Expect(n > 10000 && ez < 1e-3 && ez2 < 1e-3, "IN_VIEWZ is the distance along the view axis, at full and at half resolution: largest relative difference %.2g, %.2g (%ld and %ld pixels)", ez, ez2, n, n2);
        Expect(sky > 1000 && skyBad == 0, "sky pixels are beyond NRD's denoising range (%ld pixels)", sky);
        Expect(emv < 1.0 / RW && mvMean / n > 2.0 / RW, "IN_MV is where the point was last frame minus where it is, in UV: largest difference from the matrices' %.2g (a pixel is %.2g); mean motion %.4f", emv, 1.0 / RW, mvMean / n);
        Expect(rough < 0.003 && nFloor > 1000 && nWall > 1000 && floorOff < 0.01 * nFloor && wallOff < 0.01 * nWall, "IN_NORMAL_ROUGHNESS unpacks to the scene's normals (rebuilt from depth, FLAG_GEO_NORMAL): within 0.03 of straight up on %.2f %% of %ld floor pixels, of +x on %.2f %% of %ld pixels of the wall at x = -300; roughness 1 everywhere (no roughness texture given)", 100 - 100 * floorOff / nFloor, nFloor, 100 - 100 * wallOff / nWall, nWall);
    }
    {   // histories: kept while the signal runs, dropped on a reset and after frames it did not run
        for (int i = 0; i < 12; ++i) Frame(cam, cam, on);
        Img d = ReadBack(gDepth.Get()); double kept = MeanAlpha(ReadBack(passes.GiHalf()), d);
        Opt off = on; off.nrd = false; Frame(cam, cam, off); bool own = passes.NrdRan() == 0; Frame(cam, cam, on); double afterGap = MeanAlpha(ReadBack(passes.GiHalf()), d);
        for (int i = 0; i < 6; ++i) Frame(cam, cam, on); passes.ResetHistory(); Frame(cam, cam, on); double afterReset = MeanAlpha(ReadBack(passes.GiHalf()), d);
        Expect(kept > 8 && afterGap < 1.5 && afterReset < 1.5 && own, "ReLAX's history length: %.1f frames after 13 still frames; %.2f after a frame the own denoiser took; %.2f after a reset (< 1.5)", kept, afterGap, afterReset);
        rtnrd::Denoiser none; passes.nrd = &none; Frame(cam, cam, on); bool fell = passes.NrdRan() == 0; passes.nrd = &nrdDen;
        Expect(fell, "with a denoiser that is not ready the passes' own runs (%s)", none.Error());
    }

    // ---- B. the same frames through the passes' own denoiser and through NRD ------------------------------------------
    printf("\nreferences (256 rays a pixel) ...\n");
    Opt o; Img shadowRef = ShadowRef(cam, cam, o), depth = ReadBack(gDepth.Get()), giRef = GiRef(cam, o);
    Img shadowRaw, giRaw; { Opt r = o; r.denoise = false; Frame(cam, cam, r); shadowRaw = ReadBack(passes.ShadowResult()); giRaw = ReadBack(passes.GiHalf()); }
    SavePng(out + "nrd_shadow_reference.png", shadowRef, 2); SavePng(out + "nrd_gi_reference.png", giRef, 1, 2);
    // the moving camera of section 6, its last view
    Camera mv0 = cam, mv1 = cam; for (int i = 0; i < 24; ++i) { mv1 = mv0; mv0.eye = mv0.eye + V3{ 2, 1, 0 }; mv0.target = mv0.target + V3{ 2, 1, 0 }; mv0.Update(); }
    Img moveRef = ShadowRef(mv0, mv0, o), moveDepth = ReadBack(gDepth.Get()), moveGiRef = GiRef(mv0, o);
    // the bar moved (section 7)
    const V3 shift = { 0, 70, 0 }; Opt moved = o; moved.barShift = moved.barWas = shift; moved.gi = false; Img occRef = ShadowRef(cam, cam, moved);
    // a fast strafe past the bar (12 units a frame, 16 frames): what the last frame uncovers has no history
    auto strafe = [&](int i) { Camera c = cam; c.eye = c.eye + V3{ -96.0f + 12 * i, 0, 0 }; c.target = c.target + V3{ -96.0f + 12 * i, 0, 0 }; c.Update(); return c; };
    Camera dis0 = strafe(16), dis1 = strafe(15); Img disDepthPrev; { Opt r = o; r.denoise = false; r.gi = false; Frame(dis1, dis1, r); disDepthPrev = ReadBack(gDepth.Get()); }
    Img disRef = ShadowRef(dis0, dis0, o), disDepth = ReadBack(gDepth.Get()), disGiRef = GiRef(dis0, o);
    std::vector<unsigned char> mask((size_t)RW * RH, 2); long uncovered = 0, drawn = 0;   // 1: not seen last frame, 0: seen, 2: sky
    for (int y = 0; y < (int)RH; ++y) for (int x = 0; x < (int)RW; ++x) { float d = disDepth.at(x, y)[0]; if (d >= 0.99999f) continue; ++drawn; unsigned char& m = mask[(size_t)y * RW + x]; m = 1;
        V3 p = dis0.Unproject(x + 0.5f, y + 0.5f, d); float u, v, w; if (!Project(dis1, p, &u, &v, &w) || u < 0 || u >= 1 || v < 0 || v >= 1) { ++uncovered; continue; }
        int px = (int)(u * RW), py = (int)(v * RH); float dp = disDepthPrev.at(px, py)[0]; if (dp >= 0.99999f) { ++uncovered; continue; }
        float u2, v2, w2; if (!Project(dis1, dis1.Unproject(px + 0.5f, py + 0.5f, dp), &u2, &v2, &w2) || std::fabs(w2 - w) > 0.02f * w + 1) { ++uncovered; continue; }
        m = 0; }

    auto run = [&](bool useNrd) {
        NrdNumbers n; Opt q = o; q.nrd = useNrd; const char* tag = useNrd ? "nrd_" : "own_"; gAutoJitter = jitterWanted;
        // still camera: shadows at frames 1..64, indirect light at 1, 8, 64
        passes.ResetHistory(); frameIndex = 20000; const int at[6] = { 1, 4, 8, 16, 32, 64 }; Img sh, prev;
        for (int i = 1, k = 0; i <= 64; ++i) { Frame(cam, cam, q); if (i == 63) prev = ReadBack(passes.ShadowResult());
            if (i == at[k]) { sh = ReadBack(passes.ShadowResult()); n.sh[k++] = ShadowError(sh, shadowRef, depth); if (i == 1) SavePng(out + tag + "shadow_frame1.png", sh, 2); }
            if (i == 1 || i == 8 || i == 64) n.gi[i == 1 ? 0 : i == 8 ? 1 : 2] = RelError(ReadBack(passes.GiHalf()), giRef); }
        if (useNrd && passes.NrdRan() != 3) { printf("FAIL  NRD stopped running: %s\n", nrdDen.Error()); ++failures; }
        n.steady = ShadowError(sh, prev, depth).mae; SavePng(out + tag + "shadow.png", sh, 2); SavePng(out + tag + "gi.png", ReadBack(passes.GiHalf()), 1, 2); SavePng(out + tag + "final.png", ReadBack(gFinal.Get()), 2, 0.4f);
        const float ts[4] = { 0.2f, 0.45f, 0.7f, 0.92f }; for (int i = 0; i < 4; ++i) n.pen[i] = EdgeWidth(sh, depth, cam, BarStation(ts[i], { 0, 0, 0 }));
        auto behind = [](V3 p, const Pane& pane, float top, float margin) { V3 nn = Cross(pane.u, { 0, 0, 1 }); float s = Dot(pane.o - p, nn) / Dot(kToSun, nn); if (s <= 0) return false;
            V3 hit = p + kToSun * s; float u = Dot(hit - pane.o, pane.u); return u > margin && u < pane.lu - margin && hit.z > margin && hit.z < top - margin; };
        FloorMean(sh, depth, cam, [&](V3 p) { return behind(p, kGlass, kGlass.lz, 16) && p.x > -290; }, n.glass);
        { double s1 = 0, s2 = 0, r1 = 0, r2 = 0; long k = 0;   // near the card: the spread of the shadow value over the spread of the reference's
          for (int y = 0; y < (int)RH; ++y) for (int x = 0; x < (int)RW; ++x) { float z = depth.at(x, y)[0]; if (z >= 0.99999f) continue; V3 p = cam.Unproject(x + 0.5f, y + 0.5f, z); if (std::fabs(p.z) > 0.5f || !behind(p, kCard, 45, 8)) continue;
              float a = shadowRef.at(x, y)[1], b = sh.at(x, y)[1]; r1 += a; r2 += a * a; s1 += b; s2 += b * b; ++k; }
          if (k) { r1 /= k; s1 /= k; n.holes = std::sqrt(std::max(0.0, s2 / k - s1 * s1)) / std::sqrt(std::max(1e-12, r2 / k - r1 * r1)); } }
        // moving camera
        { Camera a = cam, b = cam; passes.ResetHistory(); frameIndex = 30000;
          for (int i = 0; i < 24; ++i) { b = a; a.eye = a.eye + V3{ 2, 1, 0 }; a.target = a.target + V3{ 2, 1, 0 }; a.Update(); if (!i) b = a; Frame(a, b, q); }
          Img m = ReadBack(passes.ShadowResult()); n.movePen = ShadowError(m, moveRef, moveDepth).maePen; n.moveGi = RelError(ReadBack(passes.GiHalf()), moveGiRef);
          n.moveLen = MeanAlpha(ReadBack(useNrd ? passes.GiHalf() : passes.GiHistory()), moveDepth); SavePng(out + tag + "shadow_moving_camera.png", m, 2);
          passes.ResetHistory(); Frame(a, a, q); n.moveFresh = ShadowError(ReadBack(passes.ShadowResult()), moveRef, moveDepth).maePen; }
        // the bar jumps
        { Opt r = q; r.gi = false; Opt m = r; m.barShift = m.barWas = shift; passes.ResetHistory(); frameIndex = 40000; for (int i = 0; i < 32; ++i) Frame(cam, cam, r);
          const int when[3] = { 1, 3, 8 };
          for (int i = 1, k = 0; i <= 8; ++i) { Frame(cam, cam, m); if (i != when[k]) continue; Img s = ReadBack(passes.ShadowResult()); if (i == 1) SavePng(out + tag + "shadow_after_occluder_jump_frame1.png", s, 2);
              double g = 0, l = 0; long ng = 0, nl = 0;
              for (int y = 0; y < (int)RH; ++y) for (int x = 0; x < (int)RW; ++x) { float was = shadowRef.at(x, y)[1], now = occRef.at(x, y)[1], v = s.at(x, y)[1];
                  if (was < 0.05f && now > 0.95f) { g += now - v; ++ng; } if (was > 0.95f && now < 0.05f) { l += v - now; ++nl; } }
              n.ghost[k] = ng ? g / ng : 0; n.late[k] = nl ? l / nl : 0; ++k; } }
        // the strafe: errors where the last frame uncovered the scene, and elsewhere
        { passes.ResetHistory(); frameIndex = 50000; for (int i = 0; i <= 16; ++i) { Camera a = strafe(i), b = strafe(i ? i - 1 : 0); Frame(a, b, q); }
          Img s = ReadBack(passes.ShadowResult()), g = ReadBack(passes.GiHalf()); SavePng(out + tag + "shadow_strafe.png", s, 2); SavePng(out + tag + "gi_strafe.png", g, 1, 2);
          double e[2] = {}, ge[2] = {}, gr[2] = {}; long c[2] = {};
          for (int y = 0; y < (int)RH; ++y) for (int x = 0; x < (int)RW; ++x) { unsigned char m = mask[(size_t)y * RW + x]; if (m > 1) continue;
              const float* a = s.at(x, y); const float* b = disRef.at(x, y); e[m] += std::fabs((a[0] + a[1] + a[2]) - (b[0] + b[1] + b[2])) / 3; ++c[m];
              if (!(x & 1) && !(y & 1)) { float l = Lum(disGiRef.at(x / 2, y / 2)); ge[m] += std::fabs(Lum(g.at(x / 2, y / 2)) - l); gr[m] += l; } }
          n.disSh = c[1] ? e[1] / c[1] : 0; n.disShRest = c[0] ? e[0] / c[0] : 0; n.disGi = gr[1] > 0 ? ge[1] / gr[1] : 0; n.disGiRest = gr[0] > 0 ? ge[0] / gr[0] : 0; }
        // GPU time
        for (int scene = 0; scene < 2; ++scene) {
            Opt r; r.nrd = useNrd; Camera c = cam;
            if (!scene) { r.flags |= rtp::FLAG_FEEDBACK; SetLights({ PointLight({ -150, 200, 300 }, 450, 4.0f, 3.2f, 2.0f) }, { 0, 0, 0 }); }
            else { r.scene = 1; r.flags = rtp::FLAG_SUN | rtp::FLAG_FEEDBACK | rtp::FLAG_LIT | rtp::FLAG_BACKSUN; r.lights = 64; SetLights(ManyLights(64), { kIx, 0, 150 }); c = InteriorCamera(); }
            passes.ResetHistory(); Time(c, r, 60);
            PrintTimes(scene ? (useNrd ? "NRD, the interior with 64 lamps" : "own denoiser, the interior with 64 lamps") : (useNrd ? "NRD, the open box" : "own denoiser, the open box"));
            for (const std::string& name : passOrder) { double ms = passMs[name]; n.allMs[scene] += ms;
                if (name.find("nrd") != std::string::npos || name.find("temporal") != std::string::npos || name.find("atrous") != std::string::npos) { n.denoiseMs[scene] += ms; if (!name.compare(0, 6, "shadow")) n.shMs[scene] += ms; if (!name.compare(0, 2, "gi")) n.giMs[scene] += ms; } }
        }
        gAutoJitter = false;
        return n;
    };
    printf("\nGPU time per pass at %ux%u, one ray a pixel (mean of 60 frames after 10 to warm up):\n", RW, RH);
    NrdNumbers a = run(false), b = run(true);
    const char* nrdName = kMock ? "stand-in" : "NRD";

    printf("\n                                                        own denoiser    %s\n", nrdName);
    printf("sun shadows, still camera, mean absolute difference from the reference (all pixels / penumbra); one ray raw: %.4f / %.4f\n", ShadowError(shadowRaw, shadowRef, depth).mae, ShadowError(shadowRaw, shadowRef, depth).maePen);
    { const int at[6] = { 1, 4, 8, 16, 32, 64 }; for (int k = 0; k < 6; ++k) printf("    frame %-2d                                            %.4f / %.4f   %.4f / %.4f\n", at[k], a.sh[k].mae, a.sh[k].maePen, b.sh[k].mae, b.sh[k].maePen); }
    printf("    change from frame 63 to 64                          %.5f           %.5f\n", a.steady, b.steady);
    { const float ts[4] = { 0.2f, 0.45f, 0.7f, 0.92f }; printf("penumbra width of the bar's shadow (10 %% to 90 %% lit, scene units); the reference's in brackets\n");
      for (int i = 0; i < 4; ++i) printf("    bar %3.0f units up (%.2f)                            %.2f            %.2f\n", kBar0.z + (kBar1.z - kBar0.z) * ts[i], EdgeWidth(shadowRef, depth, cam, BarStation(ts[i], { 0, 0, 0 })), a.pen[i], b.pen[i]); }
    printf("light through the glass (tint %.2f %.2f %.2f)            %.3f %.3f %.3f  %.3f %.3f %.3f\n", kGlassTint[0], kGlassTint[1], kGlassTint[2], a.glass[0], a.glass[1], a.glass[2], b.glass[0], b.glass[1], b.glass[2]);
    printf("contrast kept in the card's holes (1 = the reference)   %.3f           %.3f\n", a.holes, b.holes);
    printf("indirect light, sum |luma - reference| / sum reference; one ray raw: %.4f\n", RelError(giRaw, giRef));
    printf("    frame 1 / 8 / 64                                    %.4f %.4f %.4f   %.4f %.4f %.4f\n", a.gi[0], a.gi[1], a.gi[2], b.gi[0], b.gi[1], b.gi[2]);
    printf("moving camera (2 sideways, 1 forward a frame, 24 frames)\n");
    printf("    shadow penumbra error / the same view, no history   %.4f / %.4f   %.4f / %.4f\n", a.movePen, a.moveFresh, b.movePen, b.moveFresh);
    printf("    indirect light error                                %.4f           %.4f\n", a.moveGi, b.moveGi);
    printf("    frames of indirect history held                     %.1f            %.1f\n", a.moveLen, b.moveLen);
    printf("the bar jumps 70 units: after 1 / 3 / 8 frames\n");
    printf("    darkness left where its shadow was                  %.4f %.4f %.4f   %.4f %.4f %.4f\n", a.ghost[0], a.ghost[1], a.ghost[2], b.ghost[0], b.ghost[1], b.ghost[2]);
    printf("    light left where its shadow now is                  %.4f %.4f %.4f   %.4f %.4f %.4f\n", a.late[0], a.late[1], a.late[2], b.late[0], b.late[1], b.late[2]);
    printf("fast strafe (12 units a frame): %.2f %% of the drawn pixels were not in last frame's picture\n", 100.0 * uncovered / std::max(1L, drawn));
    printf("    shadow error there / elsewhere                      %.4f / %.4f   %.4f / %.4f\n", a.disSh, a.disShRest, b.disSh, b.disShRest);
    printf("    indirect light error there / elsewhere              %.4f / %.4f   %.4f / %.4f\n", a.disGi, a.disGiRest, b.disGi, b.disGiRest);
    printf("GPU time, the denoising alone / all passes (ms)\n");
    printf("    the open box                                        %.3f / %.3f   %.3f / %.3f\n", a.denoiseMs[0], a.allMs[0], b.denoiseMs[0], b.allMs[0]);
    printf("    the interior, 64 lamps                              %.3f / %.3f   %.3f / %.3f\n", a.denoiseMs[1], a.allMs[1], b.denoiseMs[1], b.allMs[1]);
    printf("GPU time of the denoising by signal, the open box / the interior (ms; NRD's guides, %.3f, serve both signals and are in neither)\n", b.denoiseMs[0] - b.shMs[0] - b.giMs[0]);
    printf("    sun shadows, full resolution                        %.3f / %.3f   %.3f / %.3f\n", a.shMs[0], a.shMs[1], b.shMs[0], b.shMs[1]);
    printf("    indirect light, half resolution                     %.3f / %.3f   %.3f / %.3f\n\n", a.giMs[0], a.giMs[1], b.giMs[0], b.giMs[1]);

    // through anything that keeps NRD's rules, what the wrapper hands over must be usable (thresholds set with the stand-in)
    Plumb(b.sh[5].mae < 0.02 && std::fabs(b.glass[0] - kGlassTint[0]) < 0.03 && std::fabs(b.glass[1] - kGlassTint[1]) < 0.03 && std::fabs(b.glass[2] - kGlassTint[2]) < 0.03,
          "the shadow signal arrives and comes back: error %.4f against the reference, the glass's colour %.3f %.3f %.3f", b.sh[5].mae, b.glass[0], b.glass[1], b.glass[2]);
    Plumb(b.gi[2] < 0.5 * RelError(giRaw, giRef), "the radiance signal arrives and comes back: error %.4f, under half the raw one-ray %.4f", b.gi[2], RelError(giRaw, giRef));
    Expect(b.moveLen > 8, "history follows a moving camera at half resolution (motion vectors, view depth and matrices agree): %.1f frames held (> 8)", b.moveLen);
    Plumb(b.movePen < 0.9 * b.moveFresh, "and at full resolution: penumbra error %.4f with history against %.4f without", b.movePen, b.moveFresh);
    // what NVIDIA's denoisers achieve: thresholds set from NRD 4.18.1 at 3840 x 2160 and at 2560 x 1440 inside 3840 x 2160 with the
    // G-buffer jittered (rt_nrd.md section 6), with room for the difference between the two; they guard the wrapper's conventions and settings
    Quality(b.sh[5].mae < 0.002 && b.sh[5].maePen < 0.03, "SIGMA's shadows are at the reference: all %.4f (< 0.002), penumbra %.4f (< 0.03)", b.sh[5].mae, b.sh[5].maePen);
    Quality(b.sh[0].maePen < 0.04, "and nearly so in the first frame: penumbra %.4f (< 0.04; the own denoiser %.4f)", b.sh[0].maePen, a.sh[0].maePen);
    Quality(b.steady < (jitterWanted ? 0.002 : 0.001), "and steady: mean change between frames %.5f (< %.3f; with the projection jittered the picture itself moves by up to a pixel from frame to frame, the own denoiser's %.5f)", b.steady, jitterWanted ? 0.002 : 0.001, a.steady);
    { bool ok = true; const float ts[4] = { 0.2f, 0.45f, 0.7f, 0.92f }; for (int i = 0; i < 4; ++i) { float r = EdgeWidth(shadowRef, depth, cam, BarStation(ts[i], { 0, 0, 0 })); if (b.pen[i] < 0 || std::fabs(b.pen[i] - r) > 0.35f * r + 0.75f) ok = false; }
      Quality(ok, "SIGMA keeps the penumbra widths within 35 %% + 0.75 of the reference's: %.2f %.2f %.2f %.2f", b.pen[0], b.pen[1], b.pen[2], b.pen[3]); }
    Quality(b.gi[2] < 0.04 && b.gi[2] < a.gi[2], "ReLAX's indirect light is at the reference after 64 frames: %.4f (< 0.04 and under the own denoiser's %.4f)", b.gi[2], a.gi[2]);
    Quality(b.gi[0] < 0.07 && b.moveGi < 0.04, "in the first frame %.4f (< 0.07; the own denoiser %.4f), under a moving camera %.4f (< 0.04)", b.gi[0], a.gi[0], b.moveGi);
    Quality(b.ghost[0] < 0.01 && b.late[0] < 0.03 && b.ghost[2] < 0.005 && b.late[2] < 0.006, "no ghost of a moved shadow: %.4f / %.4f after one frame (< 0.01, < 0.03), %.4f / %.4f after eight (< 0.005, < 0.006)", b.ghost[0], b.late[0], b.ghost[2], b.late[2]);
    printf("\n%s (%d failed)%s. Pictures (own_*.png, nrd_*.png) in %s\n", failures ? "FAILED" : "ALL PASSED", failures, kMock ? "; the stand-in was linked: the wrapper is tested, NVIDIA's denoisers are not" : "", out.c_str());
    return failures ? 1 : 0;
}
#endif

#include "rt_test_combined.inl"   // own denoiser against NRD on the merged code, jittered and bump-mapped (rt_test -combined): CombinedTable
#include "rt_test_transmit.inl"   // light through thin things (rt_test -transmit [-nrd]): TransmitTests
#include "rt_test_contact.inl"   // contact shadows (rt_test -contact): ContactTests

#ifndef RT_TEST_NO_MAIN   // (lights_test.cpp includes this file for its helpers)
#ifdef F4RHI_RAYREGEN
#include "rt_test_rayregen.inl"   // AMD's Ray Regeneration in the denoisers' place (rt_test -rayregen; test\build_rayregen.ps1): RayRegenTests
#else
static int RayRegenTests(const Camera&, const std::string&) { printf("FAILED: this rt_test.exe was built without Ray Regeneration (rhi\\rt\\test\\build_rayregen.ps1)\n"); return 2; }
#endif
#include "restir_test.inl"   // ReSTIR GI against the old indirect pass (RestirInit, RestirMaterials, RestirTests, RestirTiming)
#include "bounce_test.inl"   // the radiance cache: every bounce, on screen or not (BounceInit, BounceTests, BounceTiming)

int main(int argc, char** argv)
{ setvbuf(stdout, nullptr, _IONBF, 0);
    std::string out = ".local\\rt_test"; bool timeOnly = false, nrdOnly = false, scaleOnly = false, combinedOnly = false, transmitOnly = false, contactOnly = false, rayOnly = false; UINT sw = 0, sh = 0, iw = 0, ih = 0;
    for (int i = 1; i < argc; ++i) { if (!strcmp(argv[i], "-time")) timeOnly = true; else if (!strcmp(argv[i], "-nrd")) nrdOnly = true; else if (!strcmp(argv[i], "-rayregen")) rayOnly = true; else if (!strcmp(argv[i], "-scale")) scaleOnly = true; else if (!strcmp(argv[i], "-combined")) combinedOnly = true; else if (!strcmp(argv[i], "-jitter")) jitterWanted = true; else if (!strcmp(argv[i], "-transmit")) transmitOnly = true; else if (!strcmp(argv[i], "-contact")) contactOnly = true;
        else if (!strcmp(argv[i], "-flags") && i + 1 < argc) gExtraFlags = (UINT)strtoul(argv[++i], nullptr, 0); else if (!strcmp(argv[i], "-skipflat")) passes.settings.atrousSkipFlat = true; else if (!strcmp(argv[i], "-bump") && i + 1 < argc) gBump = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "-render") && i + 2 < argc) { RW = (UINT)atoi(argv[i + 1]); RH = (UINT)atoi(argv[i + 2]); i += 2; } else if (!strcmp(argv[i], "-size") && i + 2 < argc) { sw = (UINT)atoi(argv[i + 1]); sh = (UINT)atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "-inside") && i + 2 < argc) { iw = (UINT)atoi(argv[i + 1]); ih = (UINT)atoi(argv[i + 2]); i += 2; } else out = argv[i]; }
    if (sw && sh) { W = sw; H = sh; }
    if (iw && ih) { RW = W; RH = H; W = iw; H = ih; }   // -size a b -inside c d: a x b rendered into c x d targets (the same as -size c d -render a b)
    if (!RW || RW > W || !RH || RH > H) { RW = W; RH = H; }
    CreateDirectoryA(".local", nullptr); CreateDirectoryA(out.c_str(), nullptr); out += "\\";    setvbuf(stdout, nullptr, _IONBF, 0);
    {   // the adapter whose name contains "NVIDIA"
        ComPtr<IDXGIFactory6> factory; Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "DXGI factory"); ComPtr<IDXGIAdapter1> adapter, pick;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) { DXGI_ADAPTER_DESC1 d; adapter->GetDesc1(&d); if (wcsstr(d.Description, getenv("RT_WARP") ? L"Microsoft Basic Render" : TestAdapter())) { pick = adapter; printf("adapter: %ls\n", d.Description); break; } }   // (RT_WARP=1: the software adapter, for when the graphics card is taken; small sizes only)
        if (!pick) { printf("FAILED: no adapter named NVIDIA\n"); return 2; }
        Check(D3D12CreateDevice(pick.Get(), D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&dev)), "device"); if (rayOnly) statewatch::Watch(dev.Get());
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {}; dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5);
        if (o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) { printf("FAILED: no inline ray tracing (tier %d)\n", (int)o5.RaytracingTier); return 2; }
        D3D12_COMMAND_QUEUE_DESC q = {}; Check(dev->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)), "queue");
        Check(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)), "allocator");
        Check(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list)), "list"); if (rayOnly) statewatch::Watch(list.Get());
        Check(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence"); fenceEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    }
    MakeTargets();
    RestirInit(); BounceInit();
    BuildScene();
    ComPtr<ID3D12Resource> cardTex, floorTex;
    {   // the card: straw-coloured with round holes on a 4 x 4 grid; the floor: a soft checker
        const UINT S = 64; std::vector<unsigned char> card(S * S * 4), floor(S * S * 4); long holes = 0;
        for (UINT y = 0; y < S; ++y) for (UINT x = 0; x < S; ++x) { float cx = (x % 16) - 7.5f, cy = (y % 16) - 7.5f; bool hole = cx * cx + cy * cy < 5.5f * 5.5f; holes += hole;
            unsigned char* c = &card[(y * S + x) * 4]; c[0] = 190; c[1] = 170; c[2] = 120; c[3] = hole ? 0 : 255;
            unsigned char* f = &floor[(y * S + x) * 4]; unsigned char v = ((x / 8 + y / 8) & 1) ? 190 : 150; f[0] = f[1] = f[2] = v; f[3] = 255; }
        cardHoles = (float)holes / (S * S);
        cardTex = MakeTexture(card, S); floorTex = MakeTexture(floor, S); Run();
        gMat[0] = cardTex; gMat[1] = floorTex;
        // texture 3: red and white stripes (the interior's left wall); texture 2: the colour table, one texel a texture
        // holding its mean colour (the mean of the linear values, stored gamma-encoded like the textures themselves)
        std::vector<unsigned char> stripes(S * S * 4), table(256 * 256 * 4, 0); double mean[2][3] = {};
        for (UINT y = 0; y < S; ++y) for (UINT x = 0; x < S; ++x) { unsigned char* c = &stripes[(y * S + x) * 4]; bool red = (x / 8) & 1; c[0] = red ? 200 : 225; c[1] = red ? 30 : 120; c[2] = red ? 25 : 105; c[3] = 255;
            for (int k = 0; k < 3; ++k) { mean[0][k] += std::pow(floor[(y * S + x) * 4 + k] / 255.0, 2.2); mean[1][k] += std::pow(c[k] / 255.0, 2.2); } }
        for (int t = 0; t < 2; ++t) { for (int k = 0; k < 3; ++k) table[t * 4 + k] = (unsigned char)(std::pow(mean[t][k] / (S * S), 1 / 2.2) * 255 + 0.5); table[t * 4 + 3] = 255; }
        table[2 * 4] = table[2 * 4 + 1] = table[2 * 4 + 2] = 186; table[2 * 4 + 3] = 255;   // the glowing box's glow map: 0.5 once linear
        static ComPtr<ID3D12Resource> stripeTex, tableTex; stripeTex = MakeTexture(stripes, S); tableTex = MakeTexture(table, 256); Run();
        gMat[2] = tableTex; gMat[3] = stripeTex; for (UINT i = 0; i < 4; ++i) passes.SetMaterialTexture(i, gMat[i].Get());
        RestirMaterials(cardTex.Get(), floorTex.Get(), tableTex.Get(), stripeTex.Get());
    }
    Camera cam; cam.eye = { 0, -700, 380 }; cam.target = { 0, 0, 110 }; cam.Update();
    {   // what f4rhi will do to get the eye from the matrix it has: the third column of clipToWorld over its last component
        const double* m = cam.clipToWorld; V3 e = { (float)(m[2] / m[14]), (float)(m[6] / m[14]), (float)(m[10] / m[14]) }; V3 d = e - cam.eye;
        Expect(Dot(d, d) < 0.01f, "the eye can be read from clipToWorld (third column over its last component): %.2f %.2f %.2f", e.x, e.y, e.z); }
    if (rayOnly) return RayRegenTests(cam, out);
    if (transmitOnly) return TransmitTests(out, nrdOnly);
    if (contactOnly) return ContactTests(out);
    if (scaleOnly) return ScaleTests(out);
    if (combinedOnly) return CombinedTable(out);
    if (getenv("RT_RESTIR_NRD")) { RestirNrdTable(cam); printf("\n%s (%d failed)\n", failures ? "FAILED" : "ALL PASSED", failures); return failures ? 1 : 0; }   // ReSTIR GI with its own denoiser and with NRD (a table; restir_test.inl)
    if (timeOnly) { if (!getenv("RT_BOUNCE_ONLY")) { Timing(cam); RestirTiming(cam); } BounceTiming(); return failures ? 1 : 0; }
    if (getenv("RT_BOUNCE_ONLY")) { BounceTests(out); printf("\n%s (%d failed)\n", failures ? "FAILED" : "ALL PASSED", failures); return failures ? 1 : 0; }   // (for working on that part alone)
    if (getenv("RT_RESTIR_ONLY")) { RestirTests(cam, out); printf("\n%s (%d failed)\n", failures ? "FAILED" : "ALL PASSED", failures); return failures ? 1 : 0; }   // (for working on that part alone)
    if (nrdOnly) return NrdCompare(cam, out);
    printf("scene: %zu objects; %ux%u; sun angular radius %.2f degrees; card holes %.1f %% of its area\n\n", objects.size(), W, H, kSunRadius * 180 / kPi, cardHoles * 100);

    // ---- 1. sun shadows: reference, one ray, denoised -----------------------------------------------------------------
    Opt o; Img shadowRef, giRef, depth;
    { Opt r = o; r.denoise = false; r.shadowSpp = 64; r.gi = false; for (int i = 0; i < 4; ++i) { Frame(cam, cam, r); Accumulate(shadowRef, ReadBack(passes.ShadowResult())); } Scale(shadowRef, 0.25f); }
    depth = ReadBack(gDepth.Get());
    SavePng(out + "shadow_reference_256spp.png", shadowRef, 2);
    Img shadowRaw; { Opt r = o; r.denoise = false; r.gi = false; Frame(cam, cam, r); shadowRaw = ReadBack(passes.ShadowResult()); SavePng(out + "shadow_1spp_raw.png", shadowRaw, 2); }
    Img shadowDen, shadowPrev, giDen, giDenFull, final; passes.ResetHistory();
    printf("sun shadows, still camera (mean absolute difference from the 256-ray reference; penumbra = reference between 0.02 and 0.98):\n");
    { Err e = ShadowError(shadowRaw, shadowRef, depth); printf("        1 ray, no denoiser      all %.4f  penumbra %.4f (%ld pixels)\n", e.mae, e.maePen, e.nPen); }
    double rawPen = ShadowError(shadowRaw, shadowRef, depth).maePen;
    for (int i = 1; i <= 64; ++i) { Frame(cam, cam, o);
        if (i == 1 || i == 4 || i == 8 || i == 16 || i == 32 || i == 63 || i == 64) { shadowPrev = shadowDen; shadowDen = ReadBack(passes.ShadowResult()); Err e = ShadowError(shadowDen, shadowRef, depth);
            printf("        denoised, frame %-2d      all %.4f  penumbra %.4f\n", i, e.mae, e.maePen); if (i == 1) SavePng(out + "shadow_denoised_frame1.png", shadowDen, 2); } }
    giDen = ReadBack(passes.GiHalf()); giDenFull = ReadBack(passes.GiResult()); final = ReadBack(gFinal.Get());
    SavePng(out + "shadow_denoised.png", shadowDen, 2); SavePng(out + "final.png", final, 2, 0.4f);
    { Err e = ShadowError(shadowDen, shadowRef, depth), f = ShadowError(shadowDen, shadowPrev, depth);
      Expect(e.mae < 0.006 && e.maePen < 0.05, "denoised shadows converge to the reference: all %.4f (< 0.006), penumbra %.4f (< 0.05; raw one-ray %.4f)", e.mae, e.maePen, rawPen);
      Expect(f.mae < 0.002, "denoised shadows are steady from one frame to the next: mean change %.5f (< 0.002), in penumbras %.4f", f.mae, f.maePen); }

    // ---- 2. the penumbra widens with distance from the occluder -------------------------------------------------------
    printf("\npenumbra of the bar's shadow on the floor (width from 10 %% to 90 %% lit, scene units):\n");
    { const float ts[4] = { 0.2f, 0.45f, 0.7f, 0.92f }; float wr[4], wd[4], th[4]; bool grows = true, byTheory = true, denoisedNear = true;
      for (int i = 0; i < 4; ++i) { Station st = BarStation(ts[i], { 0, 0, 0 }); th[i] = st.theory; wr[i] = EdgeWidth(shadowRef, depth, cam, st); wd[i] = EdgeWidth(shadowDen, depth, cam, st);
          float height = kBar0.z + (kBar1.z - kBar0.z) * ts[i];
          printf("        bar %3.0f units up (%.0f from the floor along the ray): theory %.2f  reference %.2f  denoised %.2f\n", height, height / kToSun.z, th[i], wr[i], wd[i]);
          if (i && !(wr[i] > wr[i - 1] && wd[i] > wd[i - 1])) grows = false;
          if (wr[i] < 0 || std::fabs(wr[i] - th[i]) > 0.3f * th[i] + 0.5f) byTheory = false;
          if (wd[i] < 0 || std::fabs(wd[i] - wr[i]) > 0.35f * wr[i] + 0.75f) denoisedNear = false; }
      Expect(grows, "the penumbra widens with the distance to the occluder (reference and denoised)");
      Expect(byTheory, "reference penumbra widths are within 30 %% + 0.5 of the sun-disc geometry");
      Expect(denoisedNear, "denoised penumbra widths are within 35 %% + 0.75 of the reference's"); }

    // ---- 3. cut-out card and glass pane -------------------------------------------------------------------------------
    printf("\ntransparency:\n");
    { // is the floor point p in the shadow of the pane (its lower part up to `top`), `margin` in from the edges?
      auto behind = [](V3 p, const Pane& pane, float top, float margin, float* uv = nullptr) { V3 n = Cross(pane.u, { 0, 0, 1 }); float s = Dot(pane.o - p, n) / Dot(kToSun, n); if (s <= 0) return false;
          V3 q = p + kToSun * s; float u = Dot(q - pane.o, pane.u); if (uv) { uv[0] = u / pane.lu; uv[1] = q.z / pane.lz; } return u > margin && u < pane.lu - margin && q.z > margin && q.z < top - margin; };
      double m[3], d[3]; long n = 0;
      // the card: over the visible part of its shadow, as much light as the texture's holes let through there (worked out here from the texture, as a hard shadow)
      double holes = 0; FloorMean(shadowRef, depth, cam, [&](V3 p) { float uv[2]; if (!behind(p, kCard, kCard.lz, 10, uv)) return false;
          float cx = std::fmod(std::floor(uv[0] * 0.999f * 64), 16.0f) - 7.5f, cy = std::fmod(std::floor(uv[1] * 0.999f * 64), 16.0f) - 7.5f; holes += cx * cx + cy * cy < 5.5f * 5.5f; return true; }, m, &n);
      FloorMean(shadowDen, depth, cam, [&](V3 p) { return behind(p, kCard, kCard.lz, 10); }, d); holes /= n ? n : 1;
      Expect(n > 5000 && std::fabs(m[1] - holes) < 0.03 && std::fabs(d[1] - holes) < 0.03, "the card's shadow lets through what its texture's holes do: reference %.3f, denoised %.3f, from the texture %.3f (%ld pixels; the whole card is %.3f holes)", m[1], d[1], holes, n, cardHoles);
      // and the holes are still holes after denoising: the denoised shadow of the card keeps most of the reference's contrast
      { double sr = 0, sd = 0, mr = 0, md = 0; long k = 0;
        for (int y = 0; y < (int)H; ++y) for (int x = 0; x < (int)W; ++x) { float z = depth.at(x, y)[0]; if (z >= 0.99999f) continue; V3 p = cam.Unproject(x + 0.5f, y + 0.5f, z); if (std::fabs(p.z) > 0.5f || !behind(p, kCard, 45, 8)) continue;
            float a = shadowRef.at(x, y)[1], b = shadowDen.at(x, y)[1]; mr += a; md += b; sr += a * a; sd += b * b; ++k; }
        mr /= k; md /= k; double cr = std::sqrt(sr / k - mr * mr), cd = std::sqrt(sd / k - md * md);
        Expect(cr > 0.2 && cd > 0.75 * cr, "near the card the holes stay visible in its shadow: spread of the shadow value, reference %.3f, denoised %.3f (> 75 %% of it)", cr, cd); }
      FloorMean(shadowRef, depth, cam, [&](V3 p) { return behind(p, kGlass, kGlass.lz, 16) && p.x > -290; }, m, &n);
      FloorMean(shadowDen, depth, cam, [&](V3 p) { return behind(p, kGlass, kGlass.lz, 16) && p.x > -290; }, d);
      bool ok = n > 5000; for (int k = 0; k < 3; ++k) if (std::fabs(m[k] - kGlassTint[k]) > 0.02 || std::fabs(d[k] - kGlassTint[k]) > 0.02) ok = false;
      Expect(ok, "the glass pane's shadow has the glass's colour: reference %.3f %.3f %.3f, denoised %.3f %.3f %.3f, tint %.2f %.2f %.2f (%ld pixels)", m[0], m[1], m[2], d[0], d[1], d[2], kGlassTint[0], kGlassTint[1], kGlassTint[2], n); }

    // ---- 4. indirect light: reference, one ray, denoised --------------------------------------------------------------
    printf("\nindirect light, one bounce, half resolution (sum of absolute luma differences over the sum of the reference):\n");
    { Opt r = o; r.denoise = false; r.giSpp = 32; for (int i = 0; i < 8; ++i) { Frame(cam, cam, r); Accumulate(giRef, ReadBack(passes.GiHalf())); } Scale(giRef, 0.125f); }
    SavePng(out + "gi_reference_256spp.png", giRef, 1, 2); SavePng(out + "gi_denoised.png", giDen, 1, 2); SavePng(out + "gi_denoised_upsampled.png", giDenFull, 2, 2);
    Img giRaw; { Opt r = o; r.denoise = false; Frame(cam, cam, r); giRaw = ReadBack(passes.GiHalf()); SavePng(out + "gi_1spp_raw.png", giRaw, 1, 2); }
    { double eRaw = RelError(giRaw, giRef), eDen = RelError(giDen, giRef);
      Img half; half.w = giRef.w; half.h = giRef.h; half.p.resize(giRef.p.size()); for (int y = 0; y < half.h; ++y) for (int x = 0; x < half.w; ++x) memcpy(half.at(x, y), giDenFull.at(x * 2, y * 2), 16);
      double eUp = RelError(half, giRef);
      printf("        1 ray, no denoiser %.4f; denoised (64 frames) %.4f; denoised and upsampled, at the traced pixels %.4f\n", eRaw, eDen, eUp);
      Expect(eDen < 0.05 && eUp < 0.05, "denoised indirect light converges to the 256-ray reference: %.4f, upsampled %.4f (< 0.05; raw one-ray %.4f)", eDen, eUp, eRaw); }
    {   // colour from the walls: the floor by the red wall gets redder light than the middle of the floor, the floor by the green wall greener
        auto strip = [](float x0, float x1) { return [=](V3 p) { return p.x > x0 && p.x < x1 && p.y > -140 && p.y < -60; }; };
        double red[3], mid[3], green[3], redD[3], midD[3], greenD[3];
        FloorMean(giRef, depth, cam, strip(-290, -230), red); FloorMean(giRef, depth, cam, strip(-30, 30), mid); FloorMean(giRef, depth, cam, strip(230, 290), green);
        FloorMean(giDen, depth, cam, strip(-290, -230), redD); FloorMean(giDen, depth, cam, strip(-30, 30), midD); FloorMean(giDen, depth, cam, strip(230, 290), greenD);
        printf("        floor by the red wall   reference %.3f %.3f %.3f   denoised %.3f %.3f %.3f\n", red[0], red[1], red[2], redD[0], redD[1], redD[2]);
        printf("        middle of the floor     reference %.3f %.3f %.3f   denoised %.3f %.3f %.3f\n", mid[0], mid[1], mid[2], midD[0], midD[1], midD[2]);
        printf("        floor by the green wall reference %.3f %.3f %.3f   denoised %.3f %.3f %.3f\n", green[0], green[1], green[2], greenD[0], greenD[1], greenD[2]);
        double rr = (red[0] / red[1]) / (mid[0] / mid[1]), rd = (redD[0] / redD[1]) / (midD[0] / midD[1]), gr = (green[1] / green[0]) / (mid[1] / mid[0]), gd = (greenD[1] / greenD[0]) / (midD[1] / midD[0]);
        Expect(rr > 1.15 && rd > 1.15, "colour bleeds from the sunlit red wall: red/green of the light is %.2fx the mid-floor's (reference), %.2fx (denoised); > 1.15", rr, rd);
        Expect(gr > 1.02 && gd > 1.02, "colour bleeds from the green wall (lit by sky and bounce only): green/red is %.3fx the mid-floor's (reference), %.3fx (denoised); > 1.02", gr, gd);
        // F4RHI_GI_COLOUR=0 (pad2 = 1): as bright, but with the hue of the ambient alone, wherever on the floor (kept: the lamp's and the glowing box's colour, not near here)
        Img own; { Opt q = o; q.denoise = false; q.giSpp = 32; q.bounceGrey = 1; for (int i = 0; i < 4; ++i) { Frame(cam, cam, q); Accumulate(own, ReadBack(passes.GiHalf())); } Scale(own, 0.25f); }
        double r0[3], m0[3]; FloorMean(own, depth, cam, strip(-290, -230), r0); FloorMean(own, depth, cam, strip(-30, 30), m0);
        auto lum3 = [](const double* p) { return 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]; };
        printf("        with F4RHI_GI_COLOUR=0  by the red wall %.3f %.3f %.3f, middle %.3f %.3f %.3f\n", r0[0], r0[1], r0[2], m0[0], m0[1], m0[2]);
        const double skyRg = 0.33 / 0.416;   // red / green of the ambient from 45 degrees up; it is 0.78 from the horizon and 0.80 from the zenith
        Expect(std::fabs(r0[0] / r0[1] / skyRg - 1) < 0.05 && std::fabs(m0[0] / m0[1] / skyRg - 1) < 0.05, "F4RHI_GI_COLOUR=0: bounced sunlight has the ambient's hue, by the red wall too: red/green %.3f and %.3f, the ambient's %.3f (it is %.3f and %.3f at 100)", r0[0] / r0[1], m0[0] / m0[1], skyRg, red[0] / red[1], mid[0] / mid[1]);
        Expect(std::fabs(lum3(r0) / lum3(red) - 1) < 0.08 && std::fabs(lum3(m0) / lum3(mid) - 1) < 0.08, "and is as bright: luminance %.3fx by the red wall, %.3fx in the middle", lum3(r0) / lum3(red), lum3(m0) / lum3(mid));
    }
    {   // a local light reaches hits
        Opt r = o; r.denoise = false; r.giSpp = 32; r.lights = 1; Frame(cam, cam, r); Img lit = ReadBack(passes.GiHalf()); SavePng(out + "gi_with_lamp_32spp.png", lit, 1, 2);
        auto back = [](V3 p) { return p.y > 100 && p.y < 280 && p.x > -250 && p.x < 0; }; double a[3], b[3]; FloorMean(giRef, depth, cam, back, a); FloorMean(lit, depth, cam, back, b);
        Expect(b[0] > a[0] * 1.1, "a local light adds bounced light under the roof: red %.3f -> %.3f with the lamp", a[0], b[0]); }

    // ---- 5. energy: further bounces add light but never more than went in ---------------------------------------------
    printf("\nenergy:\n");
    { Opt r = o; r.flags |= rtp::FLAG_FEEDBACK; passes.ResetHistory(); double mean[5] = {}; const int at[5] = { 1, 20, 60, 120, 160 }; Img multi;
      for (int i = 1, k = 0; i <= 160; ++i) { Frame(cam, cam, r); if (i == at[k]) { multi = ReadBack(passes.GiHalf()); double s = 0; long n = 0; for (int y = 0; y < multi.h; ++y) for (int x = 0; x < multi.w; ++x) if (depth.at(x * 2, y * 2)[0] < 0.99999f) { s += Lum(multi.at(x, y)); ++n; } mean[k++] = s / n; } }
      double single = 0; { long n = 0; for (int y = 0; y < giRef.h; ++y) for (int x = 0; x < giRef.w; ++x) if (depth.at(x * 2, y * 2)[0] < 0.99999f) { single += Lum(giRef.at(x, y)); ++n; } single /= n; }
      printf("        mean indirect light: one bounce %.4f; with feedback after 1, 20, 60, 120, 160 frames: %.4f %.4f %.4f %.4f %.4f\n", single, mean[0], mean[1], mean[2], mean[3], mean[4]);
      SavePng(out + "gi_multibounce.png", multi, 1, 2); SavePng(out + "final_multibounce.png", ReadBack(gFinal.Get()), 2, 0.4f);
      double ratio = mean[4] / single;   // the brightest surface (the floor's light squares, 190/255) reflects 0.745: the series of bounces is bounded by 1 / (1 - 0.745)
      Expect(ratio > 1.0 && ratio < 1 / (1 - 0.745), "further bounces add light, within the bound of the brightest surface: %.3fx one bounce (1 < x < %.2f)", ratio, 1 / (1 - 0.745));
      Expect(std::fabs(mean[4] - mean[3]) < 0.01 * mean[4], "and settle: %.2f %% change between frames 120 and 160 (< 1 %%)", 100 * std::fabs(mean[4] - mean[3]) / mean[4]); }
    {   // the furnace: every surface reflects 80 %, nothing glows, no sun, the sky is 1 in every direction: no point may receive more than 1
        std::vector<rtp::Instance> saved(objects.size()); memcpy(saved.data(), instAt, saved.size() * sizeof(rtp::Instance));
        for (size_t i = 0; i < objects.size(); ++i) { rtp::Instance x = saved[i]; if (!(x.flags & (rtp::INST_CUTOUT | rtp::INST_GLASS))) x.tex = ~0u; x.albedo[0] = x.albedo[1] = x.albedo[2] = 0.8f; x.emissive[0] = x.emissive[1] = x.emissive[2] = 0; memcpy(&instAt[i], &x, sizeof x); }
        Opt r = o; r.furnace = true; r.flags |= rtp::FLAG_FEEDBACK; passes.ResetHistory(); for (int i = 0; i < 120; ++i) Frame(cam, cam, r);
        Img f = ReadBack(passes.GiHalf()); double s = 0, mx = 0, mn = 1e9; long n = 0;
        for (int y = 0; y < f.h; ++y) for (int x = 0; x < f.w; ++x) if (depth.at(x * 2, y * 2)[0] < 0.99999f) { double l = Lum(f.at(x, y)); s += l; mx = std::max(mx, l); mn = std::min(mn, l); ++n; }
        SavePng(out + "gi_furnace.png", f, 1, 1);
        Opt r1 = r; r1.flags &= ~rtp::FLAG_FEEDBACK; passes.ResetHistory(); for (int i = 0; i < 48; ++i) Frame(cam, cam, r1);
        Img f1 = ReadBack(passes.GiHalf()); double s1 = 0; for (int y = 0; y < f1.h; ++y) for (int x = 0; x < f1.w; ++x) if (depth.at(x * 2, y * 2)[0] < 0.99999f) s1 += Lum(f1.at(x, y));
        printf("        furnace (white sky 1, all surfaces 0.8): one bounce mean %.4f; many bounces mean %.4f, min %.4f, max %.4f\n", s1 / n, s / n, mn, mx);
        Expect(mx <= 1.005 && s / n > s1 / n && s / n < 1, "in the furnace no pixel receives more than the sky gives (max %.4f <= 1) and bounces only add (%.4f > %.4f)", mx, s / n, s1 / n);
        memcpy(instAt, saved.data(), saved.size() * sizeof(rtp::Instance));
    }

    // ---- 6. a moving camera: the history follows the motion vectors ---------------------------------------------------
    printf("\nmoving camera (2 units sideways and 1 forward a frame, 24 frames):\n");
    { Camera c0 = cam, c1 = cam; passes.ResetHistory(); Opt r = o; r.gi = false;
      for (int i = 0; i < 24; ++i) { c1 = c0; c0.eye = c0.eye + V3{ 2, 1, 0 }; c0.target = c0.target + V3{ 2, 1, 0 }; c0.Update(); if (!i) c1 = c0; Frame(c0, c1, r); }
      Img moved = ReadBack(passes.ShadowResult()); Img d2 = ReadBack(gDepth.Get());
      passes.ResetHistory(); Frame(c0, c0, r); Img fresh = ReadBack(passes.ShadowResult());   // the same view with no history: what a failed reprojection would give
      Img ref; { Opt q = r; q.denoise = false; q.shadowSpp = 64; for (int i = 0; i < 4; ++i) { Frame(c0, c0, q); Accumulate(ref, ReadBack(passes.ShadowResult())); } Scale(ref, 0.25f); }
      Err a = ShadowError(moved, ref, d2), b = ShadowError(fresh, ref, d2); SavePng(out + "shadow_moving_camera.png", moved, 2);
      printf("        after the move: all %.4f, penumbra %.4f; same view without history: all %.4f, penumbra %.4f\n", a.mae, a.maePen, b.mae, b.maePen);
      Expect(a.maePen < 0.06 && a.maePen < 0.75 * b.maePen, "history survives camera motion: penumbra error %.4f (< 0.06 and < 75 %% of the no-history %.4f)", a.maePen, b.maePen); }

    // ---- 7. a moved occluder leaves no ghost --------------------------------------------------------------------------
    printf("\nmoved occluder (the bar jumps 70 units; the floor does not move, so only the light changes):\n");
    { V3 shift = { 0, 70, 0 }; Opt r = o; r.gi = false; passes.ResetHistory(); for (int i = 0; i < 32; ++i) Frame(cam, cam, r);
      Opt m = r; m.barShift = shift; Img ref; { Opt q = m; q.denoise = false; q.shadowSpp = 64; for (int i = 0; i < 4; ++i) { Frame(cam, cam, q); Accumulate(ref, ReadBack(passes.ShadowResult())); } Scale(ref, 0.25f); }
      double ghost[3] = {}, late[3] = {}, ghostOff[3] = {}, lateOff[3] = {}; const int at[3] = { 1, 3, 8 };
      for (int off = 1; off >= 0; --off) {   // first with the history clamp off (what plain accumulation does), then as shipped
      passes.settings.shadowClamp = off ? 0.0f : 1.0f;
      passes.ResetHistory(); for (int i = 0; i < 32; ++i) Frame(cam, cam, r);   // settle on the old place
      for (int i = 1, k = 0; i <= 8; ++i) { Frame(cam, cam, m); if (i != at[k]) continue; Img s = ReadBack(passes.ShadowResult()); if (i == 1) SavePng(out + (off ? "shadow_after_occluder_jump_frame1_no_clamp.png" : "shadow_after_occluder_jump_frame1.png"), s, 2);
          double g = 0, l = 0; long ng = 0, nl = 0;   // ghost: darkness left where the shadow was; late: light left where the shadow now is
          for (int y = 0; y < (int)H; ++y) for (int x = 0; x < (int)W; ++x) { float was = shadowRef.at(x, y)[1], now = ref.at(x, y)[1], v = s.at(x, y)[1];
              if (was < 0.05f && now > 0.95f) { g += now - v; ++ng; } if (was > 0.95f && now < 0.05f) { l += v - now; ++nl; } }
          (off ? ghostOff : ghost)[k] = g / ng; (off ? lateOff : late)[k] = l / nl; ++k; }
      }
      printf("        history clamp off: darkness left where the shadow was, after 1, 3, 8 frames: %.4f %.4f %.4f; light left where it now is: %.4f %.4f %.4f\n", ghostOff[0], ghostOff[1], ghostOff[2], lateOff[0], lateOff[1], lateOff[2]);
      printf("        history clamp on:  darkness left where the shadow was, after 1, 3, 8 frames: %.4f %.4f %.4f; light left where it now is: %.4f %.4f %.4f\n", ghost[0], ghost[1], ghost[2], late[0], late[1], late[2]);
      Expect(ghostOff[0] > 5 * ghost[0], "the history clamp is what removes it: %.3f left after one frame without the clamp, %.3f with", ghostOff[0], ghost[0]);
      Expect(ghost[0] < 0.1 && late[0] < 0.1 && ghost[2] < 0.02 && late[2] < 0.02, "no ghost of a moved shadow: under 0.1 after one frame and under 0.02 after eight"); }

    // ---- 8. things that move by themselves keep their history -------------------------------------------------------
    printf("\nmoving object (the bar moves 9 units a frame toward the camera and 1.5 sideways, 16 frames):\n");
    { double len[2] = {}; long count = 0;
      for (int still = 0; still < 2; ++still) {
          Opt r = o; if (still) r.flags |= rtp::FLAG_STATIC_HISTORY; passes.ResetHistory(); V3 shift = { 0, 100, 0 }; r.barShift = r.barWas = shift;
          for (int i = 0; i < 8; ++i) Frame(cam, cam, r);
          for (int i = 0; i < 16; ++i) { r.barWas = shift; shift = shift + V3{ 1.5f, -9, 0 }; r.barShift = shift; Frame(cam, cam, r); }
          Img h = ReadBack(passes.GiHistory()), d2 = ReadBack(gDepth.Get()); double sum = 0; long n = 0; V3 a = kBar0 + shift, b = kBar1 + shift, ab = b - a;
          for (int y = 0; y < h.h; ++y) for (int x = 0; x < h.w; ++x) { float z = d2.at(x * 2, y * 2)[0]; if (z >= 0.99999f) continue; V3 p = cam.Unproject(x * 2 + 0.5f, y * 2 + 0.5f, z);
              float t = Dot(p - a, ab) / Dot(ab, ab); if (t < 0.05f || t > 0.95f) continue; V3 off = p - (a + ab * t); if (Dot(off, off) > 1.6f * 1.6f * kBarHalf * kBarHalf) continue; sum += h.at(x, y)[3]; ++n; }
          len[still] = n ? sum / n : 0; count = n; }
      printf("        frames of history on the bar's pixels (%ld): %.1f; with the test that assumes a still world: %.1f\n", count, len[0], len[1]);
      Expect(count > 500 && len[0] > 8 && len[0] > 1.5 * len[1], "a moving object keeps its accumulated light: %.1f frames of history against %.1f with the still-world test (> 8 and > 1.5x)", len[0], len[1]); }

    // ---- 8b. sun shafts without a shadow map (rt_godrays.hlsli; docs\port\main_thread_cost.md 9.9) ---------------------
    printf("\nsun shafts: 8 samples a ray on a quarter of the pixels, filtered; against 256 samples on every pixel and against the geometry\n");
    { auto shafts = [&](const Camera& c, V3 sun, bool reference) { Opt r = o; r.gi = false; r.denoise = false; r.toSun = sun; r.godSteps = reference ? 256 : 8; r.godReference = reference; Frame(c, c, r); return ReadBack(gGodOut.Get()); };
      // what GodRayScatter gives for a ray wholly in the sun (the test shader's medium: the game's defaults; 0.01428 m a unit; the sun's colour 3, 2.8, 2.5)
      auto full = [](float cosA, float units, double out[3]) { const double air[3] = { 0.60e-4, 1.52e-4, 3.31e-4 }, fwd = 2e-4, back = 1e-4, g = 0.75, sun[3] = { 3.0, 2.8, 2.5 }, len = units * 0.01428;
          double hg = (1 - g * g) / (4 * 3.14159265358979 * std::pow(1 + g * g - 2 * g * cosA, 1.5)), iso = 1 / (4 * 3.14159265358979), ray = 3 / (16 * 3.14159265358979) * (1 + cosA * cosA);
          for (int k = 0; k < 3; ++k) { double s = air[k] + fwd + back; out[k] = sun[k] * (air[k] * ray + fwd * hg + back * iso) * (1 - std::exp(-s * len)) / s; } };
      auto diff = [](const Img& a, const Img& b) { double s = 0; for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) s += std::fabs(a.at(x, y)[3] - b.at(x, y)[3]); return s / ((double)a.w * a.h); };
      // every pixel: no more light than a ray wholly in the sun would give; returns the largest ratio found
      auto bounded = [&](const Img& a, const Img& dep, const Camera& c, V3 sun) { double worst = 0; for (int y = 0; y < a.h; y += 3) for (int x = 0; x < a.w; x += 3) { float d = dep.at(x, y)[0]; V3 dir = Norm(c.Unproject(x + 0.5f, y + 0.5f, 1.0f) - c.eye);
              float len = 12000; if (d < 0.99999f) { V3 p = c.Unproject(x + 0.5f, y + 0.5f, d) - c.eye; len = std::min(len, std::sqrt(Dot(p, p))); }
              double f[3]; full(Dot(dir, sun), len, f); for (int k = 0; k < 3; ++k) worst = std::max(worst, (double)a.at(x, y)[k] / (f[k] + 1e-9)); } return worst; };

      // (a) a camera under the roof, the sun straight overhead: the roof is between the sun and the whole of every view ray
      Camera in; in.eye = { 270, 60, 120 }; in.target = { 270, 300, 220 }; in.Update();
      Img a = shafts(in, { 0, 0, 1 }, false); Img dIn = ReadBack(gDepth.Get()); double most = 0, light = 0;
      for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) { most = std::max(most, (double)a.at(x, y)[3]); light = std::max(light, (double)Lum(a.at(x, y))); }
      Expect(most == 0 && light == 0, "no shafts where the sun is wholly hidden (under the roof, sun overhead): largest lit share %.4f, largest light %.6f", most, light);

      // (b) the same camera, the sun lowered toward the open side: it comes in under the roof's edge. A point is in the sun when y + z < 450,
      //     so the ray from this eye (y + z = 180) to the back wall at height z is lit over min(1, 270 / (120 + z)) of its length: all of it below z = 150.
      V3 low = Norm({ 0, -1, 1 }); Img b = shafts(in, low, false); SavePng(out + "sunshafts_under_roof.png", b, 2, 3000); Img bRef = shafts(in, low, true);
      double eWall = 0, eEnergy = 0, wallLo = 1, wallHi = 0; long nWall = 0, nFull = 0;
      for (int y = 0; y < b.h; ++y) for (int x = 0; x < b.w; ++x) { float d = dIn.at(x, y)[0]; if (d >= 0.99999f) continue; V3 p = in.Unproject(x + 0.5f, y + 0.5f, d); if (p.x < 250 || p.x > 290) continue;
          if (p.y < 299 || p.z < 8 || p.z > 392) continue;
          { float want = std::min(1.0f, 270 / (120 + p.z)); eWall += std::fabs(b.at(x, y)[3] - want); ++nWall; wallLo = std::min(wallLo, (double)b.at(x, y)[3]); wallHi = std::max(wallHi, (double)b.at(x, y)[3]); }
          if (p.z < 145) { ++nFull; V3 v = p - in.eye; float len = std::sqrt(Dot(v, v)); double f[3]; full(Dot(v * (1 / len), low), len, f);
              for (int k = 0; k < 3; ++k) eEnergy = std::max(eEnergy, std::fabs(b.at(x, y)[k] / f[k] - 1)); } }
      Expect(nWall > 5000 && nFull > 5000 && eWall / nWall < 0.02, "shafts through the gap under the roof's edge match the geometry: mean error of the lit share %.4f on the back wall (< 0.02, %ld pixels)", eWall / std::max(1L, nWall), nWall);
      Expect(wallLo < 0.65 && wallHi > 0.99, "and are shafts: the lit share runs from %.2f (high on the wall, behind the roof's shadow) to %.2f (low on it)", wallLo, wallHi);
      double dB = diff(b, bRef); Expect(dB < 0.01, "8 filtered samples against 256 on every pixel, the view under the roof: mean difference of the lit share %.4f (< 0.01)", dB);
      // F4RHI_GODRAYS_PACK (check P12): the same traced pixels side by side in a quarter of the target; the applied picture must be the same one
      auto shaftsPacked = [&](const Camera& c2, V3 sun) { Opt r = o; r.gi = false; r.denoise = false; r.toSun = sun; r.godSteps = 8; r.godPacked = true; Frame(c2, c2, r); return ReadBack(gGodOut.Get()); };
      auto worstDiff = [](const Img& p, const Img& q, long* differing) { double w = 0; long n = 0; for (int y = 0; y < p.h; ++y) for (int x = 0; x < p.w; ++x) { bool any = false; for (int k = 0; k < 4; ++k) { const double d = std::fabs((double)p.at(x, y)[k] - q.at(x, y)[k]); if (d > 0) any = true; w = std::max(w, d); } n += any; } *differing = n; return w; };
      { Img bPacked = shaftsPacked(in, low); long nDiff = 0; const double w = worstDiff(b, bPacked, &nDiff); SavePng(out + "sunshafts_under_roof_packed.png", bPacked, 2, 3000);
        Expect(w <= 1e-6, "the packed trace gives the same picture, the view under the roof: largest difference of any channel %.3g, pixels that differ %ld of %ld (<= 1e-6)", w, nDiff, (long)b.w * b.h); }
      { Opt r = o; r.gi = false; r.denoise = false; r.toSun = low; r.godSteps = 8; r.godPacked = true; r.godStride = 4; Frame(in, in, r); Img b4 = ReadBack(gGodOut.Get()); SavePng(out + "sunshafts_under_roof_stride4.png", b4, 2, 3000);
        double d2 = diff(b4, b), dR = diff(b4, bRef), lum = 0, lumD = 0, worst = 0; for (int y = 0; y < b.h; ++y) for (int x = 0; x < b.w; ++x) { const double e = std::fabs((double)Lum(b4.at(x, y)) - Lum(b.at(x, y))); lum += Lum(b.at(x, y)); lumD += e; worst = std::max(worst, std::fabs((double)b4.at(x, y)[3] - b.at(x, y)[3])); }
        Expect(dR < 0.01, "one pixel in 16 traced (F4RHI_GODRAYS_STRIDE=4), the view under the roof: mean difference of the lit share %.4f from one in 4, %.4f from 256 samples on every pixel (< 0.01; one in 4 has %.4f); largest %.3f; scattered light differs by %.2f %% of its sum", d2, dR, dB, worst, lum > 0 ? 100 * lumD / lum : 0); }
      Expect(eEnergy < 0.03, "a ray wholly in the sun carries the closed-form light of the medium: largest relative difference %.4f (< 0.03, %ld pixels)", eEnergy, nFull);
      double over = std::max(bounded(b, dIn, in, low), bounded(bRef, dIn, in, low));

      // (c) the test's usual camera outside, the sun overhead: the air under the roof is dark, the air in front of it lit
      Img c = shafts(cam, { 0, 0, 1 }, false); SavePng(out + "sunshafts_outside.png", c, 2, 800); Img dOut = ReadBack(gDepth.Get()); Img cRef = shafts(cam, { 0, 0, 1 }, true);
      double eC = 0; long nC = 0;
      for (int y = 0; y < c.h; ++y) for (int x = 0; x < c.w; ++x) { float d = dOut.at(x, y)[0]; if (d >= 0.99999f) continue; V3 p = cam.Unproject(x + 0.5f, y + 0.5f, d);
          if (std::fabs(p.z) > 0.5f || p.x < -290 || p.x > -240 || p.y < 100 || p.y > 290) continue; eC += std::fabs(c.at(x, y)[3] - 750 / (p.y + 700)); ++nC; }
      Expect(nC > 5000 && eC / nC < 0.02, "seen from outside, a ray that ends under the roof is lit up to the roof's edge: mean error of the lit share %.4f (< 0.02, %ld pixels)", eC / std::max(1L, nC), nC);
      double dC = diff(c, cRef); Expect(dC < 0.01, "8 filtered samples against 256 on every pixel, the view from outside: mean difference of the lit share %.4f (< 0.01)", dC);
      { Img cPacked = shaftsPacked(cam, { 0, 0, 1 }); long nDiff = 0; const double w = worstDiff(c, cPacked, &nDiff); SavePng(out + "sunshafts_outside_packed.png", cPacked, 2, 800);
        Expect(w <= 1e-6, "the packed trace gives the same picture, the view from outside: largest difference of any channel %.3g, pixels that differ %ld of %ld (<= 1e-6)", w, nDiff, (long)c.w * c.h); }
      over = std::max(over, std::max(bounded(c, dOut, cam, { 0, 0, 1 }), bounded(cRef, dOut, cam, { 0, 0, 1 })));
      Expect(over <= 1.02, "no pixel carries more light than a ray wholly in the sun would: largest ratio %.4f (<= 1.02)", over); }

    // ---- 9. surfaces facing away from the sun -----------------------------------------------------------------------
    printf("\nsun on the back of thin things (seen from behind the card):\n");
    { Camera c2; c2.eye = { -150, -50, 200 }; c2.target = { 55, -255, 45 }; c2.Update(); double card[2] = {}, bar[2] = {}; long nc = 0, nb = 0;
      V3 cn = Cross(kCard.u, { 0, 0, 1 }), ab = kBar1 - kBar0;
      for (int on = 0; on < 2; ++on) { Opt r = o; r.gi = false; r.denoise = false; r.shadowSpp = 16; if (on) r.flags |= rtp::FLAG_BACKSUN; Frame(c2, c2, r);
          Img m = ReadBack(passes.ShadowResult()), d2 = ReadBack(gDepth.Get()); if (on) SavePng(out + "shadow_backsun_behind_card.png", m, 2);
          double sc = 0, sb = 0; nc = nb = 0;
          for (int y = 0; y < (int)H; y += 2) for (int x = 0; x < (int)W; x += 2) { float z = d2.at(x, y)[0]; if (z >= 0.99999f) continue; V3 p = c2.Unproject(x + 0.5f, y + 0.5f, z); float v = m.at(x, y)[1];
              V3 rel = p - kCard.o; float u = Dot(rel, kCard.u); if (std::fabs(Dot(rel, cn)) < 0.5f && u > 2 && u < kCard.lu - 2 && p.z > 2 && p.z < kCard.lz - 2) { sc += v; ++nc; }
              float t = Dot(p - kBar0, ab) / Dot(ab, ab); V3 off = p - (kBar0 + ab * t); if (t > 0.05f && t < 0.95f && Dot(off, off) < 1.6f * 1.6f * kBarHalf * kBarHalf) { sb += v; ++nb; } }
          card[on] = nc ? sc / nc : 0; bar[on] = nb ? sb / nb : 0; }
      printf("        sun reaching the card's back (%ld pixels): %.3f without, %.3f with; the solid bar's pixels (%ld): %.3f without, %.3f with\n", nc, card[0], card[1], nb, bar[0], bar[1]);
      Expect(nc > 2000 && card[0] == 0 && card[1] > 0.6, "the back of a thin sheet gets the sun its front gets: %.3f (> 0.6; 0 without the flag)", card[1]);
      Expect(nb > 2000 && std::fabs(bar[1] - bar[0]) < 0.02, "and a solid body still shadows its own far side: %.3f against %.3f", bar[1], bar[0]);
      // a wall made of one sheet (the red one, from outside): its back stays dark, as in the game's shadow map; F4RHI_BACKSUN=2 is the older way
      Camera c3; c3.eye = { -700, -120, 250 }; c3.target = { -300, -120, 250 }; c3.Update(); double wall[2] = {}; long nw = 0;
      for (int old = 0; old < 2; ++old) { Opt r = o; r.gi = false; r.denoise = false; r.shadowSpp = 16; r.flags |= rtp::FLAG_BACKSUN | (old ? rtp::FLAG_BACK_SHEETS : 0); Frame(c3, c3, r);
          Img m = ReadBack(passes.ShadowResult()), d2 = ReadBack(gDepth.Get()); double sw = 0; nw = 0;
          for (int y = 0; y < (int)H; y += 2) for (int x = 0; x < (int)W; x += 2) { float z = d2.at(x, y)[0]; if (z >= 0.99999f) continue; V3 p = c3.Unproject(x + 0.5f, y + 0.5f, z); if (std::fabs(p.x + 300) < 0.5f && p.y > -200 && p.y < -50 && p.z > 200 && p.z < 350) { sw += m.at(x, y)[1]; ++nw; } }
          wall[old] = nw ? sw / nw : -1; }
      Expect(nw > 2000 && wall[0] < 0.002 && wall[1] > 0.9, "the back of a wall made of one sheet gets no sun through it: %.4f (< 0.002; with FLAG_BACK_SHEETS, the older way, %.3f)", wall[0], wall[1]); }

    // ---- 10. the interior -------------------------------------------------------------------------------------------
    printf("\ninterior (closed room, doorway to sunlit ground, a glowing box, a lamp, a brighter lamp behind a thin wall; half resolution):\n");
    {
        Camera in = InteriorCamera(); const V3 centre = { kIx, 0, 150 };
        const rtp::Light lamp = PointLight(kLamp, 500, 5.0f, 4.2f, 3.0f), closet = PointLight(kClosetLamp, 400, 30, 30, 30);
        Opt q; q.scene = 1; q.lights = 2;
        auto Ref = [&](Opt r, UINT spp) { r.denoise = false; r.giSpp = spp; r.flags |= rtp::FLAG_ALL_LIGHTS; Img sum; frameIndex = 1000; for (int i = 0; i < 8; ++i) { Frame(in, in, r); Accumulate(sum, ReadBack(passes.GiHalf())); } Scale(sum, 0.125f); return sum; };
        auto Den = [&](Opt r, int frames) { passes.ResetHistory(); frameIndex = 5000; for (int i = 0; i < frames; ++i) Frame(in, in, r); return ReadBack(passes.GiHalf()); };
        InteriorTextures(true); SetLights({ lamp, closet }, centre);
        Img ref = Ref(q, 32), idepth = ReadBack(gDepth.Get());
        Img raw; { Opt r = q; r.denoise = false; Frame(in, in, r); raw = ReadBack(passes.GiHalf()); }
        Img den = Den(q, 64); Img fin = ReadBack(gFinal.Get()); Img den2; { Opt r = q; r.giSpp = 2; den2 = Den(r, 64); }
        Img den8 = Den(q, 8);
        SavePng(out + "interior_gi_reference_256spp.png", ref, 1, 2); SavePng(out + "interior_gi_1spp_raw.png", raw, 1, 2); SavePng(out + "interior_gi_denoised.png", den, 1, 2); SavePng(out + "interior_final.png", fin, 2, 0.6f);
        double eRaw = RelError(raw, ref), eDen = RelError(den, ref), eDen2 = RelError(den2, ref), eDen8 = RelError(den8, ref);
        printf("        one bounce against the 256-ray reference: 1 ray raw %.4f; denoised after 8 frames %.4f, after 64 frames %.4f; 2 rays, 64 frames %.4f\n", eRaw, eDen8, eDen, eDen2);
        Expect(eDen < 0.08 && eDen2 < 0.08, "interior indirect light converges to the reference: %.4f at 1 ray, %.4f at 2 (< 0.08; raw one-ray %.4f)", eDen, eDen2, eRaw);

        // no light through the thin wall: the same pictures without the closet's lamp must be the same pictures
        SetLights({ lamp }, centre); Opt q1 = q; q1.lights = 1;
        Img refOff = Ref(q1, 32), denOff = Den(q1, 64);
        objects[iThin].on = false; SetLights({ lamp, closet }, centre); Img refOpen = Ref(q, 32); objects[iThin].on = true;   // for scale: what that lamp gives the room with the wall taken away
        double leakRef = RelError(ref, refOff), leakDen = RelError(den, denOff), open = RelError(refOpen, refOff);
        printf("        the closet lamp's light in the room: reference %.5f of the room's light (worst 16x16 block %.5f); denoised %.4f (worst block %.4f); with the thin wall removed it would be %.2f\n", leakRef, WorstBlock(ref, refOff), leakDen, WorstBlock(den, denOff), open);
        Expect(leakRef < 0.002 && WorstBlock(ref, refOff) < 0.01 && open > 0.3, "nothing leaks through the 8-unit wall: %.5f of the room's light with the lamp behind it (< 0.002; worst block %.5f < 0.01), against %.2f without the wall", leakRef, WorstBlock(ref, refOff), open);
        Expect(leakDen < 0.03 && WorstBlock(den, denOff) < 0.06, "nor after sampling one light a hit and denoising (what is left is noise: half the rays near the wall go to the lamp behind it): %.4f (< 0.03), worst block %.4f (< 0.06)", leakDen, WorstBlock(den, denOff));
        { Opt r = q1; r.flags |= rtp::FLAG_BACK_BLACK; Img b = Den(r, 64); double e = RelError(b, denOff);
          Expect(e < 0.02, "treating the backs of one-sided surfaces as dark changes nothing in a sealed scene: %.4f (< 0.02)", e); }

        // colour: one mean colour a texture (the colour table) against the textures themselves
        SetLights({ lamp, closet }, centre); InteriorTextures(false); Img denTable = Den(q, 64), refTable = Ref(q, 32); InteriorTextures(true);
        SavePng(out + "interior_gi_colour_table.png", denTable, 1, 2);
        { auto strip = [](float x0, float x1) { return [=](V3 p) { return p.x > kIx + x0 && p.x < kIx + x1 && p.y > -150 && p.y < 150; }; };
          double a[3], b[3], at[3], bt[3]; long n = 0; FloorMean(ref, idepth, in, strip(-295, -240), a, &n); FloorMean(ref, idepth, in, strip(-60, 60), b); FloorMean(denTable, idepth, in, strip(-295, -240), at); FloorMean(denTable, idepth, in, strip(-60, 60), bt);
          double rr = (a[0] / a[1]) / (b[0] / b[1]), rt = (at[0] / at[1]) / (bt[0] / bt[1]), eT = RelError(denTable, ref), eTr = RelError(refTable, ref);
          printf("        colour table: 256-ray reference with table colours against the one with textures %.4f; denoised with table colours %.4f\n", eTr, eT);
          printf("        floor by the striped wall (%ld pixels): light %.3f %.3f %.3f with textures (reference), %.3f %.3f %.3f with the table (denoised)\n", n, a[0], a[1], a[2], at[0], at[1], at[2]);
          Expect(eTr < 0.03 && eT < 0.09, "mean colours give the light the textures give: references differ by %.4f (< 0.03), denoised table picture from the textured reference %.4f (< 0.09)", eTr, eT);
          Expect(n > 300 && rr > 1.05 && std::fabs(rt / rr - 1) < 0.08, "red bleeds from the striped wall onto the floor the same either way: red/green %.3fx the mid-floor's with textures, %.3fx with the table (> 1.05, within 8 %%)", rr, rt); }

        // many lights: one shadow ray a hit whatever their number
        printf("        lamps   grid          lights a cell (mean, most)   denoised error   1-ray raw error   gi trace ms (1 ray; reference loop)\n");
        { double err[3] = {}, ms[3] = {}; const UINT counts[3] = { 4, 64, 512 };
          double msAll[3] = {};
          for (int k = 0; k < 3; ++k) { UINT n = counts[k]; SetLights(ManyLights(n), centre); Opt r = q; r.lights = n; r.flags &= ~rtp::FLAG_SUN;
              UINT cells = gridConstants.gridDim[0] * gridConstants.gridDim[1] * gridConstants.gridDim[2], most = 0; for (UINT c = 0; c < cells; ++c) most = std::max(most, gridData[c + 1] - gridData[c]);
              Img rf = Ref(r, 8); Img one; { Opt x = r; x.denoise = false; Frame(in, in, x); one = ReadBack(passes.GiHalf()); } Img dn = Den(r, 64); err[k] = RelError(dn, rf);
              if (n == 512) { SavePng(out + "interior_512_lights_reference.png", rf, 1, 2); SavePng(out + "interior_512_lights_denoised.png", dn, 1, 2); SavePng(out + "interior_512_lights_final.png", ReadBack(gFinal.Get()), 2, 0.6f); }
              Time(in, r, 30); ms[k] = passMs["gi trace"]; Opt all = r; all.flags |= rtp::FLAG_ALL_LIGHTS; Time(in, all, 30); msAll[k] = passMs["gi trace"];
              printf("        %-7u %2ux%2ux%2u      %6.1f %5u                 %.4f           %.4f            %.3f; %.3f\n", n, gridConstants.gridDim[0], gridConstants.gridDim[1], gridConstants.gridDim[2], (double)(gridData.size() - cells - 1) / cells, most, err[k], RelError(one, rf), ms[k], passMs["gi trace"]); }
          Expect(err[0] < 0.08 && err[1] < 0.08 && err[2] < 0.08, "with 4, 64 and 512 lamps the denoised light is within 8 %% of the every-light reference: %.4f %.4f %.4f", err[0], err[1], err[2]);
          Expect(ms[2] < 0.6 * msAll[2], "and the trace's time is bounded (at most 8 lights are weighed a hit, one gets a ray): %.3f ms at 4, %.3f at 64, %.3f at 512 lamps; a ray to every light of the cell costs %.3f, %.3f, %.3f", ms[0], ms[1], ms[2], msAll[0], msAll[1], msAll[2]); }

        // the closed room: last frame's lit picture as the light at hits (every frame a further bounce)
        printf("        the room with its door shut, the lamp and the glowing box only:\n");
        objects[iPlug].on = true; SetLights({ lamp }, centre); Opt c1 = q; c1.lights = 1; c1.flags = 0;
        Img one = Den(c1, 64); double single = MeanLum(one);
        Opt cf = c1; cf.flags |= rtp::FLAG_FEEDBACK; Img fb = Den(cf, 300);
        Opt cl = c1; cl.flags |= rtp::FLAG_FEEDBACK | rtp::FLAG_LIT; passes.ResetHistory(); frameIndex = 5000; double mean[5] = {}; const int at[5] = { 1, 20, 60, 200, 300 }; Img lit, litBefore;
        for (int i = 1, k = 0; i <= 300; ++i) { Frame(in, in, cl); if (i == 299) litBefore = ReadBack(passes.GiHalf()); if (i == at[k]) { lit = ReadBack(passes.GiHalf()); mean[k++] = MeanLum(lit); } }
        SavePng(out + "interior_closed_one_bounce.png", one, 1, 2); SavePng(out + "interior_closed_lit_feedback.png", lit, 1, 2); SavePng(out + "interior_closed_final.png", ReadBack(gFinal.Get()), 2, 0.6f);
        printf("            mean indirect light: one bounce %.4f; with the lit picture after 1, 20, 60, 200, 300 frames: %.4f %.4f %.4f %.4f %.4f; with explicit lights and last frame's indirect light: %.4f\n", single, mean[0], mean[1], mean[2], mean[3], mean[4], MeanLum(fb));
        { double ratio = mean[4] / single, agree = RelError(lit, fb), steady = RelError(lit, litBefore);
          Expect(ratio > 1.0 && ratio < 1 / (1 - 0.75), "energy is bounded: all bounces are %.3fx one bounce (1 < x < %.1f, the brightest wall reflecting 0.75)", ratio, 1 / (1 - 0.75));
          Expect(std::fabs(mean[4] - mean[3]) < 0.01 * mean[4], "and settled: %.2f %% change between frames 200 and 300 (< 1 %%)", 100 * std::fabs(mean[4] - mean[3]) / mean[4]);
          Expect(agree < 0.08, "the lit picture gives the light that lighting each hit again gives: %.4f apart (< 0.08)", agree);
          Expect(steady < 0.01, "a still view is steady: %.4f change of the denoised light from one frame to the next (< 0.01)", steady); }
        {   // the lamp goes out
            Opt off = cl; off.lights = 0; double m[6] = {}; const int when[6] = { 1, 4, 8, 16, 32, 64 }; Img last;
            for (int i = 1, k = 0; i <= 64; ++i) { Frame(in, in, off); if (i == when[k]) { last = ReadBack(passes.GiHalf()); m[k++] = MeanLum(last); if (i == 8) SavePng(out + "interior_lamp_off_frame8.png", last, 1, 2); } }
            Img dark = Den(off, 200); double md = MeanLum(dark), span = mean[4] - md; SavePng(out + "interior_lamp_off_settled.png", dark, 1, 2);
            printf("            the lamp goes out: share of its light still in the picture after 1, 4, 8, 16, 32, 64 frames: %.3f %.3f %.3f %.3f %.3f %.3f (the glowing box alone gives %.4f)\n",
                   (m[0] - md) / span, (m[1] - md) / span, (m[2] - md) / span, (m[3] - md) / span, (m[4] - md) / span, (m[5] - md) / span, md);
            Expect((m[3] - md) / span < 0.1 && (m[5] - md) / span < 0.02 && RelError(last, dark) < 0.15, "a light switched off is gone: %.3f of it left after 16 frames (< 0.1), %.3f after 64 (< 0.02), the picture %.3f from the settled dark one (< 0.15)", (m[3] - md) / span, (m[5] - md) / span, RelError(last, dark));
        }
        objects[iPlug].on = false;
    }

    // ---- 11. time per pass ------------------------------------------------------------------------------------------
    RestirTests(cam, out);   // ReSTIR GI against the indirect pass above (restir_test.inl)
    BounceTests(out);        // the radiance cache (bounce_test.inl)
    Timing(cam);
    printf("\n%s (%d failed). Pictures in %s\n", failures ? "FAILED" : "ALL PASSED", failures, out.c_str());
    return failures ? 1 : 0;
}
#endif
