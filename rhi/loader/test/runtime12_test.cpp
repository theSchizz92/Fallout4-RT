// The newer Direct3D 12 runtime beside the program in place of Windows' own (loader/runtime12.inl). runtime12_test [add to the version], F4RHI_AGILITY=1 on
// Windows 11. Needs D3D12\D3D12Core.dll beside it. Prints which runtime a program gets afterwards; with a version that does not fit it has to be Windows' own.
#include <windows.h>
#include <stdio.h>
#include <stddef.h>
#include <d3d12.h>
#include "../runtime12.inl"
extern "C" __declspec(dllexport) int SomethingOfTheProgram = 7;   // the program's own table: back afterwards?
int main(int n, char** a)
{
    wchar_t p[MAX_PATH + 32]; GetModuleFileNameW(nullptr, p, MAX_PATH); wcscpy_s(wcsrchr(p, L'\\') + 1, 40, L"D3D12\\D3D12Core.dll"); LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    const char* what = runtime12::Start(p, n > 1 ? atoi(a[1]) : 0); QueryPerformanceCounter(&t1); printf("%s (%.0f ms); Windows build %lu, AMD %d, file's version %u\n", what ? what : "nothing to do", 1000.0 * (t1.QuadPart - t0.QuadPart) / f.QuadPart, runtime12::WindowsBuild(), runtime12::Amd(), runtime12::FileSdk(p));
    const auto make = (PFN_D3D12_CREATE_DEVICE)GetProcAddress(LoadLibraryW(L"d3d12.dll"), "D3D12CreateDevice"); ID3D12Device* d = nullptr; HRESULT hr = make(nullptr, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), (void**)&d);
    if (FAILED(hr)) { printf("FAIL: no device afterwards, 0x%08lx\n", hr); return 1; } char core[MAX_PATH] = "not loaded"; if (HMODULE m = GetModuleHandleA("D3D12Core.dll")) GetModuleFileNameA(m, core, MAX_PATH);
    D3D12_FEATURE_DATA_SHADER_MODEL s = { D3D_SHADER_MODEL_6_6 }; hr = d->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &s, sizeof s);
    const auto* own = (const int*)GetProcAddress(GetModuleHandleW(nullptr), "SomethingOfTheProgram"); printf("runtime %s; shader model %x; the program's own exports %s\n", core, SUCCEEDED(hr) ? s.HighestShaderModel : 0, own && *own == 7 && !GetProcAddress(GetModuleHandleW(nullptr), "D3D12SDKVersion") ? "back" : "FAIL: not back"); return 0;
}
