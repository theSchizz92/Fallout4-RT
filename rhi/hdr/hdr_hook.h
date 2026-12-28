// HDR output: the hook that puts the replacement tone-map and colour-table shaders in place of the game's
// (docs/port/hdr_output.md). Part of hdr_out.inl, kept apart so that rhi\hdr\test\chain_test.cpp can run it together
// with the GGX hook (rhi\lighting\ggx_hook.cpp), which patches the same entry of the device's function table.
//
// Both hooks keep what the entry held when they patched it and call that for everything they do not replace, so they
// chain in either order: the one installed later sees the game's bytecode first. Their shaders are different ones (no
// hash is in both tables); if one ever were, the hook installed later would replace it and the earlier one would be
// handed bytecode it does not know.
//
// The entry is patched once. The table belongs to the device's class, not to one device, so a second device shows the
// same table; patching again after another hook has been put on top of this one would store that hook as "the real
// function", and it calls back into this one: an endless loop.
//
// With F4RHI_DXIL=1 (the DXIL package, rhi\native\n11_dxil.h) the replacement still wins for these three shaders: the
// package finds its entries by a hash of the bytecode the layer's CreatePixelShader is given, and this hook sits in
// front of that call, so the layer is given the replacement, finds no entry for it, and makes those pipelines from
// DXBC (Context::Pipeline uses DXIL only when every stage has an entry; the log counts them under "on the originals
// because a stage had none"). Read in the source; not run with a package.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include "hdr_shaders.h"   // kHdrGameShaders, HdrFnv

struct HdrHookRow { unsigned long long hash; size_t size; const char* name; };
static const HdrHookRow* HdrHookDefaultRows()
{
    static const HdrHookRow rows[3] = { { kHdrGameShaders[0].hash, kHdrGameShaders[0].size, kHdrGameShaders[0].name }, { kHdrGameShaders[1].hash, kHdrGameShaders[1].size, kHdrGameShaders[1].name },
                                        { kHdrGameShaders[2].hash, kHdrGameShaders[2].size, kHdrGameShaders[2].name } };
    return rows;
}
static struct HdrHook {
    void* realCreate = nullptr;                      // what entry 15 held when it was patched (the device's own function, or another hook)
    const HdrHookRow* rows = HdrHookDefaultRows();   // the three shaders looked for (a test gives its own)
    Microsoft::WRL::ComPtr<ID3DBlob> blob[3];        // their replacements; null: that one is left alone
    std::atomic<long> replaced[3]; std::atomic<long> refused{ 0 };
    void (*say)(const char* fmt, ...) = nullptr;
    void (*made)(ID3D11PixelShader*) = nullptr;      // told of each replaced tone map (the classic mode reads the exposure at its draw)
} g_hdrHook;

typedef HRESULT (STDMETHODCALLTYPE* HdrCreatePsFn)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader**);
static HRESULT STDMETHODCALLTYPE HdrOutCreatePixel(ID3D11Device* device, const void* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11PixelShader** out)
{
    HdrHook& k = g_hdrHook; HdrCreatePsFn real = reinterpret_cast<HdrCreatePsFn>(k.realCreate);
    if (code && out) for (int i = 0; i < 3; ++i) {
        if (size != k.rows[i].size || !k.blob[i] || HdrFnv(code, size) != k.rows[i].hash) continue;
        HRESULT hr = real(device, k.blob[i]->GetBufferPointer(), k.blob[i]->GetBufferSize(), linkage, out);
        if (SUCCEEDED(hr) && k.made && i < 2) k.made(*out);
        if (SUCCEEDED(hr)) { if (k.replaced[i]++ == 0 && k.say) k.say("HDR output: the game's %s pixel shader is replaced", k.rows[i].name); return hr; }
        ++k.refused; if (k.say) k.say("HDR output: the replacement of %s was refused (0x%08lx); the game's shader stays", k.rows[i].name, hr); break;
    }
    return real(device, code, size, linkage, out);
}
// ID3D11Device::CreatePixelShader is entry 15 of the device's function table (as rhi\lighting\ggx_hook.cpp has it).
// True when the hook is in place (now or from an earlier call).
static bool HdrHookInstall(ID3D11Device* device)
{
    if (g_hdrHook.realCreate) return true;   // once (see the top of this file)
    if (!device) return false;
    void** table = *reinterpret_cast<void***>(device); DWORD old = 0;
    if (table[15] == (void*)HdrOutCreatePixel || !VirtualProtect(&table[15], sizeof(void*), PAGE_READWRITE, &old)) return false;
    g_hdrHook.realCreate = table[15]; table[15] = (void*)HdrOutCreatePixel; VirtualProtect(&table[15], sizeof(void*), old, &old);
    return true;
}
