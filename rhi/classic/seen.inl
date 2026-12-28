// Test word "classic seen NAME": what one frame shows, as numbers for a program outside (devtools/classic/places_score.cs). Part of outline.inl; nothing happens unless the word is given.
//
//   f4rhi_shots\NAME.seen : one line of text, then the depth of the world as drawn (w x h, 32 bits a pixel, the depth in the lower 24), then the player alone (bw x bh, the same, the
//   depth 1 where he is not), at the size of the finished picture. With both one can tell, for each pixel of him, whether something stands before him, and for each place of the
//   ground, whether it is to be seen, covered, or missing. The line: "seen W H w h bx by bw bh", feet x y z, camera x y z, forward, right, up, angle of view, aspect, the 16 numbers of the view-projection, the 3 of its origin.
//   "classic seen !off" and "!on": nothing is cut away at all, and again as before: the same words then save what really stands there.
namespace seen {
static char name[64] = "";
static bool Copy(ID3D11Texture2D* from, UINT x, UINT y, UINT w, UINT h, FILE* f)
{
    D3D11_TEXTURE2D_DESC d; from->GetDesc(&d); d.MipLevels = d.ArraySize = 1; d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ComPtr<ID3D11Texture2D> to; D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(g.device11->CreateTexture2D(&d, nullptr, &to))) return false; g.context11->CopySubresourceRegion(to.Get(), 0, 0, 0, 0, from, 0, nullptr); if (FAILED(g.context11->Map(to.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    for (UINT k = 0; k < h; ++k) fwrite(static_cast<const char*>(m.pData) + (size_t)m.RowPitch * (y + k) + x * 4, 4, w, f); g.context11->Unmap(to.Get(), 0); return true;
}
static void Take(ID3D11ShaderResourceView* scene, ID3D11Texture2D* mask, const float* box, UINT W, UINT H)   // main thread, the picture finished
{
    if (!name[0]) return; char what[64]; strcpy_s(what, name); name[0] = 0; view::Pose p; float at[8] = {}; CameraRead cam = {}; CameraPick pick = {}; const UINT w = (UINT)RenderW(), h = (UINT)RenderH(); if (!scene || !mask || !classic::ReadPose(p) || !ReadPlayerPlace(at) || !ReadCameraCache(&cam, &pick)) { Log("classic: seen %s: not taken", what); return; }
    ComPtr<ID3D11Resource> r; ComPtr<ID3D11Texture2D> depth; scene->GetResource(&r); if (!r || FAILED(r.As(&depth))) return; D3D11_TEXTURE2D_DESC d; depth->GetDesc(&d); if ((d.Format != DXGI_FORMAT_R24G8_TYPELESS && d.Format != DXGI_FORMAT_D24_UNORM_S8_UINT) || w > d.Width || h > d.Height) { Log("classic: seen %s: the depth is of format %d, %u x %u", what, (int)d.Format, d.Width, d.Height); return; }
    const UINT bx = (UINT)std::max(0.f, box[0]), by = (UINT)std::max(0.f, box[1]), bw = (UINT)std::min((float)W, box[2]) - bx, bh = (UINT)std::min((float)H, box[3]) - by; char path[160]; CreateDirectoryA("f4rhi_shots", nullptr); sprintf_s(path, "f4rhi_shots\\%s.seen", what); FILE* f = nullptr; if (fopen_s(&f, path, "wb") || !f) return;
    fprintf(f, "seen %u %u %u %u %u %u %u %u %.3f %.3f %.3f", W, H, w, h, bx, by, bw, bh, at[4], at[5], at[6]); for (const view::V3& v : { p.at, p.forward, p.right, p.up }) fprintf(f, " %.6f %.6f %.6f", v.x, v.y, v.z); fprintf(f, " %.5f %.6f", p.fov, p.aspect); for (float v : cam.viewProj) fprintf(f, " %.9g", v); for (int i = 0; i < 3; ++i) fprintf(f, " %.3f", cam.posAdjust[i]); fprintf(f, "\n");
    const bool ok = Copy(depth.Get(), 0, 0, w, h, f) && Copy(mask, bx, by, bw, bh, f); fclose(f); Log("classic: seen %s: %s (%u x %u, the player in %u x %u at %u %u)", what, ok ? "written" : "FAILED", w, h, bw, bh, bx, by);
}
}   // namespace seen
