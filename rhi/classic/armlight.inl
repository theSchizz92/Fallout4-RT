// The light of the character's Pip-Boy, which goes on by itself indoors: in every interior, and in buildings outdoors as the cutaway takes them for inside (Inside). Part of f4rhi.cpp.
//
// A light of ours in the lamp pass's list and in the list that lights what the indirect rays hit, and nowhere else: the game has no light there, so it
// counts for nobody who looks for the player (AIProcess::CalculateLightValue 0x140e76a60 adds up the lights of the ShadowSceneNode), and the player's own Pip-Boy light is
// neither switched nor read for more than whether it is on. It sits a little out from the screen on the left forearm of the third-person model, moves with the
// arm, shines all round and most towards where the screen faces; or it is a wide beam with a weak glow round him, which goes where he looks and not where the arm swings. Everything in the ray scene stops it: walls (also those cut from the picture), things, people; not his own body, which is right beside it and would darken half the room.
// On after half a second inside, off after a second and a half outside. When he switches the game's own light on, that one shines and this one is off until he comes in anew: so the key for the game's light, pressed twice, makes it dark for this stay.
// In power armour it sits on the helmet. No light is added anywhere else.
extern "C++" { namespace byobjects { static bool Within(); } }   // objects.inl
namespace armlight {
using classic::At; using classic::Exe; using floattext::Slot;
struct Shine { bool on = false; float at[3] = {}, face[3] = { 1, 0, 0 }, colour[3] = {}, radius = 600, back = 0.4f; bool beam = false; float egg[3] = {}; };   // egg: rt_lights.hlsl, CarriedEgg
static std::mutex lock; static Shine now;                                                       // main thread writes, the renderer's reads
static float look = 3.0f, reach = 1050, back = 0.4f, size = 7; static int inkForced = -1, forced = -1; static bool worn_ = false, wearAll = false, says = false;   // look: so bright is a white surface at the screen before the tone map
static float beamLook = 2.9f, beamReach = 1500, glow = 0.17f, tilt = 0.2f; static const float kInner = 0.883f, kOuter = 0.4226f, kAllOuter = -0.3f;   // the beam: 28 degrees to each side in full, gone at 65; so much of it all round; so far down it looks
static float level = 0; static bool want = false, suit = false; static const char* why = "";

static int Way()   // F4RHI_CLASSIC_PIPLIGHT (Settings > Gameplay, live): 0 none, 1 all round, 2 a beam (at first)
{
    static int v = 2; static UINT n = 0; if (n++ % 15 == 0) { char e[16]; v = f4opt::Env("F4RHI_CLASSIC_PIPLIGHT", e, sizeof e) ? atoi(e) : 2; if (v < 0 || v > 2) v = 2; } return forced >= 0 ? forced : v;
}
// Where it is: the bone the Pip-Boy hangs on, and which way its screen looks
struct Bones { char *root = nullptr, *pip = nullptr, *fore = nullptr, *hand = nullptr, *screen = nullptr, *glow = nullptr, *head = nullptr; bool worn = false; int seen = 0; };
static const char* NameOf(char* n) { const char* e = At<const char*>(n, 0x10); return e ? e + 0x18 : ""; }
static bool Has(const char* s, const char* part) { const size_t l = strlen(part); for (int i = 0; s[i] && i < 80; ++i) if (!_strnicmp(s + i, part, l)) return true; return false; }
static void Walk(char* n, int depth, Bones& b, bool tell, bool hidden)
{
    if (!n || depth > 50 || ++b.seen > 4000) return; const char* const s = NameOf(n); const bool node = Slot<void* (*)(void*)>(n, 0x18)(n) != nullptr, pip = Has(s, "pipboy") || Has(s, "pip-boy"); hidden = hidden || (At<UINT64>(n, 0x108) & 1);
    if (tell && (pip || Has(s, "screen") || Has(s, "LArm_Fore") || Has(s, "LArm_Hand") || Has(s, "Head"))) Log("arm light:   %s \"%s\"%s, %d down", node ? "node" : "shape", s, hidden ? ", hidden" : "", depth);
    if (node) { if (!_stricmp(s, "PipboyBone") || (pip && !b.pip)) b.pip = n; else if (!_stricmp(s, "LArm_ForeArm2") || (!b.fore && !_stricmp(s, "LArm_ForeArm1"))) b.fore = n; else if (!_stricmp(s, "LArm_Hand")) b.hand = n; else if (!_stricmp(s, "Head") || (!b.head && !_stricmp(s, "C_Head"))) b.head = n; else if (!_stricmp(s, "Screen")) b.screen = n;
        char** kids = At<char**>(n, 0x128); const int c = At<unsigned short>(n, 0x132); for (int i = 0; kids && i < c; ++i) Walk(kids[i], depth + 1, b, tell, hidden); }
    else { if (pip && !hidden) b.worn = true; if (!_strnicmp(s, "ScreenGlowEffect", 16)) b.glow = n; }
}
static Bones bones;
static bool InSuit(void* player) { __try { return reinterpret_cast<bool (*)(void*)>(Exe() + 0x9cc980)(player); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static bool Place(float* at, float* face, bool& worn, bool& games)   // false: there is no such place
{
    __try {
        char* const player = At<char*>(Exe(), 0x5aa4388); if (!player) return false; games = At<void*>(player, 0xc38) != nullptr; if (!(At<unsigned char>(player, 0xdfe) & 0x10)) return false; char* const loaded = At<char*>(player, 0xf0); char* const root = loaded ? At<char*>(loaded, 8) : nullptr; if (!root) return false;
        Bones& b = bones; static UINT n = 0; static int told = 0; if (b.root != root || n++ % 30 == 0) { const bool first = b.root != root && told < 4; if (first) { ++told; Log("arm light: the player's model %p:", root); } b = {}; b.root = root; Walk(root, 0, b, first, false); if (first) Log("arm light: %d parts; the Pip-Boy's bone %s, the forearm's %s, the hand's %s; a Pip-Boy is %sworn", b.seen, b.pip ? NameOf(b.pip) : "-", b.fore ? NameOf(b.fore) : "-", b.hand ? NameOf(b.hand) : "-", b.worn ? "" : "not "); }
        suit = InSuit(player); if (suit) {   // power armour: the lamp on the helmet, looking where he looks and a little down
            if (!b.head) return false; const float* const h = &At<float>(b.head, 0xa0), *const o = &At<float>(root, 0xa0); worn = true; at[6] = At<float>(root, 0x80); at[7] = At<float>(root, 0x84); const float l = std::max(0.1f, hypotf(at[6], at[7])); face[0] = at[6] / l * 0.95f; face[1] = at[7] / l * 0.95f; face[2] = -0.31f; for (int k = 0; k < 3; ++k) { at[k] = h[k] - o[k] + face[k] * 16; at[3 + k] = o[k]; } return at[0] * at[0] + at[1] * at[1] + at[2] * at[2] < 400.f * 400.f; }
        char* const arm = b.pip ? b.pip : b.fore; worn = b.worn; if (!arm) return false; const float* const p = &At<float>(arm, 0xa0); const float* const feet = &At<float>(root, 0xa0); const float* const R = &At<float>(arm, 0x70);
        float along[3] = { 0, 0, -1 }; if (b.hand) { const float* const h = &At<float>(b.hand, 0xa0); float l = 0; for (int k = 0; k < 3; ++k) { along[k] = h[k] - p[k]; l += along[k] * along[k]; } l = sqrtf(l); if (l < 0.5f) return false; for (float& v : along) v /= l; }
        float out[3] = { p[0] - feet[0], p[1] - feet[1], 0 }, d = 0, l = 0; for (int k = 0; k < 3; ++k) d += out[k] * along[k]; for (int k = 0; k < 3; ++k) { out[k] -= along[k] * d; l += out[k] * out[k]; } l = sqrtf(l); if (l < 0.1f) { out[0] = 0; out[1] = 0; out[2] = 1; l = 1; }   // away from the body and across the arm: there the screen looks, whatever the arm does
        for (float& v : out) v /= l; const float* const q = b.screen ? &At<float>(b.screen, 0xa0) : p; float side = 0; for (int k = 0; k < 3; ++k) side += (q[k] - p[k]) * -R[8 + k]; const bool known = b.pip && b.screen && side > 0.5f;   // the bone's third axis points from the screen into the arm
        for (int k = 0; k < 3; ++k) { face[k] = known ? -R[8 + k] : out[k]; at[k] = q[k] - feet[k]; } at[3] = feet[0]; at[4] = feet[1]; at[5] = feet[2]; at[6] = At<float>(root, 0x80); at[7] = At<float>(root, 0x84);   // which way he stands: the model's second axis
        static int said = 0; if (said < 6 && n % 97 == 5) { ++said; float t[3][3]; for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) t[r][k] = R[r * 4 + k]; auto dot = [](const float* a, const float* c) { return a[0] * c[0] + a[1] * c[1] + a[2] * c[2]; }; Log("arm light: at %.1f %.1f %.1f from the feet; the bone's three axes against the arm %.2f %.2f %.2f, outwards %.2f %.2f %.2f, up %.2f %.2f %.2f", at[0], at[1], at[2], dot(t[0], along), dot(t[1], along), dot(t[2], along), dot(t[0], out), dot(t[1], out), dot(t[2], out), t[0][2], t[1][2], t[2][2]); Log("arm light: the screen lies %.1f units out along that axis: it looks to %.2f %.2f %.2f%s", side, face[0], face[1], face[2], known ? "" : " (taken: away from the body)"); }
        return at[0] * at[0] + at[1] * at[1] + at[2] * at[2] < 300.f * 300.f;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The beam: where he looks; standing, slowly towards the arrow on the ground, at most a little behind him; with the crosshair up in a fight at once towards whom it is on. A steady place before his body, so that neither the arm nor a step swings it
static void Beam(const float* p, float* at, float* face, float dt, bool begin)
{
    static float dir[2] = { 0, 1 }, last[2] = {}; static double moved = 0; const double t = NowMs(); const float step = hypotf(p[3] - last[0], p[4] - last[1]); if (step > 15 * dt || begin) moved = t; last[0] = p[3]; last[1] = p[4];
    float l = hypotf(p[6], p[7]), to[2] = { l > 0.1f ? p[6] / l : 0, l > 0.1f ? p[7] / l : 1 }; const bool stands = t - moved > 300; const auto& arrow = hexmove::hover;
    const bool aims = hexmove::aiming; if ((stands || aims) && hexmove::Ours() && arrow.node >= 0 && t - arrow.at < 1500) { const float d[2] = { arrow.hit[0] - p[3], arrow.hit[1] - p[4] }, far_ = hypotf(d[0], d[1]); if (far_ > 60 && far_ < 2500) { float turn = atan2f(to[0] * d[1] - to[1] * d[0], to[0] * d[0] + to[1] * d[1]); turn = std::max(-1.75f, std::min(1.75f, turn)); const float c = cosf(turn), s = sinf(turn), x = to[0]; to[0] = x * c - to[1] * s; to[1] = x * s + to[1] * c; } }
    if (begin) { dir[0] = to[0]; dir[1] = to[1]; } const float turn = atan2f(dir[0] * to[1] - dir[1] * to[0], dir[0] * to[0] + dir[1] * to[1]) * (1 - expf(-dt / (stands && !aims ? 0.4f : 0.15f))), c = cosf(turn), s = sinf(turn), x = dir[0]; dir[0] = x * c - dir[1] * s; dir[1] = x * s + dir[1] * c; l = hypotf(dir[0], dir[1]); dir[0] /= l; dir[1] /= l;
    const float ahead = at[0] * dir[0] + at[1] * dir[1]; if (ahead < 24) for (int i = 0; i < 2; ++i) at[i] += dir[i] * (24 - ahead); const float n = 1 / sqrtf(1 + tilt * tilt); face[0] = dir[0] * n; face[1] = dir[1] * n; face[2] = -tilt * n;
}
static void Glow(bool on)   // the sheet of light over the screen, which the game shows with its own light: shown with ours as well. Not touched while the game's is on
{
    static bool shown = false; __try { char* const g_ = bones.glow; char* const player = At<char*>(Exe(), 0x5aa4388); if (!g_ || !player || At<void*>(player, 0xc38)) { shown = false; return; } if (on == shown && (!on || !(At<UINT64>(g_, 0x108) & 1))) return; if (on) InterlockedAnd64(&At<LONG64>(g_, 0x108), ~1ll); else InterlockedOr64(&At<LONG64>(g_, 0x108), 1ll); shown = on; } __except (EXCEPTION_EXECUTE_HANDLER) { shown = false; }
}
static void Screen(float* c) { __try { for (int i = 0; i < 3; ++i) { const float v = At<float>(Exe(), 0x38ca440 + i * 0x18); if (v >= 0 && v <= 4) c[i] = v; } } __except (EXCEPTION_EXECUTE_HANDLER) {} }   // the colour the player has set for the Pip-Boy (fPipboyEffectColorR, G, B): read, never written
static void Egg(float* to)   // where the opening in the house before him is in the picture (softcut.inl, SoftPut; cut.hlsli, F4CutEgg)
{
    to[0] = to[1] = to[2] = 0; const auto& w = cutaway::wish; const auto& g_ = world::eggs[0]; view::Pose q; if (!w.map || !w.soft_ || w.indoors || g_.open <= 0 || !classic::ReadPose(q)) return; float m[3]; for (int k = 0; k < 3; ++k) m[k] = g_.at[k] + (k < 2 ? world::softPut.e[k] * cutplan::kEggAhead : 60);
    const view::V3 d = { m[0] - q.at.x, m[1] - q.at.y, m[2] - q.at.z }; const float z = view::Dot(d, q.forward); if (z < 100) return; to[0] = view::Dot(d, q.right) / z; to[1] = view::Dot(d, q.up) / z; to[2] = floorf(cutplan::kEgg / z * 8192) + std::min(0.999f, g_.open * g_.open * (3 - 2 * g_.open));
}
static bool Inside() { return world::inside_ || byobjects::Within(); }   // inside a building outdoors: the cutaway's own answers (the map of heights; cut 6: he is in a house by its walls), no second rule here
static void Say(const char* place, int way, bool games)   // tests ("classic pipboy says 1"): the caption tells what is really shown
{
    static UINT n = 0; if (!says || n++ % 8) return; char c[80]; if (level > 0.95f) sprintf_s(c, "%s, PIP-BOY LIGHT %s%s", place, way == 2 ? "BEAM" : "ALL ROUND", suit ? " ON THE HELMET" : ""); else if (level > 0) sprintf_s(c, "%s, PIP-BOY LIGHT CHANGING", place); else sprintf_s(c, "%s, PIP-BOY LIGHT OFF%s%s", place, *why ? ": " : "", why); SetEnvironmentVariableA("F4RHI_COUNTER", c);
}
static void* CellNow() { __try { char* const player = At<char*>(Exe(), 0x5aa4388); return player ? At<void*>(player, 0xb8) : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
static void Frame(bool on)   // main thread, every frame
{
    static float at[3], face[3], first = 0, eased = 0; static double inAt = 0, freshAt = 0, outAt = 0, last = 0; static void* cell = nullptr; static bool dark = false, gamesWas = false, stay = false; const double t = NowMs(); const float dt = (float)std::min(0.1, (t - last) / 1000); last = t; const bool interior = on && cutaway::Indoors(), room = interior || (on && Inside());
    if (!on) { if (level > 0) { level = 0; Glow(false); std::lock_guard<std::mutex> l(lock); now.on = false; } want = stay = false; return; }
    const int way = Way(); float p[8], f[3]; bool worn = false, games = false; const bool there = Place(p, f, worn, games); worn_ = worn; void* const here_ = CellNow();
    // a stay: from coming in until he has been outside for a second and a half, or has gone through a door into another interior
    if (room) { outAt = t; if (!stay || (interior && here_ && here_ != cell)) { if (!stay) inAt = t; freshAt = t; stay = true; dark = false; if (here_) cell = here_; } } else if (stay && t - outAt > 1500) { stay = false; cell = nullptr; } else if (!stay) inAt = t;
    if (stay && games && !gamesWas) dark = true; gamesWas = games;   // his own switch wins, for this stay
    want = stay && t - inAt >= 500 && way > 0 && there && (worn || wearAll) && !games && !dark; why = way == 0 ? "" : games ? "THE GAME'S OWN IS ON" : !there ? "NO PLACE" : !(worn || wearAll) ? "NO PIP-BOY" : dark ? "SWITCHED OFF FOR THIS STAY" : !stay ? "NOT INSIDE" : "";
    { static bool was = false; static int told = 0; if (was != want && told++ < 200) Log("arm light: %s (%s%s%s%s)", want ? "on" : "off", interior ? "an interior" : room ? "inside a building outdoors" : "outdoors", suit ? ", power armour" : "", *why ? ", " : "", why); was = want; }
    const bool begin = level <= 0; level = want ? std::min(1.f, level + dt / 0.3f) : std::max(0.f, level - dt / 0.3f); Say(interior ? "INTERIOR" : room ? "INSIDE" : "OUTDOORS", way, games); if (!there || (level <= 0 && !want)) { level = 0; { std::lock_guard<std::mutex> l(lock); now.on = false; } if (there) Glow(false); return; }
    static bool beam = false; if (begin || way > 0) beam = way == 2; const bool still = !hexmove::Ours();   // (his screen, a talk, a menu: the arm goes up, the light stays where it was to him)
    if (begin || !still) { const float k = begin ? 1 : 1 - expf(-dt / (beam ? 0.3f : 0.2f)); float n = 0; for (int i = 0; i < 3; ++i) { at[i] += (p[i] - at[i]) * k; face[i] += (f[i] - face[i]) * k; n += face[i] * face[i]; } n = sqrtf(std::max(n, 1e-6f)); for (float& v : face) v /= n; }
    const float e = std::max(tint::exposure.load(), 0.02f); if (begin) { first = eased = e; freshAt = t; } eased *= powf(e / eased, 1 - expf(-dt / (t - freshAt < 2000 ? 0.25f : 6.f))); float c[3] = { 1, 1, 1 }; Screen(c); Glow(!suit); if (begin) { static int told = 0; if (told++ < 3) Log("arm light: the colour set for the Pip-Boy is %.2f %.2f %.2f", c[0], c[1], c[2]); }
    float lum = 0, top = 0; for (int i = 0; i < 3; ++i) { c[i] = powf(c[i], 2.2f); lum += c[i] * (i == 0 ? 0.2126f : i == 1 ? 0.7152f : 0.0722f); } if (lum < 1e-4f) { c[0] = c[1] = c[2] = lum = 1; } const float hint = suit ? 0 : inkForced > 0 ? 0.8f : 0.16f; for (float& v : c) { v = 1 - hint + hint * v / lum; top = std::max(top, v); } if (top > 1.7f) for (float& v : c) v *= 1.7f / top;   // as bright in either colour; a helmet's lamp is white
    const float s = level * level * (3 - 2 * level), bright_ = (beam ? beamLook : look) * std::min(1 / eased, 1.6f / first) * s;   // as bright in the picture in a dark room as in the street, once the eye is used to the place; after that it is a lamp like any other: when another one swings by and the picture gets darker, so does what this one lights
    float here[3] = { at[0], at[1], at[2] }, axis[3] = { face[0], face[1], face[2] }; static bool was = false; if (beam) { static float kept[6]; if (!still || begin || !was) { Beam(p, here, axis, dt, begin || !was); memcpy(kept, here, 12); memcpy(kept + 3, axis, 12); } else { memcpy(here, kept, 12); memcpy(axis, kept + 3, 12); } } was = beam; if (says && beam) { static UINT n = 0; float d = (atan2f(axis[0], axis[1]) - atan2f(p[6], p[7])) * 57.2958f; d -= 360 * floorf((d + 180) / 360); if (n++ % 6 == 0 && (level < 1 || fabsf(d) > 4)) Log("arm light: the beam %.0f degrees beside where he faces, he faces %.0f, level %.2f%s", d, atan2f(p[6], p[7]) * 57.2958f, level, hexmove::aiming ? ", aiming" : ""); }   // tests
    { std::lock_guard<std::mutex> l(lock); now.on = s > 0.002f; now.beam = beam; for (int i = 0; i < 3; ++i) { now.at[i] = p[3 + i] + here[i] + axis[i] * 6; now.face[i] = axis[i]; now.colour[i] = c[i] * bright_; } now.radius = beam ? beamReach : reach; now.back = beam ? glow : back; Egg(now.egg); }
}
static Shine Read() { std::lock_guard<std::mutex> l(lock); return now; } static int alone = 1; static bool Lit() { return alone && Read().on; }   // test word "classic pipboy alone 0|1": 0: no lamp pass where the game has no lamp of its own
static const void* Key() { return &now; }
static float Size() { return size; }
static UINT Append(rtp::Light* lights, UINT n, UINT room, const float* posAdjust, std::vector<const void*>* keys)   // the lamp pass's list (keys) and the one of the indirect light's hits
{
    const Shine w = Read(); if (!w.on || n >= room) return n; rtp::Light l = {}; for (int k = 0; k < 3; ++k) { l.pos[k] = w.at[k] - posAdjust[k]; l.color[k] = w.colour[k]; l.axis[k] = w.face[k]; g_armPlace[k] = w.at[k]; } l.radius = w.radius; l.atten[0] = 0; l.atten[1] = l.atten[2] = 1;
    if (keys) { l.flags = rtp::LIGHT_SPOT; l.exponent = -(floorf((w.beam ? kInner : 1) * 1024) + w.back); l.cosOuter = w.beam ? kOuter : kAllOuter; memcpy(l.atten, w.egg, 12); keys->push_back(Key()); g_armAt = g_presentIndex + 1; }
    else if (w.beam) { rtp::Light r = l; for (float& v : r.color) v *= w.back; if (n + 1 < room) lights[n++] = r; for (float& v : l.color) v *= 1 - w.back; l.flags = rtp::LIGHT_SPOT; l.exponent = 0.6f; l.cosOuter = kOuter; }   // (what the hits get: the glow, and the beam by the game's own cone)
    else for (float& v : l.color) v *= w.back + (1 - w.back) * 0.325f;   // (the hits' cone would be dark behind it: all round at its mean)
    lights[n++] = l; return n;
}
static bool Console(const char* c)   // "classic pipboy way|ink|wear|body|says N", "classic pipboy look|reach|back|size|beamlook|beamreach|glow|tilt X": tests
{
    char w[16] = {}; float v = 0; if (strncmp(c, "pipboy ", 7) || sscanf_s(c + 7, "%15s %f", w, (unsigned)sizeof w, &v) < 2) return false; static const struct { const char* name; float* to; } numbers[] = { { "size", &size }, { "beamlook", &beamLook }, { "beamreach", &beamReach }, { "glow", &glow }, { "tilt", &tilt }, { "look", &look }, { "reach", &reach }, { "back", &back } };
    if (!strcmp(w, "way")) forced = (int)v; else if (!strcmp(w, "ink")) inkForced = (int)v; else if (!strcmp(w, "wear")) wearAll = v > 0; else if (!strcmp(w, "body")) g_armBody = v > 0; else if (!strcmp(w, "says")) says = v > 0; else if (!strcmp(w, "alone")) alone = v > 0; else { bool known = false; for (const auto& q : numbers) if (!strcmp(w, q.name)) { *q.to = v; known = true; } if (!known) return false; }
    Log("console: classic pipboy %s %.3f", w, v); return true;
}
}   // namespace armlight
