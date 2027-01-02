// f4cull_glue.inl: the feedback occlusion culling (rhi\cull\f4cull_core.cpp) as f4rhi.dll offers it to the game.
// Included once by rhi\f4rhi.cpp, just before F4RHI_Frame (it uses that file's camera, depth and logging helpers).
// docs/port/CHANGES.md 3.1; dev notes native_culling.md, "C3 as built".
//
//   F4RHI_CULL=0          off (default): the exports answer 0 and nothing else runs
//   F4RHI_CULL=1          objects proven hidden are left out of the main view's passes
//   F4RHI_CULL=2          nothing is hidden; the log line counts what would have been ("would hide")
//   F4RHI_CULL_FRAMES=3   hidden answers in a row before an object is hidden
//   F4RHI_CULL_MARGIN=1   world units added to the camera's measured move when an answer is used
//   F4RHI_CULL_GUARD=1    pixels every bound's rectangle is widened by (occluders that move)
//   F4RHI_CULL_SILHOUETTE=0.05   no hiding behind an area with a depth edge of more than this ratio (0: rule off)
//   F4RHI_CULL_EDGE=1     0: the parallax edge rule off
//   F4RHI_CULL_AGE=3      an answer older than this many frames hides nothing
//   F4RHI_CULL_TYPES=0x128   bit n: BSGeometry type n may be hidden (default 3, 5 and 8)
//   F4RHI_CULL_AT=0       0: the test is submitted when the game says the opaque depth is complete (F4RHI_CullMark),
//                         or just before Present when it never says so; 1: always just before Present
//
// Threads: the three exports and CullFrame run on the game's main thread; CullKeepApply on the thread that builds the
// ray tracing scene (it only takes the list of keys, under a lock).

namespace cullglue {
static int mode = -1, at = 0; static bool inited = false, failed = false, taking = false;
static void* rdSaved = nullptr; static void* rtmSaved = nullptr;
static UINT64 openedAt = ~0ull, resolvedAt = ~0ull;   // present index of the frame last opened / resolved
static SRWLOCK keepLock = SRWLOCK_INIT; static std::vector<const void*> keepKeys;
static unsigned long long nSecond = 0, nNoCamera = 0, nNoDepth = 0, nAtMark = 0, nAtPresent = 0, nKeep = 0, nKeepFound = 0, nFrames = 0;
static struct { bool on; double t0, secs; float from, to; } turn;

static float EnvF(const char* name, float def) { char e[32]; return GetEnvironmentVariableA(name, e, sizeof e) ? (float)atof(e) : def; }
static void Line(const char* s) { Log("%s", s); }
static bool Start()
{
    if (mode < 0) { char e[16]; mode = GetEnvironmentVariableA("F4RHI_CULL", e, sizeof e) ? atoi(e) : 0; if (mode < 0 || mode > 2) mode = 0; }
    if (!mode || failed) return false;
    if (inited) return true;
    if (g.mode != 3 || !g.device12 || !g.queue) { failed = true; Log("cull: F4RHI_CULL needs the native Direct3D 12 mode (F4RHI_NATIVE); off"); return false; }
    f4cull::Config c; c.mode = mode;
    c.frames = (int)EnvF("F4RHI_CULL_FRAMES", (float)c.frames); c.margin = EnvF("F4RHI_CULL_MARGIN", c.margin); c.guardPixels = EnvF("F4RHI_CULL_GUARD", c.guardPixels);
    c.silhouette = EnvF("F4RHI_CULL_SILHOUETTE", c.silhouette); c.edge = (int)EnvF("F4RHI_CULL_EDGE", (float)c.edge); c.maxAge = (int)EnvF("F4RHI_CULL_AGE", (float)c.maxAge);
    { char e[32]; c.typeMask = GetEnvironmentVariableA("F4RHI_CULL_TYPES", e, sizeof e) ? (unsigned)strtoul(e, nullptr, 0) : (1u << 3) | (1u << 5) | (1u << 8); }
    c.typeOffset = 0x158; c.skinOffset = 0x140;   // BSGeometry: type byte, skin instance (a skinned geometry is never hidden)
    c.keepInterval = 3;                           // the ray tracing scene drops an instance not seen for 4 frames
    at = (int)EnvF("F4RHI_CULL_AT", 0);
    if (!f4cull::Init(g.device12.Get(), g.queue.Get(), c, Line)) { failed = true; Log("cull: not started; off"); return false; }
    Log("cull: geometry types 0x%x may be hidden; the test is submitted %s", c.typeMask, at ? "just before Present" : "at the game's mark (start of the deferred lights), else just before Present");
    inited = true; return true;
}

// The frame's depth and camera -> the core. frame: the present index the batches came in.
static void ResolveNow(UINT64 frame, bool atMark)
{
    if (!inited || openedAt != frame || resolvedAt == frame || !f4cull::FrameOpen()) return;
    resolvedAt = frame;
    { unsigned n = 0; void* const* keys = f4cull::KeepAlive(&n);   // hidden objects stay in the ray tracing scene
      if (n) { AcquireSRWLockExclusive(&keepLock); if (keepKeys.size() < 400000) keepKeys.insert(keepKeys.end(), keys, keys + n); ReleaseSRWLockExclusive(&keepLock); nKeep += n; } }
    if (!rdSaved || !rtmSaved) { ++nNoDepth; return; }
    const game::RendererData* rd = static_cast<const game::RendererData*>(rdSaved);
    const UINT ds = reinterpret_cast<const UINT*>(static_cast<const char*>(rtmSaved) + game::kDepthStencilTargetIds)[game::DS_MAIN];
    ID3D11Texture2D* depth11 = ds < 13 ? rd->depthStencilTargets[ds].texture : nullptr;
    if (!depth11) { ++nNoDepth; return; }
    CameraRead cam = {}; CameraPick pick = {}; float unused[16];
    const int reading = ReadCameraCache(&cam, &pick) ? ClipToWorld(cam.viewProj, cam.viewDir, unused, nullptr) : 0;
    if (!reading) { ++nNoCamera; return; }
    N11_Park(depth11); ID3D12Resource* depth = N11_Resource12(depth11);
    if (!depth) { ++nNoDepth; return; }
    g.context11->Flush();   // what the game has drawn so far goes to the queue first; the depth is then in the common state
    const D3D12_RESOURCE_DESC dd = depth->GetDesc();
    f4cull::ResolveArgs a = {}; a.depth = depth; a.state = D3D12_RESOURCE_STATE_COMMON;
    a.viewFormat = dd.Format == DXGI_FORMAT_R24G8_TYPELESS || dd.Format == DXGI_FORMAT_D24_UNORM_S8_UINT ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS :
                   dd.Format == DXGI_FORMAT_R32_TYPELESS || dd.Format == DXGI_FORMAT_D32_FLOAT ? DXGI_FORMAT_R32_FLOAT :
                   dd.Format == DXGI_FORMAT_R32G8X24_TYPELESS || dd.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : DXGI_FORMAT_UNKNOWN;
    if (a.viewFormat == DXGI_FORMAT_UNKNOWN) { static bool said = false; if (!said) { said = true; Log("cull: depth format %d is not one the test reads; nothing is hidden", (int)dd.Format); } ++nNoDepth; return; }
    a.width = Drawn(dd.Width, g_renderRatio[0]); a.height = Drawn(dd.Height, g_renderRatio[1]);   // the engine's dynamic resolution: the top-left part
    float m[16]; for (int r = 0; r < 4; ++r) for (int k = 0; k < 4; ++k) m[r * 4 + k] = reading == 1 ? cam.viewProj[r * 4 + k] : cam.viewProj[k * 4 + r];
    a.worldToClip = m; memcpy(a.posAdjust, cam.posAdjust, 12); a.depthOffset = GameDepthMin(); a.depthScale = 1.0f - a.depthOffset;
    if (f4cull::Resolve(a)) { if (atMark) ++nAtMark; else ++nAtPresent; }
    static bool said = false; if (!said) { said = true; Log("cull: first test submitted %s: depth %llux%u format %d, rendered %ux%u, matrix reading %d, camera entry %d of %d", atMark ? "at the mark" : "before Present", (unsigned long long)dd.Width, dd.Height, (int)dd.Format, a.width, a.height, reading, pick.picked, pick.count); }
}

// From F4RHI_Frame (after it has counted the present): the frame that ends is g_presentIndex - 1.
static void CullFrame(void* rendererData, void* renderTargetManager)
{
    rdSaved = rendererData; rtmSaved = renderTargetManager;
    if (turn.on && OnMainThread()) {   // "turn FROM TO SECONDS" of the F4RHI_CONSOLE list: the player's heading, set every frame
        static char cmds[64][48]; static unsigned next = 0; char* cmd = cmds[next++ & 63];   // the console queues the pointer: the text must outlive this call
        double t = turn.secs > 0 ? (NowMs() - turn.t0) / (turn.secs * 1000.0) : 1; if (t >= 1) { t = 1; turn.on = false; }
        sprintf_s(cmd, 48, "player.setangle z %.3f", turn.from + (turn.to - turn.from) * (float)t);
        reinterpret_cast<void (*)(const char*)>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x125b4a0))(cmd);
    }
    if (!inited || !OnMainThread()) return;
    const UINT64 frame = g_presentIndex - 1;
    if (openedAt == frame) { ++nFrames; ResolveNow(frame, false); }
    else f4cull::Forget();   // a present without the world (menu, loading): what was known is not used afterwards
    taking = false;
    if (g_presentIndex % 600 == 450) {
        f4cull::Stats s; f4cull::GetStats(&s, true); const double f = s.frames ? (double)s.frames : 1;
        Log("cull: %llu frames of the last 600 presents: in frustum %.0f a frame, tested %.0f, %s %.0f (%.1f%%); late %llu objects (%.2f a frame; largest rectangle %llu px, all together %llu px), shown again by the margin %.1f a frame; "
            "answers %.2f frames old, %llu frames without a usable answer; bounds moved %.1f a frame, new or back %.1f; calling thread %.3f ms a frame (open %.3f, cullers %.3f, submit %.3f), graphics card %.3f ms; "
            "tests at the mark %llu, before Present %llu; no camera %llu, no depth %llu, second accumulation in a frame %llu, no ring entry %llu, over the limit %llu; kept in the ray tracing scene %llu (%llu known there); table %u",
            s.frames, s.candidates / f, s.tested / f, mode == 1 ? "hidden" : "would hide", (mode == 1 ? s.hidden : s.wouldHide) / f, s.candidates ? 100.0 * (mode == 1 ? s.hidden : s.wouldHide) / s.candidates : 0,
            s.late, s.late / f, s.lateAreaMax, s.lateArea, s.revealed / f, s.ageFrames ? (double)s.ageSum / s.ageFrames : 0, s.noAnswer, s.moved / f, s.fresh / f,
            (s.beginMs + s.batchMs + s.resolveMs) / f, s.beginMs / f, s.batchMs / f, s.resolveMs / f, s.gpuSamples ? s.gpuMs / s.gpuSamples : 0,
            nAtMark, nAtPresent, nNoCamera, nNoDepth, nSecond, s.noRing, s.capped, nKeep, nKeepFound, s.slots);
        nAtMark = nAtPresent = nNoCamera = nNoDepth = nSecond = nKeep = nKeepFound = nFrames = 0;
    }
}
// "turn FROM TO SECONDS" (degrees): returns the seconds the rest of the list is held back.
static double TurnStart(const char* args)
{
    float from = 0, to = 360, secs = 6; sscanf_s(args, "%f %f %f", &from, &to, &secs); if (!(secs > 0.1f)) secs = 0.1f;
    turn.from = from; turn.to = to; turn.secs = secs; turn.t0 = NowMs(); turn.on = true;
    Log("console: turn: player.setangle z from %.1f to %.1f over %.1f s", from, to, secs);
    return secs;
}
}   // namespace cullglue

// Scene thread, from SceneApplyTouches: an object the culling hides is no longer registered by the main view, but it
// must stay in the ray tracing scene (it casts shadows and is seen in reflections of light). Its instance is marked
// seen, and its depth pre-pass hint, counted in frames, is carried along while it was valid.
static bool CullStarted() { return cullglue::inited; }
static void CullKeepApply(unsigned long long now)
{
    if (!cullglue::inited) return;   // F4RHI_CULL off (or not started yet): nothing was ever queued (integ2: the off path is this test alone)
    static std::vector<const void*> keys; keys.clear();
    AcquireSRWLockExclusive(&cullglue::keepLock); keys.swap(cullglue::keepKeys); ReleaseSRWLockExclusive(&cullglue::keepLock);
    unsigned long long found = 0;
    for (const void* k : keys) {
        auto it = scene.instances.find(k); if (it == scene.instances.end()) continue;
        SceneInstance& i = it->second; ++found;
        if ((i.hints & (3u << 25)) || (i.depthHintAt && now + 1 - i.depthHintAt <= 8)) i.depthHintAt = now + 1;
        i.lastSeen = now;
    }
    cullglue::nKeepFound += found;   // (a statistic only; read by another thread without a lock)
}

__declspec(dllexport) unsigned __cdecl F4RHI_CullBatch(const F4CullBatch* b)
{
    if (!b) return 0;
    if (b->first) {
        cullglue::taking = false;
        if (!cullglue::Start() || !b->eye || !OnMainThread()) return 0;
        if (cullglue::openedAt == g_presentIndex) { ++cullglue::nSecond; return 0; }   // the world accumulated a second time before a present: left alone
        cullglue::openedAt = g_presentIndex; cullglue::taking = true;
        f4cull::Batch(b);
        return 1;   // "send this frame's cullers"
    }
    if (!cullglue::taking || b->view != 0 || b->flagStride < 2 || b->count > 512 || !b->spheres || !b->objects || !b->flags) return 0;
    return f4cull::Batch(b);
}
__declspec(dllexport) void __cdecl F4RHI_CullEnd(void) { if (cullglue::inited) f4cull::Restore(); }
__declspec(dllexport) void __cdecl F4RHI_CullMark(unsigned what)
{
    if (what == 1) N11_GpuProfStage("lights");   // [gpu4k] F4RHI_GPUPROF: the deferred lights start here (nothing unless that switch is on)
    if (what != 1 || !cullglue::inited || cullglue::at != 0) return;
    cullglue::ResolveNow(g_presentIndex, true);
}
