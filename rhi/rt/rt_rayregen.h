// AMD's FSR Ray Regeneration as the denoiser of the traced light, off by default (F4RHI_RAYREGEN; the reflections alone:
// F4RHI_RTREFLECT_DENOISE=rayregen). AMD supports it on RX 9000 cards; the loader is asked whether it runs on this one. Where it
// does not, or when it fails, every function here returns false and the passes' own filters run.
// Built in with the FidelityFX SDK's denoiser header (F4RHI_RAYREGEN); without it Init fails with a message.
// Design, what is handed over and where it goes afterwards: docs\port\fsr_rayregen.md.
//
//   signal (AMD's name)             from                                     grid          context
//   dominant light visibility       Passes::Shadow, HAND_SUN                 every pixel   the sun's
//   indirect diffuse                Passes::Gi, HAND_GI                      half          the indirect light's
//   indirect specular               Reflections::external                    half          the same one (RayRegen::joint), or its own
//   direct diffuse, direct specular Passes::Lights, HAND_LIGHTS              every pixel   the lamps'
//
// All of it is the raw trace: a white-noise ray a pixel, nothing accumulated and nothing blurred here.
#pragma once
#include "rt_reflect.h"

namespace rtp {

// The game's surface colours, for AMD's albedo inputs. All readable by compute shaders, texel q the game's pixel q. Any may be null.
struct RayRegenTargets {
    ID3D12Resource* albedo = nullptr;     // target 26
    ID3D12Resource* material = nullptr;   // target 30: gloss, specular strength
    ID3D12Resource* envmap = nullptr;     // target 29, for the reflections' weight
    bool srgb = false;                    // the albedo is gamma-encoded (the game's own view of it converts)
    bool ggx = false;                     // the GGX replacement's highlights (ReflectSettings::weight 2)
    bool metal = false;                   // ReflectSettings::metal
    float envGain = 1;                    // ReflectSettings::envGain
};

class RayRegen {
public:
    RayRegen(); ~RayRegen();
    RayRegen(const RayRegen&) = delete; RayRegen& operator=(const RayRegen&) = delete;
    // Without starting anything: how many versions of it AMD's loader has for this device's card. 0: none, not a card for it. Below 0: it cannot say, why holds the reason (a file missing).
    static int Offered(ID3D12Device* device, char* why, size_t size);
    bool Init(ID3D12Device5* device, void (*log)(const char* line));   // false: see Error()
    bool Ready() const; const char* Error() const;
    // AMD's "stability bias" (read when a size changes); below 0: AMD's default, 1. For what holds reflections 0 is nearer to refl_test's references on smooth
    // surfaces, but the indirect light goes through the same call, and in the game its brightness went up and down while walking (Radeon RX 9070 XT).
    float stability = -1;
    float stabilityOther = -1;   // the sun, the lamps, the indirect light without reflections
    bool  validate = false;      // AMD's own checks of every call, its complaints to the log (slower; read when a context is made)

    // ---- the reflections by themselves (any traced grid) ----
    // From Reflections::external, with the frame Run was given. reset: nothing of last frame is to be trusted. The caller makes sure
    // the GPU is done with older frames before the traced size changes (Fits says whether it does).
    bool Fits(UINT width, UINT height) const;
    bool Denoise(ID3D12GraphicsCommandList4* list, Reflections& pass, const ReflectFrame& frame, const ReflectSignal& signal, bool reset);

    // ---- the passes' signals ----
    bool joint = false;          // the indirect light's context takes the reflections too: TakeIndirect from Reflections::external, with Settings::giHold. (To be changed only with the GPU idle: FitsRendered)
    ID3D12Resource* SunIn() const;   // for the tests: the sun's distances as they were handed over last
    bool FitsRendered(UINT width, UINT height) const;   // false: something was made for another rendered rectangle or another `joint`, and is made again by the next call: the GPU has to be done with older frames
    // Passes::outside
    bool Take(ID3D12GraphicsCommandList4* list, Passes& passes, const HandOver& job, const RayRegenTargets& targets);
    // Indirect light and reflections in one call. gi: from Passes::GiHandOver, null: not traced this frame. reflections: ratio 2 and
    // no ReflectSettings::pick; null: not traced this frame. passes: Begin has run this frame. After it Take() answers this
    // frame's HAND_GI without doing anything more.
    bool TakeIndirect(ID3D12GraphicsCommandList4* list, Passes& passes, const HandOver* gi, const ReflectSignal* reflections, const Constants& c, const RayRegenTargets& targets, bool reset);
private:
    struct Impl; Impl* p_;
};

}
