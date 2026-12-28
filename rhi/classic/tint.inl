// Parts of a body lit in the g-buffer (docs\classic\notes_aimed.md, section 3). Part of f4rhi.cpp.
//
// The owner (the aimed shot) says each frame which triangles of which index buffers have which colour, and in what box they stand. The layer
// asks at every draw of the world's own picture whether it draws one of those; for those it takes the third set of g-buffer shaders
// (tint.hlsli), which know their triangle's number. Nothing else in the picture changes, and with nothing lit nobody asks.
//
// The glow goes into the picture before the exposure, so it is divided by the exposure: the same green at noon and in a cellar. The exposure is
// read where the game itself applies it, at the draw of its tone map (its texture 2 and its constants), and is a few frames old.
extern "C" void N11_SetTint(unsigned long long (*tintFor)(const void* ib, unsigned long long byte), void (*exposure)()); extern "C" void N11_TintOn(int on);
namespace tint {
enum { kRuns = 32, kColours = 20, kMeshes = 48, kBlocks = 4096, kBlock = 1280 };
struct Block { float low[4], high[4]; UINT run[kRuns][4]; float colour[kColours][4], paint[kColours][4], twin[4][4]; }; static_assert(sizeof(Block) <= kBlock, "F4TintCb");   // tint.hlsli: F4TintCb
struct Mesh { const void* ib = nullptr; UINT64 from = 0, to = 0; int n = 0; UINT run[kRuns][4]; int twins = 0; float twin[4][4]; std::atomic<UINT> drawn{ 0 }; };   // from, to: bytes in the index buffer, 16-bit indices
struct Table { float low[3], high[3], colour[kColours][4]; int n = 0; Mesh mesh[kMeshes]; };         // the box in the world; colours: linear, as they are to look, and how much
static Table table[4]; static std::atomic<int> live{ -1 }; static int state = -1; static ComPtr<ID3D12Resource> ring; static unsigned char* at = nullptr; static std::atomic<UINT> next{ 0 }, asked{ 0 };
static std::atomic<float> exposure{ 0 }; static float gain = 0.6f;   // the power 1.7 in For: 12 of 100 are to look like 12 of 100 on a dark coat, too

static unsigned long long For(const void* ib, unsigned long long byte)   // from the layer, on the thread that draws
{
    const int l = live.load(std::memory_order_acquire); if (l < 0) return 0; Table& t = table[l]; asked.fetch_add(1, std::memory_order_relaxed);
    for (int i = 0; i < t.n; ++i) {
        const Mesh& m = t.mesh[i]; if (m.ib != ib || byte < m.from || byte >= m.to) continue;
        const UINT k = next.fetch_add(1, std::memory_order_relaxed) % kBlocks; Block& b = *reinterpret_cast<Block*>(at + (size_t)k * kBlock); const float* feet = cutaway::wish.feet; const float e = exposure.load(std::memory_order_relaxed), glow = gain / (e > 1e-4f ? e : 1);
        for (int a = 0; a < 3; ++a) { b.low[a] = t.low[a] - feet[a]; b.high[a] = t.high[a] - feet[a]; } b.low[3] = (float)m.n; b.high[3] = (float)((byte - m.from) / 6); memcpy(b.run, m.run, sizeof m.run[0] * m.n);
        float c[kColours][4]; for (int j = 0; j < kColours; ++j) { for (int a = 0; a < 3; ++a) c[j][a] = t.colour[j][a] * powf(t.colour[j][3], 1.7f) * glow; c[j][3] = 1 - (1 - t.colour[j][3]) * (1 - t.colour[j][3]); } memcpy(b.colour, c, sizeof c); memcpy(b.paint, t.colour, sizeof b.paint); t.mesh[i].drawn.fetch_add(1, std::memory_order_relaxed);
        for (int j = 0; j < 4; ++j) { for (int a = 0; a < 3; ++a) b.twin[j][a] = j < m.twins ? m.twin[j][a] - feet[a] : 0; b.twin[j][3] = j < m.twins ? m.twin[j][3] : -1; } return ring->GetGPUVirtualAddress() + (UINT64)k * kBlock;
    }
    return 0;
}

// The exposure: P[1] of the tone map = most, least, key; exposure = key / (adapted light + 0.001), between those (rhi\hdr\hdr_shaders.h)
static struct { ComPtr<ID3D11Texture2D> light[4]; ComPtr<ID3D11Buffer> rows[4]; DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN; UINT n = 0, reads = 0; bool bad = false; float most = 0, least = 0, key = 0, adapted = 0, game = 0; } eye;   // adapted: the light in use; game: the one the game worked out (meter.inl may put another in its place)
static float Half(unsigned short h) { const int e = h >> 10 & 31; const float m = (float)(h & 1023); return (h & 0x8000 ? -1.f : 1.f) * (e ? ldexpf(1024 + m, e - 25) : ldexpf(m, -24)); }
// The game goes on from the light it finds: so what meter.inl puts there for the tone map is taken away again before the game measures the next picture (meter::Stage), and its own chain never sees it
static struct { ComPtr<ID3D11Texture2D> its, own; UINT mip = 0; } lent;
static void GiveBack() { if (!lent.its) return; g.context11->CopySubresourceRegion(lent.its.Get(), lent.mip, 0, 0, 0, lent.own.Get(), 0, nullptr); lent.its.Reset(); }
static void Exposure()   // from the layer, at the tone map's draw
{
    GiveBack(); static UINT frame = 0; const float put = meter::put.load(std::memory_order_relaxed); const bool due = live.load() >= 0 || meter::logging || put >= 0 || ++frame % 8 == 0; if (eye.bad || !due) return; ID3D11DeviceContext* const c = g.context11.Get(); ComPtr<ID3D11ShaderResourceView> v; ComPtr<ID3D11Buffer> cb; c->PSGetShaderResources(2, 1, &v); c->PSGetConstantBuffers(2, 1, &cb); if (!v || !cb) return;
    ComPtr<ID3D11Resource> r; v->GetResource(&r); ComPtr<ID3D11Texture2D> t; if (FAILED(r.As(&t))) return; D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); D3D11_BUFFER_DESC bd; cb->GetDesc(&bd); if (bd.ByteWidth < 32) return;
    struct Mine { ID3D11DeviceContext* c; ID3D11Texture2D* t; ID3D11ShaderResourceView* v; UINT w; float put; ~Mine() {   // last of all, after the game's own has been copied: the light that meter.inl wants
        if (put < 0) return; D3D11_SHADER_RESOURCE_VIEW_DESC s; v->GetDesc(&s); D3D11_TEXTURE2D_DESC q; t->GetDesc(&q); if (s.Format != DXGI_FORMAT_R11G11B10_FLOAT || s.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || w >> s.Texture2D.MostDetailedMip != 1) { static bool said = false; if (!said) { said = true; Log("tint: the eye's light cannot be put (format %d, %u wide)", (int)s.Format, w); } return; }
        D3D11_TEXTURE2D_DESC o = {}; if (lent.own) lent.own->GetDesc(&o); if (o.Format != q.Format) { o = {}; o.Width = o.Height = o.MipLevels = o.ArraySize = 1; o.Format = q.Format; o.SampleDesc.Count = 1; if (FAILED(g.device11->CreateTexture2D(&o, nullptr, lent.own.ReleaseAndGetAddressOf()))) return; }
        c->CopySubresourceRegion(lent.own.Get(), 0, 0, 0, 0, t, s.Texture2D.MostDetailedMip, nullptr); lent.its = t; lent.mip = s.Texture2D.MostDetailedMip; const UINT px = meter::Packed(put); c->UpdateSubresource(t, s.Texture2D.MostDetailedMip, nullptr, &px, 4, 4); } } mine{ c, t.Get(), v.Get(), d.Width, put };
    if (eye.format != d.Format) {
        eye.format = d.Format; eye.n = 0; D3D11_TEXTURE2D_DESC s = {}; s.Width = s.Height = s.MipLevels = s.ArraySize = 1; s.Format = d.Format; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_STAGING; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ; D3D11_BUFFER_DESC b = {}; b.ByteWidth = 32; b.Usage = D3D11_USAGE_STAGING; b.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (int i = 0; i < 4; ++i) if (FAILED(g.device11->CreateTexture2D(&s, nullptr, eye.light[i].ReleaseAndGetAddressOf())) || FAILED(g.device11->CreateBuffer(&b, nullptr, eye.rows[i].ReleaseAndGetAddressOf()))) { eye.bad = true; Log("tint: the exposure cannot be read"); return; }
        Log("tint: the eye's light is %u x %u, format %d", d.Width, d.Height, (int)d.Format);
    }
    const UINT k = eye.n % 4; if (eye.n >= 4) {   // what was copied four frames ago
        D3D11_MAPPED_SUBRESOURCE m; float light = -1; if (SUCCEEDED(c->Map(eye.light[k].Get(), 0, D3D11_MAP_READ, 0, &m))) { const auto f = eye.format; light = f == DXGI_FORMAT_R32_FLOAT || f == DXGI_FORMAT_R32G32_FLOAT || f == DXGI_FORMAT_R32G32B32A32_FLOAT ? *static_cast<const float*>(m.pData) : f == DXGI_FORMAT_R16_FLOAT || f == DXGI_FORMAT_R16G16_FLOAT || f == DXGI_FORMAT_R16G16B16A16_FLOAT ? Half(*static_cast<const unsigned short*>(m.pData)) : f == DXGI_FORMAT_R11G11B10_FLOAT ? Half((unsigned short)((*static_cast<const UINT*>(m.pData) & 0x7ff) << 4)) : -1; c->Unmap(eye.light[k].Get(), 0); if (light < 0) { eye.bad = true; Log("tint: the eye's light has a format that is not read: %d", (int)f); return; } }
        if (light >= 0 && SUCCEEDED(c->Map(eye.rows[k].Get(), 0, D3D11_MAP_READ, 0, &m))) { const float* p = static_cast<const float*>(m.pData) + 4; eye.game = light; if (put >= 0) light = put; float e = p[2] / (light + 0.001f); e = e < p[1] ? p[1] : e; e = p[0] < e ? p[0] : e; eye.most = p[0]; eye.least = p[1]; eye.key = p[2]; eye.adapted = light; c->Unmap(eye.rows[k].Get(), 0); if (e > 0 && e < 1e6f) { exposure = e; ++eye.reads; } }
    }
    UINT mip = 0; D3D11_SHADER_RESOURCE_VIEW_DESC vd; v->GetDesc(&vd); if (vd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) mip = vd.Texture2D.MostDetailedMip; const UINT w = d.Width >> mip, h = d.Height >> mip; const D3D11_BOX one = { w / 2, h / 2, 0, w / 2 + 1, h / 2 + 1, 1 }, rows = { 0, 0, 0, 32, 1, 1 };
    c->CopySubresourceRegion(eye.light[k].Get(), 0, 0, 0, 0, t.Get(), mip, &one); c->CopySubresourceRegion(eye.rows[k].Get(), 0, 0, 0, 0, cb.Get(), 0, &rows); ++eye.n;
}
static bool Ready()
{
    if (state >= 0) return state != 0; if (g.mode != 3 || !g.device12 || !N11_Cut()) return false; state = 0;
    if (FAILED(Buffer12((UINT64)kBlocks * kBlock, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, ring)) || FAILED(ring->Map(0, nullptr, reinterpret_cast<void**>(&at)))) { Log("tint: no constants buffer"); return false; }
    N11_SetTint(For, Exposure); state = 1; return true;
}
// Light for what nobody would see. A house in the street has lost its roof, but the light in it is as dark as it was, and the eye is set for the
// sunny street: black. And people in dark places. Both get a little light from everywhere, measured by the picture's own brightness (the light the
// eye is used to), so it is little at night. Rooms of the game's own interiors get none: they are to be dark.
static float fill[2] = { 0, 0.22f }; static const float kGround = 0.55f;   // rooms opened outdoors, people: times the eye's light. No light is added to any room; "classic outline light 0.55 0.22" brings it back for tests.
// kGround: bare ground under a building that has been taken away, and only that (cut.hlsli, F4Fill): it would be a black pit. "classic outline light -1 0.22": not there either
static void Fill(bool on)   // main thread, every frame
{
    static float now = 0; float* const to = cutaway::wish.fill; cutaway::wish.lit = fill[0] > 0; if (!on || !Ready()) { to[0] = to[1] = 0; now = 0; return; } const float l = eye.reads ? (eye.adapted < 50 ? eye.adapted : 50.f) : 0; now = now > 0 ? now + (l - now) * 0.05f : l; to[0] = (fill[0] > 0 ? fill[0] : fill[0] < 0 ? 0 : kGround) * now; to[1] = fill[1] * now; static UINT n = 0; if (++n % 1800 == 300) Log("tint: the eye's light %.4f, exposure %.3f (%.3f to %.3f, key %.3f)", eye.adapted, exposure.load(), eye.least, eye.most, eye.key);
}
static Table& Next() { const int l = live.load(); return table[l < 0 ? 0 : (l + 1) % 4]; }   // main thread: to be filled in, then shown
static void Show() { const int l = live.load(); live.store(l < 0 ? 0 : (l + 1) % 4, std::memory_order_release); N11_TintOn(1); }
static void Off() { N11_TintOn(0); live = -1; }
}   // namespace tint
