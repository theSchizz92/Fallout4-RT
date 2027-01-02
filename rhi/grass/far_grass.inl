// Grass beyond the loaded cells (docs\port\CHANGES.md, "Grass distance"). Part of f4rhi.cpp.
//
// The game grows grass on the cells it has loaded and nowhere else (iGrassCellRadius 2, uGridsToLoad 5): about 10,000 units,
// 146 m. Loading more cells would bring their people, scripts and respawns with them, and a save would remember it. This
// module draws the blades only: it never asks the game for a cell.
//   F4RHI_GRASS_FAR=3 or 4 (live; 0: the game's own): cells of grass around the player's. Needs f4rhi_grass.bin.
//   F4RHI_GRASS_BUILD=x0,y0,x1,y1[,World] : makes f4rhi_grass.bin in the game folder: visits the cells of that rectangle one
//     loaded block after the other (console "cow") and writes down the grass the game itself grew there. For a copy of the
//     game that nobody plays; no save is made or needed. The file is derived from the game's data: it is not to be shared.
//   The options window has a button that does the same in the running game ("Grass file"): see Job below.
// Grass is instanced: BGSGrassManager keeps one BSMultiStreamInstanceTriShape for each kind of grass and block of 12 x 12
// cells (LoadGrassType 0x140192910), and each patch is a group in it: a box and 32 bytes a blade (AddGroup 0x141cc3670,
// RemoveGroup 0x141cc4400). Group numbers and the shapes are the only things held here.
extern "C++" { static void GrassFileReady(); }   // options/options_window.inl: the row "Grass distance" goes on if it was off
namespace fargrass {
static char* Exe() { static char* const e = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); return e; }
static char* Manager() { return *reinterpret_cast<char**>(Exe() + RVA(0x58d0a98)); }
static char* Tes() { return *reinterpret_cast<char**>(Exe() + RVA(0x5aa4288)); }
#pragma pack(push, 1)
struct FileCell { UINT mark, bytes, world; short x, y; UINT types; };                          // bytes: of the whole record
struct FileType { UINT id; float wave; unsigned char vertexLighting, uniform, fit, nameLength; UINT groups; };   // the name follows (without "meshes\"), its zero included
struct FileGroup { float centre[3], extent[3]; UINT triangles, blades, words; };               // the game's GroupHeader; the blades follow
#pragma pack(pop)
static const UINT kMark = 0x31524746;   // "FGR1"
struct Place { char* tes; char* world; int x, y; UINT worldId; };
static bool Here(Place* p)   // outdoors, and where the loaded block's middle is
{
    __try { p->tes = Tes(); if (!p->tes || *reinterpret_cast<void**>(p->tes + 0x58)) return false; p->world = *reinterpret_cast<char**>(p->tes + 0xd8); if (!p->world) return false;
        p->x = *reinterpret_cast<int*>(p->tes + 0x48); p->y = *reinterpret_cast<int*>(p->tes + 0x4c); p->worldId = *reinterpret_cast<UINT*>(p->world + 0x14); return p->x > -500 && p->x < 500 && p->y > -500 && p->y < 500 && Manager();
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static const wchar_t* FilePath() { static wchar_t p[MAX_PATH]; if (!p[0]) { GetModuleFileNameW(nullptr, p, MAX_PATH); wchar_t* s = wcsrchr(p, L'\\'); wcscpy_s(s + 1, MAX_PATH - (s + 1 - p), L"f4rhi_grass.bin"); } return p; }

// ---- making the file ----
struct CellGrass { UINT64 key; const char* name; char* shape; UINT* handles; UINT cap, pad, count; };   // BGSGrassManager's record of one kind of grass in one cell
struct CellRead { int types; CellGrass* const* list; };
static bool ReadCell(const Place& at, int x, int y, CellRead* r)
{
    __try {
        const int half = *reinterpret_cast<int*>(Exe() + RVA(0x36d9b50)) / 2; r->types = 0; r->list = nullptr;
        char** slot = reinterpret_cast<char** (__fastcall*)(void*, int, int)>(Exe() + RVA(0x1d2d00))(*reinterpret_cast<void**>(at.tes + 0x18), x - at.x + half, y - at.y + half); char* cell = slot ? *slot : nullptr; if (!cell) return false;
        int cx = 0, cy = 0; reinterpret_cast<void (__fastcall*)(void*, int*, int*)>(Exe() + RVA(0x3b1080))(cell, &cx, &cy); if (cx != x || cy != y) return false;
        char* extra = *reinterpret_cast<char**>(cell + 0x48); if (!extra) return false;
        char* list = reinterpret_cast<char* (__fastcall*)(void*, bool)>(Exe() + RVA(0x99210))(extra, false); if (!list) return true;
        r->list = *reinterpret_cast<CellGrass* const**>(list); r->types = (int)*reinterpret_cast<UINT*>(list + 0x10); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static UINT Groups(const CellRead& r) { UINT n = 0; __try { for (int i = 0; i < r.types; ++i) n += r.list[i]->count; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } return n; }
struct GroupRead { FileGroup g; ID3D11Buffer* buffer; UINT at; };
static bool ReadGroup(const CellGrass* k, UINT i, GroupRead* o)
{
    __try {
        const UINT h = k->handles[i]; char* const* groups = *reinterpret_cast<char* const**>(k->shape + 0x170); if (h >= *reinterpret_cast<UINT*>(k->shape + 0x180)) return false; const char* g = groups[h]; if (!g) return false;
        memcpy(o->g.centre, g + 0x20, 12); memcpy(o->g.extent, g + 0x30, 12); const UINT triangles = *reinterpret_cast<const UINT*>(g + 0x48); o->g.blades = *reinterpret_cast<const UINT*>(g + 0x4c); o->g.words = 16;
        o->g.triangles = triangles; const char* vb = *reinterpret_cast<char* const*>(g + 0x40); if (!vb || !o->g.blades || o->g.blades > 65536) return false; o->buffer = *reinterpret_cast<ID3D11Buffer* const*>(vb); o->at = *reinterpret_cast<const UINT*>(vb + 0x48); return o->buffer != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool ReadType(const CellGrass* k, FileType* t, char name[256])
{
    __try {
        const char* p = *reinterpret_cast<char* const*>(k->shape + 0x138); const UINT64 flags = *reinterpret_cast<const UINT64*>(p + 0x30);
        t->id = (UINT)k->key; t->wave = *reinterpret_cast<const float*>(p + 0xf4); t->vertexLighting = (flags >> 42) & 1; t->uniform = (flags >> 43) & 1; t->fit = (flags >> 44) & 1; t->groups = k->count;
        const char* s = k->name ? k->name + 0x18 : ""; if (!_strnicmp(s, "meshes\\", 7)) s += 7; const size_t n = strnlen(s, 254); memcpy(name, s, n); name[n] = 0; t->nameLength = (unsigned char)(n + 1); return n > 4;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
struct Maker { bool on = false, asked = false, sent = false, border = false, borderWas = false; double sentAt = 0, frameAt = 0, freeAt = 0; int done = 0; int x0, y0, x1, y1, cx, cy; char world[64] = "Commonwealth"; double since = 0, changed = 0; UINT last = ~0u; FILE* f = nullptr; int cells = 0, empty = 0, missed = 0, away = 0; UINT64 blades = 0, bytes = 0; ComPtr<ID3D11Buffer> back; UINT backSize = 0; };
static Maker mk;
static bool WriteCell(const Place& at, int x, int y)
{
    CellRead r; if (!ReadCell(at, x, y, &r)) return false;
    std::vector<unsigned char> rec(sizeof(FileCell)); auto put = [&rec](const void* d, size_t n) { const size_t a = rec.size(); rec.resize(a + n); memcpy(&rec[a], d, n); return a; };
    struct Copy { size_t to; UINT from, bytes; }; std::vector<Copy> copies; UINT total = 0; int types = 0; std::vector<GroupRead> all; ID3D11DeviceContext* c = g.context11.Get();
    for (int i = 0; i < r.types; ++i) {
        const CellGrass* k = r.list[i]; FileType t = {}; char name[256]; if (!ReadType(k, &t, name)) { ++mk.missed; continue; }
        std::vector<GroupRead> gs; for (UINT j = 0; j < t.groups; ++j) { GroupRead q = {}; if (ReadGroup(k, j, &q)) { D3D11_BUFFER_DESC d; q.buffer->GetDesc(&d); if (q.at + q.g.blades * 32 <= d.ByteWidth) gs.push_back(q); else ++mk.missed; } else ++mk.missed; }
        t.groups = (UINT)gs.size(); if (!t.groups) continue; ++types; put(&t, sizeof t); put(name, t.nameLength);
        for (GroupRead& q : gs) { put(&q.g, sizeof q.g); const UINT n = q.g.blades * 32; const size_t a = rec.size(); rec.resize(a + n); copies.push_back({ a, total, n }); total += n; mk.blades += q.g.blades; all.push_back(q); }
    }
    if (total) {
        if (mk.backSize < total) { mk.back.Reset(); mk.backSize = total * 2; D3D11_BUFFER_DESC d = {}; d.ByteWidth = mk.backSize; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (FAILED(g.device11->CreateBuffer(&d, nullptr, &mk.back))) { mk.backSize = 0; return false; } }
        for (size_t i = 0; i < copies.size(); ++i) { const D3D11_BOX b = { all[i].at, 0, 0, all[i].at + copies[i].bytes, 1, 1 }; c->CopySubresourceRegion(mk.back.Get(), 0, copies[i].from, 0, 0, all[i].buffer, 0, &b); }
        D3D11_MAPPED_SUBRESOURCE m = {}; if (FAILED(c->Map(mk.back.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
        for (const Copy& k : copies) memcpy(&rec[k.to], static_cast<const char*>(m.pData) + k.from, k.bytes); c->Unmap(mk.back.Get(), 0);
    }
    FileCell* h = reinterpret_cast<FileCell*>(rec.data()); h->mark = kMark; h->bytes = (UINT)rec.size(); h->world = at.worldId; h->x = (short)x; h->y = (short)y; h->types = types;
    fwrite(rec.data(), 1, rec.size(), mk.f); mk.bytes += rec.size(); ++mk.cells; if (!types) ++mk.empty; return true;
}
static void MakeTick()   // one loaded block after the other: go there, wait until its grass has stopped growing, write it down
{
    if (!mk.asked) {
        mk.asked = true; char e[128]; if (!GetEnvironmentVariableA("F4RHI_GRASS_BUILD", e, sizeof e)) return;
        if (sscanf_s(e, "%d,%d,%d,%d,%63s", &mk.x0, &mk.y0, &mk.x1, &mk.y1, mk.world, (unsigned)sizeof mk.world) < 4) return;
        if (_wfopen_s(&mk.f, FilePath(), L"ab") || !mk.f) { Log("grass file: cannot be written"); return; } mk.on = true; mk.cx = mk.x0 + 2; mk.cy = mk.y0 + 2;
        Log("grass file: cells %d,%d to %d,%d of %s", mk.x0, mk.y0, mk.x1, mk.y1, mk.world);
    }
    if (!mk.on) return; Place p; const double now = NowMs(); if (!Here(&p)) return;   // (the first outdoor place starts it: the console list or a save brings the game there)
    bool& sent = mk.sent; double& sentAt = mk.sentAt, & frameAt = mk.frameAt, & freeAt = mk.freeAt; if (now - frameAt > 300) freeAt = now; frameAt = now;   // the end of the last load: the game stands still while it loads
    static const auto console = reinterpret_cast<void (*)(const char*)>(Exe() + RVA(0x125b4a0));
    if (!mk.border) { mk.border = true; mk.borderWas = HoldSettingOn(Exe() + RVA(0x3795e10), "bBorderRegionsEnabled:General") == 0; console("setini \"bBorderRegionsEnabled:General\" 0"); }   // the map's border sends the player back; in memory only
    if (!sent) { char cmd[128]; sprintf_s(cmd, "cow %s %d %d", mk.world, mk.cx, mk.cy); console(cmd); sent = true; sentAt = freeAt = now; mk.since = 0; return; }
    if (p.x != mk.cx || p.y != mk.cy) { if (now - freeAt > 6000) { ++mk.away; Log("grass file: %d,%d was not reached (at %d,%d)", mk.cx, mk.cy, p.x, p.y); goto next; } mk.since = 0; return; }
    if (!mk.since) { mk.since = mk.changed = now; mk.last = ~0u; }
    { UINT n = 0; int there = 0; for (int y = p.y - 2; y <= p.y + 2; ++y) for (int x = p.x - 2; x <= p.x + 2; ++x) { CellRead r; if (ReadCell(p, x, y, &r)) { ++there; n += Groups(r); } }
      n = n * 32 + there; if (n != mk.last) { mk.last = n; mk.changed = now; } if (now - mk.since < 1200 || now - mk.changed < 700) return; }
    for (int y = p.y - 2; y <= p.y + 2; ++y) for (int x = p.x - 2; x <= p.x + 2; ++x) if (x >= mk.x0 && x <= mk.x1 && y >= mk.y0 && y <= mk.y1) WriteCell(p, x, y);
    fflush(mk.f);
next:
    Log("grass file: block %d,%d done after %.1f s; %d cells so far (%d without grass), %llu blades, %.1f MB, %d patches missed", mk.cx, mk.cy, (now - sentAt) / 1000, mk.cells, mk.empty, mk.blades, mk.bytes / 1048576.0, mk.missed);
    sent = false; ++mk.done; mk.cx += 5; if (mk.cx - 2 > mk.x1) { mk.cx = mk.x0 + 2; mk.cy += 5; if (mk.cy - 2 > mk.y1) { mk.on = false; fclose(mk.f); mk.f = nullptr; Log("grass file: finished; %d blocks not reached", mk.away); } }
}

// ---- drawing from it ----
struct Kept { char* shape; UINT group; };
struct Cell { int x, y; const unsigned char* next = nullptr; UINT types = 0, groups = 0; char* shape = nullptr; std::vector<Kept> kept; bool leaving = false; };
struct Drawer { int radius = 0; std::atomic<int> file{ 0 }; std::unordered_map<UINT64, const unsigned char*> index; std::vector<std::unique_ptr<Cell>> cells; UINT world = 0; int x = 1 << 20, y = 0; UINT64 added = 0, removed = 0, blades = 0; double ms = 0; float gone = 0; UINT64 orphanAt = 0; HANDLE handle = INVALID_HANDLE_VALUE, map = nullptr; const void* view = nullptr; };
static Drawer dr;
static UINT64 Key(UINT world, int x, int y) { return (UINT64)world << 32 | (UINT)(unsigned short)x << 16 | (unsigned short)y; }
static void OpenFile()   // on a thread of its own: the file is mapped and its records listed
{
    dr.file = 1; std::thread([] {
        const HANDLE f = CreateFileW(FilePath(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); LARGE_INTEGER size = {}; const unsigned char* p = nullptr;
        if (f != INVALID_HANDLE_VALUE && GetFileSizeEx(f, &size) && size.QuadPart) { const HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr); if (m) p = static_cast<const unsigned char*>(MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0)); dr.map = m; } dr.handle = f; dr.view = p;
        if (!p) { Log("grass: no f4rhi_grass.bin beside the game: the grass stays at the game's own distance (F4RHI_GRASS_FAR)"); dr.file = 3; return; }
        UINT64 at = 0; __try { while (at + sizeof(FileCell) <= (UINT64)size.QuadPart) { const FileCell* c = reinterpret_cast<const FileCell*>(p + at); if (c->mark != kMark || c->bytes < sizeof(FileCell) || at + c->bytes > (UINT64)size.QuadPart) break; [&] { dr.index[Key(c->world, c->x, c->y)] = p + at; }(); at += c->bytes; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Log("grass: f4rhi_grass.bin holds %zu cells, %.1f MB", dr.index.size(), at / 1048576.0); dr.file = dr.index.empty() ? 3 : 2;
    }).detach();
}
static void CloseFile()   // nothing drawn from it is left and it is not being opened: a new one can take its place
{
    if (dr.view) UnmapViewOfFile(dr.view); if (dr.map) CloseHandle(dr.map); if (dr.handle != INVALID_HANDLE_VALUE) CloseHandle(dr.handle); dr.view = nullptr; dr.map = nullptr; dr.handle = INVALID_HANDLE_VALUE; dr.index.clear(); dr.file = 0;
}
static char* ShapeFor(const FileType* t, const char* name, int x, int y)
{
    struct { const char* file; UINT id; float r[4]; float wave; unsigned char vertexLighting, uniform, fit, wind; } gp = { name, t->id, {}, t->wave, t->vertexLighting, t->uniform, t->fit, 1 };
    __try { UINT64 key = 0; void* held = nullptr; char* s = reinterpret_cast<char* (__fastcall*)(void*, void*, int, int, UINT64*, void**)>(Exe() + RVA(0x192910))(Manager(), &gp, x / 12, y / 12, &key, &held); return s; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static UINT AddGroup(char* shape, const FileGroup* q)
{
    __try { FileGroup h = *q; const UINT each = *reinterpret_cast<UINT*>(shape + 0x188); h.triangles = each * h.blades; const UINT n = reinterpret_cast<UINT (__fastcall*)(void*, const void*, const void*)>(Exe() + RVA(0x1cc3670))(shape, &h, q + 1); InterlockedIncrement(reinterpret_cast<long*>(shape + 8)); return n; } __except (EXCEPTION_EXECUTE_HANDLER) { return ~0u; }
}
static void DropGroup(const Kept& k)
{
    __try { reinterpret_cast<void (__fastcall*)(void*, UINT)>(Exe() + RVA(0x1cc4400))(k.shape, k.group); if (!InterlockedDecrement(reinterpret_cast<long*>(k.shape + 8))) (*reinterpret_cast<void (__fastcall***)(void*)>(k.shape))[1](k.shape); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static bool Orphan(const char* shape) { __try { return !*reinterpret_cast<char* const*>(shape + 0x28); } __except (EXCEPTION_EXECUTE_HANDLER) { return true; } }
// How far the shader and the culling let grass be seen: the game's setting fGrassStartFadeDistance, or the edge of ours. The setting is the player's and the game writes it into
// Fallout4Prefs.ini: it has our number only while the game works its distances out (UpdateGrassRadius 0x140191d60), and its own again at once.
static float* Start() { return reinterpret_cast<float*>(Exe() + RVA(0x36d8b68)); }
static void Work() { reinterpret_cast<void (__fastcall*)(void*)>(Exe() + RVA(0x191d60))(Manager()); }
static bool Taken() { __try { return dr.radius > 2 && *reinterpret_cast<float*>(Manager() + 0x58) != dr.gone; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }   // the game has worked them out by itself since (its menu)
static void Heal()   // builds before 2.0.0 left our number in the setting, where the game saved it
{
    static bool done = false; if (done) return; done = true;
    __try { float* const s = Start(); if (fabsf(*s - 17022.4f) > 1 && fabsf(*s - 12926.4f) > 1) return; Log("grass: fGrassStartFadeDistance was still the number of an earlier build of ours (%.0f): 7000 again, the game's at its highest quality", *s); *s = 7000; if (Manager()) Work(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void Reach()
{
    __try {
        char* const m = Manager(); float* const start = Start(); const float own = *start, edge = (dr.radius + 0.4f) * 4096 - 1000, used = dr.radius > 2 && edge > own ? edge : own;
        *start = used; Work(); *start = own; const float far_ = dr.gone = *reinterpret_cast<float*>(m + 0x58);
        struct Entry { UINT64 key; char* const* type; const Entry* next; }; const UINT cap = *reinterpret_cast<const UINT*>(m + 0x14); const Entry* const e = *reinterpret_cast<const Entry* const*>(m + 0x30); int n = 0;
        if (e && cap <= 65536) for (UINT i = 0; i < cap; ++i) if (e[i].next && e[i].type && *e[i].type) { *reinterpret_cast<float*>(*e[i].type + 0x190) = far_; ++n; }
        Log("grass (F4RHI_GRASS_FAR): %d cells around the player's (0: the game's 2); fades from %.0f units, gone at %.0f; %d shapes", dr.radius, used, far_, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("grass: not this executable"); }
}
static void Step(double budget)   // adds and removes patches until the time is up
{
    const double t0 = NowMs();
    for (size_t i = 0; i < dr.cells.size();) {
        Cell& c = *dr.cells[i];
        if (c.leaving) { while (!c.kept.empty()) { DropGroup(c.kept.back()); c.kept.pop_back(); ++dr.removed; if (NowMs() - t0 > budget) return; } dr.cells.erase(dr.cells.begin() + i); continue; }
        while (c.types || c.groups) {
            if (!c.groups) { const FileType* t = reinterpret_cast<const FileType*>(c.next); const char* name = reinterpret_cast<const char*>(t + 1); c.shape = ShapeFor(t, name, c.x, c.y); c.groups = t->groups; --c.types; c.next = reinterpret_cast<const unsigned char*>(name) + t->nameLength; }
            else { const FileGroup* q = reinterpret_cast<const FileGroup*>(c.next); if (c.shape) { const UINT n = AddGroup(c.shape, q); if (n != ~0u) { c.kept.push_back({ c.shape, n }); ++dr.added; dr.blades += q->blades; } } --c.groups; c.next += sizeof *q + (size_t)q->blades * q->words * 2; }
            if (NowMs() - t0 > budget) return;
        }
        ++i;
    }
}
// ---- "Build the grass file" of the options window ----
// The same recording inside the game the player has started: back to the main menu (as the pause menu goes there, without its exit save), into the Commonwealth by the console, over the
// map block by block, back to the main menu. Nobody can press a key meanwhile (optwin has the input and shows how far it is), so the game has no occasion for a save of its own.
// The new file is written beside the old one and takes its place only when it is whole.
struct Job {
    enum Phase { kNone, kMenu, kGo, kMake, kStop, kBack, kDone } phase = kNone; double at = 0, calm = 0, from = 0, moved = 0; int done = 0, blocks = 0, seen = 0; bool good = false, gone = false, active = false, asked = false; char what[256] = "";
};
static Job job; static const int kWhole[4] = { -36, -36, 33, 28 };   // the playable Commonwealth with a margin
static const wchar_t* NewPath() { static wchar_t p[MAX_PATH]; if (!p[0]) { wcscpy_s(p, FilePath()); wcscat_s(p, L".new"); } return p; }
static bool Busy() { return job.phase != Job::kNone; }   // the panel is up: work or its result
static UINT64 FileSize(FILETIME* when = nullptr) { WIN32_FILE_ATTRIBUTE_DATA d; if (!GetFileAttributesExW(FilePath(), GetFileExInfoStandard, &d)) return 0; if (when) *when = d.ftLastWriteTime; return (UINT64)d.nFileSizeHigh << 32 | d.nFileSizeLow; }
static void To(Job::Phase p) { job.phase = p; job.at = NowMs(); job.calm = 0; job.asked = false; }
static void Result(bool good, const char* what) { job.good = good; strcpy_s(job.what, what); Log("grass file (options window): %s: %s", good ? "built" : "not built", what); }
static void Drop() { if (mk.f) { fclose(mk.f); mk.f = nullptr; } mk.on = false; if (!job.good) DeleteFileW(NewPath()); }
static void JobStart()   // the button. Main thread
{
    if (Busy() || mk.on) return; job = Job(); To(Job::kDone); ULARGE_INTEGER room = {}; wchar_t folder[MAX_PATH]; wcscpy_s(folder, FilePath()); *wcsrchr(folder, L'\\') = 0;
    if (g.mode != 3) { Result(false, "This needs the renderer's normal mode (F4RHI_MODE=native)."); return; }
    if (GetDiskFreeSpaceExW(folder, &room, nullptr, nullptr) && room.QuadPart < 400ull << 20) { Result(false, "There is not enough free disk space. The file needs about 220 MB."); return; }
    mk = Maker(); mk.asked = true; if (_wfopen_s(&mk.f, NewPath(), L"wb") || !mk.f) { mk.f = nullptr; Result(false, "The game folder cannot be written to."); return; }
    mk.x0 = kWhole[0]; mk.y0 = kWhole[1]; mk.x1 = kWhole[2]; mk.y1 = kWhole[3]; mk.cx = mk.x0 + 2; mk.cy = mk.y0 + 2; job.blocks = ((mk.x1 - mk.x0) / 5 + 1) * ((mk.y1 - mk.y0) / 5 + 1); To(Job::kMenu); Log("grass file (options window): started, %d blocks", job.blocks);
}
static void JobKey(bool back)   // Esc or B; Enter, A or the mouse
{
    if (job.phase == Job::kDone) { job.phase = Job::kNone; return; } if (!back || job.phase >= Job::kStop) return; if (!job.asked) { job.asked = true; return; }
    const bool out = job.phase != Job::kMenu; Result(false, "Cancelled. Nothing was changed."); Drop(); To(out ? Job::kStop : Job::kDone);
}
static void JobTick()   // once a frame, on the game's main thread
{
    if (job.phase == Job::kNone || job.phase == Job::kDone) return; const double now = NowMs(), t = now - job.at; static const auto console = reinterpret_cast<void (*)(const char*)>(Exe() + RVA(0x125b4a0)); char* const active = Exe() + RVA(0x378e610);
    const bool loading = classic::MenuNamed(RVA(0x204b6d0)), menu = classic::MenuNamed(RVA(0x204b970)) && !loading; const auto Leave = [] { __try { if (char* const m = *reinterpret_cast<char**>(Exe() + RVA(0x5aa4278))) m[0x25] = 1; } __except (EXCEPTION_EXECUTE_HANDLER) {} };   // Main's "reset the game": what the pause menu sets for "main menu"
    switch (job.phase) {
    case Job::kMenu:
        if (!menu) { job.calm = 0; if (!job.gone && !loading) { job.gone = true; Leave(); } if (t > 120000) { Result(false, "The main menu could not be reached."); Drop(); To(Job::kDone); } return; }
        if (!job.calm) job.calm = now; if (now - job.calm < 3000 || !dr.cells.empty() || dr.file == 1) return;   // what was drawn from the old file is gone first
        if (HoldSettingOn(active, "bAlwaysActive:General") == 1) job.active = true;   // goes on while the player uses another window
        console("tgm"); console("tcai"); console("coc FaneuilHallExt"); To(Job::kGo); return;
    case Job::kGo: { Place p; if (loading || !Here(&p)) { job.calm = 0; if (t > 240000) { Result(false, "The Commonwealth could not be loaded."); Drop(); To(Job::kStop); } return; }
        if (!job.calm) job.calm = now; if (now - job.calm < 2000) return; mk.on = true; To(Job::kMake); job.from = job.moved = now; return; }
    case Job::kMake:
        if (mk.done != job.seen) { job.seen = mk.done; job.moved = now; } job.done = mk.done; if (mk.on && ferror(mk.f)) { Result(false, "The file could not be written. Is the disk full?"); Drop(); To(Job::kStop); return; }
        if (mk.on && now - job.moved > 180000) { Result(false, "The game did not move on for three minutes."); Drop(); To(Job::kStop); return; } if (mk.on) return;
        if (!mk.blades || mk.away * 4 > job.blocks) { Result(false, "Too much of the map could not be reached."); Drop(); } else { char s[200]; sprintf_s(s, mk.away ? "%.0f MB. %d of %d areas could not be reached; the grass there keeps the game's own distance." : "%.0f MB, the whole Commonwealth.", mk.bytes / 1048576.0, mk.away, job.blocks); Result(true, s); } To(Job::kStop); return;
    case Job::kStop: if (!job.calm) { job.calm = now; console("tcai"); console("tgm"); } if (now - job.calm < 1500 || loading) return; Leave(); To(Job::kBack); return;   // the two switches go back the way they came
    case Job::kBack: if (!menu && t < 120000) { job.calm = 0; return; } if (!job.calm) job.calm = now; if (now - job.calm < 1500) return;
        if (char* const border = Exe() + RVA(0x3795e10); mk.borderWas && HoldSettingOn(border, "bBorderRegionsEnabled:General") >= 0) mk.borderWas = false; if (job.active) { __try { active[8] = 0; } __except (EXCEPTION_EXECUTE_HANDLER) {} job.active = false; }
        if (job.good) { CloseFile(); WIN32_FILE_ATTRIBUTE_DATA d = {}; GetFileAttributesExW(NewPath(), GetFileExInfoStandard, &d); const bool whole = ((UINT64)d.nFileSizeHigh << 32 | d.nFileSizeLow) == mk.bytes; if (!whole) { Result(false, "The file could not be written completely. Is the disk full?"); DeleteFileW(NewPath()); } else if (!MoveFileExW(NewPath(), FilePath(), MOVEFILE_REPLACE_EXISTING)) { Result(false, "The new file could not take the place of the old one."); DeleteFileW(NewPath()); } else GrassFileReady(); } To(Job::kDone); return;
    default: return; }
}
static double JobWords(bool pad, char (&title)[64], char (&line)[128], char (&text)[400], char (&foot)[96])   // what the panel says; the share that is done, or -1: no bar
{
    const Job::Phase p = job.phase; if (p == Job::kDone) { strcpy_s(title, job.good ? "Grass file complete" : "The grass file was not built"); strcpy_s(line, ""); sprintf_s(text, job.good ? "%s Grass distance is now available in the options (F10), page Air and water, and is switched on." : "%s", job.what); strcpy_s(foot, pad ? "A: close" : "Enter: close"); return -1; }
    strcpy_s(title, "Building the grass file"); strcpy_s(text, "The game travels across the map by itself and records the grass. Please leave it running. You can use other windows in the meantime. No saves are made."); strcpy_s(foot, p >= Job::kStop ? "" : job.asked ? (pad ? "Press B again to cancel" : "Press Esc again to cancel") : pad ? "B: cancel" : "Esc: cancel");
    if (p == Job::kMenu) { strcpy_s(line, "Preparing: main menu"); return 0; } if (p == Job::kGo) { strcpy_s(line, "Preparing: loading the Commonwealth"); return 0; } if (p >= Job::kStop) { strcpy_s(line, "Finishing: returning to the main menu"); return job.good ? 1 : (double)job.done / (job.blocks ? job.blocks : 1); }
    const int left = job.blocks - job.done; const double each = job.done > 4 ? (NowMs() - job.from) / job.done : 3300, minutes = left * each / 60000; if (minutes < 1) sprintf_s(line, "%d %%, less than a minute left", 100 * job.done / job.blocks); else sprintf_s(line, "%d %%, about %.0f minute%s left", 100 * job.done / job.blocks, minutes, minutes < 1.5 ? "" : "s"); return (double)job.done / job.blocks;
}
static void Tick()   // once a frame, on the game's main thread
{
    if (g.mode != 3 || !OnMainThread()) return; Heal(); JobTick(); MakeTick(); if (mk.on || (job.phase > Job::kMenu && job.phase < Job::kDone)) return;
    static UINT64 at = 0; static int asked = 0; if (!at || g_presentIndex - at >= 30) { at = g_presentIndex; char e[16]; asked = f4opt::Env("F4RHI_GRASS_FAR", e, sizeof e) ? atoi(e) : 0; if (asked < 3 || job.phase == Job::kMenu) asked = 0; if (asked > 4) asked = 4; }
    if (!asked && !dr.radius && dr.cells.empty()) return; if (asked && !dr.file) OpenFile(); if (dr.file < 2) return; if (dr.file == 3) return;
    Place p; const bool out = Here(&p); const double t0 = NowMs(); static double loadHold = 0;
    if (out && (asked != dr.radius || Taken())) { dr.radius = asked; dr.x = 1 << 20; Reach(); }
    if (!out || p.worldId != dr.world) { for (auto& c : dr.cells) c->leaving = true; dr.world = out ? p.worldId : 0; dr.x = 1 << 20; }
    if (out && !dr.cells.empty() && g_presentIndex - dr.orphanAt > 240) {   // the game emptied its grass (a load, a journey): ours went with it
        bool lost = false; for (auto& c : dr.cells) if (!c->leaving && !c->kept.empty()) { lost = Orphan(c->kept[0].shape); break; } dr.orphanAt = g_presentIndex; static int twice = 0; twice = lost ? twice + 1 : 0; if (twice > 1) { twice = 0; for (auto& c : dr.cells) c->leaving = true; dr.x = 1 << 20; Log("grass: the game's grass was emptied; ours is set out again"); } }
    if (out && (p.x != dr.x || p.y != dr.y)) {
        dr.x = p.x; dr.y = p.y; const int r = dr.radius; auto want = [&](int x, int y) { const int dx = abs(x - p.x), dy = abs(y - p.y), d = dx > dy ? dx : dy; return d > 2 && d <= r; };
        for (auto& c : dr.cells) if (!want(c->x, c->y)) c->leaving = true;
        for (int y = p.y - r; y <= p.y + r; ++y) for (int x = p.x - r; x <= p.x + r; ++x) { if (!want(x, y)) continue; bool have = false; for (auto& c : dr.cells) if (c->x == x && c->y == y && !c->leaving) { have = true; break; } if (have) continue;
            auto it = dr.index.find(Key(p.worldId, x, y)); if (it == dr.index.end()) continue; const FileCell* f = reinterpret_cast<const FileCell*>(it->second); if (!f->types) continue; auto c = std::make_unique<Cell>(); c->x = x; c->y = y; c->types = f->types; c->next = it->second + sizeof(FileCell); dr.cells.push_back(std::move(c)); }
    }
    Step(0.15); dr.ms += NowMs() - t0; (void)loadHold;
    static UINT64 said = 0; if (g_presentIndex - said >= 600) { said = g_presentIndex; size_t kept = 0; for (auto& c : dr.cells) kept += c->kept.size(); Log("grass beyond the loaded cells: %zu cells, %zu patches there now; %llu added, %llu removed so far; %.4f ms a frame", dr.cells.size(), kept, dr.added, dr.removed, dr.ms / 600); dr.ms = 0; }
}
}   // namespace fargrass
