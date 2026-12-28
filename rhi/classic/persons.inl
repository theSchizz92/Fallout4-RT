// What hangs on a person or a creature is cut as the person is, not as the room (persons.h says whose a shape is). Part of f4rhi.cpp.
//
// The layer gives a draw the constants of people (cut.hlsli, flags & 8: they stand up to 200 units over the map's height) when its vertex shader has bones. A gun, a hat, a flash at the muzzle have none, so they were cut away
// at the height of his belt. Now the layer asks here at every such draw into the world's picture (N11_SetPersons; Context::Person, native\n11_draw.h): the g-buffer, the depth before it, what is drawn after the light. The shape
// comes from the hooks of cutobj.inl, by packet or by call, so that all passes give the same answer. For everybody in the picture, however far away. The person's 3D itself is asked, so a weapon that is drawn, put away, changed
// or dropped is right in the next picture. What hangs on somebody has no object number either (Context::ObjPieces): the map of heights answers for it as for the body, and on a floor that is cut away it goes with the body.
// Shadow maps and the ray tracing scene are never cut. Casings, smoke that has left the gun and holes in walls belong to the room.
//   Tests: "classic persons whole 0": people at the height of the map again, 1 (at first): each of them whole or not at all. "classic persons": what hangs on people in the next picture, by shape, and in which passes; "classic persons 0": as it was before, 1: on.
extern "C" void N11_SetPersons(int (*personFor)(const F4GeoDraw* p, int depthAlone)); extern "C" void N11_PersonsOn(int on);
extern "C++" {
namespace byobjects { static int Stands(const float* p, bool map); }
namespace persons {
using classic::At;
static Memory memory; static Flashes flashes; static bool set = false, on = true, wanted = false, listing = false;   // all on the thread that draws, which is the main one
static struct { UINT64 packets, calls, unknown[2], by[kWhats]; UINT frames; UINT timed, n, most, mostUp; double ms, worst; } stat = {};   // timed: frames in which every answer was timed, one in 16; ms, worst: of those; most, mostUp: questions and ways up in the frame with most of each, of all
static bool timing = false; static UINT64 ticks = 0, upBefore = 0; static UINT64 Ticks() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
struct Shown { What what; unsigned form; UINT packets, calls, depth; }; static std::unordered_map<const char*, Shown> shown;   // of one picture
static What Climb(const void* geo) { __try { return Up(geo, flashes, nullptr, &memory.whose); } __except (EXCEPTION_EXECUTE_HANDLER) { return kThing; } }
static unsigned FormRaw(const void* geo) { unsigned f = 0; __try { Up(geo, flashes, &f); } __except (EXCEPTION_EXECUTE_HANDLER) {} return f; }
static What Whose(const char* geo) { __try { return memory.Ask(geo, (unsigned)g_presentIndex, flashes, Climb); } __except (EXCEPTION_EXECUTE_HANDLER) { return kThing; } }
// Somebody is in the picture or not, whole, with all they wear and carry: by the floor under their feet, not by the height the map cuts at (the shader cut slices out of those on the floor above him, and could cut somebody in two
// on the border of two cells). The answer goes to the shaders as the state of an object (cut.hlsli, F4OBJ_STATE): known, and how much of it is gone. Another answer has to hold for 0.3 s, then they fade in 0.2.
struct Body { unsigned form = 0, frame = 0; bool off = false; float held = 0, gone = 0; double t = 0, asked = 0; bool wish = false; }; static std::unordered_map<const void*, Body> bodies; static bool wholeOn = true;
static bool Off(const float* feet)   // is the floor somebody stands on taken away from the picture (main thread)
{
    if (!cutaway::wish.on) return false; float level = world::kNone; const bool known = world::Goes(feet, level); if (cutaway::wish.indoors) return !known || hexmove::CutAway(feet);   // (indoors nothing is left outside the maps)
    const bool map = known && level < world::kNone && feet[2] > level && !cutaway::wish.only; const int s = byobjects::Stands(feet, map); return s ? s > 0 : map;
}
static int State(const void* ref)   // for the layer: 1 for a person, and from bit 1 on the state
{
    if (!wholeOn || !ref) return 1; if (ref == hexmove::Player()) return 1 | 256 << 1; Body& b = bodies[ref]; char* const r = static_cast<char*>(const_cast<void*>(ref)); const unsigned frame = (unsigned)g_presentIndex, form = At<unsigned>(r, 0x14); const double t = NowMs(); const float* const feet = &At<float>(r, 0xd0);
    if (b.form != form || frame - b.frame > 60) { b = {}; b.form = form; b.off = b.wish = Off(feet); b.gone = b.off ? 1.f : 0.f; b.asked = b.t = t; b.frame = frame; }
    if (b.frame != frame) { const float dt = (float)(std::min)(100.0, t - b.t) / 1000; b.t = t; b.frame = frame; if (t - b.asked > 60) { b.asked = t; b.wish = Off(feet); } b.held = b.wish != b.off ? b.held + dt : 0; if (b.held > 0.3f) { b.off = b.wish; b.held = 0; } b.gone = b.off ? (std::min)(1.f, b.gone + dt * 5) : (std::max)(0.f, b.gone - dt * 5); }
    return 1 | (256 | (int)(b.gone * 255 + 0.5f)) << 1;
}
static int StateSafely(const void* ref) { __try { return State(ref); } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; } }
static int Answer(const F4GeoDraw* p, int depthAlone)
{
    const char* geo = cutobj::t_geo; if (p) { const cutobj::Slot* const s = cutobj::SlotOf(p); geo = s ? s->geo : nullptr; } ++(p ? stat.packets : stat.calls); if (!geo) { ++stat.unknown[p != nullptr]; return 0; }
    const What w = Whose(geo); ++stat.by[w]; if (w == kThing) return 0; if (listing) { Shown& s = shown[geo]; s.what = w; if (!s.form) s.form = FormRaw(geo); ++(p ? s.packets : depthAlone ? s.depth : s.calls); } return !on ? 0 : w == kPerson ? StateSafely(memory.whose) : 1;
}
static int Ask(const F4GeoDraw* p, int depthAlone)   // from the layer
{
    ++stat.n; if (!timing) return Answer(p, depthAlone); const UINT64 t = Ticks(); const int a = Answer(p, depthAlone); ticks += Ticks() - t; return a;
}
static void Count()   // of the frame before
{
    static double hz = 0, clock_ = 0; if (hz == 0) { LARGE_INTEGER h; QueryPerformanceFrequency(&h); hz = 1000.0 / h.QuadPart; const UINT64 t = Ticks(); for (int i = 0; i < 1000; ++i) Ticks(); clock_ = (Ticks() - t) / 1001.0; }   // clock_: reading the clock, which every timed answer holds once
    stat.most = (std::max)(stat.most, stat.n); stat.mostUp = (std::max)(stat.mostUp, (UINT)(memory.climbed - upBefore)); if (timing) { const double ms = (std::max)(0.0, ticks - stat.n * clock_) * hz; ++stat.timed; stat.ms += ms; stat.worst = (std::max)(stat.worst, ms); } stat.n = 0; ticks = 0; upBefore = memory.climbed; timing = !(stat.frames & 15);
}
static int FlashesRaw(const void** out, int most)   // the node of everybody's muzzle flash: the weapons in a person's hands (AIProcess, as exe+0xe7ad00 gives them), each with a flash of its own from its first shot on (exe+0xe781a0)
{
    int n = 0; for (int i = 0, k = fight::ListedCount(); i < k && n < most; ++i) __try {
        char* const a = static_cast<char*>(fight::Listed(i)); char* const mind = a ? At<char*>(a, 0x300) : nullptr; char* const half = mind ? At<char*>(mind, 8) : nullptr; if (!half) continue; char* const item = At<char*>(half, 0x288); const UINT items = At<UINT>(half, 0x298); if (!item || items > 64) continue;
        for (UINT j = 0; j < items && n < most; ++j) { char* const data = At<char*>(item, j * 0x28 + 0x20); char* const flash = data ? At<char*>(data, 0x28) : nullptr; if (const void* const node = flash ? At<const void*>(flash, 0x10) : nullptr) out[n++] = node; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {} return n;
}
static const char* const kinds[kWhats] = { "a thing", "on a person", "in flight", "a muzzle flash" };
static void List()
{
    int whole = 0, noDepth = 0; const float* const feet = cutaway::wish.feet; Log("persons: %zu shapes without bones that are somebody's, %d weapons with a flash:", shown.size(), flashes.n); int lines = 0;
    for (const auto& e : shown) { const Shown& s = e.second; const bool colour = s.packets || s.calls; whole += colour && s.depth; noDepth += colour && !s.depth; float at[4] = {}; UINT64 f = 0; char name[200] = "?"; cutobj::Bound(e.first, at, &f); cutobj::NameUp(e.first, name, sizeof name); if (++lines <= 80) Log("persons:   %s %08x, %.0f %.0f %.0f from his feet, ball %.0f: %u packets, %u calls, %u for depth alone: %s", kinds[s.what], s.form, at[0] - feet[0], at[1] - feet[1], at[2] - feet[2], at[3], s.packets, s.calls, s.depth, name); }
    Log("persons: %d in both passes, %d in colour alone (glass, light, fire), %zu shapes in all", whole, noDepth, shown.size());
}
static void Frame()   // main thread, every frame, before the world is drawn
{
    if (!OnMainThread() || cutobj::state != 1) return; if (!set) { set = true; N11_SetPersons(Ask); } N11_PersonsOn(classic::On() && cutaway::wish.on); Count();
    if (listing) { listing = false; List(); } if (wanted) { wanted = false; shown.clear(); listing = true; }
    const void* now[64]; const int n = classic::On() ? FlashesRaw(now, 64) : 0; if (n != flashes.n || memcmp(now, flashes.node, n * sizeof *now)) { memcpy(flashes.node, now, n * sizeof *now); flashes.n = n; ++flashes.gen; }
    if (++stat.frames < 600) return; for (auto i = bodies.begin(); i != bodies.end();) if ((unsigned)g_presentIndex - i->second.frame > 600) i = bodies.erase(i); else ++i; if (!bodies.empty()) { int off = 0; for (const auto& b : bodies) off += b.second.off; Log("persons: %zu people and creatures in the picture lately, %d of them not drawn: their floor is cut away", bodies.size(), off); }
    const auto per = [](double v) { return stat.timed ? v / stat.timed : 0; }; const double f = stat.frames; if (stat.packets + stat.calls) Log("persons: a frame: %.0f packets and %.0f calls without bones; %.1f on people, %.2f in flight, %.2f muzzle flashes; of no known shape: %.1f packets, %.1f calls (merged meshes in the pass for depth alone); %.0f of %.0f looked at up to the top; %d weapons with a flash", stat.packets / f, stat.calls / f, stat.by[kPerson] / f, stat.by[kFlies] / f, stat.by[kFlash] / f, stat.unknown[1] / f, stat.unknown[0] / f, memory.climbed / f, memory.asked / f, flashes.n); 
    if (stat.packets + stat.calls) Log("persons: what the answers took of the thread that draws: %.4f ms a frame, worst %.4f (the %u frames timed); at most %u questions and %u ways up to the top in a frame", per(stat.ms), stat.worst, stat.timed, stat.most, stat.mostUp); stat = {}; memory.asked = memory.climbed = upBefore = 0;
}
static bool Console(const char* c)
{
    if (strncmp(c, "persons", 7)) return false; int v; if (sscanf_s(c + 7, " whole %d", &v) == 1) { wholeOn = v != 0; bodies.clear(); Log("console: classic persons whole: people are cut %s", wholeOn ? "never: by their floor they are in the picture or not" : "at the height of the map"); return true; } if (sscanf_s(c + 7, "%d", &v) == 1) { on = v != 0; Log("console: classic persons: what people carry is cut %s", on ? "as they are" : "as the room is"); } else wanted = true; return true;
}
}   // namespace persons
}   // extern "C++"
