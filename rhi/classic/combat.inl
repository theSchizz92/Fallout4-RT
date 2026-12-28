// The classic mode's turn-based combat, part 2: the turns (rules: turns.h; the game's side: combat_engine.inl). Part of f4rhi.cpp.
//
// Everything here runs on the main thread, once a frame. A fight begins when an enemy who is aware of the player is near enough on his floor, has
// a short way to him or fires at him (Meets), and ends when none is left near, or when a whole round long nobody could do anything (Pause). In between one person acts at a time; everybody else in the fight is held. Outside a fight the player walks
// about as ever with the weapon in hand; a click on an enemy is the first attack, and no round flies at him.
//   F4RHI_CLASSIC_COMBAT=0 : the game's own combat stays.   Tests: "classic combat ..." in the F4RHI_CONSOLE list (Command below).
extern "C++" {
namespace fight {
static const unsigned kYellow = 0xffff5a, kRed = 0xff5252, kGreen = 0x00ff00, kWhite = 0xffffff, kGrey = 0xa5a5a5;
static void* Listed(int i)   // the i-th actor with a full brain, 0 = the player; adds no reference (main thread, used at once)
{
    if (i == 0) return Player(); char* l = static_cast<char*>(Global(kProcessLists)); if (!l) return nullptr; const unsigned* h = At<const unsigned*>(l, 0x40); const unsigned n = At<unsigned>(l, 0x50); if (!h || (unsigned)i > n || n > 4096) return nullptr;
    void* a = Resolve(h[i - 1]); if (a) Release(a); return a;
}
static int ListedCount() { char* l = static_cast<char*>(Global(kProcessLists)); return l ? (int)min(At<unsigned>(l, 0x50), 4096u) + 1 : 1; }
static float Away(void* a) { return Dist(Place(a), Place(Player())); }
static int Whole(void* a, size_t av) { return (int)(Value(a, av) + 0.5f); }

// ---- the state ----
enum State { kPeace, kBegin, kNext, kThink, kActing, kWalking, kPlayers, kPlayerActs, kRest };
static State state = kPeace, after = kNext; static turns::Order order; static turns::Dice dice; static bool enabled = false; static double restUntil = 0, since = 0, turnSince = 0; static int tried = 0, emptyRounds = 0, fights = 0, walkHexes = 0, walkCost = 0; static float walkFrom[3];
static turns::Mode mode = turns::kSingle; static float playerAt[3]; static double costMs = 0, worstMs = 0; static unsigned costFrames = 0; static double settleMs = 0;
static struct { std::atomic<bool> attack{ false }, endTurn{ false }, endFight{ false }, nextMode{ false }, aim{ false }, reload{ false }; std::atomic<unsigned> target{ 0 }; } asked;   // from the keys or the console
static struct { bool on = false, away = false, calm = false; double at = 0; } armed;   // the weapon is in his hand, by the weapon box or the game's own key: outside a fight the arrow is the red crosshair wherever it is, and every click an attack: on whoever is under it, friend or not, else on that place. To walk or use things with it in hand: the right button (calm: the crosshair is yellow and clicks do what they do without a weapon; again: red), or the keys. Drawn anew it is red. away: to be put away as soon as it is out
static std::atomic<double> forceAt{ -1e9 }; static bool Forced() { return NowMs() - forceAt.load() < 200; }   // the key for sprinting is held (its event comes again every frame): whoever is under the arrow counts, friend or not
static struct { std::atomic<bool> click{ false }, ready{ false }; std::atomic<unsigned> over{ 0 }, target{ 0 }; bool on = false, spot = false; float at[3] = {}; turns::Fighter f; } opener;   // ready: a click is an attack now; spot: this one goes at a place, at
      // over: whom the red crosshair is on; target: whom it was on at the click   // ... outside a fight: the first shot, free; whoever it wakes begins the fight (Step)
static void* fireBy = nullptr;   // who fires outside the turns (FireAt)
static int walkTries = 0; static bool ownTurnTold = false;
static turns::Lull lull; static bool did = false, farWay = false, toPlayer = false; static int duds = 0; static double pausedAt = -1;   // did: somebody was attacked in this turn, or he came nearer; farWay: his way is too long to be begun; toPlayer: this walk only brings a friend back; duds: attacks of this turn that no round came of; pausedAt: when a fight stopped because nobody could do anything, -1: none did
static void* ActorOf(unsigned id) { if (id == 0x14) return Player(); const int n = unitCount.load(); for (int i = 0; i < n; ++i) if (void* a = units[i].actor.load()) if (FormId(a) == id) return a; if (state == kPeace && id) for (int i = 1, k = ListedCount(); i < k; ++i) if (void* a = Listed(i)) if (FormId(a) == id) return a; return nullptr; }   // (outside a fight whoever is attacked is not one of the units yet)
static void Go(State s) { state = s; hexmove::fightOn = s != kPeace; fighting.store(s != kPeace, std::memory_order_relaxed); since = NowMs(); }
static void Rest(double ms, State then) { after = then; restUntil = NowMs() + ms; Go(kRest); }
static turns::Fighter Fresh(void* a) { turns::Fighter f; f.id = FormId(a); f.side = a != Player() && Hostile(a, Player()) ? 1 : 0; f.sequence = turns::Sequence(Whole(a, kPerception)); f.agility = Whole(a, kAgility); f.most = turns::ActionPoints(f.agility); return f; }
static void Draw_(bool out) { void* const p = Player(); (*reinterpret_cast<void (__fastcall***)(void*, bool)>(p))[0x648 / 8](p, out); }
static void Arm(bool on, const char* why, bool away = false)   // away: the weapon goes back as well
{
    if (on == armed.on) return; armed.on = on; armed.calm = false; armed.at = NowMs(); opener.click = false; hexmove::armed = on && state == kPeace; hexmove::disarm = false; const int d = Drawn(Player()); Log("combat: the weapon is %s: %s (weapon state %d)", on ? "in his hand" : "put away", why, d);
    armed.away = false; if (on ? d == 0 : away && d == 3) Draw_(on); else if (away && !on && d) armed.away = true; if (on) { static bool told = false; if (!told) { told = true; ShowLine("Weapon in hand: clicks attack. Right button: clicks walk. Held: put it away."); } }
}
static void Hand()   // every frame: what the game says of the weapon goes, whoever drew it or put it away
{
    const int d = Drawn(Player()); const bool out = d >= 1 && d <= 3; const double t = NowMs() - armed.at; if (armed.away && d == 3) { armed.away = false; Draw_(false); }
    if (!armed.on && !armed.away && out && t > 1000) Arm(true, "it was drawn"); else if (armed.on && !out && t > (d ? 1000 : 3000)) Arm(false, "it is not out any more");
    hexmove::armed = armed.on && state == kPeace; if (hexmove::flip.exchange(false) && armed.on && state == kPeace) { armed.calm = !armed.calm; if (armed.calm) hexmove::moveMode = true; Log("combat: the right button: clicks %s", armed.calm ? "walk and use, the weapon stays out" : "attack"); }
    if (hexmove::disarm.exchange(false) && armed.on && state == kPeace) Arm(false, "the right button", true);
    hexmove::rooted = (opener.on || state == kPlayerActs || fireBy == Player()) && leave.rounds.load() > 0;   // until the last round has left; then he goes where he was sent meanwhile
}
static turns::Mode FirstMode(const Weapon& w) { return mode != turns::kAimed && turns::Has(mode, w.automatic, w.melee) ? mode : turns::kSingle; }   // (the choice of a part needs a turn)
static void NextMode(const Weapon& w)   // the weapon box: single or burst, as in the old games (V: an aimed shot, in a fight)
{
    mode = mode == turns::kSingle && turns::Has(turns::kBurst, w.automatic, w.melee) ? turns::kBurst : turns::kSingle; Log("combat: mode %s", turns::ModeName(mode)); if (!w.automatic && !w.melee) ShowLine("This weapon fires single shots only.");
}
static turns::Mode ModeFor(const Weapon& w) { return turns::Has(mode, w.automatic, w.melee) ? mode : turns::kSingle; }
static void HudAp()   // every frame of a fight
{
    const turns::Fighter* p = order.Find(0x14); if (!p || state == kPeace) { ShowFight(false, false, 0, 0, ""); ShowWeapon("", 0); return; }
    const turns::Fighter* c = order.Current(); const bool mine = c && c->id == 0x14 && (state == kPlayers || state == kPlayerActs || (state == kRest && after == kPlayers)); void* a = c ? ActorOf(c->id) : nullptr; ShowFight(true, mine, p->ap, p->most, c && c->id == 0x14 ? nullptr : a ? Name(a) : "?", !c || c->side);
    static double looked = 0; if (NowMs() - looked < 250) return; looked = NowMs(); void* const me = Player(); const Weapon w = InHand(me); const turns::Mode m = ModeFor(w); static const char* const names[] = { "SINGLE", "AIMED", "BURST", "AUTO" }; ShowWeapon(w.melee && m != turns::kAimed ? "MELEE" : names[m], turns::AttackCost(m, w.melee)); ShowArmour(turns::ArmorClass(Whole(me, kAgility), Fn<float>(0xd97050, me), mine ? 0 : p->ap));
}
static void Tell(const char* form, const char* a = "", const char* b = "", int n = 0) { char t[200]; _snprintf_s(t, _TRUNCATE, form, a, b, n); ShowLine(t); }   // for the message screen

// ---- to hit ----
static bool raysTold = false, raysQuiet = false; struct Sight { int blocked = 0, inLine = 0; };
static Sight Look(void* from, void* at, const Weapon& w)   // five rays to the target through what stops the weapon's own projectile
{
    Sight s; const P3 a = AimPoint(from), c = AimPoint(at); const float* feet = Place(at); const float h = c.z - feet[2], l = sqrtf((c.x - a.x) * (c.x - a.x) + (c.y - a.y) * (c.y - a.y)) + 0.01f, sx = (c.y - a.y) / l * 15, sy = -(c.x - a.x) / l * 15; const float start[3] = { a.x, a.y, a.z + 15 };
    const float to[5][3] = { { c.x, c.y, feet[2] + h * 1.4f }, { c.x, c.y, c.z }, { c.x + sx, c.y + sy, c.z }, { c.x - sx, c.y - sy, c.z }, { c.x, c.y, feet[2] + h * 0.4f } }; void* people[4] = {}; if (!w.projectile) return s;
    for (const float* e : to) { float hit[3] = {}; void* what = nullptr; float share = 0; if (Fn<bool>(0x10b0dc0, from, w.projectile, w.speed, start, e, static_cast<float*>(hit), &what, &share) || what == at || what == from || share > 0.98f) continue;
        if (what && At<unsigned char>(what, 0x1a) == 0x41) { bool known = false; for (void*& p : people) { if (p == what) { known = true; break; } if (!p) { p = what; break; } } if (!known) ++s.inLine; } else { ++s.blocked; if (raysTold && !raysQuiet) Log("combat:   the ray to %.0f %.0f %.0f ends after %.2f of the way at %.0f %.0f %.0f (%08x)", e[0], e[1], e[2], share, hit[0], hit[1], hit[2], what ? FormId(what) : 0); } }
    return s;
}
static int Ranks(void* a, const Weapon& w)   // how far the perk that goes with the weapon has been taken, 0..5 (each rank is a form of its own; pistols and rifles are not told apart: the better of the two counts)
{
    static const unsigned commando[] = { 0x4a0c5, 0x4a0c6, 0x4a0c7, 0x6fa24, 0x65e0d }, rifleman[] = { 0x4a0b6, 0x4a0b7, 0x4a0b8, 0x6fa20, 0x65e52 }, gunslinger[] = { 0x4a09f, 0x4a0a9, 0x4a0aa, 0x6fa1e, 0x65e24 }, leagues[] = { 0x4a0b5, 0xe36fc, 0xe36fd, 0xe36fe, 0x65e05 }, fist[] = { 0x1dafe, 0x1daff, 0x1db00, 0x65e42, 0x65e43 };
    auto count = [&](const unsigned* l) { int n = 0; for (int i = 0; i < 5; ++i) if (void* p = Fn<void*>(0x152c90, l[i])) if (Fn<unsigned char>(0xda6600, a, p)) ++n; return n; }; return w.melee ? count(w.type <= 0 ? fist : leagues) : w.automatic ? count(commando) : max(count(rifleman), count(gunslinger));
}
static int Chance(void* from, void* at, const Weapon& w, turns::Mode m, Sight* seen = nullptr, bool quiet = false)
{
    turns::Shot s; const bool player = from == Player(); s.player = player; s.perception = max(1, Whole(from, kPerception)); s.melee = w.melee; s.aimed = m == turns::kAimed; s.skill = turns::Skill(Whole(from, w.melee ? kStrength : w.automatic ? kAgility : kPerception), player ? Ranks(from, w) : 0); s.distance = max(1, turns::Hexes(Dist(Place(from), Place(at))));
    const turns::Fighter* t = order.Find(FormId(at)); s.armor = turns::ArmorClass(Whole(at, kAgility), Fn<float>(0xd97050, at), t ? t->ap : 0); s.down = Life(at) == 8; if (!w.melee) { raysQuiet = quiet; const Sight k = Look(from, at, w); s.blocked = k.blocked; s.inLine = k.inLine; if (seen) *seen = k; }
    const int c = turns::HitChance(s); if (!quiet) Log("combat: %08x at %08x: %d %% (skill %d, %d hexes, armour class %d, %d of 5 rays blocked, %d people in the line)", FormId(from), FormId(at), c, s.skill, s.distance, s.armor, s.blocked, s.inLine); return c;
}
static float Higher(void* a, void* b) { return Place(a)[2] - Place(b)[2]; }
static void* Nearest(void* of, int side)   // the nearest of the other side; who is on another floor counts as farther, the stairs are between them
{ void* best = nullptr; float d = 1e9f; for (const turns::Fighter& f : order.all) if (!f.out && f.side != side) if (void* a = ActorOf(f.id)) if (!Down(a)) { const float h = Higher(a, of), e = Dist(Place(of), Place(a)) + (turns::SameFloor(h) ? 0 : 3 * fabsf(h)); if (e < d) { d = e; best = a; } } return best; }
static bool After(void* a, void* b) { if (Fn<bool>(0xdff960, a, b)) return true; return TargetOf(a) == b; }   // does a fight b?
static bool Aware(void* a)   // an enemy who goes for the player, or for one of his side close by. Who fights others only is not in a fight with him
{
    if (a == Player() || Down(a) || !At<void*>(a, 0x300) || !InCombat(a) || !Hostile(a, Player())) return false; if (After(a, Player())) return true;
    for (int i = 1, n = ListedCount(); i < n; ++i) if (void* b = Listed(i)) if (b != a && !Down(b) && Beside(b) && !Hostile(b, Player()) && After(a, b)) return true; return false;
}
static struct { unsigned id = 0; double at = 0; } woken;   // whom the player attacked outside a fight, and when
static bool Meets(void* a, bool fired)   // does the fight begin with him? (turns::Begins)
{
    const bool attacked = woken.id && woken.id == FormId(a) && NowMs() - woken.at < 4000; turns::Meeting m; m.distance = turns::Hexes(Away(a)); m.reach = turns::Reach(Whole(a, kPerception)); m.rise = Higher(a, Player()); m.fired = fired || attacked; if (pausedAt >= 0) m.paused = NowMs() - pausedAt;
    if (turns::Asks(m)) {   // the way is looked for once a second: it is a long search where there is none
        static struct { unsigned id = 0; double at = 0; int way = -1; } known[16]; static int next = 0; const unsigned id = FormId(a); int i = 0; while (i < 16 && known[i].id != id) ++i; if (i == 16) { i = next++ & 15; known[i] = {}; known[i].id = id; } if (!known[i].at || NowMs() - known[i].at > 1000) { known[i].at = NowMs(); known[i].way = hexmove::Cost(Place(a), Place(Player())); } m.way = known[i].way;
        if (m.fired || m.paused < 1e8) { const Weapon w = InHand(a); void* t = TargetOf(a); if (!t || !Beside(t) || Hostile(t, Player())) t = Player(); m.chance = attacked || (fired && w.melee) ? 95 : w.melee ? 0 : Chance(a, t, w, turns::kSingle, nullptr, true); } }
    return turns::Begins(m);
}
static bool NeverWalks(void* a);
static bool Can(const turns::Fighter& f, bool atOnce = false)   // could he do anything to anybody, from where he stands or by a way that is not too long? atOnce: in this turn
{
    void* const a = ActorOf(f.id); if (!a || f.out || Down(a)) return false; const Weapon w = InHand(a); if (a == Player()) { for (const turns::Fighter& o : order.all) if (o.side && !o.out) if (void* t = ActorOf(o.id)) if (!Down(t) && (w.melee ? Away(t) <= 160 : Chance(a, t, w, turns::kSingle, nullptr, true) > 0)) return true; return false; }
    void* const t = Nearest(a, f.side); if (!t || (!f.side && Dist(Place(a), Place(t)) > 25 * turns::kHex)) return false; const int chance = w.melee ? 0 : Chance(a, t, w, turns::kSingle, nullptr, true); if (chance > 0) return true; const bool walks = !NeverWalks(a); if (!walks) return w.melee && Dist(Place(a), Place(t)) <= 160;
    int way = hexmove::Cost(Place(a), Place(t)); if (way < 0 && turns::SameFloor(Higher(a, t))) way = turns::Hexes(Dist(Place(a), Place(t)));   /* somebody stands in the way, or the hexagons end there: his turn shows it */ const int aTurn = turns::HexesATurn(f.most, Fn<unsigned char>(0xdf76c0, a) & 3); return atOnce ? way >= 0 && way <= aTurn : turns::CanAct(chance, way, aTurn, walks, !f.side);
}
static bool AnyCan() { for (const turns::Fighter& f : order.all) if (Can(f)) return true; return false; }

static struct { void* actor = nullptr; float far_ = 0, last[3]; double until = 0, still = 0; } loose;   // its own brain takes it nearer: where the hex ground ends (no round of it flies: it has no leave)
#include "combat_settle.inl"   // ... everybody on a hexagon of his own
#include "combat_still.inl"   // ... and one at a time
// ---- beginning, joining, end ----
static void Enter(void* a) { if (a == Player()) { if (!order.Find(0x14)) order.Join(Fresh(a)); return; } Unit* u = Add(a); if (!u) return; if (order.Find(FormId(a))) { u->held = true; return; } u->held = true; const turns::Fighter f = Fresh(a); order.Join(f); const Weapon w = InHand(a); Log("combat: %08x %s joins, side %d, sequence %d, %d action points, %d hexes away, weapon type %d%s", f.id, Name(a), f.side, f.sequence, f.most, turns::Hexes(Away(a)), w.type, w.automatic ? " automatic" : ""); if (!w.melee && w.magazine && !Magazine(a)) Fill(a); }   // (rounds refused before the fight began may have emptied it: that costs him no turn)
static bool Aside(void* a)   // an enemy on another floor who is after somebody there: that fight stands still as long as this one lasts, and takes no turns in it
{
    if (turns::SameFloor(Higher(a, Player()))) return false; void* const t = TargetOf(a); return t ? t != Player() && (!Beside(t) || Hostile(t, Player())) : !Aware(a);
}
static void Gather() { const int n = ListedCount(); for (int i = 1; i < n; ++i) if (void* a = Listed(i)) if (a != Player() && !Down(a) && At<void*>(a, 0x300) && InCombat(a)) { if (a == loose.actor) continue; const bool foe = Hostile(a, Player()); if (Away(a) > (foe ? 33 : 25) * turns::kHex) { if (!foe && Away(a) < 6000) if (Unit* u = Add(a)) u->held = true; continue; }   // friends farther off than that wait for the end; enemies come nearer, but no round of theirs flies
         if (foe && !order.Find(FormId(a)) && Aside(a)) { if (Unit* u = Add(a)) u->held = true; continue; }
         turns::Fighter* f = order.Find(FormId(a)); if (!f || !Find(a) || !Find(a)->held.load()) if (!f || !f->out) Enter(a); }
    if (state != kPeace) Gated(true); }
static void EndFight(const char* why, const char* told = "The fight is over.")
{
    Forbid(); const int n = unitCount.load(); for (int i = 0; i < n; ++i) if (void* a = units[i].actor.load()) { hexmove::Stop(a); units[i].order = kNone; units[i].held = false; if (!Down(a) && !Hostile(a, Player())) if (void* q = Global(kTaskQueue)) Fn<void>(0xd59d60, q, a); }
    Log("combat: the fight is over after %d rounds: %s", order.round, why); StillReport(); Gated(false); Tell(told); SettleEnd(); refusalsTold = 0; order = turns::Order(); loose.actor = nullptr; Go(kPeace); HudAp(); if (costFrames) Log("combat: the turns cost %.4f ms a frame of the main thread on average, %.2f ms at worst (%u frames)", costMs / costFrames, worstMs, costFrames);
}
static void Pause(const char* why) { pausedAt = NowMs(); EndFight(why, "Nobody can reach anybody: the fight stops for now."); }   // it begins again by itself when somebody can (Meets)
static bool AnybodyNear() { for (const turns::Fighter& f : order.all) if (f.side && !f.out) if (void* a = ActorOf(f.id)) if (!Down(a) && Away(a) <= 25 * turns::kHex) return true; return false; }
static std::vector<std::string> killed;   // told after the shot that did it
static void Drop()   // who is gone from the world leaves; the dead are out
{
    const int n = unitCount.load(); for (int i = 0; i < n; ++i) if (void* a = units[i].actor.load()) { void* now = Resolve(units[i].handle); if (now) Release(now); turns::Fighter* f = order.Find(FormId(a)); if (now == a && At<void*>(a, 0x300)) { if (f && !f->out && Down(a)) { f->out = true; if (Dead(a)) { if (state == kActing || state == kPlayerActs) killed.push_back(Name(a)); else Tell(a == Player() ? "You were killed." : "%s was killed.", Name(a)); } Log("combat: %08x %s is out: life state %d, health %.0f", f->id, Name(a), Life(a), Value(a, kHealth)); } if (state != kPeace || units[i].held.load() || holdAll.load() || (!Dead(a) && units[i].entered.load() && At<void*>(a, 0x328))) continue; }
        /* after a fight: once its brain is its own again, or gone */ if (f) f->out = true; units[i].actor = nullptr; units[i].held = units[i].entered = false; Release(a); }
}

// ---- the acts ----
static struct { unsigned target = 0; int cost = 0, hits = 0, rounds = 0; unsigned bits = 0; bool critical = false; int blocked = 0, part = -1; } act;
static void KeepPoint() { void* t = act.part >= 0 && act.target ? ActorOf(act.target) : nullptr; float p[3]; if (t && aimed::Point(t, act.part, p)) PointAt(p); }   // the part may move until the round leaves
static void Outcome(turns::Fighter& f, void* a)   // told once it has happened; what the game did not carry out costs nothing
{
    if (!act.target) return; if (const int fired = shots.load(); fired > 0 && fired < act.rounds) { act.hits = turns::HitsAmong(act.bits, fired); act.rounds = fired; }   // a burst that ended with its target: what really left the gun
    void* t = ActorOf(act.target); if (!shots.load()) { ++duds; f.ap += act.cost; Log("combat: nothing was fired: %d action points given back", act.cost); } else if (t) { char s[48]; if (act.hits && !blows.load() && a && blowWas) {   // the muzzle is lower than the eyes: a round can catch on an edge that the rays passed. In plain view the dice are kept to.
            Log("combat: %d round(s) meant to hit were stopped on the way; %d of 5 rays were blocked%s", act.hits, act.blocked, act.blocked < 3 ? ": it counts as a hit" : ""); if (act.blocked < 3 && !Down(t)) blowWas(a, t, 0, nullptr); }
        const int landed = blows.load(); if (!act.hits) sprintf_s(s, "Missed"); else if (!landed) sprintf_s(s, "Something was in the way"); else if (act.critical) sprintf_s(s, "Critical hit"); else if (act.rounds > 1) sprintf_s(s, "%d of %d hit", act.hits, act.rounds); else if (act.part >= 0 && *aimed::Name(t, act.part)) sprintf_s(s, "Hit: %.30s", aimed::Name(t, act.part)); else sprintf_s(s, "Hit"); { const bool me = a == Player(), at = t == Player(); const char* who = at ? "you" : Name(t); const int n = (int)(hurt.load() + 0.5f); char part[48] = ""; if (act.part >= 0 && *aimed::Name(t, act.part)) sprintf_s(part, " in the %.36s", aimed::Name(t, act.part)); char burst[48] = ""; if (act.rounds > 1) { if (act.hits && landed) sprintf_s(burst, " (%d of %d rounds)", act.hits, act.rounds); else sprintf_s(burst, " (%d rounds)", act.rounds); } char l[260];
          if (!act.hits) { if (me) sprintf_s(l, "You missed%s.", burst); else sprintf_s(l, "%.60s missed %.60s%s.", a ? Name(a) : "", who, burst); } else if (!landed) sprintf_s(l, "The shot at %.60s was stopped on the way.", who); else sprintf_s(l, "%.60s %shit %.60s%s for %d hit points%s.", me ? "You" : a ? Name(a) : "", act.critical ? "critically " : "", who, part, n, burst); ShowLine(l); }
        ShowOver(t, s, act.hits && landed ? kRed : kGrey, 2); } act.target = 0;
}
static bool Attack(turns::Fighter& f, void* a, void* target, turns::Mode m, int part = -1)   // paid and thrown for; carried out in the actor's own update, the player's in PlayerCarry
{
    const Weapon w = InHand(a); if (!turns::Has(m, w.automatic, w.melee)) m = turns::kSingle; const int loaded = w.melee || !w.magazine ? 32 : (int)Magazine(a), rounds = turns::Rounds(m, loaded); Sight seen; int chance = Chance(a, target, w, m, &seen); if (m != turns::kAimed) part = -1; if (part >= 0 && chance > 0) { const float own = aimed::Chance(a, target, part); if (own >= 0) chance = min(95, (int)(own + 0.5f)); } if (rounds <= 0 || chance <= 0 || !turns::Pay(f, turns::AttackCost(m, w.melee))) return false;
    const turns::Volley v = turns::Throw(dice, chance, rounds, Whole(a, kLuck)); Log("combat: %08x %s attacks %08x %s: %s, %d round(s), %d %%: %d to hit%s; %d action points left", f.id, Name(a), FormId(target), Name(target), turns::ModeName(m), rounds, chance, v.hits, v.critical ? ", critical" : "", f.ap);
    act.target = FormId(target); act.cost = turns::AttackCost(m, w.melee); act.hits = v.hits; act.bits = v.bits; act.rounds = v.rounds; act.critical = v.critical; act.blocked = seen.blocked; act.part = part;
    Permit(a, target, rounds, v.bits, v.critical ? 2.f : 1.f); KeepPoint(); const int action = FireAction(w, false); if (a == Player()) { asked.target = FormId(target); return true; }
    if (!Fn<bool>(0xdff960, a, target)) if (void* p = At<void*>(a, 0x300)) { Fn<void>(0xe3b430, p, a, target, 0); Log("combat: %08x was not yet fighting %08x: it is now: %s", f.id, FormId(target), Fn<bool>(0xdff960, a, target) ? "yes" : "NO"); }   // (the game drops the hits on whoever is not among the targets of one's group)
    Unit* u = Find(a); if (!u) return false; u->target = target; u->action = action; u->phase = 0; u->result = 0; u->order.store(kAttack, std::memory_order_release); return true;
}
static float walked = 0, walkLast[3]; static struct { bool on = false; float to[3]; } jump;   // jump: nobody saw it go, so it is there already
static goways::Field fieldThere, fieldBack; static bool noGround = false;   // noGround: the hexagons do not lead there, or it stands on none
static bool Shown(const hexes::V3& at, void* a, const view::Pose& q)   // would the player see a there?
{
    float x, y; if (!view::Seen(q, { at.x, at.y, at.z + 60 }, x, y)) return false; if (persons::Off(&at.x)) return false; hexmove::use::Thing t{}; t.at = at; t.lo = { -20, -20, 0 }; t.hi = { 20, 20, 90 }; t.handle = HandleOf(a); return hexmove::look::Visible(t, q, Place(Player()));
}
static bool Unseen(void* a, const std::vector<int>& way)   // the whole walk: out of the picture, on a floor that is cut away, behind a whole wall
{
    view::Pose q; if (!classic::ReadPose(q)) return false; const float* p = Place(a); if (Shown({ p[0], p[1], p[2] }, a, q)) return false; for (size_t i = 0; i < way.size(); i += i + 3 < way.size() ? 2 : 1) if (Shown(hexmove::have->grid.nodes[way[i]].at, a, q)) return false; return true;
}
// Whose way is too long for this fight (turns::TooFar; farWay) does not set off while everybody waits: an enemy only if nobody sees it, a friend not at all.
static bool Walk(turns::Fighter& f, void* a, void* target, int hexes, bool away, bool shoots)   // to the free hexagon, no more than so many steps on, from which the way that is left is shortest (goways.h); who shoots: where he sees the target. False: none is better than where he stands
{
    noGround = farWay = false; if (!hexmove::have || hexmove::isle.empty() || hexes <= 0) return false; const double t0 = ::NowMs(); const float* const p = Place(a), *const o = Place(target); const auto& g = hexmove::have->grid; goways::Wish w; w.at = hexmove::NodeAt({ p[0], p[1], p[2] }, 120, 2); w.target = hexmove::NodeAt({ o[0], o[1], o[2] }, 120, 2); w.steps = hexes; w.away = away; w.unclear = shoots && !away ? 12.f : 0.f; if (w.at < 0 || w.target < 0) { noGround = true; return false; }
    const P3 chest = AimPoint(target), eye = AimPoint(a); const Weapon arm = InHand(a); int farShot = 8; if (w.unclear > 0) { turns::Shot s; s.perception = max(1, Whole(a, kPerception)); s.skill = turns::Skill(Whole(a, arm.automatic ? kAgility : kPerception), 0); const turns::Fighter* t = order.Find(FormId(target)); s.armor = turns::ArmorClass(Whole(target, kAgility), Fn<float>(0xd97050, target), t ? t->ap : 0); for (int d = 9; d < 60; ++d) { s.distance = d; if (turns::HitChance(s) >= 25) farShot = d; } }
    const auto clear = [&](int n)   // would a shot from there be worth it: near enough, and what stops the weapon's own round is not in between
    {
        const hexes::V3& at = g.nodes[n].at; if (turns::Hexes(Dist(&at.x, o)) > farShot || !arm.projectile) return false; const float from[3] = { at.x, at.y, at.z + (eye.z - p[2]) + 15 }, to[3] = { chest.x, chest.y, chest.z }; float hit[3] = {}; void* what = nullptr; float share = 0; return Fn<bool>(0x10b0dc0, a, arm.projectile, arm.speed, from, to, static_cast<float*>(hit), &what, &share) || what == target || what == a || share > 0.98f;
    };
    const hexmove::Body body = hexmove::BodyOf(static_cast<char*>(a)); goways::Goal goal; for (int k = 0; k < (body.big ? 2 : 1) && goal.node < 0; ++k) { if (!hexmove::ShutFor(f.id, body, {}, !k)) return false; goal = goways::Choose(g, fieldThere, fieldBack, w, hexmove::shutOf.data(), hexmove::cutsOf, hexmove::doorsOf, [&](int n) { return GoodEnd(n, f.id); }, clear); }
    static const char* const how[] = { "", "", ", as far as the others let it through", ", as near as one can get" }; noGround = goal.how == goways::kNoWay; if (goal.node < 0) { Log("combat: %08x %s: no hexagon within %d is better than its own%s; %.2f ms", f.id, Name(a), hexes, goal.how == goways::kThroughPeople ? ": others stand in the way" : noGround ? ": nothing leads there" : "", ::NowMs() - t0); return false; }
    float to[3]; memcpy(to, &g.nodes[goal.node].at, 12); const double ms = ::NowMs() - t0; const std::vector<int> way = fieldThere.Way(goal.node); const int all = goal.hexes + (int)fabsf(goal.left); farWay = !away && turns::TooFar(all, turns::HexesATurn(f.most, Fn<unsigned char>(0xdf76c0, a) & 3), !f.side) && !(w.unclear > 0 && clear(goal.node));
    const bool stays = farWay && !f.side; jump.on = !stays && Unseen(a, way) && Bring(a, to, 3); if (farWay && !jump.on) { Log("combat: %08x %s: %d hexes to %08x are too many for this fight: it %s", f.id, Name(a), all, FormId(target), stays ? "stays with the player" : "waits"); return false; } if (jump.on) memcpy(jump.to, to, 12); else if (!hexmove::ActorGoTo(a, to, !body.beast || body.flies || goal.hexes > (body.big ? 3 : 2))) return false;   // (an animal's run is carried by its animation: a deathclaw sent three hexagons on at a run came to a stand eight behind them)
    Reserve(f.id, to); memcpy(walkFrom, p, 12); memcpy(walkLast, p, 12); walked = 0; walkHexes = goal.hexes; Log("combat: %08x %s %s %d of %d hexes %s%s, %.0f left then; race size %d, body %.0f%s%s; %.2f ms", f.id, Name(a), jump.on ? "is put, unseen," : "runs", goal.hexes, hexes, away ? "away" : "nearer", how[goal.how], fabsf(goal.left), body.size, body.wide, body.beast ? ", an animal" : "", body.noDoors ? ", opens no doors" : "", ms); return true;
}
static int StepsTo(void* a, unsigned id, void* target)   // hexagons between two, over what is free: -1 no way
{
    if (!hexmove::have || !hexmove::ShutFor(id, hexmove::BodyOf(static_cast<char*>(a)), {})) return -1; const float *p = Place(a), *o = Place(target); std::vector<int> way; return hexmove::WayFor(hexmove::NodeAt({ p[0], p[1], p[2] }, 120, 2), hexmove::NodeAt({ o[0], o[1], o[2] }, 120, 2), way) ? (int)way.size() - 1 : -1;
}
static bool LetWalk(turns::Fighter& f, void* a, int hexes)
{
    Unit* u = Find(a); if (!u || hexes <= 0) return false; const double now = NowMs(); loose.actor = a; Gated(true); loose.far_ = hexes * turns::kHex - 40; memcpy(loose.last, Place(a), 12); loose.until = now + 1000 + hexes * 350; loose.still = now + 1000; memcpy(walkFrom, Place(a), 12); memcpy(walkLast, Place(a), 12); walked = 0; jump.on = false; walkHexes = hexes; u->held = false;
    Log("combat: %08x %s: no way over the hexes; its own brain takes it, up to %d hexes", f.id, Name(a), hexes); return true;
}
static bool Walking(void* a)
{
    if (jump.on) return Dist(Place(a), jump.to) > 60 && NowMs() - since < 500; if (loose.actor != a) return hexmove::Moving(a); const double now = NowMs(); if (Dist(Place(a), loose.last) > 12) { memcpy(loose.last, Place(a), 12); loose.still = now + 500; } if (walked < loose.far_ && now < loose.until && now < loose.still) return true;
    loose.actor = nullptr; if (Unit* u = Find(a)) u->held = true; Gated(true); return false;
}
static int turnChance = -1;   // what it was when it last mattered in this turn
static void Think(turns::Fighter& f, void* a)
{
    void* const target = Nearest(a, f.side); if (!target || (!f.side && Dist(Place(a), Place(target)) > 25 * turns::kHex)) { Go(kNext); return; } const Weapon w = InHand(a); turns::View v; v.ap = f.ap; v.odd = f.odd; v.distance = turns::Hexes(Dist(Place(a), Place(target))); v.melee = w.melee; v.automatic = w.automatic; v.reach = 1 + (Dist(Place(a), Place(target)) < 160 ? 1 : 0); v.loaded = w.melee || !w.magazine ? 1 : (int)Magazine(a); v.legs = Fn<unsigned char>(0xdf76c0, a) & 3; v.tried = tried++ + 3 * walkTries;
    if (v.melee && v.distance <= v.reach) if (const int way = StepsTo(a, f.id, target); way > v.reach + 1 || way < 0) { v.distance = max(way, v.reach + 1); if (way < 0) walkTries = 2; }   // over or under him, or behind a wall: no blow reaches there
    const float most = BaseValue(a, kHealth), now = Value(a, kHealth); v.wantsOut = most > 0 && now < most * 0.25f && Value(a, kConfidence) < 3; v.canMove = walkTries < 2 && !NeverWalks(a); if (!w.melee && v.loaded > 0 && (v.ap >= 5 || turnChance < 0)) turnChance = Chance(a, target, w, turns::kSingle); v.chance = w.melee || v.loaded <= 0 ? 0 : max(0, turnChance);
    const turns::Plan p = turns::Decide(v); switch (p.what) {
    case turns::kAttackNow: if (Attack(f, a, target, p.mode)) Go(kActing); else Go(kNext); break;
    case turns::kWalkTo: case turns::kWalkAway: if (p.what == turns::kWalkAway && tried == 1) ShowOver(a, "I'm getting out of here!", kYellow, 3); if (Walk(f, a, target, max(p.hexes, p.most), p.what == turns::kWalkAway, !w.melee)) Go(kWalking); else if (noGround && !walkTries && LetWalk(f, a, p.hexes)) { walkTries = 1; Go(kWalking); } else { const bool back = farWay && !f.side && Away(a) > 5 * turns::kHex; walkTries = 2; if (back && Walk(f, a, Player(), max(p.hexes, p.most), false, false)) { toPlayer = true; Go(kWalking); } } break;   // no better place: he shoots from here if he can, or his turn is over at once; a friend whose enemy is too far off goes back to the player first
    case turns::kLoad: { Unit* u = Find(a); turns::Pay(f, turns::kReloadCost); Log("combat: %08x %s reloads; %d action points left", f.id, Name(a), f.ap); u->phase = 0; u->result = 0; u->order.store(kReloading, std::memory_order_release); Go(kActing); break; }
    default: Log("combat: %08x %s ends the turn with %d action points", f.id, Name(a), f.ap); Go(kNext); }
}

// ---- one shot of somebody at a point of the world, outside the turns or in them (for others to call; main thread) ----
// shooter: the player or any actor of the loaded area; target: whom the point belongs to (the game drops hits on whoever the shooter does not fight); at: the point.
// The weapon in hand fires once, whatever the dice say; the gun goes up before and down after. false: somebody is under way already, or no gun. FireBusy: not over yet; FireHits: hits it had.
static bool FireAt(void* shooter, void* target, const float at[3]);
static bool FireBusy();
static int FireHits() { return blows.load(); }

// ---- the player ----
static struct { int phase = 0; double since = 0, letGo = 0, pulled = 0; int asked = 0; int action = 0; unsigned seen = 0; bool reload = false, raised = false; } hand;
static void FaceAt(void* a, const P3& to) { const P3 from = AimPoint(a); if (fabsf(to.x - from.x) + fabsf(to.y - from.y) < 30) return; const float v[3] = { to.x - from.x, to.y - from.y, to.z - from.z - 15 }; float z = 0, x = 0; Fn<void>(0x10b8990, (const float*)v, &z, &x); Fn<void>(0xd720c0, a, z); At<float>(a, 0xc0) = x; }
static void Face(void* a, void* target) { FaceAt(a, AimPoint(target)); }
static void* fireTarget = nullptr; static double spentAt = -1e9;   // when his last attack was over
static bool PlayerCarry()   // true: over
{
    void* const p = Player(), *const c = Global(kControls), *const target = hand.reload ? nullptr : fireTarget ? fireTarget : ActorOf(asked.target.load()); const double now = NowMs(); if (!c) return true; if (target && leave.rounds.load() > 0) Face(p, target); else if (opener.on && opener.spot && !hand.reload && leave.rounds.load() > 0) FaceAt(p, { opener.at[0], opener.at[1], opener.at[2] });   // (once the last round has left he is free to turn and go)
    if (hand.phase == 0) { hand.phase = 1; hand.since = now; hand.seen = 0; }
    if (hand.phase == 1) {
        if (Drawn(p) != 3) { if (Drawn(p) == 0) (*reinterpret_cast<void (__fastcall***)(void*, bool)>(p))[0x648 / 8](p, true); if (now - hand.since < 3000) return false; Log("combat: the player's weapon did not come out"); return true; }
        if (!hand.reload && hand.action != kMelee && !hand.raised) { if (!Raise(playerGun, p, target, hand.since)) return false; hand.raised = true; if (!pictureOf.load() || pictureOf.load() == p) moment = 1; Log("combat: the player's gun is up %.0f ms after the order, barrel %.0f degrees off the target, gun state %d", now - hand.since, Off(p, target), GunState(p)); }
        const bool ok = Fn<bool>(0xf42fe0, c, hand.action, 2); if (!ok) { static double no = 0; static double of = 0; if (of != hand.since) { of = hand.since; no = now; } if (now - no < (hand.reload ? turns::kRefused : turns::kRefusedBusy)) return false; Log("combat: the player's action %d was refused by the game", hand.action); if (hand.reload) Fill(p); return true; }
        Log("combat: the player's action %d taken after %.0f ms, attack state %d", hand.action, now - hand.since, Attacking(p)); hand.phase = 2; hand.since = now; return false;
    }
    const int s = Attacking(p); hand.seen |= 1u << (s & 31); const double t = now - hand.since; if (hand.reload) return (t > 1200 && !s) || t > 6000;
    if (Automatic(hand.action)) {   // the trigger is let go: his number is fired, or whom he fires at has fallen
        if (leave.rounds.load() > 0) Spare(); if (leave.rounds.load() <= 0 && (s || !shots.load())) { if (!hand.letGo) hand.letGo = now; if (now - hand.pulled >= 50) { hand.pulled = now; ++hand.asked; Fn<bool>(0xf42fe0, c, kLetGo, 2); if (hand.asked == 4 || hand.asked == 7) { Log("combat: the player's gun fires on %.0f ms after the trigger was let go, attack state %d: the event itself", now - hand.letGo, s); Event(p, "attackRelease"); } } }
    }
    if (gunEarly.load() && hand.action != kMelee && leave.rounds.load() <= 0 && shots.load()) Lower(playerGun, p);
    if ((t > (hand.action == kMelee ? 900 : 300) && !s && (shots.load() || leave.fell.load() || t > (hand.action == kFireCharge ? 3500 : 1500))) || t > 6000) { if (hand.action == kMelee && blowWas && leave.rounds.load() > 0 && target) { Log("combat: the player's swing touched nobody: the dice decide"); HookBlow(p, target, 0, nullptr); } Log("combat: the player's attack is over after %.0f ms: %d rounds, %d hits for %.1f; attack states seen 0x%x", t, shots.load(), blows.load(), hurt.load(), hand.seen); if (hand.action != kMelee) Firing(p, now); spentAt = now; return true; } return false;
}
static bool FireAt(void* shooter, void* target, const float at[3])
{
    if (!Hook() || fireBy || !shooter || !target || state == kActing || state == kPlayerActs || leave.rounds.load() > 0) return false; const Weapon w = InHand(shooter); if (w.melee || (w.magazine && !Magazine(shooter))) return false; act.target = 0; act.part = -1;
    if (shooter != Player()) { Unit* u = Add(shooter); if (!u || u->order.load() != kNone) return false; if (!Fn<bool>(0xdff960, shooter, target)) if (void* p = At<void*>(shooter, 0x300)) Fn<void>(0xe3b430, p, shooter, target, 0); governed = true; Permit(shooter, target, 1, 1); PointAt(at); u->held = true; u->target = target; u->action = w.automatic ? kFireAuto : kFire; u->phase = 0; u->result = 0; u->order.store(kAttack, std::memory_order_release); }
    else { governed = true; Permit(shooter, target, 1, 1); PointAt(at); hand = {}; hand.action = FireAction(w, true); asked.target = FormId(target); fireTarget = target; } fireBy = shooter; Log("combat: %08x fires once at %.0f %.0f %.0f (%08x)", FormId(shooter), at[0], at[1], at[2], FormId(target)); return true;
}
static void Fills() { const int n = unitCount.load(); for (int i = 0; i < n; ++i) if (units[i].fill.load(std::memory_order_acquire)) { if (void* const a = units[i].actor.load()) Fill(a); units[i].fill.store(false, std::memory_order_release); } }   // who waits for his weapon to be loaded (Carry)
static bool FireBusy()   // to be asked every frame until it says no
{
    if (!fireBy) return false; Fills(); bool over = true; if (fireBy == Player()) over = PlayerCarry(); else if (Unit* u = Find(fireBy)) { over = u->order.load(std::memory_order_acquire) == kNone; if (over && state == kPeace) u->held = false; }
    if (!over) return true; Log("combat: that shot: %d fired, %d hits for %.1f", shots.load(), blows.load(), hurt.load()); Forbid(); fireBy = nullptr; fireTarget = nullptr; if (!enabled) governed = holdAll.load(); return false;
}
static bool PointerAt(float& x, float& y)   // where the arrow is, 0..1: hexmove's own, or the system's while there is none
{
    if (hexmove::ax >= 0) { x = hexmove::ax; y = hexmove::ay; return true; } POINT m; RECT r; if (GetForegroundWindow() != g_gameWindow || !GetCursorPos(&m) || !ScreenToClient(g_gameWindow, &m) || !GetClientRect(g_gameWindow, &r) || r.right <= 0 || r.bottom <= 0) return false; x = (float)m.x / r.right; y = (float)m.y / r.bottom; return x >= 0 && x <= 1 && y >= 0 && y <= 1;
}
static void* PickTarget()   // the living enemy of this fight under the arrow; outside a fight any enemy, and with the sprint key held anybody alive: near the line from the feet to the head
{
    view::Pose p; float x, y; void* best = nullptr; float d = 1; if (!classic::ReadPose(p) || !PointerAt(x, y)) return nullptr;
    static std::vector<void*> who; who.clear(); if (state == kPeace) { const bool forced = (armed.on && !armed.calm) || Forced(); const int n = ListedCount(); for (int i = 1; i < n; ++i) if (void* a = Listed(i)) if (a != Player() && Away(a) < 5000 && (forced || Hostile(a, Player()))) who.push_back(a); } else { for (const turns::Fighter& f : order.all) if (f.side && !f.out) if (void* a = ActorOf(f.id)) who.push_back(a); const int n = unitCount.load(); for (int i = 0; i < n; ++i) if (void* a = units[i].actor.load()) if (!order.Find(FormId(a)) && Hostile(a, Player())) who.push_back(a); }   // (those who stand aside on another floor too: attacked, they are in it)
    for (void* a : who) { if (Down(a)) continue; const P3 c = AimPoint(a); const float* o = Place(a); const float top = o[2] + max(24.f, (c.z - o[2]) * 1.45f); float ax, ay, bx, by, sx, sy; if (!view::Seen(p, { o[0], o[1], o[2] + 6 }, ax, ay) || !view::Seen(p, { c.x, c.y, top }, bx, by)) continue; const float girth = max(26.f, sqrtf((c.x - o[0]) * (c.x - o[0]) + (c.y - o[1]) * (c.y - o[1])) + 16);   // (a long beast lies beside the point it stands on)
        float wide = 0; for (int k = 0; k < 4; ++k) if (view::Seen(p, { o[0] + (k == 0 ? girth : k == 1 ? -girth : 0), o[1] + (k == 2 ? girth : k == 3 ? -girth : 0), o[2] + 6 }, sx, sy)) wide = max(wide, sqrtf((sx - ax) * p.aspect * (sx - ax) * p.aspect + (sy - ay) * (sy - ay))); if (wide <= 0) continue;
        const float vx = (bx - ax) * p.aspect, vy = by - ay, px = (x - ax) * p.aspect, py = y - ay, l = vx * vx + vy * vy, t = l > 0 ? max(0.f, min(1.f, (px * vx + py * vy) / l)) : 0, e = sqrtf((px - t * vx) * (px - t * vx) + (py - t * vy) * (py - t * vy)) / wide; if (e < d) { d = e; best = a; } }
    return best;
}
static const char* NoShot(turns::Fighter& f, void* t, const Weapon& w, turns::Mode m, int& chance)   // why there is no shot at t now; null: there is one, with this chance
{
    chance = 0; if (!w.melee && w.magazine && !Magazine(Player())) return "You are out of ammunition."; if (w.melee && Dist(Place(Player()), Place(t)) > 160) return "The target is out of range."; Sight s; chance = Chance(Player(), t, w, m, &s, true); if (chance <= 0) return s.blocked >= 5 ? "You have no line of fire." : "The target is out of range."; return f.ap < turns::AttackCost(m, w.melee) ? "Not enough action points." : nullptr;
}
static void Refuse(const char* why);
static bool InPicture(void* a)   // no whole wall between him and the camera
{
    view::Pose q; if (!classic::ReadPose(q)) return true; hexmove::use::Thing t{}; memcpy(&t.at, Place(a), 12); t.lo = { -20, -20, 0 }; t.hi = { 20, 20, max(40.f, (AimPoint(a).z - Place(a)[2]) * 1.3f) }; t.handle = HandleOf(a); return hexmove::look::Visible(t, q, Place(Player()));
}
static_assert(turns::kHexesAPoint == hexmove::use::kHexesAPoint, "what a step costs");
static int UsePoints() { if (state == kPeace) return -1; turns::Fighter* const f = order.Current(); return state == kPlayers && f && f->id == 0x14 ? f->ap : 0; }   // for hexmove's use of things: -1 no fight, 0 not the player's turn
static bool UseSpend(int n) { turns::Fighter* const f = order.Current(); if (state != kPlayers || !f || f->id != 0x14) return false; if (!turns::Pay(*f, n)) { Refuse("Not enough action points."); return false; } Log("combat: %d action points for using something; %d left", n, f->ap); return true; }
static int Steps() { turns::Fighter* const f = order.Current(); return state == kPlayers && f && f->id == 0x14 && StandOf(0x14).phase < Stand::kSent ? f->Halves() / max(1, turns::MoveCost(1, Fn<unsigned char>(0xdf76c0, Player()) & 3)) : -1; }   // for hexmove: hexagons the player can still go, -1: no matter
static void EndRun(void* a) { if (Unit* u = Find(a)) u->endRun = true; }
static bool MakesRoom(unsigned form, const float* to)   // one of the player's side, or somebody who is in no fight with him: he steps out of the player's only way
{
    const turns::Fighter* f = order.Find(form); if (to) { if (f) Reserve(form, to); return true; } if (form == 0x14 || (f && (f->out || f->side))) return false; void* a = ActorOf(form); for (int i = 1, n = ListedCount(); i < n && !a; ++i) if (void* b = Listed(i)) if (FormId(b) == form) a = b; return a && !Down(a) && !Fixed(a) && (f || !Hostile(a, Player()));
}
static bool Barred(int node) { return state != kPeace && (NoStand(node) || Taken(node, 0x14)); }   // no walk of his ends there
static bool byItself = false; static unsigned openFor = 0; static bool overPart = false;   // whose parts are being chosen from; the arrow is on one of them
static bool aimsNow = false;   // the shot at whom the crosshair is on would be an aimed one, and there is one
static void Crosshair()   // every frame: over an enemy, in the player's own turn, and outside a fight with the weapon in hand, the arrow is a red crosshair with the chance of the shot beside it
{
    static unsigned over = 0; static double at = 0; float x = 0, y = 0; turns::Fighter* f = state == kPlayers && !classic::MenuOpen() && enabled ? order.Current() : nullptr; static turns::Fighter first; if (state == kPeace && enabled && armed.on && !armed.calm && !classic::MenuOpen() && !classic::Talks()) { first.id = 0x14; first.ap = first.most = 99; f = &first; }
    const bool there = f && f->id == 0x14 && !aimed::IsOpen() && PointerAt(x, y) && !bar::Point(x, y, false); void* t = there ? PickTarget() : nullptr; static bool walks = false;   // walks: an enemy there is no shot at, and the click means the ground: he is hidden in the picture, or the weapon does not reach him and one has to go there first
    const bool open = f && f->id == 0x14 && aimed::IsOpen() && PointerAt(x, y) && !bar::Point(x, y, false); overPart = open && aimed::Hover(x, y); bool onHim = overPart; { static double left = 0; void* const who = open && !overPart ? PickTarget() : nullptr; onHim = onHim || (who && FormId(who) == openFor); const double now = NowMs(); if (!open || onHim) left = now; else if (now - left > (who ? 200 : 700)) aimed::Close(); }   /* the parts came by pointing at him (below): they go when the arrow has left him and their names */ if (open && onHim) { cross.says = -2; cross.x = x; cross.y = y; cross.at = NowMs(); }   // choosing a part: the crosshair alone, the parts have their own chances
    if (t) { const double now = NowMs(); if (FormId(t) != over || now - at > 120) { over = FormId(t); at = now; const Weapon w = InHand(Player()); int c; const char* const no = NoShot(*f, t, w, state == kPeace ? FirstMode(w) : turns::Has(mode, w.automatic, w.melee) ? mode : turns::kSingle, c); const int says = no ? -1 : c; static int told = -2; static unsigned of = 0; if (told != says || of != over) { told = says; of = over; Log("combat: the crosshair is over %08x %s: %s%d", over, Name(t), no ? no : "", c); } cross.says = says; aimsNow = state == kPlayers && !no && mode == turns::kAimed && turns::Has(mode, w.automatic, w.melee); walks = state == kPeace && no && (w.melee ? Dist(Place(Player()), Place(t)) > 160 : !InPicture(t)); } if (walks) t = nullptr; else { cross.x = x; cross.y = y; cross.at = now; } } else over = 0; opener.over = state == kPeace && t ? over : 0; opener.ready = hexmove::always = state == kPeace && there;
    { static unsigned on_ = 0, none = 0; static double since_ = 0; const unsigned id = t && aimsNow ? over : 0; if (id != on_) { on_ = id; since_ = NowMs(); if (id != none) none = 0; } if (id && id != none && !byItself && NowMs() - since_ > 60) { if (aimed::Open(t)) openFor = id; else none = id; on_ = 0; } }   // an aimed shot takes one click, not two: the parts are there as soon as he is pointed at
    const bool bare = there && !t && (state == kPeace || !hexmove::moveMode); if (bare) { cross.says = -2; cross.x = x; cross.y = y; cross.at = NowMs(); }   // nobody under it: red all the same, the click is an attack (in a fight only with the hexagon switched off by the right button)
    const bool calm = !t && !(open && onHim) && !bare && hexmove::asCross; hexmove::asCross = false; hexmove::peace = (!enabled || state == kPeace) && !classic::MenuOpen(); if (calm) { cross.says = -2; cross.x = hexmove::ax.load(); cross.y = hexmove::ay.load(); cross.at = NowMs(); } cross.yellow = calm;
    cross.on = t || (open && onHim) || bare || calm; cross.near_ = state != kPeace;
#ifdef HEXMOVE_AIMING
    hexmove::aimX = x; hexmove::aimY = y; hexmove::aiming = t || (open && onHim) || bare; hexmove::use::fightPoints = UsePoints; hexmove::use::fightSpend = UseSpend; hexmove::fightSteps = Steps; hexmove::fightBars = Barred; hexmove::fightRoom = MakesRoom; hexmove::fightPut = Bring; hexmove::fightHalt = EndRun;
#endif
}
static void Refuse(const char* why)   // the reason goes to the message screen once, not at every click
{
    static std::string last; static int round = -1, fight_ = -1; if (last == why && round == order.round && fight_ == fights) return; last = why; round = order.round; fight_ = fights; ShowLine(why);
}
static int lastRefused = -1;
static double firstClick = 0;
static void PlayersTurn(turns::Fighter& f)
{
    void* const p = Player(); const int moved = (int)(Dist(playerAt, Place(p)) / turns::kHex + 0.05f); if (moved > 0) { const int cost = turns::MoveCost(moved, Fn<unsigned char>(0xdf76c0, p) & 3); f.Walked(cost); memcpy(playerAt, Place(p), 12); Log("combat: the player moved %d hexes; %.1f action points left", moved, f.Halves() / 2.0); }
    if (byItself && !asked.attack && !asked.endTurn && !asked.reload) {   // tests: the player's turn is played by the others' rules
        void* const t = Nearest(p, 0); const Weapon w = InHand(p); const bool melee = w.melee, near_ = t && Dist(Place(p), Place(t)) <= 160; if (t && !melee && w.magazine && !Magazine(p) && f.ap >= turns::kReloadCost) asked.reload = true;
        else if (t && f.ap >= turns::AttackCost(turns::Has(mode, w.automatic, melee) ? mode : turns::kSingle, melee) && (!melee || near_) && lastRefused != order.round) { asked.target = FormId(t); asked.attack = true; } else asked.endTurn = true;
    }
    if (asked.nextMode.exchange(false)) { aimed::Close();  const Weapon w = InHand(p); NextMode(w); }
    if (asked.aim.exchange(false)) { aimed::Close(); static turns::Mode before = turns::kSingle; if (mode == turns::kAimed) mode = before; else { before = mode; mode = turns::kAimed; } Log("combat: mode %s", turns::ModeName(mode)); }
    if (asked.endFight.exchange(false)) { if (!AnybodyNear()) { EndFight("the player ends it"); return; } Tell("You cannot end the fight while an enemy is near."); }
    if (asked.reload.exchange(false)) { const Weapon w = InHand(p); if (w.magazine && Magazine(p) < w.magazine) { if (turns::Pay(f, turns::kReloadCost)) { hand = {}; hand.reload = true; hand.action = kReload; Log("combat: the player reloads; %d action points left", f.ap); Go(kPlayerActs); return; } Tell("You need %s%s%d action points to reload.", "", "", turns::kReloadCost); } }
    { static double was = 0; if (firstClick != was && NowMs() - firstClick > 80) { was = firstClick; if (aimed::IsOpen()) asked.attack = true; } }   // the click that came before the parts were there still fires, now that they are
    if (asked.attack.exchange(false)) {
        if (!asked.target.load() && aimed::IsOpen()) { float x, y; if (overPart || !PointerAt(x, y)) asked.target = openFor; else if (void* at = PickTarget()) { if (FormId(at) == openFor) asked.target = openFor; else { aimed::Close(); return; } } else { aimed::Close(); return; } }   // a click beside it all: no shot after all
        void* t = asked.target.load() ? ActorOf(asked.target.load()) : PickTarget(); const Weapon w = InHand(p); const turns::Mode m = turns::Has(mode, w.automatic, w.melee) ? mode : turns::kSingle; int c = 0; const char* const no = !t || Down(t) ? "There is nobody to attack." : NoShot(f, t, w, m, c); if (no) { Refuse(no); lastRefused = order.round; }
        else if (m == turns::kAimed && !byItself && !aimed::IsOpen() && aimed::Open(t)) { openFor = FormId(t); asked.target = 0; firstClick = NowMs(); return; }   // clicked quicker than the parts came
        else if (Attack(f, p, t, m, m == turns::kAimed ? aimed::Part() : -1)) { did = true; aimed::Close(); if (hexmove::Moving(p)) hexmove::Stop(p); hand = {}; hand.action = FireAction(w, true); Go(kPlayerActs); return; } else lastRefused = order.round; asked.target = 0;
    }
    if (asked.endTurn.exchange(false) || (f.ap <= 0 && !hexmove::Moving(p))) { aimed::Close(); Log("combat: the player ends the turn with %d action points", f.ap); Go(kNext); }
}

// ---- one frame ----
static bool Spends() { void* const p = Player(); return NowMs() - spentAt < 1500 || state == kPlayerActs || opener.on || (p && (fireBy == p || Attacking(p) >= 8)); }   // the rounds that leave his gun are not told one by one as lost
static void PlayerGun() { void* const p = Player(); if (state != kPlayerActs && fireBy != p && !Down(p) && !Attacking(p)) Lower(playerGun, p); }   // in a fight and out of it
static struct { char name[24] = {}; int step = 0; double at = 0; } pictures; static struct { char name[24] = {}; int step = 0; double at = 0; } series;
static void Series()   // tests: eight pictures of the second after the next hit
{
    static const double when[] = { 0, 100, 200, 300, 450, 650, 850, 1100 }; if (!series.name[0] || g_shotName[0]) return; if (!series.at) { if (struck.who.load() && struck.at.load() > 0) series.at = struck.at.load(); else return; } const double t = NowMs() - series.at; if (t < when[series.step]) return;
    sprintf_s(g_shotName, "%s_%d_%04.0fms", series.name, series.step, t); if (++series.step == (int)std::size(when)) series.name[0] = 0;
}
static void Pictures()
{
    if (!pictures.name[0] || g_shotName[0]) return; const int m = moment.load(); if (pictures.step == 0 && m == 1) { sprintf_s(g_shotName, "%s_a_up", pictures.name); pictures.step = 1; } else if (pictures.step == 1 && m == 2) { sprintf_s(g_shotName, "%s_b_shot", pictures.name); pictures.step = 2; pictures.at = NowMs(); } else if (pictures.step == 2 && NowMs() - pictures.at > 500) { sprintf_s(g_shotName, "%s_c_after", pictures.name); pictures.name[0] = 0; }
}
static bool Pointed(float* at)   // the place under the arrow: what is met there first of all that is drawn
{
    float x, y; view::Pose q; if (!PointerAt(x, y) || !classic::ReadPose(q)) return false; const view::Ray r = view::Through(q, x, y); view::V3 on; if (!view::OnLevel(r, Place(Player())[2], on)) on = { r.from.x + r.dir.x * 3000, r.from.y + r.dir.y * 3000, r.from.z + r.dir.z * 3000 }; float hit[3] = { 1e30f, 0, 0 }; int rays = 0; unsigned layer = 0; hexmove::Under(x, y, hit, &rays, &layer); if (hit[0] < 1e29f) memcpy(at, hit, 12); else { at[0] = on.x; at[1] = on.y; at[2] = on.z; } return true;
}
static bool AttackPlace(void* p, void* t, const Weapon& w, turns::Mode m)   // outside a fight: at a place, or at somebody there is no clear shot at; the dice have no say, what is met is hit
{
    float at[3]; if (t) { const P3 a = AimPoint(t); at[0] = a.x; at[1] = a.y; at[2] = a.z; } else if (!Pointed(at)) return false; const int rounds = turns::Rounds(m, w.melee || !w.magazine ? 32 : (int)Magazine(p)); if (rounds <= 0) return false; act.target = 0; act.part = -1; act.cost = 0; asked.target = 0;
    Permit(p, nullptr, rounds, ~0u); PointAt(at); if (hexmove::Moving(p)) hexmove::Stop(p); hand = {}; hand.action = FireAction(w, true); memcpy(opener.at, at, 12); opener.spot = opener.on = true; hexmove::rooted = true; Log("combat: the player attacks a place: %.0f %.0f %.0f, %d round(s)", at[0], at[1], at[2], rounds); return true;
}
static bool Opening()   // outside a fight: the attack that was asked for by a click with the red crosshair; the weapon stays in his hand after it. true: he is at it, and no fight begins before it is over
{
    void* const p = Player(); Hand();
    if (state != kPeace) return false; if (opener.on) { KeepPoint(); if (!PlayerCarry()) return true; Outcome(opener.f, p); Forbid(); asked.target = 0; opener.on = opener.spot = false; return false; }
    const Weapon w = InHand(p); const turns::Mode m = FirstMode(w); static double shown = 0; if (NowMs() - shown > 250) { shown = NowMs(); static const char* const names[] = { "SINGLE", "AIMED", "BURST", "AUTO" }; ShowWeapon(w.melee ? "MELEE" : names[m], turns::AttackCost(m, w.melee)); }
    if (!opener.click.exchange(false) || !armed.on || Down(p) || classic::Talks()) return false; void* t = opener.target.load() ? ActorOf(opener.target.load()) : nullptr; if (t && Down(t)) t = nullptr; opener.f = Fresh(p); opener.f.ap = opener.f.most = 99; int c = 0; if (!w.melee && w.magazine && !Magazine(p)) { ShowLine("You are out of ammunition."); return false; }
    if (!t || NoShot(opener.f, t, w, m, c)) return AttackPlace(p, t, w, m);   // nobody there, or no clear shot at them: at that place all the same
    Log("combat: the player attacks first: %08x %s", FormId(t), Name(t)); if (!Attack(opener.f, p, t, m)) return false; woken.id = FormId(t); woken.at = NowMs(); if (hexmove::Moving(p)) hexmove::Stop(p); hand = {}; hand.action = FireAction(w, true); opener.on = true; hexmove::rooted = true; return true;
}
static void Step()
{
    Fills(); if (Opening()) return; const double now = NowMs(); static double looked = 0; if (now - looked > 200) { looked = now; Drop(); if (state != kPeace) { Gather(); if (Down(Player())) { EndFight("the player is down"); return; } } else if (!Down(Player())) { const unsigned shot = shotAtUs.exchange(0); const int n = ListedCount(); static double aware = 0; if (pausedAt >= 0 && now - max(aware, pausedAt) > 5000) pausedAt = -1; for (int i = 1; i < n; ++i) if (void* a = Listed(i)) if (Aware(a) && (aware = now, Meets(a, shot == FormId(a)))) {
        ++fights; order = turns::Order(); emptyRounds = 0; costMs = worstMs = 0; costFrames = 0; Log("combat: fight %d begins: %08x %s is aware of the player, %d hexes away, %.0f higher%s", fights, FormId(a), Name(a), turns::Hexes(Away(a)), Place(a)[2] - Place(Player())[2], shot == FormId(a) ? ", and has fired" : ""); runs = hexmove::Moving(Player()); Enter(Player()); Enter(a); Gather(); lull = turns::Lull(); did = false; pausedAt = -1; refusalsTold = 0; { const turns::Fighter* const he = order.Find(FormId(a)); const bool acts = he && Can(*he, true); if (!acts) Log("combat: %08x can do nothing in this turn: the player is first", FormId(a)); if (acts) order.Begin(FormId(a), 0x14); else order.Begin(0x14); } StillBegin(); asked.attack = asked.endTurn = asked.endFight = asked.nextMode = asked.aim = asked.reload = false; asked.target = 0; opener.click = false; Tell("The fight begins: %s has seen you.", Name(a)); Rest(500, kNext); break; } } }
    if (!killed.empty() && state != kActing && state != kPlayerActs) { for (const std::string& k : killed) Tell("%s was killed.", k.c_str()); killed.clear(); }
    if (state == kPeace) return; if (state != kPlayers && hexmove::Moving(Player()) && StandOf(0x14).phase < Stand::kSent) hexmove::Stop(Player());   // nobody walks in the others' turns
    settleMs = ::NowMs(); SettleFrame(); settleMs = ::NowMs() - settleMs; StillFrame(); turns::Fighter* f = order.Current(); void* a = f ? ActorOf(f->id) : nullptr;
    switch (state) {
    case kNext: {
        Forbid(); if (f && turnSince > 0) { const double took = (now - turnSince) / 1000; if (!did && a == Player() && Can(*f)) did = true; lull.Turn(did); Log("combat: the turn of %08x %s took %.1f s%s", f->id, a ? Name(a) : "?", took, did ? "" : "; nothing came of it"); did = false; turnSince = 0; } const int was = order.round; if (order.Over()) { EndFight("nobody is left to fight"); return; } if (!Rested()) return;   // the turn passes on when everybody stands on a hexagon and has been still
        if (!AnybodyNear() && ++emptyRounds > 2 * (int)order.all.size()) { EndFight("no enemy is near"); return; } if (AnybodyNear()) emptyRounds = 0;
        { int there = 0; for (const turns::Fighter& o : order.all) there += !o.out; if (lull.Over(there)) { Pause("a whole round nobody could do anything"); return; } }
        f = order.Next(); if (!f) { EndFight("nobody is left"); return; } a = ActorOf(f->id); if (!a || Down(a)) { f->out = true; return; } if (a != Player() && !InCombat(a)) { f->out = true; Log("combat: %08x %s has lost interest: it stands by", f->id, Name(a)); return; } if (order.round != was) Log("combat: round %d", order.round); if (a == Player() && (lull.idle || order.at == 0) && !AnyCan()) { Pause("nobody can do anything to anybody"); return; } tried = walkTries = duds = 0; did = toPlayer = false; turnChance = -1; turnSince = now; Log("combat: turn of %08x %s: %d action points, health %.0f", f->id, Name(a), f->ap, Value(a, kHealth)); OnHexagons();
        if (a == Player()) { memcpy(playerAt, Place(a), 12); asked.attack = asked.endTurn = false; Tell("It is your turn."); Go(kPlayers); } else Go(kThink); break; }
    case kThink: if (a && a != Player() && (Struck() || Settling(f->id, 2000))) break; if (!a || f->out || now - turnSince > 20000) Go(kNext); else Think(*f, a); break;
    case kActing: { KeepPoint(); Unit* u = a ? Find(a) : nullptr; if (!u || f->out) { Forbid(); Go(kNext); break; } if (u->order.load(std::memory_order_acquire) == kNone) { const int before = duds; Outcome(*f, a); const bool failed = u->result.load() < 0, dud = duds > before; if (failed) Log("combat: %08x: the act failed (%d)", f->id, u->result.load()); else if (!dud) did = true; Forbid(); const bool again = !failed && (!dud || (duds == 1 && !InHand(a).melee && !Magazine(a) && Fill(a))); Rest(failed || dud ? 50 : 200, again ? kThink : kNext); }   // what came to nothing is not tried over and over: once more with a weapon that was empty, else the turn passes on
        else if (now - since > 7500) { Log("combat: %08x: the act took too long", f->id); u->order = kNone; Outcome(*f, a); Forbid(); Go(kNext); } break; }
    case kWalking: { turnChance = -1; if (!a || f->out) { jump.on = false; Go(kNext); break; } const bool own = loose.actor == a; if (own) if (const float d = Dist(walkLast, Place(a)); d > 14) { walked += d; memcpy(walkLast, Place(a), 12); }   // (to and fro on the spot is no way)
        if (Walking(a)) { if (now - since > 9000) { if (own) loose.until = 0; else hexmove::Stop(a); } break; } const bool got = own || jump.on || hexmove::went.arrived; const int went = jump.on ? walkHexes : min(walkHexes, turns::Hexes(own ? walked : hexmove::Went(f->id))), cost = turns::MoveCost(went, Fn<unsigned char>(0xdf76c0, a) & 3); jump.on = false; f->Walked(cost); if (!went || !got) ++walkTries; if (went && !toPlayer && !farWay && (!own || Dist(walkFrom, Place(a)) > 2 * turns::kHex)) did = true;
        Log("combat: %08x went %d hexes (sent %d)%s; %.1f action points left; %.2f s", f->id, went, walkHexes, got ? "" : ", and was held up", f->Halves() / 2.0, (now - since) / 1000); Rest(30, kThink); break; }
    case kPlayers: if (a && StandOf(0x14).phase < Stand::kSent) PlayersTurn(*f); break;
    case kPlayerActs: KeepPoint(); if (PlayerCarry()) { if (!hand.reload) { Outcome(*f, a); if (void* const t = asked.target.load() ? ActorOf(asked.target.load()) : nullptr) if (!Down(t) && !order.Find(FormId(t))) { Enter(t); f = order.Find(0x14); } } Forbid(); asked.target = 0; asked.attack = false; Rest(120, kPlayers); } break;
    case kRest: if (now >= restUntil && (after == kPlayers || !Struck())) Go(after); break;   // others wait until who was hit is on its feet; the player need not
    default: break; }
    HudAp();
}

static void Outlines()   // the living enemies in the fight whom the player can see have an outline: told whenever the list changes. One of them is looked at anew every 80 ms (five rays)
{
    static struct { unsigned id; bool seen; } known[16]; static int count = 0, next = 0; static void* told[16]; static int toldCount = 0; static double at = 0; void* now[16]; int n = 0, k = 0; const bool look = NowMs() - at > 80; if (look) { at = NowMs(); ++next; }
    if (state == kPeace) { count = 0; } else { int foes = 0; for (const turns::Fighter& f : order.all) if (f.side && !f.out) ++foes; for (const turns::Fighter& f : order.all) if (f.side && !f.out) if (void* a = ActorOf(f.id)) { const int mine = k++; if (Down(a) || n >= 16) continue; int i = 0; while (i < count && known[i].id != f.id) ++i; const bool fresh = i == count; if (fresh) { if (count >= 16) continue; known[count++] = { f.id, false }; }
        if (fresh || (look && mine == next % max(1, foes))) { Weapon w = InHand(Player()); static void* through = nullptr; static float fast = 0; if (w.projectile) { through = w.projectile; fast = w.speed; } else { const Weapon his = InHand(a); if (his.projectile) { through = his.projectile; fast = his.speed; } w.projectile = through; w.speed = fast; } raysQuiet = true; known[i].seen = Look(Player(), a, w).blocked < 5; }
        if (known[i].seen) now[n++] = a; } }
    if (n == toldCount && !memcmp(now, told, n * sizeof(void*))) return; memcpy(told, now, n * sizeof(void*)); toldCount = n; aimed::Outline(n ? told : nullptr, n); char l[160] = ""; for (int i = 0; i < n && i < 12; ++i) sprintf_s(l + strlen(l), sizeof l - strlen(l), " %08x", FormId(told[i])); Log("combat: %d enemies have an outline%s", n, l);
}
static void MoveNumber()   // what the way to the hex under the arrow costs, in that hex; in the player's turn only
{
#if __has_include("hexmove.inl")
    static bool was = false; const bool now = state == kPlayers && hexmove::moveMode.load() && hexmove::hover.node >= 0 && hexmove::hover.reach; if (now) hexmove::Cost(turns::MoveCost(max(0, (int)hexmove::hover.way.size() - 1), Fn<unsigned char>(0xdf76c0, Player()) & 3)); else if (was) hexmove::Cost(-1); was = now;
#endif
}

// ---- the buttons of the bar: 1 end the turn, 2 end the fight, 3 the next way to attack. false: not now ----
static bool Press(int button)
{
    if (!enabled) return false; if (button == 3) { if (!armed.on && (state == kPeace || state == kPlayers) && !opener.on) { Arm(true, "the weapon box"); return true; } if (state == kPeace) { const Weapon w = InHand(Player()); NextMode(w); return true; } if (state != kPlayers) return false; asked.nextMode = true; return true; }
    if (state != kPlayers) return false; if (button == 1) asked.endTurn = true; else if (button == 2) asked.endFight = true; else return false; return true;
}

// ---- keys (before the game sees them): outside a fight and in the others' turns they do nothing ----
static bool Is(const char* s, const char* const* list) { for (; *list; ++list) if (!_stricmp(s, *list)) return true; return false; }
static int Key(const char* name, float value)   // 2: the game does not get it; 1: the game gets it as let go; 0: the game's
{
    static const char* const weapon[] = { "PrimaryAttack", "SecondaryAttack", "Melee", "VATS", "Attack", nullptr }; static const char* const moves[] = { "Forward", "Back", "StrafeLeft", "StrafeRight", "Move", "Sprint", nullptr }; static const char* const turn[] = { "Jump", "ReadyWeapon", nullptr };
    const bool press = value > 0; static bool down[3] = {}; auto once = [&](int i) { const bool first = press && !down[i]; down[i] = press; return first; };
    if (Is(name, weapon)) { if (!_stricmp(name, "PrimaryAttack")) { if (once(0) && !(hexmove::ax >= 0 && bar::Point(hexmove::ax, hexmove::ay, true))) { if (state == kPlayers) asked.attack = true; else if (state == kPeace && opener.ready.load()) { opener.target = opener.over.load(); opener.click = true; } } } return 2; }   // (a click on the bar is the bar's)
    if (!_stricmp(name, "Sprint")) forceAt = press ? NowMs() : -1e9;
    if (!_stricmp(name, "TogglePOV")) { if (once(1) && state == kPlayers) asked.aim = true; return 2; }   // (there is no looking through the player's eyes here: its key is the aimed shot)
    if (state == kPeace) return 0; if (Is(name, turn)) { if (once(2)) { if (!_stricmp(name, "Jump")) asked.endTurn = true; else asked.reload = true; } return 2; }
    if (Is(name, moves) && state != kPlayers) return 1; return 0;
}
static void Keys(void* events)
{
    for (char* e = static_cast<char*>(events); e; e = At<char*>(e, 0x18)) { if (At<int>(e, 0x10) == 0) { const char* name = Fn<const char*>(0x1b41fe0, static_cast<void*>(e + 0x28)); if (!name || At<int>(e, 0x24) == 2) continue; if (state != kPeace && At<int>(e, 8) == 0 && At<int>(e, 0x30) == VK_RETURN) { if (At<float>(e, 0x38) > 0) asked.endFight = true; At<int>(e, 0x24) = 2; continue; } const int k = Key(name, At<float>(e, 0x38)); if (k == 2) At<int>(e, 0x24) = 2; else if (k == 1) At<float>(e, 0x38) = 0; } }
}

// ---- tests by console words ----
static void TellOf(void* a) { const float* p = Place(a); const Weapon w = InHand(a); Log("combat:   %08x %-22s at %.0f %.0f %.0f, %4.0f away, life %d, health %.0f, PE %d AG %d, weapon %08x type %d%s %s, magazine %u/%u, %s%s%s", FormId(a), Name(a), p[0], p[1], p[2], Away(a), Life(a), Value(a, kHealth), Whole(a, kPerception), Whole(a, kAgility), w.form, w.type, w.automatic ? " auto" : "", Drawn(a) == 3 ? "drawn" : Drawn(a) ? "moving" : "sheathed", Magazine(a), w.magazine, a != Player() && Hostile(a, Player()) ? "hostile " : "", InCombat(a) ? "in combat " : "", Find(a) ? (Find(a)->entered ? "held" : "known") : ""); }
static unsigned chosen = 0;   // 9: the one named by "who"
static void* Nth(int i)   // the i-th living enemy, nearest first; 0: the player
{
    if (i == 0) return Player(); if (i == 9) { const int k = ListedCount(); for (int j = 1; j < k; ++j) if (void* a = Listed(j)) if (FormId(a) == chosen) return a; return nullptr; } std::vector<std::pair<float, void*>> v; const int n = ListedCount(); for (int j = 1; j < n; ++j) if (void* a = Listed(j)) if (a != Player() && !Down(a) && Hostile(a, Player())) v.push_back({ Away(a), a }); std::sort(v.begin(), v.end()); return i <= (int)v.size() ? v[i - 1].second : nullptr;
}
static bool Bring(void* a, const float* v, int axes)   // test: somebody put down at a place, as the console's setpos does it (a task in the game's queue, as in camera\path.inl)
{
    char* q = static_cast<char*>(Global(kTaskQueue)); void** active = q ? At<void**>(q, 0x10) : nullptr; if (!active) return false; const auto add = reinterpret_cast<bool (__fastcall*)(void*, const UINT64*)>((*reinterpret_cast<void***>(active))[1]);
    volatile long* const lock = reinterpret_cast<volatile long*>(Exe() + 0x5ac6528); const long me = (long)GetCurrentThreadId(); const bool mine = lock[0] == me; if (mine) InterlockedIncrement(&lock[1]); else { for (int n = 0; InterlockedCompareExchange(&lock[1], 1, 0); ++n) Sleep(n > 1000 ? 1 : 0); lock[0] = me; MemoryBarrier(); }
    for (int i = 0; i < axes; ++i) { UINT64 task[16] = {}; task[0] = 0x1b; task[1] = 0x1007; task[2] = (UINT64)a; task[3] = (UINT64)('X' + i); memcpy(&task[4], &v[i], 4); InterlockedIncrement(&At<volatile long>(a, 0x28)); if (!add(active, task)) InterlockedDecrement(&At<volatile long>(a, 0x28)); }
    if (lock[1] == 1) { lock[0] = 0; MemoryBarrier(); InterlockedCompareExchange(&lock[1], 0, 1); } else InterlockedDecrement(&lock[1]); return true;
}
static bool Bring(void* a, const float* v) { return Bring(a, v, 3); }
static bool Command(const char* c)
{
    char w[24] = {}; int a = 0, b = 0, n = 0; char m[16] = {}; const int got = sscanf_s(c, "%23s %d %d %15s %d", w, (unsigned)sizeof w, &a, &b, m, (unsigned)sizeof m, &n); if (got < 1 || !Hook()) return false; Log("console: classic combat %s", c);
    if (!strcmp(w, "turns")) { bar::fightPress = Press; bar::spends = Spends; enabled = a > 0; if (!enabled && state != kPeace) EndFight("switched off"); governed = enabled; return true; }
    if (!strcmp(w, "list")) { const int k = ListedCount(); for (int i = 0; i < k; ++i) if (void* x = Listed(i)) if (Away(x) < 2600) TellOf(x); return true; }
    if (!strcmp(w, "hold")) { governed = a > 0 || enabled; holdAll = a > 0; const int k = ListedCount(); if (a) for (int i = 1; i < k; ++i) if (void* x = Listed(i)) if (x != Player() && !Down(x)) Add(x); return true; }
    if (!strcmp(w, "alarm")) { for (int i = 1; void* x = Nth(i); ++i) if (Away(x) < 2500) if (void* p = At<void*>(x, 0x300)) { Fn<void>(0xe3b430, p, x, Player(), 0); if (void* cc = At<void*>(x, 0x328)) Fn<void>(0x8a0000, cc, false); } return true; }
    if (!strcmp(w, "shoot")) { void* s = Nth(a), *t = Nth(b); if (!s || !t || s == Player()) { Log("combat: no such actor"); return true; } Unit* u = Add(s); if (!u) return true; const bool burst = !strcmp(m, "burst"); const Weapon g = InHand(s); u->held = true; u->target = t; u->action = g.melee ? kMelee : g.automatic ? kFireAuto : kFire; Permit(s, t, burst ? (n ? n : 3) : 1, strcmp(m, "miss") ? 0xffffffffu : 0); u->phase = 0; u->result = 0; u->order.store(kAttack, std::memory_order_release); return true; }
    if (!strcmp(w, "fireat")) { float h = 0; int many = 1; sscanf_s(c, "%*s %*d %*d %f %d", &h, &many); void* s = Nth(a), *t = Nth(b); if (!s || !t) return true; P3 p = AimPoint(t); p.z = Place(t)[2] + h; if (!FireAt(s, t, &p.x)) Log("combat: IT CANNOT FIRE NOW: %s", fireBy ? "somebody's shot is not over" : leave.rounds.load() > 0 ? "an order given before was never carried out, its leave to fire is still open" : InHand(s).melee ? "no gun" : InHand(s).magazine && !Magazine(s) ? "no rounds" : state == kActing || state == kPlayerActs ? "somebody acts" : s != Player() && !Find(s) ? "it is not held and cannot be: its handle leads to nobody, or 64 are held" : "it still has an order"); else if (many > 1) leave.rounds = many; return true; }   // fireat i t height [n]: one shot of i, or n rounds, at the point so high over the feet of t
    if (!strcmp(w, "hitpart")) { int limb = 0; float k = 1; sscanf_s(c, "%*s %*d %*d %d %f", &limb, &k); void* s = Nth(a), *t = Nth(b); float p[3]; if (!s || !t || !PartAt(t, limb, p)) { Log("combat: no such part"); return true; } struck.who = nullptr; if (!FireAt(s, t, p)) Log("combat: it cannot fire now"); else leave.times = k; return true; }   // hitpart i t limb [times]: one shot of i at a part of t's body, so many times as hard
    if (!strcmp(w, "series")) { series.name[0] = 0; series.step = 0; series.at = 0; struck.who = nullptr; sscanf_s(c, "%*s %23s", series.name, (unsigned)sizeof series.name); return true; }
    if (!strcmp(w, "point")) { void* x = Nth(a); view::Pose q; float sx, sy; if (!x || !classic::ReadPose(q)) return true; const P3 at = AimPoint(x); if (view::Seen(q, { at.x, at.y, at.z }, sx, sy)) { hexmove::ax = sx; hexmove::ay = sy; const float* o = Place(x); Log("combat: the arrow is put on %08x %s, %.3f %.3f; aimed at %.0f %.0f %.0f, standing at %.0f %.0f %.0f; under the arrow: %s", FormId(x), Name(x), sx, sy, at.x, at.y, at.z, o[0], o[1], o[2], PickTarget() ? Name(PickTarget()) : "nobody"); } return true; }   // point i: the arrow on somebody
    if (!strcmp(w, "motions")) { reactions = a > 0; return true; }
    if (!strcmp(w, "attack")) { void* t = Nth(a > 0 ? a : 1); asked.target = t ? FormId(t) : 0; asked.attack = true; return true; }   // the player, in the mode set
    if (!strcmp(w, "try")) { const bool ok = Fn<bool>(0xf42fe0, Global(kControls), FireAction(InHand(Player()), true), 2); Log("combat: the game's own attack was asked for: %s", ok ? "taken" : "refused"); return true; }   // the trigger pulled past all our rules: nothing may come out
    if (!strcmp(w, "bring")) { float dx = 0, dy = 0, dz = 0; sscanf_s(c, "%*s %*d %f %f %f", &dx, &dy, &dz); void* x = Nth(a); if (!x || !a) return true; const float* p = Place(Player()); const float to[3] = { p[0] + dx, p[1] + dy, p[2] + dz }; Log("combat: %08x %s is put at %.0f %.0f %.0f: %s", FormId(x), Name(x), to[0], to[1], to[2], Bring(x, to) ? "yes" : "no"); return true; }
    if (!strcmp(w, "hurt") || !strcmp(w, "coward")) { void* x = Nth(a); char* t = Fn<char*>(0x6b1f0); if (x && t) { const bool h = w[0] == 'h'; Fn<void>(0xdf7140, x, h ? 2 : 0, At<void*>(t, h ? kHealth : kConfidence), h ? -(float)b : -5.f, static_cast<void*>(nullptr)); if (!h && b > 0) { const float by = BaseValue(x, kHealth) * b / 100 - Value(x, kHealth); if (by < 0) Fn<void>(0xdf7140, x, 2, At<void*>(t, kHealth), by, static_cast<void*>(nullptr)); } Log("combat: %08x %s: health %.0f of %.0f, confidence %.0f", FormId(x), Name(x), Value(x, kHealth), BaseValue(x, kHealth), Value(x, kConfidence)); } return true; }
    if (!strcmp(w, "friend")) { void* best = nullptr; float d = 1e9f; const int k = ListedCount(); for (int i = 1; i < k; ++i) if (void* x = Listed(i)) if (x != Player() && !Down(x) && !Hostile(x, Player()) && Away(x) < d) { d = Away(x); best = x; } if (best) { Fn<void>(0xda7170, best, true, false, false); Log("combat: %08x %s, %.0f away, is now with the player", FormId(best), Name(best), d); } return true; }   // the nearest who is no enemy becomes a companion
    if (!strcmp(w, "push")) { void* x = Nth(a); void* ai = x ? At<void*>(x, 0x300) : nullptr; if (ai) { const float* p = Place(Player()); float at[4] = { p[0], p[1], p[2], 0 }; Fn<void>(0xe73f40, ai, x, static_cast<float*>(at), (float)(b > 0 ? b : 6)); Log("combat: %08x %s is pushed away from the player, force %d", FormId(x), Name(x), b > 0 ? b : 6); } return true; }   // push i [force]: thrown over, as by pushactoraway
    if (!strcmp(w, "shove")) { float dx = 0, dy = 0; sscanf_s(c, "%*s %*d %f %f", &dx, &dy); if (void* x = Nth(a)) { const float* p = Place(x); const float to[3] = { p[0] + dx, p[1] + dy, p[2] + 5 }; Log("combat: %08x %s is shoved by %.0f %.0f", FormId(x), Name(x), dx, dy); Bring(x, to); } return true; }   // shove i dx dy: moved without falling
    if (!strcmp(w, "itself")) { byItself = a > 0; return true; }
    if (!strcmp(w, "who")) { if (sscanf_s(c, "%*s %x", &chosen) < 1) { float d = 1e9f; for (int i = 1, k = ListedCount(); i < k; ++i) if (void* x = Listed(i)) if (!Down(x) && !Hostile(x, Player()) && Away(x) < d) { d = Away(x); chosen = FormId(x); } Log("combat: number 9 is %08x, no enemy, %.0f away", chosen, d); } return true; }   // who FORM, or who - for the nearest who is no enemy: number 9 of the other words
    if (!strcmp(w, "pictures")) { pictures.name[0] = 0; int who = -1; sscanf_s(c, "%*s %23s %d", pictures.name, (unsigned)sizeof pictures.name, &who); pictureOf = who < 0 ? nullptr : Nth(who); pictures.step = 0; moment = 0; return true; }   // of the next shot: gun up, the shot, half a second after it
    if (!strcmp(w, "press")) { Log("combat: button %d: %s", a, Press(a) ? "taken" : "not now"); return true; }
    if (!strcmp(w, "gun")) { gunLow = a < 0 || a > 2 ? 1 : a; gunEarly = b > 0; Log("combat: guns: %s%s", a == 0 ? "left alone" : a == 1 ? "relaxed" : "down", b > 0 ? ", asked for from the shot on" : ""); return true; }   // gun 0|1|2 [1]
    if (!strcmp(w, "rays")) { raysTold = a > 0; return true; } if (!strcmp(w, "seed")) { dice.s = (uint32_t)a | 1; return true; }
    if (!strcmp(w, "mode")) { mode = (turns::Mode)(a & 3); return true; }
    if (!strcmp(w, "end")) { asked.endTurn = true; return true; } if (!strcmp(w, "reload")) { asked.reload = true; return true; } if (!strcmp(w, "stop")) { asked.endFight = true; return true; }
    if (!strcmp(w, "key")) { char k[24] = {}; float v = 1; sscanf_s(c, "%*s %23s %f", k, (unsigned)sizeof k, &v); const int r = Key(k, v); Log("combat: key %s %g: %s", k, v, r == 2 ? "kept from the game" : r == 1 ? "let go" : "left to the game"); return true; }
    if (!strcmp(w, "report")) { Log("combat: the player faces %.0f; the turns cost %.4f ms a frame on average, %.2f at worst (%u frames)", At<float>(Player(), 0xc8) / view::kRad, costFrames ? costMs / costFrames : 0, worstMs, costFrames); if (state != kPeace) StillReport(); Log("combat: state %d, fights %d; since the last leave: rounds %d, hits %d for %.1f; refused in all %d; updates held %llu (thread %u, main %lu)", state, fights, shots.load(), blows.load(), hurt.load(), refused.load(), heldUpdates.load(), lastThread.load(), GetCurrentThreadId()); const int k = unitCount.load(); for (int i = 0; i < k; ++i) if (void* x = units[i].actor.load()) if (Away(x) < 3000 && units[i].entered) Log("combat:   %08x %s: held, moved %.1f since, order %d phase %d result %d, controller %s", FormId(x), Name(x), units[i].drift, units[i].order.load(), units[i].phase.load(), units[i].result.load(), At<char*>(x, 0x328) ? (At<char>(At<char*>(x, 0x328), 0x18b) ? "paused" : "running") : "none"); return true; }
    return false;
}
}   // namespace fight
namespace combat {
static void Frame()   // every frame, main thread, while the classic mode is on
{
    using namespace fight; hexmove::PlayTick(); static int asked_ = -1; if (asked_ < 0) asked_ = EnvIs("F4RHI_CLASSIC_COMBAT", "0") ? 0 : 1; const double t = ::NowMs();
    __try { if (!Global(classic::kPlayer) || !Global(kProcessLists) || (Place(Player())[0] == 0 && Place(Player())[1] == 0)) return; if (asked_ == 1) { asked_ = 2; if (Hook()) { enabled = true; governed = true; bar::fightPress = Press; bar::spends = Spends; Log("combat: turns are on"); } } if (!enabled || classic::MenuOpen()) { Crosshair(); if (!classic::MenuOpen()) { Outlines(); if (governed) PlayerGun(); } Series(); Pictures(); FireBusy(); Struck(); return; } PlayerGun(); Step(); MoveNumber(); Outlines(); Crosshair(); Series(); Pictures(); FireBusy(); Struck(); } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 5) Log("combat: a step of the turns failed (state %d)", state); if (said > 200) { enabled = false; governed = false; holdAll = false; } }
    const double ms = ::NowMs() - t; costMs += ms; ++costFrames; static int said = 0; if (ms > 1.5 && costFrames > 1 && said++ < 20) Log("combat: a slow frame: %.2f ms, state %d, of it %.2f for the hexagons", ms, state, settleMs); if (ms > worstMs) worstMs = ms;
}
static void Input(void* events) { if (!fight::enabled) return; __try { fight::Keys(events); } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("combat: the keys could not be read"); } }
static bool Console(const char* c) { __try { return fight::Command(c); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("combat: the command failed: %s", c); return false; } }
}
}
