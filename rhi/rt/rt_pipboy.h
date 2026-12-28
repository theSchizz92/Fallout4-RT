// The player's own light - the Pip-Boy light, a power armour's headlamp, a mining helmet's lamp - in the lamp pass
// (F4RHI_PIPBOYSHADOW=1, F4RHI_PIPBOYLIGHT_MODE; design: docs\port\rt_pipboy.md). Plain arithmetic on rtp::Light, shared
// by rhi\f4rhi.cpp and rhi\rt\test\lights_test.cpp; nothing here reads the game.
//
//   place     in first person the game puts the light at a node of the animated arms (PlayerCharacter::UpdateActor3DPosition
//             0x140ebe600), which sways with the idle animation. The pass puts it at a fixed place in the camera's frame
//             instead - PipboyParams::offset, to the right, up and ahead of the eye - so that its shadows stand still
//             while the player does, and are seen at all: a light AT the eye throws every shadow behind its caster.
//   torch     flashlight mode: the same light as a cone ahead (LIGHT_SPOT | LIGHT_HEMI, read by rt_lights.hlsl's
//             TorchCone), its axis following the view direction through PipboyAxis.
#pragma once
#include <cmath>
#include "rt_passes.h"

namespace rtp {

struct PipboyParams {
    int   mode = 0;                         // 0 the game's own (nothing is done), 1 its own shape with shadows, 2 a torch with shadows
    float offset[3] = { -10, -8, 0 };       // first person: the light's place from the eye, in units to the right, up and ahead
    float size = 3;                         // radius of its source (soft edges); 0: a point. Under 64
    float outerDeg = 35, innerDeg = 22;     // torch: half angles of the cone's edge and of its full-strength middle
    float spill = 0.06f;                    // torch: level of the dim light over the half space ahead, as a share of the middle's (under 1)
    float reach = 2;                        // torch: its radius over the game's light's
    float gain = 4;                         // torch: its strength over the game's light's at most (PipboyGain)
    float follow = 0.07f;                   // torch: seconds the axis takes to cover 63 % of a change of the view direction (0: at once)
};

// The cone's level at the cosine c of the angle from the axis (rt_lights.hlsl TorchCone).
inline float PipboySmooth(float a, float b, float x) { float t = (x - a) / (b - a); t = t < 0 ? 0 : t > 1 ? 1 : t; return t * t * (3 - 2 * t); }
inline float PipboyCone(float c, float cosOuter, float cosInner, float spill)
{
    if (c <= 0) return 0;
    const float beam = PipboySmooth(cosOuter, cosInner > cosOuter + 1e-4f ? cosInner : cosOuter + 1e-4f, c);
    const float s = spill * PipboySmooth(0.0f, 0.3f, c);
    return s + (1 - s) * beam;
}
// What the torch's middle is multiplied by so that the torch sends out what the light sent out as a sphere: 4 pi over
// the cone's level summed over the sphere (numerically), `gain` at most - the whole sum would be near 12 for the
// defaults, a white-out at arm's length, so the default keeps a third of it and the torch is dimmer in sum than the sphere.
inline float PipboyGain(const PipboyParams& p)
{
    const float d2r = 0.01745329252f, co = std::cos(p.outerDeg * d2r), ci = std::cos(p.innerDeg * d2r);
    double sum = 0; const int n = 512;
    for (int i = 0; i < n; ++i) { const double c = (i + 0.5) / n; sum += PipboyCone((float)c, co, ci, p.spill) / n; }   // equal steps of the cosine: equal solid angles (2 pi each over n)
    const double equal = sum > 1e-6 ? 2.0 / sum : 1.0;   // 4 pi / (2 pi x sum)
    return (float)(equal < p.gain ? equal : p.gain);
}
// The light at its place in the camera's frame (eye, and the unit vectors to the right, up and ahead, in the lights' space).
inline void PipboyPlace(Light& l, const float* eye, const float* right, const float* up, const float* ahead, const PipboyParams& p)
{
    for (int k = 0; k < 3; ++k) l.pos[k] = eye[k] + right[k] * p.offset[0] + up[k] * p.offset[1] + ahead[k] * p.offset[2];
}
// The torch's axis this frame: `axis` (the last one; any vector of no length to start) moved toward `ahead` by what
// `seconds` allows, and made a unit vector.
inline void PipboyAxis(float* axis, const float* ahead, float seconds, const PipboyParams& p)
{
    const float had = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
    float k = !(had > 0.25f) || !(p.follow > 1e-4f) ? 1.0f : 1.0f - std::exp(-(seconds > 0 ? seconds : 0) / p.follow);
    if (had > 0.25f && axis[0] * ahead[0] + axis[1] * ahead[1] + axis[2] * ahead[2] < 0.5f) k = 1;   // (a turn of more than 60 degrees in one step: a cut, not a move)
    float v[3]; for (int i = 0; i < 3; ++i) v[i] = axis[i] + (ahead[i] - axis[i]) * k;
    const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3; ++i) axis[i] = len > 1e-4f ? v[i] / len : ahead[i];
}
// l, the game's light (a sphere), as the torch along `axis`.
inline void PipboyTorch(Light& l, const float* axis, const PipboyParams& p)
{
    const float d2r = 0.01745329252f; float outer = p.outerDeg, inner = p.innerDeg;
    if (!(outer >= 5 && outer <= 85)) outer = 35; if (!(inner >= 1 && inner < outer)) inner = outer * 0.6f;
    float spill = p.spill; if (!(spill >= 0)) spill = 0; if (spill > 0.9f) spill = 0.9f;
    PipboyParams q = p; q.outerDeg = outer; q.innerDeg = inner; q.spill = spill; const float gain = PipboyGain(q);
    l.flags = (l.flags & ~(UINT)(LIGHT_SPOT | LIGHT_HEMI | LIGHT_BOX)) | LIGHT_SPOT | LIGHT_HEMI;
    for (int k = 0; k < 3; ++k) { l.axis[k] = axis[k]; l.color[k] *= gain; }
    l.cosOuter = std::cos(outer * d2r); l.exponent = std::floor(std::cos(inner * d2r) * 1024.0f) + spill;
    l.radius *= p.reach >= 1 && p.reach <= 8 ? p.reach : 2.0f;
}
// The constant the pass is told the player's light with (rtp::Constants::pad2): 1 + its index + its source radius / 64.
inline float PipboyConstant(UINT index, float size) { float s = size >= 0 ? size : 0; if (s > 63) s = 63; return (float)(index + 1) + s / 64.0f; }
// How the pass takes it (rtp::Constants::pad1; rt_lights.hlsl PlayerFp, PlayerStride, PlayerFpRecord).
//   firstPerson  what the light gives first-person pixels (the arms, the weapon, a power armour's frame):
//                0 nothing, 1 what the light gives them where and as the GAME has it (record `gameRecord` of the light
//                buffer: the game's own draw gave them exactly that), 2 what it gives them from the pass's place
//                beside the eye (white at arm's length: the first build's fault, kept for comparison)
//   stride       2: where the light is a pixel's main lamp the pixel's shadow ray is sent every other frame (a chequerboard
//                that swaps each frame; last frame's share is handed on between); 1: every frame
//   bodyStops    the player's own body throws a shadow in it (a light held out from him)
inline float PipboyOptions(int firstPerson, int stride, UINT gameRecord, bool bodyStops = false)
{
    const UINT fp = firstPerson == 2 ? 0u : firstPerson == 1 ? 2u : 1u;
    return (float)(fp | (stride >= 2 ? 4u : 0u) | (bodyStops ? 8u : 0u) | (gameRecord << 4));
}
// The test switch F4RHI_PIPBOYLIGHT_TEST=sphere: a spot (a power armour's headlamp) taken as the Pip-Boy's own light is -
// a sphere of radius 800 - so that both modes can be tried with a character in power armour.
inline void PipboyTestSphere(Light& l)
{
    if (!(l.flags & LIGHT_SPOT) || (l.flags & LIGHT_BOX)) return;
    l.flags &= ~(UINT)(LIGHT_SPOT | LIGHT_HEMI); l.radius = 800; l.cosOuter = 0; l.exponent = 0;
}

}   // namespace rtp
