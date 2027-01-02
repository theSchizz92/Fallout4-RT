// GGX lighting: replacement shaders in place of the game's own. See ggx_hook.h.
#include "ggx_hook.h"
#include "../options/options.h"   // f4opt::Env: F4RHI_GGX may come from f4rhi.ini
#include <windows.h>
#include <atomic>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <unordered_map>
#include <vector>

// The set built into the DLL: kGgxEmbeddedPack, written by rhi/lighting/make_table.ps1 into .local\ggx\table\ (our
// own compiled shaders, so it is generated, not committed). Without it the DLL still builds; packs can be named in
// F4RHI_GGX_PACKS.
#if defined(__has_include)
#if __has_include("ggx_table.h")
#include "ggx_table.h"
#define GGX_HAS_TABLE 1
#endif
#endif

namespace {

// ---- pack: "GGXPACK1", uint32 count, rows, bytecode ------------------------------------------------------------
#pragma pack(push, 1)
struct PackRow { unsigned long long originalHash; unsigned originalSize, compute, offset, size; char name[40]; };
#pragma pack(pop)
struct Set
{
    std::string label;
    std::vector<unsigned char> owned;       // a pack read from a file
    const unsigned char* data = nullptr; size_t size = 0;
    std::unordered_map<unsigned long long, const PackRow*> rows;
};

void (*g_log)(const char*) = nullptr;
int g_mode = 0;
std::vector<Set> g_sets;
int g_startSet = 0;
std::atomic<int> g_state{ 0 };              // comparison mode: 0 the game's shaders, n = set n - 1
std::atomic<unsigned> g_seenPixel{ 0 }, g_seenCompute{ 0 }, g_created{ 0 }, g_failed{ 0 }, g_swaps{ 0 };
unsigned long long g_frame = 0;

void Say(const char* fmt, ...)
{
    if (!g_log) return;
    char line[512]; va_list a; va_start(a, fmt); vsnprintf(line, sizeof line, fmt, a); va_end(a);
    g_log(line);
}

unsigned long long Fnv1a(const void* p, size_t n)
{
    unsigned long long h = 0xcbf29ce484222325ull; const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001b3ull; }
    return h;
}

bool ParseSet(Set& s)
{
    if (s.size < 12 || memcmp(s.data, "GGXPACK1", 8) != 0) return false;
    unsigned count; memcpy(&count, s.data + 8, 4);
    if (12 + (size_t)count * sizeof(PackRow) > s.size) return false;
    const PackRow* rows = (const PackRow*)(s.data + 12);
    for (unsigned i = 0; i < count; ++i)
    {
        if ((size_t)rows[i].offset + rows[i].size > s.size || rows[i].size < 32) return false;
        s.rows[rows[i].originalHash] = &rows[i];
    }
    return count != 0;
}

// which of the expected originals have been seen (by hash, over all sets)
SRWLOCK g_lock = SRWLOCK_INIT;
std::unordered_map<unsigned long long, unsigned> g_seen;                          // hash -> times created
std::unordered_map<ID3D11DeviceChild*, std::vector<ID3D11DeviceChild*>> g_alternatives;   // original -> one per set (may be null)
size_t g_expected = 0;

void NoteSeen(unsigned long long hash, int kind)
{
    AcquireSRWLockExclusive(&g_lock);
    unsigned& n = g_seen[hash];
    if (n++ == 0) (kind ? g_seenCompute : g_seenPixel)++;
    ReleaseSRWLockExclusive(&g_lock);
}

const PackRow* Find(int set, int kind, unsigned long long hash, size_t size)
{
    if (set < 0 || set >= (int)g_sets.size()) return nullptr;
    auto it = g_sets[set].rows.find(hash);
    if (it == g_sets[set].rows.end()) return nullptr;
    const PackRow* r = it->second;
    return (r->originalSize == size && (int)r->compute == kind) ? r : nullptr;
}

// ---- function-table hooks ------------------------------------------------------------------------------------------
// Slots of ID3D11Device and ID3D11DeviceContext (d3d11.h order).
enum { kCreatePixelShader = 15, kCreateComputeShader = 18, kCreateDeferredContext = 27, kPSSetShader = 9, kCSSetShader = 69 };
struct Patched { void** table; int slot; void* original; };
Patched g_patched[32]; std::atomic<int> g_patchedCount{ 0 };

void* Original(void* object, int slot)
{
    void** table = *(void***)object; int n = g_patchedCount.load();
    for (int i = 0; i < n; ++i) if (g_patched[i].table == table && g_patched[i].slot == slot) return g_patched[i].original;
    return nullptr;
}
bool Patch(void* object, int slot, void* hook)
{
    void** table = *(void***)object;
    if (table[slot] == hook) return true;
    if (Original(object, slot)) return true;   // patched before, and another hook (HDR output, rhi\hdr\hdr_hook.h) has since been put on top: it calls this one. Patching again would cut it out of the chain
    int n = g_patchedCount.load();
    if (n >= (int)(sizeof g_patched / sizeof g_patched[0])) return false;
    DWORD old = 0;
    if (!VirtualProtect(&table[slot], sizeof(void*), PAGE_READWRITE, &old)) { Say("ggx: function table of %p not writable (error %lu)", object, GetLastError()); return false; }
    g_patched[n] = { table, slot, table[slot] }; g_patchedCount = n + 1;     // recorded before the entry changes
    table[slot] = hook;
    VirtualProtect(&table[slot], sizeof(void*), old, &old);
    return true;
}

void (*g_replaced)(const void*, size_t, const void*, size_t) = nullptr;   // Ggx_OnReplace
typedef HRESULT (STDMETHODCALLTYPE* CreateShaderFn)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11DeviceChild**);
typedef void (STDMETHODCALLTYPE* SetShaderFn)(ID3D11DeviceContext*, ID3D11DeviceChild*, ID3D11ClassInstance* const*, UINT);
typedef HRESULT (STDMETHODCALLTYPE* CreateDeferredFn)(ID3D11Device*, UINT, ID3D11DeviceContext**);

HRESULT CreateHooked(int kind, int slot, ID3D11Device* device, const void* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11DeviceChild** out)
{
    CreateShaderFn real = (CreateShaderFn)Original(device, slot);
    if (!code || !size || !out || g_sets.empty()) return real(device, code, size, linkage, out);
    unsigned long long hash = Fnv1a(code, size);
    bool known = false;
    for (int s = 0; s < (int)g_sets.size() && !known; ++s) known = Find(s, kind, hash, size) != nullptr;
    if (!known) return real(device, code, size, linkage, out);
    NoteSeen(hash, kind);
    if (g_mode == 1)
    {
        const PackRow* r = Find(g_startSet, kind, hash, size);
        if (r)
        {
            HRESULT hr = real(device, g_sets[g_startSet].data + r->offset, r->size, linkage, out);
            if (SUCCEEDED(hr)) { g_created++; if (g_replaced) g_replaced(code, size, g_sets[g_startSet].data + r->offset, r->size); return hr; }
            g_failed++; Say("ggx: replacement %s was refused (0x%08lx); the game's shader stays", r->name, hr);
        }
        return real(device, code, size, linkage, out);
    }
    HRESULT hr = real(device, code, size, linkage, out);
    if (FAILED(hr) || !*out) return hr;
    std::vector<ID3D11DeviceChild*> made(g_sets.size(), nullptr);
    for (int s = 0; s < (int)g_sets.size(); ++s)
    {
        const PackRow* r = Find(s, kind, hash, size);
        if (!r) continue;
        HRESULT h2 = real(device, g_sets[s].data + r->offset, r->size, linkage, &made[s]);
        if (SUCCEEDED(h2)) g_created++; else { made[s] = nullptr; g_failed++; Say("ggx: replacement %s of set %d was refused (0x%08lx)", r->name, s, h2); }
    }
    (*out)->AddRef();       // kept for the run, so that its address can never come back as another shader
    AcquireSRWLockExclusive(&g_lock); g_alternatives[*out] = std::move(made); ReleaseSRWLockExclusive(&g_lock);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreatePixel(ID3D11Device* d, const void* c, SIZE_T n, ID3D11ClassLinkage* l, ID3D11DeviceChild** o) { return CreateHooked(0, kCreatePixelShader, d, c, n, l, o); }
HRESULT STDMETHODCALLTYPE HookCreateCompute(ID3D11Device* d, const void* c, SIZE_T n, ID3D11ClassLinkage* l, ID3D11DeviceChild** o) { return CreateHooked(1, kCreateComputeShader, d, c, n, l, o); }

void STDMETHODCALLTYPE HookPSSet(ID3D11DeviceContext* c, ID3D11DeviceChild* shader, ID3D11ClassInstance* const* instances, UINT count)
{
    ((SetShaderFn)Original(c, kPSSetShader))(c, Ggx_Resolve(shader), instances, count);
}
void STDMETHODCALLTYPE HookCSSet(ID3D11DeviceContext* c, ID3D11DeviceChild* shader, ID3D11ClassInstance* const* instances, UINT count)
{
    ((SetShaderFn)Original(c, kCSSetShader))(c, Ggx_Resolve(shader), instances, count);
}
void HookContext(ID3D11DeviceContext* context)
{
    if (g_mode != 2 || !context) return;
    Patch(context, kPSSetShader, (void*)HookPSSet); Patch(context, kCSSetShader, (void*)HookCSSet);
}
HRESULT STDMETHODCALLTYPE HookCreateDeferred(ID3D11Device* d, UINT flags, ID3D11DeviceContext** out)
{
    HRESULT hr = ((CreateDeferredFn)Original(d, kCreateDeferredContext))(d, flags, out);
    if (SUCCEEDED(hr) && out && *out) HookContext(*out);        // a deferred context may be another class with its own table
    return hr;
}

} // namespace

int Ggx_Init(void (*log)(const char* line))
{
    g_log = log;
    char v[16] = "";
    if (!f4opt::Env("F4RHI_GGX", v, sizeof v) || (v[0] != '1' && v[0] != '2')) { g_mode = 0; return 0; }
    g_mode = v[0] - '0';
#ifdef GGX_HAS_TABLE
    { Set s; s.label = "built in"; s.data = kGgxEmbeddedPack; s.size = sizeof kGgxEmbeddedPack; if (ParseSet(s)) g_sets.push_back(std::move(s)); else Say("ggx: the built-in shader table is damaged"); }
#endif
    static char packs[4096];
    DWORD n = GetEnvironmentVariableA("F4RHI_GGX_PACKS", packs, sizeof packs);
    if (n && n < sizeof packs)
    {
        for (char* at = packs; at && *at;)
        {
            char* end = strchr(at, ';'); if (end) *end = 0;
            if (*at)
            {
                Set s; s.label = at; FILE* f = nullptr; if (fopen_s(&f, at, "rb")) f = nullptr;
                if (f) { fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET); if (len > 0) { s.owned.resize((size_t)len); if (fread(s.owned.data(), 1, (size_t)len, f) != (size_t)len) s.owned.clear(); } fclose(f); }
                s.data = s.owned.data(); s.size = s.owned.size();
                if (s.size) { g_sets.push_back(std::move(s)); Set& kept = g_sets.back(); kept.data = kept.owned.data(); if (!ParseSet(kept)) { Say("ggx: %s is not a shader pack", at); g_sets.pop_back(); } }
                else Say("ggx: cannot read %s", at);
            }
            at = end ? end + 1 : nullptr;
        }
    }
    // the rows hold pointers into each set's data: fix them up now that the vector no longer moves
    for (Set& s : g_sets) { s.data = s.owned.empty() ? s.data : s.owned.data(); s.rows.clear(); ParseSet(s); }
    if (g_sets.empty()) { Say("ggx: F4RHI_GGX=%d but no replacement shaders (the DLL was built without rhi/lighting/make_table.ps1's table and F4RHI_GGX_PACKS names none); off", g_mode); g_mode = 0; return 0; }
    if (GetEnvironmentVariableA("F4RHI_GGX_SET", v, sizeof v)) g_startSet = atoi(v);
    if (g_startSet < 0 || g_startSet >= (int)g_sets.size()) g_startSet = 0;
    std::unordered_map<std::string, int> all; for (Set& s : g_sets) for (auto& r : s.rows) all[std::string(r.second->name, strnlen(r.second->name, sizeof r.second->name))] = 1;   // by name: a set holds a shader once for each version of the game
    g_expected = all.size();
    g_state = g_mode == 2 ? g_startSet + 1 : 0;
    for (size_t i = 0; i < g_sets.size(); ++i) Say("ggx: set %zu: %zu replacement shaders (%s)", i, g_sets[i].rows.size(), g_sets[i].label.c_str());
    Say(g_mode == 1 ? "ggx: on, set %d, fixed for the run (F4RHI_GGX=1)" : "ggx: comparison mode, starting on set %d; numpad + steps through the game's shaders and the %zu set(s) (F4RHI_GGX=2)", g_startSet, g_sets.size());
    return g_mode;
}

void Ggx_Attach(ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (!g_mode || !device) return;
    bool ok = Patch(device, kCreatePixelShader, (void*)HookCreatePixel) && Patch(device, kCreateComputeShader, (void*)HookCreateCompute);
    if (g_mode == 2) { ok = Patch(device, kCreateDeferredContext, (void*)HookCreateDeferred) && ok; HookContext(context); }
    Say("ggx: device %p hooked%s", (void*)device, ok ? "" : " (incomplete: see above)");
}

bool Ggx_Lookup(int kind, const void* code, size_t size, int set, const void** replacement, size_t* replacementSize, const char** name)
{
    if (!g_mode || !code || !size) return false;
    unsigned long long hash = Fnv1a(code, size);
    const PackRow* r = Find(set < 0 ? g_startSet : set, kind, hash, size);
    if (!r) return false;
    NoteSeen(hash, kind);
    const Set& s = g_sets[set < 0 ? g_startSet : set];
    if (replacement) *replacement = s.data + r->offset;
    if (replacementSize) *replacementSize = r->size;
    if (name) *name = r->name;
    return true;
}

ID3D11DeviceChild* Ggx_Resolve(ID3D11DeviceChild* shader)
{
    int state = g_state.load(std::memory_order_relaxed);
    if (state <= 0 || !shader) return shader;
    ID3D11DeviceChild* other = nullptr;
    AcquireSRWLockShared(&g_lock);
    auto it = g_alternatives.find(shader);
    if (it != g_alternatives.end() && state - 1 < (int)it->second.size()) other = it->second[state - 1];
    ReleaseSRWLockShared(&g_lock);
    if (!other) return shader;
    g_swaps.fetch_add(1, std::memory_order_relaxed);
    return other;
}

int Ggx_Sets() { return (int)g_sets.size(); }

void Ggx_OnReplace(void (*replaced)(const void* original, size_t originalSize, const void* replacement, size_t size)) { g_replaced = replaced; }

void Ggx_Stats(unsigned* seen, unsigned* expected, unsigned* created, unsigned* refused)
{
    if (seen) *seen = g_seenPixel.load() + g_seenCompute.load();
    if (expected) *expected = (unsigned)g_expected;
    if (created) *created = g_created.load();
    if (refused) *refused = g_failed.load();
}

int Ggx_Select(int state)
{
    if (g_mode != 2) return g_mode == 1 ? g_startSet + 1 : 0;
    int count = (int)g_sets.size() + 1;
    if (state < 0) state = (g_state.load() + 1) % count;
    if (state >= count) state = 0;
    g_state = state;
    if (state) Say("ggx: now set %d (%s)", state - 1, g_sets[state - 1].label.c_str()); else Say("ggx: now the game's own shaders");
    return state;
}

void Ggx_Frame()
{
    if (!g_mode) return;
    ++g_frame;
    if (g_mode == 2)
    {
        static bool was = false; bool down = (GetAsyncKeyState(VK_ADD) & 0x8000) != 0;
        if (down && !was) Ggx_Select(-1);
        was = down;
    }
    // the game loads its shader package before the first frames; say once what was found, and again if it changes
    static unsigned said = ~0u; unsigned seen = g_seenPixel.load() + g_seenCompute.load();
    if ((g_frame == 120 || (g_frame > 120 && g_frame % 600 == 0)) && seen != said)
    {
        said = seen;
        Say("ggx: %u of %zu expected shaders seen (%u pixel, %u compute); %u replacements created, %u refused; %u swapped binds so far",
            seen, g_expected, g_seenPixel.load(), g_seenCompute.load(), g_created.load(), g_failed.load(), g_swaps.load());
    }
}
