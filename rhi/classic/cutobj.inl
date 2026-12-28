// Which placed object every drawn triangle belongs to (docs\classic\DESIGN.md, section 3; the list's form: cutobj.h). Part of f4rhi.cpp.
//
// 1. MERGED MESHES. The game's merged ("precombined") meshes are laid out while they are loaded: BuildMergeInstancedTriShapeData (exe+0x28444a0) and
//    BuildTriShapeData (exe+0x2843460), each called from one place (exe+0x36ce47, +0x36ce70). Their input lists the source shapes, each with a count of
//    vertices, of triangles at three levels, and one transform per placed copy; the index buffer is written level by level, shape by shape in the order of the
//    list's table, copy by copy. The two calls are taken over here: the same walk gives, exactly, runs of triangles with the copy they show, and from the
//    source vertices (once a shape) a box of its own for every copy.
//    WHOSE a copy is, the game's memory does not say (it never loads the references that a merged mesh replaces): its files do (objsrc.h). They are read on a thread of its own, below normal
//    priority, only while "classic cut 5" is on, and of them only the lists of base forms and the cells round the player.
// 2. EVERYTHING ELSE that hangs under a reference's root node: the reference is the object, its box the base form's bounds, turned as it stands.
// 3. A DRAW. The game keeps what it draws a shape with in a block of memory per shape and technique (BuildCommandBuffer, exe+0x28911f0). Four spare bytes at its
//    end get the number of a slot here; F4GeoDraw points into that block, so a draw finds its slot, and with it its object or its mesh's runs, without a search.
//
// F4RHI_CUTOBJ=1 / 0: on or off; not set: on when the classic mode is on at the start. "classic objdump N": the list as f4rhi_obj_N.bin; "classic objstat": coverage in the log.
extern "C" void N11_CutDirect(void (*f)(unsigned, unsigned));
extern "C++" {
namespace cutobj {
using classic::Exe; using classic::At; using classic::Global;
enum { kMax = 65536, kSlots = 1 << 20 }; static const UINT kTag = 0xc5700000u;   // a slot's number in the block: 20 bits under 12 of a mark
struct Run { UINT tris, elem; };   // elem ~0: filled up with nothing (blocks of the merged kind are padded)
struct Mesh { const void* geo = nullptr; std::vector<CutObj> box; std::vector<UINT> tris; std::vector<Run> runs; std::vector<unsigned short> number; std::vector<float> place; std::vector<CutShape> shapes; std::vector<struct Model*> model; std::vector<UINT> shapeOf; UINT total = 0, id = 0, slot = 0, level[3] = {}; float centre[3] = {}; float world[16] = {}, ball[4] = {}; int at = -1; const void* view[2] = {}; struct Unit* unit = nullptr; std::vector<int> whose; double later = 0; bool instanced = false, hung = false, placed = false, queued = false, moved = false, leaf = false; };   // box: in the mesh's own space; tris: a copy's triangles at the finest level it has; place: its transform's last row and scale; whose: which part of its cell (objsrc.h), -1: nobody's; empty: not looked for yet
struct Seen { const void* geo; float at[12]; bool solid = false; };   // a shape of a reference, where it stood in the root's space when it was read; solid: its triangles were taken
struct Ref { const void* key = nullptr; UINT form_ = 0, base = 0; const char* root = nullptr; UINT users = 0; unsigned short number = 0; unsigned char type = 0, how = 0; struct Tile* tile = nullptr; float told[3] = {}; const CutForm* form = nullptr; float mid[3] = {}, half[3] = {}; struct Model* model = nullptr; std::vector<Seen> seen; };   // form: its own triangles, mid and half their box in the root's space; how: 0 not read, 2 being made, 3 there, 4 it keeps its box (singles.inl)
struct Runs; struct Slot { std::atomic<UINT> value{ 0 }, drawn{ 0 }; const char* geo = nullptr; Ref* ref = nullptr; Mesh* mesh = nullptr; bool loose = false; std::atomic<Runs*> runs{ nullptr }; };
static SRWLOCK lock = SRWLOCK_INIT; struct Hold { Hold() { AcquireSRWLockExclusive(&lock); } ~Hold() { ReleaseSRWLockExclusive(&lock); } }; struct Look { Look() { AcquireSRWLockShared(&lock); } ~Look() { ReleaseSRWLockShared(&lock); } };
static std::unordered_map<const void*, std::unique_ptr<Mesh>> meshes; static std::unordered_map<const void*, UINT> slotOf; static std::unordered_map<const void*, std::unique_ptr<Ref>> refs;   // by shape; by shape; by reference
static Slot* slots = nullptr; static UINT slotTop = 1; static std::deque<std::pair<UINT, UINT>> slotFree;   /* given back, and in which frame: it rests as long as a list does, for the pieces of the mesh that had it are still being drawn */ static std::vector<Mesh*> all, waiting;   // all: every merged mesh; waiting: laid out and not yet hung up in the world, or near and its numbers not yet all on the card
static const float kNear = 4500, kFar = 6500;   // only the merged meshes of cells nearer than that to the player have numbers: downtown the loaded cells hold 63,000 copies, and 16 bits end at 65,535
static CutObj* obj = nullptr; static CutShape* shapeAt = nullptr;   // shapeAt: by number, as obj
static unsigned char unread[kMax];   // by number: a single reference whose triangles are still to come
static unsigned char never[kMax]; static std::atomic<UINT> neverChange{ 0 };   // never: by number: is never cut
static void Never(unsigned short n) { const unsigned char v = (obj[n].flags & kCutNever) != 0; if (never[n] != v) { never[n] = v; ++neverChange; } }
static CutObjInfo* info = nullptr; static UINT numberTop = 1; static std::deque<std::pair<double, unsigned short>> numberFree;
static int state = -1; static UINT meshIds = 0; static std::atomic<long long> layTicks{ 0 }; static std::atomic<long> laid[2] = {}, laidBad{ 0 }, plain{ 0 }, noRoom{ 0 };
// A number that was given back is something else the next time: lifeOf counts how often each was given back, and whoever keeps something by number compares it (objplan.h, Lives). freed: for the frame, which forgets at once; more than that many: all of them. It rests two seconds, and 0.1 s even when there is no other
static UINT lifeOf[kMax]; static std::vector<unsigned short> freed; static std::atomic<UINT> freedN{ 0 }, againN{ 0 };
static unsigned short NewNumber() { if (!numberFree.empty() && NowMs() - numberFree.front().first > (numberTop >= kMax ? 100 : 2000)) { const unsigned short n = numberFree.front().second; numberFree.pop_front(); ++againN; return n; } if (numberTop < kMax) return (unsigned short)numberTop++; ++noRoom; return 0; }
static void FreeNumber(unsigned short n) { if (!n) return; obj[n] = CutObj(); unread[n] = 0; Never(n); memset(&shapeAt[n], 0, sizeof shapeAt[n]); info[n] = CutObjInfo(); ++lifeOf[n]; if (freed.size() < kMax) freed.push_back(n); ++freedN; numberFree.push_back({ NowMs(), n }); }

// ---- what a merged mesh hands to the layer that draws it ----
// Runs of triangles and their objects' numbers, over all levels. Read without a lock by whichever thread records draws: a list that is put away stays readable for some frames.
struct Runs { UINT n; CutObjRun r[1]; };
static std::deque<std::pair<UINT64, Runs*>> old; static void (*changed)() = nullptr; static bool change = false;   // changed: tells the pixel side, before the frame's first draw
static void Show(UINT slot, Runs* now) { Runs* const was = slots[slot].runs.exchange(now, std::memory_order_acq_rel); if (was) old.push_back({ g_presentIndex, was }); change = true; }
static void Hand(Mesh& m)   // under Hold: a mesh that has numbers and has been drawn
{
    if (!m.slot || !m.placed) return; Runs* const l = static_cast<Runs*>(malloc(sizeof(Runs) + sizeof(CutObjRun) * m.runs.size())); if (!l) return; UINT end = 0, n = 0; for (const Run& r : m.runs) { end += r.tris; if (r.elem == ~0u && n) { l->r[n - 1].end = end; continue; } l->r[n++] = { end, r.elem == ~0u ? 0u : m.number[r.elem] }; } l->n = n;   // (what fills a block up belongs to the copy before it)
    Show(m.slot, l); slots[m.slot].value = 0x80000000u | m.slot;
}

// ---- merged meshes ----
struct SrcShape { char* elements; UINT tris[3], first[3], verts; }; static_assert(sizeof(SrcShape) == 0x28, "ShapeData");
struct SrcEntry { const unsigned char* const* streams; UINT value; const void* next; };
static float Half(const unsigned char* v, UINT stride, UINT i, int k) { return HalfToFloat(reinterpret_cast<const unsigned short*>(v + (size_t)i * stride)[k]); }
static bool LocalBox(const unsigned char* v, UINT stride, UINT n, float* mid, float* half)   // positions are four halves at the start of a vertex, in both kinds; compared as whole numbers, which have the same order
{
    int lo[3] = { 99999, 99999, 99999 }, hi[3] = { -99999, -99999, -99999 }; for (UINT i = 0; i < n; ++i, v += stride) { const unsigned short* const h = reinterpret_cast<const unsigned short*>(v); for (int k = 0; k < 3; ++k) { const int x = h[k] & 0x8000 ? -(int)(h[k] & 0x7fff) : (int)h[k]; lo[k] = (std::min)(lo[k], x); hi[k] = (std::max)(hi[k], x); } }
    const auto back = [](int x) { return HalfToFloat((unsigned short)(x < 0 ? 0x8000 | -x : x)); }; for (int k = 0; k < 3; ++k) { if (lo[k] > hi[k]) return false; const float a = back(lo[k]), b = back(hi[k]); mid[k] = (a + b) / 2; half[k] = (b - a) / 2; if (!(half[k] >= 0 && half[k] < 1e5f)) return false; } return true;
}
// Which of 512 cells of the box the triangles touch: small ones by their corners and middle, large ones by points a cell apart; of fine meshes some 200 triangles a level, evenly
static void Fill(const unsigned char* v, UINT stride, UINT verts, const unsigned short* idx, UINT tris, const float* mid, const float* half, CutShape& s)
{
    float to[3]; for (int k = 0; k < 3; ++k) to[k] = half[k] > 0.01f ? 4 / half[k] : 0; auto put = [&](float x, float y, float z) { const int a = (std::min)(7, (std::max)(0, (int)x)), b = (std::min)(7, (std::max)(0, (int)y)), c = (std::min)(7, (std::max)(0, (int)z)); s.bit[c] |= 1ull << (b * 8 + a); };
    const UINT step = (std::max)(1u, tris / 200); for (UINT t = 0; t < tris; t += step) { float p[3][3]; bool ok = true; for (int i = 0; i < 3; ++i) { const UINT e = idx[t * 3 + i]; if (e >= verts) { ok = false; break; } for (int k = 0; k < 3; ++k) p[i][k] = (Half(v, stride, e, k) - mid[k]) * to[k] + 4; } if (!ok) continue;
        float big = 0; for (int k = 0; k < 3; ++k) big = (std::max)(big, (std::max)(fabsf(p[1][k] - p[0][k]), (std::max)(fabsf(p[2][k] - p[0][k]), fabsf(p[2][k] - p[1][k])))); const int n = (std::max)(1, (std::min)(9, (int)ceilf(big)));
        for (int a = 0; a <= n; ++a) for (int b = 0; a + b <= n; ++b) { const float u = (float)a / n, w = (float)b / n, q = 1 - u - w; put(p[0][0] * q + p[1][0] * u + p[2][0] * w, p[0][1] * q + p[1][1] * u + p[2][1] * w, p[0][2] * q + p[1][2] * u + p[2][2] * w); } if (n == 1) put((p[0][0] + p[1][0] + p[2][0]) / 3, (p[0][1] + p[1][1] + p[2][1]) / 3, (p[0][2] + p[1][2] + p[2][2]) / 3); }
}
// The triangles of the models (cutform.h). They are copied while a merged mesh is laid out, once for whatever has the same content; what the plan asks is made of them on a thread of its own, and kept.
// A cell is handed to the plan when all its meshes have theirs (Ready); a thing whose triangles could not be used goes by its cells, and the log says which (Feed)
struct Model { std::atomic<int> state{ 0 }; const CutForm* form = nullptr; std::vector<float> v; std::vector<UINT> t; std::vector<singles::Raw> raw; float mid[3] = {}, half[3] = {}; };   // state: 0 is being made, 1 there, 2 nothing to be used; raw: of a single reference, instead of v and t
static std::mutex modelLock; static std::condition_variable modelWake; static std::unordered_map<UINT64, std::unique_ptr<Model>> models; static std::deque<Model*> modelTodo; static std::atomic<long> modelsBad{ 0 }; static std::atomic<long long> modelTicks{ 0 };
static void ModelWork()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); for (;;) { Model* m; { std::unique_lock<std::mutex> l(modelLock); modelWake.wait(l, [] { return !modelTodo.empty(); }); m = modelTodo.front(); modelTodo.pop_front(); } LARGE_INTEGER a, b; QueryPerformanceCounter(&a);
        auto f = m->raw.empty() ? CutForm::Make(m->v.data(), m->v.size() / 3, m->t.data(), m->t.size() / 3, m->mid, m->half) : singles::Make(m->raw, m->mid, m->half); std::vector<singles::Raw>().swap(m->raw); const UINT64 key = f ? f->name : 0; m->form = CutForms::All().Keep(key, std::move(f)); std::vector<float>().swap(m->v); std::vector<UINT>().swap(m->t); if (!m->form) ++modelsBad; QueryPerformanceCounter(&b); modelTicks += b.QuadPart - a.QuadPart; m->state = m->form ? 1 : 2; }
}
static void ModelThread() { static bool runs = false; if (!runs) { runs = true; std::thread(ModelWork).detach(); } modelWake.notify_one(); }   // under modelLock: something is to be made
static Model* Take(const unsigned char* v, UINT stride, UINT verts, const unsigned short* idx, const SrcShape& s, const float* mid, const float* half)   // on the thread that lays the mesh out. All that is read of the game's memory is read before a lock is taken: a read that fails ends in Lay
{
    UINT64 h = CutForm::Mix(verts, mid, 12); h = CutForm::Mix(h, half, 12); for (UINT i = 0; i < verts; ++i) h = CutForm::Mix(h, v + (size_t)i * stride, 6); for (int l = 0; l < 3; ++l) if (s.tris[l] && s.tris[l] <= 200000) h = CutForm::Mix(h, idx + s.first[l], (size_t)s.tris[l] * 6);
    { std::lock_guard<std::mutex> l(modelLock); const auto e = models.find(h); if (e != models.end()) return e->second.get(); }
    auto m = std::make_unique<Model>(); memcpy(m->mid, mid, 12); memcpy(m->half, half, 12); m->v.resize((size_t)verts * 3); for (UINT i = 0; i < verts; ++i) for (int k = 0; k < 3; ++k) m->v[i * 3 + k] = Half(v, stride, i, k); for (int l = 0; l < 3; ++l) if (s.tris[l] && s.tris[l] <= 200000) m->t.insert(m->t.end(), idx + s.first[l], idx + s.first[l] + (size_t)s.tris[l] * 3);
    std::lock_guard<std::mutex> l(modelLock); auto& e = models[h]; if (!e) { e = std::move(m); modelTodo.push_back(e.get()); ModelThread(); } return e.get();
}
static CutShape ShapeOf(const Mesh& m, size_t i) { const UINT k = m.shapeOf[i]; const Model* const q = k < m.model.size() ? m.model[k] : nullptr; return q && q->state == 1 ? CutShape::Of(q->form) : m.shapes[k]; }
static bool Ready(const std::vector<Mesh*>& v) { for (const Mesh* m : v) for (const Model* q : m->model) if (q && !q->state) return false; return true; }
static int Lay(char* extra, UINT64 desc, bool instanced, Mesh* m, std::vector<UINT>& first)   // 1, or below 0: not understood
{
    __try {
        const SrcEntry* const table = At<const SrcEntry*>(extra, 0x40); const UINT room = At<UINT>(extra, 0x24), shapes = At<UINT>(extra, 0x88); const SrcShape* const shape = At<const SrcShape*>(extra, 0x78); if (!table || !shape || room > (1u << 20) || shapes > 65535) return -1;
        const UINT64 precision = desc & 0x40100000000000ull; const UINT stride = (UINT)(desc << 2 & 0x3c) - (precision == 0x40100000000000ull || (instanced && !precision) ? 8 : 0); if (stride < 8) return -2;
        const UINT align = instanced ? reinterpret_cast<UINT (*)(void*)>(Exe() + 0x2845600)(extra) : 1; if (!align || align > 65536) return -3;
        first.assign(shapes, ~0u); int ok = 1;
        for (int level = 0; level < 3 && ok > 0; ++level) for (UINT i = 0; i < room && ok > 0; ++i) {
            const SrcEntry& e = table[i]; if (!e.next) continue; if (e.value >= shapes || !e.streams) { ok = -4; break; } const SrcShape& s = shape[e.value]; const UINT tris = s.tris[level]; if (!tris) continue; const UINT copies = At<UINT>(s.elements, 0x10); const char* const el = At<const char*>(s.elements, 0);
            if (!copies) continue; if (!el || copies > 65535 || tris > 200000) { ok = -5; break; }
            if (first[e.value] == ~0u) {
                first[e.value] = (UINT)m->box.size(); float mid[3], half[3]; if (s.verts > 65536) { ok = -6; break; } if (!LocalBox(e.streams[0], stride, s.verts, mid, half)) { ok = -6; break; } CutShape c = {}; for (int l = 0; l < 3; ++l) if (s.tris[l] && s.tris[l] <= 200000) Fill(e.streams[0], stride, s.verts, reinterpret_cast<const unsigned short*>(e.streams[1]) + s.first[l], s.tris[l], mid, half, c); m->shapes.push_back(c); m->model.push_back(Take(e.streams[0], stride, s.verts, reinterpret_cast<const unsigned short*>(e.streams[1]), s, mid, half));
                for (UINT j = 0; j < copies; ++j) { const float* x = reinterpret_cast<const float*>(el + (size_t)j * 0x60); CutObj b = {}; const float sc = x[15]; for (int k = 0; k < 3; ++k) { b.mid[k] = (x[k] * mid[0] + x[4 + k] * mid[1] + x[8 + k] * mid[2]) * sc + x[12 + k]; for (int a = 0; a < 3; ++a) b.axis[a][k] = x[a * 4 + k]; b.half[k] = half[k] * fabsf(sc); } b.flags = kCutMerged; m->box.push_back(b); m->tris.push_back(tris); m->shapeOf.push_back((UINT)m->shapes.size() - 1); m->place.insert(m->place.end(), x + 12, x + 16); }
            }
            const UINT padded = ((tris - 1) / align + 1) * align; for (UINT j = 0; j < copies; ++j) { m->runs.push_back({ tris, first[e.value] + j }); if (padded > tris) m->runs.push_back({ padded - tris, ~0u }); m->total += padded; } m->level[level] += padded * copies;
        }
        return ok < 0 ? ok : m->box.empty() ? -7 : 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -9; }
}
static int Centre(char* shape, Mesh* m, int got) { __try { const float* c = &At<float>(shape, 0x60); memcpy(m->centre, c, 12); for (CutObj& b : m->box) for (int k = 0; k < 3; ++k) b.mid[k] -= c[k]; return got > 0 && At<UINT>(shape, 0x160) != m->total ? -8 : got; } __except (EXCEPTION_EXECUTE_HANDLER) { return -10; } }   // the mesh's own space begins at the middle of all its copies
static void Queue(Mesh* m) { if (!m->queued) { m->queued = true; waiting.push_back(m); } }
static void Unplace(Mesh& m) { if (!m.placed) return; for (unsigned short n : m.number) FreeNumber(n); m.number.clear(); m.placed = false; if (m.slot) { slots[m.slot].value = 0; Show(m.slot, nullptr); } }
static void LeaveUnit(Mesh& m);
static void Forget(Mesh* m) { Unplace(*m); LeaveUnit(*m); if (m->queued) for (size_t i = 0; i < waiting.size(); ++i) if (waiting[i] == m) { waiting[i] = waiting.back(); waiting.pop_back(); break; } if (m->at >= 0) { all[m->at] = all.back(); all[m->at]->at = m->at; all.pop_back(); } if (m->slot) slots[m->slot].mesh = nullptr; }
static void Laid(char* shape, bool instanced, UINT64 desc, long long ticks, std::unique_ptr<Mesh> m, int got)
{
    got = Centre(shape, m.get(), got); LARGE_INTEGER t; QueryPerformanceCounter(&t); layTicks += t.QuadPart - ticks;
    if (got <= 0) { ++laidBad; static std::atomic<int> said{ 0 }; if (said++ < 12) Log("cut objects: a merged mesh was not understood (%d, %s, %zu copies, %u triangles against the mesh's %u, layout %016llx)", got, instanced ? "instanced" : "plain", m->box.size(), m->total, At<UINT>(shape, 0x160), desc); return; }
    ++laid[instanced]; m->geo = shape; m->instanced = instanced; Hold h; m->id = ++meshIds; Mesh* const p = m.get(); auto& at = meshes[shape]; if (at) Forget(at.get()); at = std::move(m); p->at = (int)all.size(); all.push_back(p); Queue(p);
}
using LayFn = void (__fastcall*)(void* extra, void* shape, void* fade); static LayFn wasInstanced = nullptr, wasPlain = nullptr;
template <bool kInstanced> static void __fastcall LayHook(void* extra, void* shape, void* fade)   // on whichever thread loads
{
    LARGE_INTEGER a, b; QueryPerformanceCounter(&a); auto m = std::make_unique<Mesh>(); std::vector<UINT> first; const UINT64 desc = At<UINT64>(shape, 0x150); const int got = Lay(static_cast<char*>(extra), desc, kInstanced, m.get(), first); QueryPerformanceCounter(&b); layTicks += b.QuadPart - a.QuadPart;
    (kInstanced ? wasInstanced : wasPlain)(extra, shape, fade); QueryPerformanceCounter(&a); Laid(static_cast<char*>(shape), kInstanced, desc, a.QuadPart, std::move(m), got);
}

// ---- references ----
static bool RefRead(const char* geo, char** ref, const char** root)   // as TESObjectREFR::FindReferenceFor3D: the first node upwards that has one
{
    __try { for (const char* n = geo; n; n = *reinterpret_cast<const char* const*>(n + 0x28)) if (*reinterpret_cast<const UINT64*>(n + 0x108) >> 14 & 1) if (char* r = *reinterpret_cast<char* const*>(n + 0x110)) { *ref = r; *root = n; return true; } } __except (EXCEPTION_EXECUTE_HANDLER) {} return false;
}
static bool ModelOf(char* base, char* out, size_t room)   // the base form's model: where it is depends on the form's kind, so its look decides
{
    __try { for (size_t o = 0x70; o < 0xd0; o += 8) { const char* const e = At<const char*>(base, o); if (!e || (size_t)e < 0x10000 || (size_t)e & 7 || (size_t)e >> 47) continue; MEMORY_BASIC_INFORMATION mi; if (!VirtualQuery(e, &mi, sizeof mi) || mi.State != MEM_COMMIT || !(mi.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_WRITECOPY))) continue;
        const char* s = e + 0x18; size_t n = 0; for (; n < 200 && s[n] >= 32 && s[n] < 127; ++n) {} if (n < 5 || s[n] || _stricmp(s + n - 4, ".nif")) continue; if (n >= room) s += n - room + 1; strncpy_s(out, room, s, _TRUNCATE); return true; } } __except (EXCEPTION_EXECUTE_HANDLER) {} out[0] = 0; return false;
}
static bool Has(const char* s, const char* w) { const size_t n = strlen(w); for (; *s; ++s) if (!_strnicmp(s, w, n)) return true; return false; }
static unsigned short FlagsOf(UINT type, const char* model)
{
    unsigned short f = 0; switch (type) { case 0x20: f = kCutMoves; break; case 0x22: f = kCutLight; break; case 0x1d: case 0x1e: case 0x21: case 0x23: case 0x2b: case 0x2c: case 0x2d: case 0x2e: case 0x2f: case 0x30: case 0x32: case 0x33: case 0x34: f = kCutNever | kCutMoves; break; case 0x35: f = kCutNever; break;   /* a hanging wire: known by a ball round it only */ default: break; }
    if (CutRides(type)) f |= kCutRides; if (!model) return f; if (!_strnicmp(model, "Landscape\\", 10)) f |= kCutLandscape; if (Has(model, "scaff") || Has(model, "fireesc")) f |= kCutFrame; else if (CutIsBuilding(model)) f |= kCutBuilding; if (CutHangs(model)) f |= kCutNoCollision; f |= CutNature(model); if (!_strnicmp(model, "Water\\", 6)) f |= kCutNever; for (const char* w : { "effects\\", "fxfog", "fxmist", "marker", "skybox", "sky\\", "cloud" }) if (Has(model, w)) f |= kCutNever; return f;
}
static UINT childMoved = 0;   // looks at a loose thing that was drawn elsewhere than its root says
static bool RefBox(const char* ref, const char* root, CutObj& b, CutObjInfo& n)
{
    __try {
        char* const base = *reinterpret_cast<char* const*>(ref + 0xe0); const float* x = reinterpret_cast<const float*>(root + 0x70); b.ref = *reinterpret_cast<const UINT*>(ref + 0x14); b.base = base ? At<UINT>(base, 0x14) : 0; n.baseType = base ? (unsigned char)base[0x1a] : 0;
        const short* o = base ? &At<short>(base, 0x20) : nullptr; float mid[3], half[3]; bool have = o != nullptr; if (have) for (int k = 0; k < 3; ++k) { mid[k] = (o[k] + o[3 + k]) / 2.f; half[k] = (o[3 + k] - o[k]) / 2.f; have = have && half[k] >= 0; } have = have && half[0] + half[1] + half[2] > 0;
        const float s = x[15]; for (int k = 0; k < 3; ++k) { b.mid[k] = have ? (x[k] * mid[0] + x[4 + k] * mid[1] + x[8 + k] * mid[2]) * s + x[12 + k] : *reinterpret_cast<const float*>(root + 0xb0 + 4 * k); for (int a = 0; a < 3; ++a) b.axis[a][k] = have ? x[a * 4 + k] : a == k ? 1.f : 0.f; b.half[k] = have ? half[k] * s : *reinterpret_cast<const float*>(root + 0xbc) * 0.577f; }
        if (have && CutRides(n.baseType)) { const float* w = reinterpret_cast<const float*>(root + 0xb0); const float dx = w[0] - b.mid[0], dy = w[1] - b.mid[1], dz = w[2] - b.mid[2], far_ = 8 + 0.25f * w[3]; if (w[3] > 0 && w[3] < 1000 && dx * dx + dy * dy + dz * dz > far_ * far_) { memcpy(b.mid, w, 12); ++childMoved; } }   // what moves is a node below the root in some of them: where it is drawn counts
        for (int k = 0; k < 3; ++k) if (!(fabsf(b.mid[k]) < 1e6f && b.half[k] < 1e5f)) return false; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Single references are handed to the plan by the square of 2,048 units they stood in when they were first drawn.
struct Tile { UINT id = 0, change = 1, sent = 0; double since = 0, sentAt = 0, hold = 0; std::vector<unsigned short> number; }; static std::unordered_map<UINT64, std::unique_ptr<Tile>> tiles; static UINT tileIds = 0; static std::vector<UINT> goneIds;   // goneIds: what the plan is to forget
static std::atomic<bool> leave{ false };   // something is to be forgotten: also while nobody asks for objects
static void Touch(Tile& t) { ++t.change; t.since = NowMs(); }
static void JoinTile(Ref& r, const CutObj& b) { auto& t = tiles[(UINT64)(UINT)(int)floorf(b.mid[0] / 2048) << 32 | (UINT)(int)floorf(b.mid[1] / 2048)]; if (!t) { t = std::make_unique<Tile>(); t->id = 0x80000000u | ++tileIds; } r.tile = t.get(); memcpy(r.told, b.mid, 12); t->number.push_back(r.number); Touch(*t); t->hold = t->since + 1500; }   // hold: until then it waits for the triangles of what came last
static void LeaveTile(Ref& r) { if (!r.tile) return; auto& n = r.tile->number; for (size_t i = 0; i < n.size(); ++i) if (n[i] == r.number) { n[i] = n.back(); n.pop_back(); break; } if (n.empty()) leave = true; Touch(*r.tile); r.tile = nullptr; }

// ---- the slots of what is drawn ----
static std::unordered_map<const void*, UINT> viewSlot;   // by view: the slot of the merge instanced mesh it belongs to
static void ViewsRaw(const char* geo, const void** out) { out[0] = out[1] = nullptr; __try { char* const b = *reinterpret_cast<char* const*>(geo + 0x170), *const t = *reinterpret_cast<char* const*>(geo + 0x178); if (b) out[0] = At<const void*>(b, 8); if (t) out[1] = At<const void*>(t, 0x18); } __except (EXCEPTION_EXECUTE_HANDLER) {} }   // its copies' transforms, and a texture
static void AskFor(Ref& r, const char* geo, double wait); static void AskNot(const Ref* r); static bool Knows(const Ref& r, const void* geo);   // singles.inl
static std::vector<UINT> looseSlots;   // the slots of loose things: where those are is looked at more often, they are pushed, shot and dropped
static UINT SlotFor(const char* geo)   // under Hold
{
    auto it = slotOf.find(geo); if (it != slotOf.end()) return it->second; UINT s; if (!slotFree.empty() && (UINT)(g_presentIndex - slotFree.front().second) > 8) { s = slotFree.front().first; slotFree.pop_front(); } else if (slotTop < kSlots) s = slotTop++; else { ++noRoom; return 0; }
    Slot& k = slots[s]; k.geo = geo; k.ref = nullptr; k.mesh = nullptr; k.value = 0; k.drawn = 0; slotOf[geo] = s; auto m = meshes.find(geo); if (m != meshes.end()) { k.mesh = m->second.get(); k.mesh->slot = s; if (k.mesh->instanced) { ViewsRaw(geo, k.mesh->view); for (const void* v : k.mesh->view) if (v) viewSlot[v] = s; } Hand(*k.mesh); return s; }
    char* ref = nullptr; const char* root = nullptr; if (!RefRead(geo, &ref, &root)) return s; auto& r = refs[ref]; if (!r) { r = std::make_unique<Ref>(); r->key = ref; CutObj b = {}; CutObjInfo n = {}; if (RefBox(ref, root, b, n)) { r->number = NewNumber(); r->form_ = b.ref; r->base = b.base; r->type = n.baseType; r->root = root; if (r->number) { char* const base = At<char*>(ref, 0xe0); if (base) ModelOf(base, n.model, sizeof n.model); b.flags = FlagsOf(n.baseType, n.model); b.mesh = 0x80000000u | r->number; obj[r->number] = b; shapeAt[r->number] = CutShape::Full(); info[r->number] = n; Never(r->number); if (!(b.flags & kCutNever) || b.flags & kCutRides) JoinTile(*r, b); AskFor(*r, geo, 0); } } }
    else if (!Knows(*r, geo)) AskFor(*r, geo, 100);   // one more shape of it
    ++r->users; k.ref = r.get(); k.value = r->number; if (!k.loose && r->number && obj[r->number].flags & kCutRides) { k.loose = true; looseSlots.push_back(s); } return s;
}
static Slot* SlotOfView(const void* view) { if (!view) return nullptr; Look l; const auto i = viewSlot.find(view); return i != viewSlot.end() && slots[i->second].mesh ? &slots[i->second] : nullptr; }
using BlockFn = void* (__fastcall*)(void* shader, void** ask); static BlockFn wasBlock = nullptr;
static void* __fastcall BlockHook(void* shader, void** ask)
{
    void* const block = wasBlock(shader, ask); const char* const geo = static_cast<const char*>(ask[0]); if (!block || !geo) return block; UINT s = 0; { Look l; auto it = slotOf.find(geo); if (it != slotOf.end()) s = it->second; } if (!s) { Hold h; s = SlotFor(geo); }
    At<UINT>(block, 0x84) = kTag | s; return block;
}
// Draws that are not packets go through RenderPassImmediately (exe+0x287f770, +0x287f8d0), whose pass names the shape (+0x18).
static thread_local const char* t_geo = nullptr; using PassFn = UINT64 (__fastcall*)(void* pass, UINT64 a, UINT64 b, UINT64 c); static PassFn wasPass = nullptr, wasSame = nullptr;
template <bool kSame> static UINT64 __fastcall PassHook(void* pass, UINT64 a, UINT64 b, UINT64 c) { const char* const was = t_geo; t_geo = At<const char*>(pass, 0x18); const UINT64 r = (kSame ? wasSame : wasPass)(pass, a, b, c); t_geo = was; return r; }
// ... and the game's own pass for depth alone, which comes first, through exe+0x1d1b730 (solid) and +0x1d1bb00 (with holes), each called from two places: a record of the shape's buffers and of where its place in the
// world stands, which is in the shape itself (+0x70). Merge instanced meshes are drawn there in line; they are known by the views of their buffers. All passes have to leave out the same.
using PreFn = UINT64 (__fastcall*)(void* state, void* draw, void* a, void* b, void* c, void* d); static PreFn wasPre[2] = {};
static const char* ShapeOf(void* draw) { __try { const char* const geo = At<const char*>(draw, 8) - 0x70; return *reinterpret_cast<const void* const*>(geo + 0x148) == At<const void*>(draw, 0) ? geo : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
template <int kHoles> static UINT64 __fastcall PreHook(void* state, void* draw, void* a, void* b, void* c, void* d) { t_geo = ShapeOf(draw); const UINT64 r = wasPre[kHoles](state, draw, a, b, c, d); t_geo = nullptr; return r; }
static std::atomic<UINT> changes{ 1 };   // counts shapes that went: what a thread remembers of slots is old then
static Slot* SlotNow()   // of the shape this thread is drawing by plain calls
{
    const char* const geo = t_geo; if (!geo) return nullptr; struct Seen { const char* geo; UINT slot, at; }; static thread_local Seen* seen = nullptr;   /* 8,192 places, only for a thread that draws */ if (!seen && !(seen = static_cast<Seen*>(calloc(8192, sizeof(Seen))))) return nullptr; const UINT now = changes.load(std::memory_order_acquire); Seen& e = seen[(UINT)((UINT)((size_t)geo >> 4) * 2654435761u) >> 19]; if (e.geo == geo && e.at == now) return &slots[e.slot];
    UINT s = 0; { Look l; auto it = slotOf.find(geo); if (it != slotOf.end()) s = it->second; } if (!s) { Hold h; s = SlotFor(geo); } if (!s) return nullptr; e.geo = geo; e.slot = s; e.at = now; return &slots[s];
}
static void Gone(const void* geo)   // a shape is being destroyed: any thread
{
    if (state != 1) return; { Look l; if (slotOf.find(geo) == slotOf.end() && meshes.find(geo) == meshes.end()) return; } Hold h; ++changes;
    auto s = slotOf.find(geo); if (s != slotOf.end()) { Slot& k = slots[s->second]; if (k.mesh) { for (const void* v : k.mesh->view) { const auto i = v ? viewSlot.find(v) : viewSlot.end(); if (i != viewSlot.end() && i->second == s->second) viewSlot.erase(i); } k.mesh->slot = 0; } if (k.ref && --k.ref->users == 0) { AskNot(k.ref); LeaveTile(*k.ref); FreeNumber(k.ref->number); refs.erase(k.ref->key); } k.ref = nullptr; k.mesh = nullptr; k.geo = nullptr; k.value = 0; slotFree.push_back({ s->second, (UINT)g_presentIndex }); slotOf.erase(s); }
    auto m = meshes.find(geo); if (m != meshes.end()) { Forget(m->second.get()); meshes.erase(m); }
}

// ---- the cells of the game, and whose the copies in their merged meshes are ----
static int Cells(char** out, int most) { int n = 0; __try { char* tes = static_cast<char*>(Global(0x5aa4288)); if (!tes) return 0; if (char* in = At<char*>(tes, 0x58)) { out[0] = in; return 1; } char* const g_ = At<char*>(tes, 0x18); if (!g_) return 0; const int len = At<int>(g_, 0x10); char** c = At<char**>(g_, 0x18); if (len < 1 || len > 32 || !c) return 0; for (int i = 0; i < len * len && n < most; ++i) if (c[i]) out[n++] = c[i]; } __except (EXCEPTION_EXECUTE_HANDLER) { n = 0; } return n; }
static bool Inside() { __try { char* const tes = static_cast<char*>(Global(0x5aa4288)); return tes && At<char*>(tes, 0x58); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static UINT FormOf(const char* form) { __try { return At<UINT>(const_cast<char*>(form), 0x14); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static UINT moved = 0;   // boxes that followed something
struct CutLand { int x = 0, y = 0; float h[33][33]; };   // the landscape under a cell: its place in cells of 4096 units, heights 128 units apart ([north][east])
static std::unordered_map<UINT, objsrc::Wire> wireEnd; static std::atomic<UINT> wireChange{ 0 };   // by reference: where hanging wires are fastened, of every cell read so far
struct Unit { UINT id = 0, form = 0, change = 1, sent = 0; char* cell = nullptr; std::vector<Mesh*> meshes; float lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f }; double since = 0, born = 0; bool near_ = false, read = false, hasLand = false; CutLand land; std::shared_ptr<const objsrc::Cell> source; };   // change: counts what happened to it; sent: up to where the plan knows it; read: its source was asked for
static std::vector<std::unique_ptr<Unit>> units; static UINT unitIds = 0; static std::unordered_map<const void*, Unit*> nodeUnit;   // nodeUnit: the game's node of a cell
static std::atomic<bool> wanted{ false };   // "classic cut 5" is on: read the files, feed the plan
static void (*cellIn)(UINT id, std::vector<int>&& number, std::vector<CutObj>&& box, std::vector<CutShape>&& shape, std::vector<UINT>&& part, std::vector<UINT>&& life, const CutLand* land) = nullptr; static void (*cellOut)(UINT id) = nullptr;   // the plan's (objplan.h), on the thread below
static void Touch(Unit& u) { ++u.change; u.since = NowMs(); }
static void LeaveUnit(Mesh& m) { if (!m.unit) return; auto& l = m.unit->meshes; for (size_t i = 0; i < l.size(); ++i) if (l[i] == &m) { l[i] = l.back(); l.pop_back(); break; } Touch(*m.unit); m.unit = nullptr; m.whose.clear(); }
static void Whose(Mesh& m, size_t i, unsigned short n)   // writes down whose the copy with this number is
{
    if (m.whose.empty() || m.whose[i] < 0 || !m.unit || !m.unit->source) return; const objsrc::Part& p = m.unit->source->part[m.whose[i]]; CutObj& o = obj[n]; o.ref = p.ref; o.base = p.base; o.flags = (unsigned short)(kCutMerged | (FlagsOf(p.type, p.model) & (kCutLandscape | kCutFrame | kCutBuilding | kCutNever | kCutNoCollision | kCutLeaf | kCutRock | kCutHangs))); Never(n); info[n].baseType = p.type; strncpy_s(info[n].model, p.model, _TRUNCATE);
}
static bool Holds(char* cell, const void* node) { __try { void* const* const d = At<void* const*>(cell, 0xd0); return d && d[0x1c0 / 8] == node; } __except (EXCEPTION_EXECUTE_HANDLER) {} return false; }   // the cell's loaded data (+0xd0) names its node (+0x1c0)
static const void* Up(const void* n) { __try { return *reinterpret_cast<const void* const*>(static_cast<const char*>(n) + 0x28); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
static Unit* UnitOf(const void* geo) { const void* n = Up(geo); for (int i = 0; n && i < 8; ++i, n = Up(n)) { const auto k = nodeUnit.find(n); if (k != nodeUnit.end()) return k->second; for (auto& u : units) if (Holds(u->cell, n)) { nodeUnit[n] = u.get(); return u.get(); } } return nullptr; }

static bool Unread(const Tile& t);   // singles.inl
// The thread that reads the files and feeds the plan.
static objsrc::Files files; static std::vector<std::pair<std::string, UINT>> fileNames; static std::atomic<int> filesState{ 0 }; static double filesMs = 0, cellMs = 0, cellMost = 0, matchMs = 0; static long cellsRead = 0, partsRead = 0, sentN = 0; static std::atomic<long> foundN{ 0 }, nobodyN{ 0 };   // filesState: 1 names known, 2 read
static int FileList(char names[][264], UINT* prefix, int most)   // the plugins in their load order, from the game (exe+0x58cf080: list +0xfb0, those in use +0xfc0 and, small ones, +0xfd8)
{
    int n = 0; __try { char* const data = static_cast<char*>(Global(0x58cf080)); if (!data) return 0; struct Item { char* file; Item* next; }; char** const big = At<char**>(data, 0xfc0), ** const small_ = At<char**>(data, 0xfd8); const UINT bigs = At<UINT>(data, 0xfd0), smalls = At<UINT>(data, 0xfe8); if (bigs > 256 || smalls > 4096) return 0;
        for (Item* i = reinterpret_cast<Item*>(data + 0xfb0); i && n < most; i = i->next) { if (!i->file) continue; UINT p = ~0u; for (UINT k = 0; k < bigs && p == ~0u; ++k) if (big[k] == i->file) p = k << 24; for (UINT k = 0; k < smalls && p == ~0u; ++k) if (small_[k] == i->file) p = 0xfe000000u | k << 12; if (p == ~0u) continue; strncpy_s(names[n], 264, i->file + 0x70, _TRUNCATE); prefix[n++] = p; } } __except (EXCEPTION_EXECUTE_HANDLER) {} return n;
}
static bool FileAdd(const char* name, UINT prefix, const unsigned char* p, size_t n) { __try { return files.Add(name, prefix, prefix >> 24 == 0xfe, p, n); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static bool CellRead(UINT form, objsrc::Cell& out) { __try { return files.Read(form, out); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static void FilesRead()
{
    const double t = NowMs(); char dir[MAX_PATH]; GetModuleFileNameA(nullptr, dir, MAX_PATH); if (char* s = strrchr(dir, '\\')) s[1] = 0; int ok = 0; UINT64 bytes = 0;
    for (auto& f : fileNames) {   // read-only, shared with everybody; the mapping stays, what is not looked at never comes into memory
        const HANDLE h = CreateFileA((std::string(dir) + "Data\\" + f.first).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr); if (h == INVALID_HANDLE_VALUE) { Log("cut objects: %s cannot be opened: its copies stay without a reference", f.first.c_str()); continue; }
        LARGE_INTEGER n = {}; GetFileSizeEx(h, &n); const HANDLE m = n.QuadPart ? CreateFileMappingA(h, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr; const void* const p = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : nullptr; if (m) CloseHandle(m); CloseHandle(h); if (p && FileAdd(f.first.c_str(), f.second, static_cast<const unsigned char*>(p), (size_t)n.QuadPart)) { ++ok; bytes += n.QuadPart; } else Log("cut objects: %s cannot be read: its copies stay without a reference", f.first.c_str()); }
    filesMs = NowMs() - t; size_t own = files.bases.size() * (sizeof(objsrc::Files::Base) + 32) + files.cells.size() * 72; for (auto& b : files.bases) own += b.second.parts.capacity() * sizeof(objsrc::Files::Of); Log("cut objects: %d of %zu files of the load order read (%.0f MB on disk) in %.0f ms: %zu base forms, %zu cells, %d packed records left out; %.1f MB of memory", ok, fileNames.size(), bytes / 1048576.0, filesMs, files.bases.size(), files.cells.size(), files.packed, own / 1048576.0);
}
static CutShape Leaves(const CutShape& s, bool leaf)   // of a tree in a merged mesh: whether this part of it is drawn with holes (its crown) or not (its wood). Made once for each form
{
    if (!s.form || s.form->told) return s; const UINT64 key = CutForm::Mix(s.form->name, leaf ? "leaf" : "bark", 4) | 1; const CutForm* f = CutForms::All().Find(key); if (!f) f = CutForms::All().Keep(key, s.form->Told(leaf)); return CutShape::Of(f);
}
static bool Feed(UINT id, UINT form, UINT change_, bool read)   // one cell: whose its copies are, then to the plan. False: come again
{
    if (!read) { auto c = std::make_shared<objsrc::Cell>(); const double t = NowMs(); CellRead(form, *c); const double ms = NowMs() - t; cellMs += ms; cellMost = (std::max)(cellMost, ms); ++cellsRead; partsRead += (long)c->part.size(); Hold h; for (const auto& w : c->wire) wireEnd[w.ref] = w; if (!c->wire.empty()) ++wireChange; for (auto& u : units) if (u->id == id) { u->source = c; u->read = true; } }
    struct Missing { const void* geo; UINT mesh; size_t first, count; }; std::vector<Missing> missing; std::vector<int> number; std::vector<CutObj> box; std::vector<CutShape> shape; std::vector<UINT> part, life; std::vector<char> leaf; std::shared_ptr<const objsrc::Cell> source; CutLand land; bool hasLand = false;
    { Look l; Unit* u = nullptr; for (auto& e : units) if (e->id == id) u = e.get(); if (!u || u->change != change_ || !u->near_) return false; source = u->source; if ((hasLand = u->hasLand) == true) land = u->land; size_t all_ = 0; for (Mesh* m : u->meshes) all_ += m->number.size(); number.reserve(all_); box.reserve(all_); shape.reserve(all_);
        for (Mesh* m : u->meshes) if (m->placed) { if (m->whose.empty() && source) missing.push_back({ m->geo, m->id, number.size(), m->number.size() }); for (size_t i = 0; i < m->number.size(); ++i) { const unsigned short n = m->number[i]; number.push_back(n); box.push_back(obj[n]); shape.push_back(ShapeOf(*m, i)); leaf.push_back(m->leaf); life.push_back(lifeOf[n]); part.push_back(source && !m->whose.empty() && m->whose[i] >= 0 ? source->part[m->whose[i]].part : 0); } } }
    if (!missing.empty()) { const double t = NowMs(); const objsrc::Finder find(source->part); std::vector<int> got(number.size(), -1); for (const Missing& m : missing) for (size_t i = m.first; i < m.first + m.count; ++i) { if (!number[i]) continue; const CutObj& o = box[i]; ++((got[i] = find.Find(o.mid, o.axis, o.half)) >= 0 ? foundN : nobodyN); } matchMs += NowMs() - t;
        for (const Missing& m : missing) { Hold h; const auto e = meshes.find(m.geo); if (e == meshes.end() || e->second->id != m.mesh || !e->second->placed || !e->second->unit || e->second->unit->source != source || e->second->number.size() != m.count) continue; Mesh& q = *e->second; q.whose.assign(got.begin() + m.first, got.begin() + m.first + m.count); for (size_t i = 0; i < m.count; ++i) if (const unsigned short n = q.number[i]) { Whose(q, i, n); box[m.first + i] = obj[n]; if (q.whose[i] >= 0) part[m.first + i] = source->part[q.whose[i]].part; } } }
    { Hold h; bool here = false; for (auto& u : units) if (u->id == id && u->near_) { u->sent = change_; here = true; } if (!here) return false; } size_t k = 0; for (size_t i = 0; i < number.size(); ++i) if (number[i] && !(box[i].flags & kCutNever)) { number[k] = number[i]; box[k] = box[i]; part[k] = part[i]; life[k] = life[i]; shape[k] = box[i].flags & kCutLeaf ? Leaves(shape[i], leaf[i] != 0) : shape[i]; ++k; } {   // whose triangles could not be used: once for each model
        static std::unordered_map<std::string, int> said; Look l; for (size_t i = 0; i < k; ++i) if (!shape[i].form && box[i].flags & kCutMerged && said.size() < 60 && !said[info[number[i]].model]++) Log("cut objects: no triangles of %s (ref %x, %u triangles, half %.1f %.1f %.1f): it goes by its cells", info[number[i]].model[0] ? info[number[i]].model : "a copy that is nobody's", box[i].ref, info[number[i]].triangles, box[i].half[0], box[i].half[1], box[i].half[2]); }
    number.resize(k); part.resize(k); life.resize(k); box.resize(k); shape.resize(k); ++sentN; if (cellIn) cellIn(id, std::move(number), std::move(box), std::move(shape), std::move(part), std::move(life), hasLand ? &land : nullptr); return true;
}
static void Work()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); for (;; Sleep(30)) {
        if (!wanted) { if (filesState == 2 && leave.exchange(false)) { std::vector<UINT> out; { Hold h; out.swap(goneIds); for (auto i = tiles.begin(); i != tiles.end();) { if (!i->second->number.empty()) { ++i; continue; } if (i->second->sent) out.push_back(i->second->id); i = tiles.erase(i); } } if (cellOut) for (UINT id : out) cellOut(id); } continue; }   // (numbers are given again: the plan must not keep old ones)
        if (filesState < 2) { if (filesState == 1) { FilesRead(); filesState = 2; } continue; }
        std::vector<UINT> out; struct Todo { UINT id, form, change; bool read; }; std::vector<Todo> todo; struct Things { UINT id; std::vector<int> number; std::vector<CutObj> box; std::vector<CutShape> shape; std::vector<UINT> life; }; std::vector<Things> things; const double t = NowMs();
        { Hold h; out.swap(goneIds); for (auto& u : units) if (u->near_ && u->change != u->sent && t - u->since > 250 && (u->hasLand || t - u->born > 1500) && Ready(u->meshes)) todo.push_back({ u->id, u->form, u->change, u->read });
            for (auto i = tiles.begin(); i != tiles.end();) { Tile& e = *i->second; if (e.number.empty()) { if (e.sent) out.push_back(e.id); i = tiles.erase(i); continue; } if (e.change != e.sent && t - e.sentAt > 1000 && (t - e.since > 250 || !e.sent) && (t > e.hold || !Unread(e))) { Things q; q.id = e.id; for (unsigned short n : e.number) { q.number.push_back(n); q.box.push_back(obj[n]); q.shape.push_back(shapeAt[n]); q.life.push_back(lifeOf[n]); } e.sent = e.change; e.sentAt = t; things.push_back(std::move(q)); } ++i; } }
        if (cellOut) for (UINT id : out) cellOut(id); for (const Todo& e : todo) Feed(e.id, e.form, e.change, e.read); if (cellIn) for (Things& q : things) cellIn(q.id, std::move(q.number), std::move(q.box), std::move(q.shape), std::vector<UINT>(q.number.size(), 0u), std::move(q.life), nullptr); }
}

// The landscape under a cell of the open world: 33 x 33 heights 128 units apart ([north][east]), from the game's own (TESObjectLAND, cell +0x58; its loaded data +0x40: four quarters of 17 x 17 at +0x20, the cell's place at +0x6560, a base height at +0x6568)
static int landEdge = -1;   // 0: the rows of a quarter run east, 1: north; -1: not looked at yet. Neighbouring quarters share an edge, which tells
static bool LandOf(char* cell, int* cx, int* cy, float h[33][33])
{
    __try {
        char* const land = At<char*>(cell, 0x58); char* const d = land ? At<char*>(land, 0x40) : nullptr; if (!d) return false; *cx = At<int>(d, 0x6560); *cy = At<int>(d, 0x6564); const float base = At<float>(d, 0x6568); if (abs(*cx) > 256 || abs(*cy) > 256 || !(fabsf(base) < 1e6f)) return false; const float (*q)[289] = &At<float[289]>(d, 0x20);
        if (landEdge < 0) { float a = 0, b = 0; for (int i = 0; i < 17; ++i) { a += fabsf(q[0][i * 17 + 16] - q[1][i * 17]); b += fabsf(q[0][16 * 17 + i] - q[1][i]); } if (a == b) return false; landEdge = a < b ? 0 : 1; Log("cut objects: landscape: the quarters' edges differ by %.1f one way and %.1f the other", a, b); }
        for (int y = 0; y < 33; ++y) for (int x = 0; x < 33; ++x) { const int e = x > 16, n = y > 16, i = x - e * 16, k = y - n * 16; h[y][x] = base + q[n * 2 + e][landEdge ? i * 17 + k : k * 17 + i]; if (!(fabsf(h[y][x]) < 1e6f)) return false; } return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void LandCheck() { char* c[64]; const int n = Cells(c, 64); float p[8] = {}; ReadPlayerPlace(p); int have = 0; for (int i = 0; i < n; ++i) { int x, y; static float h[33][33]; if (!LandOf(c[i], &x, &y, h)) continue; ++have; const float u = p[4] / 128 - x * 32, v = p[5] / 128 - y * 32; if (u >= 0 && v >= 0 && u < 32 && v < 32) Log("cut objects: landscape: cell %d %d; under the player %.0f %.0f %.0f %.0f, his feet at %.0f", x, y, h[(int)v][(int)u], h[(int)v][(int)u + 1], h[(int)v + 1][(int)u], h[(int)v + 1][(int)u + 1], p[6]); } Log("cut objects: landscape of %d of %d cells", have, n); }

#include "classic/singles.inl"

// ---- every frame ----
static bool WorldOf(const char* geo, float* x)   // hung up in the world, and where
{
    __try { const char* const up = *reinterpret_cast<const char* const*>(geo + 0x28); if (!up || !*reinterpret_cast<const char* const*>(up + 0x28)) return false; memcpy(x, geo + 0x70, 64); return x[12] != 0 || x[13] != 0 || x[14] != 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void Place(Mesh& m, const float* x)   // under Hold
{
    m.number.assign(m.box.size(), 0); for (size_t i = 0; i < m.box.size(); ++i) { const CutObj& a = m.box[i]; CutObj b = a; for (int k = 0; k < 3; ++k) { b.mid[k] = (x[k] * a.mid[0] + x[4 + k] * a.mid[1] + x[8 + k] * a.mid[2]) * x[15] + x[12 + k]; for (int e = 0; e < 3; ++e) b.axis[e][k] = x[k] * a.axis[e][0] + x[4 + k] * a.axis[e][1] + x[8 + k] * a.axis[e][2]; b.half[k] = a.half[k] * x[15]; } b.mesh = m.id; if (!m.place.empty() && !m.moved) { float* const t = &m.place[i * 4]; float w[3]; const float l[3] = { t[0] - m.centre[0], t[1] - m.centre[1], t[2] - m.centre[2] }; for (int k = 0; k < 3; ++k) w[k] = (x[k] * l[0] + x[4 + k] * l[1] + x[8 + k] * l[2]) * x[15] + x[12 + k]; memcpy(t, w, 12); } const unsigned short n = NewNumber(); m.number[i] = n; if (n) { obj[n] = b; shapeAt[n] = m.shapes[m.shapeOf[i]]; info[n] = CutObjInfo(); info[n].triangles = m.tris[i]; Whose(m, i, n); } }
    { GeomRead g_; m.leaf = ReadGeometry(static_cast<const char*>(m.geo), &g_) && g_.alpha && g_.alphaFlags & 0x200; } m.placed = m.moved = true; if (m.unit) Touch(*m.unit);
}
static void Hang(Mesh& m)   // its place in the world, and a ball round all its copies
{
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f }; for (const CutObj& b : m.box) for (int k = 0; k < 3; ++k) { const float r = b.half[0] * fabsf(b.axis[0][k]) + b.half[1] * fabsf(b.axis[1][k]) + b.half[2] * fabsf(b.axis[2][k]); lo[k] = (std::min)(lo[k], b.mid[k] - r); hi[k] = (std::max)(hi[k], b.mid[k] + r); }
    const float c[3] = { (lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2 }; const float* x = m.world; for (int k = 0; k < 3; ++k) m.ball[k] = (x[k] * c[0] + x[4 + k] * c[1] + x[8 + k] * c[2]) * x[15] + x[12 + k]; m.ball[3] = sqrtf((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) + (hi[2] - lo[2]) * (hi[2] - lo[2])) / 2 * x[15]; m.hung = true;
}
static void CellsAre(char** now, const UINT* form, int n, bool in, const float* p, bool here);
static void Close(Unit& u)   // under Hold: the cell went, or the player went far from it
{
    for (Mesh* m : u.meshes) Unplace(*m); if (u.sent) { goneIds.push_back(u.id); u.sent = 0; leave = true; } u.near_ = false; Touch(u);
}
static void CellsNow(const float* p, bool here)   // under Hold
{
    char* now[64]; UINT form[64]; const int n = Cells(now, 64); const bool in = Inside(); for (int k = 0; k < n; ++k) form[k] = FormOf(now[k]); CellsAre(now, form, n, in, p, here);
}
static std::atomic<int> stat{ 0 }; static int dump = -1, goneList = -1, checkAt = -1, linkList = -1; static double statFrom = 0; static UINT64 statFrame = 0; static void Tell(); static void Dump(int n);
static void CellsAre(char** now, const UINT* form, int n, bool in, const float* p, bool here)
{
    for (size_t i = 0; i < units.size();) { Unit& u = *units[i]; bool is = false; for (int k = 0; k < n; ++k) is = is || (now[k] == u.cell && form[k] == u.form); if (is) { ++i; continue; }
        Close(u); for (Mesh* m : u.meshes) { m->unit = nullptr; m->whose.clear(); Queue(m); } for (auto e = nodeUnit.begin(); e != nodeUnit.end();) if (e->second == &u) e = nodeUnit.erase(e); else ++e; std::swap(units[i], units.back()); units.pop_back(); }
    for (int k = 0; k < n; ++k) { bool is = !form[k]; for (auto& u : units) is = is || u->cell == now[k]; if (is) continue; auto u = std::make_unique<Unit>(); u->id = ++unitIds; u->form = form[k]; u->cell = now[k]; u->since = u->born = NowMs(); units.push_back(std::move(u)); }
    for (auto& e : units) { Unit& u = *e; if (!u.hasLand && !in && u.near_) { static CutLand l; if (LandOf(u.cell, &l.x, &l.y, l.h)) { u.land = l; u.hasLand = true; Touch(u); } } if (u.meshes.empty()) continue; const float dx = (std::max)((std::max)(u.lo[0] - p[0], p[0] - u.hi[0]), 0.f), dy = (std::max)((std::max)(u.lo[1] - p[1], p[1] - u.hi[1]), 0.f), d = in ? 0 : here ? sqrtf(dx * dx + dy * dy) : 1e9f;
        if (!u.near_ && d < kNear) { u.near_ = true; u.born = NowMs(); Touch(u); for (Mesh* m : u.meshes) if (!m->placed) Queue(m); } else if (u.near_ && here && d > kFar) Close(u); }
}
static void Start()
{
    char e[8]; const bool said = GetEnvironmentVariableA("F4RHI_CUTOBJ", e, sizeof e) > 0; state = 0; if (said ? e[0] != '1' : !(f4opt::Env("F4RHI_CLASSIC", e, sizeof e) && atoi(e) > 0)) return; if (g.mode != 3) return;
    slots = new Slot[kSlots]; obj = static_cast<CutObj*>(VirtualAlloc(nullptr, sizeof(CutObj) * kMax, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)); info = static_cast<CutObjInfo*>(VirtualAlloc(nullptr, sizeof(CutObjInfo) * kMax, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)); shapeAt = static_cast<CutShape*>(VirtualAlloc(nullptr, sizeof(CutShape) * kMax, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)); if (!obj || !info || !shapeAt) return; state = 1;
    static const unsigned char first[] = { 0x48, 0x89, 0x5c, 0x24, 0x08 };
    const bool a = detour::Call("the layout of merged meshes", 0x36ce47, 0x28444a0, (void*)LayHook<true>, (void**)&wasInstanced), b = detour::Call("the layout of merged meshes, second kind", 0x36ce70, 0x2843460, (void*)LayHook<false>, (void**)&wasPlain), c = detour::Entry("a shape's block of draw commands", 0x28911f0, first, sizeof first, (void*)BlockHook, (void**)&wasBlock);
    static const unsigned char pass1[] = { 0x40, 0x56, 0x57, 0x41, 0x54 }, pass2[] = { 0x40, 0x57, 0x41, 0x54, 0x41, 0x57 }; const bool d = detour::Entry("a pass drawn at once", 0x287f770, pass1, sizeof pass1, (void*)PassHook<false>, (void**)&wasPass), e2 = detour::Entry("a pass drawn at once, same technique", 0x287f8d0, pass2, sizeof pass2, (void*)PassHook<true>, (void**)&wasSame);
    int pre = 0; for (size_t at : { 0x1d12b69, 0x1d12da9 }) pre += detour::Call("a shape drawn for depth alone", at, 0x1d1b730, (void*)PreHook<0>, (void**)&wasPre[0]); for (size_t at : { 0x1d12c95, 0x1d12ed3 }) pre += detour::Call("a shape with holes drawn for depth alone", at, 0x1d1bb00, (void*)PreHook<1>, (void**)&wasPre[1]);
    if (!c) state = 0; Log("cut objects: %s (merged %d %d, draws %d, plain draws %d %d, depth alone %d of 4)", state ? "on" : "off", a, b, c, d, e2, pre);
}
static bool rooms = true; static std::atomic<bool> forRooms{ false };   // rooms: inside, the things are wanted as well (roomthings.inl); forRooms: it is his that are handed in now
static void Again()   // under Hold: everything is handed in once more, as if it had just come
{
    CellsAre(nullptr, nullptr, 0, true, nullptr, false); for (auto& t : tiles) { Tile& e = *t.second; if (e.sent) { goneIds.push_back(e.id); leave = true; } e.sent = 0; e.sentAt = 0; ++e.change; e.since = NowMs(); }
}
static void Frame()   // main thread, every frame, before the world is drawn
{
    if (!OnMainThread()) return; if (state < 0) Start(); if (state != 1) return; const double from = NowMs(); static double spent = 0; static UINT frames = 0;
    float p[8] = {}; const bool here = ReadPlayerPlace(p) && (p[4] != 0 || p[5] != 0);
    // In the game's own interiors the plan by objects rests; what single things have to go there roomthings.inl says, and with that off nothing is done here until he is outside again. The street's things are let go
    // once, and so are the interior's when he leaves it
    static int was = 0; const int way = !cutaway::Indoors() ? 0 : rooms ? 2 : 1; if (way != was) { was = way; { Hold h; Again(); forRooms = way == 2; } Log("cut objects: %s", way == 0 ? "outside again" : way == 2 ? "inside: the list is the interior's" : "inside: the list rests"); } const bool rests = way == 1; if (rests && dump < 0 && stat != 1) return;   // (what is loaded meanwhile is looked at outside)
    if (wanted && !filesState) { static char names[512][264]; static UINT prefix[512]; const int n = FileList(names, prefix, 512); if (n) { for (int i = 0; i < n; ++i) fileNames.push_back({ names[i], prefix[i] }); filesState = 1; std::thread(Work).detach(); } }
    if (!rests) { Hold h; CellsNow(p + 4, here); static size_t turn = 0; for (int k = 0; k < 400 && k < (int)waiting.size() && NowMs() - from < 0.3; ++k) { if (++turn >= waiting.size()) turn = 0; Mesh& m = *waiting[turn]; if (m.later > from) continue;
            if (!m.unit) { if (!WorldOf(static_cast<const char*>(m.geo), m.world)) continue; Unit* const u = UnitOf(m.geo); if (!u) { m.later = from + 300; continue; } Hang(m); m.unit = u; u->meshes.push_back(&m); for (int i = 0; i < 2; ++i) { u->lo[i] = (std::min)(u->lo[i], m.ball[i]); u->hi[i] = (std::max)(u->hi[i], m.ball[i]); } Touch(*u); }
            if (!m.placed && m.unit->near_) Place(m, m.world); Hand(m); m.queued = false; waiting[turn] = waiting.back(); waiting.pop_back(); }
        while (!old.empty() && old.front().first + 8 < g_presentIndex) { free(old.front().second); old.pop_front(); } if (change && changed) changed(); change = false;
        const auto follow = [&](const Slot& t, float far_) { if (!t.ref || !t.ref->number || t.ref->type == 0x2d) return; char* ref; const char* root; if (!RefRead(t.geo, &ref, &root) || ref != t.ref->key) return; CutObj b = {}; CutObjInfo i; if (!BoxOf(*t.ref, ref, root, b, i)) return; if (float w[16], x[16], a[12]; t.ref->how == 3 && World16(t.geo, w) && World16(root, x) && singles::Relative(w, x, a)) for (const Seen& s : t.ref->seen) if (s.geo == t.geo) { if (s.solid && singles::Moved(a, s.at)) AskFor(*t.ref, t.geo, 250); break; } CutObj& o = obj[t.ref->number]; if (fabsf(b.mid[0] - o.mid[0]) + fabsf(b.mid[1] - o.mid[1]) + fabsf(b.mid[2] - o.mid[2]) > 0.5f || fabsf(b.axis[0][0] - o.axis[0][0]) + fabsf(b.axis[0][1] - o.axis[0][1]) + fabsf(b.axis[2][2] - o.axis[2][2]) > 0.002f) { memcpy(o.mid, b.mid, sizeof b.mid + sizeof b.axis + sizeof b.half); o.flags |= kCutMoves; ++moved; if (t.ref->tile && fabsf(o.mid[0] - t.ref->told[0]) + fabsf(o.mid[1] - t.ref->told[1]) + fabsf(o.mid[2] - t.ref->told[2]) > far_) { memcpy(t.ref->told, o.mid, 12); Touch(*t.ref->tile); } } };   // doors, things that are pushed
        static UINT look = 0; for (int k = 0; k < 80 && k < (int)slotTop; ++k) { if (++look >= slotTop) look = 1; follow(slots[look], 32); }
        static size_t loose_ = 0; for (int k = 0; k < 60 && k < (int)looseSlots.size(); ++k) { if (++loose_ >= looseSlots.size()) loose_ = 0; Slot& t = slots[looseSlots[loose_]]; if (!t.ref || !(obj[t.ref->number].flags & kCutRides)) { t.loose = false; looseSlots[loose_] = looseSlots.back(); looseSlots.pop_back(); continue; } follow(t, 4); } }
    if (!rests && wanted && !asking.empty()) { { Hold h; Singles(); } Bring(); }
    spent += NowMs() - from; ++frames; if (stat == 1 && NowMs() > statFrom) { stat = 0; Tell(); LandCheck(); Log("cut objects: %.4f ms a frame of the game's thread so far", spent / frames); } if (dump >= 0) { const int n = dump; dump = -1; Dump(n); }
}
static __forceinline Slot* SlotOf(const F4GeoDraw* p) { const UINT v = p->indexCount ? *reinterpret_cast<const UINT*>(reinterpret_cast<const char*>(p->indexCount) - 0x3c + 0x84) : 0; return (v & 0xfff00000u) == kTag ? &slots[v & 0xfffff] : nullptr; }
static std::atomic<long long> statNoSlot{ 0 }, statNoSlotTris{ 0 };
static void Drawn(const F4GeoDraw* p)   // every packet, while "objstat" is on
{
    UINT n = 0; for (UINT i = 0; i < p->drawCount; ++i) n += p->indexCount[i] / 3; if (!n) return; Slot* const s = SlotOf(p); if (!s) { ++statNoSlot; statNoSlotTris += n; return; } if (s->drawn.load(std::memory_order_relaxed) < n) s->drawn.store(n, std::memory_order_relaxed);
}

static void Callers(char* out, size_t room)   // who draws: places in the game's code
{
    void* at[40]; const USHORT n = RtlCaptureStackBackTrace(2, 40, at, nullptr); strcpy_s(out, room, "no shape:"); int k = 0; for (USHORT i = 0; i < n && k < 6; ++i) { const size_t o = (size_t)at[i] - (size_t)Exe(); if (o > 0x6000000) continue; char a[16]; sprintf_s(a, " +%zx", o); strncat_s(out, room, a, _TRUNCATE); ++k; }
}
static std::atomic<long long> directN[4], directTris[4];   // no shape known, shape with an object, shape without
static std::unordered_map<std::string, std::pair<long long, long long>> directWho; static SRWLOCK directLock = SRWLOCK_INIT;
static void NameUp(const char* geo, char* out, size_t room);
static void WhoAdd(const char* who, UINT tris) { auto& e = directWho[who]; ++e.first; e.second += tris; }
static void Direct(unsigned count, unsigned)
{
    Slot* const s = SlotNow(); const int k = !s ? 0 : s->ref && s->value || s->mesh ? 1 : 2; ++directN[k]; directTris[k] += count / 3; if (s && k == 1 && s->drawn.load(std::memory_order_relaxed) < count / 3) s->drawn.store(count / 3, std::memory_order_relaxed);
    char who[200] = "no shape"; if (!s) Callers(who, sizeof who); if (s && k == 2) { UINT64 f = 0; __try { const char* prop = *reinterpret_cast<const char* const*>(s->geo + 0x138); f = prop ? *reinterpret_cast<const UINT64*>(prop + 0x30) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) {} NameUp(s->geo, who, 120); sprintf_s(who + strlen(who), sizeof who - strlen(who), " [%016llx]", f); } if (k == 1) return; AcquireSRWLockExclusive(&directLock); WhoAdd(who, count / 3); ReleaseSRWLockExclusive(&directLock);
}
// ---- tests ----
struct Kind { const char* what; long long tris = 0, near_ = 0; int shapes = 0; };
static void NameUp(const char* geo, char* out, size_t room)
{
    out[0] = 0; const char* n = geo; for (int i = 0; n && i < 8; ++i) { char a[48] = ""; ReadName(n, a, sizeof a); if (a[0]) { strncat_s(out, room, a, _TRUNCATE); strncat_s(out, room, " < ", _TRUNCATE); } else strncat_s(out, room, "- < ", _TRUNCATE); __try { n = *reinterpret_cast<const char* const*>(n + 0x28); } __except (EXCEPTION_EXECUTE_HANDLER) { n = nullptr; } }
}
static bool Bound(const char* geo, float* b, UINT64* flags) { __try { memcpy(b, geo + 0xb0, 16); const char* prop = *reinterpret_cast<const char* const*>(geo + 0x138); *flags = prop ? *reinterpret_cast<const UINT64*>(prop + 0x30) : 0; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static void Tell()
{
    float p[8]; if (!ReadPlayerPlace(p)) return; Hold h; const float R = 2500; Kind k[8] = { { "merged, instanced" }, { "merged, plain" }, { "references" }, { "people" }, { "terrain (landscape flags)" }, { "distant stand-ins" }, { "no reference, other" }, { "merged, too far for numbers" } }; int said = 0; long long bytes = 0, runs = 0, loaded = 0;
    for (UINT s = 1; s < slotTop; ++s) { Slot& t = slots[s]; const UINT n = t.drawn.exchange(0); if (!n || !t.geo) continue; float b[4]; UINT64 f = 0; if (!Bound(t.geo, b, &f)) continue; const float d = sqrtf((b[0] - p[4]) * (b[0] - p[4]) + (b[1] - p[5]) * (b[1] - p[5]) + (b[2] - p[6]) * (b[2] - p[6]));
        if (t.mesh && t.mesh->placed) { Kind& q = k[t.mesh->instanced ? 0 : 1]; ++q.shapes; q.tris += n; UINT at = 0; for (const Run& r : t.mesh->runs) { if (at >= n) break; if (r.elem != ~0u) { const CutObj& o = obj[t.mesh->number[r.elem]]; const float dx = o.mid[0] - p[4], dy = o.mid[1] - p[5], dz = o.mid[2] - p[6]; if (dx * dx + dy * dy + dz * dz < R * R) q.near_ += r.tris; } at += r.tris; } continue; }
        const int i = t.mesh ? 7 : t.ref && t.value ? (t.ref->type == 0x2d ? 3 : 2) : f >> 33 & 1 ? 4 : f >> 34 & 1 ? 5 : 6; Kind& q = k[i]; ++q.shapes; q.tris += n; if (d < R) q.near_ += n; if ((i == 6 || i == 7) && d < R && said++ < 24) { char name[256]; NameUp(t.geo, name, sizeof name); Log("cut objects:   %s: %u triangles, %.0f away, ball %.0f, flags %016llx: %s", k[i].what, n, d, b[3], f, name); } }
    long long all = 0, near_ = 0, known = 0; for (int i = 0; i < 8; ++i) { all += k[i].tris; near_ += k[i].near_; if (i < 4) known += k[i].near_; Log("cut objects: %-28s %5d shapes, %9lld triangles drawn, %9lld of them within %.0f units", k[i].what, k[i].shapes, k[i].tris, k[i].near_, R); }
    for (auto& m : meshes) { runs += m.second->runs.size(); loaded += m.second->total; bytes += sizeof(Mesh) + m.second->box.capacity() * sizeof(CutObj) + m.second->runs.capacity() * 8 + m.second->number.capacity() * 2 + m.second->shapes.capacity() * sizeof(CutShape) + m.second->shapeOf.capacity() * 4 + m.second->tris.capacity() * 4 + m.second->place.capacity() * 4; }
    size_t copies = 0; for (auto& m : meshes) copies += m.second->box.size(); LARGE_INTEGER f; QueryPerformanceFrequency(&f); UINT used = 0, close_ = 0; for (UINT i = 1; i < numberTop; ++i) if (obj[i].half[0] + obj[i].half[1] + obj[i].half[2] > 0) { ++used; const float dx = obj[i].mid[0] - p[4], dy = obj[i].mid[1] - p[5]; if (dx * dx + dy * dy < R * R) ++close_; }
    Log("cut objects: %.2f %% of %lld drawn triangles within %.0f units have an object (%lld drawn in all); packets without a slot %lld (%lld triangles); direct draws: see the next line", near_ ? 100.0 * known / near_ : 0, near_, R, all, statNoSlot.exchange(0), statNoSlotTris.exchange(0)); N11_CutDirect(nullptr); const long long pictures = (std::max)(1ll, (long long)(g_presentIndex - statFrame)); long long d[3], t[3]; for (int i = 0; i < 3; ++i) { d[i] = directN[i].exchange(0) / pictures; t[i] = directTris[i].exchange(0) / pictures; }
    Log("cut objects: a picture's draws that are no packets (all passes): %lld of shapes with an object (%lld triangles), %lld without one (%lld), %lld of no known shape (%lld)", d[1], t[1], d[2], t[2], d[0], t[0]);
    { AcquireSRWLockExclusive(&directLock); std::vector<std::pair<long long, std::string>> w; for (auto& e : directWho) w.push_back({ e.second.second / pictures, e.first }); std::sort(w.rbegin(), w.rend()); for (size_t i = 0; i < w.size() && i < 14; ++i) Log("cut objects:   without: %lld draws, %lld triangles: %s", directWho[w[i].second].first / pictures, w[i].first, w[i].second.c_str()); directWho.clear(); ReleaseSRWLockExclusive(&directLock); }
    Log("cut objects: %u objects (%u within %.0f), %zu merged meshes with %zu copies, %lld runs, %lld triangles, %.1f MB of lists, %zu references, %zu shapes drawn so far; laid out %ld instanced + %ld plain, %ld not understood, %.1f ms of the loading threads in all; waiting %zu, no room %ld", used, close_, R, meshes.size(), copies, runs, loaded, bytes / 1048576.0, refs.size(), slotOf.size(), laid[1].load(), laid[0].load(), laidBad.load(), layTicks.load() * 1000.0 / f.QuadPart, waiting.size(), noRoom.load());
    int near_n = 0, with = 0, land = 0; size_t loose = 0; for (auto& u : units) { near_n += u->near_; with += u->source != nullptr; land += u->hasLand; } for (Mesh* m : cutobj::all) loose += m->hung && !m->unit; Log("cut objects: %zu cells, %d near, %d with their landscape; %zu merged meshes in no cell; whose the copies are: %ld found, %ld nobody's (%s: %d cells read, %ld parts, %.1f ms, the slowest %.1f; found in %.0f ms; %ld handed to the plan, all on a thread of its own); %zu squares of single references", units.size(), near_n, land, loose, foundN.load(), nobodyN.load(), filesState == 2 ? "files read" : "files not read", with, partsRead, cellMs, cellMost, matchMs, sentN, tiles.size());
    int balls = 0, out = 0, copiesOut = 0; float worst = 0; for (Mesh* m : cutobj::all) { float b[4]; UINT64 f; if (!m->placed || !Bound(static_cast<const char*>(m->geo), b, &f) || !(b[3] > 0)) continue; ++balls; int bad = 0; for (unsigned short n : m->number) if (n) { const CutObj& o = obj[n]; const float d = sqrtf((o.mid[0] - b[0]) * (o.mid[0] - b[0]) + (o.mid[1] - b[1]) * (o.mid[1] - b[1]) + (o.mid[2] - b[2]) * (o.mid[2] - b[2])); if (d > b[3] + 2) { ++bad; worst = (std::max)(worst, d - b[3]); } } copiesOut += bad; out += bad > 0; }
    Log("cut objects: check: of %d merged meshes with numbers %d have a copy whose middle is outside the ball the game keeps round the mesh (%d copies, %.0f units at most)", balls, out, copiesOut, worst);
    Log("cut objects: %u boxes followed something that moved; %zu lists put away; %u looks at a loose thing found it elsewhere than its root", moved, old.size(), childMoved);
}
static void Dump(int n)
{
    CutObjList l; { Look k; l.obj.assign(obj, obj + numberTop); l.info.assign(info, info + numberTop); l.shape.assign(shapeAt, shapeAt + numberTop); for (const auto& e : meshes) if (e.second->placed) for (size_t i = 0; i < e.second->number.size(); ++i) if (const unsigned short k_ = e.second->number[i]; k_ && k_ < l.shape.size()) l.shape[k_] = ShapeOf(*e.second, i); } float p[8] = {}; ReadPlayerPlace(p); memcpy(l.head.feet, p + 4, 12); view::Pose v; if (classic::ReadPose(v)) { const float d[3] = { v.at.x - p[4], v.at.y - p[5], v.at.z - p[6] - 60 }, s = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (int i = 0; i < 3; ++i) l.head.toEye[i] = s > 1 ? d[i] / s : 0; }
    char file[64]; sprintf_s(file, "f4rhi_obj_%d.bin", n); Log("cut objects: %zu places written to %s: %s", l.obj.size(), file, CutObjWrite(file, l) ? "done" : "FAILED"); linkList = n;
    int have[2] = {}, none[2] = {}; for (size_t i = 1; i < l.obj.size(); ++i) if (l.obj[i].half[0] + l.obj[i].half[1] + l.obj[i].half[2] > 0) ++(l.shape[i].form ? have : none)[l.obj[i].flags & kCutMerged ? 0 : 1]; LARGE_INTEGER hz; QueryPerformanceFrequency(&hz); auto& f = CutForms::All(); size_t count, tris, bytes; { std::lock_guard<std::mutex> g_(f.lock); count = f.by.size(); tris = f.triangles; bytes = f.bytes; } size_t kinds; { std::lock_guard<std::mutex> g_(modelLock); kinds = models.size(); }
    Log("cut objects: the triangles of %zu meshes, made in %.0f ms on a thread of their own, %ld not to be used; with those of whole objects %zu, %zu triangles, %.1f MB; merged numbers with their triangles %d, without %d; single ones %d and %d", kinds, modelTicks.load() * 1000.0 / hz.QuadPart, modelsBad.load(), count, tris, bytes / 1048576.0, have[0], none[0], have[1], none[1]); { Look k; SinglesTell(); }
}
static bool darkGround = true, paleGround = true, lowRest = true;   // the ground under a removed building: a grey that keeps its grain (the standard, "classic objdark 2"); 1: very dark, 0: as it is. "classic objbase 0": without the low rest of its walls
static bool Console(const char* w, float v) { if (!strcmp(w, "objstat")) { for (UINT s = 1; state == 1 && s < slotTop; ++s) slots[s].drawn = 0; statFrom = NowMs() + 300; statFrame = g_presentIndex; N11_CutDirect(Direct); stat = 1; return true; } if (!strcmp(w, "objdump")) { dump = (int)v; return true; } if (!strcmp(w, "objgone")) { goneList = (int)v; return true; } if (!strcmp(w, "objcheck")) { checkAt = (int)v; return true; } if (!strcmp(w, "objdark")) { darkGround = v > 0; paleGround = v > 1; return true; } if (!strcmp(w, "objbehind")) { objplan::behindStays = v > 0; return true; } if (!strcmp(w, "objrest")) { objplan::restHigh = v < 56 ? 56.f : v; return true; } if (!strcmp(w, "objwalls")) { objplan::wallLines = (int)v; return true; } if (!strcmp(w, "objstrict")) { objplan::strict = v > 0; Log("console: classic objstrict %d: %s", (int)v, v > 0 ? "only what stands between the camera and him and hides him goes" : "what goes is chosen as before"); return true; } if (!strcmp(w, "objonly")) { objplan::only = v > 0; Log("console: classic objonly %d: %s", (int)v, v > 0 ? "outdoors nothing else cuts, and nothing behind him goes" : "the map of heights and the walls of his house cut too, whole things go with what is behind him"); return true; } if (!strcmp(w, "objhang")) { objplan::hangGoes = v > 0; Log("console: classic objhang %d: %s", (int)v, v > 0 ? "what hung on something that goes goes with it" : "what hangs in the air stays, as before"); return true; } if (!strcmp(w, "objahead")) { objplan::ahead = v > 0; Log("console: classic objahead %d: %s", (int)v, v > 0 ? "what will hide him within half a second goes now" : "a thing goes when it hides him, as before"); return true; } if (!strcmp(w, "objfade")) { objplan::goneMs = (int)(v < 10 ? 10 : v > 1000 ? 1000 : v); Log("console: classic objfade %d: what goes is gone after so many ms", objplan::goneMs.load()); return true; } if (!strcmp(w, "objline")) { objplan::groundLine = v > 0; return true; } if (!strcmp(w, "objbase")) { lowRest = v > 0; return true; } return false; }
}   // namespace cutobj
}
// For the pixel side (objects_gpu.inl): what a packet draws. Bit 31 set: a merged mesh, to be asked for its runs; clear: the object's number, 0: not known.
extern "C" unsigned CutObj_Draw(const F4GeoDraw* p) { if (cutobj::state != 1) return 0; const cutobj::Slot* const s = cutobj::SlotOf(p); return s ? s->value.load(std::memory_order_relaxed) : 0; }
extern "C" unsigned CutObj_Direct(const void* view) { if (cutobj::state != 1) return 0; const cutobj::Slot* s = cutobj::SlotNow(); if (!s) s = cutobj::SlotOfView(view); return s ? s->value.load(std::memory_order_relaxed) : 0; }   // the same for a draw by plain calls, on the thread that makes it; view: that of a merge instanced mesh's copies, else its index buffer
extern "C" unsigned CutObj_Runs(unsigned value, const CutObjRun** runs) { if (cutobj::state != 1 || !(value & 0x80000000u)) return 0; const cutobj::Runs* const l = cutobj::slots[value & 0xfffff].runs.load(std::memory_order_acquire); if (!l) return 0; *runs = l->r; return l->n; }   // readable for eight frames more
