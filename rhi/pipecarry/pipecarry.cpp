// pipecarry.cpp: a pipeline file (native\n11_cache.h) for a new shader package, made from files written with older ones.
//
// The pipeline file belongs to the shader package it was written with; with another package the layer starts it again,
// and every pipeline is then compiled in the draw that first needs it: 20 to 340 ms each, some 300 in the first
// minute. This program carries the DESCRIPTIONS over: each replacement shader of the old file is traced to its entry in
// the old package by its bytes, the entry's key names the original shader, and the new package's entry with that key,
// stage and original size gives the new bytes. The pipelines are then compiled once, here, on the layer's own threads
// and with its own root signatures, and written in the layer's own form (PipelineCache::Inherit, Prebuild).
//
// Nothing is guessed. A description is dropped when
//   - a replacement shader of it is not in the old package, or its original has no entry in the new one;
//   - it mixes replacements and the game's own bytecode (the layer uses replacements for all stages or for none);
//   - it is made of the game's own bytecode only, and the new package has replacements for every stage of it where the
//     old one had not (where the old one had them too, the layer chose the game's own, and does so again).
//
//   pipecarry.exe OUT NEWPACKAGE PIPES PACKAGE [PIPES PACKAGE ...]
// OUT: the file to write (it must not exist); each PIPES with the package it was written with. The first pair wins where
// two describe the same pipeline. exit 0: OUT is there, whole, and was read back.
// Build: build.ps1 beside this file (output outside the repository tree: .local\pipecarry).
#include "../native/n11.cpp"
#include <cstdint>
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "user32.lib")
using Microsoft::WRL::ComPtr; typedef std::vector<unsigned char> Bytes; typedef n11::PipelineCache PC; typedef n11::ShaderTable ST;
static void LayerLog(const char* line) { if (strstr(line, "pipeline cache") || strstr(line, "shader package")) printf("  n11: %s\n", line); }
[[noreturn]] static void Stop(const char* f, ...) { va_list a; va_start(a, f); printf("STOPPED: "); vprintf(f, a); printf("\n"); fflush(stdout); ExitProcess(1); }
static Bytes Read(const wchar_t* p)
{
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr); if (h == INVALID_HANDLE_VALUE) Stop("%ls cannot be opened (error %lu)", p, GetLastError());
    LARGE_INTEGER s = {}; GetFileSizeEx(h, &s); if (s.QuadPart > (1ll << 30)) Stop("%ls is over 1 GB", p); Bytes b((size_t)s.QuadPart); DWORD n = 0; if (!b.empty() && (!ReadFile(h, b.data(), (DWORD)b.size(), &n, nullptr) || n != b.size())) Stop("%ls cannot be read", p); CloseHandle(h); return b;
}
struct Pack {
    Bytes file; const ST::Entry* e = nullptr; UINT n = 0; UINT32 base = 0; std::unordered_map<UINT64, std::pair<UINT64, UINT>> byBytes; std::unordered_map<UINT64, UINT> byKey;   // byBytes: ShaderKeyOf(the replacement) -> check, entry
    D3D12_SHADER_BYTECODE Code(UINT i) const { return { file.data() + e[i].dxilOffset, e[i].dxilSize }; }
    void Load(const wchar_t* p)
    {
        file = Read(p); ST::Header h; if (file.size() < sizeof h) Stop("%ls is no package", p); memcpy(&h, file.data(), sizeof h);
        if (memcmp(h.magic, "N11SHD\0", 8) || h.version != ST::kVersion || (UINT64)h.entries * sizeof(ST::Entry) > file.size() - sizeof h || n11::HashWords(file.data() + sizeof h, file.size() - sizeof h) != h.contentHash) Stop("%ls is no whole package", p);
        base = (UINT32)(h.contentHash ^ h.contentHash >> 32); e = reinterpret_cast<const ST::Entry*>(file.data() + sizeof h); n = h.entries;
        for (UINT i = 0; i < n; ++i) { if ((UINT64)e[i].dxilOffset + e[i].dxilSize > file.size()) Stop("%ls: an entry points outside", p); UINT64 k[2]; n11::ShaderKeyOf(Code(i), k); byBytes[k[0]] = { k[1], i }; byKey[e[i].key] = i; }
    }
    bool Mark(UINT32 m) const { for (UINT32 x : { 0x4f420000u, 0x43540000u, 0x52540000u, 0u }) if (((base ^ x) | 1u) == m) return true; return false; }
};
// The key of a described pipeline, by the layer's own StableKey, on the description as CreateStored builds it
static bool KeyOf(const n11::StoredPipeline& s, const unsigned char* tail, const D3D12_SHADER_BYTECODE code[5], UINT64 key[2])
{
    if (s.compute) { D3D12_COMPUTE_PIPELINE_STATE_DESC d = {}; d.CS = code[0]; n11::StableKey(d, key); return true; }
    if (s.elements > 64) return false; n11::StoredElement kept[64]; D3D12_INPUT_ELEMENT_DESC el[64]; if (s.elements) memcpy(kept, tail, (size_t)s.elements * sizeof kept[0]);
    for (UINT i = 0; i < s.elements; ++i) { kept[i].name[31] = 0; D3D12_INPUT_ELEMENT_DESC& x = el[i]; x.SemanticName = kept[i].name; x.SemanticIndex = kept[i].semanticIndex; x.Format = (DXGI_FORMAT)kept[i].format; x.InputSlot = kept[i].slot; x.AlignedByteOffset = kept[i].offset; x.InputSlotClass = (D3D12_INPUT_CLASSIFICATION)kept[i].slotClass; x.InstanceDataStepRate = kept[i].stepRate; }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {}; p.VS = code[0]; p.PS = code[1]; p.HS = code[2]; p.DS = code[3]; p.GS = code[4]; p.BlendState = s.blend; p.SampleMask = s.sampleMask; p.RasterizerState = s.raster; p.DepthStencilState = s.depth;
    if (s.elements) { p.InputLayout.pInputElementDescs = el; p.InputLayout.NumElements = s.elements; } p.IBStripCutValue = (D3D12_INDEX_BUFFER_STRIP_CUT_VALUE)s.stripCut; p.PrimitiveTopologyType = (D3D12_PRIMITIVE_TOPOLOGY_TYPE)s.topologyType; p.NumRenderTargets = s.targets > 8 ? 8 : s.targets;
    for (int i = 0; i < 8; ++i) p.RTVFormats[i] = (DXGI_FORMAT)s.rtvFormats[i]; p.DSVFormat = (DXGI_FORMAT)s.dsvFormat; p.SampleDesc.Count = s.sampleCount; p.SampleDesc.Quality = s.sampleQuality; n11::StableKey(p, key); return true;
}
static void Append(Bytes& out, UINT64 key, UINT64 check, UINT32 kind, const void* desc, size_t descSize, const void* bytes, size_t size)
{
    PC::Record r; r.key = key; r.check = check; r.size = (UINT32)size; r.kind = kind; r.descSize = (UINT32)descSize; const size_t padded = descSize + (size_t)n11::AlignUp(size, 8), at = out.size(); out.resize(at + sizeof r + padded, 0);
    if (descSize) memcpy(out.data() + at + sizeof r, desc, descSize); memcpy(out.data() + at + sizeof r + descSize, bytes, size); r.sum = (UINT32)n11::HashWords(out.data() + at + sizeof r, padded); memcpy(out.data() + at, &r, sizeof r);
}
// Every whole record of a pipeline file
template<class F> static size_t Records(const Bytes& b, F f)
{
    size_t at = sizeof(PC::Header), n = 0; while (at + sizeof(PC::Record) <= b.size()) { PC::Record r; memcpy(&r, b.data() + at, sizeof r); const size_t padded = (size_t)r.descSize + (size_t)n11::AlignUp(r.size, 8); const unsigned char* body = b.data() + at + sizeof r;
        if (!r.size || (r.descSize & 7) || at + sizeof r + padded > b.size() || (UINT32)n11::HashWords(body, padded) != r.sum) break; f(r, body); at += sizeof r + padded; ++n; } return n;
}
int wmain(int argc, wchar_t** argv)
{
    if (argc < 5 || !(argc & 1)) { printf("pipecarry OUT NEWPACKAGE PIPES PACKAGE [PIPES PACKAGE ...]\n"); return 2; }
    const std::wstring out = argv[1], work = out + L".work", base = work + L"\\p.bin"; if (GetFileAttributesW(out.c_str()) != INVALID_FILE_ATTRIBUTES) Stop("%ls is there already", out.c_str());
    Pack to; to.Load(argv[2]); Bytes made; std::unordered_set<UINT64> have, shaders; PC::Header head = {}; size_t kept = 0;
    for (int a = 3; a + 1 < argc; a += 2) {
        Pack from; from.Load(argv[a + 1]); const Bytes b = Read(argv[a]); if (b.size() < sizeof(PC::Header)) Stop("%ls is no pipeline file", argv[a]); PC::Header h; memcpy(&h, b.data(), sizeof h);
        if (memcmp(h.magic, "N11PSO\0", 8) || h.version != n11::kPipelineCacheVersion) Stop("%ls: not this layer's format", argv[a]); if (!from.Mark(h.reserved)) Stop("%ls was not written with %ls (mark %08x)", argv[a], argv[a + 1], h.reserved);
        if (made.empty()) { head = h; made.assign((const unsigned char*)&h, (const unsigned char*)&h + sizeof h); } else { PC::Header x = h; x.reserved = head.reserved; if (memcmp(&x, &head, sizeof x)) Stop("%ls: another card or driver than the first file", argv[a]); }
        std::unordered_map<UINT64, std::pair<const unsigned char*, UINT32>> code; Records(b, [&](const PC::Record& r, const unsigned char* p) { if (r.kind == PC::kShaderRecord) code[r.key] = { p, r.size }; });
        size_t all = 0, moved = 0, same = 0, twice = 0, noShader = 0, unknown = 0, gone = 0, mixed = 0, replacedNow = 0;
        Records(b, [&](const PC::Record& r, const unsigned char* p) {
            if (r.kind != PC::kPipelineRecord || r.descSize < sizeof(n11::StoredPipeline)) return; ++all; n11::StoredPipeline s; memcpy(&s, p, sizeof s); if (r.descSize < sizeof s + (size_t)s.elements * sizeof(n11::StoredElement)) { ++noShader; return; }
            D3D12_SHADER_BYTECODE c[5] = {}; int stages = 0, replaced = 0, could = 0, before = 0; enum { kOk, kNone, kUnknown, kGone } bad = kOk;
            for (int i = 0; i < 5 && bad == kOk; ++i) if (s.shader[i][0]) {
                ++stages; auto f = code.find(s.shader[i][0]); if (f == code.end()) { bad = kNone; break; }
                if (n11::KeyHash::HasDxil(f->second.first, f->second.second)) {
                    ++replaced; auto o = from.byBytes.find(s.shader[i][0]); if (o == from.byBytes.end() || o->second.first != s.shader[i][1]) { bad = kUnknown; break; }
                    const ST::Entry& e = from.e[o->second.second]; auto t = to.byKey.find(e.key); if (t == to.byKey.end() || to.e[t->second].stage != e.stage || to.e[t->second].originalSize != e.originalSize || memcmp(to.e[t->second].originalSum, e.originalSum, 16)) { bad = kGone; break; }
                    c[i] = to.Code(t->second);
                } else { c[i] = { f->second.first, f->second.second }; const UINT64 own = n11::HashBytes(f->second.first, f->second.second); could += (int)to.byKey.count(own); before += (int)from.byKey.count(own); }
            }
            if (bad == kNone || !stages) { ++noShader; return; } if (bad == kUnknown) { ++unknown; return; } if (bad == kGone) { ++gone; return; } if (replaced && replaced != stages) { ++mixed; return; } if (!replaced && could == stages && before != stages) { ++replacedNow; return; }
            for (int i = 0; i < 5; ++i) n11::ShaderKeyOf(c[i], s.shader[i]); UINT64 key[2]; if (!KeyOf(s, p + sizeof s, c, key)) { ++noShader; return; } if (!have.insert(key[0]).second) { ++twice; return; }
            for (int i = 0; i < 5; ++i) if (s.shader[i][0] && shaders.insert(s.shader[i][0]).second) Append(made, s.shader[i][0], s.shader[i][1], PC::kShaderRecord, nullptr, 0, c[i].pShaderBytecode, c[i].BytecodeLength);
            Bytes d(p, p + r.descSize); memcpy(d.data(), &s, sizeof s); const UINT64 none = 0; Append(made, key[0], key[1], PC::kPipelineRecord, d.data(), d.size(), &none, sizeof none); if (key[0] == r.key) ++same; else ++moved;   // (no stored form of the driver's: Inherit takes none)
        });
        kept += moved + same; printf("%ls: %zu descriptions; carried %zu (of them %zu with the same shaders as before), had already %zu; dropped: %zu a shader is missing in the file, %zu a replacement not of that package, %zu no such entry in the new package, %zu mixed, %zu the game's own shaders that are replaced now\n", argv[a], all, moved + same, same, twice, noShader, unknown, gone, mixed, replacedNow);
    }
    if (!kept) Stop("nothing to carry over");
    if (!CreateDirectoryW(work.c_str(), nullptr)) Stop("%ls cannot be made (error %lu)", work.c_str(), GetLastError());
    { HANDLE f = CreateFileW((base + L".dxil").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr); DWORD n = 0; if (f == INVALID_HANDLE_VALUE || !WriteFile(f, made.data(), (DWORD)made.size(), &n, nullptr) || n != made.size()) Stop("the descriptions cannot be written"); CloseHandle(f); }
    // The layer itself: its device, its root signatures, its threads, its file
    for (const char* v : { "F4RHI_DXIL", "F4RHI_DXIL_FAMILY", "F4RHI_DXIL_RANGE", "F4RHI_DXIL_PSO", "F4RHI_DXIL_LOG", "N11_PREBUILD", "N11_PIPELINE_CACHE", "F4RHI_PSOSPEC", "F4RHI_PSOPLAN", "F4RHI_PSOASYNC" }) SetEnvironmentVariableA(v, nullptr); SetEnvironmentVariableA("F4RHI_DXIL_RT", "1");
    ComPtr<IDXGIFactory4> factory; ComPtr<IDXGIAdapter1> adapter, it; if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) Stop("no DXGI factory");
    for (UINT i = 0; factory->EnumAdapters1(i, &it) == S_OK; ++i, it.Reset()) { DXGI_ADAPTER_DESC1 d; it->GetDesc1(&d); LARGE_INTEGER v = {}; it->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v); if (d.VendorId == head.vendor && d.DeviceId == head.device && d.SubSysId == head.subsystem && d.Revision == head.revision && (UINT64)v.QuadPart == head.driver) { adapter = it; break; } }
    if (!adapter) Stop("the card or driver the files were written for is not in this PC: the game would start the file again anyway");
    N11_SetLog(LayerLog); N11_SetShaderPackage(argv[2]); N11_SetPipelineCache(base.c_str()); const DWORD t0 = GetTickCount();
    ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr; D3D_FEATURE_LEVEL got; if (FAILED(N11_Create(adapter.Get(), 0, nullptr, nullptr, &dev, &got, &ctx)) || !dev || !ctx) Stop("the layer made no device");
    n11::DeviceCom* d = static_cast<n11::DeviceCom*>(dev); PC& c = d->core.psoCache; if (!d->core.dxil || !d->core.extras) Stop("the package is not used on this device"); while (c.aheadRunning.load() && GetTickCount() - t0 < 600000) Sleep(5);
    const long done = c.aheadMade, failed = c.aheadFailed; c.Flush(60000); ctx->Release(); dev->Release(); printf("compiled %ld in %.1f s, the driver refused %ld\n", done, (GetTickCount() - t0) / 1000.0, failed); if (!done) Stop("nothing was compiled");
    const std::wstring res = base + L".dxil.rt"; const Bytes r = Read(res.c_str()); size_t pipes = 0, whole = 0; whole = Records(r, [&](const PC::Record& x, const unsigned char*) { if (x.kind == PC::kPipelineRecord) ++pipes; }); PC::Header h = {}; if (r.size() >= sizeof h) memcpy(&h, r.data(), sizeof h);
    if (h.driver != head.driver || !to.Mark(h.reserved) || (long)pipes != done) Stop("read back: %zu pipelines of %ld, mark %08x", pipes, done, h.reserved);
    if (!MoveFileW(res.c_str(), out.c_str())) Stop("cannot be moved to its place (error %lu)", GetLastError()); DeleteFileW((base + L".dxil").c_str()); RemoveDirectoryW(work.c_str());
    printf("DONE: %ls, %zu pipelines in %zu records, %.1f MB, mark %08x\n", out.c_str(), pipes, whole, r.size() / 1048576.0, h.reserved); fflush(stdout); ExitProcess(0);
}
