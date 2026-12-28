// Lines that lie on the ground (docs\classic\DESIGN.md): the hexes, the way, the mark for "cannot be reached". Part of f4rhi.cpp.
//
//   ground::Hex(centre, rgba, width)          the outline of the hex round that place
//   ground::Path(points, n, rgba)             a line over the ground through the points
//   ground::Box(middle, half, turn, rgba, floor)   the outline of what is seen of a thing, given the box it fills
//   ground::Fill / Cross / Number / Pointer   a filled hex; two crossed bars in it; a number in it; the mouse's arrow
// Main thread, every frame, after ground::Frame (which starts an empty list) and before the frame is drawn. rgba: 0xRRGGBBAA. width: units.
//
// They are drawn over the finished picture of the world, before the menus (F4RHI_FgHudless): behind the upscaler, so nothing smears
// them, and at the output's own size. Each covers a rectangle of the screen, and lies in the plane of its own ground: at the hex's height,
// tilted where the hex is on a slope or on stairs, lifted a little. So it is never swallowed by rubble, rugs, grass or uneven floor.
// What hides it is asked of the world's depth (a copy taken just before the upscaler ran, with the cutaway's holes in it): the place the
// picture shows there, by its height over that plane. Up to some 25 units over it, within the hex or just beside it, is ground, and the line goes over it;
// what is higher, or the foot of something that goes on upwards (a wall, a leg), stands in front and hides it.
extern "C++" {
namespace world { static std::shared_ptr<Ground> shown; }   // the hexes hexmove.inl works with this frame (main thread)
namespace ground {
struct Item { float a[3], width, b[3], kind, colour[4], rect[4], more[4], tilt[4]; };   // rect: clip space, left bottom right top; more: x the height within which the ground counts, y the hex's size; tilt: how much the plane rises towards east and north
static_assert(sizeof(Item) == 96, "ground.inl: the shader's Item"); enum { kHex = 0, kLine = 1, kFill = 2, kCross = 3, kPointer = 4, kBox = 5, kBatch = 640, kMost = 4096 };
static std::vector<Item> items; static float hexSize = 70; static double cpuMs = 0; static UINT frames_ = 0, drawn = 0;
static struct { ComPtr<ID3D11Texture2D> depth, back; ComPtr<ID3D11ShaderResourceView> srv; ComPtr<ID3D11RenderTargetView> rtv; ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps; ComPtr<ID3D11Buffer> cb, list; ComPtr<ID3D11BlendState> blend; ComPtr<ID3D11RasterizerState> raster; ComPtr<ID3D11DepthStencilState> noDepth;
    int ready = -1; float toClip[16], toScene[16], origin[3], jitter[2]; UINT rw = 0, rh = 0; UINT64 takenAt = ~0ull; bool have = false; } gd;
static const char kGroundShader[] = R"(
cbuffer View : register(b0) { row_major float4x4 toClip; row_major float4x4 toScene; float4 render; float4 jitter; float4 more; };   // render: size of the depth's rectangle, size of the output; jitter: xy clip space, z the depth range's start, w how much shows through
struct Item { float4 a, b, colour, rect, more, tilt; };
cbuffer List : register(b1) { Item items[640]; };
Texture2D<float> depthMap : register(t0);
struct V { float4 at : SV_Position; float2 ndc : TEXCOORD0; nointerpolation uint item : TEXCOORD1; };
V vs(uint id : SV_VertexID)
{
    V o; o.item = id / 6; uint k = id % 6; float4 r = items[o.item].rect; float2 c = float2(k == 1 || k == 3 || k == 5 ? r.z : r.x, k == 2 || k == 4 || k == 5 ? r.w : r.y);
    o.at = float4(c, 0, 1); o.ndc = c; return o;
}
float3 Scene(float2 ndc, float d) { float4 h = mul(toScene, float4(ndc, (d - jitter.z) / (1 - jitter.z), 1)); return h.xyz / h.w; }
bool Inside(Item t, float2 ndc)   // is what the picture shows there within the thing's box?
{
    float2 j = ndc + jitter.xy; int2 k = clamp((int2)(float2(j.x * 0.5 + 0.5, 0.5 - j.y * 0.5) * render.xy), 0, (int2)render.xy - 1); float3 p = Scene(ndc, depthMap.Load(int3(k, 0))) - t.a.xyz; p.xy = float2(p.x * t.more.x - p.y * t.more.y, p.x * t.more.y + p.y * t.more.x);
    return abs(p.x) < t.b.x && abs(p.y) < t.b.y && p.z < t.b.z && p.z > t.more.z - t.b.z;
}
float Seen(Item t, float2 ndc, bool line_)   // 1: nothing stands before the plane there. Of the four nearest places of the depth, so that its edges are soft
{
    float2 q = float2((ndc.x + jitter.x) * 0.5 + 0.5, 0.5 - (ndc.y + jitter.y) * 0.5) * render.xy - 0.5, f = frac(q); int2 k = (int2)floor(q), hi = (int2)render.xy - 1; float show = 0;
    [unroll] for (int i = 0; i < 4; ++i) {
        int2 o = int2(i & 1, i >> 1), at = clamp(k + o, 0, hi); float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y); float2 n = float2((at.x + 0.5) / render.x * 2 - 1, 1 - (at.y + 0.5) / render.y * 2) - jitter.xy;
        float3 p = Scene(n, depthMap.Load(int3(at, 0))); float level = t.a.z + dot(t.tilt.xy, p.xy - t.a.xy), h = p.z - level, s = 1 - smoothstep(21, 28, h);
        if (h > 2 && s > 0) {
            if (!line_) s *= 1 - smoothstep(t.more.y * 0.58 + 26, t.more.y * 0.58 + 40, length(p.xy - t.a.xy));
            float tall = 1; [unroll] for (int e = 0; e < 2; ++e) { float4 c = mul(toClip, float4(p.xy, p.z + 26 + 10 * e, 1)); float2 u = c.xy / c.w + jitter.xy; int2 a = clamp((int2)(float2(u.x * 0.5 + 0.5, 0.5 - u.y * 0.5) * render.xy), 0, hi); float3 b = Scene((float2(a) + 0.5) / render.xy * float2(2, -2) + float2(-1, 1) - jitter.xy, depthMap.Load(int3(a, 0))); tall *= (1 - smoothstep(12, 20, length(b.xy - p.xy))) * smoothstep(20, 28, b.z - level); }
            s *= 1 - tall * smoothstep(2, 6, h); }
        show += w * s; }
    return show;
}
float4 ps(V i) : SV_Target
{
    Item t = items[i.item]; float kind = t.b.w;
    if (kind > 4.5) {   // a line round what is seen of the thing, its glow outside, a breath of colour on it
        static const float2 way[8] = { float2(1, 0), float2(0.7071, 0.7071), float2(0, 1), float2(-0.7071, 0.7071), float2(-1, 0), float2(-0.7071, -0.7071), float2(0, -1), float2(0.7071, -0.7071) }; float2 px = 2 / render.zw * (render.w / 2160); float near_ = 0, wide = 0; bool on = Inside(t, i.ndc);
        [unroll] for (int k = 0; k < 8; ++k) { near_ += Inside(t, i.ndc + way[k] * px * 3) ? 1 : 0; wide += Inside(t, i.ndc + way[k] * px * 8) ? 1 : 0; }
        float a = on ? 0.13 + 0.3 * t.more.w + (0.85 - 0.3 * t.more.w) * saturate((8 - near_) / 3) : max(saturate(near_ / 2) * 0.95, saturate(wide / 6) * 0.35); if (a < 0.01) discard; return float4(lerp(t.colour.rgb, 1, on ? 0.3 * t.more.w : 0), a * t.colour.a); }   // more.w: 1 lit up (the arrow is on it)
    if (kind > 3.5) {   // the arrow: its tip at the rectangle's top left
        float2 q = i.at.xy - t.a.xy; float s = t.a.z, e = max(-q.x, max(q.x - q.y * 0.72, (q.y + q.x * 0.36) - s)); float4 c = t.colour; c.rgb *= saturate(-e / (s * 0.045) - 0.4); c.a *= saturate(0.5 - e); return c; }
    // The plane the line lies in, along this pixel's ray
    float3 r0 = Scene(i.ndc, 0.2), r1 = Scene(i.ndc, 0.9999), ray = r1 - r0; float3 flat_ = r0 + ray * ((t.a.z + 2.5 + dot(t.tilt.xy, r0.xy - t.a.xy) - r0.z) / (ray.z - dot(t.tilt.xy, ray.xy))); float2 g = flat_.xy;
    float2 px = float2(length(float2(ddx(flat_.x), ddy(flat_.x))), length(float2(ddx(flat_.y), ddy(flat_.y)))); float soft = max(px.x, px.y) * 0.75 + 1e-4, e;   // units a pixel on the ground
    if (kind == 1) { float2 ab = t.b.xy - t.a.xy, ag = g - t.a.xy; float l = max(1e-3, length(ab)); float2 u = ab / l; float along = dot(ag, u); e = max(abs(ag.x * u.y - ag.y * u.x) - t.a.w * 0.5, max(-along, along - l) - t.a.w * 0.2); }
    else { float2 h = g - t.a.xy; float v = max(abs(h.x), max(abs(h.x * 0.5 + h.y * 0.8660254), abs(h.x * 0.5 - h.y * 0.8660254))), half_ = t.more.y * 0.5;
        if (kind < 0.5) e = abs(v - (half_ - t.a.w * 0.5)) - t.a.w * 0.5; else if (kind < 2.5) e = v - half_ + t.a.w;
        else { float2 x = float2(h.x * t.more.z - h.y * t.more.w, h.x * t.more.w + h.y * t.more.z); e = max(min(abs(x.x - x.y), abs(x.x + x.y)) * 0.7071 - t.a.w * 0.5, max(abs(x.x), abs(x.y)) - half_ * 0.55); } }   // more.zw: the cross stands upright for the camera
    if (e > max(t.a.w * 2.6, 3 * soft + 2)) discard; float show = Seen(t, i.ndc, kind == 1); if (show < 0.01) discard;
    if (kind < 0.5 || kind == 1 || kind > 2.5) {   // red light on the ground: a thin line, hot in its middle, and its glow
        float4 c = t.colour; float w = t.a.w, core = saturate(0.5 - e / (2 * soft)), glow = saturate(1 - max(e, 0) / (w * 2.6)), hot = core * saturate(-e / (w * 0.5)); c.rgb = saturate(c.rgb + hot * float3(0, 0.26, 0.2)); c.a *= max(core, glow * glow * 0.5) * show; if (c.a < 0.004) discard; return c; }
    float4 c = t.colour; float line_ = saturate(0.5 - e / (2 * soft)), rim = kind > 1.5 && kind < 2.5 ? 0 : 0.75 * saturate(0.5 - (e - max(1.2, soft)) / (2 * soft)) * (1 - line_);   // a dark rim: seen on pale ground too
    float cover = line_ + rim; c.rgb *= line_ / max(1e-4, cover); c.a *= cover * show; if (c.a < 0.004) discard; return c;
}
)";
static bool Ready()
{
    if (gd.ready >= 0) return gd.ready != 0; gd.ready = 0; ID3D11Device* device = g.device11.Get(); if (!device) { gd.ready = -1; return false; } ComPtr<ID3DBlob> v, p, err; HRESULT hr;
    if (FAILED(hr = D3DCompile(kGroundShader, sizeof kGroundShader - 1, "ground", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &v, &err)) || FAILED(hr = D3DCompile(kGroundShader, sizeof kGroundShader - 1, "ground", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &p, &err))) { Log("ground: shader -> 0x%08lx %s", hr, err ? (const char*)err->GetBufferPointer() : ""); return false; }
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 176; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; D3D11_BUFFER_DESC ld = bd; ld.ByteWidth = kBatch * sizeof(Item); static_assert(kBatch * sizeof(Item) <= 65536);
    D3D11_BLEND_DESC bl = {}; auto& b = bl.RenderTarget[0]; b.BlendEnable = TRUE; b.SrcBlend = D3D11_BLEND_SRC_ALPHA; b.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; b.BlendOp = b.BlendOpAlpha = D3D11_BLEND_OP_ADD; b.SrcBlendAlpha = D3D11_BLEND_ZERO; b.DestBlendAlpha = D3D11_BLEND_ONE; b.RenderTargetWriteMask = 7;
    D3D11_RASTERIZER_DESC r = {}; r.FillMode = D3D11_FILL_SOLID; r.CullMode = D3D11_CULL_NONE; r.DepthClipEnable = TRUE; D3D11_DEPTH_STENCIL_DESC d = {}; d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; d.DepthFunc = D3D11_COMPARISON_ALWAYS;
    if (FAILED(hr = device->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &gd.vs)) || FAILED(hr = device->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &gd.ps)) || FAILED(hr = device->CreateBuffer(&bd, nullptr, &gd.cb)) || FAILED(hr = device->CreateBuffer(&ld, nullptr, &gd.list)) ||
        FAILED(hr = device->CreateBlendState(&bl, &gd.blend)) || FAILED(hr = device->CreateRasterizerState(&r, &gd.raster)) || FAILED(hr = device->CreateDepthStencilState(&d, &gd.noDepth))) { Log("ground: objects -> 0x%08lx", hr); return false; }
    gd.ready = 1; Log("ground: ready"); return true;
}
// ---- what is to be drawn ----
static Item& Add(float kind, const float* a, const float* b, unsigned rgba, float width, float tolerance)
{
    static Item spare; if (items.size() >= kMost) return spare; items.emplace_back(); Item& i = items.back(); memcpy(i.a, a, 12); memcpy(i.b, b, 12); i.width = width; i.kind = kind; for (int k = 0; k < 4; ++k) i.colour[k] = (float)(rgba >> (24 - 8 * k) & 255) / 255; i.more[0] = tolerance; i.more[1] = hexSize; i.more[2] = 1; i.more[3] = 0; i.tilt[0] = i.tilt[1] = i.tilt[2] = i.tilt[3] = 0; return i;
}
struct Clock {   // what the drawing costs the graphics card: every 16th picture is measured, read when it is ready
    ComPtr<ID3D11Query> span, a, b; bool out = false; double sum = 0; UINT n = 0, turn = 0; bool now = false;
    void Begin(ID3D11DeviceContext* c)
    {
        now = false; if (!span) { const D3D11_QUERY_DESC s = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 }, t = { D3D11_QUERY_TIMESTAMP, 0 }; if (FAILED(g.device11->CreateQuery(&s, &span)) || FAILED(g.device11->CreateQuery(&t, &a)) || FAILED(g.device11->CreateQuery(&t, &b))) { span.Reset(); return; } }
        if (out) { D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d = {}; UINT64 x = 0, y = 0; if (c->GetData(span.Get(), &d, sizeof d, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK || c->GetData(a.Get(), &x, 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK || c->GetData(b.Get(), &y, 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return; out = false; if (!d.Disjoint && d.Frequency && y >= x) { sum += (double)(y - x) * 1000 / (double)d.Frequency; ++n; } }
        if (++turn % 16) return; now = true; c->Begin(span.Get()); c->End(a.Get());
    }
    void End(ID3D11DeviceContext* c) { if (!now) return; c->End(b.Get()); c->End(span.Get()); out = true; }
}; static Clock gpuClock;
struct Lies { float z, east, north; };
static Lies Plane(const float* c)   // the ground of the hex at c: its height in the hex's middle, and how it rises. Flat unless the hex itself is uneven; then its neighbours tell the slope
{
    Lies p = { c[2], 0, 0 }; const auto& gr = world::shown; if (!gr) return p; const int k = gr->grid.Find({ c[0], c[1], c[2] }, 60, 0); if (k < 0) return p; const auto& nodes = gr->grid.nodes; const auto& n = nodes[k]; if (n.high - n.low < 7) return p;
    float w = 2, x = 0, y = 0, z = 0, xx = 900, yy = 900, xy = 0, xz = 0, yz = 0; auto one = [&](const hexes::V3& v, float by) { const float a = v.x - c[0], b = v.y - c[1], h = v.z - c[2]; x += by * a; y += by * b; z += by * h; xx += by * a * a; yy += by * b * b; xy += by * a * b; xz += by * a * h; yz += by * b * h; };
    one(n.at, 2); for (const auto& l : n.links) if (l.kind == 0 && fabsf(nodes[l.to].at.z - n.at.z) < 62) { one(nodes[l.to].at, 1); w += 1; }   // least squares; the 900 holds it flat where little is known
    x /= w; y /= w; z /= w; xx -= w * x * x; yy -= w * y * y; xy -= w * x * y; xz -= w * x * z; yz -= w * y * z; const float d = xx * yy - xy * xy; if (d < 1) return p; p.east = (xz * yy - yz * xy) / d; p.north = (yz * xx - xz * xy) / d; const float s = sqrtf(p.east * p.east + p.north * p.north); if (s > 1.1f) { p.east *= 1.1f / s; p.north *= 1.1f / s; } p.z = c[2] + z - x * p.east - y * p.north; return p;
}
static Item& On(float kind, const float* centre, unsigned rgba, float width) { const Lies p = Plane(centre); const float c[3] = { centre[0], centre[1], p.z }; Item& i = Add(kind, c, c, rgba, width, 4 + hexSize * 0.6f * (fabsf(p.east) + fabsf(p.north))); i.tilt[0] = p.east; i.tilt[1] = p.north; return i; }
void Hex(const float centre[3], unsigned rgba, float width) { On(kHex, centre, rgba, width); }
void Fill(const float centre[3], unsigned rgba, float edge) { On(kFill, centre, rgba, edge); }
void Cross(const float centre[3], unsigned rgba, float width) { Item& i = On(kCross, centre, rgba, width); const float h = classic::heading.now * view::kRad; i.more[2] = cosf(h); i.more[3] = sinf(h); }
void Path(const float (*points)[3], int n, unsigned rgba) { for (int i = 0; i + 1 < n; ++i) { Item& e = Add(kLine, points[i], points[i + 1], rgba, 5, 8); const float x = e.b[0] - e.a[0], y = e.b[1] - e.a[1], l = x * x + y * y; if (l > 25) { const float s = (e.b[2] - e.a[2]) / l; e.tilt[0] = x * s; e.tilt[1] = y * s; } } }
void Number(const float centre[3], int n, unsigned rgba)   // n halves: "3", "3.5"; lies in the hex, upright for the camera
{
    const Lies p = Plane(centre); const float c[3] = { centre[0], centre[1], p.z }; const float h = classic::heading.now * view::kRad, rx = cosf(h), ry = -sinf(h), ux = sinf(h), uy = cosf(h); char d[8]; n = n < 0 ? 0 : n > 999 ? 999 : n; const int len = sprintf_s(d, n & 1 ? "%d.5" : "%d", n / 2);
    static const unsigned char parts[10] = { 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f }; static const signed char seg[7][4] = { { 0, 2, 1, 2 }, { 1, 2, 1, 1 }, { 1, 1, 1, 0 }, { 0, 0, 1, 0 }, { 0, 1, 0, 0 }, { 0, 2, 0, 1 }, { 0, 1, 1, 1 } }; const float w = 11, up = 15, step = 18;
    for (int i = 0; i < len; ++i) for (int k = 0; k < 7; ++k) if (d[i] == '.' ? k == 0 : parts[d[i] - '0'] >> k & 1) { float e[2][3]; for (int q = 0; q < 2; ++q) { const float x = (d[i] == '.' ? 0 : seg[k][q * 2] * w - w / 2) + (i - (len - 1) * 0.5f) * step, y = d[i] == '.' ? q * 3 - up : (seg[k][q * 2 + 1] - 1) * up, ex = rx * x + ux * y, ey = ry * x + uy * y; e[q][0] = c[0] + ex; e[q][1] = c[1] + ey; e[q][2] = c[2] + p.east * ex + p.north * ey; } Item& t = Add(kLine, e[0], e[1], rgba, 2.6f, 6); t.tilt[0] = p.east; t.tilt[1] = p.north; }
}
void Pointer(float sx, float sy, unsigned rgba) { const float at[3] = { sx, sy, 0 }; Add(kPointer, at, at, rgba, 0, 0); }   // 0..1 from the left, from the top
void Box(const float middle[3], const float half[3], float turn, unsigned rgba, float floor, float lit) { Item& i = Add(kBox, middle, half, rgba, 0, 0); i.more[0] = cosf(turn); i.more[1] = sinf(turn); i.more[2] = floor; i.more[3] = lit; }   // half: half its sides; floor: so much above its lowest place it begins (what it stands on is not part of it)
static void Frame() { items.clear(); ++frames_; if (frames_ % 1800 == 900 && drawn) Log("ground: %u pictures with lines so far; %.4f ms each of the game's thread for the drawing; %.4f ms of the graphics card (%u measured)", drawn, cpuMs / drawn, gpuClock.n ? gpuClock.sum / gpuClock.n : 0, gpuClock.n); }   // main thread, first of the classic mode's calls

// ---- the world's depth and camera, taken just before the upscaler runs ----
static void Take(ID3D11Texture2D* depth, UINT rw, UINT rh)
{
    if (items.empty() || !depth || !classic::On() || !Ready()) return; const double t0 = NowMs(); CameraRead cam; CameraPick pick; CameraMore more; gd.have = false; if (!ReadCameraCache(&cam, &pick) || !ReadCameraMore(pick.picked, &more)) return;
    const int reading = ClipToWorld(more.unjittered, cam.viewDir, gd.toScene, nullptr); if (!reading) return; for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) gd.toClip[r * 4 + c] = reading == 1 ? more.unjittered[r * 4 + c] : more.unjittered[c * 4 + r];
    memcpy(gd.origin, cam.posAdjust, 12); float p[8]; if (!ReadPlayerPlace(p)) return; float a[4] = {}, b[4] = {}; for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) { const float x = c < 3 ? p[4 + c] - gd.origin[c] : 1; a[r] += gd.toClip[r * 4 + c] * x; b[r] += (reading == 1 ? cam.viewProj[r * 4 + c] : cam.viewProj[c * 4 + r]) * x; }
    gd.jitter[0] = fabsf(a[3]) > 1 && fabsf(b[3]) > 1 ? b[0] / b[3] - a[0] / a[3] : 0; gd.jitter[1] = fabsf(a[3]) > 1 && fabsf(b[3]) > 1 ? b[1] / b[3] - a[1] / a[3] : 0;
    D3D11_TEXTURE2D_DESC want, have = {}; depth->GetDesc(&want); if (gd.depth) gd.depth->GetDesc(&have);
    if (!gd.depth || have.Width != want.Width || have.Height != want.Height || have.Format != want.Format) { gd.depth.Reset(); gd.srv.Reset(); want.Usage = D3D11_USAGE_DEFAULT; want.CPUAccessFlags = want.MiscFlags = 0; want.MipLevels = 1; want.BindFlags |= D3D11_BIND_SHADER_RESOURCE; D3D11_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = 1;
        sd.Format = want.Format == DXGI_FORMAT_R32G8X24_TYPELESS ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : want.Format == DXGI_FORMAT_R24G8_TYPELESS ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT; HRESULT hr = g.device11->CreateTexture2D(&want, nullptr, &gd.depth); if (SUCCEEDED(hr)) hr = g.device11->CreateShaderResourceView(gd.depth.Get(), &sd, &gd.srv); Log("ground: copy of the depth, format %d, %ux%u: 0x%08lx", (int)want.Format, want.Width, want.Height, hr); if (FAILED(hr)) { gd.ready = 0; return; } }
    g.context11->CopyResource(gd.depth.Get(), depth); gd.rw = rw && rw <= want.Width ? rw : want.Width; gd.rh = rh && rh <= want.Height ? rh : want.Height; gd.takenAt = g_presentIndex; gd.have = true; cpuMs += NowMs() - t0;
}
// ---- the drawing: the world's picture is finished, the menus follow ----
static bool Rect(Item& i, float w, float h)
{
    if (i.kind == kBox) { Item o = i; const float flat = sqrtf(i.b[0] * i.b[0] + i.b[1] * i.b[1]); for (int k = 0; k < 3; ++k) { const float e = k < 2 ? flat : i.b[2]; o.a[k] = i.a[k] - e; o.b[k] = i.a[k] + e; } o.kind = kLine; o.width = 3; o.more[0] = 8; if (!Rect(o, w, h)) return false; memcpy(i.rect, o.rect, sizeof i.rect); for (int k = 0; k < 3; ++k) i.a[k] -= gd.origin[k]; return true; }
    if (i.kind == kPointer) { const float s = h * 0.021f, x = i.a[0] * w, y = i.a[1] * h; i.a[0] = x; i.a[1] = y; i.a[2] = s; i.rect[0] = (x - 2) / w * 2 - 1; i.rect[2] = (x + s) / w * 2 - 1; i.rect[1] = 1 - (y + s + 2) / h * 2; i.rect[3] = 1 - (y - 2) / h * 2; return true; }
    const float grow = i.kind == kLine ? i.width * 3.2f : i.more[1] * 0.58f + i.width * 2.6f; for (int k = 0; k < 3; ++k) { i.a[k] -= gd.origin[k]; i.b[k] -= gd.origin[k]; }
    const float x = (i.a[0] + i.b[0]) / 2, y = (i.a[1] + i.b[1]) / 2, z = (i.a[2] + i.b[2]) / 2, ex = fabsf(i.a[0] - i.b[0]) / 2 + grow, ey = fabsf(i.a[1] - i.b[1]) / 2 + grow, ez = fabsf(i.a[2] - i.b[2]) / 2 + i.more[0]; const float* m = gd.toClip; float q = m[12] * x + m[13] * y + m[14] * z + m[15]; q -= fabsf(m[12]) * ex + fabsf(m[13]) * ey + fabsf(m[14]) * ez; if (q < 1) return false;   // the box's nearest place: the rectangle comes out a little too large, never too small
    const float mid = m[12] * x + m[13] * y + m[14] * z + m[15], u = (m[0] * x + m[1] * y + m[2] * z + m[3]) / mid, v = (m[4] * x + m[5] * y + m[6] * z + m[7]) / mid, more = mid / q - 1; const float du = (fabsf(m[0]) * ex + fabsf(m[1]) * ey + fabsf(m[2]) * ez) / q + fabsf(u) * more, dv = (fabsf(m[4]) * ex + fabsf(m[5]) * ey + fabsf(m[6]) * ez) / q + fabsf(v) * more; const float lo[2] = { u - du, v - dv }, hi[2] = { u + du, v + dv };
    if (hi[0] < -1 || lo[0] > 1 || hi[1] < -1 || lo[1] > 1) return false; for (int k = 0; k < 2; ++k) { i.rect[k] = fmaxf(-1, lo[k]); i.rect[2 + k] = fminf(1, hi[k]); } return true;
}
static void Paint(IDXGISwapChain* chain, int background, bool arrow)   // arrow: only the arrow, over the bar and the words; it needs no depth
{
    if (items.empty() || background || !chain || !classic::On() || !OnMainThread() || (arrow ? !Ready() : !gd.have || gd.takenAt != g_presentIndex)) return; if (!arrow) gd.have = false; const double t0 = NowMs(); ComPtr<ID3D11Texture2D> back; if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return; D3D11_TEXTURE2D_DESC od; back->GetDesc(&od);
    if (gd.back != back || !gd.rtv) { gd.rtv.Reset(); gd.back = back; if (FAILED(g.device11->CreateRenderTargetView(back.Get(), nullptr, &gd.rtv))) { static int said = 0; if (said++ < 3) Log("ground: no view of the picture (format %d)", (int)od.Format); return; } }
    static std::vector<Item> list; list.clear(); for (const Item& i : items) { if ((i.kind == kPointer) != arrow) continue; Item o = i; if (Rect(o, (float)od.Width, (float)od.Height)) list.push_back(o); } if (list.empty()) return;
    ID3D11DeviceContext* c = g.context11.Get(); ContextState11 saved(c); D3D11_MAPPED_SUBRESOURCE m; if (FAILED(c->Map(gd.cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return; float* f = static_cast<float*>(m.pData); memset(f, 0, 176); memcpy(f, gd.toClip, 64); memcpy(f + 16, gd.toScene, 64); f[32] = (float)gd.rw; f[33] = (float)gd.rh; f[34] = (float)od.Width; f[35] = (float)od.Height; f[36] = gd.jitter[0]; f[37] = gd.jitter[1]; f[38] = GameDepthMin(); f[39] = 0.22f; c->Unmap(gd.cb.Get(), 0);
    ID3D11Buffer* cb[2] = { gd.cb.Get(), gd.list.Get() }; ID3D11RenderTargetView* rt = gd.rtv.Get(); ID3D11ShaderResourceView* sv = gd.srv.Get(); D3D11_VIEWPORT v = { 0, 0, (float)od.Width, (float)od.Height, 0, 1 }; D3D11_RECT sc = { 0, 0, (LONG)od.Width, (LONG)od.Height }; const float factor[4] = {};
    c->OMSetRenderTargets(1, &rt, nullptr); c->OMSetBlendState(gd.blend.Get(), factor, ~0u); c->OMSetDepthStencilState(gd.noDepth.Get(), 0); c->RSSetState(gd.raster.Get()); c->RSSetViewports(1, &v); c->RSSetScissorRects(1, &sc); c->IASetInputLayout(nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(gd.vs.Get(), nullptr, 0); c->PSSetShader(gd.ps.Get(), nullptr, 0); c->GSSetShader(nullptr, nullptr, 0); c->HSSetShader(nullptr, nullptr, 0); c->DSSetShader(nullptr, nullptr, 0); c->PSSetShaderResources(0, 1, &sv);
    if (!arrow) gpuClock.Begin(c);
    for (size_t at = 0; at < list.size(); at += kBatch) { const UINT n = (UINT)(list.size() - at < kBatch ? list.size() - at : kBatch); if (FAILED(c->Map(gd.list.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) break; memcpy(m.pData, list.data() + at, n * sizeof(Item)); c->Unmap(gd.list.Get(), 0); c->VSSetConstantBuffers(0, 2, cb); c->PSSetConstantBuffers(0, 2, cb); c->Draw(n * 6, 0); }
    if (!arrow) gpuClock.End(c); ID3D11ShaderResourceView* none = nullptr; c->PSSetShaderResources(0, 1, &none); ++drawn; cpuMs += NowMs() - t0;
}
static void Draw(IDXGISwapChain* chain, int background) { Paint(chain, background, false); }
}   // namespace ground
}
