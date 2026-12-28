// persons.h: whose a shape without bones is. Nodes and references are made here as the game lays them out.
#include "persons.h"
#include <cstdio>
#include <vector>
#include <memory>
using namespace persons;
static int bad = 0, done = 0; static void Is(bool ok, const char* what) { ++done; if (!ok) { ++bad; printf("  WRONG: %s\n", what); } }
struct Block { alignas(16) char b[0x180] = {}; template <class T> void Put(size_t at, T v) { memcpy(b + at, &v, sizeof v); } };
static std::vector<std::unique_ptr<Block>> all;
static Block* Node(Block* parent, Block* ref = nullptr) { all.push_back(std::make_unique<Block>()); Block* n = all.back().get(); n->Put(kParent, parent); if (ref) { n->Put(kRef, ref); n->Put(kBits, (uint64_t)1 << 14); } return n; }
static Block* Ref(unsigned char type, unsigned form) { all.push_back(std::make_unique<Block>()); Block* r = all.back().get(); r->Put(kFormType, type); r->Put(0x14, form); return r; }
int main()
{
    Block* const world = Node(nullptr), *const cell = Node(world), *const loose = Node(cell);   // loose: the cell's node for what the game hangs there itself
    Block* const him = Node(cell, Ref(0x41, 0x14)), *const mutant = Node(cell, Ref(0x41, 0xff001)), *const house = Node(cell, Ref(0x40, 0x100)), *const round_ = Node(cell, Ref(0x42, 0xff002)), *const missile = Node(cell, Ref(0x42, 0xff003)), *const thrown = Node(cell, Ref(0x44, 0xff004)), *const flame = Node(cell, Ref(0x46, 0xff005)), *const fogOf = Node(cell, Ref(0x49, 0xff006));
    Block* bone = him; for (int i = 0; i < 12; ++i) bone = Node(bone); Block* const gun = Node(bone), *const barrel = Node(gun), *const muzzle = Node(barrel), *const sight = Node(gun), *const hat = Node(him), *const his = Node(mutant);
    Block* const wall = Node(house), *const merged = Node(cell), *const bullet = Node(round_), *const rocket = Node(Node(missile)), *const grenade = Node(thrown), *const fire = Node(flame), *const gas = Node(fogOf);
    Block* const flashNode = Node(loose), *const flashMesh = Node(flashNode), *const casing = Node(Node(loose));
    Block* const carried = Node(bone, Ref(0x40, 0x200)), *const part = Node(carried); Flashes f; unsigned form = 0;
    Is(Up(barrel, f, &form) == kPerson && form == 0x14, "the barrel of his gun"); Is(Up(muzzle, f) == kPerson, "fire at the nozzle"); Is(Up(sight, f) == kPerson && Up(hat, f) == kPerson, "sights and hat"); Is(Up(his, f, &form) == kPerson && form == 0xff001, "a mutant's");
    Is(Up(part, f) == kPerson, "a thing with a reference of its own that somebody carries"); Is(Up(wall, f) == kThing && Up(merged, f) == kThing && Up(world, f) == kThing, "a wall, a merged mesh, the world"); Is(Up(bullet, f) == kFlies && Up(rocket, f) == kFlies && Up(grenade, f) == kFlies && Up(fire, f) == kFlies, "what flies"); Is(Up(gas, f) == kThing, "a gas cloud is a thing");
    Is(Up(flashMesh, f) == kThing, "a flash nobody has named"); f.node[f.n++] = flashNode; ++f.gen; Is(Up(flashMesh, f) == kFlash && Up(flashNode, f) == kFlash && Up(casing, f) == kThing, "the flash, and no casing beside it");
    // a chain that bites its own tail, and a flagged node without a reference
    Block* const a = Node(nullptr), *const b = Node(a); a->Put(kParent, b); Is(Up(b, f) == kThing, "a ring ends"); Block* const odd = Node(him); odd->Put(kBits, (uint64_t)1 << 14); Is(Up(odd, f) == kPerson, "marked, but without a reference: on");
    // ---- over many pictures ----
    auto m = std::make_unique<Memory>(); memset(m.get(), 0, sizeof *m); int climbs = 0; const auto climb = [&](const void* g) { ++climbs; return Up(g, f); }; unsigned frame = 100; const auto ask = [&](Block* g) { return m->Ask(g, frame, f, climb); };
    Is(ask(barrel) == kPerson && ask(barrel) == kPerson && ask(barrel) == kPerson && climbs == 1, "three passes, once up"); climbs = 0; for (int i = 0; i < 160; ++i) { ++frame; ask(wall); ask(wall); } Is(climbs >= 10 && climbs <= 12, "a wall: up in one picture of 16"); climbs = 0; for (int i = 0; i < 20; ++i) { ++frame; if (ask(barrel) != kPerson) climbs += 1000; } Is(climbs == 20, "a gun: up in every picture");
    gun->Put(kParent, loose); ++frame; Is(ask(barrel) == kThing && ask(sight) == kThing, "dropped: a thing in the next picture"); ++frame; ask(barrel); gun->Put(kParent, bone); int took = 0; for (; took < 40; ++took) { ++frame; if (ask(barrel) == kPerson) break; } Is(took < 16, "hung on him again, higher up than its parent: within 16 pictures");
    barrel->Put(kParent, loose); ++frame; Is(ask(barrel) == kThing, "the barrel alone, off"); ++frame; ask(barrel); barrel->Put(kParent, gun); ++frame; Is(ask(barrel) == kPerson, "its own parent changed: at once");
    ask(flashMesh); f.n = 0; ++f.gen; Is(ask(flashMesh) == kThing, "the weapon is gone, the flash is nobody's"); f.node[f.n++] = flashNode; ++f.gen; Is(ask(flashMesh) == kFlash, "a new one, in the same picture");
    ++frame; ask(wall); frame += 3; wall->Put(kParent, gun); climbs = 0; Is(ask(wall) == kPerson && climbs == 1, "not in the last pictures: looked at anew (a place in memory used again)");
    // more shapes than places
    std::vector<Block*> many; for (int i = 0; i < 40000; ++i) many.push_back(Node(i % 7 ? house : gun)); int wrong = 0; for (int t = 0; t < 3; ++t) { ++frame; for (int i = 0; i < 40000; ++i) if (ask(many[i]) != (i % 7 ? kThing : kPerson)) ++wrong; } Is(wrong == 0, "40,000 shapes at once");
    printf("persons: %d checks, %d wrong\n", done, bad); return bad != 0;
}
