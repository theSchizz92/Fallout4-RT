// The classic view's own light meter on the card (meter.h says why): part of f4rhi.cpp, included in dlss\dlss_hdr.inl, which calls Stage when target 1 holds the whole picture of the world, linear, at the size it is
// rendered, before the game's own effects and before DLSS, wherever that comes. 160 x 90 cells of 16 points each, read four pictures later; what comes of them goes to the game's tone map by way of tint.inl.
//   F4RHI_CLASSIC_EYE=0|1|2 : 1 (when not set): in the game's own interiors what is brighter than the picture can show is pressed down to what it can, and the exposure is the game's own, as it would be without that; 2: moreover the exposure is set by the dark and middle parts of what is drawn, so it stays as it is when a lamp swings by; 0: nothing of ours. In the running game: "classic eye 1", "classic eye rule SHARE SECONDS", "classic eye bright KNEE SLOPE DETAIL".
//   "classic meter NAME SECONDS" (tests): f4rhi_meter_NAME.txt, a line for every picture, and f4rhi_meter_NAME.bin, the cells of every fourth: int frame, float ms, 160 x 90 of (half float luminance of what is drawn, share drawn 0..65535)
extern "C++" {
namespace meter {
static struct {
    bool tried = false, ready = false; ComPtr<ID3D11PixelShader> ps; ComPtr<ID3D11Texture2D> cells, back[4]; ComPtr<ID3D11RenderTargetView> rtv; ComPtr<ID3D11ShaderResourceView> cellsV; UINT n = 0; UINT64 cutAt = 0, at[4] = {}; double took[4] = {}, cutMs = -1e9, last = 0, ms = 0; UINT costs = 0;
    ComPtr<ID3D11PixelShader> press; ComPtr<ID3D11Texture2D> copy; ComPtr<ID3D11ShaderResourceView> copyV; Bright bright; UINT pressed = 0;
    Eye eye; Unpressed un; Look look; Rule rule; int on = -1; FILE* text = nullptr; FILE* bin = nullptr; double until = 0, from = 0; std::vector<Cell> cell; } m;
static const char kShader[] = R"f4rhi(
cbuffer Args : register(b0) { float4 scale, bright; };   // xy: the rectangle in use / the texture; z, w: the bar at the lower edge (bar.inl) hides the picture from this height down, so wide to either side of the middle
Texture2D<float4> colour : register(t0); Texture2D<float> depth : register(t1); SamplerState sPoint : register(s0);
static const float WIDE = 1.5;   // doublings
float Strength(float3 c) { return max(dot(c, float3(0.2125, 0.7154, 0.0721)), max(c.r, max(c.g, c.b)) * bright.w) * bright.x; }   // bright: exposure, knee, slope, how much the strongest channel counts
float Soft(float u) { const float h = WIDE / 2; return u <= -h ? u : u < h ? u - (1 - bright.z) * (u + h) * (u + h) / (2 * WIDE) : u * bright.z; }   // in doublings from the knee
float Pressed(float3 c) { const float x = Strength(c); if (x < 1e-5) return 1; const float u = log2(x / bright.y); return exp2(Soft(u) - u); }
float4 main(float4 pos : SV_Position) : SV_Target
{
    float sum = 0, all = 0, pressed = 0, n = 0; const float2 cell = floor(pos.xy);
    for (uint i = 0; i < 16; ++i) {
        const float2 uv = (cell + (float2(i & 3, i >> 2) + 0.5) / 4) / float2(160, 90); if (uv.y > scale.z && abs(uv.x - 0.5) < scale.w) continue;
        const float3 c = colour.SampleLevel(sPoint, uv * scale.xy, 0).rgb; const float l = min(dot(c, float3(0.2125, 0.7154, 0.0721)), 4096), z = depth.SampleLevel(sPoint, uv * scale.xy, 0); all += l; pressed += l * Pressed(c); if (z < 0.999999 && l > 0) { sum += l; n += 1; }
    }
    return float4(n > 0 ? sum / n : 0, n / 16, pressed / 16, all / 16);
}
// ... and what is brighter than the picture can show, brought down to what it can (meter.h, Bright): the dark and the middle parts are not touched. Here scale: cells / size of the picture, how much of its distance from its surroundings a point keeps
Texture2D<float4> cells : register(t1);
float4 press(float4 pos : SV_Position) : SV_Target
{
    const float4 c = colour.Load(int3(pos.xy, 0)); const float x = Strength(c.rgb); if (x <= 0.3 * bright.y) discard;
    const float u = log2(x / bright.y); const float2 at = pos.xy * scale.xy - 0.5; const int2 mid = int2(round(at)); float w = 1, sum = u;   // itself counts as well: beside something of quite another brightness it goes by itself
    for (int j = -2; j <= 2; ++j) for (int i = -2; i <= 2; ++i) {
        const int2 q = mid + int2(i, j); if (any(q < 0) || q.x >= 160 || q.y >= 90) continue; const float m = cells.Load(int3(q, 0)).x * bright.x; if (m < 1e-5) continue;
        const float v = log2(m / bright.y), d = (v - u) / 1.5; const float2 o = q - at; const float g = max(0, 1 - dot(o, o) / 6.25); const float k = g * g * exp(-0.5 * d * d); w += k; sum += k * v;
    }
    const float near = sum / w, to = Soft(near) + (u - near) * scale.z; if (to >= u) discard; return float4(c.rgb * exp2(to - u), c.a);
}
)f4rhi";
static bool Ready(ID3D11Device* d)
{
    if (m.tried) return m.ready; m.tried = true; ComPtr<ID3DBlob> b, b2, err; HRESULT hr = D3DCompile(kShader, sizeof kShader - 1, "meter", nullptr, nullptr, "main", "ps_5_0", 0, 0, &b, &err); if (SUCCEEDED(hr)) hr = D3DCompile(kShader, sizeof kShader - 1, "meter", nullptr, nullptr, "press", "ps_5_0", 0, 0, &b2, &err); if (FAILED(hr)) { Log("meter: shader 0x%08lx %s", hr, err ? (const char*)err->GetBufferPointer() : ""); return false; }
    D3D11_TEXTURE2D_DESC t = {}; t.Width = W; t.Height = H; t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; D3D11_TEXTURE2D_DESC s = t; s.BindFlags = 0; s.Usage = D3D11_USAGE_STAGING; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(d->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &m.ps)) || FAILED(d->CreatePixelShader(b2->GetBufferPointer(), b2->GetBufferSize(), nullptr, &m.press)) || FAILED(d->CreateTexture2D(&t, nullptr, &m.cells)) || FAILED(d->CreateRenderTargetView(m.cells.Get(), nullptr, &m.rtv)) || FAILED(d->CreateShaderResourceView(m.cells.Get(), nullptr, &m.cellsV))) { Log("meter: no target"); return false; }
    for (auto& x : m.back) if (FAILED(d->CreateTexture2D(&s, nullptr, &x))) { Log("meter: nothing to read from"); return false; } m.cell.resize(W * H); Log("meter: the classic view's own light meter is there (%d x %d cells)", (int)W, (int)H); return m.ready = true;
}
static bool On() { if (m.on < 0) { char e[8]; m.on = GetEnvironmentVariableA("F4RHI_CLASSIC_EYE", e, sizeof e) ? std::clamp(atoi(e), 0, 2) : 1; } return m.on > 0; }
static void Close() { if (m.text) fclose(m.text); if (m.bin) fclose(m.bin); m.text = m.bin = nullptr; logging = false; }
static unsigned short ToHalf(float v) { unsigned u; memcpy(&u, &v, 4); const int e = (int)(u >> 23 & 255) - 112; return (unsigned short)(e <= 0 ? 0 : e > 30 ? 0x7bff : e << 10 | (u >> 13 & 1023)); }
static bool Console(const char* c)
{
    float a, b, d; int v; if (sscanf_s(c, "eye rule %f %f", &a, &b) == 2) { m.rule = { a, b }; Log("console: classic eye rule: share %.3f, %.2f s", a, b); return true; } if (sscanf_s(c, "eye bright %f %f %f", &a, &b, &d) == 3) { m.bright.knee = a; m.bright.slope = b; m.bright.detail = d; Log("console: classic eye bright: knee %.2f, slope %.2f, detail %.2f", a, b, d); return true; } if (sscanf_s(c, "eye %d", &v) == 1) { m.on = std::clamp(v, 0, 2); m.eye.light = m.un.all = -1; put = -1; Log("console: classic eye %d", m.on); return true; }
    char name[48]; if (sscanf_s(c, "meter %47s %f", name, (unsigned)sizeof name, &a) != 2) return false; Close(); char p[96]; sprintf_s(p, "f4rhi_meter_%s.txt", name); if (fopen_s(&m.text, p, "w")) { m.text = nullptr; return true; } setvbuf(m.text, nullptr, _IOFBF, 1 << 18); sprintf_s(p, "f4rhi_meter_%s.bin", name); if (fopen_s(&m.bin, p, "wb")) m.bin = nullptr; else setvbuf(m.bin, nullptr, _IOFBF, 1 << 20);
    m.from = NowMs(); m.until = m.from + a * 1000; logging = true; fprintf(m.text, "ms inside own light exposure | of the picture four pictures earlier: empty all mean logmean p50 p90 p97 p99 spot x y | wanted mine | lamps sum most | pressed makes\n"); Log("console: classic meter %s: %.1f s", name, a); return true;
}
static bool Acts() { return On() && classic::On() && cutaway::Indoors(); }
static float Exposed() { const float light = put.load(); return light >= 0 && tint::eye.key > 0 ? std::clamp(tint::eye.key / (light + 0.001f), tint::eye.least, (std::max)(tint::eye.least, tint::eye.most)) : tint::exposure.load(); }   // of the picture that is being made, as nearly as it is known
static ground::Clock clock;
// On the picture as it is rendered: so DLSS smooths the edges of the bright places as it does all others
static void Press(ID3D11Device* dev, ID3D11DeviceContext* c, const game::RenderTarget& main, UINT rw, UINT rh, float e)
{
    if (!Acts() || m.bright.slope >= 1 || !m.n || e <= 0 || !main.texture || !main.rtView || !Ready(dev) || !DlssHdrReady(dev)) return; const double t = NowMs();
    D3D11_TEXTURE2D_DESC want, have = {}; main.texture->GetDesc(&want); if (m.copy) m.copy->GetDesc(&have); if (!m.copy || have.Width < rw || have.Height < rh || have.Format != want.Format) { D3D11_TEXTURE2D_DESC d = want; d.Width = rw; d.Height = rh; d.MipLevels = d.ArraySize = 1; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.CPUAccessFlags = d.MiscFlags = 0; m.copy.Reset(); m.copyV.Reset(); if (FAILED(dev->CreateTexture2D(&d, nullptr, &m.copy)) || FAILED(dev->CreateShaderResourceView(m.copy.Get(), nullptr, &m.copyV))) { m.copy.Reset(); return; } }
    ContextState11 saved(c); D3D11_MAPPED_SUBRESOURCE map; if (FAILED(c->Map(g_hdr.args.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return; const float a[8] = { (float)W / rw, (float)H / rh, m.bright.detail, 0, e, m.bright.knee, m.bright.slope, m.bright.channel }; memcpy(map.pData, a, 32); c->Unmap(g_hdr.args.Get(), 0);
    clock.Begin(c); ID3D11ShaderResourceView* none[2] = {}, *srv[2] = { m.copyV.Get(), m.cellsV.Get() }; ID3D11RenderTargetView* noRt = nullptr, *rt = main.rtView; c->PSSetShaderResources(0, 2, none); c->OMSetRenderTargets(1, &noRt, nullptr); const D3D11_BOX box = { 0, 0, 0, rw, rh, 1 }; c->CopySubresourceRegion(m.copy.Get(), 0, 0, 0, 0, main.texture, 0, &box);
    ID3D11Buffer* cb = g_hdr.args.Get(); const D3D11_VIEWPORT v = { 0, 0, (float)rw, (float)rh, 0, 1 }; const D3D11_RECT sc = { 0, 0, (LONG)rw, (LONG)rh }; const float factor[4] = {}; c->OMSetRenderTargets(1, &rt, nullptr); c->OMSetBlendState(g_hdr.noBlend.Get(), factor, 0xffffffff); c->OMSetDepthStencilState(g_hdr.noDepth.Get(), 0); c->RSSetState(g_hdr.raster.Get()); c->RSSetViewports(1, &v); c->RSSetScissorRects(1, &sc); c->IASetInputLayout(nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(g_hdr.vs.Get(), nullptr, 0); c->PSSetShader(m.press.Get(), nullptr, 0); c->GSSetShader(nullptr, nullptr, 0); c->HSSetShader(nullptr, nullptr, 0); c->DSSetShader(nullptr, nullptr, 0); c->PSSetShaderResources(0, 2, srv); c->PSSetConstantBuffers(0, 1, &cb); c->Draw(3, 0); c->PSSetShaderResources(0, 2, none); c->OMSetRenderTargets(1, &noRt, nullptr); clock.End(c); ++m.pressed; m.ms += NowMs() - t;
}
static void Take(ID3D11Device* dev, ID3D11DeviceContext* c, ID3D11ShaderResourceView* colour, ID3D11ShaderResourceView* depth, float sx, float sy, bool cut, float e)
{
    const bool inside = cutaway::Indoors(), act = Acts(); if (!act) { put = -1; m.eye.light = m.un.all = -1; } if (!act && !logging) { m.n = 0; return; } if (!colour || !depth || !Ready(dev) || !DlssHdrReady(dev)) return; const double t = NowMs(); if (cut) { m.cutAt = m.n; m.cutMs = t; }
    const UINT k = m.n % 4; bool have = false; if (m.n >= 4) {
        D3D11_MAPPED_SUBRESOURCE r; if (SUCCEEDED(c->Map(m.back[k].Get(), 0, D3D11_MAP_READ, 0, &r))) { for (int y = 0; y < H; ++y) memcpy(&m.cell[(size_t)y * W], static_cast<const char*>(r.pData) + (size_t)y * r.RowPitch, W * sizeof(Cell)); c->Unmap(m.back[k].Get(), 0); have = true; } }
    const UINT64 of = m.at[k]; float want = -1; if (have) {
        m.look = See(m.cell.data(), logging); want = Wanted(m.look, m.rule);
        if (act && of >= m.cutAt && m.look.empty < 1) { const float dt = (float)((std::min)(t - m.last, 100.0) / 1000); const bool fresh = (m.on == 2 ? m.eye.light : m.un.all) < 0 || of == m.cutAt; if (m.on != 2) put = m.un.Step(m.look.all, m.look.pressed, tint::eye.game, dt, fresh); else put = m.eye.Step(want, dt, t - m.cutMs < 1500 ? (std::min)(m.rule.seconds, 0.15f) : m.rule.seconds, fresh); } m.last = t; }   // for a second and a half after a cut the picture is still coming together
    ContextState11 saved(c); D3D11_MAPPED_SUBRESOURCE map; if (SUCCEEDED(c->Map(g_hdr.args.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) { const auto& bp = bar::place; const bool on = act && e > 0 && m.bright.slope < 1; const float a[8] = { sx, sy, bp.there ? bp.y0 : 2, bp.there ? (bp.x1 - bp.x0) / 2 : 0, on ? e : 0, m.bright.knee, on ? m.bright.slope : 1, m.bright.channel }; memcpy(map.pData, a, 32); c->Unmap(g_hdr.args.Get(), 0); }
    ID3D11ShaderResourceView* none[2] = {}, *srv[2] = { colour, depth }; ID3D11SamplerState* smp = g_hdr.point.Get(); ID3D11Buffer* cb = g_hdr.args.Get(); ID3D11RenderTargetView* rt = m.rtv.Get(), *noRt = nullptr; const D3D11_VIEWPORT v = { 0, 0, (float)W, (float)H, 0, 1 }; const D3D11_RECT sc = { 0, 0, W, H }; const float factor[4] = {};
    c->PSSetShaderResources(0, 2, none); c->OMSetRenderTargets(1, &rt, nullptr); c->OMSetBlendState(g_hdr.noBlend.Get(), factor, 0xffffffff); c->OMSetDepthStencilState(g_hdr.noDepth.Get(), 0); c->RSSetState(g_hdr.raster.Get()); c->RSSetViewports(1, &v); c->RSSetScissorRects(1, &sc); c->IASetInputLayout(nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(g_hdr.vs.Get(), nullptr, 0); c->PSSetShader(m.ps.Get(), nullptr, 0); c->GSSetShader(nullptr, nullptr, 0); c->HSSetShader(nullptr, nullptr, 0); c->DSSetShader(nullptr, nullptr, 0); c->PSSetShaderResources(0, 2, srv); c->PSSetSamplers(0, 1, &smp); c->PSSetConstantBuffers(0, 1, &cb); c->Draw(3, 0); c->PSSetShaderResources(0, 2, none); c->OMSetRenderTargets(1, &noRt, nullptr);
    c->CopySubresourceRegion(m.back[k].Get(), 0, 0, 0, 0, m.cells.Get(), 0, nullptr); m.at[k] = m.n++;
    if (logging && have && m.text) {
        const Look& l = m.look; fprintf(m.text, "%.1f %d %d %.6f %.3f | %.4f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.4f %d %d | %.6f %.6f | %d %.3f %.3f | %.6f %.4f\n", t - m.from, inside, act * m.on, tint::eye.game, tint::exposure.load(), l.empty, l.all, l.mean, l.logMean, l.p50, l.p90, l.p97, l.p99, l.spot, l.spotX, l.spotY, want, put.load(), lights.load(), lightSum.load(), lightMost.load(), l.pressed, m.un.makes);
        if (m.bin && m.n % 4 == 0) { static std::vector<unsigned short> o; o.resize(W * H * 2); for (int i = 0; i < W * H; ++i) { o[i * 2] = ToHalf(m.cell[i].mean); o[i * 2 + 1] = (unsigned short)(m.cell[i].drawn * 65535); } const int f = (int)m.n; const float ms = (float)(t - m.from); fwrite(&f, 4, 1, m.bin); fwrite(&ms, 4, 1, m.bin); fwrite(o.data(), 2, o.size(), m.bin); }
        if (t > m.until) { Close(); Log("meter: written"); } }
    m.ms += NowMs() - t; if (++m.costs >= 1800) { Log("meter: main thread %.3f ms a picture; %s, light %.4f (wanted %.4f, the game's %.4f), exposure %.2f; empty %.2f of the picture, drawn: mean of the lower nine tenths %.4f, 97 of 100 under %.4f; bright end pressed: %.3f ms of the graphics card", m.ms / m.costs, act ? "in use" : "looks on", put.load(), want, tint::eye.game, tint::exposure.load(), m.look.empty, m.look.low, m.look.p97, clock.n ? clock.sum / clock.n : 0.0); clock.sum = 0; clock.n = 0; m.ms = 0; m.costs = 0; }
}
static void Stage(void* rendererData, void* renderTargetManager)   // the end of the world's picture
{
    tint::GiveBack(); if (!rendererData || !renderTargetManager || !classic::On() || (!logging && !Acts())) { put = -1; return; } const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData); const char* mgr = static_cast<const char*>(renderTargetManager);
    const UINT s = reinterpret_cast<const UINT*>(mgr + game::kRenderTargetIds)[game::RT_MAIN], ds = reinterpret_cast<const UINT*>(mgr + game::kDepthStencilTargetIds)[game::DS_MAIN]; if (s >= 101 || ds >= 13 || !rd->renderTargets[s].texture) return; D3D11_TEXTURE2D_DESC in; rd->renderTargets[s].texture->GetDesc(&in);
    const float* ratio = reinterpret_cast<const float*>(mgr + 0xf88); const bool scaled = ratio[0] > 0.3f && ratio[0] < 1 && ratio[1] > 0.3f && ratio[1] < 1; const UINT rw = scaled ? (UINT)floorf(in.Width * ratio[0]) : in.Width, rh = scaled ? (UINT)floorf(in.Height * ratio[1]) : in.Height;
    static view::Pose was; static UINT64 last = 0; static bool inside = false; view::Pose q; bool cut = g_presentIndex > last + 2; last = g_presentIndex; if (classic::ReadPose(q)) { cut = cut || fabsf(q.at.x - was.at.x) + fabsf(q.at.y - was.at.y) + fabsf(q.at.z - was.at.z) > 1500 || inside != cutaway::Indoors(); was = q; inside = cutaway::Indoors(); }   // another place, not a turn
    const float e = Exposed(); Take(g.device11.Get(), g.context11.Get(), rd->renderTargets[s].srView, rd->depthStencilTargets[ds].srViewDepth, (float)rw / in.Width, (float)rh / in.Height, cut, e); Press(g.device11.Get(), g.context11.Get(), rd->renderTargets[s], rw, rh, e);   // (both by the same exposure)
}
}   // namespace meter
}
