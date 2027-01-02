// Loading screens at the output size while the world renders below it (F4RHI_LOADSCALE, docs/port/dlss_hdr.md
// "Loading screens").
//
// Included into rhi\f4rhi.cpp after dlss/dlss_hdr.inl, above F4RHI_DlssGame. Uses from there: Log, EnvIs, g_hdr.
//
// The fault. With DLSS upscaling the engine's dynamic resolution is held at the mode's ratio (F4RHI_Frame writes the
// ratios and "use the dynamic viewport as the default viewport", +0xfa7, at every present). A world frame sets that
// flag itself (DrawWorld::Begin 0x14284d9d0) and clears it after its image-space effects (DrawWorld::Imagespace
// 0x142857110), so its interface is drawn over the whole output, and our upscale runs inside that frame. A loading
// screen (JobListManager::ServingThread::DisplayLoadingScreen 0x140cbfe30 -> LoadingMenu::Render 0x141297be0, on its
// own thread) runs neither function: the flag stays as the last present wrote it (1), the ratios stay below 1 and the
// screen triangle keeps the texture coordinates of the ratio, so the 3D model, effects 15 and 18 and the Scaleform
// menu all land in the top-left ratio x ratio of the back buffer and nothing scales them up; the rest of the back
// buffer keeps what was there.
//
// The switch. The game calls   int F4RHI_LoadScale(int stage, void* renderTargetManager)   on the loading-screen
// thread, with the renderer lock held:
//   stage 1  before LoadingMenu::Render: the ratios become 1 and the flag 0 (what they were is kept). Returns 1 when it
//            changed them; the caller then writes the screen triangle's texture coordinates again
//            (ImageSpaceManager::UpdateDynamicGeometry 0x1427da9b0, which reads the ratios).
//   stage 2  after LoadingMenu::Render, before the present: everything is put back. Returns 1 when it put something
//            back; the caller writes the triangle again.
// So the loading screen is drawn by the game at the output size with no upscaler, and at every present (F4RHI_Frame)
// and for the first world frame the state is what it was: no render-size change for the traced passes, the denoiser or
// DLSS, whose history is dropped by the existing rule (not run for more than two presents).
// The main menu has the same fault: Main::Swap (0x140d38700) draws a frame without a world (the menu over its film, the
// start-up films) straight into the back buffer. It calls stage 3 before and stage 2 after such a frame, with the same effect.
// Not touched: a loading screen that draws the world (LoadingMenu::Render's Main::DrawWorld_And_UI branch, the byte at
// exe+0x5adbe0f): that is a world frame and keeps the render scale.
//
//   F4RHI_LOADSCALE=1   the switch. Off in the code, on in the play configuration (options\options.h). Off: the export answers 0, as a DLL without it.
// Needs a game executable that calls the export (f4g_140cbfe30.cpp, f4blk_140d30000_8_o2.cpp); without one nothing changes.

static struct LoadScale {
    int asked = -1; bool saved = false; float ratio[4] = {}; char flag = 0;
    long frames = 0, loads = 0; UINT64 lastAt = 0; bool worldSaid = false;
} g_loadScale;

static bool LoadScaleAsked() { if (g_loadScale.asked < 0) g_loadScale.asked = EnvIs("F4RHI_LOADSCALE", "1") ? 1 : 0; return g_loadScale.asked == 1; }
static void LoadScaleAsk(int on) { g_loadScale.asked = on; }   // F4RHI_MENUSHOTS (test)
// Between stage 1 and stage 2 of a loading-screen frame (F4RHI_DlssGame: nothing of ours runs in that frame's anti-aliasing slot).
static bool LoadScaleInside() { return g_loadScale.saved; }

// The loading menu is drawing the world this frame (LoadingMenu::Render: `if (DAT_145adbe0f) DrawWorld_And_UI(true)`).
static bool LoadScaleWorldFrame()
{
    const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)); const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    if (!GameKnown()) return true;   // (not the game: leave everything alone)
    return exe[RVA(0x5adbe0f)] != 0;
}

extern "C" __declspec(dllexport) int __cdecl F4RHI_LoadScale(int stage, void* renderTargetManager)
{
    LoadScale& s = g_loadScale;
    if (!renderTargetManager) return 0;
    char* mgr = static_cast<char*>(renderTargetManager); float* f = reinterpret_cast<float*>(mgr + VER(0xf88, 0xfb8));   // current x, y, wanted x, y; +0xfa7: use the dynamic viewport
    if (stage == 1 || stage == 3) {   // 3: a frame of Main::Swap without a world (the main menu, the start-up films)
        if (!LoadScaleAsked() || s.saved || g_hdr.saved) return 0;   // (g_hdr.saved: a world frame is between its own stages 1 and 2; never so on this thread)
        const bool scaled = f[0] > 0.3f && f[0] < 1 && f[1] > 0.3f && f[1] < 1;
        if (!scaled) return 0;   // the render scale is not in use (or not written yet): the loading screen is as the game draws it
        if (stage == 1 && LoadScaleWorldFrame()) { if (!s.worldSaid) { s.worldSaid = true; Log("load scale: this loading screen draws the world (Main::DrawWorld_And_UI): the render scale stays for it"); } return 0; }
        memcpy(s.ratio, f, sizeof s.ratio); s.flag = mgr[VER(0xfa7, 0xfe4)]; s.saved = true;
        f[0] = f[1] = f[2] = f[3] = 1.0f; mgr[VER(0xfa7, 0xfe4)] = 0;
        if (stage == 3) { static long menus = 0; if (++menus == 1 || menus == 600) Log("load scale: main menu or start-up film, frame %ld: drawn at ratio 1 (render scale %.3f x %.3f kept aside and put back before the present)", menus, s.ratio[0], s.ratio[1]); return 1; }
        if (g_presentIndex > s.lastAt + 2 || !s.frames) {   // the first loading-screen frame after something else was presented
            ++s.loads;
            if (s.loads <= 20 || s.loads % 50 == 0) Log("load scale: loading screen %ld: drawn at ratio 1 (render scale %.3f x %.3f and viewport flag %d kept aside and put back before each present); %ld loading-screen frames so far (F4RHI_LOADSCALE)", s.loads, s.ratio[0], s.ratio[1], (int)s.flag, s.frames);
        }
        s.lastAt = g_presentIndex; ++s.frames;
        return 1;
    }
    if (stage == 2) {
        if (!s.saved) return 0;
        memcpy(f, s.ratio, sizeof s.ratio); mgr[VER(0xfa7, 0xfe4)] = s.flag; s.saved = false;
        return 1;
    }
    return 0;
}
