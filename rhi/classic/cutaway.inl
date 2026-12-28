// What is cut open between the camera and the player (docs\classic\DESIGN.md). Part of f4rhi.cpp.
//
// The shaders of the classic package (devtools\shaders\cut.py) test every pixel of the world against the constants made here.
// They are filled in at the first draw into the world's depth after the game has set a camera: the matrix is then the one the
// draw itself uses, so nothing swims behind a moving camera.
//   F4RHI_CUT_TEST=height[,radius[,hole]] : tests: everything higher than `height` units over the player's feet goes within `radius`
//     units (0: everywhere), and an opening `hole` units wide towards the camera (0: none). No classic mode needed.
extern "C" int N11_Cut(); extern "C" void N11_SetCut(unsigned long long address, ID3D11Resource* depth); extern "C" void N11_SetCutShader(const void* dxil, unsigned size); extern "C" void N11_SetCutRefresh(void (*refresh)()); extern "C" void N11_CutStale(); extern "C" void N11_SetCutColour(ID3D11Resource*); extern "C" void N11_SetCutNoSky(int); extern "C" void N11_SetCutSkinned(unsigned); extern "C" int N11_Objects();
namespace objcut { static void Frame(bool cutting); static bool whole = false; }   // objects_gpu.inl; whole: test: nothing is cut at all
namespace cutaway {
struct CutConstants {   // cut.hlsli: F4CutCb
    float toLocal[16]; UINT flags; float level, soft, floor; float toEye[4]; float hole[8][4]; float over[8]; float map[4]; UINT heights[8192], floors[2048]; float fill[4]; float ground[4]; unsigned char under[4096]; float lean[4]; UINT walls[4]; float wall[8][8]; float crop[8][4]; UINT line[800][4]; float water[4];
};
static_assert(sizeof(CutConstants) == 64 + 16 + 16 + 128 + 32 + 16 + 32768 + 8192 + 16 + 16 + 4096 + 16 + 16 + 256 + 128 + 12800 + 16, "F4CutCb");
enum { kCells = 64, kBlocks = 512 }; static const float kCell = 64;   // blocks: about 14 a frame are filled, and the graphics card may be three frames behind; too few and it reads what a later camera wrote
static const UINT kStride = (sizeof(CutConstants) + 255) & ~255u;
// What is asked for this frame, in units from the player's feet. The owner (the classic mode, or the test switch) fills it in on the main thread.
struct Wish { bool on = false, map = false, indoors = false, belly = false; float feet[3] = {}, level = 1e9f, soft = 0, floor = 6; int holes = 0; float hole[8][4] = {}, over[8] = { 26, 26, 26, 26, 26, 26, 26, 26 }; float origin[2] = {}, zero = 0; UINT heights[8192], floors[2048]; float fill[2] = {}; bool sections = false, lean = false; int soft_ = 0; float phase = 0, open = 0, light = 14; float clip[3] = {}; float way[2] = { 0, 1 }; bool objects = false, even = false, plain = true, lit = false; bool ground = false, pale = false; float groundAt[2] = {}, groundCell = 64, groundHigh = 40; unsigned char under[4096]; bool rises = false; float riseAt[2] = {}, riseTo[2] = {}, riseSteep = 0, riseHigh = 0; int wallN = 0; float wall[8][8]; UINT line[800][4]; int lineN = 0; UINT lineTurn = 0; /* objcut::Rows */ housecut::Side side[2][64]; int sideN[2] = {}; float cropSink = 0, cropWas = 0; /* objcut::Crop */ int backs = 4; bool only = false; };   // backs: how the backs of cut walls are drawn in true interiors (cut.hlsli, F4CutBack; "classic cutback N")   // objects: what goes is asked of the placed objects first (objects_gpu.inl); even: the light is in the floors' lowest bits alone (softcut.inl); plain: the backs of walls that stay are plaster, not dark ("classic cutplain 0|1")   // fill: light on bare ground under a building that is gone (lit: in opened rooms as well, for tests), on people (tint.inl, Fill)   // heights: 128 x 128 cells of 32 units, floors: 64 x 64 of 64   // origin: the maps' corner in the world; zero: the height their numbers count from
static Wish wish; static int state = -1;   // -1 not asked yet, 0 cannot, 1 ready
static ComPtr<ID3D12Resource> ring; static unsigned char* at = nullptr; static UINT next = 0; static ID3D11Texture2D* depth = nullptr;
static unsigned long long fills = 0, blind = 0, kept = 0;   // two sets a block: for things, and (flag 8) for people and creatures, who stay whole beside a low wall
static void SetHeight(UINT* map, int i, float h, bool room = false) { const UINT v = h > 32000 ? 65535u : ((UINT)(int)(h < -32000 ? 768 : h + 32768) & ~1u) | (room ? 1u : 0u), s = (i & 1) * 16; map[i >> 1] = (map[i >> 1] & ~(0xffffu << s)) | v << s; }

static bool Indoors() { __try { return reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr))[0x6721bc4] != 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
// The surface of the water he is in, in the world; far below everything: he is in none. The game keeps it with what is loaded of him (LOADED_REF_DATA::fRelevantWaterHeight), for a cell's water and for what is placed alike.
static float WaterHeight() { __try { const char* const who = *reinterpret_cast<char**>(reinterpret_cast<char*>(GetModuleHandleW(nullptr)) + 0x5aa4388); const char* const l = who ? *reinterpret_cast<char* const*>(who + 0xf0) : nullptr; const float h = l ? *reinterpret_cast<const float*>(l + 0x18) : -1e9f; return h > -1e6f && h < 1e6f ? h : -1e9f; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1e9f; } }
static float WaterThin() { char e[16]; const DWORD n = GetEnvironmentVariableA("F4RHI_CUT_WATER", e, sizeof e); const float v = n && n < sizeof e ? (float)atof(e) : 0.35f; return v < 0 ? 0 : v > 1 ? 1 : v; }   // F4RHI_CUT_WATER=share: how much of the water's look is left over him when he is under it (0: water is cut like a ceiling, as it was)
static void Refresh()   // from the layer, inside the first draw that needs it
{
    if (!wish.on || !depth) { N11_SetCut(0, nullptr); return; }
    CameraRead cam = {}; CameraPick pick = {}; float c2w[16];
    if (!ReadCameraCache(&cam, &pick) || !ClipToWorld(cam.viewProj, cam.viewDir, c2w, nullptr)) { ++blind; N11_SetCut(0, nullptr); return; }
    static CutConstants c; fwd::PixelToScene(c.toLocal, c2w, 0, 0, (float)RenderW(), (float)RenderH(), GameDepthMin());
    float off[3]; for (int i = 0; i < 3; ++i) { off[i] = cam.posAdjust[i] - wish.feet[i]; for (int k = 0; k < 4; ++k) c.toLocal[i * 4 + k] += off[i] * c.toLocal[12 + k]; }
    const float w = fabsf(c2w[14]) > 1e-20f ? c2w[14] : 1.0f; float eye[3] = { c2w[2] / w + off[0], c2w[6] / w + off[1], c2w[10] / w + off[2] - 60 };   // the camera, from the player's middle
    const float l = sqrtf(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]); for (int i = 0; i < 3; ++i) c.toEye[i] = l > 1 ? eye[i] / l : 0;
    struct Back { bool map; int holes; float level; ~Back() { wish.map = map; wish.holes = holes; wish.level = level; } } const back{ wish.map, wish.holes, wish.level }; const bool only = wish.only && wish.objects && !wish.indoors; if (only) { wish.map = false; wish.holes = 0; wish.level = 1e9f; }   // objcut::Only: outdoors neither the map nor an opening cuts anything
    c.flags = 1u | (wish.map ? 2u : 0u) | (wish.map && wish.indoors ? 4u : 0u); c.level = wish.level; c.soft = wish.soft; c.floor = wish.floor; c.toEye[3] = l > 1 ? (float)wish.holes : 0; memcpy(c.hole, wish.hole, sizeof c.hole); memcpy(c.over, wish.over, sizeof c.over); if (wish.map && wish.sections) { memcpy(c.over, wish.clip, sizeof wish.clip); c.toEye[3] = 0; }
    if (wish.map && wish.soft_) { c.flags |= wish.soft_ == 2 ? 192u : 64u; const float o[8] = { wish.phase, l > 1 ? 1 / l : 0, cutplan::kEggHigh, cutplan::kEggEdge, cutplan::kEggBehind, 60, wish.open, wish.light > 2 ? 2 / wish.light : 1 }; memcpy(c.over, o, sizeof o); c.toEye[3] = l > 1 ? (float)wish.holes : 0; }
    else if (wish.map && wish.sections) c.flags |= wish.lean ? 48u : 16u; const float* const way = wish.way; c.map[0] = kCell; c.map[1] = wish.zero - wish.feet[2]; c.map[2] = cutplan::Across(way, wish.feet[0], wish.feet[1]) - wish.origin[0]; c.map[3] = cutplan::Along(way, wish.feet[0], wish.feet[1]) - wish.origin[1];   // the cells are fixed to the world: they do not crawl as the player walks
    if (wish.map && wish.indoors) { c.flags |= (UINT)(wish.backs < 0 ? 0 : wish.backs > 4 ? 4 : wish.backs) << 12; if (wish.backs == 1 || wish.backs > 2) CutSceneSet(wish.feet); }
    if (wish.objects) c.flags |= (wish.ground ? 768u : 256u) | (wish.ground && wish.pale ? 1024u : 0u) | (wish.map && wish.soft_ && wish.even ? 2048u : 0u) | (wish.plain ? 32768u : 0u);
    if (wish.lit) c.flags |= 65536u; if (wish.belly) c.flags |= 131072u;   // (belly: "classic objunder 1", the black undersides of what is cut outdoors are drawn, as they were)
    if (wish.map) { memcpy(c.heights, wish.heights, sizeof c.heights); memcpy(c.floors, wish.floors, sizeof c.floors); }
    c.fill[0] = wish.fill[0] * (wish.map && wish.soft_ ? wish.light : 1); c.fill[1] = wish.fill[1]; c.fill[2] = way[0]; c.fill[3] = way[1]; if (wish.objects && wish.ground) { c.ground[0] = 1 / wish.groundCell; c.ground[1] = wish.feet[0] - wish.groundAt[0]; c.ground[2] = wish.feet[1] - wish.groundAt[1]; c.ground[3] = wish.groundHigh; memcpy(c.under, wish.under, sizeof c.under); }
    { const float flat = sqrtf(c.toEye[0] * c.toEye[0] + c.toEye[1] * c.toEye[1]); memset(c.lean, 0, sizeof c.lean); memset(c.walls, 0, sizeof c.walls); if (wish.objects && wish.rises && flat > 1e-3f) { c.walls[0] = (UINT)wish.wallN; for (int k = 0; k < wish.wallN; ++k) { const float* const w = wish.wall[k]; float* const o = c.wall[k]; memcpy(o, w, 32); const float s = wish.feet[1] * w[0] - wish.feet[0] * w[1]; o[2] -= wish.feet[0] * w[0] + wish.feet[1] * w[1]; o[4] -= s; o[5] -= s; } const float k = wish.riseSteep / flat; const bool own = wish.riseTo[0] != 0 || wish.riseTo[1] != 0; c.lean[0] = own ? -wish.riseSteep * wish.riseTo[0] : -k * c.toEye[0]; c.lean[1] = own ? -wish.riseSteep * wish.riseTo[1] : -k * c.toEye[1]; c.lean[2] = -(c.lean[0] * (wish.riseAt[0] - wish.feet[0]) + c.lean[1] * (wish.riseAt[1] - wish.feet[1])); c.lean[3] = wish.riseHigh; } }   // objcut::Lean
    if (only) { const float flat = sqrtf(c.toEye[0] * c.toEye[0] + c.toEye[1] * c.toEye[1]); if (flat > 1e-3f) { const UINT k = (std::min)(c.walls[0], 7u); c.walls[0] = k + 1; const float w[8] = { c.toEye[0] / flat, c.toEye[1] / flat, objplan::kOnlyFrom, 1e9f, -1e9f, 1e9f, 4e9f, 0 }; memcpy(c.wall[k], w, 32); } }   // everything from his plane on back stays, whole and endless; from the very camera of the pixels, so it turns and moves with the picture. Besides what the two lines above keep of the house he is in, behind the plane along its walls and in the wall beside him: he is on the camera's side of both, so neither hides him
    if (wish.objects && wish.sideN[0]) { static std::vector<housecut::Side> sides; const float from[3] = { eye[0], eye[1], eye[2] + 60 }; for (int k = 0; k < 2; ++k) { sides.assign(wish.side[k], wish.side[k] + wish.sideN[k]); c.walls[1 + k] = sides.empty() ? 0u : (UINT)objplan::CropRows(sides, wish.feet, from, wish.cropSink, c.crop + 4 * k); } c.crop[0][3] = wish.cropWas; }   // the very camera of the pixels: under the line nothing of the cut is seen
    { static UINT seen = 0; if (seen != wish.lineTurn) { seen = wish.lineTurn; memcpy(c.line, wish.line, 16 * (size_t)wish.lineN); } } const auto put = [&](unsigned char* to) { memcpy(to, &c, offsetof(CutConstants, line) + 16 * (size_t)wish.lineN); memcpy(to + offsetof(CutConstants, water), c.water, sizeof c.water); };   // (rows that nothing names are not written)
    // (the game's physics takes the height away and sets it again now and then while he is in the water, seen for 1 to 2 ms: a height that has just gone still counts for 0.3 s, or the water could go for a picture)
    { float h = WaterHeight(); static float held = -1e9f; static double until = 0; const double now = NowMs(); if (h > -1e8f) { held = h; until = now + 300; } else if (now < until) h = held; const bool in = h > wish.feet[2]; c.water[0] = in ? h - wish.feet[2] : 0; c.water[1] = in ? WaterThin() : 0; c.water[2] = c.water[3] = 0; static bool was = false; static int said = 0; if (in != was && said < 40) { ++said; Log("cut: water: %s, its surface %.0f over his feet (at %.0f), %.2f of it left over him", in ? "he is in it" : "he is out of it", c.water[0], h, c.water[1]); } was = in; }
    // Several cameras are set in a frame, most of them the same one: then the block written last is right
    static CutConstants last; static UINT64 lastFrame = ~0ull; enum { kHead = offsetof(CutConstants, heights) }; if (lastFrame == g_presentIndex && next && !memcmp(&last, &c, kHead)) { ++kept; N11_SetCut(ring->GetGPUVirtualAddress() + (UINT64)((next - 1) % kBlocks) * kStride * 2, depth); return; } memcpy(&last, &c, kHead); lastFrame = g_presentIndex;
    unsigned char* const to = at + (size_t)(next % kBlocks) * kStride * 2; put(to); const UINT flags = c.flags; c.flags |= 8; put(to + kStride); c.flags = flags; N11_SetCutSkinned(kStride);
    N11_SetCut(ring->GetGPUVirtualAddress() + (UINT64)(next % kBlocks) * kStride * 2, depth); ++next;
    if (++fills % 5000 == 60) Log("cut: constants filled %llu times, %llu used again, %llu without a camera", fills, kept, blind);
}
static bool Ready()
{
    if (state >= 0) return state != 0; if (g.mode != 3 || !g.device12) return false; state = 0;
    if (!N11_Cut()) { Log("cut: this shader package has nothing that can be cut open (f4rhi_shaders_classic.bin and F4RHI_DXIL_RT=1 are needed)"); return false; }
    if (FAILED(Buffer12((UINT64)kBlocks * kStride * 2, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, ring)) || FAILED(ring->Map(0, nullptr, reinterpret_cast<void**>(&at)))) { Log("cut: no constants buffer"); return false; }
    if (N11_Objects()) N11_SetCutShader(kCutDepthObjPs, sizeof kCutDepthObjPs); else N11_SetCutShader(kCutDepthPs, sizeof kCutDepthPs); N11_SetCutRefresh(Refresh); state = 1; Log("cut: ready"); return true;
}
static void Test()
{
    static int on = -1; static float h, r, o; if (on < 0) { char e[64]; h = r = o = 0; on = GetEnvironmentVariableA("F4RHI_CUT_TEST", e, sizeof e) && sscanf_s(e, "%f,%f,%f", &h, &r, &o) >= 1 ? 1 : 0; if (on) Log("cut: test: %.0f units over the feet, within %.0f units, opening %.0f", h, r, o); }
    if (!on) return; float p[8]; if (!ReadPlayerPlace(p) || (p[4] == 0 && p[5] == 0)) { wish.on = false; return; }
    wish.on = true; memcpy(wish.feet, p + 4, 12); wish.level = h; wish.map = r > 0; wish.holes = o > 0 ? 1 : 0; wish.hole[0][0] = wish.hole[0][1] = 0; wish.hole[0][2] = 60; wish.hole[0][3] = o;
    for (int i = 0; i < 2; ++i) wish.origin[i] = (floorf(p[4 + i] / kCell) - kCells / 2) * kCell; wish.zero = p[6];
    wish.sections = false; wish.way[0] = 0; wish.way[1] = 1; if (wish.map) wish.level = cutplan::kPlay;
    if (wish.map) for (int y = 0; y < kCells; ++y) for (int x = 0; x < kCells; ++x) { const float dx = (x - kCells / 2 + 0.5f) * kCell, dy = (y - kCells / 2 + 0.5f) * kCell; SetHeight(wish.heights, y * kCells + x, dx * dx + dy * dy < r * r ? h : 1e9f); SetHeight(wish.floors, y * kCells + x, 0); }
}
static void Void() { __try { float* c = reinterpret_cast<float*>(reinterpret_cast<char*>(GetModuleHandleW(nullptr)) + 0x6722010); c[0] = c[1] = c[2] = 0; } __except (EXCEPTION_EXECUTE_HANDLER) {} }   // the colour behind everything (the sky's, which indoors is a bright magenta nobody was meant to see)
static bool closed = false;   // test word "classic seen !off": nothing at all is cut (what stands there: the picture to compare with)
static void Frame(void* rendererData, void* renderTargetManager)   // every frame, main thread
{
    if (closed) wish.on = false;
    if (state == 0 || !rendererData || !renderTargetManager || !OnMainThread()) return; Test(); if (!wish.on && state < 0) return; if (!Ready()) return;
    const UINT ds = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kDepthStencilTargetIds)[game::DS_MAIN];
    depth = ds < 13 ? static_cast<const game::RendererData*>(rendererData)->depthStencilTargets[ds].texture : nullptr;
    objcut::Frame(wish.on && depth && !objcut::whole); if (!wish.on || !depth || objcut::whole) { N11_SetCut(0, nullptr); N11_SetCutColour(nullptr); N11_SetCutNoSky(0); return; }
    // Where everything has been cut there is nothing, not even the sky, which ends at the horizon; the game never clears for that case, and
    // the last frames' pictures would stay there. Black, as the unexplored parts of the old maps. Outdoors too: this view looks down, so sky is only ever seen through a hole, where a house without ground under it is open.
    Void(); N11_SetCutNoSky(1);
    static const int kClear[] = { 1, 26, 27, 30, 31, 32, 33, 34 }; static const float zero[4] = {}, mark[8][4] = { { 0, 1, 0, 1 }, { 1, 0, 0, 1 }, { 0.5f, 0.5f, 1, 1 }, { 1, 1, 1, 1 }, { 1, 1, 0, 1 }, {}, { 0, 0, 1, 1 }, { 1, 0, 1, 1 } }; static const bool marked = EnvIs("F4RHI_CUT_MARK", "1");
    const auto* rd = static_cast<const game::RendererData*>(rendererData); const UINT* ids = reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds);
    for (int k = 0; k < 8; ++k) { const UINT id = ids[kClear[k]]; ID3D11RenderTargetView* v = id < 101 ? rd->renderTargets[id].rtView : nullptr; if (kClear[k] == 1) N11_SetCutColour(id < 101 ? rd->renderTargets[id].texture : nullptr); if (v) g.context11->ClearRenderTargetView(v, marked ? mark[k] : zero); static int said = 0; if (said++ < 8) Log("cut: target %d is %u, view %p: cleared every frame", kClear[k], id, v); }
    N11_SetCut(ring->GetGPUVirtualAddress() + (UINT64)((next + kBlocks - 1) % kBlocks) * kStride * 2, depth); N11_CutStale();   // (last frame's until the first draw asks)
}
}   // namespace cutaway
