// Native mode: the Direct3D 11 interfaces the game calls, implemented here on Direct3D 12 (no Direct3D 11 runtime in the
// frame). The game's code stays as it is; it receives these objects from F4RHI_CreateDeviceAndSwapChain.
// Design: docs/port/CHANGES.md 3.1.
//
// n11_core.h   COM plumbing, the device's shared services (descriptors, upload memory, deferred destruction, state tracking)
// n11_cache.h  pipeline states kept on disk between runs
// n11_objects.h resources, views, state objects, shaders
// n11_context.h the device context: bindings, pipeline cache, draws, copies, maps
// n11_device.h  the device and the swap chain
//
// One translation unit (n11.cpp) includes them in that order.
#pragma once
#define NOMINMAX
#include <intrin.h>
#include <windows.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <vector>
#include <deque>
#include <unordered_map>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cstdarg>
#include "n11_loadstat.h"
#include "../hitch.h"   // F4RHI_HITCH: where a long frame of the main thread went (docs/port/hitches.md)
#include "n11_hdr.h"
#include "n11_createstat.h"   // what creating resources costs, by step and caller (docs/port/resource_creation.md)

namespace n11 {
using Microsoft::WRL::ComPtr;

// ---- logging (set by the host) --------------------------------------------------------------------------------------
inline void (*g_log)(const char* line) = nullptr;
inline void Log(const char* fmt, ...)
{
    if (!g_log) return;
    char b[1024]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a); g_log(b);
}
// A method the game was not known to call. Each distinct one is logged once; the layer answers E_NOTIMPL or does nothing.
inline void Unimplemented(const char* what)
{
    static std::mutex m; static std::vector<const char*> seen; std::lock_guard<std::mutex> hold(m);
    for (auto* s : seen) if (s == what) return;
    seen.push_back(what); Log("native: NOT IMPLEMENTED: %s", what);
}
#define N11_TODO(name) do { ::n11::Unimplemented(name); } while (0)

// True while the process is exiting (DLLs being unloaded, the other threads already gone): nothing is torn down then.
inline bool ShuttingDown() { static BOOLEAN (NTAPI* asked)() = reinterpret_cast<BOOLEAN (NTAPI*)()>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlDllShutdownInProgress")); return asked && asked(); }
inline bool IsLoss(HRESULT hr) { return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR; }

inline UINT64 AlignUp(UINT64 v, UINT64 a) { return (v + a - 1) & ~(a - 1); }
inline UINT64 HashBytes(const void* p, size_t n, UINT64 h = 1469598103934665603ull)
{
    const unsigned char* b = static_cast<const unsigned char*>(p);
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}

// For keys built in memory (whole 8-byte words) that are looked up on every state change.
inline UINT64 HashWords(const void* p, size_t bytes, UINT64 h = 0x9e3779b97f4a7c15ull)
{
    const UINT64* w = static_cast<const UINT64*>(p);
    for (size_t i = 0; i < bytes / 8; ++i) { h = (h ^ w[i]) * 0xff51afd7ed558ccdull; h ^= h >> 32; }
    return h;
}

struct Device;
struct Context;

// ---- descriptors ----------------------------------------------------------------------------------------------------
// CPU-only heaps the views live in for their whole life (one slot each, handed back when the view dies).
struct DescriptorPool {
    ComPtr<ID3D12DescriptorHeap> heap; SIZE_T base = 0; UINT step = 0, capacity = 0, next = 0; std::vector<UINT> freed; std::mutex lock;
    HRESULT Init(ID3D12Device* d, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count)
    {
        D3D12_DESCRIPTOR_HEAP_DESC h = {}; h.Type = type; h.NumDescriptors = count;
        HRESULT hr = d->CreateDescriptorHeap(&h, IID_PPV_ARGS(&heap)); if (FAILED(hr)) return hr;
        base = heap->GetCPUDescriptorHandleForHeapStart().ptr; step = d->GetDescriptorHandleIncrementSize(type); capacity = count; return S_OK;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE Alloc()
    {
        std::lock_guard<std::mutex> hold(lock); UINT i;
        if (!freed.empty()) { i = freed.back(); freed.pop_back(); } else if (next < capacity) i = next++; else { Log("native: descriptor pool exhausted (%u)", capacity); i = 0; }
        D3D12_CPU_DESCRIPTOR_HANDLE h; h.ptr = base + (SIZE_T)i * step; return h;
    }
    void Free(D3D12_CPU_DESCRIPTOR_HANDLE h) { if (!h.ptr) return; std::lock_guard<std::mutex> hold(lock); freed.push_back((UINT)((h.ptr - base) / step)); }
};

// The shader-visible heap, handed out in blocks: a command list takes blocks as it needs them and they return to the
// pool once the GPU has run that list.
enum { kBlockDescriptors = 2048, kVisibleDescriptors = 1000000 / kBlockDescriptors * kBlockDescriptors };
struct VisibleBlocks {
    ComPtr<ID3D12DescriptorHeap> heap; SIZE_T cpuBase = 0; UINT64 gpuBase = 0; UINT step = 0; std::mutex lock;
    std::vector<UINT> freeBlocks; struct Busy { UINT64 fence; UINT block; }; std::deque<Busy> busy;
    HRESULT Init(ID3D12Device* d)
    {
        D3D12_DESCRIPTOR_HEAP_DESC h = {}; h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; h.NumDescriptors = kVisibleDescriptors; h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        HRESULT hr = d->CreateDescriptorHeap(&h, IID_PPV_ARGS(&heap)); if (FAILED(hr)) return hr;
        cpuBase = heap->GetCPUDescriptorHandleForHeapStart().ptr; gpuBase = heap->GetGPUDescriptorHandleForHeapStart().ptr; step = d->GetDescriptorHandleIncrementSize(h.Type);
        for (UINT i = kVisibleDescriptors / kBlockDescriptors; i-- > 0;) freeBlocks.push_back(i);
        return S_OK;
    }
};

// ---- upload memory ----------------------------------------------------------------------------------------------------
// CPU-written memory the GPU reads: dynamic buffers, constant buffers, staging for texture uploads. Chunks come in
// power-of-two sizes out of large persistently mapped upload buffers and go back to a free list once the GPU is past the
// last list that could read them.
struct Chunk { ID3D12Resource* page = nullptr; UINT64 offset = 0; unsigned char* cpu = nullptr; D3D12_GPU_VIRTUAL_ADDRESS gpu = 0; UINT sizeClass = 0; explicit operator bool() const { return page != nullptr; } };
struct UploadPool {
    enum { kClasses = 19, kPageSize = 8 << 20 };   // 512 bytes .. 128 MB (above half the page size: a page of its own). 512: what a texture copy needs its source placed at
    enum { kSlack = 65536 };                       // unused bytes after every page: a constant buffer bound by address may be declared larger than it is, and what the shader then reads has to exist
    enum { kBigFirst = 14, kBigAhead = 3 };        // classes 14, 15, 16 (8, 16, 32 MB: a texture of 4 to 32 MB): chunks kept ahead when `outside`
    static UINT BigTarget(UINT cls) { return cls == kBigFirst ? 3u : cls == kBigFirst + 1 ? 2u : 1u; }   // how many of each once the class is in use (24 + 32 + 32 MB of upload memory)
    struct Page { ComPtr<ID3D12Resource> res; unsigned char* cpu; D3D12_GPU_VIRTUAL_ADDRESS gpu; UINT64 size, used; };
    std::mutex lock; std::vector<std::unique_ptr<Page>> pages; std::vector<Chunk> freeList[kClasses];
    struct Retired { UINT64 fence; Chunk c; }; std::deque<Retired> retired; ID3D12Device* device = nullptr; UINT64 bytes = 0;
    // many chunks retired at once (what one command list replaced), and emptied lists kept for their memory
    struct Batch { UINT64 fence; std::vector<Chunk> chunks; }; std::deque<Batch> batches; std::vector<std::vector<Chunk>> spareLists;
    // F4RHI_PLACED=2 (n11_pool.h; F4RHI_PLACED_UPLOAD=0: not): a page is never made with the lock held, and the pool's
    // worker makes the next page, and the next chunk of the large classes in use, before they are asked for (Ahead).
    // wantPage: the newest page is more than half used. wantBig: bit (class - kBigFirst), a large class whose list went empty.
    bool outside = false; std::atomic<bool> wantPage{ false }; std::atomic<UINT> wantBig{ 0 }; void (*poke)(void*) = nullptr; void* pokeArg = nullptr; std::atomic<UINT64> pagesAhead{ 0 }, pagesInline{ 0 }, pagesTrimmed{ 0 };
    // Large chunks nobody needed: lowWater[class] is the fewest free chunks the class had since the last look; every 10 s
    // the worker releases that many (less what is kept ahead) from the cold end of the list (Ahead).
    UINT lowWater[kClasses] = {}; ULONGLONG trimAt = 0;
    static UINT ClassFor(UINT64 size) { UINT c = 0; while ((512ull << c) < size) ++c; return c; }
    Chunk Alloc(UINT64 size)
    {
        const UINT cls = ClassFor(size ? size : 1);
        if (!outside) { CreateGuard<std::mutex> hold(lock, hitch::kLockUpload); return AllocLocked(cls); }
        { CreateGuard<std::mutex> hold(lock, hitch::kLockUpload); Chunk c; if (TryLocked(cls, c)) return c; }
        std::unique_ptr<Page> p = MakePage(512ull << cls); if (!p) return Chunk(); ++pagesInline;
        CreateGuard<std::mutex> hold(lock, hitch::kLockUpload); return AddLocked(std::move(p), cls);
    }
    Chunk AllocLocked(UINT cls) { Chunk c; if (TryLocked(cls, c)) return c; std::unique_ptr<Page> p = MakePage(512ull << cls); return p ? AddLocked(std::move(p), cls) : Chunk(); }
    bool TryLocked(UINT cls, Chunk& out);                  // from the class's free list, or cut from a page with room
    std::unique_ptr<Page> MakePage(UINT64 bytesWanted);    // (no lock needed)
    Chunk AddLocked(std::unique_ptr<Page> p, UINT cls);    // the page joins the pool and the chunk is cut from it
    Chunk Cut(Page* from, UINT cls)
    {
        const UINT64 bytesWanted = 512ull << cls; Chunk c; c.page = from->res.Get(); c.offset = from->used; c.cpu = from->cpu + from->used; c.gpu = from->gpu + from->used; c.sizeClass = cls; from->used += bytesWanted;
        if (outside && bytesWanted <= kPageSize / 2 && from->size - from->used < kPageSize / 2 && !wantPage.exchange(true) && poke) poke(pokeArg);   // (the last page with room is more than half used)
        return c;
    }
    void Ahead(bool grow);                                 // the pool's worker: what the flags ask for (grow false: the system is short of commit, nothing is made ahead), and the large chunks nobody needed released
    // `count` chunks of one size class at once, for a context that hands them out without taking the lock each time
    void Take(UINT cls, UINT count, std::vector<Chunk>& out)
    {
        if (!outside) { hitch::Guard<std::mutex> hold(lock, hitch::kLockUpload); for (UINT i = 0; i < count; ++i) { Chunk c = AllocLocked(cls); if (!c) break; out.push_back(c); } return; }
        for (UINT i = 0; i < count; ++i) {
            Chunk c; bool got; { hitch::Guard<std::mutex> hold(lock, hitch::kLockUpload); got = TryLocked(cls, c); }
            if (!got) { std::unique_ptr<Page> p = MakePage(512ull << cls); if (!p) break; ++pagesInline; hitch::Guard<std::mutex> hold(lock, hitch::kLockUpload); c = AddLocked(std::move(p), cls); }
            if (!c) break; out.push_back(c);
        }
    }
    void Retire(const Chunk& c, UINT64 fence) { if (!c) return; hitch::Guard<std::mutex> hold(lock, hitch::kLockUpload); retired.push_back({ fence, c }); }
    // Takes the whole list (it comes back empty, with memory reserved when a used list is at hand).
    void Retire(std::vector<Chunk>& many, UINT64 fence)
    {
        if (many.empty()) return; hitch::Guard<std::mutex> hold(lock, hitch::kLockUpload);
        batches.push_back({ fence, std::move(many) }); many.clear();
        if (!spareLists.empty()) { many.swap(spareLists.back()); spareLists.pop_back(); }
    }
    void Collect(UINT64 completed)
    {
        hitch::Guard<std::mutex> hold(lock, hitch::kLockUpload);
        while (!retired.empty() && retired.front().fence <= completed) { if (retired.front().c.sizeClass < kClasses) freeList[retired.front().c.sizeClass].push_back(retired.front().c); retired.pop_front(); }   // (a chunk above the largest class keeps its page and is not handed out again; it used to be written past the end of freeList)
        while (!batches.empty() && batches.front().fence <= completed) {
            std::vector<Chunk>& list = batches.front().chunks; for (const Chunk& c : list) if (c && c.sizeClass < kClasses) freeList[c.sizeClass].push_back(c);
            list.clear(); if (spareLists.size() < 8) spareLists.push_back(std::move(list)); batches.pop_front();
        }
    }
};
inline bool UploadPool::TryLocked(UINT cls, Chunk& out)
{
    const UINT64 bytesWanted = 512ull << cls;
    if (cls < kClasses && !freeList[cls].empty()) {
        out = freeList[cls].back(); freeList[cls].pop_back(); if (cls >= kBigFirst && freeList[cls].size() < lowWater[cls]) lowWater[cls] = (UINT)freeList[cls].size();
        if (outside && cls >= kBigFirst && cls < kBigFirst + kBigAhead && freeList[cls].size() < BigTarget(cls)) { wantBig.fetch_or(1u << (cls - kBigFirst)); if (poke) poke(pokeArg); }
        return true;
    }
    if (bytesWanted > kPageSize / 2) { if (outside && cls >= kBigFirst && cls < kBigFirst + kBigAhead) { wantBig.fetch_or(1u << (cls - kBigFirst)); if (poke) poke(pokeArg); } return false; }
    for (size_t i = pages.size(); i-- > 0;) if (pages[i]->size == kPageSize && pages[i]->used + bytesWanted <= pages[i]->size) { out = Cut(pages[i].get(), cls); return true; }
    return false;
}
inline std::unique_ptr<UploadPool::Page> UploadPool::MakePage(UINT64 bytesWanted)
{
    const UINT64 size = bytesWanted <= kPageSize / 2 ? (UINT64)kPageSize : bytesWanted;
    hitch::Scope hs(hitch::kUploadPage, 1, size); CreateTimed timed(kCsUploadPage, size);
    auto p = std::make_unique<Page>(); p->size = size; p->used = 0;
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = p->size + kSlack; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&p->res))) ||
        FAILED(p->res->Map(0, nullptr, reinterpret_cast<void**>(&p->cpu)))) { Log("native: upload page of %llu bytes failed", p->size); return nullptr; }
    p->gpu = p->res->GetGPUVirtualAddress(); return p;
}
inline Chunk UploadPool::AddLocked(std::unique_ptr<Page> p, UINT cls)
{
    Page* from = p.get(); bytes += p->size; pages.push_back(std::move(p)); return Cut(from, cls);
}
inline void UploadPool::Ahead(bool grow)
{
    const ULONGLONG now = GetTickCount64();
    if (now - trimAt >= 10000) {
        trimAt = now; std::vector<std::unique_ptr<Page>> go;
        { std::lock_guard<std::mutex> hold(lock);
          for (UINT cls = kBigFirst; cls < kClasses; ++cls) {
              std::vector<Chunk>& list = freeList[cls]; const UINT keep = grow && cls < kBigFirst + kBigAhead ? BigTarget(cls) : 0, low = lowWater[cls] < list.size() ? lowWater[cls] : (UINT)list.size();
              for (UINT n = low > keep ? low - keep : 0; n > 0 && !list.empty(); --n) {
                  ID3D12Resource* res = list.front().page; list.erase(list.begin());
                  for (size_t i = 0; i < pages.size(); ++i) if (pages[i]->res.Get() == res) { bytes -= pages[i]->size; go.push_back(std::move(pages[i])); pages.erase(pages.begin() + i); break; }
              }
              lowWater[cls] = (UINT)list.size();
          } }
        pagesTrimmed += go.size();   // (released here, outside the lock)
    }
    if (!grow) { wantPage = false; wantBig = 0; return; }
    if (wantPage.exchange(false)) for (;;) {   // two pages with at least half of them unused
        int roomy = 0; { std::lock_guard<std::mutex> hold(lock); for (auto& p : pages) if (p->size == kPageSize && p->size - p->used >= kPageSize / 2) ++roomy; }
        if (roomy >= 2) break;
        std::unique_ptr<Page> p = MakePage(kPageSize); if (!p) break;
        std::lock_guard<std::mutex> hold(lock); bytes += p->size; pages.push_back(std::move(p)); ++pagesAhead;
    }
    const UINT big = wantBig.exchange(0);
    for (UINT k = 0; k < kBigAhead; ++k) if (big & (1u << k)) {
        const UINT cls = kBigFirst + k;
        for (;;) {
            { std::lock_guard<std::mutex> hold(lock); if (freeList[cls].size() >= BigTarget(cls)) break; }
            std::unique_ptr<Page> p = MakePage(512ull << cls); if (!p) break;
            std::lock_guard<std::mutex> hold(lock); Page* from = p.get(); bytes += p->size; pages.push_back(std::move(p)); freeList[cls].push_back(Cut(from, cls)); ++pagesAhead;
        }
    }
}
// ---- a Direct3D 12 resource with the state the GPU will find it in ---------------------------------------------------
// `state` is what every subresource is in once all submitted lists have run, unless `per` is in use (then per[i]).
struct Res {
    ComPtr<ID3D12Resource> res; D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON; std::vector<D3D12_RESOURCE_STATES> per; UINT subresources = 1;
    bool tracked = true;   // false: upload/readback memory, which never changes state
    UINT64 recId = 0; void* recLocal = nullptr;   // the immediate context's shortcut to this resource's entry in the list it is recording (Recording::id, Recording::Local*)
    ComPtr<IUnknown> placed;   // set when the resource is placed in one of the device's heaps (n11_place.h): this, not the resource, goes to the graveyard when the owner dies
    bool parked = false;   // true: left in the common state at the end of every command list, for code that uses the Direct3D 12 resource directly (textures created "shared")
};

// ---- COM base ----------------------------------------------------------------------------------------------------------
struct PrivateData {
    struct Item { GUID id; std::vector<unsigned char> bytes; ComPtr<IUnknown> unknown; bool isUnknown = false; };
    std::vector<Item> items; std::mutex lock;
    HRESULT Get(REFGUID guid, UINT* size, void* data)
    {
        std::lock_guard<std::mutex> hold(lock); if (!size) return E_INVALIDARG;
        for (auto& i : items) if (i.id == guid) {
            UINT need = i.isUnknown ? (UINT)sizeof(IUnknown*) : (UINT)i.bytes.size();
            if (!data) { *size = need; return S_OK; }
            if (*size < need) { *size = need; return DXGI_ERROR_MORE_DATA; }
            if (i.isUnknown) { IUnknown* u = i.unknown.Get(); if (u) u->AddRef(); memcpy(data, &u, sizeof u); } else memcpy(data, i.bytes.data(), need);
            *size = need; return S_OK;
        }
        *size = 0; return DXGI_ERROR_NOT_FOUND;
    }
    HRESULT Set(REFGUID guid, UINT size, const void* data, IUnknown* unknown, bool isUnknown)
    {
        std::lock_guard<std::mutex> hold(lock);
        for (size_t k = 0; k < items.size(); ++k) if (items[k].id == guid) { items.erase(items.begin() + k); break; }
        if (!isUnknown && !data) return S_OK;
        Item i; i.id = guid; i.isUnknown = isUnknown; if (isUnknown) i.unknown = unknown; else i.bytes.assign((const unsigned char*)data, (const unsigned char*)data + size);
        items.push_back(std::move(i)); return S_OK;
    }
};

void DeviceAddRef(Device* d); void DeviceRelease(Device* d); ID3D11Device* DeviceInterface(Device* d);
// An object whose last reference went away may still be named by the command list being recorded and by work the GPU has
// not finished: it is destroyed once the next submit that follows its release has been carried out (Device::Collect).
void DeviceDefer(Device* d, void* object, void (*destroy)(void*));

// Every device child: reference count, the device, private data. `I` is the most derived Direct3D 11 interface; `Bases`
// are the interface IDs the object answers to besides IUnknown and ID3D11DeviceChild.
// `count`, low half: the references the caller holds, which is what AddRef and Release return. High half: the holds this
// layer has itself (a binding in a context, a view on its resource, a recorded list that names the object, the state
// table), which Direct3D 11 does not show the caller either. The object goes to DeviceDefer when both are zero. While the
// caller holds the object it counts as one reference to the device.
template <class I> struct Child : I {
    std::atomic<UINT64> count{ 1 }; Device* dev; PrivateData priv;
    explicit Child(Device* d) : dev(d) { DeviceAddRef(d); }
    virtual ~Child() {}
    virtual bool Answers(REFIID) { return false; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID3D11DeviceChild) || riid == __uuidof(I) || Answers(riid)) { *out = static_cast<I*>(this); AddRef(); return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { UINT64 c = ++count; if ((ULONG)c == 1) DeviceAddRef(dev); return (ULONG)c; }
    ULONG STDMETHODCALLTYPE Release() override { Device* d = dev; UINT64 c = --count; if (!c) Gone(); if (!(ULONG)c) DeviceRelease(d); return (ULONG)c; }   // the device last: giving up its last reference may destroy it, and this object with it
    void Pin() { count += 1ull << 32; }
    void Unpin() { if (!(count -= 1ull << 32)) Gone(); }
    void Gone() { DeviceDefer(dev, static_cast<Child*>(this), [](void* p) { delete static_cast<Child*>(p); }); }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** out) override { *out = DeviceInterface(dev); (*out)->AddRef(); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, UINT* size, void* data) override { return priv.Get(g, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, UINT size, const void* data) override { return priv.Set(g, size, data, nullptr, false); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID g, const IUnknown* u) override { return priv.Set(g, 0, nullptr, const_cast<IUnknown*>(u), true); }
};

// A private interface ID every object of this layer answers to, so a foreign pointer can be told apart.
// {6f1e7c52-93a4-4f0b-8f5e-4e3134a1d0b1}
static const GUID IID_Native11 = { 0x6f1e7c52, 0x93a4, 0x4f0b, { 0x8f, 0x5e, 0x4e, 0x31, 0x34, 0xa1, 0xd0, 0xb1 } };

// ---- formats -----------------------------------------------------------------------------------------------------------
inline bool IsDepthTypeless(DXGI_FORMAT f) { return f == DXGI_FORMAT_R24G8_TYPELESS || f == DXGI_FORMAT_R32_TYPELESS || f == DXGI_FORMAT_R16_TYPELESS || f == DXGI_FORMAT_R32G8X24_TYPELESS; }
inline bool IsDepthFormat(DXGI_FORMAT f) { return f == DXGI_FORMAT_D24_UNORM_S8_UINT || f == DXGI_FORMAT_D32_FLOAT || f == DXGI_FORMAT_D16_UNORM || f == DXGI_FORMAT_D32_FLOAT_S8X24_UINT; }
inline DXGI_FORMAT DepthFormatOf(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: case DXGI_FORMAT_X24_TYPELESS_G8_UINT: return DXGI_FORMAT_D24_UNORM_S8_UINT;
    case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_R32_FLOAT: return DXGI_FORMAT_D32_FLOAT;
    case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_R16_UNORM: return DXGI_FORMAT_D16_UNORM;
    case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS: case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    default: return f;
    }
}
// The format a shader reads a depth texture's depth through, for a view created without one.
inline DXGI_FORMAT DepthReadFormatOf(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_D16_UNORM: return DXGI_FORMAT_R16_UNORM;
    case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    default: return f;
    }
}
inline bool HasStencil(DXGI_FORMAT f) { f = DepthFormatOf(f); return f == DXGI_FORMAT_D24_UNORM_S8_UINT || f == DXGI_FORMAT_D32_FLOAT_S8X24_UINT; }
// Planes of a resource (depth and stencil are separate planes in Direct3D 12).
inline UINT PlaneCount(DXGI_FORMAT f) { return HasStencil(f) ? 2u : 1u; }
// A fully typed format for a typeless one, for clear values and default views.
inline DXGI_FORMAT TypedOf(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16_TYPELESS: return DXGI_FORMAT_R16G16_FLOAT;
    case DXGI_FORMAT_R32G32_TYPELESS: return DXGI_FORMAT_R32G32_FLOAT;
    case DXGI_FORMAT_R8G8_TYPELESS: return DXGI_FORMAT_R8G8_UNORM;
    case DXGI_FORMAT_R8_TYPELESS: return DXGI_FORMAT_R8_UNORM;
    case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_BC1_TYPELESS: return DXGI_FORMAT_BC1_UNORM; case DXGI_FORMAT_BC2_TYPELESS: return DXGI_FORMAT_BC2_UNORM; case DXGI_FORMAT_BC3_TYPELESS: return DXGI_FORMAT_BC3_UNORM;
    case DXGI_FORMAT_BC4_TYPELESS: return DXGI_FORMAT_BC4_UNORM; case DXGI_FORMAT_BC5_TYPELESS: return DXGI_FORMAT_BC5_UNORM; case DXGI_FORMAT_BC6H_TYPELESS: return DXGI_FORMAT_BC6H_UF16; case DXGI_FORMAT_BC7_TYPELESS: return DXGI_FORMAT_BC7_UNORM;
    default: return f;
    }
}
}   // namespace n11
