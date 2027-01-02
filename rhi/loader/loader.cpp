// X3DAudio1_7.dll beside Fallout4.exe: starts f4rhi.dll inside the player's own, unchanged game (rhi\hooks), so that nobody has to build a program
// of their own. The game loads this name from its own folder before Windows' copy. It asks it for two functions of 3D sound: both go on to Windows' copy.
// The renderer starts when the game's C runtime begins (its call of _initterm_e): the program is complete in memory by then, and none of the game's own
// code has run. The place in the import table is put back at once. Without f4rhi.dll, or in another version of the game, the game runs as it always did.
#include <windows.h>
#include <string.h>
#include <stdio.h>
#include <stddef.h>
#include "runtime12.inl"

static HMODULE g_self;
static bool Beside(wchar_t (&p)[MAX_PATH + 32], const wchar_t* name)   // the full name of a file in this DLL's own folder
{
    const DWORD n = GetModuleFileNameW(g_self, p, MAX_PATH); wchar_t* const at = n && n < MAX_PATH ? wcsrchr(p, L'\\') : nullptr;
    return at && !wcscpy_s(at + 1, MAX_PATH + 32 - (at + 1 - p), name);
}
// The next one in line: another mod's file of this name, which the setup keeps as X3DAudio1_7_mod.dll (HRTF sound mods come this way), else Windows' own.
static HMODULE Next()
{
    static HMODULE dll; wchar_t p[MAX_PATH + 32]; if (dll) return dll;
    if (Beside(p, L"X3DAudio1_7_mod.dll")) dll = LoadLibraryW(p);
    if (!dll) { const UINT n = GetSystemDirectoryW(p, MAX_PATH); if (n && n < MAX_PATH) { wcscat_s(p, L"\\X3DAudio1_7.dll"); dll = LoadLibraryW(p); } }
    return dll;
}
static FARPROC Windows_(const char* name)
{
    const FARPROC f = Next() ? GetProcAddress(Next(), name) : nullptr;
    if (!f) { MessageBoxA(nullptr, "Windows' own X3DAudio1_7.dll is missing. Install Microsoft's \"DirectX End-User Runtimes (June 2010)\", then start the game again.", "Fallout 4", MB_ICONERROR); ExitProcess(1); }
    return f;
}
extern "C" void WINAPIV Calculate(const void* instance, const void* listener, const void* emitter, UINT32 flags, void* settings)
{
    static auto f = reinterpret_cast<void(WINAPIV*)(const void*, const void*, const void*, UINT32, void*)>(Windows_("X3DAudioCalculate")); f(instance, listener, emitter, flags, settings);
}
extern "C" void WINAPIV Initialize(UINT32 speakers, float speedOfSound, void* instance)
{
    static auto f = reinterpret_cast<void(WINAPIV*)(UINT32, float, void*)>(Windows_("X3DAudioInitialize")); f(speakers, speedOfSound, instance);
}

typedef int(__cdecl* Init)(void** first, void** last);
static Init* g_place; static Init g_initterm;
static void Put(Init f) { DWORD old; if (VirtualProtect(g_place, sizeof *g_place, PAGE_READWRITE, &old)) { *g_place = f; VirtualProtect(g_place, sizeof *g_place, old, &old); } }
static int __cdecl Begin(void** first, void** last)
{
    Put(g_initterm); wchar_t p[MAX_PATH + 32]; Next();   // (another mod's file is there from the start, as without us)
    if (Beside(p, L"f4rhi.dll") && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) {
        wchar_t core[MAX_PATH + 32]; if (Beside(core, L"D3D12\\D3D12Core.dll")) if (const char* const said = runtime12::Start(core)) SetEnvironmentVariableA("F4RHI_RUNTIME_SAID", said);   // (f4rhi.log repeats it)
        if (const HMODULE f4rhi = LoadLibraryW(p)) { if (const auto hook = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(f4rhi, "F4RHI_HookGame"))) if (hook()) SetProcessDPIAware(); }   // (screen sizes in real pixels: the game's own program does not ask for them)
        else { wchar_t t[360]; swprintf_s(t, L"Fallout 4 RT could not start: Windows could not load f4rhi.dll (error %lu). Another graphics mod in the game folder (d3d11.dll, dxgi.dll) or a virus scanner can be the cause.\n\nThe game now starts without ray tracing.", GetLastError()); MessageBoxW(nullptr, t, L"Fallout 4 RT", MB_ICONWARNING | MB_SETFOREGROUND); }
    }
    return g_initterm(first, last);
}
static Init* Place()   // where the game's import table holds the address of _initterm_e
{
    char* const exe = reinterpret_cast<char*>(GetModuleHandleW(nullptr)); const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT]; if (!d.VirtualAddress) return nullptr;
    for (const auto* i = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(exe + d.VirtualAddress); i->Name; ++i) {
        if ((_stricmp(exe + i->Name, "MSVCR110.dll") && _stricmp(exe + i->Name, "api-ms-win-crt-runtime-l1-1-0.dll")) || !i->OriginalFirstThunk) continue;   // (1.10.163; 1.11.240)
        const auto* n = reinterpret_cast<const IMAGE_THUNK_DATA64*>(exe + i->OriginalFirstThunk); auto* a = reinterpret_cast<IMAGE_THUNK_DATA64*>(exe + i->FirstThunk);
        for (; n->u1.AddressOfData; ++n, ++a) if (!IMAGE_SNAP_BY_ORDINAL64(n->u1.Ordinal) && !strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(exe + n->u1.AddressOfData)->Name, "_initterm_e")) return reinterpret_cast<Init*>(&a->u1.Function);
    }
    return nullptr;
}
BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) { g_self = self; DisableThreadLibraryCalls(self); g_place = Place(); if (g_place) { g_initterm = *g_place; Put(Begin); } }
    return TRUE;
}
