// AMD's FSR Ray Regeneration in the game's frame (rt_rayregen.h; docs\port\fsr_rayregen.md). Part of f4rhi.cpp, after rt_reflect_game.inl.
//
//   F4RHI_RAYREGEN           1: it denoises the ray-traced light in place of the passes' own filters, where it runs (Radeon RX 9000, with
//                            amd_fidelityfx_loader_dx12.dll and amd_fidelityfx_denoiser_dx12.dll beside the game); nolamps: all of it but
//                            the lamps, the dearest part. Default 0. In the options window ("Ray Regeneration"), at once
//   F4RHI_RAYREGEN_SIGNALS   which of them, any of sun, gi, reflections, lamps with commas between, whatever F4RHI_RAYREGEN names. The others
//                            keep the own filter. Read again while the game runs, so that one launch can compare. Without this line, metal by
//                            itself (F4RHI_RTREFLECT=metal) with a ray for every pixel keeps the own filter too: AMD's pass at the full size takes
//                            about 2 ms on an RX 9070 XT, ours about a quarter of that; name reflections here to compare the two
//   F4RHI_RAYREGEN_STABILITY 0..1 for everything it does; default: AMD's own (1). Lower is sharper and livelier
//   F4RHI_RAYREGEN_LEVEL     0: the bounced light's brightness as AMD's library gives it, wandering; default 1: as our own filter has it, which runs
//                            beside it (rt_denoise.hlsl "level"). Read again while the game runs
//   F4RHI_RAYREGEN_METAL     0: metal's bounced light from AMD's library as well; default 1: from our own filter, which leaves no blotches on it (with
//                            F4RHI_METAL=0 too: metal is marked either way, materials/metal.inl). Read again while the game runs
//   F4RHI_RAYREGEN_SUNRAYS   nearest: every ray to the sun finds the nearest thing in the way, as up to 1.4.1 (three times the time on an RX 9070 XT);
//                            default: only those between light and shadow, where it shows. Read again while the game runs
//   F4RHI_RAYREGEN_VALIDATE  1: AMD's checks of every call, its complaints in f4rhi.log (slower)
//   (these six: the environment, or a line of f4rhi.ini)
//   (F4RHI_RTREFLECT_DENOISE=rayregen: the reflections alone, as before F4RHI_RAYREGEN)
//
// Not under DLSS Ray Reconstruction, which denoises the whole picture itself. A signal it cannot take (switched off, ReSTIR, a failure) keeps the
// passes' own filter; f4rhi.log says which and why.
struct RayRegenGame {
    rtp::RayRegen ray; bool tried = false; UINT asked = 0, now = 0, said = ~0u; UINT64 readAt = 0, nowAt = 0, reflAt = 0;
    rtp::RayRegenTargets targets; ID3D12Resource* open[3] = {}; bool targetsFailed = false;
    UINT giWas = 0; bool level = true, metal = true, named = false, nearest = false;   // named: F4RHI_RAYREGEN_SIGNALS says which
};
static RayRegenGame rrg;
static const char* const kRayRegenNames[4] = { "sun", "gi", "lamps", "reflections" };   // bits: rtp::HAND_SUN, HAND_GI, HAND_LIGHTS, kRrgReflections

// Which signals go to it this frame (HAND_* and kRrgReflections). Worked out once a frame, first from RtNextRun.
static UINT RayRegenNow()
{
    if (rrg.nowAt == g_presentIndex + 1) return rrg.now;
    rrg.nowAt = g_presentIndex + 1;
    if (!rrg.readAt || g_presentIndex - rrg.readAt >= 15) {
        rrg.readAt = g_presentIndex ? g_presentIndex : 1; char e[64]; rrg.asked = 0; rrg.named = false;
        if (f4opt::Env("F4RHI_RAYREGEN", e, sizeof e) && strcmp(e, "0")) {
            rrg.asked = _stricmp(e, "nolamps") ? 15u : 15u & ~(UINT)rtp::HAND_LIGHTS;
            if (f4opt::Line("F4RHI_RAYREGEN_SIGNALS", e, sizeof e)) { rrg.asked = 0; rrg.named = true; for (int i = 0; i < 4; ++i) if (strstr(e, kRayRegenNames[i])) rrg.asked |= 1u << i; }
        }
        if (EnvIs("F4RHI_RTREFLECT_DENOISE", "rayregen")) { rrg.asked |= kRrgReflections; rrg.named = true; }
        const bool level = !(f4opt::Line("F4RHI_RAYREGEN_LEVEL", e, sizeof e) && !strcmp(e, "0")); if (level != rrg.level) { rrg.level = level; Log("Ray Regeneration: the bounced light's brightness is %s", level ? "our own filter's" : "AMD's"); }
        const bool metal = !(f4opt::Line("F4RHI_RAYREGEN_METAL", e, sizeof e) && !strcmp(e, "0")); if (metal != rrg.metal) { rrg.metal = metal; Log("Ray Regeneration: metal's bounced light is %s", metal ? "our own filter's" : "AMD's"); }
        const bool nearest = f4opt::Line("F4RHI_RAYREGEN_SUNRAYS", e, sizeof e) && !strcmp(e, "nearest"); if (nearest != rrg.nearest) { rrg.nearest = nearest; Log("Ray Regeneration: the sun's rays look for the nearest thing in the way %s", nearest ? "at every pixel" : "between light and shadow"); }
    }
    UINT can = rrg.asked; const char* why[4] = {};
    if (can) {
        const int f = RtNextFlags(); const bool filter = !EnvIs("F4RHI_RTDENOISE", "0");
        auto no = [&](UINT bit, const char* reason) { if (can & bit) { can &= ~bit; for (int i = 0; i < 4; ++i) if (bit == 1u << i) why[i] = reason; } };
        if (RrActive()) for (UINT b = 1; b <= 8; b <<= 1) no(b, "DLSS Ray Reconstruction denoises the picture");
        if (!(f & 1)) no(rtp::HAND_SUN, "F4RHI_SOFTSHADOWS is off"); if (!(f & 2)) no(rtp::HAND_GI, "F4RHI_GI is off"); if (!(f & 8)) no(rtp::HAND_LIGHTS, "F4RHI_LIGHTSHADOWS is off"); if (!(f & 16)) no(kRrgReflections, "F4RHI_RTREFLECT is off");
        if (RtNextRestir()) no(rtp::HAND_GI, "F4RHI_GI=restir: its samples depend on each other, which AMD's denoiser is not made for");
        if (!filter) for (UINT b = 1; b <= 4; b <<= 1) no(b, "F4RHI_RTDENOISE=0");
        if (EnvIs("F4RHI_RTREFLECT_DENOISE", "0")) no(kRrgReflections, "F4RHI_RTREFLECT_DENOISE=0");
        if (!rrg.named && rfl.metal && ReflectGrid(true) == 1) no(kRrgReflections, "metal has a ray for every pixel");
        if (EnvIs("F4RHI_LIGHTSHADOWS_DENOISE", "0")) no(rtp::HAND_LIGHTS, "F4RHI_LIGHTSHADOWS_DENOISE=0");
        if (can && !rrg.tried) {
            rrg.tried = true; char e[16]; rrg.ray.validate = f4opt::Line("F4RHI_RAYREGEN_VALIDATE", e, sizeof e) && !strcmp(e, "1");
            if (f4opt::Line("F4RHI_RAYREGEN_STABILITY", e, sizeof e)) { const float k = (float)atof(e); if (k >= 0 && k <= 1) rrg.ray.stability = rrg.ray.stabilityOther = k; }
            if (!rrg.ray.Init(rt.device.Get(), [](const char* line) { Log("%s", line); })) Log("Ray Regeneration: not here (%s); the passes' own filters stay on", rrg.ray.Error());
        }
        if (!rrg.ray.Ready()) can = 0;
        if (can && rrg.targetsFailed) can = 0;
    }
    const UINT state = can | rrg.asked << 8;
    if (rrg.ray.Ready() && state != rrg.said) {
        rrg.said = state; char t[400]; int n = 0; t[0] = 0;
        for (int i = 0; i < 4 && n >= 0 && n < (int)sizeof t; ++i) if (rrg.asked >> i & 1) n += snprintf(t + n, sizeof t - n, "%s%s: %s%s%s", n ? "; " : "", kRayRegenNames[i], can >> i & 1 ? "yes" : "own filter", why[i] ? " - " : "", why[i] ? why[i] : "");
        Log("Ray Regeneration: %s", rrg.asked ? t : "nothing asked of it now");
    }
    return rrg.now = can;
}
// What the options window says of a choice that does nothing here; null: it does what it says. (Its row is there only on cards that can run it, or lack a file for it: options\cards.inl)
static const char* RayRegenWhyNot()
{
    if (RrActive()) return "Ray Reconstruction is on, and cleans up the whole picture itself.";
    if (rrg.tried && !rrg.ray.Ready()) return "Not running: AMD's library did not start (f4rhi.log says why). Our own filters stay on.";
    return nullptr;
}
// AMD's denoiser for the reflections, one call with the indirect light when the two are traced on the same grid (one ray for 2 x 2 pixels, the block's corner).
static bool RayRegenJoint() { return (RayRegenNow() & (rtp::HAND_GI | kRrgReflections)) == (rtp::HAND_GI | kRrgReflections) && RayRegenRatio() == 2 && !rfl.failed; }
static bool RayRegenReflFits() { const UINT r = RayRegenRatio(); return rrg.ray.Fits(((UINT)RenderW() + r - 1) / r, ((UINT)RenderH() + r - 1) / r); }
static bool RayRegenOpen(ID3D12Resource* r) { for (ID3D12Resource* o : rrg.open) if (o && o == r) return true; return false; }

// Direct3D 11, before the passes' fence (after ReflectInputs11): the albedo and material targets, unless the reflections have copied them already.
static void RayRegenInputs11(const game::RendererData* rd, const UINT* rtIds, int want)
{
    const UINT now = RayRegenNow(); rrg.targets = {}; if (!((now & rtp::HAND_SUN && want & 1) || (now & rtp::HAND_GI && want & 2) || (now & kRrgReflections && want & 16))) return;
    const UINT m = rtIds[30], a = rtIds[26]; ID3D11Texture2D* mat = m < 101 ? rd->renderTargets[m].texture : nullptr; ID3D11Texture2D* alb = a < 101 ? rd->renderTargets[a].texture : nullptr;
    const bool refl = rfl.inputsAt == g_presentIndex + 1;
    if (!mat || !alb || !ReflectShared(mat, rfl.mat11, rfl.mat12, "material (30)") || !ReflectShared(alb, rfl.alb11, rfl.alb12, "albedo (26)")) {
        Log("Ray Regeneration: no shared copy of the game's albedo and material targets; the passes' own filters stay on"); rrg.targetsFailed = true; rrg.nowAt = 0; RayRegenNow(); return; }
    if (!refl) ReflectCopy11(rfl.mat11.Get(), mat);
    if (!refl || !rfl.metal) ReflectCopy11(rfl.alb11.Get(), alb);
    rtp::RayRegenTargets& t = rrg.targets; t.material = rfl.mat12.Get(); t.albedo = rfl.alb12.Get(); t.envmap = refl && now & kRrgReflections ? rfl.env12.Get() : nullptr;
    auto srgb = [](DXGI_FORMAT f) { return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB; };
    D3D11_SHADER_RESOURCE_VIEW_DESC v = {}; if (rd->renderTargets[a].srView) rd->renderTargets[a].srView->GetDesc(&v); t.srgb = srgb(v.Format) && !srgb(t.albedo->GetDesc().Format);   // (a copy whose own format is the sRGB one is converted as it is read)
    t.ggx = EnvIs("F4RHI_GGX", "1") || EnvIs("F4RHI_GGX", "2"); t.metal = rfl.metal; t.envGain = refl ? rfl.pass.settings.envGain : 0;
}
// Direct3D 12, on the passes' list before Begin: the targets made readable, the passes told what to hand over. want: this frame's passes (RtNextRun).
static void RayRegenBegin(ID3D12GraphicsCommandList4*, int want)
{
    const UINT now = RayRegenNow(); rtp::Settings& s = rn.passes.settings; s.outside = now & 7; s.giHold = false; s.level = rrg.level; s.sunNearest = rrg.nearest; s.metalMark = now & rtp::HAND_GI && rrg.metal && metal::Marks() ? rrg.targets.albedo : nullptr; rrg.open[0] = rrg.open[1] = rrg.open[2] = nullptr;
    if ((rrg.giWas ^ now) & 7) { rrg.giWas = now; rn.passes.ResetHistory(); }   // (what the own filter gathered before a gap is of another time, and the other way round)
    if (!now) { rn.passes.outside = nullptr; return; }
    const bool joint = RayRegenJoint(); s.giHold = joint && (want & 16) && (want & 2);
    if (rrg.ray.joint != joint || !rrg.ray.FitsRendered(RenderW(), RenderH())) { rrg.ray.joint = joint; if (!rrg.ray.FitsRendered(RenderW(), RenderH())) WaitForD3D12(dv.lastSubmitted); }   // contexts and textures are made again: no list in flight may use the old ones
    ID3D12Resource* t[3] = { rrg.targets.material, rrg.targets.albedo, rrg.targets.envmap };
    for (int i = 0; i < 3; ++i) if (t[i]) { Transition(t[i], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE); rrg.open[i] = t[i]; }
    rn.passes.outside = [](ID3D12GraphicsCommandList4* l, const rtp::HandOver& h) {
        const bool ok = rrg.ray.Ready() && rrg.ray.Take(l, rn.passes, h, rrg.targets);
        if (!ok && !rrg.ray.Ready()) { static int said = 0; if (!said++) Log("Ray Regeneration: stopped (%s); the passes' own filters from here on", rrg.ray.Error()); }
        return ok; };
}
static void RayRegenEnd()
{
    for (ID3D12Resource*& r : rrg.open) { if (r) Transition(r, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON); r = nullptr; }
}
// The reflections, from Reflections::external.
static bool RayRegenReflections(ID3D12GraphicsCommandList4* l, const rtp::ReflectFrame& f, const rtp::ReflectSignal& s, bool reset)
{
    const bool gap = rrg.reflAt != g_presentIndex; bool ok = false;
    if (rrg.ray.joint) { rtp::HandOver gi; const bool have = rn.passes.settings.giHold && rn.passes.GiHandOver(l, gi); ok = rrg.ray.TakeIndirect(l, rn.passes, have ? &gi : nullptr, &s, have ? *gi.c : f.scene.c, rrg.targets, reset || gap); }
    else ok = rrg.ray.Denoise(l, rfl.pass, f, s, reset || gap);
    if (ok) rrg.reflAt = g_presentIndex + 1;
    else if (!rrg.ray.Ready()) { static int said = 0; if (!said++) Log("Ray Regeneration: stopped (%s); the passes' own filters from here on", rrg.ray.Error()); }
    return ok;
}
// The lamps' pass, later in the frame on a list of its own: its copies of the two targets, readable already.
static void RayRegenLamps(ID3D12Resource* albedo, ID3D12Resource* material, DXGI_FORMAT view)
{
    rtp::RayRegenTargets& t = rrg.targets; t = {}; if (!(RayRegenNow() & rtp::HAND_LIGHTS)) { rn.passes.settings.outside &= ~(UINT)rtp::HAND_LIGHTS; return; }
    t.albedo = albedo; t.material = material; t.ggx = EnvIs("F4RHI_GGX", "1") || EnvIs("F4RHI_GGX", "2"); t.envGain = 0;
    const DXGI_FORMAT f = albedo->GetDesc().Format; t.srgb = view == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB && f != view;
}
