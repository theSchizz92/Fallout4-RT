// Whose is a shape that has no bones? By the chain of its parents, as the game itself finds the reference of a shape (TESObjectREFR::FindReferenceFor3D). No game in it (persons_test.cpp).
//
// What hangs on a person or a creature is part of the person: the weapon with its magazine, barrel and sights, hats, armour that does not bend, a missile in the launcher, fire at a flamer's nozzle.
// What flies (rounds, missiles, grenades) is no thing of a room either. What has been let go of and lies on the ground has a reference of its own, or none: a thing again.
// A muzzle flash has no person over it: the game hangs it into the cell and moves it with the gun. So its node is asked for by itself (flash: nodes the caller has from everybody's weapon).
#pragma once
#include <cstdint>
#include <cstring>
namespace persons {
enum What : unsigned char { kThing, kPerson, kFlies, kFlash, kWhats };
enum { kParent = 0x28, kBits = 0x108, kRef = 0x110, kFormType = 0x1a };   // of a node; of a reference
template <class T> inline T Of(const void* p, size_t at) { T v; memcpy(&v, static_cast<const char*>(p) + at, sizeof v); return v; }
struct Flashes { const void* node[64]; int n = 0; unsigned gen = 0; };    // gen: another one whenever a node comes or goes
inline What Up(const void* geo, const Flashes& f, unsigned* form = nullptr, const void** whose = nullptr)   // all the way up: a thing somebody carries has a reference of its own below his
{
    const void* n = geo; for (int i = 0; n && i < 64; ++i, n = Of<const void*>(n, kParent)) {
        for (int k = 0; k < f.n; ++k) if (f.node[k] == n) return kFlash;
        if (!(Of<uint64_t>(n, kBits) >> 14 & 1)) continue; const void* const r = Of<const void*>(n, kRef); if (!r) continue; const unsigned char t = Of<unsigned char>(r, kFormType); if (form) *form = Of<unsigned>(r, 0x14);
        if (t == 0x41) { if (whose) *whose = r; return kPerson; } if (t >= 0x42 && t <= 0x48) return kFlies;
    }
    return kThing;
}
// The same shape is asked about in every pass of a picture: once up is enough for one picture. A shape that was a thing in the picture before and still has the same parent is looked at all the way up in one picture of 16 only
// (a node further up may have been hung elsewhere); one that was somebody's in every picture, so a gun that is dropped is a thing in the next one.
struct Memory {
    enum { kPlaces = 16384, kEvery = 16 }; struct Seen { const void* geo; const void* parent; unsigned frame, gen; What what; const void* whose; }; Seen seen[kPlaces]; unsigned long long asked, climbed; const void* whose;   // whose: of the last answer, the person's reference; climb may write it here
    template <class Climb> What Ask(const void* geo, unsigned frame, const Flashes& f, Climb climb)
    {
        const unsigned h = (unsigned)((uint64_t)((uintptr_t)geo >> 4) * 0x9e3779b97f4a7c15ull >> 50); Seen& e = seen[h]; ++asked; const bool same = e.geo == geo && e.gen == f.gen; if (same && e.frame == frame) { whose = e.whose; return e.what; }
        const void* const parent = Of<const void*>(geo, kParent); if (same && e.what == kThing && e.frame + 1 == frame && e.parent == parent && (frame + h) % kEvery) { e.frame = frame; whose = nullptr; return kThing; }
        ++climbed; whose = nullptr; const What w = climb(geo); e = { geo, parent, frame, f.gen, w, whose }; return w;
    }
};
}   // namespace persons
