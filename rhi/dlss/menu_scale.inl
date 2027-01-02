// The render scale kept while the Pip-Boy is open (F4RHI_PIPBOYSCALE) and the image-space effects that follow DLSS at the
// output size (F4RHI_POSTSCALE). docs/port/dlss_hdr.md "Pip-Boy and the effects after DLSS".
//
// Included into rhi\f4rhi.cpp after dlss/load_scale.inl, above F4RHI_DlssGame. Uses from there: Log, EnvIs, g, g_hdr,
// g_presentIndex, ContextState11, game::, DlssHdrReady, DlssHdrStretchDepth, LoadScaleInside.
//
// ---- A. F4RHI_PIPBOYSCALE=1 (play: on) -----------------------------------------------------------------------------
// The fault. PipboyManager::InitPipboy 0x140c20b00 adds one to a count at RenderTargetManager +0xfb4 and the close
// (0x140c1fb30) takes it off; while it is not zero, FUN_141d31b90 (once a world frame, from Render_PreUI) writes the
// current dynamic-resolution ratios to 1.0. So with the Pip-Boy open the world and every traced pass are drawn at the
// output size (2.25 times the pixels in quality mode) and Ray Reconstruction's feature is made again on the way in and
// on the way out.
// Why the game does it. The Pip-Boy's screen is drawn into targets of its own (60 / 61, Interface3D::Renderer with
// omsize 0, RenderPrepassesAndMenus 0x140ae8110) inside the world frame, while "use the dynamic viewport as the default
// viewport" (+0xfa7) is set. SetCurrentViewportDefault 0x141d31ac0 -> Renderer::UpdateViewPort 0x141d0b020 multiplies
// the size of whatever target is current by the ratios, so under a ratio below 1 the menu, the offscreen model and the
// scanline effect land in the top-left ratio x ratio of target 60; the screen's mesh on the arm then samples all of the
// target. The count is the game's way out: no ratio, no rectangle. Nothing else reads the count (two callers).
// The switch. The game calls   int F4RHI_PipboyScale(int stage, void* renderTargetManager):
//   stage 0  FUN_141d31b90, only when the count is not zero: 1 = "do not force 1.0" (the function then takes its
//            ordinary branch, which with the DLL's hold, +0xfa5, writes the held ratio). 0: the game forces 1.0 as before.
//   stage 1  start of RenderPrepassesAndMenus of a renderer with omsize 0: while the count is not zero and the ratios
//            are below 1, the ratios become 1 and the flag 0 (kept aside). Returns 1 when it changed them; the caller
//            writes the dynamic screen triangle again (as F4RHI_LoadScale's caller does).
//   stage 2  end of that function: put back. Returns 1 when it put something back.
// So exactly the passes the count was protecting are drawn as the game drew them (ratio 1, whole target), and the world
// around them (Interface3D::Renderer::RenderMain draws the arm and its screen into target 1 afterwards) keeps the scale.
//   F4RHI_PIPBOYSCALE=2   stage 1 also for a screen with omsize 0 drawn while the count is zero (any other screen that
//                         uses targets 60 / 61 under a render scale; not seen in the game, for trying only).
//
// ---- B. F4RHI_POSTSCALE=1 (play: on) -------------------------------------------------------------------------------
// The fault. ImageSpaceManager::RenderEffectRange(15, 21, 1, dest) 0x1427d9e70 hands the last active effect the frame's
// destination and the ones before it targets 1 and 2 in turn. When an effect after temporal anti-aliasing (18) is active
// (bokeh depth of field, 20: VATS, aiming, dialogue), effect 18 writes target 2 or 1, DLSS fills all of it at the output
// size, and the later effect then draws with the default viewport (BSImagespaceShader::Render 0x1428c8b30 ->
// SetCurrentViewportDefault: size x ratio) and reads its source over the whole of it: the whole picture, shrunk into the
// top-left ratio x ratio of the back buffer.
// The switch. In F4RHI_DlssGame, after an evaluate that wrote a target other than the back buffer while a later effect
// of the range is active (the range's last active index, exe+0x38c5204, is above 18): depth target 1 is stretched from
// the render rectangle over the whole target (dlss_hdr.inl's pass: bokeh reads it with the picture's coordinates), the
// ratios become 1 and the flag 0. With the flag 0 the effects get the plain screen triangle (0x1427da240), so no
// triangle has to be rewritten here. Put back by F4RHI_DlssHdr stage 2, which the game already calls right after the
// range (DrawWorld::Imagespace 0x142857110) and which makes the caller write the dynamic triangle again; and, should a
// frame ever miss that call, by F4RHI_Frame's own write at the present (PostScalePresent).
//   F4RHI_POSTSCALE_DEPTH=0   the depth is not stretched (diagnosis).
// No change to the game executable is needed for B.

static struct MenuScale {
    int pipAsked = -1, postAsked = -1, postDepth = -1;
    bool pipSaved = false; float pipRatio[4] = {}; char pipFlag = 0;
    long pipOpens = 0, pipWorldFrames = 0, pipScreenFrames = 0; UINT64 pipKeptAt = 0, pipScreenAt = 0; bool pipKeptAny = false, pipScreenAny = false;
    bool postSaved = false; float postRatio[4] = {}; char postFlag = 0;
    long postFrames = 0, postRuns = 0, postMissed = 0; UINT64 postAt = 0; bool postAny = false;
    char logFlagWas = 0; int logLate = 0; int pauseAsked = -1; bool pauseSaved = false, pauseKeepFlag = false, pauseFirstSeen = false, pauseAny = false, pauseCopied = false; float pauseRatio[4] = {}; char pauseFlag = 0;
    UINT pauseTarget = 0, pauseW = 0, pauseH = 0; long pauseOpens = 0, pauseStages = 0; UINT64 pauseAt = 0; ComPtr<ID3D11Texture2D> pauseScratch;
    bool outRange = false, outAny = false; UINT64 outDlssAt = ~0ull, outAt = 0; long outEpisodes = 0, outFrames = 0; ComPtr<ID3D11Texture2D> outScratch;   // part D2
} g_menuScale;

static int g_flareAsked = -1;   // F4RHI_FLARESCALE: -1 not read (or changed through the settings store: read again)
static int PipboyScaleAsked() { if (g_menuScale.pipAsked < 0) g_menuScale.pipAsked = EnvIs("F4RHI_PIPBOYSCALE", "1") ? 1 : EnvIs("F4RHI_PIPBOYSCALE", "2") ? 2 : 0; return g_menuScale.pipAsked; }
static bool PostScaleAsked() { if (g_menuScale.postAsked < 0) g_menuScale.postAsked = EnvIs("F4RHI_POSTSCALE", "1") ? 1 : 0; return g_menuScale.postAsked == 1; }

extern "C" __declspec(dllexport) int __cdecl F4RHI_PipboyScale(int stage, void* renderTargetManager)
{
    MenuScale& s = g_menuScale;
    if (!renderTargetManager) return 0;
    char* mgr = static_cast<char*>(renderTargetManager); float* f = reinterpret_cast<float*>(mgr + VER(0xf88, 0xfb8));   // current x, y, wanted x, y; +0xfa5 held, +0xfa7 use the dynamic viewport, +0xfb4 the Pip-Boy's count
    const int count = *reinterpret_cast<const int*>(mgr + VER(0xfb4, 0xfe8));
    if (stage == 0) {
        if (!PipboyScaleAsked()) return 0;
        const bool held = mgr[VER(0xfa5, 0xfe1)] && f[2] > 0.3f && f[2] < 1 && f[3] > 0.3f && f[3] < 1;   // F4RHI_Frame holds a ratio below 1 (wanted ratios, "use the lowest")
        if (!held) return 0;   // no render scale in use: the game's own rule stands
        if (!s.pipKeptAny || g_presentIndex > s.pipKeptAt + 2) {   // the first world frame of this opening
            s.pipKeptAny = true; ++s.pipOpens;
            if (s.pipOpens <= 20 || s.pipOpens % 50 == 0) Log("pipboy scale: Pip-Boy opening %ld: the world keeps the render scale %.3f x %.3f (the game's hold at 1.0, count %d, is passed over); %ld world frames and %ld screen frames so far (F4RHI_PIPBOYSCALE)", s.pipOpens, f[2], f[3], count, s.pipWorldFrames, s.pipScreenFrames);
        }
        s.pipKeptAt = g_presentIndex; ++s.pipWorldFrames;
        return 1;
    }
    if (stage == 1) {
        const int asked = PipboyScaleAsked();
        if (!asked || s.pipSaved || s.postSaved || g_hdr.saved || LoadScaleInside()) return 0;   // (another bracket of ours already holds ratio 1)
        if (!count && asked != 2) return 0;   // not the Pip-Boy: as the game draws it today
        const bool scaled = f[0] > 0.3f && f[0] < 1 && f[1] > 0.3f && f[1] < 1;
        if (!scaled) return 0;
        memcpy(s.pipRatio, f, sizeof s.pipRatio); s.pipFlag = mgr[VER(0xfa7, 0xfe4)]; s.pipSaved = true;
        f[0] = f[1] = f[2] = f[3] = 1.0f; mgr[VER(0xfa7, 0xfe4)] = 0;
        if (!s.pipScreenAny || g_presentIndex > s.pipScreenAt + 2) { s.pipScreenAny = true;
            Log("pipboy scale: the Pip-Boy's own screen (targets 60 / 61) is drawn at ratio 1 inside the frame (render scale %.3f x %.3f and viewport flag %d kept aside, put back after it; count %d)", s.pipRatio[0], s.pipRatio[1], (int)s.pipFlag, count); }
        s.pipScreenAt = g_presentIndex; ++s.pipScreenFrames;
        return 1;
    }
    if (stage == 2) {
        if (!s.pipSaved) return 0;
        memcpy(f, s.pipRatio, sizeof s.pipRatio); mgr[VER(0xfa7, 0xfe4)] = s.pipFlag; s.pipSaved = false;
        return 1;
    }
    return 0;
}

// ---- C. F4RHI_FLARESCALE=1 (play: on) ------------------------------------------------------------------------------
// The fault. The lens flare's visibility pass (BSImagespaceShaderLensFlareVisibility::Render 0x14281a180) draws one
// pixel per flare into target 65 with the whole viewport. Its pixel shader (LensFlareVisibility ps 0, md5 0a5769f4...)
// reads cb2[pixel x].xy as a texture coordinate of depth target 1, adds sixteen literal offsets (up to 0.02) and counts
// the taps whose depth is at or beyond cb2[].z; it uses no ratio. The positions come from SetupVisLightData 0x142818b80
// as x and 1 - y in 0..1 of the screen, and nothing else reads them. Under a render scale the scene is in the top-left
// ratio x ratio of the depth target: the test reads 1 / ratio times too far out, and past the rectangle it reads cleared
// depth ("visible"): the sun's flare shows through a building once its screen position passes the ratio.
// The switch. The game asks here for the two ratios at the upload and multiplies x and y by them. The offsets are
// literals of the shader: they stay fractions of the whole target, so the disc of sixteen taps covers 1 / ratio times
// as much of the picture (0.03 of the screen instead of 0.02 in quality mode), and a tap that falls past the rectangle's
// edge (a flare within 0.02 of the right or bottom edge) reads cleared depth where it used to be clamped. Exact taps
// would need the shader replaced. Needs the executable rebuilt (0x14281a180).
extern "C" __declspec(dllexport) int __cdecl F4RHI_FlareScale(void* renderTargetManager, float* ratios)
{
    int asked = g_flareAsked; if (asked < 0) g_flareAsked = asked = EnvIs("F4RHI_FLARESCALE", "1") ? 1 : 0;
    if (!asked || !renderTargetManager || !ratios) return 0;
    const float* f = reinterpret_cast<const float*>(static_cast<const char*>(renderTargetManager) + VER(0xf88, 0xfb8));
    if (!(f[0] > 0.3f && f[0] < 1 && f[1] > 0.3f && f[1] < 1)) return 0;   // no render scale at this moment (also inside one of the ratio 1 brackets): the positions are right as they are
    ratios[0] = f[0]; ratios[1] = f[1];
    static long calls = 0; if (calls++ % 3600 == 0) Log("flare scale: the lens flare visibility test reads depth at its screen positions x %.3f, %.3f (the render scale); %ld passes so far (F4RHI_FLARESCALE)", f[0], f[1], calls - 1);
    return 1;
}

// The last active effect of the range being drawn (ImageSpaceManager::RenderEffectRange's DAT_1438c5204), -1 when not the game.
static int PostScaleLastEffect()
{
    const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)); const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    if (!GameKnown()) return -1;
    return *reinterpret_cast<const int*>(exe + RVA(0x38c5204));
}

// In F4RHI_DlssGame, after an evaluate that wrote target `destId` from a render rectangle rw x rh (0: no render scale).
static void PostScaleAfter(const game::RendererData* rd, void* renderTargetManager, unsigned destId, UINT ds, UINT rw, UINT rh)
{
    MenuScale& s = g_menuScale;
    if (!PostScaleAsked() || destId == 0 || !rw || !rh || s.postSaved || s.pipSaved || g_hdr.saved) return;
    const int last = PostScaleLastEffect();
    if (last <= 18) return;   // temporal anti-aliasing is the last active effect: nothing draws after DLSS inside the range
    char* mgr = static_cast<char*>(renderTargetManager); float* f = reinterpret_cast<float*>(mgr + VER(0xf88, 0xfb8));
    if (!(f[0] > 0.3f && f[0] < 1 && f[1] > 0.3f && f[1] < 1)) return;
    if (s.postDepth < 0) s.postDepth = EnvIs("F4RHI_POSTSCALE_DEPTH", "0") ? 0 : 1;
    bool stretched = false;
    if (s.postDepth && ds < 13 && g.device11 && g.context11 && DlssHdrReady(g.device11.Get())) { ContextState11 saved(g.context11.Get());
        stretched = DlssHdrStretchDepth(g.device11.Get(), g.context11.Get(), rd->depthStencilTargets[ds], rw, rh); }
    memcpy(s.postRatio, f, sizeof s.postRatio); s.postFlag = mgr[VER(0xfa7, 0xfe4)]; s.postSaved = true;
    f[0] = f[1] = f[2] = f[3] = 1.0f; mgr[VER(0xfa7, 0xfe4)] = 0;
    if (!s.postAny || g_presentIndex > s.postAt + 2) { s.postAny = true; ++s.postRuns;
        if (s.postRuns <= 20 || s.postRuns % 50 == 0) Log("post scale: run %ld: an image-space effect follows DLSS (last active effect %d, DLSS wrote target %u): it is drawn at ratio 1 over the whole viewport (render scale %.3f x %.3f and viewport flag %d kept aside until the end of the range); depth %ux%u %s; %ld such frames so far (F4RHI_POSTSCALE)",
            s.postRuns, last, destId, s.postRatio[0], s.postRatio[1], (int)s.postFlag, rw, rh, stretched ? "stretched over its whole target" : "not stretched", s.postFrames); }
    s.postAt = g_presentIndex; ++s.postFrames;
}

// ---- D. F4RHI_MENUSCALE=1 (play: on) -------------------------------------------------------------------------------
// The fault. While the pause menu is up, Main::DrawWorld_And_UI 0x140d3cbe0 draws no world: Main::DrawGamePause
// 0x140d3e270 (called twice a frame) runs DrawWorld::Begin 0x14284d9d0, which sets "use the dynamic viewport" (+0xfa7),
// then DrawWorld::Imagespace 0x142857110 with DAT_1438c5200 false: only the 3D interface and Gamma(1, dest, false)
// (effect 14, 0x1427da930). That branch never clears the flag (the world branch does, after effect 21), and no upscaler
// runs. So (1) Gamma draws target 1, whose picture is the blurred render-size rectangle in its top-left ratio x ratio,
// with the viewport size x ratio, and (2) UI::ScreenSpace_RenderMenus draws the pause menu itself with the flag still
// set: background and menu both land in the top-left part of the back buffer.
// The switch. No new call from the game: DrawWorld::Imagespace already calls F4RHI_DlssHdr stage 1 before and stage 2
// after that branch. In a pause frame (DAT_145aa467d set, DAT_1438c5200 clear):
//   stage 1  the rectangle of target 1 is stretched over the whole target (dlss_hdr.inl's pass, bilinear; the rectangle
//            itself is kept in a copy), the ratios become 1 and the flag 0: the 3D interface and Gamma work on the whole
//            target and the whole back buffer.
//   stage 2  the rectangle is copied back (target 1 is what it was: the first pause frame blurs it and saves it to
//            target 54 right after), the ratios are put back, and the flag stays 0, as after a world frame's effects,
//            so the menu is drawn over the whole output. On the opening's first pass (UI +0x24a clear) the flag is put
//            back too, because the blur and the copy to target 54 follow; the second DrawGamePause of the same frame
//            clears it. The blur's own stage 1 / 2 pair in that first pass is left alone.
// Not with F4RHI_DLSS_HDR=1 on a frame it handles (target 1 already holds an output-size picture).
static bool MenuScaleAsked() { if (g_menuScale.pauseAsked < 0) g_menuScale.pauseAsked = EnvIs("F4RHI_MENUSCALE", "1") ? 1 : 0; return g_menuScale.pauseAsked == 1; }

// 0: not a pause frame; 1: the opening's first pass (the blur follows); 2: a later pass.
static int MenuScalePausePass()
{
    const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)); const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    if (!GameKnown()) return 0;
    if (!exe[RVA(0x5aa467d)] || exe[RVA(0x38c5200)]) return 0;   // Main's "drawing the pause" byte; the image-space effects of a world frame
    const char* ui = *reinterpret_cast<const char* const*>(exe + RVA(0x58d0898));
    return ui && !ui[VER(0x24a, 0x25a)] ? 1 : 2;
}

// F4RHI_DlssHdr stage 1 when its own switch does not take the frame: 1 when the ratios were changed.
// ---- D2. F4RHI_MENUSCALE=1, the frames the game holds still (what the pause menu is in the game) -------------------
// Seen in the game (2026-12-25, balanced): with the pause menu up Main::DrawGamePause's own path (part D above) is NOT
// taken (its test is another count of the UI); the frame is a "freeze frame" of Main::DrawWorld_And_UI 0x140d3cbe0
// (f4blk_140d30000_c_f4.cpp:257-289): the world is drawn once and kept in target 15, each frame copies it back to
// target 1 and runs ALL of DrawWorld::Imagespace's world branch (effects byte 1) with the anti-aliasing state set to 0
// (DAT_146541f98, line 273), so temporal anti-aliasing (effect 18) is inactive, F4RHI_DlssGame is never called and no
// upscaler runs: effects 15 to 21 write the render-size picture into the top-left ratio x ratio of the destination
// with the scaled viewport, and the rest of the back buffer keeps an old frame. The flag is cleared after the range as
// in any world frame, so the menu movie and the HUD are drawn over the whole output (the picture showed just that).
// The rule, resting on what the DLL sees itself: F4RHI_DlssHdr stage 1 of a world-branch frame (exe+0x38c5200 set) opens
// a range; if at stage 2 (right after effects 15 to 21) no evaluate of F4RHI_DlssGame has written this frame and the
// ratios are below 1, the destination's top-left rectangle is the finished picture and is stretched over the whole
// destination (a copy of the rectangle, one bilinear draw). Ratios, flag, targets 1 and depth are not touched. This
// also covers a frame whose evaluate failed or DLSS switched off by key. Not anti-aliased: neither is the game's own
// held frame.
static void MenuScaleDlssWrote() { g_menuScale.outDlssAt = g_presentIndex; }

// F4RHI_DlssHdr stage 2, when nothing else of ours was open.
static void MenuScaleOutput(void* rendererData, char* mgr)
{
    MenuScale& s = g_menuScale;
    if (!s.outRange) return;
    s.outRange = false;
    if (s.outDlssAt == g_presentIndex || !rendererData || !g.device11 || !g.context11) return;   // DLSS / Ray Reconstruction wrote this frame's picture
    const float* f = reinterpret_cast<const float*>(mgr + VER(0xf88, 0xfb8));
    if (!(f[0] > 0.3f && f[0] < 1 && f[1] > 0.3f && f[1] < 1)) return;
    const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)); const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    if (!GameKnown()) return;
    const int dest = *reinterpret_cast<const int*>(exe + RVA(0x6723268));   // DrawWorld's destination target (RenderEffectRange(15, 21, 1, dest))
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    ID3D11RenderTargetView* rtv = nullptr;
    if (dest == 0) rtv = rd->renderWindow[0].swapChainRenderTarget.rtView;
    else if (dest > 0 && dest < 100) { const UINT id = reinterpret_cast<const UINT*>(mgr + game::kRenderTargetIds)[dest]; if (id < 101) rtv = rd->renderTargets[id].rtView; }
    if (!rtv || !DlssHdrReady(g.device11.Get())) return;
    ComPtr<ID3D11Resource> res; rtv->GetResource(&res); ComPtr<ID3D11Texture2D> tex; if (!res || FAILED(res.As(&tex))) return;
    D3D11_TEXTURE2D_DESC want; tex->GetDesc(&want); if (want.SampleDesc.Count != 1) return;
    const UINT rw = Drawn(want.Width, f[0]), rh = Drawn(want.Height, f[1]); if (!rw || !rh) return;
    D3D11_TEXTURE2D_DESC have = {}; if (s.outScratch) s.outScratch->GetDesc(&have);
    if (!s.outScratch || have.Width != want.Width || have.Height != want.Height || have.Format != want.Format) {
        D3D11_TEXTURE2D_DESC m = want; m.MipLevels = 1; m.ArraySize = 1; m.Usage = D3D11_USAGE_DEFAULT; m.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; m.CPUAccessFlags = 0; m.MiscFlags = 0;
        s.outScratch.Reset(); if (FAILED(g.device11->CreateTexture2D(&m, nullptr, &s.outScratch))) return; }
    ComPtr<ID3D11ShaderResourceView> srv; if (FAILED(g.device11->CreateShaderResourceView(s.outScratch.Get(), nullptr, &srv))) return;
    { ContextState11 saved(g.context11.Get());
      D3D11_BOX box = { 0, 0, 0, rw, rh, 1 }; g.context11->CopySubresourceRegion(s.outScratch.Get(), 0, 0, 0, 0, tex.Get(), 0, &box);
      DlssHdrPass(g.context11.Get(), g_hdr.stretchPs.Get(), srv.Get(), rtv, nullptr, want.Width, want.Height, (float)rw / want.Width, (float)rh / want.Height, want.Width, want.Height, rw, rh); }
    if (!s.outAny || g_presentIndex > s.outAt + 2) { s.outAny = true; ++s.outEpisodes;
        if (s.outEpisodes <= 30 || s.outEpisodes % 50 == 0) Log("menu scale: held frame, run %ld: no upscaler wrote this frame (the game holds the picture for a menu: anti-aliasing state %d, freeze byte %d): the destination's (target %d, format %d) top-left %ux%u is stretched over %ux%u after effects 15 to 21; render scale %.3f x %.3f untouched; %ld such frames so far (F4RHI_MENUSCALE)",
            s.outEpisodes, GameKnown() ? *reinterpret_cast<const int*>(exe + RVA(0x6541f98)) : -1, (int)exe[RVA(0x5aa4267)], dest, (int)want.Format, rw, rh, want.Width, want.Height, f[0], f[1], s.outFrames); }
    s.outAt = g_presentIndex; ++s.outFrames;
}

static int MenuScaleBegin(void* rendererData, char* mgr)
{
    MenuScale& s = g_menuScale;
    { const char* exe0 = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)); const IMAGE_NT_HEADERS* nt0 = reinterpret_cast<const IMAGE_NT_HEADERS*>(exe0 + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe0)->e_lfanew);
      s.outRange = MenuScaleAsked() && GameKnown() && exe0[RVA(0x38c5200)] != 0; }   // part D2: a world-branch Imagespace begins
    {   // F4RHI_MENUSCALE_LOG=1 (diagnostic): why a stage 1 call was or was not taken; the first 6 calls, then every call of a frame the game calls a pause or that has a menu up, 40 lines at most
        static const bool say = EnvIs("F4RHI_MENUSCALE_LOG", "1"); static int calls = 0, lines = 0;
        if (say && lines < 40) {
            const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)); const char* ui = *reinterpret_cast<const char* const*>(exe + RVA(0x58d0898));
            const int menus = ui ? *reinterpret_cast<const int*>(ui + 0x1a0) : -1;   // only printed: whatever lies there
            if (++calls <= 6 || exe[RVA(0x5aa467d)] || mgr[VER(0xfa7, 0xfe4)] != s.logFlagWas) { ++lines; s.logFlagWas = mgr[VER(0xfa7, 0xfe4)];
                const float* f = reinterpret_cast<const float*>(mgr + VER(0xf88, 0xfb8));
                Log("menu scale: stage 1 call %d at present %llu: asked %d, renderer data %d, saved pause %d post %d pip %d hdr %d; pause byte (exe+0x5aa467d) %d, world effects byte (exe+0x38c5200) %d, UI %d with +0x24a %d (+0x1a0 %d); ratios %.3f %.3f %.3f %.3f, viewport flag %d; device %d context %d",
                    calls, (unsigned long long)g_presentIndex, (int)MenuScaleAsked(), rendererData ? 1 : 0, (int)s.pauseSaved, (int)s.postSaved, (int)s.pipSaved, (int)g_hdr.saved, (int)exe[RVA(0x5aa467d)], (int)exe[RVA(0x38c5200)], ui ? 1 : 0, ui ? (int)ui[VER(0x24a, 0x25a)] : -1, menus, f[0], f[1], f[2], f[3], (int)mgr[VER(0xfa7, 0xfe4)], g.device11 ? 1 : 0, g.context11 ? 1 : 0); }
        }
    }
    if (!MenuScaleAsked() || !rendererData || s.pauseSaved || s.postSaved || s.pipSaved || g_hdr.saved) return 0;
    const int pass = MenuScalePausePass();
    if (!pass) { s.pauseFirstSeen = false; return 0; }
    if (pass == 1) { if (s.pauseFirstSeen) return 0; s.pauseFirstSeen = true; }   // the first pass asks twice: Imagespace, then the blur (left as it is)
    else s.pauseFirstSeen = false;
    float* f = reinterpret_cast<float*>(mgr + VER(0xf88, 0xfb8));
    if (!(f[0] > 0.3f && f[0] < 1 && f[1] > 0.3f && f[1] < 1)) { if (EnvIs("F4RHI_MENUSCALE_LOG", "1") && s.logLate++ < 10) Log("menu scale: pause pass %d not taken: ratios %.3f %.3f", pass, f[0], f[1]); return 0; }
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    const UINT id = reinterpret_cast<const UINT*>(mgr + game::kRenderTargetIds)[game::RT_MAIN];
    if (id >= 101 || !rd->renderTargets[id].texture || !g.device11 || !g.context11 || !DlssHdrReady(g.device11.Get())) { if (EnvIs("F4RHI_MENUSCALE_LOG", "1") && s.logLate++ < 10) Log("menu scale: pause pass %d not taken: target id %u, texture %d, device %d, context %d, stretch pass ready %d", pass, id, id < 101 && rd->renderTargets[id].texture ? 1 : 0, g.device11 ? 1 : 0, g.context11 ? 1 : 0, g.device11 ? (int)DlssHdrReady(g.device11.Get()) : -1); return 0; }
    D3D11_TEXTURE2D_DESC d; rd->renderTargets[id].texture->GetDesc(&d);
    const UINT rw = Drawn(d.Width, f[0]), rh = Drawn(d.Height, f[1]);
    { ContextState11 saved(g.context11.Get());
      s.pauseCopied = DlssHdrStretchColour(g.device11.Get(), g.context11.Get(), rd->renderTargets[id], s.pauseScratch, rw, rh); }
    if (!s.pauseCopied) { if (EnvIs("F4RHI_MENUSCALE_LOG", "1") && s.logLate++ < 10) Log("menu scale: pause pass %d not taken: the stretch of %ux%u failed", pass, rw, rh); return 0; }   // nothing was changed
    memcpy(s.pauseRatio, f, sizeof s.pauseRatio); s.pauseFlag = mgr[VER(0xfa7, 0xfe4)]; s.pauseSaved = true; s.pauseKeepFlag = pass == 1; s.pauseTarget = id; s.pauseW = rw; s.pauseH = rh;
    f[0] = f[1] = f[2] = f[3] = 1.0f; mgr[VER(0xfa7, 0xfe4)] = 0;
    if (!s.pauseAny || g_presentIndex > s.pauseAt + 2) { s.pauseAny = true; ++s.pauseOpens;
        if (s.pauseOpens <= 20 || s.pauseOpens % 50 == 0) Log("menu scale: pause menu opening %ld: target 1 (id %u) %ux%u of %ux%u stretched over the whole target for the 3D interface and Gamma (effect 14) at ratio 1; render scale %.3f x %.3f and viewport flag %d kept aside, ratios put back after them, the flag left 0 so the menu is drawn over the whole output; %ld such passes so far (F4RHI_MENUSCALE)",
            s.pauseOpens, id, rw, rh, d.Width, d.Height, s.pauseRatio[0], s.pauseRatio[1], (int)s.pauseFlag, s.pauseStages); }
    s.pauseAt = g_presentIndex; ++s.pauseStages;
    return 1;
}

// F4RHI_DlssHdr stage 2: 1 when the ratios were put back.
static int MenuScaleEnd(void* rendererData, char* mgr)
{
    MenuScale& s = g_menuScale;
    if (!s.pauseSaved) return 0;
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    if (rd && s.pauseScratch && s.pauseTarget < 101 && rd->renderTargets[s.pauseTarget].texture && g.context11) {   // the rectangle as it was
        D3D11_BOX box = { 0, 0, 0, s.pauseW, s.pauseH, 1 }; g.context11->CopySubresourceRegion(rd->renderTargets[s.pauseTarget].texture, 0, 0, 0, 0, s.pauseScratch.Get(), 0, &box); }
    memcpy(mgr + VER(0xf88, 0xfb8), s.pauseRatio, sizeof s.pauseRatio); mgr[VER(0xfa7, 0xfe4)] = s.pauseKeepFlag ? s.pauseFlag : 0; s.pauseSaved = false;
    return 1;
}

// F4RHI_DlssHdr stage 2 (the game calls it right after the effect range): 1 when the ratios were put back.
static int PostScaleRestore(char* mgr)
{
    MenuScale& s = g_menuScale;
    if (!s.postSaved) return 0;
    memcpy(mgr + VER(0xf88, 0xfb8), s.postRatio, sizeof s.postRatio); mgr[VER(0xfa7, 0xfe4)] = s.postFlag; s.postSaved = false;
    return 1;
}

// F4RHI_Frame, before its own write of the ratios: a frame that never reached stage 2 (not expected).
static void PostScalePresent()
{
    MenuScale& s = g_menuScale;
    if (s.postSaved) { s.postSaved = false; if (s.postMissed++ < 5) Log("post scale: the end of the effect range was not signalled this frame; the present's own write puts the render scale back"); }
    if (s.pauseSaved) { s.pauseSaved = false; Log("menu scale: the end of the pause frame's image-space pass was not signalled; the present's own write puts the render scale back"); }
    if (s.pipSaved) { s.pipSaved = false; Log("pipboy scale: the end of the Pip-Boy's screen pass was not signalled; the present's own write puts the render scale back"); }
}

// ---- E. F4RHI_MENUAA=1 (play: on) ----------------------------------------------------------------------------------
// The fault. WorkbenchMenuBase::ProcessMessage 0x140beab10 (weapon, armour, chemistry, power armour and robot benches) adds
// one to BSGraphics::State's TaaDisableCounter (0x146541f9c) when it opens; 0x140beaa10 takes it off. The pause menu counts
// too (0x140b7ee10, 0x140b7ec60). While it is not zero,
// ImageSpaceEffectTemporalAA::IsActive 0x142874910 says no and effect 18 is left out, with it F4RHI_DlssGame and the
// upscaler. The world is not held there: it is drawn and traced every frame, and under Ray Reconstruction the traced
// light is handed over raw, for that pass to clean. So behind the menu the world was speckled, at render size. (With
// F4RHI_DLSS_HDR=1 the upscaler does not wait for effect 18 and the picture was right.)
// The switch. The effect's own question (its slot in the function table, 0x143098bc8) is answered here: as the game does,
// but with an upscaler in that slot the counter does not count. State 0 (a held picture, part D2) still says no.
// The camera's offsets, which the game leaves at zero under the counter, are then F4RHI_Jitter's, in both orders: without
// them nothing finer than a render pixel is ever seen. rhi\hooks\patches.cpp asks for them; an executable built from the
// sources does not, there they stay zero.
namespace menuaa {
using Fn = bool (*)(const char* effect); static Fn was = nullptr; static bool on = false; static UINT64 saidAt = 0; static long runs = 0;
static const int* State(size_t at) { return reinterpret_cast<const int*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + at); }
static bool Counted() { return *State(RVA(0x6541f98)) == 1 && *State(RVA(0x6541f9c)) > 0; }   // anti-aliasing chosen, and a menu leaves it out
static bool Keeps() { return on && was && g.mode == 3 && g_dlssOn && g_dlss && Counted(); }
static bool Active(const char* effect)
{
    if (was(effect)) return true;
    if (!effect[8] || !Keeps() || g_hdr.full || DlssHdrAsked() || LoadScaleInside()) return false;   // (F4RHI_DLSS_HDR: the picture is upscaled already)
    if (g_presentIndex > saidAt + 2 && runs++ < 20) Log("menu anti-aliasing: a workbench or the pause menu is open (the game leaves its anti-aliasing out, count %d): the upscaler goes on, opening %ld (F4RHI_MENUAA)", *State(RVA(0x6541f9c)), runs);
    saidAt = g_presentIndex; return true;
}
// A player whose Fallout4Prefs.ini says sAntiAliasing=FXAA or nothing. The game turns that text into one number at the start
// (0x6541f98: 1 temporal, else 0; the console's `taa on` writes the same one), and with 0 effect 18 is left out, the camera's
// offsets stay zero and F4RHI_DlssGame is never called: the world was drawn at the render size and only stretched, with every
// maker's upscaler, and nothing said so. An upscaler is that player's choice of anti-aliasing, so while one is on the number is 1
// and FXAA, which would soften its picture, is off; both go back when upscaling is switched off. In memory only: the file stays.
// Not while the game holds a picture (0x5aa467c): it keeps the number aside then and sets its own 0.
static bool changed = false, fxaaWas = false; static int stateWas = 0;
static char* Fxaa(char* e)   // effect 17, found only when effect 18 beside it is the temporal one
{
    __try { char* const m = *reinterpret_cast<char**>(e + RVA(0x67220e8)); char* const list = m ? *reinterpret_cast<char**>(m + 0x18) : nullptr; char* const t = list ? *reinterpret_cast<char**>(list + 0x90) : nullptr;
        if (!t) return nullptr; const char* const v = *reinterpret_cast<char**>(t); const ptrdiff_t off = e + RVA(0x3098bc8) - v; return off >= 0 && off < 0x100 ? *reinterpret_cast<char**>(list + 0x88) : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static void Chosen()
{
    if (!GameKnown()) return; char* const e = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); int* const state = reinterpret_cast<int*>(e + RVA(0x6541f98)); if (e[RVA(0x5aa467c)]) return;
    const bool up = g.mode == 3 && g_dlssOn && g_dlss; static int said = 0;
    if (up && *state != 1) { char* const f = Fxaa(e); if (!changed) { stateWas = *state; fxaaWas = f && f[8]; } changed = true; *state = 1; if (f) f[8] = 0;
        if (said++ < 10) Log("anti-aliasing: the game's own is set to %s; an upscaler works in the place of the temporal one, so that counts as chosen while upscaling is on (in memory only)", fxaaWas ? "FXAA" : "off"); }
    else if (!up && changed) { changed = false; *state = stateWas; if (char* const f = Fxaa(e)) f[8] = fxaaWas; if (said++ < 10) Log("anti-aliasing: upscaling is off: the game's own is %s again, as set", fxaaWas ? "FXAA" : "off"); }
}
static void Tick()
{
    if (OnMainThread()) Chosen();
    static UINT n = 0; static bool asked = false; if (n++ % 30 || !OnMainThread()) return; on = EnvIs("F4RHI_MENUAA", "1");
    if (!on || asked) return; asked = true; char* const e = reinterpret_cast<char*>(GetModuleHandleA(nullptr));
    __try { void** const s = reinterpret_cast<void**>(e + RVA(0x3098bc8)); DWORD old; if (*s == e + RVA(0x2874910) && VirtualProtect(s, 8, PAGE_READWRITE, &old)) { was = reinterpret_cast<Fn>(*s); MemoryBarrier(); *s = (void*)Active; VirtualProtect(s, 8, old, &old); } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    Log("menu anti-aliasing: %s", was ? "the upscaler goes on behind workbenches and the pause menu (F4RHI_MENUAA=1)" : "not the game's function table; the upscaler stops behind workbenches and the pause menu");
}
}
static bool MenuAaKeeps() { return menuaa::Keeps(); }
