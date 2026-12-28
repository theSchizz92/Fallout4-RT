// The rules of the classic mode's turn-based combat, in the spirit of the old games (docs\classic\fallout12_reference.md, chapters 4 and 7).
// Numbers only: no Windows, no game. Tested by turns_test.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
namespace turns {
static const float kHex = 70;                              // units from one hex to the next: one metre
enum Mode { kSingle, kAimed, kBurst, kAuto };
inline const char* ModeName(Mode m) { static const char* const n[] = { "single", "aimed", "burst", "auto" }; return n[m]; }
inline int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// ---- people ----
inline int ActionPoints(int agility) { return 5 + Clamp(agility, 1, 10) / 2; }
inline int Sequence(int perception) { return 2 * std::max(1, perception); }
inline int Reach(int perception) { return std::min(25, 5 * std::max(1, perception)); }         // hexes: an enemy who is aware and this near starts the fight, and is in it
inline int ArmorClass(int agility, float resist, int unusedAp) { return std::max(0, agility) + std::min(30, (int)(resist / 10)) + std::max(0, unusedAp); }   // unusedAp: only in the others' turns
inline int Skill(int stat, int perk) { return 35 + 3 * Clamp(stat, 1, 10) + 10 * std::max(0, perk); }

// ---- what it costs ----
inline int Hexes(float units) { return units <= kHex * 0.5f ? 0 : (int)std::ceil(units / kHex - 0.5f); }   // to the nearest hex
static const int kHexesAPoint = 2;                         // a step costs half a point: ways are counted in half points
inline int MoveCost(int hexes, int crippledLegs = 0) { return hexes * (crippledLegs >= 2 ? 8 : crippledLegs == 1 ? 4 : 1); }   // in half points
// How a hit is seen on the body: 0 a flinch (the lightest stagger), 1 a stagger, 2 a hard one, 3 knocked down. share: its part of the whole health.
inline int Reaction(float share, bool critical) { return share >= 0.6f || (critical && share >= 0.3f) ? 3 : share >= 0.25f || critical ? 2 : share >= 0.12f ? 1 : 0; }
inline int AttackCost(Mode m, bool melee) { return melee ? (m == kAimed ? 5 : 4) : m == kAimed ? 6 : m == kSingle ? 5 : 6; }
static const int kReloadCost = 2;
// Rounds of one attack. Burst and auto are for automatic weapons only; no weapon fires more than it has loaded.
inline bool Has(Mode m, bool automatic, bool melee) { return m == kSingle || (m == kAimed) || (automatic && !melee); }
inline int Rounds(Mode m, int loaded) { return std::min(loaded, m == kBurst ? 3 : m == kAuto ? 10 : 1); }

// ---- to hit ----
struct Shot {
    int skill = 50, perception = 5, distance = 1;          // hexes
    int armor = 5, blocked = 0;                            // of the five rays to the target (head, chest, both sides, legs), those that meet something
    int inLine = 0, bodyPart = 0;                          // people in the line of fire; what aiming at a part costs (a minus)
    int scope = 2; bool player = false, down = false, melee = false, aimed = false; float light = 1; int maxRange = 0;   // scope: 2, 3 or 4; light 0..1; maxRange: hexes, 0 = no limit
};
// Per cent. 0: no shot is possible (out of range, or nothing of the target to be seen).
inline int HitChance(const Shot& s)
{
    if ((s.maxRange && s.distance > s.maxRange) || s.blocked >= 5) return 0; int hit = s.skill - s.armor + s.bodyPart + (s.aimed ? 20 : 0);
    if (!s.melee) { const int e = std::max(s.distance - s.scope * (s.player ? s.perception - 2 : s.perception), -2 * s.perception); hit -= 4 * e; hit -= 10 * s.inLine + 10 * s.blocked; }
    if (s.player) hit -= s.light <= 0.4f ? 40 : s.light <= 0.6f ? 25 : s.light <= 0.8f ? 10 : 0; if (s.down) hit += 40; return Clamp(hit, 5, 95);
}
// A small generator of its own, so that a fight can be repeated.
struct Dice { uint32_t s = 2463534242u; uint32_t Next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; } int Percent() { return (int)(Next() % 100) + 1; } };
struct Volley { int rounds = 0; uint32_t bits = 0; int hits = 0; bool critical = false; };   // bit i: round i hits
// A burst can end early, when its target falls: only the rounds that left the gun are told.
inline int HitsAmong(uint32_t bits, int fired) { int n = 0; for (int i = 0; i < Clamp(fired, 0, 32); ++i) n += (bits >> i) & 1; return n; }
// Every round is thrown for. In a burst the weapon climbs: each round after the first is 5 per cent worse, down to a third of the chance.
inline Volley Throw(Dice& d, int chance, int rounds, int luck)
{
    Volley v; v.rounds = std::min(rounds, 32); for (int i = 0; i < v.rounds; ++i) { const int c = std::max(chance / 3, chance - 5 * i), r = d.Percent(); if (chance > 0 && r <= c) { v.bits |= 1u << i; ++v.hits; if (i == 0 && d.Percent() <= (c - r) / 10 + luck) v.critical = true; } } return v;
}

// ---- whose turn it is ----
struct Fighter { uint32_t id = 0; int side = 0, sequence = 0, agility = 0, most = 0, ap = 0; bool out = false; int odd = 0; int Halves() const { return 2 * ap + odd; } void Walked(int halves) { const int left = std::max(0, Halves() - halves); ap = left / 2; odd = left & 1; } };   // odd: half a point more   // side 0: the player's; out: dead, gone or fled
struct Order {
    std::vector<Fighter> all; int at = -1, round = 0;
    Fighter* Find(uint32_t id) { for (Fighter& f : all) if (f.id == id) return &f; return nullptr; }
    static bool Before(const Fighter& a, const Fighter& b) { return a.sequence != b.sequence ? a.sequence > b.sequence : a.agility != b.agility ? a.agility > b.agility : a.id < b.id; }
    void Begin(uint32_t first, uint32_t second = 0)   // the first round, as in the old games: whoever began it, then whom he went for, then the others by their sequence
    {
        std::sort(all.begin(), all.end(), Before); for (const uint32_t id : { second, first }) for (size_t i = 0; id && i < all.size(); ++i) if (all[i].id == id) { std::rotate(all.begin(), all.begin() + i, all.begin() + i + 1); break; } round = 1; at = -1; for (Fighter& f : all) f.ap = f.most;
    }
    void Join(const Fighter& f) { if (Find(f.id)) return; all.push_back(f); all.back().ap = round ? f.most : 0; }   // acts at the end of this round, in its place from the next one on
    Fighter* Current() { return at >= 0 && at < (int)all.size() ? &all[at] : nullptr; }
    Fighter* Next()   // nullptr: nobody is left. The action points come back when it is one's own turn; what is left of them protects until then.
    {
        for (size_t tried = 0; tried <= 2 * all.size(); ++tried) { if (++at >= (int)all.size()) { all.erase(std::remove_if(all.begin(), all.end(), [](const Fighter& f) { return f.out; }), all.end()); if (all.empty()) { at = -1; return nullptr; } std::sort(all.begin(), all.end(), Before); at = 0; ++round; } if (!all[at].out) { all[at].ap = all[at].most; all[at].odd = 0; return &all[at]; } }
        return nullptr;
    }
    bool Over() const { bool foe = false, own = false; for (const Fighter& f : all) if (!f.out) (f.side ? foe : own) = true; return !foe || !own; }
};
inline bool Pay(Fighter& f, int cost) { if (cost > f.ap || cost < 0) return false; f.ap -= cost; return true; }

// ---- when it begins, and when it is none ----
static const int kShotReach = 33, kBeside = 12, kShortWay = 20;   // hexes: from how far a shot at the player begins it; who is this near him is beside him; a way of a turn or two
static const float kFloor = 150;                           // units: higher or lower than that is another floor
inline bool SameFloor(float rise) { return std::fabs(rise) < kFloor; }
inline bool Beside(int distance, float rise) { return distance < kBeside && SameFloor(rise); }   // somebody of the player's side: a fight for him is the player's as well
// An enemy who goes for the player, or for somebody beside him.
struct Meeting {
    int distance = 1, reach = 25; float rise = 0; bool fired = false;   // reach: Reach of his perception; rise: how much higher he is; fired: at the player or somebody beside him, or struck, or the player has attacked him
    int way = -1, chance = 0; double paused = 1e9;         // way: hexes he has to walk, -1 none; chance: of a shot from where he stands; both only where Asks says so. paused: ms since a fight stopped because nobody could do anything
};
inline bool Asks(const Meeting& m) { return m.distance <= (m.fired ? kShotReach : m.reach) && (m.paused < 1e8 || !SameFloor(m.rise)); }
// Who has fired begins it from any floor, if a shot of his can hit. Else he must be near; to see the player from another floor is not enough, he must be able to come. After a pause only who can do something begins it again: a shot that has a chance, and for the first seconds nobody by his way alone.
inline bool Begins(const Meeting& m)
{
    if (m.fired && m.distance <= kShotReach && (m.chance > 0 || (m.paused >= 1e8 && SameFloor(m.rise)))) return true; if (m.distance > m.reach) return false; const bool comes = m.way >= 0 && m.way <= kShortWay;
    return m.paused < 1e8 ? (SameFloor(m.rise) && m.chance >= 25) || (comes && m.paused > 10000) : SameFloor(m.rise) || comes;
}
// Hexes one goes in a whole turn; and is a way too long to be begun while everybody waits? A friend goes where he is there in two turns, an enemy in three.
inline int HexesATurn(int points, int legs) { return 2 * points / std::max(1, MoveCost(1, legs)); }
inline bool TooFar(int way, int aTurn, bool friend_) { return way < 0 || way > (friend_ ? 2 : 3) * aTurn; }
// Can he do anything to anybody, now or within those turns?
inline bool CanAct(int chance, int way, int aTurn, bool walks, bool friend_) { return chance > 0 || (walks && !TooFar(way, aTurn, friend_)); }
// Turns in a row in which nobody did anything to anybody or came nearer: a whole round of them is no fight.
struct Lull { int idle = 0; void Turn(bool did) { idle = did ? 0 : idle + 1; } bool Over(int people) const { return people > 0 && idle >= people; } };

// ---- what the game does not do costs no time ----
static const double kRefused = 400, kRefusedBusy = 1500;   // ms from the first no: so long it is asked again; longer while he staggers, gets up or is still loading
enum Next { kAskAgain, kFillNow, kPassOn };
// empty: nothing is in the weapon; filled: it was filled once already in this act. An empty weapon is filled at once for a shot, for a reload when the game does not play it.
inline Next Refused(double since, bool reload, bool empty, bool filled, bool busy) { if (!reload && empty && !filled) return kFillNow; if (since < (busy ? kRefusedBusy : kRefused)) return kAskAgain; return reload && !filled ? kFillNow : kPassOn; }
// A reload that is played: over when the rounds are in, filled by us when it ends without them. playing: the game says he is at it
inline Next Loading(double since, bool rounds, bool playing) { if (rounds && since > 1500 && (!playing || since > 2500)) return kPassOn; return (!playing && since > 2000) || since > 4500 ? kFillNow : kAskAgain; }
// How long the next one waits for somebody who is still at something (Busy in combat_still.inl), ms.
enum Still { kSways, kWeapon, kStaggers, kStrikes, kReturns, kLies };
inline double Patience(Still s) { static const double ms[] = { 1000, 1200, 1500, 2500, 3000, 4000 }; return ms[s]; }

// ---- what somebody without a player does next ----
struct View {
    int ap = 0, distance = 1, chance = 0, reach = 1;       // reach: hexes a melee attack bridges; chance: from here, with the weapon in hand
    int loaded = 1, legs = 0, tried = 0; bool melee = false, automatic = false, canMove = true, wantsOut = false; int odd = 0;   // tried: attacks and moves so far in this turn
};
enum Do { kEnd, kAttackNow, kWalkTo, kWalkAway, kLoad };
struct Plan { Do what = kEnd; Mode mode = kSingle; int hexes = 0, most = 0; };   // hexes: as the crow flies; most: what the points allow for it, where the way is longer
inline Plan Decide(const View& v)
{
    Plan p; const int all = 2 * v.ap + v.odd; if (all <= 0 || v.tried >= 10) return p; const int step = MoveCost(1, v.legs), far_ = step ? all / step : 0;
    if (v.wantsOut) { if (v.canMove && far_ > 0) { p.what = kWalkAway; p.hexes = far_; } return p; }
    if (v.melee) { if (v.distance <= v.reach) { if (v.ap >= AttackCost(kSingle, true)) p.what = kAttackNow; return p; } if (v.canMove && far_ > 0) { p.what = kWalkTo; p.hexes = std::min(far_, v.distance - v.reach); p.most = far_; } return p; }
    if (v.loaded <= 0) { if (v.ap >= kReloadCost) p.what = kLoad; return p; }
    if (v.chance >= 25 || (v.chance > 0 && !v.canMove)) {
        if (v.automatic && v.loaded >= 3 && v.distance <= 10 && v.ap >= AttackCost(kBurst, false)) { p.what = kAttackNow; p.mode = kBurst; return p; }
        if (v.ap >= AttackCost(kSingle, false)) { p.what = kAttackNow; return p; } return p;   // (what is left protects)
    }
    if (v.canMove && far_ > 0 && v.distance > 1) { const int keep = all - 2 * AttackCost(kSingle, false), near_ = keep >= step ? keep / step : far_, steps = v.chance + 5 * near_ < 25 && v.distance > near_ + 6 ? std::min(far_, v.distance - 4) : near_; p.what = kWalkTo; p.hexes = std::min(steps, v.distance - 1); p.most = steps; return p; }   // nearer, with a shot kept back if it can be; where that shot would be too poor anyway, all the way at once
    if (v.chance > 0 && v.ap >= AttackCost(kSingle, false)) p.what = kAttackNow; return p;
}
}   // namespace turns
