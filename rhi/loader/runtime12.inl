// FSR 4 on Windows 10. AMD's machine-learning upscaler needs Shader Model 6.6. Windows 11 has it; Windows 10 stops at 6.5 unless the program
// brings Microsoft's newer Direct3D 12 runtime (D3D12Core.dll of the Agility SDK), and AMD's library then offers only FSR 3.1 and 2 (issue 49).
// A program names such a runtime by two exports, D3D12SDKVersion and D3D12SDKPath; Windows' d3d12.dll reads them while it is being loaded.
// Fallout4.exe has neither. So d3d12.dll is loaded here, before f4rhi.dll does it, and while that lasts the program's export table in memory is
// one with these two names. Then one question whether a device can be made; if not, d3d12.dll is let go and loaded anew with Windows' own runtime.
// Only on Windows 10, with an AMD card and no NVIDIA card, with .\D3D12\D3D12Core.dll beside the game. F4RHI_AGILITY=0: never; =1: on every Windows and card (to try it).
#pragma once
namespace runtime12 {
static UINT FileSdk(const wchar_t* file)   // 1.621.x.y -> 621; 0: no such file, or not a released one (700 and up are previews for developers)
{
    const HMODULE m = LoadLibraryExW(file, nullptr, LOAD_LIBRARY_AS_DATAFILE); if (!m) return 0; UINT v = 0;
    const HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16)); const DWORD n = r ? SizeofResource(m, r) : 0; const HGLOBAL h = r ? LoadResource(m, r) : nullptr; const DWORD* const p = h ? static_cast<const DWORD*>(LockResource(h)) : nullptr;
    for (DWORD i = 0; p && i + 4 < n / 4 && i < 32; ++i) if (p[i] == 0xfeef04bd) { if (HIWORD(p[i + 2]) == 1) v = LOWORD(p[i + 2]); break; }
    FreeLibrary(m); return v >= 600 && v < 700 ? v : 0;
}
static DWORD WindowsBuild() { using Fn = LONG(WINAPI*)(OSVERSIONINFOW*); OSVERSIONINFOW v = { sizeof v }; const auto f = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")); return f && !f(&v) ? v.dwBuildNumber : 0; }
static bool Amd() { bool amd = false; DISPLAY_DEVICEW d = { sizeof d }; for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); ++i, d.cb = sizeof d) { if (wcsstr(d.DeviceID, L"VEN_10DE")) return false; amd |= wcsstr(d.DeviceID, L"VEN_1002") != nullptr; } return amd; }   // (an NVIDIA card beside a Ryzen with graphics of its own: no)
struct Table { IMAGE_EXPORT_DIRECTORY d; DWORD names[2]; WORD ordinals[2]; char module[16], path[16], version[16]; DWORD functions[2]; UINT sdk; char where[12]; const char* whereAt; };   // (the part up to `functions` is the directory: an address inside it would be read as a name elsewhere)
static Table* Near(char* exe)   // within 2 GB above the program: the table's addresses are distances from its start
{
    for (char* p = exe + 0x10000000; p < exe + 0x70000000; p += 0x100000) if (void* m = VirtualAlloc(p, sizeof(Table), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) return static_cast<Table*>(m);
    return nullptr;
}
// Returns a word on what was done, nullptr when there was nothing to do. `add`: for the test, a version that does not fit the file.
static const char* Start(const wchar_t* file, UINT add = 0)
{
    char e[4] = ""; GetEnvironmentVariableA("F4RHI_AGILITY", e, sizeof e); if (e[0] == '0' || (e[0] != '1' && (WindowsBuild() >= 20348 || !Amd()))) return nullptr;
    if (GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES) return "no D3D12\\D3D12Core.dll beside the game"; if (GetModuleHandleW(L"d3d12.dll")) return "d3d12.dll was loaded already, by another program's part";
    const UINT v = FileSdk(file); if (!v) return "D3D12\\D3D12Core.dll is not a released version"; char* const exe = reinterpret_cast<char*>(GetModuleHandleW(nullptr)); Table* const t = Near(exe); if (!t) return "no room near the program";
    auto* const nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(exe + reinterpret_cast<IMAGE_DOS_HEADER*>(exe)->e_lfanew); IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    const auto rva = [exe](const void* p) { return static_cast<DWORD>(static_cast<const char*>(p) - exe); };
    strcpy_s(t->module, "Fallout4.exe"); strcpy_s(t->path, "D3D12SDKPath"); strcpy_s(t->version, "D3D12SDKVersion"); strcpy_s(t->where, ".\\D3D12\\"); t->whereAt = t->where; t->sdk = v + add;
    t->d.Name = rva(t->module); t->d.Base = 1; t->d.NumberOfFunctions = t->d.NumberOfNames = 2; t->d.AddressOfFunctions = rva(t->functions); t->d.AddressOfNames = rva(t->names); t->d.AddressOfNameOrdinals = rva(t->ordinals);
    t->names[0] = rva(t->path); t->names[1] = rva(t->version); t->ordinals[0] = 0; t->ordinals[1] = 1; t->functions[0] = rva(&t->whereAt); t->functions[1] = rva(&t->sdk);   // (names in alphabetical order)
    wchar_t sys[MAX_PATH + 16]; const UINT n = GetSystemDirectoryW(sys, MAX_PATH); if (!n || n >= MAX_PATH || wcscat_s(sys, L"\\d3d12.dll")) return "no system folder";
    const IMAGE_DATA_DIRECTORY was = dir; DWORD old; if (!VirtualProtect(&dir, sizeof dir, PAGE_READWRITE, &old)) return "the program's head cannot be written";
    dir.VirtualAddress = rva(t); dir.Size = offsetof(Table, functions); const HMODULE lib = LoadLibraryW(sys); dir = was; VirtualProtect(&dir, sizeof dir, old, &old);
    if (!lib) return "d3d12.dll could not be loaded";
    static const GUID device = { 0x189819f1, 0x1db6, 0x4b57, { 0xbe, 0x54, 0x18, 0x21, 0x33, 0x9b, 0x85, 0xf7 } };   // ID3D12Device
    const auto make = reinterpret_cast<HRESULT(WINAPI*)(IUnknown*, int, const GUID&, void**)>(GetProcAddress(lib, "D3D12CreateDevice"));
    if (make && SUCCEEDED(make(nullptr, 0xb000, device, nullptr))) return "the newer runtime beside the game is in use";   // (asks only; the table stays, d3d12.dll may look at the path again)
    FreeLibrary(lib); return "the newer runtime beside the game makes no device here; Windows' own stays";
}
}
