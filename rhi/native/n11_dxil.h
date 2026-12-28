// Native mode: replacement shaders. See n11_core.h and docs/port/CHANGES.md 3.2; dev notes shaders_dxc_stage1.md.
//
// The game hands the layer shader model 5 bytecode (DXBC). A package file (N11_SetShaderPackage, or the environment
// variable F4RHI_DXIL_PACKAGE) holds, for some of those shaders, the same shader built again as DXIL. The table is found
// by a hash of the ORIGINAL bytecode: the one DeviceCom::ShaderId computes for every shader anyway. A shader object
// keeps its original bytecode and what ParseShader read from it; an entry only adds a second set of bytes
// (ShaderCore::dxil), which Context::Pipeline and Context::PrepareCompute hand to Direct3D 12 when EVERY stage of the
// pipeline has one (Direct3D 12 refuses a pipeline that mixes the two kinds).
//
// The file (little-endian, every part a multiple of 8 bytes):
//   Header   64 bytes
//   Entry    64 bytes each, `entries` of them, sorted by key (strictly ascending)
//   blobs    the DXIL containers, each padded with zeros to a multiple of 8
// Header::contentHash is HashWords over everything after the header. The file is read once, whole, and stays in memory:
// ShaderCore::dxil points into it.
#pragma once
#include "n11_objects.h"

namespace n11 {

struct ShaderTable {
    enum { kVersion = 1 };
    // shaderModel: the highest model of any blob, as D3D_SHADER_MODEL (0x65: 6.5). build: the compiler flags the blobs
    // were built with, as text (logged; part of the content hash only through the blobs).
    struct Header { char magic[8]; UINT32 version, entries; UINT64 contentHash; UINT32 shaderModel, reserved; char build[32]; };
    // key: HashBytes of the original bytecode. originalSize, originalSum (bytes 4-19 of the original, the container's
    // checksum): a second and third check that the shader is the one the entry was built from. stage: n11::Stage.
    // The four masks are what the DXIL declares (register space 0); each has to be within what the original declares.
    // family: one bit per shader family (F4RHI_DXIL_FAMILY). flags: an entry with a flag this build does not know is not
    // used. kFlagExtra: the DXIL also declares bindings in register space 1, which the layer fills itself (the game knows
    // nothing of them): `extra` says which, bit 3 b1 (what is cut open: rhi\classic\cut.hlsli), bit 4 b3 (what the object of the drawn piece does: the same), bit 0 t0 (a top-level acceleration structure), bit 1 t1 (a structured buffer),
    // bit 2 b0 (constants); N11_SetExtra gives their addresses. Such an entry is used only with F4RHI_DXIL_RT=1 on a device
    // that traces rays inline (docs/port/rt_forward.md); otherwise the shader has no replacement, so its pipelines stay
    // on the game's bytecode.
    struct Entry { UINT64 key; UINT32 originalSize, dxilOffset, dxilSize, family; unsigned char originalSum[16]; UINT64 srvMask; UINT32 cbMask, samplerMask, uavMask; unsigned char stage, extra; unsigned short flags; };
    enum : unsigned short { kFlagExtra = 1, kKnownFlags = kFlagExtra };

    std::vector<unsigned char> file; const Entry* entries = nullptr; UINT count = 0; Header header = {}; std::wstring path;
    bool active = false, log = false;                       // active: the file was read and has entries the switches leave
    bool extraWanted = false, extraOn = false; UINT extraEntries = 0, cutEntries = 0, objEntries = 0;   // cutEntries: those with b1; objEntries: with b3. F4RHI_DXIL_RT=1; that, entries with kFlagExtra left by the switches, and a device that can (ExtrasUsable); how many such entries
    UINT32 familyMask = ~0u; UINT first = 0, end = ~0u;     // F4RHI_DXIL_FAMILY, F4RHI_DXIL_RANGE
    bool psoFilter = false; UINT psoLo = 0, psoHi = 0xffff; // F4RHI_DXIL_PSO: the top 16 bits of a pipeline's key as made of its original shaders
    std::atomic<long> seen{ 0 }, matched{ 0 }, refused{ 0 }, off{ 0 };   // shaders created; given a replacement; entry found but not this shader's; entry switched off

    void Load(const wchar_t* path_);
    void Attach(ShaderCore& s, UINT stage);
    bool Usable(ID3D12Device* device) const;
    bool ExtrasUsable(ID3D12Device* device);
    bool PipelineAllowed(UINT64 key0) const { const UINT top = (UINT)(key0 >> 48); return !psoFilter || (top >= psoLo && top <= psoHi); }
    // Goes into the pipeline cache file's header: a file written with another package is started again.
    // (With the space-1 parameters the root signature is another one: another tag, and OpenPipelineCache another file.)
    UINT32 CacheTag() const { return ((UINT32)(header.contentHash ^ header.contentHash >> 32) ^ (extraOn ? cutEntries ? objEntries ? 0x4f420000u : 0x43540000u : 0x52540000u : 0u)) | 1u; }
};
static_assert(sizeof(ShaderTable::Header) == 64 && sizeof(ShaderTable::Entry) == 64, "the package file's layout");
inline ShaderTable g_shaders;

inline void ShaderTable::Load(const wchar_t* path_)
{
    file.clear(); file.shrink_to_fit(); entries = nullptr; count = 0; header = {}; active = false; path = path_ ? path_ : L""; seen = 0; matched = 0; refused = 0; off = 0;
    familyMask = ~0u; first = 0; end = ~0u; psoFilter = false; psoLo = 0; psoHi = 0xffff; log = false; extraWanted = extraOn = false; extraEntries = cutEntries = objEntries = 0;
    if (path.empty()) return;
    char e[64]; DWORD n = GetEnvironmentVariableA("F4RHI_DXIL", e, sizeof e);
    if (n && n < sizeof e && e[0] == '0') { Log("native: shader package %ls: not read (F4RHI_DXIL=0)", path.c_str()); return; }
    LARGE_INTEGER t0, t1, f; QueryPerformanceCounter(&t0);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) { Log("native: shader package %ls: cannot be opened (error %lu); no shader is replaced", path.c_str(), GetLastError()); return; }
    LARGE_INTEGER size = {}; GetFileSizeEx(h, &size); const char* bad = nullptr;
    if (size.QuadPart < (LONGLONG)sizeof(Header) || size.QuadPart > (1ll << 30) || (size.QuadPart & 7)) bad = "not a package (size)";
    else {
        file.resize((size_t)size.QuadPart); size_t got = 0;
        while (got < file.size()) { DWORD r = 0, want = (DWORD)(file.size() - got < (64u << 20) ? file.size() - got : (64u << 20)); if (!ReadFile(h, file.data() + got, want, &r, nullptr) || !r) break; got += r; }
        if (got != file.size()) bad = "could not be read";
    }
    CloseHandle(h);
    if (!bad) {
        memcpy(&header, file.data(), sizeof header); header.build[sizeof header.build - 1] = 0;
        if (memcmp(header.magic, "N11SHD\0", 8) != 0) bad = "not a package (magic)";
        else if (header.version != kVersion) bad = "another version of the format";
        else if ((UINT64)header.entries * sizeof(Entry) > file.size() - sizeof(Header)) bad = "entry table past the end";
        else if (HashWords(file.data() + sizeof(Header), file.size() - sizeof(Header)) != header.contentHash) bad = "content hash does not match (damaged or cut short)";
    }
    if (!bad) {
        entries = reinterpret_cast<const Entry*>(file.data() + sizeof(Header)); count = header.entries; const UINT64 blobs = sizeof(Header) + (UINT64)count * sizeof(Entry);
        for (UINT i = 0; i < count && !bad; ++i) {
            const Entry& x = entries[i];
            if (i && x.key <= entries[i - 1].key) bad = "entries are not sorted by key, or two have the same key";
            else if (x.dxilOffset < blobs || !x.dxilSize || (UINT64)x.dxilOffset + x.dxilSize > file.size() || x.stage > 5) bad = "an entry points outside the file";
            else if (x.dxilSize < 32 || memcmp(file.data() + x.dxilOffset, "DXBC", 4) != 0) bad = "a blob is not a container";
            else if ((x.flags & kKnownFlags) == x.flags && ((x.flags & kFlagExtra) ? !x.extra || (x.extra & ~31) || x.stage != 1 : x.extra != 0)) bad = "an entry's space-1 bindings are not ones this build has (pixel stage: t0, t1, b0, b1, b3)";
        }
    }
    if (bad) { Log("native: shader package %ls: %s; no shader is replaced", path.c_str(), bad); file.clear(); file.shrink_to_fit(); entries = nullptr; count = 0; header = {}; return; }
    // the switches (all read once, here)
    n = GetEnvironmentVariableA("F4RHI_DXIL_FAMILY", e, sizeof e); if (n && n < sizeof e) familyMask = (UINT32)strtoul(e, nullptr, 16);
    n = GetEnvironmentVariableA("F4RHI_DXIL_RANGE", e, sizeof e); if (n && n < sizeof e) { char* dash = nullptr; first = (UINT)strtoul(e, &dash, 10); end = dash && *dash == '-' ? (UINT)strtoul(dash + 1, nullptr, 10) : first + 1; }
    n = GetEnvironmentVariableA("F4RHI_DXIL_PSO", e, sizeof e); if (n && n < sizeof e) { char* dash = nullptr; psoLo = (UINT)strtoul(e, &dash, 16); psoHi = dash && *dash == '-' ? (UINT)strtoul(dash + 1, nullptr, 16) : psoLo; psoFilter = true; }
    n = GetEnvironmentVariableA("F4RHI_DXIL_LOG", e, sizeof e); log = n && n < sizeof e && e[0] == '1';
    n = GetEnvironmentVariableA("F4RHI_DXIL_RT", e, sizeof e); extraWanted = n && n < sizeof e && e[0] == '1';
    UINT left = 0; for (UINT i = 0; i < count; ++i) if (i >= first && i < end && (familyMask == ~0u || (entries[i].family & familyMask)) && !(entries[i].flags & ~kKnownFlags)) { if (entries[i].flags & kFlagExtra) { ++extraEntries; if (entries[i].extra & 8) ++cutEntries; if (entries[i].extra & 16) ++objEntries; if (!extraWanted) continue; } ++left; }
    active = left != 0;
    if (extraEntries) Log("native: shader package: %u entries declare bindings in register space 1 (ray queries); %s", extraEntries, extraWanted ? "wanted (F4RHI_DXIL_RT=1)" : "not used without F4RHI_DXIL_RT=1: those shaders stay on the game's bytecode");
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&f);
    Log("native: shader package %ls: %u entries, %.1f MB, shader model %u.%u, built with \"%s\", content %016llx, %.1f ms; switches leave %u entries (family mask %08x, entries %u to %u%s)",
        path.c_str(), count, file.size() / 1048576.0, header.shaderModel >> 4, header.shaderModel & 15, header.build, (unsigned long long)header.contentHash, (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart,
        left, familyMask, first, end == ~0u ? count : end, psoFilter ? ", pipelines by key range" : "");
}

// The device runs shaders of the package's model. Asked once per device (n11::Create).
inline bool ShaderTable::Usable(ID3D12Device* device) const
{
    if (!active) return false;
    D3D12_FEATURE_DATA_SHADER_MODEL m = { (D3D_SHADER_MODEL)header.shaderModel };
    HRESULT hr = device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &m, sizeof m);
    if (SUCCEEDED(hr) && (UINT)m.HighestShaderModel >= header.shaderModel) return true;
    Log("native: shader package: the device does not run shader model %u.%u (0x%08lx, highest 0x%x); no shader is replaced on it", header.shaderModel >> 4, header.shaderModel & 15, (unsigned long)hr, (unsigned)m.HighestShaderModel);
    return false;
}

// Entries with kFlagExtra can be used on this device: asked for, present, and the device traces rays inline (tier 1.1).
// Asked once per device (n11::Create), which then makes the root signature with the space-1 parameters. Sets extraOn:
// with several devices alive (tests) the last one created decides for shaders created from then on.
inline bool ShaderTable::ExtrasUsable(ID3D12Device* device)
{
    extraOn = false; if (!active || !extraWanted || !extraEntries) return false;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o = {}; HRESULT hr = device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o, sizeof o);
    if (SUCCEEDED(hr) && o.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1 && header.shaderModel >= 0x65) { extraOn = true; return true; }
    Log("native: shader package: F4RHI_DXIL_RT=1, but the device has no inline ray tracing (0x%08lx, tier %d) or the package is below shader model 6.5; the %u shaders that need it stay on the game's bytecode", (unsigned long)hr, (int)o.RaytracingTier, extraEntries);
    return false;
}

// Called once per shader object, from DeviceCom::MakeShader, after ParseShader and ShaderId (s.key). Reads the table
// only: any thread, no lock.
inline void ShaderTable::Attach(ShaderCore& s, UINT stage)
{
    if (!active) return; ++seen;
    UINT lo = 0, hi = count; while (lo < hi) { const UINT mid = (lo + hi) / 2; if (entries[mid].key < s.key) lo = mid + 1; else hi = mid; }
    if (lo == count || entries[lo].key != s.key) return;
    const Entry& x = entries[lo]; const char* why = nullptr;
    if (x.originalSize != s.bytes.size() || s.bytes.size() < 20 || memcmp(x.originalSum, s.bytes.data() + 4, 16) != 0) why = "another shader has the same hash";
    else if (x.stage != stage) why = "the entry is for another stage";
    else if (x.flags & ~kKnownFlags) why = "the entry needs something this build does not have";
    else if (!s.info.parsed || (x.cbMask & ~s.info.cbMask) || (x.srvMask & ~s.info.srvMask) || (x.samplerMask & ~s.info.samplerMask) || (x.uavMask & ~s.info.uavMask)) why = "the replacement declares a register the original does not";
    if (why) { if (refused++ < 16) Log("native: shader package: entry %u (key %016llx) is not used: %s", lo, (unsigned long long)x.key, why); return; }
    if (lo < first || lo >= end || (familyMask != ~0u && !(x.family & familyMask)) || ((x.flags & kFlagExtra) && !extraOn)) { ++off; return; }
    s.dxil = file.data() + x.dxilOffset; s.dxilSize = x.dxilSize; s.asks = (x.flags & kFlagExtra) && (x.extra & 16); ++matched;
    if (log) Log("native: shader %u (stage %u, key %016llx, %zu bytes) has replacement %u (%u bytes)", s.id, stage, (unsigned long long)s.key, s.bytes.size(), lo, x.dxilSize);
}
}   // namespace n11
