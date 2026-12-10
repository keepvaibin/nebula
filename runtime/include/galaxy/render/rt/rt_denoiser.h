// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// An outside denoiser of the traced light. The built-in filters are
// the default and run unless the renderer runs a denoiser that takes the signals raw: today DLSS Ray Reconstruction
// through Streamline, which replaces the filters and the upscaler both while the player has chosen DLSS, the tracer
// runs and NVIDIA's plug-in is installed and supported. Then the tracer's filters pass this frame's signals through as
// traced (g_more.z bit 2048), the programs composite them as always, and the tracer hands the guides below to the
// renderer, which tags them for the denoiser with the composited picture, depth and motion.

#include "galaxy/render/rt/rt_caps.h"

#include <cstddef>
#include <cstdint>

namespace galaxy::render::rt {

// The three tiers (spec section 4), best first, and none: the built-in filters. One is chosen from what the device and
// the build report, never from which device it is. 0 stays the default a build without the others runs.
enum class DenoiserTier : std::uint8_t {
    None = 0,               // the tracer's own filters (the default, and the fallback of every tier below)
    RayReconstruction = 1,  // DLSS Ray Reconstruction through Streamline (NVIDIA RTX, Direct3D 12 and Vulkan)
    Nrd = 2,                // NVIDIA NRD: SIGMA, RELAX, REBLUR (any GPU of the Direct3D 12 or Vulkan renderer)
    MetalFxDenoised = 3,    // MTLFXTemporalDenoisedScaler (macOS 16 and later)
};

enum class DenoiserApi : std::uint8_t { D3D12, Vulkan, Metal };

// What the renderer knows when it chooses. Every field is a fact about this run, none a device name.
struct DenoiserCaps {
    DenoiserApi api = DenoiserApi::D3D12;
    bool dlss_rr_supported = false;    // Streamline's DLSS-D plug-in is installed and reports support on this GPU
    bool player_chose_dlss = false;    // the player's upscaler is DLSS (Ray Reconstruction replaces it too)
    bool nrd_built = false;            // this build holds NRD's dispatches and shaders (not vendored yet: false today)
    bool metalfx_denoised = false;     // metalfx_denoised_scaler_available(): macOS 16 and the scaler's own check
    // The player's DENOISER (RenderConfig::ray_tracing_denoiser): 0 auto (the best tier the facts above allow), 1 DLSS
    // Ray Reconstruction alone, 2 the built-in filters alone, 3 NRD alone; a tier chosen that cannot run falls back to
    // the built-in filters, never to another tier.
    std::uint8_t choice = 0u;
};
inline constexpr std::uint8_t kDenoiseAuto = 0u, kDenoiseDlss = 1u, kDenoiseBuiltIn = 2u, kDenoiseNrd = 3u;

// The tier this run uses. None unless the device can trace (rt_capable); then, on Direct3D 12 and Vulkan,
// RayReconstruction when the plug-in supports it and the player chose DLSS, else Nrd when this build holds it, else None;
// on Metal, MetalFxDenoised when macOS has it, else None (the fallback below). The player's choice (DenoiserCaps::choice)
// narrows it: the built-in filters alone, or only the one tier named.
[[nodiscard]] DenoiserTier select_denoiser_tier(const RtCaps& caps, const DenoiserCaps& denoiser) noexcept;
[[nodiscard]] const char* denoiser_tier_name(DenoiserTier tier) noexcept;

// Metal on macOS 14 and 15 has no denoised scaler: the tracer's variance-guided spatiotemporal filters (reset on the
// camera epoch, fed the shadow-terminator lift and the SHaRC low-noise input) feed the plain MTLFXTemporalScaler. This is the
// name the log and the setting show for it.
inline constexpr const char* kMetalDenoisedScalerClass = "MTLFXTemporalDenoisedScaler";
inline constexpr const char* kMetalFallbackName = "spatiotemporal filters + MTLFXTemporalScaler";
// The Metal hook, defined in mtl/rt_mtl_backend.mm on Apple (an @available(macOS 16.0, *) check and the device's own
// capability for the scaler), false everywhere else. The renderer fills DenoiserCaps::metalfx_denoised from it.
[[nodiscard]] bool metalfx_denoised_scaler_available() noexcept;

// The denoisers NRD is asked for (spec 4.2), one instance each: which signals of this header it takes, by the names
// NRD's own Denoiser enum gives them. The sun's visibility goes to SIGMA (variable penumbra, a coloured translucent
// shadow), the lamps' diffuse and specular to RELAX (fast-changing fireballs, Star Bits), indirect light and reflections to
// REBLUR in its spherical-harmonics form (the resolve keeps the normal maps' detail).
enum class NrdDenoiser : std::uint8_t { SigmaShadowTranslucency, RelaxDiffuseSpecular, ReblurDiffuseSpecularSh };
struct NrdInstance {
    NrdDenoiser denoiser;
    const char* nrd_name;      // nrd::Denoiser's enumerator
    std::uint32_t signals;     // the Signal bits it takes (below)
    const char* inputs;        // what the pass packs for it, in the tracer's own names
};
inline constexpr std::size_t kNrdInstanceCount = 3u;
[[nodiscard]] const NrdInstance* nrd_instances() noexcept;  // kNrdInstanceCount of them

// The guide pass's packing for NRD (rt_nrd_pack.hlsl, the shader lane's): what each NRD input is made from.
struct NrdPacking {
    const char* in_viewz;             // linear eye-space Z, positive ahead
    const char* in_normal_roughness;  // NRD_FrontEnd_PackNormalAndRoughness(world normal, roughness, material class)
    const char* in_mv;                // 3D motion: x and y in uv, z in view-space depth
};
[[nodiscard]] NrdPacking nrd_packing() noexcept;

// The signals an outside denoiser takes raw (all of them for one that takes the composited picture).
enum Signal : std::uint32_t {
    kSignalSun = 1u,       // V
    kSignalLights = 2u,    // D
    kSignalIndirect = 4u,  // I
    kSignalReflect = 8u,   // R
    kSignalAll = 15u,
};

// This frame's guides, at the render size, as native textures in the shader-read state (D3D12: ID3D12Resource*;
// Vulkan: the backend's texture), written by rt_rr_guides.hlsl.
struct DenoiseGuides {
    void* diffuse_albedo = nullptr;    // RGBA8: the surface's colour (white at the sky)
    void* specular_albedo = nullptr;   // RGBA8: the split-sum environment term of what it mirrors
    void* normal_roughness = nullptr;  // RGBA16F: the world normal, w roughness
    void* hit_distance = nullptr;      // R16F: the reflection ray's length (0: none)
    void* diffuse_hit_distance = nullptr;  // R16F: the bounce ray's length (FP16_MAX: none, and at the sky)
    void* specular_motion = nullptr;   // RG16F: the reflection's own motion, render pixels, current to previous
    float world_to_view[12] = {};      // the scene camera, rows of a 3x4 matrix (the eye looks down -z)
    bool valid = false;
};

// What the renderer's denoiser asks of the tracer.
class Denoiser {
public:
    virtual ~Denoiser() = default;
    // The signals to hand over raw this frame (0: the built-in filters run).
    [[nodiscard]] virtual std::uint32_t raw_signals() const noexcept = 0;
    // This frame's guides (after the tracer's passes, before the scene ends).
    virtual void guides(const DenoiseGuides& guides) noexcept = 0;
    // The guides it holds for this frame (not yet used), for the renderer to hand over with its other textures.
    [[nodiscard]] virtual DenoiseGuides pending_guides() const noexcept = 0;
    [[nodiscard]] virtual const char* name() const noexcept = 0;
};

}  // namespace galaxy::render::rt
