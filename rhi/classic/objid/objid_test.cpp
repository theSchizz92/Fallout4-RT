// Does a pixel know the triangle it belongs to (SV_PrimitiveID made by the hardware, no geometry shader and nothing in the vertex shader), in every way a
// draw can be made, and what does looking up the object of that triangle cost (docs/classic/DESIGN.md, 3; rhi/classic/cut.hlsli: F4ObjState)?
//   objid_test.exe [number|cost]      (build.ps1; the card is this program's alone while it measures: take the lock)
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
using Microsoft::WRL::ComPtr;
static ComPtr<ID3D12Device> dev; static ComPtr<ID3D12CommandQueue> queue; static ComPtr<ID3D12CommandAllocator> alloc; static ComPtr<ID3D12GraphicsCommandList> list; static ComPtr<ID3D12Fence> fence; static UINT64 fenceValue = 0; static HANDLE event_; static std::wstring dir; static int bad = 0;
#define OK(x) do { HRESULT h_ = (x); if (FAILED(h_)) { printf("%s -> 0x%08lx (device 0x%08lx)\n", #x, h_, dev ? dev->GetDeviceRemovedReason() : 0); exit(2); } } while (0)
static void Check(bool ok, const char* what) { printf("%-7s %s\n", ok ? "ok" : "FAILED", what); if (!ok) ++bad; }
static std::vector<char> File(const wchar_t* name) { FILE* f = nullptr; _wfopen_s(&f, (dir + name).c_str(), L"rb"); if (!f) { printf("no %ls\n", name); exit(2); } fseek(f, 0, SEEK_END); std::vector<char> v(ftell(f)); fseek(f, 0, SEEK_SET); fread(v.data(), 1, v.size(), f); fclose(f); return v; }
static void Wait() { OK(queue->Signal(fence.Get(), ++fenceValue)); if (fence->GetCompletedValue() < fenceValue) { fence->SetEventOnCompletion(fenceValue, event_); WaitForSingleObject(event_, INFINITE); } }
static void Run() { OK(list->Close()); ID3D12CommandList* l[] = { list.Get() }; queue->ExecuteCommandLists(1, l); Wait(); OK(alloc->Reset()); OK(list->Reset(alloc.Get(), nullptr)); }
static ComPtr<ID3D12Resource> Buffer(UINT64 bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES s = D3D12_RESOURCE_STATE_COMMON)
{
    D3D12_HEAP_PROPERTIES hp = { heap }; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = bytes; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> r; OK(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, heap == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : heap == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : s, nullptr, IID_PPV_ARGS(&r))); return r;
}
static std::vector<ComPtr<ID3D12Resource>> kept;
static ComPtr<ID3D12Resource> Filled(const void* p, UINT64 bytes, bool fast)
{
    ComPtr<ID3D12Resource> u = Buffer(bytes, D3D12_HEAP_TYPE_UPLOAD); void* m; OK(u->Map(0, nullptr, &m)); memcpy(m, p, (size_t)bytes); if (!fast) return u; ComPtr<ID3D12Resource> r = Buffer(bytes, D3D12_HEAP_TYPE_DEFAULT); list->CopyBufferRegion(r.Get(), 0, u.Get(), 0, bytes); kept.push_back(u); return r;
}
static ComPtr<ID3D12Resource> Target(UINT w, UINT h, DXGI_FORMAT f, bool depth)
{
    D3D12_HEAP_PROPERTIES hp = { D3D12_HEAP_TYPE_DEFAULT }; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = f; d.SampleDesc.Count = 1; d.Flags = depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE c = {}; c.Format = f; if (depth) c.DepthStencil.Depth = 1; ComPtr<ID3D12Resource> r; OK(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET, &c, IID_PPV_ARGS(&r))); return r;
}
struct Vertex { float at[3], normal[3], number; };
static ComPtr<ID3D12RootSignature> root;
enum { kFrame, kDraw, kCut, kNumbers, kStates, kWord, kTexture };
static void Root()
{
    D3D12_ROOT_PARAMETER p[7] = {}; p[kFrame].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[kDraw].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[kDraw].Constants = { 1, 0, 8 }; p[kCut].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[kCut].Descriptor = { 1, 1 };
    p[kNumbers].ParameterType = p[kStates].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[kNumbers].Descriptor = { 2, 1 }; p[kStates].Descriptor = { 3, 1 }; p[kWord].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[kWord].Constants = { 3, 1, 1 };
    D3D12_DESCRIPTOR_RANGE r = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 }; p[kTexture].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[kTexture].DescriptorTable = { 1, &r };
    D3D12_STATIC_SAMPLER_DESC s = {}; s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP; s.MaxLOD = 99;
    D3D12_ROOT_SIGNATURE_DESC d = { 7, p, 1, &s, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT }; ComPtr<ID3DBlob> b, e; OK(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &b, &e)); OK(dev->CreateRootSignature(0, b->GetBufferPointer(), b->GetBufferSize(), IID_PPV_ARGS(&root)));
}
struct Make { const std::vector<char>*vs = nullptr, *ps = nullptr, *hs = nullptr, *ds = nullptr; UINT targets = 1; DXGI_FORMAT format[5] = { DXGI_FORMAT_R32G32_UINT }; bool depth = false, strip = false, both = true; };
static ComPtr<ID3D12PipelineState> Pipeline(const Make& m)
{
    static const D3D12_INPUT_ELEMENT_DESC in[] = { { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0 }, { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12 }, { "NUMBER", 0, DXGI_FORMAT_R32_FLOAT, 0, 24 } };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {}; p.pRootSignature = root.Get(); auto set = [](D3D12_SHADER_BYTECODE& to, const std::vector<char>* f) { if (f) to = { f->data(), f->size() }; }; set(p.VS, m.vs); set(p.PS, m.ps); set(p.HS, m.hs); set(p.DS, m.ds);
    p.InputLayout = { in, 3 }; p.PrimitiveTopologyType = m.hs ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; p.IBStripCutValue = m.strip ? D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF : D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED; p.SampleMask = ~0u; p.SampleDesc.Count = 1;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; p.RasterizerState.CullMode = m.both ? D3D12_CULL_MODE_NONE : D3D12_CULL_MODE_BACK; p.RasterizerState.DepthClipEnable = TRUE; for (auto& t : p.BlendState.RenderTarget) t.RenderTargetWriteMask = 15; p.NumRenderTargets = m.targets; for (UINT i = 0; i < m.targets; ++i) p.RTVFormats[i] = m.format[i];
    if (m.depth) { p.DSVFormat = DXGI_FORMAT_D32_FLOAT; p.DepthStencilState.DepthEnable = TRUE; p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL; p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL; }
    ComPtr<ID3D12PipelineState> r; HRESULT h = dev->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&r)); if (FAILED(h)) printf("a pipeline was refused: 0x%08lx\n", h); return r;
}
static void Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) { D3D12_RESOURCE_BARRIER x = {}; x.Transition = { r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b }; list->ResourceBarrier(1, &x); }
static std::vector<char> Old(const char* entry, const char* target)   // the same as bytecode of shader model 5: the game's tessellated pipelines stay on that
{
    std::vector<char> src = File(L"objid_test.hlsl"); ComPtr<ID3DBlob> b, e; HRESULT h = D3DCompile(src.data(), src.size(), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e); if (FAILED(h)) { printf("%s", e ? (char*)e->GetBufferPointer() : "?"); exit(2); } return std::vector<char>((char*)b->GetBufferPointer(), (char*)b->GetBufferPointer() + b->GetBufferSize());
}
// ---- 1 ----
static void Numbers()
{
    const UINT S = 1024; ComPtr<ID3D12Resource> t = Target(S, S, DXGI_FORMAT_R32G32_UINT, false), back = Buffer((UINT64)S * S * 8, D3D12_HEAP_TYPE_READBACK); ComPtr<ID3D12DescriptorHeap> heap; D3D12_DESCRIPTOR_HEAP_DESC hd = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 }; OK(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap))); auto rtv = heap->GetCPUDescriptorHandleForHeapStart(); dev->CreateRenderTargetView(t.Get(), nullptr, rtv);
    // a sheet of 16 x 16 squares, every triangle with vertices of its own that carry its number in the draw; behind 7 vertices and 9 indices of rubbish. Every fifth triangle faces away, every seventh is nothing but a line, the last column lies outside the picture
    std::vector<Vertex> v(7, Vertex{ { 9, 9, 9 } }); std::vector<unsigned short> ix(9, 0); const int N = 16; UINT tri = 0; auto put = [&](float x, float y) { ix.push_back((unsigned short)(v.size() - 7)); v.push_back({ { x, y, 0.5f }, { 0, 0, 1 }, (float)tri }); };
    for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) for (int k = 0; k < 2; ++k, ++tri) { const float a = (float)x / (N - 1), b = (float)y / N, c = (float)(x + 1) / (N - 1), d = (float)(y + 1) / N; const bool line = tri % 7 == 6; float p[3][2] = { { a, b }, { k ? c : a, d }, { c, k ? b : d } }; if (line) memcpy(p[2], p[1], 8); if (tri % 5 == 4) std::swap(p[0], p[1]); for (auto& q : p) put(q[0], q[1]); }
    const UINT listed = (UINT)ix.size() - 9;
    // strips with cuts between them: 8 rows, each a strip of 2 * 9 vertices
    const UINT stripAt = (UINT)ix.size(), stripBase = (UINT)v.size(); UINT stripTri = 0; for (int y = 0; y < 8; ++y) { if (y) ix.push_back(0xffff); for (int i = 0; i < 18; ++i) { ix.push_back((unsigned short)(v.size() - stripBase)); v.push_back({ { (i / 2) / 8.f, (y + (i & 1)) / 8.f, 0.5f }, { 0, 0, 1 }, (float)(stripTri + std::min(i, 15)) }); } stripTri += 16; }
    const UINT stripCount = (UINT)ix.size() - stripAt; ComPtr<ID3D12Resource> vb = Filled(v.data(), v.size() * sizeof v[0], false), ib = Filled(ix.data(), ix.size() * 2, false); float m[64] = { 2, 0, 0, 0, 0, -2, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1 }; ComPtr<ID3D12Resource> cb = Filled(m, 256, false);
    const D3D12_DRAW_INDEXED_ARGUMENTS ia[2] = { { listed, 1, 9, 7, 0 }, { 300, 1, 9 + 300, 7, 0 } }; ComPtr<ID3D12Resource> args = Filled(ia, sizeof ia, false); ComPtr<ID3D12CommandSignature> sig; D3D12_INDIRECT_ARGUMENT_DESC ad = { D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED }; D3D12_COMMAND_SIGNATURE_DESC sd = { sizeof ia[0], 1, &ad }; OK(dev->CreateCommandSignature(&sd, nullptr, IID_PPV_ARGS(&sig)));
    std::vector<char> vsN = File(L"vs.dxil"), psN = File(L"number.dxil"), hsN = File(L"hs.dxil"), dsN = File(L"ds.dxil"), vsO = Old("VSMain", "vs_5_0"), psO = Old("PSNumber", "ps_5_0"), hsO = Old("HSMain", "hs_5_0"), dsO = Old("DSMain", "ds_5_0");
    enum { kList, kFrom, kInstances, kStrip, kPatches, kIndirect, kTwoCalls, kWays }; static const char* const names[kWays] = { "triangle list, a base vertex and a first index", "a draw that begins in the middle of a mesh counts from 0 there", "three instances: each counts from 0", "strips with restarts: the count goes on over a restart", "tessellated: the number of the patch", "indirect, two draws in one call: each counts from 0", "two draws one after the other: each counts from 0" };
    for (int old = 0; old < 2; ++old) for (int way = 0; way < kWays; ++way) {
        Make k; k.vs = old ? &vsO : &vsN; k.ps = old ? &psO : &psN; if (way == kPatches) { k.hs = old ? &hsO : &hsN; k.ds = old ? &dsO : &dsN; } k.strip = way == kStrip; ComPtr<ID3D12PipelineState> pso = Pipeline(k); char what[160]; sprintf_s(what, "%s: %s", old ? "DXBC" : "DXIL", names[way]); if (!pso) { Check(false, what); continue; }
        const float clear[4] = {}; list->ClearRenderTargetView(rtv, clear, 0, nullptr); list->OMSetRenderTargets(1, &rtv, FALSE, nullptr); const D3D12_VIEWPORT vp = { 0, 0, (float)S, (float)S, 0, 1 }; const D3D12_RECT rc = { 0, 0, (LONG)S, (LONG)S }; list->RSSetViewports(1, &vp); list->RSSetScissorRects(1, &rc);
        list->SetGraphicsRootSignature(root.Get()); list->SetPipelineState(pso.Get()); list->SetGraphicsRootConstantBufferView(kFrame, cb->GetGPUVirtualAddress()); float d[8] = { 0, 0, 0, 1, 1, 0, 0, 0 }; if (way == kInstances) { d[3] = 0.3f; d[6] = 0.33f; } list->SetGraphicsRoot32BitConstants(kDraw, 8, d, 0);
        list->IASetPrimitiveTopology(way == kPatches ? D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST : way == kStrip ? D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); const D3D12_VERTEX_BUFFER_VIEW vv = { vb->GetGPUVirtualAddress(), (UINT)(v.size() * sizeof v[0]), sizeof v[0] }; const D3D12_INDEX_BUFFER_VIEW iv = { ib->GetGPUVirtualAddress(), (UINT)ix.size() * 2, DXGI_FORMAT_R16_UINT }; list->IASetVertexBuffers(0, 1, &vv); list->IASetIndexBuffer(&iv);
        const UINT from = way == kFrom || way == kTwoCalls ? 100u : 0u;
        if (way == kStrip) list->DrawIndexedInstanced(stripCount, 1, stripAt, stripBase, 0); else if (way == kIndirect) list->ExecuteIndirect(sig.Get(), 2, args.Get(), 0, nullptr, 0);
        else if (way == kTwoCalls) { list->DrawIndexedInstanced(300, 1, 9, 7, 0); list->DrawIndexedInstanced(listed - 300, 1, 9 + 300, 7, 0); } else list->DrawIndexedInstanced(listed - from * 3, way == kInstances ? 3 : 1, 9 + from * 3, 7, 0);
        Transition(t.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE); D3D12_TEXTURE_COPY_LOCATION to = { back.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT }, src = { t.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX }; to.PlacedFootprint.Footprint = { DXGI_FORMAT_R32G32_UINT, S, S, 1, S * 8 }; list->CopyTextureRegion(&to, 0, 0, 0, &src, nullptr); Transition(t.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET); Run();
        const UINT* r; OK(back->Map(0, nullptr, (void**)&r)); UINT64 seen = 0, wrong = 0; UINT most = 0, first[4] = {};
        for (UINT i = 0; i < S * S; ++i) { const UINT got = r[i * 2], want = r[i * 2 + 1]; if (!want) { if (got) ++wrong; continue; } ++seen; most = std::max(most, got); UINT expect = want; if (way == kFrom) expect = want - from; else if ((way == kTwoCalls && want > 100) || (way == kIndirect && want > 100 && want <= 200)) expect = want - 100; if (got != expect) { if (!wrong++) { first[0] = got; first[1] = want; first[2] = i % S; first[3] = i / S; } } }
        back->Unmap(0, nullptr); Check(seen > 1000 && !wrong, what); printf("        %llu pixels, highest number %u%s\n", seen, most ? most - 1 : 0, wrong ? "" : ", all as expected"); if (wrong) printf("        %llu wrong; the first at %u, %u: %u where %u was meant\n", wrong, first[2], first[3], first[0] - 1, first[1] - 1);
    }
}
// ---- 2 ----
struct Cut { float toLocal[16]; UINT flags; float level, soft, floor, toEye[4], hole[8][4], over[8], map[4]; UINT heights[8192], floors[2048]; float fill[4]; };
static void Cost()
{
    const UINT W = 3840, H = 2160; const DXGI_FORMAT gf[5] = { DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT }; ComPtr<ID3D12Resource> gt[5], dt = Target(W, H, DXGI_FORMAT_D32_FLOAT, true); ComPtr<ID3D12DescriptorHeap> rh, dh, sh; D3D12_DESCRIPTOR_HEAP_DESC hd = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 5 }; OK(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rh))); hd = { D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1 }; OK(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dh))); hd = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE }; OK(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&sh)));
    D3D12_CPU_DESCRIPTOR_HANDLE rt[5]; const UINT step = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV); for (int i = 0; i < 5; ++i) { gt[i] = Target(W, H, gf[i], false); rt[i] = rh->GetCPUDescriptorHandleForHeapStart(); rt[i].ptr += i * step; dev->CreateRenderTargetView(gt[i].Get(), nullptr, rt[i]); } auto dsv = dh->GetCPUDescriptorHandleForHeapStart(); dev->CreateDepthStencilView(dt.Get(), nullptr, dsv);
    static ComPtr<ID3D12Resource> noise; srand(5); auto R = [] { return rand() / (float)RAND_MAX; };
    {   // a texture of noise
        const UINT T = 1024; D3D12_HEAP_PROPERTIES hp = { D3D12_HEAP_TYPE_DEFAULT }; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = d.Height = T; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; ComPtr<ID3D12Resource> x; OK(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&x)));
        std::vector<UINT> n(T * T); for (auto& e : n) e = rand() * 77777u; ComPtr<ID3D12Resource> u = Filled(n.data(), T * T * 4, false); D3D12_TEXTURE_COPY_LOCATION to = { x.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX }, s = { u.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT }; s.PlacedFootprint.Footprint = { DXGI_FORMAT_R8G8B8A8_UNORM, T, T, 1, T * 4 }; list->CopyTextureRegion(&to, 0, 0, 0, &s, nullptr); Transition(x.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); dev->CreateShaderResourceView(x.Get(), nullptr, sh->GetCPUDescriptorHandleForHeapStart()); kept.push_back(u); noise = x;
    }
    // bumpy blocks of 2,048 triangles that share vertices, as merged walls: 1,500 of them round the player
    const int G = 32; std::vector<Vertex> v; std::vector<unsigned short> ix; for (int y = 0; y <= G; ++y) for (int x = 0; x <= G; ++x) { const float a = (float)x / G * 6.2832f, h = (float)y / G; v.push_back({ { cosf(a) * (0.7f + 0.1f * sinf(9 * a + 5 * h)), sinf(a) * (0.7f + 0.1f * cosf(7 * a)), h * 2 }, { cosf(a), sinf(a), 0 }, 0 }); }
    for (int y = 0; y < G; ++y) for (int x = 0; x < G; ++x) { const int i = y * (G + 1) + x; for (int k : { i, i + 1, i + G + 1, i + 1, i + G + 2, i + G + 1 }) ix.push_back((unsigned short)k); }
    const UINT kDraws = 1500, tris = (UINT)ix.size() / 3; ComPtr<ID3D12Resource> vb = Filled(v.data(), v.size() * sizeof v[0], true), ib = Filled(ix.data(), ix.size() * 2, true); std::vector<float> place(kDraws * 8); for (UINT i = 0; i < kDraws; ++i) { float* d = &place[i * 8]; d[0] = (R() - 0.5f) * 5200; d[1] = (R() - 0.5f) * 5200; d[2] = -60; d[3] = 60 + 140 * R(); const float a = R() * 6.28f; d[4] = cosf(a); d[5] = sinf(a); d[6] = d[7] = 0; }
    // numbers: another object every 200 triangles; states: all known
    std::vector<unsigned short> num(kDraws * tris + 2); for (UINT i = 0; i < kDraws * tris; ++i) num[i] = (unsigned short)(1 + (i / 200) % 20000); std::vector<UINT> stay(65536), mixed(65536); stay[0] = mixed[0] = 0; for (UINT i = 1; i < 65536; ++i) { stay[i] = 256; mixed[i] = 256 | (i % 10 == 0 ? 255 : i % 10 == 1 ? 128 : 0); }
    ComPtr<ID3D12Resource> numbers = Filled(num.data(), num.size() * 2, true), stayUp = Filled(stay.data(), 262144, false), stayFast = Filled(stay.data(), 262144, true), mixedUp = Filled(mixed.data(), 262144, false);
    // the camera: 24 degrees round, 38 down, 2,600 units away, a field of view of 26 degrees
    const float yaw = 0.42f, pitch = 0.66f, far_ = 2600; const float eye[3] = { cosf(yaw) * cosf(pitch) * far_, sinf(yaw) * cosf(pitch) * far_, sinf(pitch) * far_ + 60 }; float f[3] = { -cosf(yaw) * cosf(pitch), -sinf(yaw) * cosf(pitch), -sinf(pitch) }, r[3] = { f[1], -f[0], 0 }; float l = sqrtf(r[0] * r[0] + r[1] * r[1]); r[0] /= l; r[1] /= l; const float u[3] = { r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0] };
    const float zn = 200, zf = 12000, sy = 1 / tanf(0.227f), sx = sy * H / W, q = zf / (zf - zn); float vp[16]; for (int i = 0; i < 3; ++i) { vp[i * 4] = r[i] * sx; vp[i * 4 + 1] = u[i] * sy; vp[i * 4 + 2] = f[i] * q; vp[i * 4 + 3] = f[i]; } auto dot = [&](const float* a) { return -(a[0] * eye[0] + a[1] * eye[1] + a[2] * eye[2]); }; vp[12] = dot(r) * sx; vp[13] = dot(u) * sy; vp[14] = dot(f) * q - q * zn; vp[15] = dot(f);
    float frame[64] = {}; memcpy(frame, vp, 64); ComPtr<ID3D12Resource> cb = Filled(frame, 256, false);
    static Cut c; c.flags = 1 | 2 | 64 | 128; c.level = 700; c.floor = 6; const float el = sqrtf(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]); for (int i = 0; i < 3; ++i) c.toEye[i] = eye[i] / el; c.toEye[3] = 1; c.hole[0][2] = 60; c.hole[0][3] = 440; const float over[8] = { 0.3f, 1 / el, 0.61f, 0.3f, 160, 60, 1, 0.07f }; memcpy(c.over, over, 32); c.map[0] = 64; c.map[2] = c.map[3] = 2048; c.fill[0] = 5; c.fill[1] = 0.2f; c.fill[3] = 1;
    {   // pixel -> place: (x / W * 2 - 1, 1 - y / H * 2, z) through the inverse. By columns: the view's own axes
        double a[4][8] = {}; double m[16]; for (int i = 0; i < 16; ++i) m[i] = vp[i]; for (int i = 0; i < 4; ++i) { for (int k = 0; k < 4; ++k) a[i][k] = m[k * 4 + i]; a[i][4 + i] = 1; } for (int i = 0; i < 4; ++i) { int p = i; for (int k = i + 1; k < 4; ++k) if (fabs(a[k][i]) > fabs(a[p][i])) p = k; std::swap(a[i], a[p]); const double e = a[i][i]; for (double& x : a[i]) x /= e; for (int k = 0; k < 4; ++k) if (k != i) { const double g = a[k][i]; for (int j = 0; j < 8; ++j) a[k][j] -= g * a[i][j]; } }
        for (int i = 0; i < 4; ++i) { const double x = a[i][4], y = a[i][5]; c.toLocal[i * 4] = (float)(x * 2 / W); c.toLocal[i * 4 + 1] = (float)(-y * 2 / H); c.toLocal[i * 4 + 2] = (float)a[i][6]; c.toLocal[i * 4 + 3] = (float)(a[i][7] - x + y); }
    }
    for (int i = 0; i < 16384; ++i) { const int x = i % 128 / 6, y = i / 128 / 6, k = (x * 7 + y * 13) % 5; const UINT g = k == 0 ? 65535u : (UINT)((1024 + 10) << 5) | (k == 1 ? 14u : 0u) << 1; c.heights[i >> 1] |= g << (i & 1) * 16; } for (UINT& x : c.floors) x = 0x80078007;
    const UINT cutBytes = (sizeof(Cut) + 255) & ~255u; std::vector<char> two(cutBytes * 2); memcpy(two.data(), &c, sizeof c); c.flags |= 256; memcpy(two.data() + cutBytes, &c, sizeof c); ComPtr<ID3D12Resource> cut = Filled(two.data(), two.size(), false);
    std::vector<char> vs = File(L"vs.dxil"), g1 = File(L"g1.dxil"), g2 = File(L"g2.dxil"), g3 = File(L"g3.dxil"), d2 = File(L"d2.dxil"), d3 = File(L"d3.dxil"), g4 = File(L"g4.dxil"), d4 = File(L"d4.dxil"); ComPtr<ID3D12PipelineState> pg[5], pd[5]; Make k; k.vs = &vs; k.depth = true; k.both = false; k.targets = 5; memcpy(k.format, gf, sizeof gf); k.ps = &g1; pg[1] = Pipeline(k); k.ps = &g2; pg[2] = Pipeline(k); k.ps = &g3; pg[3] = Pipeline(k); k.ps = &g4; pg[4] = Pipeline(k); k.targets = 0; memset(k.format, 0, sizeof k.format); k.ps = nullptr; pd[1] = Pipeline(k); k.ps = &d2; pd[2] = Pipeline(k); k.ps = &d3; pd[3] = Pipeline(k); k.ps = &d4; pd[4] = Pipeline(k);
    ComPtr<ID3D12QueryHeap> qh; D3D12_QUERY_HEAP_DESC qd = { D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 8 }; OK(dev->CreateQueryHeap(&qd, IID_PPV_ARGS(&qh))); ComPtr<ID3D12Resource> qr = Buffer(64, D3D12_HEAP_TYPE_READBACK); UINT64 hz; queue->GetTimestampFrequency(&hz); Run(); kept.clear();
    struct Way { const char* name; int shader; int cut; int word; ID3D12Resource* states; }; const Way ways[] = { { "no test at all", 1, 0, 0, stayUp.Get() }, { "cut 4 as it was", 2, 0, 0, stayUp.Get() }, { "cut 4, the shaders knowing their triangle", 3, 0, 0, stayUp.Get() }, { "cut 5, no draw has a number", 3, 1, 0, stayUp.Get() }, { "cut 5, one number a draw", 3, 1, 1, stayUp.Get() }, { "cut 5, a number each triangle, all stay", 3, 1, 2, stayUp.Get() }, { "  the same, states in the card's memory", 3, 1, 2, stayFast.Get() }, { "cut 5, a number each triangle, a fifth goes", 3, 1, 2, mixedUp.Get() },
        { "cut 5 in pieces: switched off (cut 4)", 4, 0, 0, stayUp.Get() }, { "cut 5 in pieces: all stay", 4, 1, 3, stayUp.Get() }, { "cut 5 in pieces: a fifth goes", 4, 1, 3, mixedUp.Get() }, { "cut 5 in pieces: every piece by itself", 4, 1, 4, stayUp.Get() } };
    struct Bit { UINT first, count, state; }; std::vector<std::vector<Bit>> bits[3]; for (int m = 0; m < 3; ++m) for (UINT i = 0; i < kDraws; ++i) { bits[m].emplace_back(); auto& b = bits[m].back(); for (UINT t = 0; t < tris; ++t) { const UINT s = (m == 1 ? mixed : stay)[num[i * tris + t]]; const bool cutHere = m == 2 && (i * tris + t) % 200 == 0; if ((s & 255) == 255) { b.push_back({ t, 0, s }); continue; } if (!b.empty() && b.back().state == s && b.back().first + b.back().count == t && !cutHere) ++b.back().count; else b.push_back({ t, 1, s }); } b.erase(std::remove_if(b.begin(), b.end(), [](const Bit& x) { return !x.count; }), b.end()); }
    for (auto& b : bits) { size_t n = 0; for (auto& x : b) n += x.size(); printf("%zu pieces; ", n); } printf("\n");
    enum { kWays = sizeof ways / sizeof ways[0] }; std::vector<double> ms[kWays][3];
    const int rounds = GetEnvironmentVariableA("OBJID_DEBUG", nullptr, 0) ? 1 : 60; for (int round = 0; round < rounds; ++round) for (int w = 0; w < kWays; ++w) {
        const Way& y = ways[w]; ID3D12DescriptorHeap* heaps[] = { sh.Get() }; list->SetDescriptorHeaps(1, heaps); list->SetGraphicsRootSignature(root.Get()); const float zero[4] = {}; for (auto& x : rt) list->ClearRenderTargetView(x, zero, 0, nullptr); list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr); const D3D12_VIEWPORT vpt = { 0, 0, (float)W, (float)H, 0, 1 }; const D3D12_RECT rc = { 0, 0, (LONG)W, (LONG)H }; list->RSSetViewports(1, &vpt); list->RSSetScissorRects(1, &rc);
        list->SetGraphicsRootConstantBufferView(kFrame, cb->GetGPUVirtualAddress()); list->SetGraphicsRootConstantBufferView(kCut, cut->GetGPUVirtualAddress() + y.cut * cutBytes); list->SetGraphicsRootShaderResourceView(kNumbers, numbers->GetGPUVirtualAddress()); list->SetGraphicsRootShaderResourceView(kStates, y.states->GetGPUVirtualAddress()); list->SetGraphicsRoot32BitConstant(kWord, 0, 0); list->SetGraphicsRootDescriptorTable(kTexture, sh->GetGPUDescriptorHandleForHeapStart());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); const D3D12_VERTEX_BUFFER_VIEW vv = { vb->GetGPUVirtualAddress(), (UINT)(v.size() * sizeof v[0]), sizeof v[0] }; const D3D12_INDEX_BUFFER_VIEW iv = { ib->GetGPUVirtualAddress(), (UINT)ix.size() * 2, DXGI_FORMAT_R16_UINT }; list->IASetVertexBuffers(0, 1, &vv); list->IASetIndexBuffer(&iv);
        for (int pass = 0; pass < 2; ++pass) {
            list->OMSetRenderTargets(pass ? 5 : 0, pass ? rt : nullptr, FALSE, &dsv); list->SetPipelineState((pass ? pg : pd)[y.shader].Get()); list->EndQuery(qh.Get(), D3D12_QUERY_TYPE_TIMESTAMP, pass * 2);
            for (UINT i = 0; i < kDraws; ++i) { list->SetGraphicsRoot32BitConstants(kDraw, 8, &place[i * 8], 0); if (y.word > 2) { for (const Bit& b : bits[y.word == 4 ? 2 : y.states == mixedUp.Get() ? 1 : 0][i]) { list->SetGraphicsRoot32BitConstant(kWord, b.state, 0); list->DrawIndexedInstanced(b.count * 3, 1, b.first * 3, 0, 0); } continue; } if (y.word) list->SetGraphicsRoot32BitConstant(kWord, y.word == 1 ? 0x80000000u | (i + 1) : 1 + i * tris, 0); list->DrawIndexedInstanced(tris * 3, 1, 0, 0, 0); }
            list->EndQuery(qh.Get(), D3D12_QUERY_TYPE_TIMESTAMP, pass * 2 + 1);
        }
        list->ResolveQueryData(qh.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 4, qr.Get(), 0); Run(); const UINT64* t; OK(qr->Map(0, nullptr, (void**)&t)); if (round >= rounds / 6) { ms[w][0].push_back((t[1] - t[0]) * 1000.0 / hz); ms[w][1].push_back((t[3] - t[2]) * 1000.0 / hz); ms[w][2].push_back((t[1] - t[0] + t[3] - t[2]) * 1000.0 / hz); } qr->Unmap(0, nullptr);
    }
    printf("%u draws, %.1f million triangles, %u x %u, two passes; medians of 50, ms\n%-46s %8s %8s %8s\n", kDraws, kDraws * tris / 1e6, W, H, "", "depth", "g-buffer", "both"); double was = 0;
    for (int w = 0; w < kWays; ++w) { double m[3]; for (int i = 0; i < 3; ++i) { auto& x = ms[w][i]; std::sort(x.begin(), x.end()); m[i] = x[x.size() / 2]; } if (w == 1) was = m[2]; printf("%-46s %8.3f %8.3f %8.3f", ways[w].name, m[0], m[1], m[2]); if (w > 1) printf("   %+.3f to cut 4 as it was", m[2] - was); printf("\n"); }
}
int main(int n, char** a)
{
    wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); dir = p; dir.resize(dir.find_last_of(L'\\') + 1); if (GetEnvironmentVariableA("OBJID_DEBUG", nullptr, 0)) { ComPtr<ID3D12Debug> d; if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&d)))) d->EnableDebugLayer(); else { printf("OBJID_DEBUG: no debug layer here (d3d12SDKLayers.dll: Windows' Graphics Tools)\n"); return 2; } }
    ComPtr<IDXGIFactory6> f; OK(CreateDXGIFactory2(0, IID_PPV_ARGS(&f))); ComPtr<IDXGIAdapter1> ad; f->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad)); const bool warp = n > 2 && !strcmp(a[2], "warp"); if (warp) { ad.Reset(); f->EnumWarpAdapter(IID_PPV_ARGS(&ad)); } DXGI_ADAPTER_DESC1 d; ad->GetDesc1(&d); printf("%ls\n", d.Description); OK(D3D12CreateDevice(ad.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&dev)));
    D3D12_COMMAND_QUEUE_DESC q = {}; OK(dev->CreateCommandQueue(&q, IID_PPV_ARGS(&queue))); OK(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))); OK(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list))); OK(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))); event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Root(); if (n < 2 || !strcmp(a[1], "number")) Numbers(); if (n < 2 || !strcmp(a[1], "cost")) Cost(); ComPtr<ID3D12InfoQueue> iq; if (SUCCEEDED(dev.As(&iq))) { for (UINT64 i = 0; i < iq->GetNumStoredMessages() && i < 12; ++i) { SIZE_T s = 0; iq->GetMessage(i, nullptr, &s); std::vector<char> b(s); auto* m = (D3D12_MESSAGE*)b.data(); iq->GetMessage(i, m, &s); if (m->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) printf("debug layer: %s\n", m->pDescription); } }
    printf("%s\n", bad ? "FAILED" : "all as it should be"); return bad ? 1 : 0;
}
