// backs_test: how the backs of cut walls are drawn indoors (cut.hlsli, F4CutBack), on a card or on WARP, without the game: a wall 100 units before the player, turned away from the camera, with plates before it, and a real ray
// tracing scene of them that lies elsewhere, as the game's does. Every pixel against what the rules say. backs_test.exe [warp]. Built by build_backs.ps1; run through a lock on the card if others use it.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include "backs_vs.h"
#include "backs_ps.h"
using Microsoft::WRL::ComPtr;
#define HR(x) do { const HRESULT hr_ = (x); if (FAILED(hr_)) { printf("%s: 0x%08lx (line %d)\n", #x, (unsigned long)hr_, __LINE__); exit(2); } } while (0)
struct Cut { float toLocal[16]; UINT flags; float level, soft, floor; float toEye[4]; float hole[8][4]; float over[8]; float map[4]; UINT heights[8192], floors[2048]; float fill[4]; float ground[4]; unsigned char under[4096]; float lean[4]; float water[4]; };   // cutaway.inl, CutConstants
struct Asks { float other[16]; float from[3]; UINT asks; };
static ComPtr<ID3D12Device5> d; enum { S = 256 }; static const float kWall = 100, kScene[3] = { 1000, 2000, 3000 };
static ComPtr<ID3D12Resource> Buffer(UINT64 n, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state, const void* data = nullptr, size_t bytes = 0)
{
    D3D12_HEAP_PROPERTIES h = {}; h.Type = heap; D3D12_RESOURCE_DESC r = {}; r.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; r.Width = n; r.Height = 1; r.DepthOrArraySize = 1; r.MipLevels = 1; r.SampleDesc.Count = 1; r.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; if (heap == D3D12_HEAP_TYPE_DEFAULT) r.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> b; HR(d->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &r, state, nullptr, IID_PPV_ARGS(&b))); if (data) { void* p; HR(b->Map(0, nullptr, &p)); memcpy(p, data, bytes); b->Unmap(0, nullptr); } return b;
}
static void Quad(std::vector<float>& v, float x, float y0, float y1, float z0, float z1, bool towards)   // towards: it faces the camera, which is at +x
{
    const float a[3] = { x, y0, z0 }, b[3] = { x, y1, z0 }, c[3] = { x, y1, z1 }, e[3] = { x, y0, z1 }; const float* t[6] = { a, b, c, a, c, e }; if (!towards) { t[1] = c; t[2] = b; t[4] = e; t[5] = c; } for (const float* p : t) v.insert(v.end(), p, p + 3);
}
struct Case { const char* name; int way; bool asks; UINT state; };
static int Want(const Case& c, float y, float z)
{
    if (c.state == (256 | 4096 | 255) || (c.state == (256 | 4096 | 1024 | 255 | (32768u + 30) << 16) && z > 30)) return 1;
    const bool low = y < 0, front = (y > -64 && y < -32) || (y > 0 && y < 32); const float end = low ? 56.f : 150.f; if (z > end) return 1; const bool rim = z > end - 24 && z > 8;
    if (c.way == 0) return rim ? 3 : 2; if (c.way > 1 && low) return z <= -4 ? 2 : c.way == 4 && z < end - 6 ? 4 : 3; if (c.way == 2 || !c.asks) return 2; return rim && front ? 3 : 2;
}
int main(int argc, char** argv)
{
    ComPtr<IDXGIFactory4> f; HR(CreateDXGIFactory1(IID_PPV_ARGS(&f))); ComPtr<IDXGIAdapter> a; if (argc > 1 && !strcmp(argv[1], "warp")) HR(f->EnumWarpAdapter(IID_PPV_ARGS(&a))); else HR(f->EnumAdapters(0, &a)); DXGI_ADAPTER_DESC ad; a->GetDesc(&ad); printf("%ls\n", ad.Description);
    if (FAILED(D3D12CreateDevice(a.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&d)))) { puts("no such device: nothing tested"); return 3; } D3D12_FEATURE_DATA_D3D12_OPTIONS5 o = {}; d->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o, sizeof o); if (o.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) { puts("no inline ray tracing: nothing tested"); return 3; }
    ComPtr<ID3D12CommandQueue> q; D3D12_COMMAND_QUEUE_DESC qd = {}; HR(d->CreateCommandQueue(&qd, IID_PPV_ARGS(&q))); ComPtr<ID3D12CommandAllocator> al; HR(d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&al))); ComPtr<ID3D12GraphicsCommandList4> l; HR(d->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, al.Get(), nullptr, IID_PPV_ARGS(&l)));
    // the scene: the wall itself, turned away; before it, by stretches of 32: a front at once (-64, 0), a back (32), a front farther off, in a cell that is cut lower (64), nothing (96)
    std::vector<float> v; Quad(v, kWall, -128, 128, 0, 300, false); Quad(v, kWall + 8, -64, -32, 0, 300, true); Quad(v, kWall + 8, 0, 32, 0, 300, true); Quad(v, kWall + 8, 32, 64, 0, 300, false); Quad(v, kWall + 40, 64, 96, 0, 300, true);
    auto verts = Buffer(v.size() * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, v.data(), v.size() * 4);
    D3D12_RAYTRACING_GEOMETRY_DESC g = {}; g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES; g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE; g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT; g.Triangles.VertexCount = (UINT)v.size() / 3; g.Triangles.VertexBuffer = { verts->GetGPUVirtualAddress(), 12 };
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bi = {}, ti = {}; bi.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL; bi.NumDescs = 1; bi.pGeometryDescs = &g; ti.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL; ti.NumDescs = 1;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO bp = {}, tp = {}; d->GetRaytracingAccelerationStructurePrebuildInfo(&bi, &bp); d->GetRaytracingAccelerationStructurePrebuildInfo(&ti, &tp); const auto kAs = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE; const auto kUav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    auto blas = Buffer(bp.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, kAs), tlas = Buffer(tp.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, kAs), s1 = Buffer(bp.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, kUav), s2 = Buffer(tp.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, kUav);
    D3D12_RAYTRACING_INSTANCE_DESC in = {}; for (int i = 0; i < 3; ++i) { in.Transform[i][i] = 1; in.Transform[i][3] = kScene[i]; } in.InstanceMask = 1; in.AccelerationStructure = blas->GetGPUVirtualAddress(); auto inst = Buffer(sizeof in, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, &in, sizeof in); ti.InstanceDescs = inst->GetGPUVirtualAddress();
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC b = {}; b.Inputs = bi; b.DestAccelerationStructureData = blas->GetGPUVirtualAddress(); b.ScratchAccelerationStructureData = s1->GetGPUVirtualAddress(); l->BuildRaytracingAccelerationStructure(&b, 0, nullptr); D3D12_RESOURCE_BARRIER u = {}; u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; l->ResourceBarrier(1, &u);
    b.Inputs = ti; b.DestAccelerationStructureData = tlas->GetGPUVirtualAddress(); b.ScratchAccelerationStructureData = s2->GetGPUVirtualAddress(); l->BuildRaytracingAccelerationStructure(&b, 0, nullptr); l->ResourceBarrier(1, &u);
    { D3D12_RESOURCE_BARRIER w = {}; w.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING; l->ResourceBarrier(1, &w); }   // with the UAV barrier alone, a draw right after the build in the same list finds nothing on a GeForce RTX 5090
    D3D12_ROOT_PARAMETER rp[4] = {}; rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; rp[0].Descriptor = { 0, 1 }; rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; rp[1].Descriptor = { 0, 1 }; rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; rp[2].Descriptor = { 1, 1 }; rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[3].Constants = { 3, 1, 1 };
    D3D12_ROOT_SIGNATURE_DESC rd = { 4, rp, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE }; ComPtr<ID3DBlob> blob, err; HR(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err)); ComPtr<ID3D12RootSignature> root; HR(d->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)));
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {}; pd.pRootSignature = root.Get(); pd.VS = { g_VSMain, sizeof g_VSMain }; pd.PS = { g_PSMain, sizeof g_PSMain }; pd.BlendState.RenderTarget[0].RenderTargetWriteMask = 15; pd.SampleMask = ~0u; pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; pd.NumRenderTargets = 1; pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM; pd.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pso; HR(d->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso)));
    static const Case cases[] = { { "0, as it was", 0, true, 0 }, { "1", 1, true, 0 }, { "2", 2, true, 0 }, { "3", 3, true, 0 }, { "4, as built in", 4, true, 0 }, { "1, no scene", 1, false, 0 }, { "4, no scene", 4, false, 0 }, { "4, a thing of its own that stays", 4, true, 256 | 4096 }, { "4, a thing of its own that goes", 4, true, 256 | 4096 | 255 }, { "4, a thing of its own that goes over 30", 4, true, 256 | 4096 | 1024 | 255 | (32768u + 30) << 16 } }; enum { K = sizeof cases / sizeof *cases };
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC td = {}; td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; td.Width = S; td.Height = S * K; td.DepthOrArraySize = 1; td.MipLevels = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET; ComPtr<ID3D12Resource> t; HR(d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&t)));
    ComPtr<ID3D12DescriptorHeap> rh; D3D12_DESCRIPTOR_HEAP_DESC hd = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 }; HR(d->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rh))); const auto rtv = rh->GetCPUDescriptorHandleForHeapStart(); d->CreateRenderTargetView(t.Get(), nullptr, rtv); const float none[4] = {}; l->ClearRenderTargetView(rtv, none, 0, nullptr);
    std::vector<ComPtr<ID3D12Resource>> keep; l->SetPipelineState(pso.Get()); l->SetGraphicsRootSignature(root.Get()); l->OMSetRenderTargets(1, &rtv, FALSE, nullptr); l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); l->SetGraphicsRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
    static Cut c; for (int i = 0; i < K; ++i) {
        memset(&c, 0, sizeof c); c.toLocal[3] = kWall; c.toLocal[4] = 1; c.toLocal[7] = -128; c.toLocal[9] = -1; c.toLocal[11] = 200.f + S * i; c.toLocal[15] = 1; c.flags = 1 | 2 | 4 | cases[i].way << 12 | (cases[i].state ? 256 : 0); c.toEye[0] = 0.90137f; c.toEye[2] = 0.43303f; c.map[0] = 64; c.map[2] = c.map[3] = 2048; c.fill[3] = 1;
        for (int y = 0; y < 128; ++y) for (int x = 0; x < 128; ++x) { const float at = y * 32.f - 2048; const UINT h = 32768 + (at < 0 || (at >= 64 && at < 96 && x == 68) ? 56 : 150); c.heights[(y * 128 + x) >> 1] |= h << ((x & 1) * 16); } for (UINT& w : c.floors) w = 32768u | 32768u << 16;
        Asks k = {}; memcpy(k.from, kScene, 12); k.asks = cases[i].asks ? 128 : 0; keep.push_back(Buffer((sizeof c + 255) & ~255ull, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, &c, sizeof c)); l->SetGraphicsRootConstantBufferView(2, keep.back()->GetGPUVirtualAddress()); keep.push_back(Buffer(256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, &k, sizeof k)); l->SetGraphicsRootConstantBufferView(1, keep.back()->GetGPUVirtualAddress());
        l->SetGraphicsRoot32BitConstant(3, cases[i].state, 0); const D3D12_VIEWPORT vp = { 0, (float)(S * i), S, S, 0, 1 }; const D3D12_RECT sc = { 0, S * i, S, S * (i + 1) }; l->RSSetViewports(1, &vp); l->RSSetScissorRects(1, &sc); l->DrawInstanced(3, 1, 0, 0);
    }
    D3D12_RESOURCE_BARRIER tb = {}; tb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; tb.Transition = { t.Get(), 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE }; l->ResourceBarrier(1, &tb); auto back = Buffer(S * 4 * S * K, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST); D3D12_TEXTURE_COPY_LOCATION from = {}, to = {}; from.pResource = t.Get(); from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; to.pResource = back.Get(); to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; to.PlacedFootprint.Footprint = { DXGI_FORMAT_R8G8B8A8_UNORM, S, S * K, 1, S * 4 }; l->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    HR(l->Close()); ID3D12CommandList* run[1] = { l.Get() }; q->ExecuteCommandLists(1, run); ComPtr<ID3D12Fence> fe; HR(d->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fe))); HR(q->Signal(fe.Get(), 1)); for (int i = 0; i < 2000 && fe->GetCompletedValue() < 1; ++i) Sleep(10); if (fe->GetCompletedValue() != 1) { printf("the device is lost or hangs: 0x%08lx\n", (unsigned long)d->GetDeviceRemovedReason()); return 2; }
    const unsigned char* px; HR(back->Map(0, nullptr, (void**)&px)); int bad = 0; for (int i = 0; i < K; ++i) { int n[5] = {}, wrong = 0; float at[2] = {}; int got = 0; for (int y = 0; y < S; ++y) for (int x = 0; x < S; ++x) { const int r = px[((i * S + y) * S + x) * 4]; const float wy = x + 0.5f - 128, wz = 200 - (y + 0.5f); if (r < 5) ++n[r]; if (r != Want(cases[i], wy, wz) && !wrong++) { at[0] = wy; at[1] = wz; got = r; } }
        printf("%s %-42s cut away %6d, not drawn %6d, black %6d, own colour %6d", wrong ? "FAIL" : "ok  ", cases[i].name, n[1], n[2], n[3], n[4]); if (wrong) printf("; %d pixels wrong, the first at %.1f beside, %.1f high: %d", wrong, at[0], at[1], got); printf("\n"); bad += wrong != 0; }
    puts(bad ? "NOT all right" : "all right"); return bad != 0;
}
