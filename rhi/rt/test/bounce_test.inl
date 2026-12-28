// The radiance cache part of rt_test (rhi\rt\rt_cache.*; docs\port\rt_bounces.md). Included by rt_test.cpp after
// restir_test.inl, so it uses that file's frames (Frame, RFrame: both call BounceAttach / BounceUpdate below), pictures
// and checks. Everything on the half-resolution trace grid, against path-traced references with a set number of
// bounces (bounce_test.hlsl):
//   the furnace (a closed room, every surface reflecting 0.8 and giving off 0.2: the answer is 1 everywhere);
//   two rooms and a doorway, a lamp in one: how many bounces the cache is worth in the other; the door shut: nothing
//   through the wall, with the floor, ceiling and side walls running under and past it; the lamp behind the camera;
//   the lamp switched off and the door shut (frames to follow); the camera walking through the door; a still view;
//   memory and GPU time.
#include "../rt_cache.h"
#include "bounce_test_pathref_cs.h"

static rtp::RadianceCache cache; static bool cacheOn = false; static UINT pathBounces = 0, pathSeed = 0, pathCount = 32;
static ComPtr<ID3D12PipelineState> psoPathRef; static ComPtr<ID3D12Resource> gPath;
static const float kCacheOrigin[3] = { 1234.5f, -777.25f, 333.0f };   // (the test's scene space is the world; any fixed offset must do)

static void BounceAttach(rtp::Frame& f) { if (cacheOn) cache.Attach(f, kCacheOrigin); }
static void BounceUpdate(const rtp::Frame& f, bool begun)
{
    if (pathBounces) {   // the reference, into gPath (the frame is the old pass's: Begin has bound it)
        ID3D12Resource* none[6] = {}; ID3D12Resource* out[3] = { gPath.Get() };
        Transition(gPath.Get(), kRead, kWrite);
        passes.Custom(list.Get(), psoPathRef.Get(), "(test) path reference", (W + 1) / 2, (H + 1) / 2, none, out, pathBounces | (pathCount << 8), ++pathSeed, true);
        Transition(gPath.Get(), kWrite, kRead);
    }
    if (!cacheOn) return;
    if (!begun) passes.Bind(list.Get(), f);
    cache.Update(list.Get(), passes);
}
static void BounceInit()
{
    UINT log2Cells = 19; if (const char* e = getenv("RT_RC_CELLS")) log2Cells = (UINT)atoi(e);
    if (!cache.Init(dev.Get(), passes.RootSignature(), log2Cells)) { printf("FAILED: cache.Init: %s\n", cache.Error()); exit(2); }
    D3D12_COMPUTE_PIPELINE_STATE_DESC d = {}; d.pRootSignature = passes.RootSignature();
    d.CS.pShaderBytecode = kBounceTestPathrefCs; d.CS.BytecodeLength = sizeof kBounceTestPathrefCs; Check(dev->CreateComputePipelineState(&d, IID_PPV_ARGS(&psoPathRef)), "path reference pipeline");
    gPath = Texture((W + 1) / 2, (H + 1) / 2, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, kRead);
    rtp::CacheSettings& s = cache.settings;   // (environment: for trying values)
    if (const char* e = getenv("RT_RC_CELL")) s.cell = (float)atof(e); if (const char* e = getenv("RT_RC_HISTORY")) s.history = (UINT)atoi(e); if (const char* e = getenv("RT_RC_BUDGET")) s.budget = (UINT)atoi(e);
    if (const char* e = getenv("RT_RC_JITTER")) s.jitter = (float)atof(e); if (const char* e = getenv("RT_RC_LEVELDIST")) s.levelDistance = (float)atof(e); if (const char* e = getenv("RT_RC_SAMPLES")) s.maxSamples = (UINT)atoi(e); if (const char* e = getenv("RT_RC_VIS")) s.visibility = atoi(e) != 0; if (const char* e = getenv("RT_RC_CHECKALL")) s.checkEveryHit = atoi(e) != 0;
}

// ---- scene 4: two rooms 600 x 600 x 300 side by side along x, the wall between them 8 thick with a doorway. The
// floor, the ceiling and the two long walls are each ONE box running past the wall between the rooms, so cache cells
// lie across it. Room A (x < 0) has a spot lamp that points away from the doorway at its red end wall: nothing in
// room B, and nothing of the wall between, gets direct light.
static const float kBx = 40000; static size_t iBPlug = 0;
static void BounceSceneObjects()
{
    auto box = [](float r, float g, float b, float x0, float x1, float y0, float y1, float z0, float z1) -> Object& {
        Object& o = Add(r, g, b); o.scene = 4; Box(o, { kBx + (x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2 }, { (x1 - x0) / 2, 0, 0 }, { 0, (y1 - y0) / 2, 0 }, { 0, 0, (z1 - z0) / 2 }); return o; };
    box(0.6f, 0.6f, 0.6f, -620, 628, -320, 320, -20, 0); box(0.75f, 0.75f, 0.75f, -620, 628, -320, 320, 300, 320);          // floor, ceiling
    box(0.7f, 0.7f, 0.7f, -620, 628, -320, -300, 0, 300); box(0.7f, 0.7f, 0.7f, -620, 628, 300, 320, 0, 300);                // the long walls
    box(0.75f, 0.3f, 0.2f, -620, -600, -300, 300, 0, 300); box(0.7f, 0.7f, 0.7f, 608, 628, -300, 300, 0, 300);               // room A's end wall (red), room B's
    box(0.7f, 0.7f, 0.7f, 0, 8, -300, -kDoorHalf, 0, 300); box(0.7f, 0.7f, 0.7f, 0, 8, kDoorHalf, 300, 0, 300); box(0.7f, 0.7f, 0.7f, 0, 8, -kDoorHalf, kDoorHalf, kDoorTop, 300);   // the wall between
    iBPlug = objects.size(); { Object& o = box(0.7f, 0.7f, 0.7f, 0, 8, -kDoorHalf, kDoorHalf, 0, kDoorTop); o.on = false; }  // the door
}
static rtp::Light TwoRoomLamp()
{
    rtp::Light l = PointLight({ kBx - 200, 0, 200 }, 900, 40, 34, 26); const V3 a = Norm({ -1, 0, -0.3f });
    l.flags = rtp::LIGHT_SPOT; l.axis[0] = a.x; l.axis[1] = a.y; l.axis[2] = a.z; l.cosOuter = 0.2f; l.exponent = 1; return l;
}
static Camera CameraInB() { Camera c; c.fov = 75; c.eye = { kBx + 520, -220, 170 }; c.target = { kBx + 60, 120, 110 }; c.Update(); return c; }     // from room B's far corner at the wall between and the doorway
static Camera CameraInA() { Camera c; c.fov = 75; c.eye = { kBx - 330, -150, 160 }; c.target = { kBx, 120, 120 }; c.Update(); return c; }          // in room A, its back to the lamp's light, at the unlit side of the wall between

// ---- helpers ---------------------------------------------------------------------------------------------------------
enum { B_OFF = 0, B_MISSES = 1, B_ALWAYS = 2 };
static void BMode(int mode, bool everyBounce = true) { cacheOn = mode != B_OFF; cache.settings.mode = mode == B_ALWAYS ? 2u : 1u; cache.settings.everyBounce = everyBounce; }
static void BReset(bool useRestir) { if (useRestir) restir.ResetHistory(); else passes.ResetHistory(); cache.Reset(); frameIndex = 5000; }
static Img BRun(const Camera& cam, const Opt& o, bool useRestir, int frames) { for (int i = 0; i < frames; ++i) RFrame(cam, cam, o, useRestir); return RHalf(useRestir); }
static Img BStill(const Camera& cam, const Opt& o, bool useRestir, int frames) { BReset(useRestir); return BRun(cam, o, useRestir, frames); }
// the path-traced reference: `bounces` reflections at most, 32 paths x `dispatches` a pixel
static Img PathRef(const Camera& cam, Opt o, UINT bounces, int dispatches = 8)
{
    const bool was = cacheOn; cacheOn = false; o.denoise = false; o.flags &= ~rtp::FLAG_FEEDBACK; Img sum;
    for (int i = 0; i < dispatches; ++i) { pathBounces = bounces; RFrame(cam, cam, o, false); pathBounces = 0; Accumulate(sum, ReadBack(gPath.Get())); }
    Scale(sum, 1.0f / dispatches); cacheOn = was; return sum;
}
// the cache's own light at the visible surfaces (its debug view through the old pass, no denoiser)
static Img CacheView(const Camera& cam, Opt o) { o.denoise = false; cache.settings.debug = 1; RFrame(cam, cam, o, false); cache.settings.debug = 0; return RHalf(false); }
// one more frame without the denoiser: what the pass made before it
static Img BRaw(const Camera& cam, Opt o, bool useRestir) { o.denoise = false; RFrame(cam, cam, o, useRestir); return useRestir ? Crop(ReadBack(restir.Raw()), TraceW(RView()), TraceH(RView())) : RHalf(false); }
static double MaxLum(const Img& a) { double m = 0; for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) m = std::max(m, (double)Lum(a.at(x, y))); return m; }
// mean luma over the trace pixels whose surface point satisfies `inside`
template <class F> static double RegionLum(const Img& im, const Img& depth, const Camera& cam, F inside, long* count = nullptr)
{
    double s = 0; long n = 0;
    for (int y = 0; y < im.h; ++y) for (int x = 0; x < im.w; ++x) { float d = depth.at(x * 2, y * 2)[0]; if (d >= 0.99999f) continue;
        if (!inside(cam.Unproject(x * 2 + 0.5f, y * 2 + 0.5f, d))) continue; s += Lum(im.at(x, y)); ++n; }
    if (count) *count = n; return n ? s / n : 0;
}
// how many bounces a mean is worth: where it falls among the references' means (1, 2, 4, 8, 16 bounces), by the
// geometric shape of the series between them
static double BouncesWorth(double v, const double ref[5])
{
    static const double nb[5] = { 1, 2, 4, 8, 16 };
    if (v <= ref[0]) return v / ref[0];
    for (int k = 1; k < 5; ++k) if (v <= ref[k]) { double t = (v - ref[k - 1]) / (ref[k] - ref[k - 1]); return nb[k - 1] * std::pow(nb[k] / nb[k - 1], t); }
    return 16;
}

// sum of |difference of 16 x 16 block means| over the sum of the reference's: what is left when pixel noise (the reference's too) is averaged away
static double BlockError16(const Img& a, const Img& ref)
{
    double s = 0, r = 0;
    for (int y = 0; y + 16 <= ref.h; y += 16) for (int x = 0; x + 16 <= ref.w; x += 16) { double ma = 0, mr = 0; for (int j = 0; j < 16; ++j) for (int i = 0; i < 16; ++i) { ma += Lum(a.at(x + i, y + j)); mr += Lum(ref.at(x + i, y + j)); } s += std::fabs(ma - mr); r += mr; }
    return s / r;
}
static double BTime(const Camera& cam, const Opt& o, bool useRestir, int n, const RView& rv, double* update = nullptr)
{
    for (int i = 0; i < 12; ++i) RFrame(cam, cam, o, useRestir, rv);
    std::map<std::string, double> least;
    for (int i = 0; i < n; ++i) { passMs.clear(); passOrder.clear(); timedFrames = 0; timing = true; RFrame(cam, cam, o, useRestir, rv); timing = false;
        for (auto& p : passMs) { auto it = least.find(p.first); if (it == least.end() || p.second < it->second) least[p.first] = p.second; } }
    double total = 0; for (auto& p : least) total += p.second;
    if (update) *update = least.count("gi cache update") ? least["gi cache update"] : 0;
    return total;
}
// cells in use, and those asked for in the last two frames, read from the table
static void CacheCount(long* used, long* live)
{
    ID3D12Resource* t = cache.Table(); const UINT64 bytes = (UINT64)(cache.Cells() + 1) * 48;
    ComPtr<ID3D12Resource> rb = Buffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    Transition(t, kWrite, D3D12_RESOURCE_STATE_COPY_SOURCE); list->CopyBufferRegion(rb.Get(), 0, t, 0, bytes); Transition(t, D3D12_RESOURCE_STATE_COPY_SOURCE, kWrite); Run();
    const UINT* p = nullptr; Check(rb->Map(0, nullptr, reinterpret_cast<void**>(const_cast<UINT**>(&p))), "map cache"); UINT newest = 0; *used = *live = 0;
    for (UINT i = 0; i < cache.Cells(); ++i) if (p[i * 12]) newest = std::max(newest, p[i * 12 + 1]);
    for (UINT i = 0; i < cache.Cells(); ++i) if (p[i * 12]) { ++*used; if (newest - p[i * 12 + 1] <= 1) ++*live; }
    rb->Unmap(0, nullptr);
}

static void BounceTiming()
{
    const rtp::CacheSettings base = cache.settings; const rtp::RestirSettings rbase = restir.settings;
    printf("\nradiance cache: GPU time of the whole indirect pass at %ux%u (each pass's least time over 16 frames, the least of three rounds; the card is shared with other work), table %.0f MB (%u cells):\n", RW, RH, cache.Bytes() / 1048576.0, cache.Cells());
    printf("    %-34s %-30s %-10s %-22s %-22s %-18s\n", "", "", "no cache", "cache, screen misses", "cache, every hit", "cells in use / live");
    struct Case { const char* name; Camera c; Opt o; int lights; } cases[3];
    cases[0].name = "the two rooms"; cases[0].c = CameraInB(); cases[0].o.scene = 4; cases[0].o.flags = rtp::FLAG_FEEDBACK; cases[0].o.lights = 1;
    cases[1].name = "the interior, 64 lamps"; cases[1].c = InteriorCamera(); cases[1].o.scene = 1; cases[1].o.flags |= rtp::FLAG_FEEDBACK; cases[1].o.lights = 64;
    cases[2].name = "the street"; cases[2].c = HeavyCamera(); cases[2].o.scene = 2; cases[2].o.flags |= rtp::FLAG_FEEDBACK; cases[2].o.lights = 64;
    double worst = 0, worstScaled = 0;
    for (int k = 0; k < 3; ++k) {
        Case& cs = cases[k];
        if (k == 0) SetLights({ TwoRoomLamp() }, { kBx, 0, 150 }); else if (k == 1) SetLights(ManyLights(64), { kIx, 0, 150 }); else SetLights(HeavyLights(), cs.c.eye);
        for (int pass = 0; pass < 3; ++pass) {   // the old pass; ReSTIR; ReSTIR with the picture in 0.667 of the targets (2560 x 1440 in 3840 x 2160)
            const bool rs = pass > 0; RView rv; if (pass == 2) rv.scale = 2.0f / 3.0f;
            double ms[3] = {}, up[3] = {}; long used = 0, live = 0;
            // three rounds of the three settings, each setting's least: other work on the card comes in stretches of seconds
            for (int round = 0; round < 3; ++round) for (int m = 0; m < 3; ++m) { BMode(m); BReset(rs); for (int i = 0; i < 30; ++i) RFrame(cs.c, cs.c, cs.o, rs, rv); double u = 0, t = BTime(cs.c, cs.o, rs, 16, rv, &u);
                if (!round || t < ms[m]) { ms[m] = t; up[m] = u; } if (m == 2 && round == 2) CacheCount(&used, &live); }
            printf("    %-34s %-30s %.3f ms   %.3f ms (+%.3f)      %.3f ms (+%.3f)      %ld / %ld     (the update alone: %.3f, %.3f)\n", cs.name, pass == 0 ? "old pass" : pass == 1 ? "ReSTIR" : "ReSTIR, picture 0.667 of targets",
                   ms[0], ms[1], ms[1] - ms[0], ms[2], ms[2] - ms[0], used, live, up[1], up[2]);
            (pass == 2 ? worstScaled : worst) = std::max(pass == 2 ? worstScaled : worst, std::max(ms[1] - ms[0], ms[2] - ms[0]));
        }
    }
    BMode(B_OFF); cache.settings = base; restir.settings = rbase;
    if (RW == 3840 && RH == 2160) Expect(worst <= 0.5 && worstScaled <= 0.5, "at 3840 x 2160 the cache adds at most 0.5 ms to the indirect pass: worst %.3f ms; with the picture in 0.667 of the targets %.3f ms", worst, worstScaled);
    SetLights({ PointLight({ -150, 200, 300 }, 450, 4.0f, 3.2f, 2.0f) }, { 0, 0, 0 });
}

// (for choosing defaults: RT_BOUNCE_TUNE=1 with RT_RC_* set prints one line of figures for room B and returns)
static void BounceTune()
{
    const V3 centre = { kBx, 0, 150 }; SetLights({ TwoRoomLamp() }, centre); Opt q; q.scene = 4; q.lights = 1; q.flags = 0; Camera b = CameraInB();
    Img ra = PathRef(b, q, 16), rb = PathRef(b, q, 16), ref = ra; Accumulate(ref, rb); Scale(ref, 0.5f);
    printf("tune: cell %.0f history %u budget %u jitter %.2f samples %u | reference noise %.4f |", cache.settings.cell, cache.settings.history, cache.settings.budget, cache.settings.jitter, cache.settings.maxSamples, 0.5 * BlockError16(ra, rb));
    for (int rs = 0; rs < 2; ++rs) { BMode(B_ALWAYS); Img a = BStill(b, q, rs != 0, 199); RFrame(b, b, q, rs != 0); Img a2 = RHalf(rs != 0);
        Img avg; for (int i = 0; i < 16; ++i) { RFrame(b, b, q, rs != 0); Accumulate(avg, RHalf(rs != 0)); } Scale(avg, 1.0f / 16);
        printf(" %s: mean %.4f of ref, blocks %.4f, 16-frame average blocks %.4f, change a frame %.4f blocks %.4f |", rs ? "ReSTIR" : "old", MeanLum(a2) / MeanLum(ref), BlockError16(a2, ref), BlockError16(avg, ref), RelError(a2, a), BlockError16(a2, a)); }
    { Img c0 = CacheView(b, q), c1 = CacheView(b, q); long used = 0, live = 0; CacheCount(&used, &live); printf(" cells: change a frame %.4f, live %ld |", RelError(c1, c0), live); }
    { BMode(B_ALWAYS); Img before = BStill(b, q, false, 200); double m0 = MeanLum(before); Opt off = q; off.lights = 0; printf(" lamp off, left after 8/16/32/64:"); for (int i = 1; i <= 64; ++i) { RFrame(b, b, off, false); if (i == 8 || i == 16 || i == 32 || i == 64) printf(" %.3f", MeanLum(RHalf(false)) / m0); } }
    printf("\n"); BMode(B_OFF);
}

// ---- 8. the cache in some places only, its cells small round a point that is not the camera (the classic view outdoors: F4RHI_CLASSIC_BOUNCES) ----
static void PlacesTests(const std::string& out)
{
    const rtp::CacheSettings base = cache.settings; const V3 centre = { kBx, 0, 150 }; SetLights({ TwoRoomLamp() }, centre); Opt q; q.scene = 4; q.lights = 1; q.flags = 0; const Camera b = CameraInB();
    // a map of 64 x 64 cells of 64 units over both rooms; its corner in the cache's space (the test's plus kCacheOrigin)
    rtp::CacheSettings m = base; m.placesOn = true; m.placesCell = 64; m.placesAt[0] = std::floor((kBx + kCacheOrigin[0]) / 64) * 64 - 2048; m.placesAt[1] = std::floor(kCacheOrigin[1] / 64) * 64 - 2048;
    const auto fill = [&](auto in) { for (UINT& w : m.places) w = 0; for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) if (in(m.placesAt[0] + (x + 0.5f) * 64 - kCacheOrigin[0] - kBx, m.placesAt[1] + (y + 0.5f) * 64 - kCacheOrigin[1])) m.places[2 * y + (x >> 5)] |= 1u << (x & 31); };
    const auto raw = [&](int mode, const Camera& c, const rtp::CacheSettings& s, long* live) { cache.settings = s; BMode(mode); BStill(c, q, false, 200); Img sum; for (int i = 0; i < 16; ++i) Accumulate(sum, BRaw(c, q, false)); Scale(sum, 1.0f / 16); long used = 0; if (live) CacheCount(&used, live); return sum; };
    long lNone = 0, lAll = 0, lFull = 0, lA = 0, lFar = 0, lNear = 0; Img off = raw(B_OFF, b, base, nullptr); fill([](float, float) { return false; }); Img none = raw(B_ALWAYS, b, m, &lNone); fill([](float, float) { return true; }); Img full = raw(B_ALWAYS, b, m, &lFull); Img all = raw(B_ALWAYS, b, base, &lAll);
    fill([](float x, float) { return x < -64; }); Img a = raw(B_ALWAYS, b, m, &lA);
    printf("the cache in some places only (room B, before the denoiser, 16 frames): no cache %.5f; a map with no place %.5f (cells asked for: %ld); every place %.5f (%ld), without a map %.5f (%ld); room A alone %.5f (%ld)\n", MeanLum(off), MeanLum(none), lNone, MeanLum(full), lFull, MeanLum(all), lAll, MeanLum(a), lA);
    Expect(RelError(none, off) < 1e-6 && lNone == 0, "a map with no place in it: the picture without the cache, pixel for pixel (difference %.7f), and no cell is made (%ld)", RelError(none, off), lNone);
    Expect(std::fabs(MeanLum(full) / MeanLum(all) - 1) < 0.01 && std::fabs((double)lFull / lAll - 1) < 0.02, "a map with every place in it: the cache as it is without a map (%.4f of its light, %ld cells against %ld)", MeanLum(full) / MeanLum(all), lFull, lAll);
    Expect(MeanLum(a) > MeanLum(off) * 1.02 && MeanLum(a) < 0.9 * MeanLum(all) && lA < lAll, "one room alone: between the two (%.5f), with fewer cells (%ld)", MeanLum(a), lA);
    // seen from 5300 units away, as the classic view is: cells sized by the camera are 128 units, by the player 16
    { rtp::CacheSettings s = base; Img x = raw(B_ALWAYS, b, s, nullptr); s.nearOn = true; s.nearAt[0] = b.eye.x; s.nearAt[1] = b.eye.y; s.nearAt[2] = b.eye.z; Img y = raw(B_ALWAYS, b, s, nullptr); Expect(BlockError16(x, y) < 0.04 && std::fabs(MeanLum(x) / MeanLum(y) - 1) < 0.03, "cells sized by a point where the camera is: the picture as it was (%.4f of its light, %.4f from it in blocks; the same picture made twice: %.4f)", MeanLum(y) / MeanLum(x), BlockError16(x, y), BlockError16(raw(B_ALWAYS, b, base, nullptr), x));
      s.nearAt[1] = b.eye.y - 5300; Img z = raw(B_ALWAYS, b, s, &lFar); s.nearAt[1] = b.eye.y; raw(B_ALWAYS, b, s, &lNear); Img ref = PathRef(b, q, 16);
      printf("    cells sized by a point 5300 units away: %ld, picture %.4f of the 16-bounce reference, %.4f from it in blocks; by the player in the room: %ld, %.4f, %.4f\n", lFar, MeanLum(z) / MeanLum(ref), BlockError16(z, ref), lNear, MeanLum(y) / MeanLum(ref), BlockError16(y, ref));
      Expect(lNear > 4 * lFar && BlockError16(y, ref) < BlockError16(z, ref), "cells are the smallest round the player, however far the camera is: %ld against %ld, and nearer the reference (%.4f against %.4f in blocks)", lNear, lFar, BlockError16(y, ref), BlockError16(z, ref)); }
    // how long it takes to settle: the cache empty (after a coc), the room as it stands. Mean of what the pass makes, each frame against the settled one
    { cache.settings = m; for (UINT& w : cache.settings.places) w = ~0u; BMode(B_ALWAYS); BReset(false); double at[7] = {}; const int when[7] = { 1, 2, 4, 8, 16, 32, 64 }; for (int i = 1, k = 0; i <= 64; ++i) { Img x = BRaw(b, q, false); if (i == when[k]) at[k++] = MeanLum(x); } const double end = MeanLum(all);
      printf("    settling from an empty cache, share of the settled light in frame 1, 2, 4, 8, 16, 32, 64: %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n", at[0] / end, at[1] / end, at[2] / end, at[3] / end, at[4] / end, at[5] / end, at[6] / end); Expect(at[5] / end > 0.9, "settled to 90 %% after 32 frames from nothing (%.3f)", at[5] / end); }
    cache.settings = base; BMode(B_OFF);
}

static void BounceTests(const std::string& out)
{
    if (getenv("RT_BOUNCE_PLACES_ONLY")) { PlacesTests(out); SetLights({ PointLight({ -150, 200, 300 }, 450, 4.0f, 3.2f, 2.0f) }, { 0, 0, 0 }); return; }
    if (getenv("RT_BOUNCE_TUNE")) { BounceTune(); return; }
    printf("\n==== the radiance cache: every bounce, on screen or not (trace grid; cells %.0f units, table %.0f MB) ====\n", cache.settings.cell, cache.Bytes() / 1048576.0);
    const rtp::CacheSettings base = cache.settings; const rtp::RestirSettings rbase = restir.settings;
    static const char* const passName[2] = { "old pass", "ReSTIR" };

    // ---- 1. the furnace --------------------------------------------------------------------------------------------
    // The interior's room with its door shut; every surface reflects 0.8 and gives off 0.2, no lamps: the radiance is
    // 0.2 / (1 - 0.8) = 1 everywhere, whatever the shape. One bounce gives 0.2, n bounces 1 - 0.8^n.
    printf("furnace (a closed room, every surface reflecting 0.8 and giving off 0.2: the answer is 1; one bounce gives 0.2, n bounces 1 - 0.8^n):\n");
    {
        std::vector<rtp::Instance> saved(objects.size()); memcpy(saved.data(), instAt, saved.size() * sizeof(rtp::Instance));
        for (size_t i = 0; i < objects.size(); ++i) { rtp::Instance x = saved[i]; x.tex = ~0u; x.glow = 0; x.albedo[0] = x.albedo[1] = x.albedo[2] = 0.8f; x.emissive[0] = x.emissive[1] = x.emissive[2] = 0.2f; memcpy(&instAt[i], &x, sizeof x); }
        objects[iPlug].on = true; Camera in = InteriorCamera(); Opt o; o.scene = 1; o.lights = 0; o.flags = 0; o.furnace = true;
        const int at[8] = { 1, 8, 16, 32, 64, 128, 256, 400 };
        for (int rs = 0; rs < 2; ++rs) for (int mode = B_MISSES; mode <= B_ALWAYS; ++mode) {
            Opt q = o; if (mode == B_MISSES) q.flags |= rtp::FLAG_FEEDBACK;
            BMode(mode); BReset(rs != 0); double mean[8] = {}, most = 0; Img last;
            for (int i = 1, k = 0; i <= 400; ++i) { RFrame(in, in, q, rs != 0); if (i == at[k]) { last = RHalf(rs != 0); mean[k++] = MeanLum(last); most = std::max(most, MaxLum(last)); } }
            Img cells = CacheView(in, q);
            // before the denoiser: the old pass's pixel is one ray's hit (0.2 + 0.8 x what it took), ReSTIR's a reservoir's estimate
            Img raw; double rawMean = 0; for (int i = 0; i < 8; ++i) { raw = BRaw(in, q, rs != 0); rawMean += MeanLum(raw) / 8; } const double rawMost = MaxLum(raw);
            printf("    %-8s cache at %s: mean after 1, 8, 16, 32, 64, 128, 256, 400 frames: %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f; largest pixel ever %.4f; before the denoiser: mean %.4f, largest %.4f; the cache's cells: mean %.4f, largest %.4f\n", passName[rs],
                   mode == B_MISSES ? "screen misses" : "every hit    ", mean[0], mean[1], mean[2], mean[3], mean[4], mean[5], mean[6], mean[7], most, rawMean, rawMost, MeanLum(cells), MaxLum(cells));
            Expect(std::fabs(MeanLum(cells) - 1) < 0.005 && MaxLum(cells) <= 1.0005, "furnace, %s, cache at %s: the cells converge to the analytic 1 (mean %.4f, within 0.5 %%) and never exceed it (largest %.4f)", passName[rs], mode == B_MISSES ? "screen misses" : "every hit", MeanLum(cells), MaxLum(cells));
            if (!rs) Expect(rawMost <= 1.001 && rawMean <= 1.001 && rawMean > (mode == B_ALWAYS ? 0.995 : 0.95), "    and so does the pass before its denoiser: mean %.4f, largest pixel %.4f", rawMean, rawMost);
            else Expect(std::fabs(rawMean - 1) < 0.03, "    and ReSTIR's estimate before its denoiser has the mean: %.4f (its single pixels are estimates with noise: largest %.4f)", rawMean, rawMost);
            Expect(mean[7] <= 1.005 && mean[7] > 0.94, "    the denoised picture: %.4f, not over 1 (the denoisers' 16-bit history stalls a little under a rising value: see the document)", mean[7]);
            if (rs == 0 && mode == B_ALWAYS) SavePng(out + "bounce_furnace.png", last, 1, 0.8f);
        }
        { BMode(B_ALWAYS, false); BStill(in, o, false, 64); double two = 0; for (int i = 0; i < 8; ++i) two += MeanLum(BRaw(in, o, false)) / 8; Expect(std::fabs(two - 0.36) < 0.004, "furnace, the cache holding one bounce: two bounces in all, 0.2 + 0.8 x 0.2 = 0.36: %.4f before the denoiser", two); }
        { BMode(B_OFF); Img one = BStill(in, o, false, 64); Opt f = o; f.flags |= rtp::FLAG_FEEDBACK; Img fb = BStill(in, f, false, 400);
          printf("    without the cache: one bounce %.4f (0.2); with last frame's indirect light at on-screen hits, after 400 frames: %.4f\n", MeanLum(one), MeanLum(fb)); }
        // the look control is outside the cache's own loop: it scales what hits take, and cannot make the cache run away
        { cache.settings.scale = 2; BMode(B_ALWAYS); BStill(in, o, false, 300); double s = 0; for (int i = 0; i < 8; ++i) s += MeanLum(BRaw(in, o, false)) / 8; Img cells = CacheView(in, o); cache.settings = base;
          Expect(std::fabs(s - 1.8) < 0.02 && MaxLum(cells) <= 1.0005, "the look control (x2) scales the bounced term only (0.2 + 0.8 x 2 x 1 = 1.8: %.3f before the denoiser) and leaves the cache at the physical value (largest cell %.4f)", s, MaxLum(cells)); }
        BMode(B_OFF); objects[iPlug].on = false; memcpy(instAt, saved.data(), saved.size() * sizeof(rtp::Instance));
    }

    if (getenv("RT_BOUNCE_FURNACE_ONLY")) return;
    // ---- 2. two rooms and a doorway --------------------------------------------------------------------------------
    printf("two rooms and a doorway, the lamp in room A pointing away from it (means of the indirect light; the references are path-traced, 256 paths a pixel):\n");
    const V3 centre = { kBx, 0, 150 }; SetLights({ TwoRoomLamp() }, centre);
    Opt q; q.scene = 4; q.lights = 1; q.flags = 0; Opt qf = q; qf.flags |= rtp::FLAG_FEEDBACK;
    struct View { const char* name; const char* png; Camera c; } views[2] = { { "seen from room B (no direct light anywhere in the picture but through the doorway)", "roomB", CameraInB() }, { "in room A, the lamp's light behind the camera", "behind", CameraInA() } };
    Img refB16, depthB; double settledB = 0;
    for (int v = 0; v < 2; ++v) {
        const Camera& c = views[v].c; static const UINT nb[5] = { 1, 2, 4, 8, 16 }; Img ref[5]; double rm[5];
        for (int k = 0; k < 5; ++k) { ref[k] = PathRef(c, q, nb[k]); rm[k] = MeanLum(ref[k]); }
        Img depth = ReadBack(gDepth.Get());
        printf("    %s\n        path-traced, 1 / 2 / 4 / 8 / 16 bounces: %.4f %.4f %.4f %.4f %.4f\n", views[v].name, rm[0], rm[1], rm[2], rm[3], rm[4]);
        for (int k = 0; k < 5; ++k) if (k != 3) SavePng(out + "bounce_" + views[v].png + "_reference_" + std::to_string(nb[k]) + ".png", ref[k], 1, v == 0 ? 6.0f : 1.5f);
        struct Row { const char* name; int mode; bool every, feedback, rs; const char* png; } rows[] = {
            { "old pass, one bounce", B_OFF, true, false, false, "one" }, { "old pass, last frame's light at on-screen hits", B_OFF, true, true, false, "feedback" },
            { "old pass, cache holding one bounce", B_ALWAYS, false, false, false, nullptr }, { "old pass, cache at screen misses", B_MISSES, true, true, false, "cache_misses" },
            { "old pass, cache at every hit", B_ALWAYS, true, false, false, "cache" },
            { "ReSTIR, last frame's light at on-screen hits", B_OFF, true, true, true, nullptr }, { "ReSTIR, cache at screen misses", B_MISSES, true, true, true, nullptr }, { "ReSTIR, cache at every hit", B_ALWAYS, true, false, true, "cache_restir" } };
        double worth[8] = {}, err[8] = {}, rawWorth[8] = {};
        for (int r = 0; r < 8; ++r) { const Row& w = rows[r]; BMode(w.mode, w.every); Img im = BStill(c, w.feedback ? qf : q, w.rs, 300); double m = MeanLum(im); worth[r] = BouncesWorth(m, rm); err[r] = BlockError16(im, ref[4]);
            double rawMean = 0; for (int i = 0; i < 32; ++i) rawMean += MeanLum(BRaw(c, w.feedback ? qf : q, w.rs)) / 32; rawWorth[r] = BouncesWorth(rawMean, rm);
            printf("        %-48s mean %.4f = %.3f of the 16-bounce reference, worth %.1f bounces; in 16 x 16 blocks %.4f from that reference; before the denoiser: mean %.4f, worth %.1f\n", w.name, m, m / rm[4], worth[r], err[r], rawMean, rawWorth[r]);
            if (w.png) SavePng(out + "bounce_" + views[v].png + "_" + w.png + ".png", im, 1, v == 0 ? 6.0f : 1.5f);
            if (v == 0 && r == 4) { settledB = m; refB16 = ref[4]; depthB = depth; } }
        { BMode(B_ALWAYS); BStill(c, q, false, 200); Img cells = CacheView(c, q); SavePng(out + "bounce_" + views[v].png + "_cells.png", cells, 1, v == 0 ? 6.0f : 1.5f); }
        Expect(rm[1] > 1.1 * rm[0] && rm[3] > 1.05 * rm[1], "%s: the references differ enough to tell bounces apart: %.4f, %.4f, %.4f, %.4f, %.4f", views[v].png, rm[0], rm[1], rm[2], rm[3], rm[4]);
        Expect(std::fabs(rawWorth[2] - 2) < 0.35, "%s: the cache holding one bounce gives the two-bounce reference: worth %.2f bounces before the denoiser (%.2f after)", views[v].png, rawWorth[2], worth[2]);
        Expect(worth[4] >= 6 && rawWorth[4] >= 8 && err[4] < 0.15 && worth[7] >= 8 && err[7] < 0.06, "%s: the cache at every hit is worth at least 8 bounces (old pass %.1f before its denoiser and %.1f after, ReSTIR %.1f) and the picture, in blocks, is near the 16-bounce reference (old pass %.4f < 0.15, ReSTIR %.4f < 0.06)", views[v].png, rawWorth[4], worth[4], worth[7], err[4], err[7]);
        Expect(worth[3] >= 5 && worth[6] >= 6, "%s: the cache at screen misses only, with last frame's light on screen, is worth at least 5 and 6 (old pass %.1f, ReSTIR %.1f; without the cache %.1f, %.1f)", views[v].png, worth[3], worth[6], worth[1], worth[5]);
        // the wall between the rooms, seen from B: no ray from it reaches anything the lamp lights, so one bounce is nothing
        if (v == 0) { auto wall = [](V3 p) { return p.x > kBx + 7.5f && p.x < kBx + 8.5f && std::fabs(p.y) > kDoorHalf + 20; }; long n = 0;
            BMode(B_ALWAYS); Img im = BStill(c, q, false, 300); double a = RegionLum(im, depth, c, wall, &n), r1 = RegionLum(ref[0], depth, c, wall), r2 = RegionLum(ref[1], depth, c, wall), r3 = RegionLum(ref[2], depth, c, wall), r16 = RegionLum(ref[4], depth, c, wall);
            printf("        room B's side of the wall between (%ld pixels): references with 1 / 2 / 4 / 16 bounces %.5f %.5f %.5f %.5f; the cache %.5f\n", n, r1, r2, r3, r16, a);
            Expect(n > 2000 && r1 < 0.02 * r16 && a > 0.85 * r16 && a < 1.15 * r16, "the far room's unlit wall gets its second and later bounces through the doorway: %.5f against the 16-bounce reference's %.5f (one bounce gives %.5f)", a, r16, r1); }
    }

    // ---- 3. nothing through the wall -------------------------------------------------------------------------------
    // The door shut. Room B is then sealed and dark: whatever its picture shows came through the wall. First the cache is
    // filled from room A (so the cells across the wall's foot have their anchors on the lit side), then the camera is in B.
    printf("the door shut (room B sealed and unlit; the floor, ceiling and long walls run past the wall, so cells lie across it):\n");
    {
        objects[iBPlug].on = true; Camera a = CameraInA(), b = CameraInB(); double leak[2][2] = {}, lit[2] = {}, first[2][2] = {}, firstAll = 0;
        for (int rs = 0; rs < 2; ++rs) for (int vis = 1; vis >= 0; --vis) {
            cache.settings.visibility = vis != 0; BMode(B_ALWAYS); BReset(rs != 0);
            Img ia = BRun(a, q, rs != 0, 120); lit[rs] = MeanLum(ia);
            if (rs) restir.ResetHistory(); else passes.ResetHistory();
            Opt raw = q; raw.denoise = false; RFrame(b, b, raw, rs != 0); first[rs][vis] = MeanLum(rs ? Crop(ReadBack(restir.Raw()), TraceW(RView()), TraceH(RView())) : RHalf(false));   // the first frame from the other side, before any denoiser
            Img ib = BRun(b, q, rs != 0, 120); leak[rs][vis] = MeanLum(ib);
            if (!rs) SavePng(out + (vis ? "bounce_door_shut_roomB.png" : "bounce_door_shut_roomB_no_visibility_test.png"), ib, 1, 6.0f);
        }
        { cache.settings.visibility = true; cache.settings.checkEveryHit = true; BMode(B_ALWAYS); BReset(false); BRun(a, q, false, 120); Opt raw = q; raw.denoise = false; RFrame(b, b, raw, false); firstAll = MeanLum(RHalf(false)); }
        cache.settings = base;
        printf("    mean light in room B: old pass %.6f, ReSTIR %.6f (door open it was %.4f; room A's picture has %.4f); without the anchor test: %.6f, %.6f\n", leak[0][1], leak[1][1], settledB, lit[0], leak[0][0], leak[1][0]);
        printf("    the first frame seen from B, before the denoiser (cells across the wall are open from A's side): old pass %.6f, ReSTIR %.6f; with the anchor ray at every hit %.6f; without the anchor test %.6f\n", first[0][1], first[1][1], firstAll, first[0][0]);
        Expect(first[0][1] < 0.01 * settledB && firstAll < 0.0005 * settledB, "the one-off gap of open cells is small: %.6f in the first frame (under 1 %% of room B's light with the door open), and nothing with the ray at every hit (%.6f)", first[0][1], firstAll);
        Expect(leak[0][1] < 0.002 * settledB && leak[1][1] < 0.002 * settledB, "nothing comes through the wall: room B's light with the door shut is %.6f and %.6f, under 0.2 %% of its light with the door open (%.4f)", leak[0][1], leak[1][1], settledB);
        Expect(leak[0][0] > 20 * leak[0][1] + 1e-5, "and the anchor test is what stops it: %.6f without it against %.6f", leak[0][0], leak[0][1]);
        objects[iBPlug].on = false;
    }

    // ---- 4. response -----------------------------------------------------------------------------------------------
    printf("response, seen from room B (share of the light that has to go still in the picture after 1, 2, 4, 8, 16, 32, 64, 128 frames):\n");
    {
        Camera b = CameraInB(); const int when[8] = { 1, 2, 4, 8, 16, 32, 64, 128 };
        struct Row { const char* name; int mode; bool rs; UINT history; } rows[] = { { "old pass, last frame's light on screen, no cache", B_OFF, false, 4 }, { "old pass, cache at every hit (history 4)", B_ALWAYS, false, 4 }, { "old pass, cache at every hit, history 2", B_ALWAYS, false, 2 },
            { "old pass, cache at every hit, history 8", B_ALWAYS, false, 8 }, { "ReSTIR, cache at every hit (history 4)", B_ALWAYS, true, 4 } };
        double left[2][5][8] = {};
        for (int what = 0; what < 2; ++what) for (int r = 0; r < 5; ++r) {
            const Row& w = rows[r]; cache.settings.history = w.history; BMode(w.mode); Opt on = w.mode == B_OFF ? qf : q;
            Img before = BStill(b, on, w.rs, 200); double m0 = MeanLum(before), m[8] = {};
            Opt off = on; if (what == 0) off.lights = 0; else objects[iBPlug].on = true;
            for (int i = 1, k = 0; i <= 128; ++i) { RFrame(b, b, off, w.rs); if (i == when[k]) m[k++] = MeanLum(RHalf(w.rs)); }
            Img after = BRun(b, off, w.rs, 300); double m1 = MeanLum(after);
            printf("    %-22s %-50s", what ? "the door shut:" : "the lamp switched off:", w.name); for (int k = 0; k < 8; ++k) { left[what][r][k] = (m[k] - m1) / (m0 - m1); printf(" %.3f", left[what][r][k]); } printf("   (settled %.6f from %.4f)\n", m1, m0);
            objects[iBPlug].on = false;
        }
        cache.settings = base;
        Expect(left[0][1][5] < 0.25 && left[0][1][7] < 0.02 && left[1][1][5] < 0.25 && left[1][1][7] < 0.02, "with the cache a lamp switched off and a door shut are followed (a room lit by second and later bounces only, the slowest case): %.3f and %.3f of the light left after 32 frames (< 0.25), %.4f and %.4f after 128 (< 0.02)", left[0][1][5], left[1][1][5], left[0][1][7], left[1][1][7]);
        Expect(left[0][2][4] < left[0][1][4] && left[0][1][4] < left[0][3][4], "the history setting is the control: after 16 frames %.3f (2), %.3f (4), %.3f (8) of the lamp's light is left", left[0][2][4], left[0][1][4], left[0][3][4]);
        Expect(left[0][4][5] < 0.25 && left[1][4][5] < 0.25, "and under ReSTIR: %.3f and %.3f after 32 frames (< 0.25)", left[0][4][5], left[1][4][5]);
    }

    // ---- 5. a still view is steady ---------------------------------------------------------------------------------
    {
        Camera b = CameraInB(); double change[2][2] = {}, cells = 0;
        for (int rs = 0; rs < 2; ++rs) for (int m = 0; m < 2; ++m) { BMode(m ? B_ALWAYS : B_OFF); Img a = BStill(b, m ? q : qf, rs != 0, 199); RFrame(b, b, m ? q : qf, rs != 0); change[rs][m] = RelError(RHalf(rs != 0), a); }
        { BMode(B_ALWAYS); BStill(b, q, false, 200); Img c0 = CacheView(b, q), c1 = CacheView(b, q); cells = RelError(c1, c0); }
        printf("a still view (room B, where the cache is nearly all the light): change of the denoised picture from one frame to the next: old pass %.4f without the cache, %.4f with; ReSTIR %.4f, %.4f; the cells themselves %.4f\n", change[0][0], change[0][1], change[1][0], change[1][1], cells);
        Expect(change[0][1] < 0.01 && change[1][1] < 0.01, "a still view is steady with the cache: %.4f (old pass), %.4f (ReSTIR) change a frame (< 0.01)", change[0][1], change[1][1]);
    }

    // ---- 6. walking through the doorway ----------------------------------------------------------------------------
    printf("walking from room A through the doorway into room B (5 units a frame, 120 frames, looking ahead; the picture of the walk against the picture after standing still 200 frames at the same place):\n");
    {
        for (int rs = 0; rs < 2; ++rs) {
            const int stops[4] = { 45, 70, 95, 120 }; double mWalk[4] = {}, mStill[4] = {}, eStill[4] = {}, worst = 0; Img arrived, settled, ref; long used = 0, live = 0; Camera c0;
            for (int s = 0; s < 4; ++s) {   // one walk for each stop (standing still would spoil the rest of it)
                BMode(B_ALWAYS); BReset(rs != 0); Camera c1; c0 = Camera(); c0.fov = 75; c0.eye = { kBx - 300, 0, 150 }; c0.target = { kBx + 300, 40, 130 }; c0.Update(); c1 = c0;
                for (int i = 0; i < 30; ++i) RFrame(c0, c0, q, rs != 0);
                for (int i = 0; i < stops[s]; ++i) { c1 = c0; c0.eye = c0.eye + V3{ 5, 0, 0 }; c0.target = c0.target + V3{ 5, 0, 0 }; c0.Update(); RFrame(c0, c1, q, rs != 0); }
                arrived = RHalf(rs != 0); if (s == 3) CacheCount(&used, &live);
                settled = BRun(c0, q, rs != 0, 200); mWalk[s] = MeanLum(arrived); mStill[s] = MeanLum(settled); eStill[s] = BlockError16(arrived, settled); worst = std::max(worst, std::fabs(mWalk[s] / mStill[s] - 1));
            }
            ref = PathRef(c0, q, 16);
            printf("    %-8s eye at x = %+d, %+d, %+d, %+d (the wall is at 0): mean of the walk's picture over the settled one's %.3f %.3f %.3f %.3f; in 16 x 16 blocks %.4f %.4f %.4f %.4f from it\n", passName[rs], -300 + 5 * stops[0], -300 + 5 * stops[1], -300 + 5 * stops[2], -300 + 5 * stops[3],
                   mWalk[0] / mStill[0], mWalk[1] / mStill[1], mWalk[2] / mStill[2], mWalk[3] / mStill[3], eStill[0], eStill[1], eStill[2], eStill[3]);
            printf("             on arrival: mean %.4f, settled %.4f, the 16-bounce reference %.4f; in blocks %.4f and %.4f from the reference; cells in use %ld, live %ld\n", mWalk[3], mStill[3], MeanLum(ref), BlockError16(arrived, ref), BlockError16(settled, ref), used, live);
            if (!rs) { SavePng(out + "bounce_walk_arrived.png", arrived, 1, 6.0f); SavePng(out + "bounce_walk_settled.png", settled, 1, 6.0f); SavePng(out + "bounce_walk_reference_16.png", ref, 1, 6.0f); }
            Expect(worst < 0.15 && eStill[3] < 0.15, "%s: the cache keeps up with a walk through the doorway: the walk's picture has the settled picture's mean within 15 %% at every stop (worst %.1f %%) and on arrival is %.4f from it in blocks (< 0.15)", passName[rs], 100 * worst, eStill[3]);
        }
    }
    // ---- 7. the lit picture and the cache do not count light twice ---------------------------------------------------
    // (Frame(): the composite writes the stand-in for the game's diffuse light target, which RT_FLAG_LIT hits read)
    {
        Camera b = CameraInB(); Opt l = q; l.flags |= rtp::FLAG_FEEDBACK | rtp::FLAG_LIT; double m[2] = {};
        for (int mode = 0; mode < 2; ++mode) { BMode(mode ? B_MISSES : B_OFF); passes.ResetHistory(); cache.Reset(); frameIndex = 5000; for (int i = 0; i < 300; ++i) Frame(b, b, l); m[mode] = MeanLum(ReadBack(passes.GiHalf())); }
        double r16 = MeanLum(refB16);
        printf("last frame's lit picture at on-screen hits (room B): mean %.4f without the cache, %.4f with it at the misses; the 16-bounce reference %.4f\n", m[0], m[1], r16);
        Expect(m[1] > m[0] && m[1] < 1.08 * r16, "the lit picture and the cache together do not count light twice: %.4f, between the picture alone (%.4f) and 1.08 x the reference (%.4f)", m[1], m[0], r16);
    }
    PlacesTests(out); BMode(B_OFF); cache.settings = base; restir.settings = rbase;
    SetLights({ PointLight({ -150, 200, 300 }, 450, 4.0f, 3.2f, 2.0f) }, { 0, 0, 0 });
}
