// Offline test of the composite replacement (rhi/lighting/df_composite.hlsl). Direct3D 11 on the NVIDIA adapter; no game.
//
//   composite_test.exe <rhi\lighting folder> <folder with the game's shader bytecode> <output folder>
//
// 1. compatibility: each build of df_composite.hlsl (game weighting and GGX weighting) declares the same signature as
//    the original it stands in for and only bindings the original declares.
// 2. parity: the build with DF_MODEL=0 gives the same picture as the original bytecode on random inputs (every
//    texture and constant the originals read is random; material ids, cube indices and the first-person depth range
//    are all exercised). Two sets of fog constants.
// 3. the environment weight: the game's and the GGX builds' weight of the cube map, by view angle and gloss, read
//    back from the shaders themselves on a scene where the output equals the weight.
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>
#include "harness.h"

static const UINT kW = 96, kH = 64, kCubes = 4, kCubeSize = 16, kCubeMips = 5;

struct Inputs
{
    std::vector<float> tex[16];          // rgba per slot, kW x kH
    Tex t[16];
    ComPtr<ID3D11ShaderResourceView> cubes;
    float cb0[3 * 4] = {}, cb2[3 * 4] = {}, cb11[4 * 4] = {}, cb12[47 * 4] = {};
    Camera world, firstPerson;
    void Init()
    {
        for (auto& v : tex) v.assign((size_t)kW * kH * 4, 0.0f);
        world.Set(1.2f, (float)kW / kH, 10.0f, 30000.0f); firstPerson.Set(1.2f, (float)kW / kH, 1.0f, 2000.0f);
        world.InverseRows(&cb12[20 * 4]); firstPerson.InverseRows(&cb12[24 * 4]);
        cb2[0] = 1.0f / kW; cb2[1] = 1.0f / kH;
    }
    void Row12(int r, float a, float b, float c, float d) { cb12[r * 4] = a; cb12[r * 4 + 1] = b; cb12[r * 4 + 2] = c; cb12[r * 4 + 3] = d; }
    void Ray(UINT x, UINT y, float* d) const { d[0] = ((x + 0.5f) / kW * 2 - 1) / world.sx; d[1] = ((1 - (y + 0.5f) / kH) * 2 - 1) / world.sy; d[2] = 1; }
    void SetDepth(size_t pixel, float z, bool first) { tex[7][pixel * 4] = first ? firstPerson.NdcDepth(z) / 100.0f : (world.NdcDepth(z) + 0.01f) / 1.01f; }
    void SetNormal(size_t pixel, const float* N)
    {
        float nz = std::min(N[2], 0.999999f), s = 1.0f / sqrtf(8.0f * (1.0f - nz));
        tex[1][pixel * 4] = N[0] * s + 0.5f; tex[1][pixel * 4 + 1] = N[1] * s + 0.5f;
    }
    void Upload() { for (int i = 0; i < 16; ++i) t[i] = MakeTex(kW, kH, tex[i].data(), false); }
};

static ComPtr<ID3D11ShaderResourceView> MakeCubes(std::mt19937& rng, bool white)
{
    D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = kCubeSize; d.MipLevels = kCubeMips; d.ArraySize = 6 * kCubes; d.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    std::vector<std::vector<float>> data; std::vector<D3D11_SUBRESOURCE_DATA> init;
    for (UINT a = 0; a < d.ArraySize; ++a)
        for (UINT m = 0; m < kCubeMips; ++m)
        {
            UINT size = kCubeSize >> m; std::vector<float> v((size_t)size * size * 4);
            for (auto& f : v) f = white ? 1.0f : u(rng);
            data.push_back(std::move(v));
        }
    size_t i = 0;
    for (UINT a = 0; a < d.ArraySize; ++a) for (UINT m = 0; m < kCubeMips; ++m, ++i) init.push_back({ data[i].data(), (kCubeSize >> m) * 16, 0 });
    ComPtr<ID3D11Texture2D> tex; g_device->CreateTexture2D(&d, init.data(), &tex);
    D3D11_SHADER_RESOURCE_VIEW_DESC v = {}; v.Format = d.Format; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
    v.TextureCubeArray.MipLevels = kCubeMips; v.TextureCubeArray.NumCubes = kCubes;
    ComPtr<ID3D11ShaderResourceView> srv; g_device->CreateShaderResourceView(tex.Get(), &v, &srv); return srv;
}

static bool RunComposite(const Bytes& code, Inputs& in, std::vector<float>& out)
{
    ComPtr<ID3D11PixelShader> ps;
    if (FAILED(g_device->CreatePixelShader(code.data(), code.size(), nullptr, &ps))) { Say("CreatePixelShader failed"); return false; }
    Tex target = MakeTex(kW, kH, nullptr, true);
    const float clear[4] = { -1, -1, -1, -1 }; g_context->ClearRenderTargetView(target.rtv.Get(), clear);
    ComPtr<ID3D11Buffer> b0 = MakeCb(in.cb0, sizeof in.cb0), b2 = MakeCb(in.cb2, sizeof in.cb2), b11 = MakeCb(in.cb11, sizeof in.cb11), b12 = MakeCb(in.cb12, sizeof in.cb12);
    ID3D11Buffer* p0[1] = { b0.Get() }; ID3D11Buffer* p2[1] = { b2.Get() }; ID3D11Buffer* p12[1] = { b12.Get() };
    g_context->PSSetConstantBuffers(0, 1, p0); g_context->PSSetConstantBuffers(2, 1, p2); g_context->PSSetConstantBuffers(12, 1, p12); ID3D11Buffer* p11[1] = { b11.Get() }; g_context->PSSetConstantBuffers(11, 1, p11);
    ID3D11ShaderResourceView* srvs[16]; ID3D11SamplerState* samplers[16];
    for (int i = 0; i < 16; ++i) { srvs[i] = in.t[i].srv.Get(); samplers[i] = g_point.Get(); }
    srvs[8] = in.cubes.Get(); samplers[8] = g_linear.Get();
    g_context->PSSetShaderResources(0, 16, srvs); g_context->PSSetSamplers(0, 16, samplers);
    ID3D11RenderTargetView* rtv[1] = { target.rtv.Get() }; g_context->OMSetRenderTargets(1, rtv, nullptr);
    D3D11_VIEWPORT vp = { 0, 0, (float)kW, (float)kH, 0, 1 }; g_context->RSSetViewports(1, &vp);
    g_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); g_context->IASetInputLayout(nullptr);
    g_context->VSSetShader(g_vs.Get(), nullptr, 0); g_context->PSSetShader(ps.Get(), nullptr, 0);
    g_context->Draw(3, 0);
    ID3D11RenderTargetView* none[1] = { nullptr }; g_context->OMSetRenderTargets(1, none, nullptr);
    ID3D11ShaderResourceView* off[16] = {}; g_context->PSSetShaderResources(0, 16, off);
    out = ReadBack(target);
    return true;
}

static void RandomInputs(Inputs& in, std::mt19937& rng, int config)
{
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    in.Init();
    static const float ids[6] = { 0, 1, 2, 3, 5, 255 };
    for (UINT y = 0; y < kH; ++y)
        for (UINT x = 0; x < kW; ++x)
        {
            size_t p = (size_t)y * kW + x;
            for (int s : { 0, 9, 10, 14 }) for (int c = 0; c < 4; ++c) in.tex[s][p * 4 + c] = u(rng);
            for (int s : { 4, 5, 6, 11, 12 }) for (int c = 0; c < 4; ++c) in.tex[s][p * 4 + c] = 2.0f * u(rng) * u(rng);
            // a normal within 85 degrees of the direction to the eye, or anywhere (the shaders do not care)
            float ray[3]; in.Ray(x, y, ray);
            float N[3] = { u(rng) * 2 - 1, u(rng) * 2 - 1, -u(rng) };
            if (u(rng) < 0.2f) N[2] = u(rng) * 0.9f;
            float len = sqrtf(N[0] * N[0] + N[1] * N[1] + N[2] * N[2]) + 1e-6f; for (float& c : N) c /= len;
            in.SetNormal(p, N);
            in.tex[2][p * 4] = u(rng); in.tex[2][p * 4 + 1] = (float)(rng() % (kCubes + 1)) / 255.0f; in.tex[2][p * 4 + 2] = 0.3f * u(rng); in.tex[2][p * 4 + 3] = u(rng);
            in.tex[3][p * 4] = u(rng); in.tex[3][p * 4 + 1] = u(rng); in.tex[3][p * 4 + 2] = u(rng);
            // material ids in blocks of 4 x 4 pixels with noise, so that the skin blur finds skin and other pixels around it
            std::mt19937 block((y / 4) * 977 + (x / 4) * 131 + config);
            float id = ids[block() % 6]; if (config == 1 && block() % 2) id = 5; if (u(rng) < 0.15f) id = ids[rng() % 6];
            in.tex[3][p * 4 + 3] = id / 255.0f;
            bool first = u(rng) < 0.25f;
            float z = first ? 1.5f * powf(60.0f, u(rng)) : 12.0f * powf(250.0f, u(rng));
            in.SetDepth(p, z, first);
            in.tex[15][p * 4] = 0.5f + 1.5f * u(rng); in.tex[15][p * 4 + 1] = u(rng);
        }
    in.Upload();
    in.cubes = MakeCubes(rng, false);
    // view -> world rotation rows and the height row
    float a = 0.7f, b = 0.4f;
    in.Row12(12, cosf(a), 0, sinf(a), 0.3f);
    in.Row12(13, sinf(a) * sinf(b), cosf(b), -cosf(a) * sinf(b), -0.2f);
    in.Row12(14, -sinf(a) * cosf(b), sinf(b), cosf(a) * cosf(b), 40.0f);
    in.Row12(30, 0.1f, config ? 0.8f : 0.3f, 0.2f, 0.4f);
    in.Row12(35, 0, 0, config ? -300.0f : 120.0f, 0);
    in.Row12(41, config ? 1.0f / 700.0f : 1.0f / 3500.0f, 0, config ? 0.05f : 0.0f, 0);
    in.Row12(42, 0.20f, 0.25f, 0.30f, config ? 0.6f : 1.6f);
    in.Row12(43, 0.50f, 0.45f, 0.35f, config ? 0.35f : 0.8f);
    in.Row12(44, 0.60f, 0.65f, 0.75f, 0.5f);
    in.Row12(45, 0.90f, 0.80f, 0.70f, 0.0f);
    in.Row12(46, 0.0015f, 0.0007f, 0.1f, -0.2f);
    float sun[3] = { 0.3f, 0.5f, 0.8f }; float len = sqrtf(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
    in.cb2[4] = sun[0] / len; in.cb2[5] = sun[1] / len; in.cb2[6] = sun[2] / len; in.cb2[7] = 0.7f;
    in.cb2[8] = 1.2f; in.cb2[9] = 1.0f; in.cb2[10] = 0.7f; in.cb2[11] = config ? 3.0f : 9.0f;
    in.cb0[0] = config ? 0.3f : 0.6f; in.cb0[1] = 3.0f; in.cb0[2] = 0.25f;
    in.cb0[4] = 1.3f; in.cb0[10] = 1.7f;
}

static bool LoadCompositeVariants()
{
    Bytes text; if (!ReadFile(g_lighting + "\\composite_variants.tsv", text)) { Say("composite_variants.tsv not found"); return false; }
    for (auto& line : Split(std::string(text.begin(), text.end()), '\n'))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        auto f = Split(line, '\t'); if (f.size() < 5) continue;
        Variant v; v.name = f[0]; v.stage = f[1]; v.family = f[2]; v.source = f[4]; v.defines = f.size() > 5 ? f[5] : "";
        for (auto& id : Split(f[3], ',')) v.ids.push_back((uint32_t)strtoul(id.c_str(), nullptr, 0));
        char name[128]; snprintf(name, sizeof name, "\\%s_%s_%x.dxbc", v.family.c_str(), v.stage.c_str(), v.ids[0]);
        if (!ReadFile(g_shaders + name, v.original)) { Say("missing %s%s", g_shaders.c_str(), name); return false; }
        for (size_t i = 1; i < v.ids.size(); ++i)
        {
            snprintf(name, sizeof name, "\\%s_%s_%x.dxbc", v.family.c_str(), v.stage.c_str(), v.ids[i]);
            Bytes other; if (!ReadFile(g_shaders + name, other) || other != v.original) { Say("id 0x%x is not the same bytecode as 0x%x", v.ids[i], v.ids[0]); return false; }
        }
        g_variants.push_back(v);
    }
    return !g_variants.empty();
}
static bool BuildComposite(const Variant& v, int model, Bytes& out, const std::string& more = "")
{
    return Compile(g_lighting + "\\" + v.source, v.defines + ";DF_MODEL=" + std::to_string(model) + more, "ps_5_0", out);
}

static void TestCompatibility()
{
    Say("\n== 1. signature and binding compatibility (GGX build and parity build against the original) ==");
    size_t ids = 0;
    for (auto& v : g_variants)
    {
        ids += v.ids.size();
        Declared original = ReadDeclared(v.original);
        for (int model = 1; model >= 0; --model)
        {
            Bytes code; if (!BuildComposite(v, model, code)) { Check(false, "%s: DF_MODEL=%d does not compile", v.name.c_str(), model); continue; }
            Declared mine = ReadDeclared(code); std::string why = Compatible(original, mine, model == 1);
            Check(original.ok && mine.ok && why.empty(), "%s (%zu id%s) %s: %s%s", v.name.c_str(), v.ids.size(), v.ids.size() > 1 ? "s" : "", model ? "GGX   " : "parity",
                  why.empty() ? Describe(mine).c_str() : why.c_str(), why.empty() ? "" : (" | original: " + Describe(original)).c_str());
        }
    }
    Say("%zu builds stand in for %zu technique ids", g_variants.size(), ids);
}

static void TestParity()
{
    Say("\n== 2. parity: df_composite.hlsl with DF_MODEL=0 against the original bytecode, random inputs, %u x %u ==", kW, kH);
    size_t total = 0, totalOver = 0; double worstAll = 0;
    for (int config = 0; config < 2; ++config)
    {
        std::mt19937 rng(1234 + config); Inputs in; RandomInputs(in, rng, config);
        for (auto& v : g_variants)
        {
            Bytes code; if (!BuildComposite(v, 0, code)) { Check(false, "%s: does not compile", v.name.c_str()); continue; }
            std::vector<float> a, b; if (!RunComposite(v.original, in, a) || !RunComposite(code, in, b)) { Check(false, "%s: did not run", v.name.c_str()); continue; }
            Difference d; Compare(a, b, d);
            size_t nonzero = 0; double sum = 0; for (size_t i = 0; i < a.size(); i += 4) { if (a[i] != 0 || a[i + 1] != 0 || a[i + 2] != 0) ++nonzero; sum += a[i] + a[i + 1] + a[i + 2]; }
            total += d.count; totalOver += d.over1; worstAll = std::max(worstAll, d.worst);
            Check(d.over1 == 0 && d.nanMismatch == 0 && nonzero > (size_t)kW * kH / 4, "%-12s inputs %d: %zu values, over 1 %%: %zu, over 5 %%: %zu, worst %.2e (%.5g vs %.5g), NaN mismatches %zu, lit pixels %zu, mean %.3f",
                  v.name.c_str(), config, d.count, d.over1, d.over5, d.worst, d.worstA, d.worstB, d.nanMismatch, nonzero, sum / (a.size() / 4 * 3));
        }
    }
    Say("parity total: %zu values compared, %zu over 1 %%, worst relative difference %.2e", total, totalOver, worstAll);
}

// Metal (metal.hlsli). Unmarked pixels: the same picture as the shader of an older source gives (argv[4]: its folder), whatever the knobs. Marked ones: with the change switched off
// the same as unmarked without light from behind; switched on, what is grey, dark and shiny is metal and what is rusty, painted, pale or dull is not.
static void TestMetal(const char* older)
{
    Say("\n== 4. metal ==");
    for (auto& v : g_variants)
    {
        std::mt19937 rng(77); Inputs in; RandomInputs(in, rng, 0); Bytes now, was; if (!BuildComposite(v, 1, now)) { Check(false, "%s: does not compile", v.name.c_str()); continue; }
        for (size_t p = 0; p < (size_t)kW * kH; ++p) { float& a = in.tex[0][p * 4 + 3]; if (a > 0.87f && a < 0.945f) a = 0.5f; } in.Upload();
        std::vector<float> a, b, c; RunComposite(now, in, a); in.cb11[4] = 1; in.cb11[5] = 0.35f; in.cb11[6] = 0.6f; in.cb11[7] = 5; RunComposite(now, in, b); Difference d; Compare(a, b, d); Check(a == b, "%-12s no marks: the knobs change nothing", v.name.c_str());
        if (older && v.defines.find("DC_PLAIN") == std::string::npos) { if (!Compile(std::string(older) + "\\" + v.source, v.defines + ";DF_MODEL=1", "ps_5_0", was)) { Check(false, "%s: the older source does not compile", v.name.c_str()); continue; } RunComposite(was, in, c); Difference e; Compare(c, b, e); Check(e.over1 == 0 && e.nanMismatch == 0 && e.worst < 1e-3, "%-12s as the older source draws it (worst %.1e)", v.name.c_str(), e.worst); }
        else if (older) { RunComposite(v.original, in, c); Difference e; Compare(c, b, e); Check(e.over1 == 0 && e.nanMismatch == 0, "%-12s as the game draws it (worst %.1e)", v.name.c_str(), e.worst); }
        for (size_t p = 0; p < (size_t)kW * kH; ++p) in.tex[0][p * 4 + 3] = (232 + p % 9) / 255.0f; in.Upload(); std::vector<float> on; RunComposite(now, in, on); size_t bad = 0, other = 0; for (size_t i = 0; i < on.size(); ++i) { if (!(on[i] == on[i]) || on[i] < 0) ++bad; if (i % 4 != 3 && fabsf(on[i] - b[i]) > 1e-3f) ++other; }
        const bool told = v.defines.find("NO_ALBEDO") == std::string::npos && v.defines.find("FOG_ONLY") == std::string::npos && !(v.defines.find("DC_PLAIN") != std::string::npos && v.defines.find("DC_FOG") != std::string::npos);   // (the fog's own passes leave metal alone)
        Check(!bad && (other > 0) == told, "%-12s marked: finite, never negative (%zu values changed)", v.name.c_str(), other);
    }
    const Variant* v = nullptr; for (auto& x : g_variants) if (x.name == "comp_8") v = &x; if (!v) { Check(false, "comp_8 is missing"); return; }
    struct Case { const char* what; int mark; float r, g, b, strength; float least, most; };
    static const Case cases[] = { { "dark steel", 226, .30f, .30f, .31f, .5f, .95f, 1 }, { "gun metal", 226, .12f, .12f, .13f, .4f, .95f, 1 }, { "dull grey", 226, .30f, .30f, .31f, .03f, 0, .01f }, { "rust", 226, .45f, .25f, .12f, .3f, 0, .05f }, { "red paint", 226, .50f, .12f, .10f, .5f, 0, .05f }, { "teal paint", 226, .36f, .49f, .50f, .5f, 0, .10f }, { "green paint", 226, .38f, .50f, .37f, .5f, 0, .15f }, { "blued steel", 226, .16f, .18f, .21f, .4f, .95f, 1 }, { "cold steel", 226, .36f, .38f, .40f, .5f, .95f, 1 },
        { "white enamel", 226, .80f, .80f, .78f, .5f, 0, .01f }, { "copper", 230, .55f, .32f, .20f, .5f, .95f, 1 }, { "chrome", 234, .75f, .75f, .76f, .8f, .95f, 1 }, { "half shine told", 225, .30f, .30f, .31f, .2f, .95f, 1 }, { "worn", 226, .30f, .28f, .26f, .2f, .3f, .7f }, { "no mark", 200, .30f, .30f, .31f, .5f, 0, 0 }, { "black pistol", 239, .13f, .13f, .14f, .3f, .85f, 1 }, { "bright blade", 239, .30f, .30f, .31f, 1, .95f, 1 } };
    Bytes code; BuildComposite(*v, 1, code); Inputs in; in.Init(); const size_t n = sizeof cases / sizeof *cases; const float up[3] = { 0, 0, -1 };
    for (size_t p = 0; p < (size_t)kW * kH; ++p) { const Case& c = cases[p % n]; const float rgb[3] = { c.r, c.g, c.b }; for (int k = 0; k < 3; ++k) { in.tex[0][p * 4 + k] = powf(rgb[k], 2.2f); in.tex[5][p * 4 + k] = 1 / 3.0f; } in.tex[0][p * 4 + 3] = c.mark / 255.0f; in.tex[3][p * 4] = 0.5f; in.tex[3][p * 4 + 1] = c.strength; in.tex[3][p * 4 + 3] = 1; in.SetNormal(p, up); in.SetDepth(p, 500, false); }
    in.Upload(); in.cb11[4] = 1; in.cb11[5] = 0.35f; in.cb11[6] = 0.6f; in.cb11[7] = 100; std::vector<float> out, light; RunComposite(code, in, out); for (size_t p = 0; p < (size_t)kW * kH; ++p) for (int k = 0; k < 3; ++k) { in.tex[5][p * 4 + k] = 0; in.tex[6][p * 4 + k] = 1; } in.Upload(); RunComposite(code, in, light);
    for (size_t i = 0; i < n; ++i) { const size_t p = (size_t)kW * (kH / 2) - kW * (kH / 2) % n + i + n * 4; const Case& c = cases[p % n]; const float kept = out[p * 4 + 1] / powf(c.g, 2.2f), m = (1 - kept) / 0.65f; Check(m >= c.least - 0.01f && m <= c.most + 0.01f, "%-16s metal %.2f (%.2f to %.2f): diffuse x %.2f, reflected light x %.2f %.2f %.2f", c.what, m, c.least, c.most, kept, light[p * 4], light[p * 4 + 1], light[p * 4 + 2]); }
    // Weapons (kind 3): between the plain lobe and that of all other metal, more the more strongly their maps say so; the switch (2 more in the reflectance) makes them like the rest.
    { const auto At = [&](size_t i, const std::vector<float>& o) { return o[((size_t)kW * (kH / 2) - kW * (kH / 2) % n + i + n * 4) * 4 + 1]; }; const float gun = At(n - 2, light), blade = At(n - 1, light), steel = At(1, light); Check(gun > 1.2f && gun < 0.65f * steel && blade > gun, "a black pistol reflects x %.2f, a bright blade x %.2f, other dark steel x %.2f", gun, blade, steel);
      in.cb11[6] = 2.6f; std::vector<float> same; RunComposite(code, in, same); Check(fabsf(At(0, same) - At(0, light)) < 1e-3f && At(n - 2, same) > 1.5f * gun, "switched off: the pistol x %.2f, dark steel as before", At(n - 2, same)); }
}

// A scene whose composite output is the environment weight itself: nothing but the cube map term, cube colour 1,
// envmap scale 1, diffuse light 1 (stored 1/3). Column -> n.v, row -> gloss.
static void TestWeight()
{
    Say("\n== 3. weight of the cube map by view angle and gloss (read back from the shaders; envmap scale 1, diffuse light 1) ==");
    const Variant* v = nullptr; for (auto& x : g_variants) if (x.name == "comp_20") v = &x;
    if (!v) { Check(false, "comp_20 not in composite_variants.tsv"); return; }
    static const float nvs[8] = { 0.05f, 0.15f, 0.3f, 0.45f, 0.6f, 0.75f, 0.9f, 1.0f };
    static const float glosses[6] = { 0.0f, 0.2f, 0.4f, 0.6f, 0.8f, 1.0f };
    struct Build { const char* name; int model; const char* more; };
    static const Build builds[] = {
        { "the game (original bytecode)", -1, "" },
        { "GGX, default (GGX_ENV_MODEL 1, GGX_ENV_UNCOUPLE 1): E(n.v) / max(1 - E, 0.25)", 1, "" },
        { "GGX_ENV_MODEL 1, GGX_ENV_UNCOUPLE 0: E(n.v)", 1, ";GGX_ENV_UNCOUPLE=0" },
        { "GGX_ENV_MODEL 2, GGX_ENV_UNCOUPLE 0: the game's weight * E(n.v) / Eavg", 1, ";GGX_ENV_MODEL=2;GGX_ENV_UNCOUPLE=0" },
        { "GGX_ENV_MODEL 1 with GGX_MULTISCATTER, GGX_ENV_UNCOUPLE 0", 1, ";GGX_ENV_UNCOUPLE=0;GGX_MULTISCATTER=1" } };
    std::mt19937 rng(7);
    for (float strength : { 0.25f, 1.0f })
    {
        Inputs in; in.Init();
        for (UINT y = 0; y < kH; ++y)
            for (UINT x = 0; x < kW; ++x)
            {
                size_t p = (size_t)y * kW + x;
                float nv = nvs[std::min<UINT>(x * 8 / kW, 7)], gloss = glosses[std::min<UINT>(y * 6 / kH, 5)];
                float ray[3]; in.Ray(x, y, ray); float len = sqrtf(ray[0] * ray[0] + ray[1] * ray[1] + 1);
                float V[3] = { -ray[0] / len, -ray[1] / len, -1 / len };
                float T[3] = { V[2], 0, -V[0] }; float tl = sqrtf(T[0] * T[0] + T[2] * T[2]); T[0] /= tl; T[2] /= tl;     // perpendicular to V
                float s = sqrtf(1 - nv * nv); float N[3] = { nv * V[0] + s * T[0], nv * V[1] + s * T[1], nv * V[2] + s * T[2] };
                in.SetNormal(p, N); in.SetDepth(p, 500.0f, false);
                in.tex[2][p * 4 + 1] = 1.0f / 255.0f; in.tex[2][p * 4 + 2] = sqrtf(0.02f);
                in.tex[3][p * 4] = gloss; in.tex[3][p * 4 + 1] = strength; in.tex[3][p * 4 + 3] = 1.0f;
                in.tex[5][p * 4] = in.tex[5][p * 4 + 1] = in.tex[5][p * 4 + 2] = 1.0f / 3.0f;
            }
        in.Upload(); in.cubes = MakeCubes(rng, true);
        in.Row12(12, 1, 0, 0, 0); in.Row12(13, 0, 1, 0, 0); in.Row12(14, 0, 0, 1, 0);
        std::vector<float> game;
        for (auto& b : builds)
        {
            Bytes code; if (b.model < 0) code = v->original; else if (!BuildComposite(*v, b.model, code, b.more)) { Check(false, "%s does not compile", b.name); continue; }
            std::vector<float> out; if (!RunComposite(code, in, out)) continue;
            if (b.model < 0) game = out;
            Say("specular strength %.2f, %s", strength, b.name);
            std::string head = "    gloss \\ n.v"; for (float nv : nvs) { char c[24]; snprintf(c, sizeof c, " %7.2f", nv); head += c; } Say("%s", head.c_str());
            double top = 0; bool finite = true;
            for (UINT r = 0; r < 6; ++r)
            {
                char c[24]; snprintf(c, sizeof c, "    %5.1f      ", glosses[r]); std::string line = c;
                for (UINT k = 0; k < 8; ++k)
                {
                    UINT x = k * kW / 8 + kW / 16, y = r * kH / 6 + kH / 12; float w = out[((size_t)y * kW + x) * 4];
                    snprintf(c, sizeof c, " %7.3f", w); line += c; top = std::max(top, (double)w); if (!(w == w) || w < 0) finite = false;
                }
                Say("%s", line.c_str());
            }
            if (b.model >= 0 && !strstr(b.more, "MODEL=2"))
                Check(finite && top <= (strstr(b.more, "UNCOUPLE=0") ? 1.0001 : 4.0001), "%s: weight finite, never negative, at most %.3f (bound %s)", b.name, top, strstr(b.more, "UNCOUPLE=0") ? "1: no more than arrives" : "4 = 1 / 0.25");
            else if (b.model >= 0) Check(finite, "%s: weight finite, never negative, at most %.3f", b.name, top);
        }
    }
}

int main(int argc, char** argv)
{
    if (argc < 4) { printf("usage: composite_test <rhi\\lighting> <bytecode folder> <output folder>\n"); return 2; }
    char full[MAX_PATH];
    GetFullPathNameA(argv[1], MAX_PATH, full, nullptr); g_lighting = full;
    GetFullPathNameA(argv[2], MAX_PATH, full, nullptr); g_shaders = full;
    GetFullPathNameA(argv[3], MAX_PATH, full, nullptr); g_out = full;
    CreateDirectoryA(g_out.c_str(), nullptr);
    g_report = fopen((g_out + "\\composite_report.txt").c_str(), "w");
    if (!CreateDevice()) { Say("no Direct3D 11 device"); return 1; }
    static const char vs[] = "float4 main(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.5, 1.0); }";
    ComPtr<ID3DBlob> code, errors;
    if (FAILED(D3DCompile(vs, sizeof vs - 1, "vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &code, &errors))) { Say("vertex shader failed"); return 1; }
    g_device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g_vs);
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX;
    g_device->CreateSamplerState(&sd, &g_point); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; g_device->CreateSamplerState(&sd, &g_linear);
    if (!LoadCompositeVariants()) return 1;
    Say("%zu composite builds from composite_variants.tsv", g_variants.size());
    TestCompatibility();
    TestParity();
    TestWeight();
    TestMetal(argc > 4 ? argv[4] : nullptr);
    HRESULT removed = g_device->GetDeviceRemovedReason();
    Check(removed == S_OK, "device still present at the end (0x%08x)", (unsigned)removed);
    Say("\n%s: %d failure(s)", g_failures ? "FAILED" : "ALL PASSED", g_failures);
    if (g_report) fclose(g_report);
    return g_failures ? 1 : 0;
}
