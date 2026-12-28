// The red crosshair over an enemy, with the chance to hit beside it, or an X when there is no shot; outside a fight the same one in yellow is the mouse's arrow. Part of f4rhi.cpp; needs bar.inl (its one-quad drawing).
// The picture is made in cross_paint.h: a shaded ring, thick for its size, with four short points that hardly stand out of it, four dark ticks and a dot inside; some 49 pixels at 3840x2160, in a field of 56. The number stands beside it, white with a dark edge. Painted anew only when what it says changes.
extern "C++" {
#include "cross_paint.h"
namespace fight {
static struct { std::atomic<bool> on{ false }, near_{ false }, yellow{ false }; std::atomic<float> x{ 0 }, y{ 0 }; std::atomic<int> says{ -1 }; std::atomic<double> at{ 0 }; } cross;   // says: per cent, -1: an X, -2: nothing. x, y: 0..1
static struct { bool yellow = false; int says = -9, w = 0, h = 0, mid = 0; float scale = 0; std::vector<unsigned> dots; ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11ShaderResourceView> srv; } mark;
static bool PaintCross(int says, float s, bool yellow = false)   // s: 1 at 2160 lines
{
    int w, h, mid; if (!crosspaint::Paint(says, s, yellow, mark.dots, w, h, mid)) return false;
    if (w != mark.w || h != mark.h) { mark.t.Reset(); mark.srv.Reset(); mark.w = mark.h = 0; D3D11_TEXTURE2D_DESC d = {}; d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; if (FAILED(g.device11->CreateTexture2D(&d, nullptr, &mark.t)) || FAILED(g.device11->CreateShaderResourceView(mark.t.Get(), nullptr, &mark.srv))) return false; mark.w = w; mark.h = h; }
    mark.mid = mid; mark.says = says; mark.yellow = yellow; mark.scale = s; g.context11->UpdateSubresource(mark.t.Get(), 0, nullptr, mark.dots.data(), w * 4, 0); return true;
}
static void DrawCross(IDXGISwapChain* chain, int background)   // main thread, after the bar and the words
{
    static bool primed = false; if (!primed && cross.near_ && background == 0 && g.device11 && OnMainThread()) { primed = true; PaintCross(-1, 1); mark.says = -8; return; }   // the first letter costs some 8 ms: with the beginning of a fight, not on the first look at an enemy
    if (!cross.on || NowMs() - cross.at > 250 || !classic::On() || background || !chain || !OnMainThread() || (!cross.yellow && !floattext::Shown()) || !bar::Ready()) return; ComPtr<ID3D11Texture2D> back; if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return; D3D11_TEXTURE2D_DESC d; back->GetDesc(&d); const float W = (float)d.Width, H = (float)d.Height, s = max(0.4f, H / 2160);
    ID3D11DeviceContext* const c = g.context11.Get(); static bool broken = false; if (broken) return; if (mark.says != cross.says || mark.yellow != cross.yellow || mark.scale != s) { const double t = NowMs(); if (!PaintCross(cross.says, s, cross.yellow)) { broken = true; Log("combat: the crosshair could not be painted"); return; } static int said = 0; if (said++ < 6) Log("combat: the crosshair, %d x %d, painted in %.2f ms", mark.w, mark.h, NowMs() - t); }
    ComPtr<ID3D11RenderTargetView> rtv; if (FAILED(g.device11->CreateRenderTargetView(back.Get(), nullptr, &rtv))) return; const float x = floorf(cross.x * W + 0.5f) - mark.mid, y = floorf(cross.y * H + 0.5f) - mark.mid; auto& q = bar::gpu;
    ContextState11 saved(c); const float k[8] = { x * 2 / W - 1, 1 - y * 2 / H, mark.w * 2 / W, mark.h * -2 / H, (float)mark.w, (float)mark.h, 0, 0 }; c->UpdateSubresource(q.cb.Get(), 0, nullptr, k, 0, 0); const D3D11_VIEWPORT vp = { 0, 0, W, H, 0, 1 }; const D3D11_RECT sc = { 0, 0, (LONG)W, (LONG)H }; const float factor[4] = {}; ID3D11RenderTargetView* to = rtv.Get(); ID3D11ShaderResourceView* in = mark.srv.Get(); ID3D11ShaderResourceView* none = nullptr; ID3D11Buffer* cb = q.cb.Get();
    c->OMSetRenderTargets(1, &to, nullptr); c->OMSetBlendState(q.blend.Get(), factor, ~0u); c->OMSetDepthStencilState(q.depth.Get(), 0); c->RSSetState(q.raster.Get()); c->RSSetViewports(1, &vp); c->RSSetScissorRects(1, &sc); c->IASetInputLayout(nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); c->VSSetShader(q.vs.Get(), nullptr, 0); c->VSSetConstantBuffers(0, 1, &cb);
    c->PSSetShader(q.ps.Get(), nullptr, 0); c->GSSetShader(nullptr, nullptr, 0); c->HSSetShader(nullptr, nullptr, 0); c->DSSetShader(nullptr, nullptr, 0); c->PSSetShaderResources(0, 1, &in); c->Draw(4, 0); c->PSSetShaderResources(0, 1, &none);
}
}   // namespace fight
namespace combat { static void Draw(IDXGISwapChain* chain, int background) { fight::DrawCross(chain, background); } }
}
