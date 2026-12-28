// What can be used is shown while a key is held (docs\classic\DESIGN.md). Part of hexmove.inl, inside its namespace.
//
// Everything within the picture that use.inl found gets an outline in the colour of its kind and its name: loot amber, doors blue, people
// yellow, what is somebody else's red, empty things grey. The outline is drawn from the finished picture's depth (ground::Box): what is
// seen of the thing itself, so a wall that is cut away hides nothing and a whole one hides it. A person is drawn by their own shapes (outline::Lit). A name needs a ray to the camera; a few
// of them are asked a frame. What the arrow is on gets the same without the key, and lights up.
//   F4RHI_CLASSIC_LOOKKEY=164 : the key, a virtual key code (164: the left Alt; the game's bash and grenade key, which it does not get in this mode).   console: classic look 1|0|key
namespace look {
static bool forced = false; static double heldMs = 0, freeMs = 0, worst = 0; static UINT heldN = 0, freeN = 0;
static bool Held() { return forced || NowMs() - lookAt < 200; }   // a held key's event comes again every frame: no release can be missed
static unsigned Colour(const use::Thing& t) { return t.kind == use::kEmpty ? 0xa5a5a5 : t.owned ? 0xff5252 : t.kind == use::kDoor ? 0x5ac8ff : t.kind == use::kPerson ? 0xffff5a : 0xffb000; }
struct Seen { double at; bool see; }; static std::unordered_map<UINT, Seen> seen;
static bool Visible(const use::Thing& t, const view::Pose& q, const float* me)   // no whole wall between it and the camera
{
    using view::operator+; using view::operator-; using view::operator*; V3 m = use::Middle(t); m.z = t.at.z + t.hi.z - 1; const V3 eye = q.at - m; const float l = sqrtf(view::Dot(eye, eye)), up = fmaxf(0.05f, eye.z / l), far_ = fminf(l, fmaxf(200, me[2] + 1200 - m.z) / up); const V3 dir = eye * (1 / l), end = m + dir * far_; V3 p = m + dir * 3; const float to[3] = { end.x, end.y, end.z };
    for (int i = 0; i < 12; ++i) {
        const float f = world::Pick(&p.x, to, 41); if (f > 1) return true; p = p + (end - p) * f; const UINT w = world::hitLayer;
        if ((w == 1 || w == 2 || w == 13 || w == 17) && !CutAway(&p.x, dir, w) && Away(&p.x, &m.x) + fabsf(p.z - m.z) > 14 && use::RefOf(world::hitNode) != t.handle) return false; p = p + dir * 7;
    }
    return true;
}
static float Floor(const use::Thing& t, float low)   // how far over the box's lowest place the thing begins: the ground it stands on, or that lies in its box, is not part of it
{
    float over = t.person ? 5.f : 3.2f; const float w = t.hi.x - t.lo.x, h = t.hi.z - t.lo.z; for (int i = -2; i <= 2; ++i) { if (i && w < 60) continue; const V3 p = use::World(t, { (t.lo.x + t.hi.x) / 2 + i * w * 0.23f, (t.lo.y + t.hi.y) / 2, t.lo.z }); const int n = NodeAt(p, 60, 0); if (n < 0) continue; const float up = have->grid.nodes[n].high + 5 - low; if (up > over && up < h * 0.6f) over = up; }
    return over;
}
static void Show(const use::Thing& t, bool name, float weight, float lit = 0)
{
    use::Thing n = t; if (t.person) { char* r = hexmove::Held(t.handle); if (!r) return; float p[3]; if (Place(r, p)) memcpy(&n.at, p, 12); Drop(r); }   // walks between two looks
    const unsigned c = Colour(n); const V3 m = use::Middle(n); const float half[3] = { (n.hi.x - n.lo.x) / 2 + 1.5f, (n.hi.y - n.lo.y) / 2 + 1.5f, (n.hi.z - n.lo.z) / 2 + 1.5f }; if (!n.person || !outline::Lit(n.handle, c, lit)) ground::Box(&m.x, half, n.turn, c << 8 | 0xff, Floor(n, m.z - half[2]), lit);   // a person: by their own shapes, whole; else what is seen in the box
    if (!name) return; const float at[3] = { m.x, m.y, n.at.z + n.hi.z + 7 }; char second[64]; if (n.locked) sprintf_s(second, n.lock[0] ? "Locked: %s" : "Locked", n.lock); floattext::Label(n.handle, n.name, c, n.locked ? second : nullptr, 0xff5252, at, weight);
}
static void Frame(const float* me)   // main thread, every frame
{
    const double t0 = NowMs(); const bool held = Held();
    if (held) {
        view::Pose q; if (!classic::ReadPose(q)) return; struct Near { float d; const use::Thing* t; }; static std::vector<Near> l; l.clear(); for (const use::Thing& t : use::things) { const V3 m = use::Middle(t); float x, y; if (!view::Seen(q, m, x, y) || (t.person ? persons::Off(&t.at.x) : CutAway(&m.x))) continue; l.push_back({ Away(&m.x, me) + 2 * fabsf(m.z - me[2]), &t }); }
        std::sort(l.begin(), l.end(), [](const Near& a, const Near& b) { return a.d < b.d; }); int names = 0; for (size_t i = 0; i < l.size() && i < 160; ++i) { const use::Thing& t = *l[i].t; auto f = seen.find(t.handle); if ((f == seen.end() || t0 - f->second.at > 500) && NowMs() - t0 < 0.12) f = seen.insert_or_assign(t.handle, Seen{ t0, Visible(t, q, me) }).first; if (f == seen.end() || !f->second.see) continue; Show(t, names < 60, l[i].d); ++names; }
        if (seen.size() > 600) seen.clear();
    }
    if (!aiming && use::pointed.on && t0 - use::pointed.since > 50) Show(use::pointed.t, !held, 0, 1);   // (with the key held its name is there already)
    const double ms = NowMs() - t0; (held ? heldMs : freeMs) += ms; ++(held ? heldN : freeN); if (held && ms > worst) worst = ms;
}
static bool Console(const char* c)
{
    if (!strncmp(c, "look key", 8)) { alignas(8) char e[0x48] = {}; At<int>(e, 0x30) = LookKey(); At<float>(e, 0x38) = 1; At<float>(e, 0x3c) = 0.5f; Event(e, false); Log("look: a made-up event of key %d, held: taken from the game: %s; shown now: %s", LookKey(), At<int>(e, 0x24) == 2 ? "yes" : "NO", Held() ? "yes" : "NO"); return true; }   // the key's own path, without a key
    float v = 0; if (strncmp(c, "look", 4) || (c[4] && c[4] != ' ')) return false; sscanf_s(c + 4, "%f", &v); forced = v > 0; Log("look: %s; so far %.4f ms a frame with the key (worst %.2f, %u frames), %.4f without (%u frames); making the list %.4f a frame (worst %.2f)", v > 0 ? "on" : "off", heldN ? heldMs / heldN : 0, worst, heldN, freeN ? freeMs / freeN : 0, freeN, use::scanFrames ? use::scanMs / use::scanFrames : 0, use::scanWorst); heldMs = freeMs = worst = 0; heldN = freeN = 0; return true;
}
}   // namespace look
