// The classic mode's turn-based combat, part 5: one at a time. Part of combat.inl, inside its namespace.
//
// The rule: nobody does anything before whoever had the turn has been still for kStill ms without a break, and whoever was hit is back on his hexagon.
// Still: feet that move less than 2 units in 0.1 s, no walk, attack, reload, stagger, fall, getting up or going to the hexagon, the gun down, everybody in the fight.
// What moves all the same outside its own turn is added up and told at the end of the fight (actor-seconds).
static const double kStill = 200, kStillLying = 14000;   // a body stuck in something does not stop the fight: how long it is waited for, turns::Patience says (when somebody was knocked down: 4 s from when he stands again, 14 in all)
static turns::Still KindOf(const char* why) { return !strcmp(why, "moves") ? turns::kSways : !strcmp(why, "attacks") ? turns::kStrikes : !strcmp(why, "staggers") ? turns::kStaggers : !strcmp(why, "walks") || !strncmp(why, "goes", 4) ? turns::kReturns : !strcmp(why, "falls") || !strncmp(why, "lies", 4) ? turns::kLies : turns::kWeapon; }   // the words of Busy
struct Track { unsigned id = 0; float at[3] = {}; double t = 0, seen = 0, frame = 0, until = 0; bool moves = false; float out = 0, opened = 0, back = 0; };
static std::vector<Track> tracks; static double busyAt = 0, stillLeast = 1e9; static unsigned busyWho = 0, limits = 0, turnsDone = 0; static const char* busyWhy = ""; static struct { float s = 0; unsigned who = 0, turn = 0; } worstRun;
static Track& TrackOf(unsigned id) { for (Track& k : tracks) if (k.id == id) return k; tracks.emplace_back(); tracks.back().id = id; return tracks.back(); }
static bool Moves(Track& k, const float* p, double now)
{
    const float dx = p[0] - k.at[0], dy = p[1] - k.at[1], d = max(sqrtf(dx * dx + dy * dy), fabsf(p[2] - k.at[2]) - 4); if (!k.t || now - k.seen > 400) { memcpy(k.at, p, 12); k.t = now; k.moves = false; } else { if (d > 2) { k.moves = true; k.until = now + 100; memcpy(k.at, p, 12); k.t = now; } else if (now - k.t >= 100) { memcpy(k.at, p, 12); k.t = now; } if (now > k.until) k.moves = false; } k.seen = now; return k.moves;
}
static bool Lowers(const Gun& g) { const double shot = g.shotAt.load(); return shot && g.gun && NowMs() - shot < 2500; }   // after a shot, until it is down (a turret's never goes down)
static std::vector<unsigned> gated;   // everybody of the fight and near it: no goal of the game's own is taken, so nobody walks off by himself; the ways of the turns are given past that (hexmove::Hold)
static void Gated(bool on)
{
    const int n = ListedCount(); auto actor = [n](unsigned id) -> void* { for (int k = 1; k < n; ++k) if (void* a = Listed(k)) if (FormId(a) == id) return a; return nullptr; };
    if (on) for (int i = 1; i < n; ++i) if (void* a = Listed(i)) if (a != loose.actor && !Down(a) && At<void*>(a, 0x300)) { const unsigned id = FormId(a); if ((order.Find(id) || Away(a) <= 33 * turns::kHex) && gated.size() < 44 && std::find(gated.begin(), gated.end(), id) == gated.end()) { gated.push_back(id); hexmove::Hold(a, true); } }
    for (size_t i = 0; i < gated.size();) { void* const a = actor(gated[i]); if (on && a && a != loose.actor && !Down(a)) { ++i; continue; } if (a) hexmove::Hold(a, false); else hexmove::Ungate(gated[i]); gated.erase(gated.begin() + i); }
}
static const char* Busy(unsigned id, void* a, bool moves)   // what somebody is still at; null: nothing
{
    if (moves) return "moves"; if (hexmove::Moving(a) || loose.actor == a) return "walks"; if (Knocked(a)) return "lies or gets up"; if (Staggering(a) || Reeling(a)) return "staggers"; if (Attacking(a)) return "attacks";
    const int d = Drawn(a); if (d && d != 3) return "draws a weapon"; if (Unit* u = Find(a)) { if (u->order.load() != kNone) return "acts"; if (!Wild(a) && Lowers(u->gun)) return "lowers the gun"; } else if (a == Player() && Lowers(playerGun)) return "lowers the gun";
    for (const Stand& s : stands) if (s.id == id && s.phase >= Stand::kSent) return "goes to the hexagon"; return nullptr;
}
static void Trace(unsigned id, void* a)   // where somebody goes who should stand still: a line every 0.2 s, 60 in all
{
    static int said = 0; static double at = 0; static unsigned of = 0; const double now = NowMs(); if (said >= 60 || (of == id && now - at < 200)) return; of = id; at = now; ++said; const float* p = Place(a); float d = 1e9f; void* by = nullptr; const int n = ListedCount(); for (int i = 0; i < n; ++i) if (void* b = Listed(i)) if (b != a) if (const float e = Dist(p, Place(b)); e < d) { d = e; by = b; }
    const Stand& s = StandOf(id); Unit* const u = Find(a); Log("combat:   %08x at %.1f %.1f %.1f, heading %.0f, %.1f from its middle; the nearest is %08x, %.0f away; state %08x %08x, attack %d, held %d, a way %d", id, p[0], p[1], p[2], At<float>(a, 0xc8) / view::kRad, s.has ? Flat(p, s.mid) : -1, by ? FormId(by) : 0, d, At<unsigned>(a, 0x130), At<unsigned>(a, 0x134), Attacking(a), u ? (int)u->entered.load() : -1, (int)hexmove::Moving(a));
}
static void StillFrame()   // every frame of a fight, after the settling
{
    const double now = NowMs(); const turns::Fighter* c = order.Current(); const unsigned turn = c ? c->id : 0; static double last = 0; const float dt = (float)min(0.1, max(0., (now - last) / 1000)); last = now;
    for (const turns::Fighter& f : order.all) if (void* a = ActorOf(f.id)) {
        Track& k = TrackOf(f.id); bool moves = Moves(k, Place(a), now); if (moves && a != Player()) { const Stand& s = StandOf(f.id); if (s.kept && Flat(Place(a), { s.rest[0], s.rest[1], 0 }) < (Wild(a) ? 40 : 12)) moves = false; }   /* it sways on the spot, or was brushed: nobody waits for that */ if (f.out && !Down(a)) continue; if (f.out || Down(a)) { if (!k.frame) k.frame = now; if (now - k.frame < 800) { busyAt = now; busyWho = f.id; busyWhy = "falls"; } continue; } k.frame = 0;
        const char* const b = Busy(f.id, a, moves); if (b) { busyAt = now; busyWho = f.id; busyWhy = b; } const bool attacks = Attacking(a) != 0; if (!moves && !attacks) continue; const Stand& s = StandOf(f.id);
        if (Knocked(a) || Staggering(a) || Reeling(a) || s.phase == Stand::kUp) continue; if (!turn) { k.opened += dt; continue; } if (f.id == turn) continue; if (s.hit || s.phase >= Stand::kSent || (s.done && now - s.done < 250) || (At<unsigned>(a, 0x134) >> 18 & 3)) { k.back += dt; continue; }
        Trace(f.id, a); const float was = k.out; k.out += dt; if (k.out > worstRun.s) { worstRun.s = k.out; worstRun.who = f.id; worstRun.turn = turn; } if (was < 0.1f && k.out >= 0.1f) Log("combat: %08x %s %s in the turn of %08x (state %d)", f.id, Name(a), attacks ? "attacks" : "moves", turn, state);
    }
    const int n = ListedCount(); for (int i = 1; turn && i < n; ++i) if (void* a = Listed(i)) if (!Down(a) && Away(a) < 33 * turns::kHex) if (const unsigned id = FormId(a); !order.Find(id)) {   // whoever is near and not in the fight
        Track& k = TrackOf(id); if (!Moves(k, Place(a), now)) continue; const float was = k.out; k.out += dt; if (k.out > worstRun.s) { worstRun.s = k.out; worstRun.who = id; worstRun.turn = turn; } if (was < 0.1f && k.out >= 0.1f) Log("combat: %08x %s, not in the fight, moves in the turn of %08x (%.0f away)", id, Name(a), turn, Away(a)); }
}
static bool Rested()   // may the next one begin?
{
    const double now = NowMs(), still = now - max(busyAt, turnSince); if (now - since < 150) return false; if (still >= kStill) { if (order.Current()) stillLeast = min(stillLeast, still); ++turnsDone; Log("combat: everybody has been still for %.2f s (the last: %08x %s)", still / 1000, busyWho, busyWhy); return true; }
    static double lay = 0; bool lies = false; for (const turns::Fighter& f : order.all) if (!f.out) if (void* a = ActorOf(f.id)) lies = lies || (Knocked(a) && !Down(a)); if (lies) lay = now; if (now - max(since, lay) < turns::Patience(lies ? turns::kLies : KindOf(busyWhy)) && now - since < kStillLying) return false;   // (who only sways on the spot, as what hovers does, keeps nobody waiting)
    ++limits; ++turnsDone; stillLeast = min(stillLeast, still); Log("combat: the turn passes on after %.1f s although %08x still %s", (now - since) / 1000, busyWho, busyWhy); return true;
}
static void StillReport()
{
    float out = 0, opened = 0, back = 0; for (const Track& k : tracks) { out += k.out; opened += k.opened; back += k.back; } void* const w = worstRun.who ? ActorOf(worstRun.who) : nullptr; char l[120] = ""; if (worstRun.who) sprintf_s(l, " (the worst: %08x %.30s, %.2f s, last in the turn of %08x)", worstRun.who, w ? Name(w) : "", worstRun.s, worstRun.turn);
    Log("combat: outside their own turns: %.2f actor-seconds of movement or attacks%s; back onto the hexagon after a hit, or out of a chair %.2f; on the way to it at the beginning %.2f. %u times passed on, the least stillness before it %.2f s, the limit used %u times; %d rounds; %d small corrections of those who stand", out, l, back, opened, turnsDone, stillLeast > 1e8 ? 0 : stillLeast / 1000, limits, order.round, pinCount);
}
static void StillBegin() { pinCount = 0; tracks.clear(); busyAt = NowMs(); stillLeast = 1e9; limits = turnsDone = 0; worstRun = {}; busyWho = 0; busyWhy = ""; }
