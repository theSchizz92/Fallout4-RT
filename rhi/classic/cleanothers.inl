// The clean step for everybody else (docs\classic\DESIGN.md 5): enemies, companions, settlers, ghouls, robots, in fights and outside, whatever the pace and whatever they hold. Part of hexmove.inl, inside its namespace.
//
// They go the ways of the game's own AI, and look where it wants them to look. What goes is the run-up, the arc at a corner and the gliding on at the end. All three come from one place, the agent that turns
// "there, this fast, looking that way" into this frame's speed and turn (MovementHandlerAgentStandard, 0x142551650): it lets speed, direction and facing change only so much a second.
//   The most of it: for the length of that call the limits it is given are so high that what is wanted is there in one frame (a turn: 36 rad a second), and it does not slow down before the end: the last step is as long as the way that is left. Its data is put back after the call.
//   The animations of starting, stopping and turning that carry the body (asked for at 0x140f27aa0) are not found.
//   Where the running animation moves the body itself, its step is replaced by what the agent said, just before the game shapes it (0x140dbcfc0, the entry in everybody's table); collision, stairs, slopes, what holds somebody and falling stay the game's.
// Left alone: animals and other creatures (Beast), the player (cleanstep.inl), who flies or swims, who is down, staggers, sits or rides, and whatever animation has the body to itself: charges and leaps, blows that carry forward, landings.
//   classic cleanothers 0|1 : the player alone, or all (tests)   classic crowdtrace FILE | 0 : a line of figures for each of them and each frame (tests)
namespace clean {
static std::atomic<int> others{ 1 }; static bool othersReady = false;
static bool All() { return others.load(std::memory_order_relaxed) && othersReady && classic::On() && On(); }
// On four legs, on claws, on wings: a dog, a brahmin, a deathclaw, a mirelurk, an insect. Their running animation carries the body, and setting off, turning and stopping are part of it: without those they glide along and do not run. They keep the game's
// movement, as before the clean step. By the keywords of the race: ActorTypeCreature (00013795), which the feral ghouls have too (0006b4f2): those run on two legs and go like people.
//   classic cleanbeasts 0|1 : 1: animals take the clean step as well (tests)
static std::atomic<int> beasts{ 0 };
static bool Beast(char* a)
{
    static std::atomic<UINT64> seen[64]; char* const race = At<char*>(a, 0x418); if (!race) return false; const UINT id = At<UINT>(race, 0x14); std::atomic<UINT64>& s = seen[(id ^ id >> 6) & 63]; const UINT64 k = s.load(std::memory_order_relaxed); if ((UINT)(k >> 8) == id && k & 2) return k & 1;   // (asked a few times a frame for each of them: remembered by race)
    char* const* const words = At<char* const*>(race, 0x88); const UINT n = At<UINT>(race, 0x90); bool creature = false, ghoul = false; if (words && n < 256) for (UINT i = 0; i < n; ++i) if (words[i]) { const UINT w = At<UINT>(words[i], 0x14); creature = creature || w == 0x13795; ghoul = ghoul || w == 0x6b4f2; }
    const bool is = creature && !ghoul; s.store((UINT64)id << 8 | 2 | (is ? 1 : 0), std::memory_order_relaxed); return is;
}
static bool Spared(char* a) { if (!beasts.load(std::memory_order_relaxed) && Beast(a)) return true; const UINT f = At<UINT>(a, 0x130); return (BYTE)At<BYTE>(a, 0x1a) != 0x41 || At<UINT>(a, 0x14) == 0x14 || (f >> 14 & 7) || (f >> 17 & 15) || (f & 0x400); }   // flying, not alive and well, swimming
struct Step { double t; UINT form; float dt, at[3], facing, look, wants, dir, beside, left, asked, bent, walk, run; unsigned char on, spared, taken, graph, drawn, led; std::atomic<UINT> done; }; enum { kSteps = 32768 };
static Step* steps = nullptr; static std::atomic<UINT> stepped{ 0 }; static UINT stepsOut = 0; static FILE* crowd = nullptr; static std::atomic<bool> crowding{ false };
static std::atomic<long long> spent{ 0 }; static std::atomic<UINT> handled{ 0 }, idles{ 0 }, moved{ 0 };   // for the figures: ticks in here, and how often
static long long Tick() { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }
// The even pace: the follower of a way has a handler of its own just before that one (0x142507a40), which lowers the speed to what the next bend allows at the speed he turns with: down to a tenth, several times in one run of a few
// hexagons. Turning costs nothing here, so that goes; the pace asked for stays. On a way of ours (hexmove::ActorGoTo) he is led like the player: along its line, at the walking or running speed of his movement type, to its last place itself.
//   classic evenpace 0|1 (F4RHI_CLASSIC_EVENPACE)
static std::atomic<int> even{ -1 }; static bool Even() { int e = even.load(std::memory_order_relaxed); if (e < 0) { char s[16]; e = !(f4opt::Env("F4RHI_CLASSIC_EVENPACE", s, sizeof s) && atoi(s) == 0); even = e; } return e > 0; }
struct Lead { std::vector<hexpath::Point> way; hexpath::Walker walker; bool run = false; std::atomic<int> there{ 0 }; std::atomic<float> pace{ 0 }; };
enum { kLeads = 48 }; static struct { std::atomic<UINT> form{ 0 }; std::atomic<Lead*> lead{ nullptr }; } leads[kLeads]; static std::atomic<int> leading{ 0 }; static std::vector<std::pair<double, Lead*>> led;   // led: old ones live on for a while, somebody's thread may still read them
static Lead* LeadOf(UINT form) { if (!leading.load(std::memory_order_acquire)) return nullptr; for (auto& l : leads) if (l.form.load(std::memory_order_acquire) == form) return l.lead.load(std::memory_order_acquire); return nullptr; }
static void Unlead(UINT form) { const double t = NowMs(); for (auto& l : leads) if (form && l.form == form) { l.form = 0; if (Lead* const o = l.lead.exchange(nullptr)) led.push_back({ t, o }); leading.fetch_sub(1); } while (!led.empty() && t - led.front().first > 5000) { delete led.front().second; led.erase(led.begin()); } }   // main thread, as the next
static void LeadOn(UINT form, const std::vector<V3>& way, bool run) { Unlead(form); if (!Even() || way.size() < 2) return; for (auto& l : leads) if (!l.form) { Lead* const n = new Lead; for (const V3& p : way) n->way.push_back({ p, false }); n->run = run; l.lead.store(n, std::memory_order_release); l.form.store(form, std::memory_order_release); leading.fetch_add(1); return; } }
static float Pace(void* state, bool run) { return reinterpret_cast<float (*)(void*, float)>(Exe() + 0x24cbc30)(state, run ? 2.0f : 1.0f); }   // the speed of his movement type (0x1424cbc30): 1 walking, 2 running
static thread_local float bentFrom = 0, bentTo = 0; static thread_local void* bentWho = nullptr;   // for the figures: the speed asked for, and what the bend would leave of it
using HandleFn = void (__fastcall*)(void* self, char** data); static HandleFn bendWas = nullptr;
static void __fastcall HookBend(void* self, char** data)
{
    const bool all = All() && Even(), trace = crowding.load(std::memory_order_relaxed); if (!all && !trace) { bendWas(self, data); return; } char* d = nullptr; float v = 0; bool ours = false;
    __try { d = data[0]; char* const state = At<char*>(static_cast<char*>(self) - 0x30, 0); char* a = state ? state - 0x128 : nullptr; if (a) { char* const table = At<char*>(a, 0); if (table < Exe() || table > Exe() + 0x6b00000) a = nullptr; }   /* a state that is in no actor: a way tried out by the game */ v = At<float>(d, 0x90); ours = all && a && At<UINT>(a, 0x14) != 0x14 && !Spared(a); bentWho = a; bentFrom = bentTo = v; } __except (EXCEPTION_EXECUTE_HANDLER) { ours = false; }
    if (ours && !trace) return; bendWas(self, data); __try { bentTo = At<float>(d, 0x90); if (ours) At<float>(d, 0x90) = v; } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static bool LeadStep(Lead& l, void* state, char* a, char* d, float dt)   // this frame's speed, direction and look on a way of ours
{
    const float* const p = &At<float>(a, 0xd0); const V3 at = { p[0], p[1], p[2] }, end = l.way.back().at; const float facing = At<float>(a, 0xc8), pace = Pace(state, l.run); if (!(pace > 5 && pace < 3000)) return false; l.pace = pace;
    const hexpath::Step s = l.walker.Look(l.way, at, facing, l.run); const float turn = hexpath::Turned(s.heading, facing), most = 36 * dt, by = turn > most ? most : turn < -most ? -most : turn; V3 go = {};
    if (!s.there && fabsf(turn - by) < 1.2f) go = l.walker.Go(l.way, at, pace * dt); V3 to = s.there ? end : V3{ at.x + go.x, at.y + go.y, at.z }, body = at, v = { go.x / dt, go.y / dt, 0 }; float span = 0;
    if (Tick(a, dt, body, span)) v = hexpath::Speed(to, body, span, pace * 1.6f); else body = at; const float speed = sqrtf(v.x * v.x + v.y * v.y); if (s.there && fabsf(end.x - body.x) + fabsf(end.y - body.y) < 0.6f) l.there = 1;
    At<float>(d, 0x90) = speed; if (speed > 1) At<float>(d, 0x88) = atan2f(v.x, v.y); At<float>(d, 0xa8) = s.there ? facing : s.heading; At<BYTE>(d, 0xb9) = 0; At<BYTE>(d, 0xac) = 0; return true;
} static HandleFn handleWas = nullptr; using IdleFn = bool (__fastcall*)(void* self, const int* what, void* filter, void* result); static IdleFn idleWas = nullptr;
static bool Graph(char* a) { return reinterpret_cast<bool (*)(void*)>(Exe() + 0xd7d8a0)(a); }
static void Note(void* self, char* a, char* d, const float* wanted, bool on, bool spared, float asked, float bent, float walk, float run)   // crowdtrace: where he is beside the way he is on
{
    alignas(16) float at[4] = { At<float>(a, 0xd0), At<float>(a, 0xd4), At<float>(a, 0xd8), 0 }, close[4] = {}, ahead[4] = {}; float along = 0, beside = -1; char* const asks = At<char*>(self, 0x68);
    if (void* const f = asks ? (*reinterpret_cast<void* (***)(void*, void*)>(asks))[3](asks, Exe() + 0x65948e0) : nullptr) if ((*reinterpret_cast<bool (***)(void*, const float*, float*, float*, float*)>(f))[16](f, at, &along, close, ahead)) beside = sqrtf((at[0] - close[0]) * (at[0] - close[0]) + (at[1] - close[1]) * (at[1] - close[1]));
    const UINT n = stepped.fetch_add(1, std::memory_order_relaxed); Step& s = steps[n % kSteps]; s.done.store(0, std::memory_order_relaxed); s.t = NowMs(); s.form = At<UINT>(a, 0x14); s.dt = At<float>(d, 0xc4); memcpy(s.at, at, 12); s.facing = At<float>(a, 0xc8); s.look = At<float>(d, 0xa8); s.wants = wanted[0]; s.dir = wanted[1];
    s.beside = beside; s.left = At<BYTE>(d, 0xac) ? At<float>(d, 0xb0) : -1; s.on = on; s.spared = spared; s.asked = asked; s.bent = bent; s.walk = walk; s.run = run; const Lead* const lead = LeadOf(s.form); s.led = lead ? lead->there ? 2 : 1 : 0; s.taken = Taken(a); s.graph = Graph(a); s.drawn = (unsigned char)(At<UINT>(a, 0x134) >> 1 & 7); s.done.store(n + 1, std::memory_order_release);
}
static void __fastcall HookHandle(void* self, char** data)
{
    const bool all = All(), trace = crowding.load(std::memory_order_relaxed); if (!all && !trace) { handleWas(self, data); return; }
    const long long t0 = Tick(); alignas(16) char kept[0x60]; char* d = nullptr; char* a = nullptr; float wanted[2] = {}; bool ours = false;
    __try {
        d = data[0]; char* const state = At<char*>(static_cast<char*>(self) - 8, 0); a = state ? state - 0x128 : nullptr; const float dt = At<float>(d, 0xc4);
        if (a && dt > 0 && At<UINT>(a, 0x14) != 0x14) {
            const bool spared = Spared(a); wanted[0] = At<float>(d, 0x90); wanted[1] = At<float>(d, 0x88); if (trace) Note(self, a, d, wanted, all, spared, bentWho == a ? bentFrom : wanted[0], bentWho == a ? bentTo : wanted[0], Pace(state, false), Pace(state, true)); bentWho = nullptr;
            if (all && !spared) {
                memcpy(kept, d + 0x80, sizeof kept); ours = true; float& v = At<float>(d, 0x90); Lead* const lead = LeadOf(At<UINT>(a, 0x14)); if (!lead || !LeadStep(*lead, state, a, d, dt)) {
                const bool node = At<BYTE>(d, 0xb9) != 0, goal = At<BYTE>(d, 0xac) != 0; if (node || goal) { const float left = At<float>(d, node ? 0xbc : 0xb0), then = At<float>(d, node ? 0xc0 : 0xb4); if (then < v && left < v * dt) { const float last = left / dt; v = last > then ? last : then; if (v < 5) v = 5; } At<BYTE>(d, 0xb9) = 0; At<BYTE>(d, 0xac) = 0; } }   // something to do on the way (a door), or its end
                At<float>(d, 0xc8) = At<float>(d, 0xcc) = At<float>(d, 0xdc) = 1e6f; const float turn = 36 * dt < 3 ? 36 : 3 / dt; for (size_t o : { 0xd0, 0xd4, 0xd8 }) At<float>(d, o) = turn; handled.fetch_add(1, std::memory_order_relaxed);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int told = 0; if (told++ < 3) Log("hexmove: the clean step of others failed: this one is the game's"); }
    const long long t1 = Tick(); handleWas(self, data); const long long t2 = Tick(); if (ours) __try { memcpy(d + 0x80, kept, sizeof kept); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    spent.fetch_add(t1 - t0 + (Tick() - t2), std::memory_order_relaxed);
}
static bool __fastcall HookIdle(void* self, const int* what, void* filter, void* result)   // 0 setting off, 1 arriving, 2 another pace or direction
{
    if (All()) __try { char* const a = At<char*>(self, 0x60); if (a && *what >= 0 && *what <= 2 && !Spared(a)) { idles.fetch_add(1, std::memory_order_relaxed); return false; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return idleWas(self, what, filter, result);
}
using ShapeFn = void (__fastcall*)(void* actor, float dt, float* step, float* turn); static ShapeFn shapeWas = nullptr;
// Animals who stand in the others' turns of a fight: a run that has not ended in their animation carries them no farther (a deathclaw went on for four hundred units, a little each frame)
static std::atomic<UINT> rootedForms[32]; static std::atomic<int> rootedCount{ 0 };
static bool RootedBody(UINT form) { if (!rootedCount.load(std::memory_order_relaxed)) return false; for (auto& f : rootedForms) if (f.load(std::memory_order_relaxed) == form) return true; return false; }
static void Root(UINT form, bool on) { if (!form || RootedBody(form) == on) return; for (auto& f : rootedForms) if (f == (on ? 0u : form)) { f = on ? form : 0u; rootedCount.fetch_add(on ? 1 : -1); return; } }   // main thread
static void __fastcall HookShape(void* actor, float dt, float* step, float* turn)   // the game takes away here what holds somebody, and puts its corrections on afterwards: it goes on doing so
{
    if (rootedCount.load(std::memory_order_relaxed)) __try { if (RootedBody(At<UINT>(actor, 0x14))) { step[0] = step[1] = 0; turn[2] = 0; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (All() && dt > 0) {
        const long long t0 = Tick(); __try {
            char* const a = static_cast<char*>(actor); if (!Spared(a) && Graph(a) && !Taken(a)) if (char* const ai = At<char*>(a, 0x300)) if (char* const high = At<char*>(ai, 0x10)) {   // what the agent said (0x140e49310); without the animation moving the body it is here already
                const float v = At<float>(high, 0x140), dir = At<float>(high, 0x128), go = v >= (LeadOf(At<UINT>(a, 0x14)) ? 0.5f : 5.f) ? v * dt : 0; if (go < 100) { step[0] = sinf(dir) * go; step[1] = cosf(dir) * go; turn[2] = At<float>(high, 0x138) * dt; moved.fetch_add(1, std::memory_order_relaxed); } }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        spent.fetch_add(Tick() - t0, std::memory_order_relaxed); }
    shapeWas(actor, dt, step, turn);
}
static void HookOthers()
{
    const bool a = Slot("the pace, turn and way of others", 0x3035a50, 0x2551650, (void*)HookHandle, (void**)&handleWas), b = Slot("animations that carry others", 0x2d47850, 0xf27aa0, (void*)HookIdle, (void**)&idleWas), c = Slot("the step of others", 0x2d3fce0, 0xdbcfc0, (void*)HookShape, (void**)&shapeWas);
    if (!Slot("the pace in bends", 0x3030a18, 0x2507a40, (void*)HookBend, (void**)&bendWas)) even = 0;
    othersReady = a && b && c; Log("hexmove: the clean step of others: %s", othersReady ? All() ? "on" : "off" : "NOT possible");
}
static void Crowd(const char* c)   // main thread
{
    char w[24] = "", s[260] = ""; sscanf_s(c, "%23s %259[^\r\n]", w, (unsigned)sizeof w, s, (unsigned)sizeof s); if (!strcmp(w, "stepmark")) { if (crowd) fprintf(crowd, "# %.1f %s\n", NowMs(), s); return; }
    crowding = false; if (crowd) { fclose(crowd); crowd = nullptr; Log("hexmove: the trace of others ends after %u lines", stepsOut); } if (!s[0] || !strcmp(s, "0")) return; crowd = _fsopen(s, "w", _SH_DENYNO); if (!crowd) { Log("hexmove: %s could not be written", s); return; } if (!steps) steps = new Step[kSteps]; stepsOut = stepped;
    fprintf(crowd, "t,form,dt,x,y,z,facing,look,wants,dir,beside,left,on,spared,taken,graph,drawn,asked,bent,walk,run,led\n"); crowding = true;
}
static void WriteOthers()   // every frame, main thread
{
    static double at = 0; static int frames = 0; static long long most = 0, sum = 0; const long long took = spent.exchange(0); if (took > most) most = took; sum += took; ++frames;
    if (NowMs() - at > 5000) { if (crowd) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); const double k = 1e6 / f.QuadPart; Log("hexmove: clean steps of others: %.1f us a frame, %.1f at most; in %d frames %u turns of the agent, %u steps instead of the animation's, %u animations left out", sum * k / frames, most * k, frames, handled.exchange(0), moved.exchange(0), idles.exchange(0)); fflush(crowd); } at = NowMs(); frames = 0; most = sum = 0; }
    if (!crowd) return; UINT n = stepped.load(std::memory_order_acquire); if (n - stepsOut > kSteps - 256) stepsOut = n - (kSteps - 256);
    for (; stepsOut != n; ++stepsOut) { const Step& l = steps[stepsOut % kSteps]; if (l.done.load(std::memory_order_acquire) != stepsOut + 1) { if (n - stepsOut < 200) break; continue; } fprintf(crowd, "%.2f,%08x,%.5f,%.2f,%.2f,%.2f,%.4f,%.4f,%.1f,%.4f,%.2f,%.1f,%d,%d,%d,%d,%d,%.1f,%.1f,%.1f,%.1f,%d\n", l.t, l.form, l.dt, l.at[0], l.at[1], l.at[2], l.facing, l.look, l.wants, l.dir, l.beside, l.left, l.on, l.spared, l.taken, l.graph, l.drawn, l.asked, l.bent, l.walk, l.run, l.led); }
}
}   // namespace clean
