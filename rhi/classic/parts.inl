// parts.inl : tests: whether a part of a long console list is worth anything, and what the cutaway costs. Part of f4rhi.cpp, after objects.inl; everything on the main thread.
//   "classic part NAME X Y Z [R [CELL]]" : a line in the log that ends the doubt by itself: "part NAME: counts" or "part NAME: VOID", with where he stands and in which cell, how far that is from where this part needs him (R units, 150 unless
//       given; CELL: the form of the cell, for insides, whose places are the same numbers everywhere), and whether a fight by turns runs or has run since the last such line. Who fights him without turns is named; that voids nothing.
//   "measure& NAME SECONDS" (f4rhi.cpp) asks here for what is switched on, for the driver's figures of just these frames, and for what the cutaway's own threads took (planclock.h).
extern "C++" {
namespace parts {
static unsigned CellForm() { __try { void* const p = classic::Global(classic::kPlayer); void* const c = p ? classic::At<void*>(p, 0xb8) : nullptr; return c ? classic::At<unsigned>(c, 0x14) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static int Foes(float within, float* nearest) { int n = 0; __try { const int k = fight::ListedCount(); for (int i = 1; i < k; ++i) if (void* a = fight::Listed(i)) { const float d = fight::Away(a); if (d < within && !fight::Down(a) && fight::InCombat(a) && fight::Hostile(a, fight::Player())) { ++n; if (d < *nearest) *nearest = d; } } } __except (EXCEPTION_EXECUTE_HANDLER) {} return n; }
static bool Console(const char* c)
{
    if (strncmp(c, "part ", 5)) return false; char name[48] = {}; float to[3] = {}, r = 150; unsigned cell = 0; if (sscanf_s(c + 5, "%47s %f %f %f %f %x", name, (unsigned)sizeof name, &to[0], &to[1], &to[2], &r, &cell) < 4) { Log("console: classic %s: not understood", c); return true; }
    float p[8] = {}; const bool known = ReadPlayerPlace(p); const unsigned in = CellForm(); const float d = hypotf(p[4] - to[0], p[5] - to[1]), up = p[6] - to[2]; static int before = 0; const bool now = fight::state != fight::kPeace; const int since = fight::fights - before; before = fight::fights; float nearest = 1e9f; const int foes = Foes(4000, &nearest);
    const bool there = known && d <= r && fabsf(up) <= (std::max)(150.f, r), house = !cell || in == cell; char s[96] = ""; if (foes) sprintf_s(s, "; %d hostile fight him, the nearest %.0f away", foes, nearest);
    Log("part %s: %s%s%s%s: he stands at %.0f %.0f %.0f, %.0f from where he should (%.0f allowed) and %.0f in height, in the cell %08x; fights by turns %s, %d begun since the last word%s", name, there && house && !now && !since ? "counts" : "VOID", there ? "" : ", HE IS NOT THERE", house ? "" : ", THE WRONG CELL", now || since ? ", A FIGHT BY TURNS" : "", p[4], p[5], p[6], d, r, up, in, now ? "RUN" : fight::enabled ? "allowed, none runs" : "off", since, s); return true;
}
static struct { double ms[planclock::kWho]; unsigned n[planclock::kWho]; } from;
static void Begin() { for (int i = 0; i < planclock::kWho; ++i) { from.ms[i] = planclock::sum[i].ms; from.n[i] = planclock::sum[i].n; planclock::sum[i].most = 0; } if (rx.on) { f4reflex::Latency l; f4reflex::Poll(); f4reflex::GetLatency(&l, true); f4reflex::SleepMs(true); } }
static void End(const char* name, size_t frames)
{
    const double f = (std::max)(1.0, (double)frames); float p[8] = {}; ReadPlayerPlace(p);
    Log("measure %s: set: classic cut %d, cutrooms %d, cuthold %d, cutglide %d, persons %d; %s; he at %.0f %.0f %.0f in the cell %08x; fights by turns %s", name, byobjects::pieces ? 6 : objcut::on ? 5 : world::sections, world::roomsOn, world::holdOn, world::glideOn, (int)persons::on, cutaway::Indoors() ? "inside" : "outside", p[4], p[5], p[6], CellForm(), fight::state != fight::kPeace ? "RUN" : fight::enabled ? "allowed, none runs" : "off");
    char s[700] = ""; int at = 0; double all = 0; for (int i = 0; i < planclock::kWho; ++i) { const double ms = planclock::sum[i].ms - from.ms[i]; const unsigned n = planclock::sum[i].n - from.n[i]; all += ms; if (n) at += sprintf_s(s + at, sizeof s - at, "; %s %u times, %.3f ms each, %.2f at most", planclock::kNames[i], n, ms / n, planclock::sum[i].most.load()); }
    Log("measure %s: the cutaway's own threads: %.4f ms a frame in all%s", name, all / f, s);
    if (rx.on) { f4reflex::Latency l; f4reflex::Poll(); const bool have = f4reflex::GetLatency(&l, true); const double slept = f4reflex::SleepMs(true); if (have) Log("measure %s: the driver's figures, ms a frame: the card works %.3f, the program draws %.3f, simulates %.3f, its call to present %.3f, waits at the start of the frame %.3f; frame %.3f; %u reports", name, l.gpuActiveMs, l.submitMs, l.simMs, l.presentMs, slept, l.frameMs, l.frames); }
}
}   // namespace parts
}
