// The classic mode's turn-based combat, part 4: everybody in a fight stands on a hexagon of his own. Part of combat.inl, inside its namespace.
//
// One fighter, one hexagon: it is his from the moment it is given out until he is dead or down. Whoever is more than kOnIt units from the middle of his
// (the fight begins, a blow pushed him, he got up again, an animation took him along) walks to the nearest free one, is eased onto its middle over the last
// steps and turns back to where he looked. It costs no action points. A turn begins when all of them stand, or when their time is over.
// Who cannot walk (a turret, somebody in a piece of furniture) keeps his place, and the hexagon under him is his.
static const float kOnIt = 8, kEase = 44, kFar = 100; static const double kWalkTime = 2500, kUpTime = 8000;   // kEase: to the farthest corner of a hexagon, the most anybody is moved without walking, where the game does not let him walk
struct Stand {
    unsigned id = 0; bool has = false, fixed = false, tight = false, gaveUp = false, told = false; hexes::V3 spot{}, mid{};   // spot: where one stands in it; the middle, or beside it where the middle is no ground
    enum { kStands, kUp, kSent, kEased, kTurns } phase = kStands; float from[3] = {}, lost[3] = {}, face = 0, moved = 0, last[3] = {}; hexes::V3 now{}; double t0 = 0, since = 0, frame = 0, still = 0; int tries = 0, again = 0, fails = 0; int stuck = 0, pins = 0; bool kept = false; float rest[3] = {}; double pinned = 0; bool hit = false, later = false; bool roomy = false, walked = false; std::vector<hexes::V3> barred; double done = 0;   // again: how often it was pushed off the same hexagon at once; roomy: a big body that needs the hexagons round its own free as well
};
static const float kStepOver = 70;   // the farthest anybody goes outside his own turn: one hexagon. Farther is the first move of his own
static unsigned Acting() { const turns::Fighter* c = order.Current(); return c && state != kPeace && state != kNext && !(state == kRest && after == kNext) ? c->id : 0; }   // who may do something now; 0: between two turns
static bool runs = false;   // the player was under way when the fight began
static std::vector<Stand> stands; static double settleLooked = 0; static int settled = 0;
static float Flat(const float* a, const hexes::V3& b) { const float x = a[0] - b.x, y = a[1] - b.y; return sqrtf(x * x + y * y); }
static Stand& StandOf(unsigned id) { for (Stand& s : stands) if (s.id == id) return s; stands.emplace_back(); stands.back().id = id; return stands.back(); }
static bool Lives(unsigned id) { const turns::Fighter* f = order.Find(id); void* a = f && !f->out ? ActorOf(id) : nullptr; return a && !Down(a); }
static bool Fixed(void* a) { char* const race = At<char*>(a, 0x418); return race && At<unsigned>(race, 0x1a0) >> 9 & 1; }
static bool NeverWalks(void* a) { return Fixed(a) || At<unsigned>(a, 0x134) >> 18 & 3; }   // its race does not (a turret), or it is in a piece of furniture
static bool Rooted(void* a) { return NeverWalks(a) || !At<void*>(a, 0x308); }   // ... or the game has given it nothing to walk with yet: it is far off. In its own turn it comes all the same, while nobody sees it
static bool OffMiddle(int node) { const hexes::Node& o = hexmove::have->grid.nodes[node]; const hexes::V3 m = hexmove::have->grid.layout.Middle(o.hex); const float x = o.at.x - m.x, y = o.at.y - m.y; return x * x + y * y > kOnIt * kOnIt; }   // its middle is no ground: beside a wall
static bool Fits(int node)   // is there room for a body on its middle? A railing or a post there pushes one off again. Asked of the game's collision once for each hexagon
{
    static UINT layer = 0; static std::unordered_map<int, bool> known; if (layer != hexmove::layer) { layer = hexmove::layer; known.clear(); } const auto f = known.find(node); if (f != known.end()) return f->second; const hexes::V3 at = hexmove::have->grid.nodes[node].at;
    return known[node] = hexmove::Wide({ at.x - 20, at.y, at.z }, at) && hexmove::Wide({ at.x, at.y + 20, at.z }, at);
}
static bool NoStand(int node) { return OffMiddle(node) || !Fits(node); }
static bool Gap(int node) { static UINT layer = 0; static std::unordered_map<int, bool> known; if (layer != hexmove::layer) { layer = hexmove::layer; known.clear(); } const auto f = known.find(node); return f != known.end() ? f->second : known[node] = goways::Narrow(hexmove::have->grid, node); }   // a doorway: who stands there is in everybody's way
static bool Wild(void* a) { return hexmove::clean::Spared(static_cast<char*>(a)); }   // an animal, what hovers: it goes as the game moves it, so it is never sent on a walk for less than a hexagon, and its height is the game's
static bool Taken(int node, unsigned but)   // by a fighter it was given to, or by somebody else who stands there
{
    const auto& g = hexmove::have->grid; const hexes::Node& o = g.nodes[node]; for (const Stand& s : stands) if (s.has && s.id != but && g.layout.At(s.mid.x, s.mid.y) == o.hex && fabsf(s.spot.z - o.at.z) < 90 && Lives(s.id)) return true; else if (s.roomy && s.has && s.id != but && hexes::Distance(g.layout.At(s.mid.x, s.mid.y), o.hex) < 2 && fabsf(s.spot.z - o.at.z) < 90 && Lives(s.id)) return true;
    for (const auto& p : hexmove::people) if (p.form != but && !order.Find(p.form) && g.layout.At(p.at.x, p.at.y) == o.hex && fabsf(p.at.z - o.at.z) < 90) return true;
    if (but != 0x14 && !order.Find(0x14)) { const float* p = Place(Player()); if (g.layout.At(p[0], p[1]) == o.hex && fabsf(p[2] - o.at.z) < 90) return true; } return false;
}
static bool Crowded(int node, unsigned but) { const auto& g = hexmove::have->grid; const hexes::Node& o = g.nodes[node]; for (const Stand& s : stands) if (s.has && s.id != but && hexes::Distance(g.layout.At(s.mid.x, s.mid.y), o.hex) < 2 && fabsf(s.spot.z - o.at.z) < 90 && Lives(s.id)) return true; return false; }   // somebody has it or one beside it
static void Give(Stand& s, int node) { const auto& g = hexmove::have->grid; const hexes::Node& o = g.nodes[node]; s.spot = o.at; s.mid = g.layout.Middle(o.hex); s.mid.z = o.at.z; s.has = true; }
static int FreeNear(void* a, unsigned id, bool walks)   // the nearest free hexagon he can get to, -1: none. Where the middle is ground first
{
    const float* p = Place(a); const hexes::V3 me = { p[0], p[1], p[2] }; if (!hexmove::have) return -1; const auto& g = hexmove::have->grid; const int own = hexmove::NodeAt(me, 120, 2); if (own < 0) return -1; struct Try { float cost; int node; }; static std::vector<Try> all; all.clear(); const hexes::Hex h = g.layout.At(p[0], p[1]);
    const Stand& own_ = StandOf(id); const int R = own_.roomy ? 4 : 3; for (int q = -R; q <= R; ++q) for (int r = -R; r <= R; ++r) for (int n = g.First({ h.q + q, h.r + r }); n >= 0; n = g.nodes[n].next) { const hexes::Node& o = g.nodes[n]; if (fabsf(o.at.z - p[2]) > kFar || hexmove::isle[n] != hexmove::isle[own] || Taken(n, id) || (walks && own_.roomy && Crowded(n, id))) continue; bool bad = false; if (walks) for (const hexes::V3& b : own_.barred) bad = bad || (fabsf(b.x - o.at.x) < 40 && fabsf(b.y - o.at.y) < 40); if (bad) continue; float cost = Flat(p, o.at); if (walks) { if (cost > kStepOver) cost += 60; if (NoStand(n)) cost += 120; else if (Gap(n)) cost += 45; if (id == 0x14 && runs) cost += 10 - ((o.at.x - p[0]) * sinf(At<float>(a, 0xc8)) + (o.at.y - p[1]) * cosf(At<float>(a, 0xc8))) * 0.2f; } all.push_back({ cost, n }); }   // not in a doorway if one before or behind it is about as near; and the player, who was running, rather on than back
    std::sort(all.begin(), all.end(), [](const Try& x, const Try& y) { return x.cost < y.cost; }); std::vector<int> way; int looked = 0;
    for (const Try& t : all) { if (!walks || t.node == own) return t.node; if (++looked > 8) break; if (hexmove::Way(own, t.node, way) && way.size() <= 6) return t.node; } return -1;
}
static bool GoodEnd(int n, unsigned id) { return n >= 0 && !Taken(n, id) && !NoStand(n); }   // may a walk end there?
static void Reserve(unsigned id, const float* to) { const int n = hexmove::NodeAt({ to[0], to[1], to[2] }); if (n >= 0) { Stand& s = StandOf(id); Give(s, n); s.tight = true; s.gaveUp = false; s.fixed = false; } }
static bool Bring(void* a, const float* v, int axes);
static void PutDown(void* a, const hexes::V3& to) { if (a == Player()) hexmove::use::PutAt(to, At<float>(a, 0xc8)); else Bring(a, &to.x); }
static bool Doing(unsigned id, void* a)   // somebody who is at something: let him finish
{
    const turns::Fighter* c = order.Current(); const bool his = c && c->id == id; if (loose.actor == a || fireBy == a) return true; if (id == 0x14 && (state == kPlayerActs || hexmove::use::stage != hexmove::use::kIdle)) return true; return his && (state == kActing || state == kWalking);
}
static void Settled(Stand& s, void* a, const char* how)
{
    const float* p = Place(a); ++settled; Log("combat: %08x %s from %.0f %.0f %.0f to the hexagon at %.0f %.0f %.0f: %.1f units, %.0f ms%s%s; stands %.1f from its middle, facing %.0f", s.id, how, s.from[0], s.from[1], s.from[2], s.mid.x, s.mid.y, s.mid.z, Flat(s.from, s.mid), NowMs() - s.t0, s.walked ? ", walked" : "", s.moved > 0.5f ? ", eased in" : "", Flat(p, s.mid), At<float>(a, 0xc8) / view::kRad);
    s.phase = Stand::kStands; s.tight = false; s.stuck = 0; s.hit = false; s.done = NowMs(); if (Flat(p, s.mid) < 2) { s.fails = 0; if (s.barred.size() > 6) s.barred.clear(); } if (s.id == 0x14) memcpy(playerAt, p, 12);   // it costs him nothing
}
static void GiveUp(Stand& s, void* a, const char* why) { const float* p = Place(a); memcpy(s.lost, p, 12); if (s.has) s.barred.push_back(s.spot); ++s.fails; s.gaveUp = s.fails % 2 == 0;
    if (s.walked && s.has && Dist(p, s.from) < 15) { if (++s.stuck == 2) { s.barred.clear(); s.gaveUp = false; Log("combat: %08x is wedged at %.0f %.0f %.0f and cannot walk out: it climbs out", s.id, p[0], p[1], p[2]); } } else s.stuck = 0; if (s.fails >= 2 && s.stuck < 2 && s.id != 0x14) { s.stuck = 2; s.barred.clear(); s.gaveUp = false; Log("combat: %08x has not got to a hexagon twice (now at %.0f %.0f %.0f): it is moved onto the nearest at walking pace", s.id, p[0], p[1], p[2]); }   // another hexagon at once, then not before the next turn
     s.phase = Stand::kStands; s.tight = false; if (hexmove::Moving(a)) hexmove::Stop(a); const int n = FreeNear(a, s.id, false); if (n >= 0) Give(s, n); else s.has = false; Log("combat: %08x keeps its place at %.0f %.0f %.0f: %s", s.id, p[0], p[1], p[2], why); if (s.id == 0x14) memcpy(playerAt, p, 12); }
static void SettleLook()   // who stands where; who has to go
{
    if (!hexmove::have || hexmove::isle.empty()) return; hexmove::Shut(); settleLooked = NowMs(); struct Need { float d; unsigned id; }; static std::vector<Need> need; need.clear();
    for (const turns::Fighter& f : order.all) if (!f.out) if (void* a = ActorOf(f.id)) {
        Stand& s = StandOf(f.id); if (Down(a)) { s.has = false; s.phase = Stand::kStands; continue; } if (Knocked(a) || Staggering(a) || Reeling(a)) { s.hit = true; s.later = false; } if (s.phase >= Stand::kSent || Doing(f.id, a)) continue; const float* p = Place(a); const bool rooted = Rooted(a); if (Dist(p, s.last) > 2) { memcpy(s.last, p, 12); s.still = NowMs(); }
        if (s.has && !rooted && (Flat(p, s.mid) <= (s.tight ? 1.5f : kOnIt) || (Flat(p, s.spot) <= (s.tight ? 1.5f : kOnIt) && Flat(&s.spot.x, s.mid) > kOnIt)) && fabsf(p[2] - s.spot.z) < kFar) { s.phase = Stand::kStands; s.gaveUp = s.tight = false; continue; }
        if (rooted) { if (!s.fixed || !s.has || Flat(p, s.mid) > 45) { s.has = false; const int n = FreeNear(a, f.id, false); if (n >= 0) Give(s, n); if (!s.fixed || !s.told) Log("combat: %08x %s cannot walk: %s", f.id, Name(a), n >= 0 ? "the hexagon under it is its own" : "there is no hexagon under it"); s.fixed = s.told = true; } s.phase = Stand::kStands; continue; } s.fixed = false;
        if (Knocked(a) || Staggering(a) || Reeling(a)) { if (s.phase != Stand::kUp) { s.phase = Stand::kUp; s.since = NowMs(); s.gaveUp = false; if (Knocked(a)) s.has = false; } continue; }
        if (const unsigned now_ = Acting(); now_ ? now_ != f.id : s.later) continue; s.later = false;   // one at a time
        if (s.gaveUp && Dist(p, s.lost) < kOnIt) continue; if (f.id == 0x14 && (hexmove::Moving(a) || (state == kPlayers && !s.tight && NowMs() - s.still < 400))) continue;   // on his way, or led by the keys
        if (!s.tight) { const int n = hexmove::NodeAt({ p[0], p[1], p[2] }, 120, 0); if (n >= 0 && !Taken(n, f.id) && !OffMiddle(n) && Flat(p, hexmove::have->grid.layout.Middle(hexmove::have->grid.nodes[n].hex)) <= kOnIt) { Give(s, n); s.phase = Stand::kStands; s.gaveUp = false; continue; } }   // it stands on one already
        s.phase = Stand::kStands; const hexes::V3 m = hexmove::have->grid.layout.Middle(hexmove::have->grid.layout.At(p[0], p[1])); need.push_back({ Flat(p, m), f.id }); }
    std::sort(need.begin(), need.end(), [](const Need& x, const Need& y) { return x.d < y.d; });   // of two in one hexagon the nearer one keeps it
    for (const Need& n : need) { void* a = ActorOf(n.id); Stand& s = StandOf(n.id); const float* p = Place(a); int k = -1; if (s.tight && s.has && Flat(p, s.spot) < 90) k = hexmove::NodeAt(s.spot, 40, 0); if (k < 0 || Taken(k, n.id)) k = FreeNear(a, n.id, true); memcpy(s.from, p, 12); s.face = At<float>(a, 0xc8); s.moved = 0; s.tries = 0; s.walked = false;
        if (NowMs() - s.done < 2500 && !s.hit && s.has && k >= 0 && Flat(&s.spot.x, hexmove::have->grid.nodes[k].at) < 20) { if (++s.again >= 2) {   // two bodies push one another off: this one goes where it has room
            if (s.roomy) { s.t0 = NowMs(); GiveUp(s, a, "it is pushed off wherever it goes"); continue; } bool by = false; for (const Stand& o : stands) if (&o != &s && Lives(o.id)) by = by || Dist(Place(ActorOf(o.id)), p) < 125; s.roomy = by; s.barred.push_back(s.spot); s.again = 0; for (Stand& o : stands) if (&o != &s && o.has && Dist(&o.spot.x, &s.spot.x) < 160) o.again = 0; k = FreeNear(a, n.id, true); Log("combat: %08x is pushed off its hexagon at once each time: it takes another%s", n.id, by ? ", with room round it" : ""); } } else if (NowMs() - s.done > 5000) s.again = 0;
        s.t0 = s.since = NowMs();
        if (k < 0) { GiveUp(s, a, "no free hexagon within reach"); continue; } if (const float far_ = Flat(p, hexmove::have->grid.nodes[k].at); far_ > kStepOver && Acting() != n.id && !s.hit) { s.later = true; Log("combat: %08x is %.0f units from a free hexagon: it goes there at the beginning of its own turn", n.id, far_); continue; } Give(s, k); s.phase = Stand::kSent; s.frame = 0; }
}
static int pinCount = 0;
static void Keep(Stand& s, void* a, double t)   // whoever stands in the others' turns stays on the spot: an animal's idle motion takes it along, a body that goes by pushes. Corrections of a unit or two
{
    const bool wild = a != Player() && Wild(a); if (!s.has || s.fixed || (s.hit && !wild) || s.later || s.gaveUp || !order.Current() || Acting() == s.id || Doing(s.id, a) || Knocked(a) || Staggering(a) || Reeling(a) || hexmove::Moving(a) || Rooted(a)) { s.kept = false; s.pins = 0; return; }
    const float* p = Place(a); if (!s.kept) { s.kept = true; s.pins = 0; memcpy(s.rest, p, 12); if (Flat(p, s.spot) < 3) memcpy(s.rest, &s.spot.x, 8); return; } const hexes::V3 to = { s.rest[0], s.rest[1], p[2] }; const float off = Flat(p, to);  if (off < 0.4f || off > 40) return;
    const bool each = a != Player() && !hexmove::BodyOf(static_cast<char*>(a)).flies; if (t - s.pinned < (each ? 7 : 30) || (!each && (off < 1.5f || s.pins > 200))) return;   // each: a deathclaw told to stand in its run goes on sideways, seventy units a second, a ghoul twenty, as long as nobody holds it: at every picture, and without an end
    s.pinned = t; ++s.pins; ++pinCount; if (off > 2.5f && a != Player()) hexmove::Halt(static_cast<char*>(a));   // it walks
     if (a == Player()) PutDown(a, to); else Bring(a, &to.x, 2);
}
static void SettleFrame()   // every frame of a fight, main thread
{
    const double t = NowMs(); if (t - settleLooked > 100) SettleLook();
    for (Stand& s : stands) { void* const a = s.phase == Stand::kStands && Lives(s.id) ? ActorOf(s.id) : nullptr; if (a) Keep(s, a, t); else s.kept = false; hexmove::clean::Root(s.id, s.kept && a != Player() && Wild(a)); }
    for (Stand& s : stands) if (s.phase >= Stand::kSent) {
        void* a = Lives(s.id) ? ActorOf(s.id) : nullptr; if (!a) { s.phase = Stand::kStands; s.has = false; continue; } if (Knocked(a) || Staggering(a)) { if (hexmove::Moving(a)) hexmove::Stop(a); s.phase = Stand::kUp; s.since = t; continue; } const float* p = Place(a); const float off = Flat(p, s.spot);
        if (s.phase == Stand::kSent) {
            Unit* u = s.id == 0x14 ? nullptr : Find(a); if (u && u->held.load() && !u->entered.load() && t - s.since < 500) continue;   // it is being stopped first
            const float ease = Wild(a) ? 130.f : kEase;   // (an animal needs a second to set off and runs past so near a place)
            const bool climbs = s.stuck > 1 && s.id != 0x14 && off < 220;   // thrown over a wall or in behind something: no walk leads out, so it is moved over what is in the way, at walking pace
            if (climbs) { if (hexmove::Moving(a)) hexmove::Stop(a); s.phase = Stand::kEased; s.now = { p[0], p[1], p[2] }; s.frame = t; s.still = t; continue; }
            if (s.frame > t) continue; if (s.frame == 0 || s.frame == s.still) { s.frame = t; s.still = 0; if (off > (Wild(a) ? ease : 20)) { ++s.tries; s.walked = true; const float to[3] = { s.spot.x, s.spot.y, s.spot.z }; if (hexmove::ActorGoTo(a, to, off > 45 && a != Player() && !Wild(a))) continue; } }
            const bool late = t - s.since > kWalkTime || (s.tries > 1 && !hexmove::Moving(a)) || (s.walked && s.id != 0x14 && t - s.since > 1500 && Dist(p, s.from) < 10); if (hexmove::Moving(a) && !late && !(s.id == 0x14 && hexmove::mine && hexmove::mine->state == hexmove::kThere)) continue; if (hexmove::Moving(a) && s.id != 0x14) hexmove::Stop(a);
            if (off > ease || (off > 10 && s.id != 0x14 && !hexmove::Wide({ p[0], p[1], p[2] }, s.spot))) {   // (never through anything)
                 if (!late) { s.frame = s.still = t + 350; continue; }   // (just on its feet again: the game does not yet let it walk)
                 GiveUp(s, a, late ? "it did not get to its hexagon in time" : "nothing leads it to its hexagon"); continue; } s.phase = Stand::kEased; s.now = { p[0], p[1], p[2] }; s.frame = t; s.still = t;
        }
        if (s.phase == Stand::kEased) {
            const float dx = s.spot.x - s.now.x, dy = s.spot.y - s.now.y, l = sqrtf(dx * dx + dy * dy), dt = (float)min(50., t - s.frame) / 1000; s.frame = t;
            if (l > 0.05f) { const float k = min(1.f, max(45.f, min(260.f, 15 * l)) * dt / l), dz = s.spot.z - s.now.z; s.now.x += dx * k; s.now.y += dy * k; const bool wild = Wild(a) && s.stuck < 2; if (!wild && (fabsf(dz) < 40 || s.stuck > 1)) s.now.z += dz * k; s.moved += l * k; s.still = t; if (wild) Bring(a, &s.now.x, 2); else PutDown(a, s.now); continue; }
            if (off > 1.5f && t - s.still < 400) continue; s.phase = Stand::kTurns;
        }
        if (s.phase == Stand::kTurns) {   // back to where he looked
            float d = fmodf(s.face - At<float>(a, 0xc8), 6.2831853f); if (d > 3.1415927f) d -= 6.2831853f; if (d < -3.1415927f) d += 6.2831853f; const float most = 12.f * (float)min(50., max(1., t - s.frame)) / 1000; s.frame = t;
            if (fabsf(d) > 0.03f && t - s.still < 1200) { Fn<void>(0xd720c0, a, At<float>(a, 0xc8) + max(-most, min(most, d))); continue; } Settled(s, a, "goes");
        }
    }
}
static bool Settling(unsigned only, double most)   // is anybody (or this one) still on the way to his hexagon? Not for longer than so long
{
    SettleLook(); static double froms[2] = {}, asked_[2] = {}; static unsigned of = 0; double& from = froms[only != 0]; if (NowMs() - asked_[only != 0] > 300 || (only && only != of)) from = 0; asked_[only != 0] = NowMs(); if (only) of = only; bool busy = false; for (const Stand& s : stands) busy = busy || (s.phase && (!only || s.id == only) && Lives(s.id) && (s.phase != Stand::kUp || NowMs() - s.since < kUpTime)); if (!busy) { from = 0; return false; }
    if (!from) from = NowMs(); if (NowMs() - from < most) return true; from = 0; return false;
}
static void OnHexagons()   // at the beginning of each turn: does everybody stand on one?
{
    int n = 0, m = 0, rooted = 0, twice = 0; float worst = 0; char l[300] = ""; for (const turns::Fighter& f : order.all) if (!f.out) if (void* a = ActorOf(f.id)) { if (Down(a)) continue; const Stand& s = StandOf(f.id); if (s.fixed) { ++rooted; continue; } ++m; const float* p = Place(a); const float d = s.has ? Flat(p, s.mid) : hexmove::have ? Flat(p, hexmove::have->grid.layout.Middle(hexmove::have->grid.layout.At(p[0], p[1]))) : 999; if (d <= kOnIt) ++n; else if (strlen(l) < 240) sprintf_s(l + strlen(l), sizeof l - strlen(l), "; %08x %.0f off%s%s", f.id, d, s.gaveUp ? " (it could not get there)" : s.later ? " (in its own turn)" : "", Knocked(a) ? " (lying)" : ""); worst = max(worst, d); for (const Stand& o : stands) if (&o != &s && s.has && o.has && Lives(o.id) && Dist(&o.mid.x, &s.mid.x) < 5) ++twice; }
    Log("combat: on hexagons: %d of %d, worst %.1f units%s; %d cannot walk; %d share one", n, m, worst, l, rooted, twice / 2); for (Stand& s : stands) if (s.gaveUp && s.fails < 6) s.gaveUp = false;   // once more before the next turn
}
static void SettleEnd() { for (Stand& s : stands) if (s.phase >= Stand::kSent && s.id == 0x14 && hexmove::Moving(Player())) hexmove::Stop(Player()); for (Stand& s : stands) hexmove::clean::Root(s.id, false); stands.clear(); }
