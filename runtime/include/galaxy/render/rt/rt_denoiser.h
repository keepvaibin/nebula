// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A denoiser of the traced light, chosen from what the device reports. DLSS Ray Reconstruction through Streamline takes the composite of this frame's
// signals as traced (g_more.z bit 2048) and replaces the upscaler too, while the player has chosen DLSS, the tracer runs and NVIDIA's plug-in is
// installed and supported: the tracer hands the guides below to the renderer, which tags them for the denoiser with the composited picture, depth and motion.

#include "galaxy/render/frame_snapshot.h"
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/rt/rt_shaders.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>

namespace galaxy::render::rt {

// The outside tiers, best first, and none. One is chosen from what the
// device reports, never from which device it is. 0 stays the default every build runs. 2 is not used: the numbers are
// the log's and the settings file's, and a value once given keeps its meaning.
enum class DenoiserTier : std::uint8_t {
    None = 0,               // the built-in denoiser (the default, and the fallback of every tier below)
    RayReconstruction = 1,  // DLSS Ray Reconstruction through Streamline (NVIDIA RTX, Direct3D 12 and Vulkan)
    MetalFxDenoised = 3,    // MTLFXTemporalDenoisedScaler (macOS 26 and iOS 26, whose SDK names its protocol)
};

enum class DenoiserApi : std::uint8_t { D3D12, Vulkan, Metal };

// What the renderer knows when it chooses. Every field is a fact about this run, none a device name.
struct DenoiserCaps {
    DenoiserApi api = DenoiserApi::D3D12;
    bool dlss_rr_supported = false;    // Streamline's DLSS-D plug-in is installed and reports support on this GPU
    bool player_chose_dlss = false;    // the player's upscaler is DLSS (Ray Reconstruction replaces it too)
    bool metalfx_denoised = false;     // metalfx_denoised_scaler_available(): macOS 26 and the scaler's own check
    bool player_chose_metalfx = false;  // the player's upscaler is MetalFX (the denoised scaler replaces it too)
    // The player's DENOISER (RenderConfig::ray_tracing_denoiser): 0 auto (the best tier the facts above allow), 1 DLSS
    // Ray Reconstruction alone, 2 the built-in denoiser alone; a tier chosen that cannot run, and any other value (a
    // settings file of an older build), falls back to the built-in denoiser, never to another tier.
    std::uint8_t choice = 0u;
};
inline constexpr std::uint8_t kDenoiseAuto = 0u, kDenoiseDlss = 1u, kDenoiseBuiltIn = 2u;

// The tier this run uses. None unless the device can trace (rt_capable); then, on Direct3D 12 and Vulkan,
// RayReconstruction when the plug-in supports it and the player chose DLSS, else None; on Metal, MetalFxDenoised when
// the system has it and the player chose MetalFX, else None (the fallback below). The player's choice (DenoiserCaps::choice) narrows it: the built-in
// denoiser alone, or only Ray Reconstruction.
[[nodiscard]] DenoiserTier select_denoiser_tier(const RtCaps& caps, const DenoiserCaps& denoiser) noexcept;
[[nodiscard]] const char* denoiser_tier_name(DenoiserTier tier) noexcept;

// Metal before macOS 26 has no denoised scaler: the tracer's variance-guided spatiotemporal filters (reset on the
// camera epoch, fed the shadow-terminator lift and the SHaRC low-noise input) feed the plain MTLFXTemporalScaler. This is the
// name the log and the setting show for it.
inline constexpr const char* kMetalDenoisedScalerClass = "MTLFXTemporalDenoisedScaler";
inline constexpr const char* kMetalFallbackName = "spatiotemporal filters + MTLFXTemporalScaler";
// The Metal hook, defined in mtl/rt_mtl_backend.mm on Apple (an @available(macOS 26.0, *) check and the device's own
// capability for the scaler), false everywhere else. The renderer fills DenoiserCaps::metalfx_denoised from it.
[[nodiscard]] bool metalfx_denoised_scaler_available() noexcept;

// The facing a tap or a history must keep to count as the pixel's own surface: the dot of the two normals (the shaders'
// rt_same_surface.hlsli kRtSameFacing, the same number: rt_shader_rules_tests.cpp reads it there). The guide's packed
// normal is 5:5 bits on the octahedral map; its own error is under this, so no flat surface is split by it.
inline constexpr float kRtSameFacing = 0.96f;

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
    void* diffuse_albedo = nullptr;    // RGBA16F, linear: the surface's colour (white at the sky)
    void* specular_albedo = nullptr;   // RGBA16F, linear: the split-sum environment term of what it mirrors
    void* normal_roughness = nullptr;  // RGBA16F: the world normal, w roughness
    void* hit_distance = nullptr;      // R16F: the reflection ray's length (0: none)
    void* diffuse_hit_distance = nullptr;  // R16F: the bounce ray's length (FP16_MAX: none, and at the sky)
    void* specular_motion = nullptr;   // RG16F: the reflection's own motion, render pixels, current to previous
    void* roughness = nullptr;         // R16F: the roughness apart, where the denoiser takes it so (GuideForm); then the
                                       // two above are null: MetalFX takes neither
    void* left_alone = nullptr;        // R16F, with the roughness apart: 1 where the denoiser passes the pixel by (GuideForm
                                       // clear_apart), 0 elsewhere
    // The whole picture as light (rt_light_boundary.hlsl, RGBA16F, linear, Rec.2020): `light` at the render size, what the
    // denoiser takes for its colour, and `light_out` at the output size, in storage use, where its answer goes; the
    // renderer then shows that in its own target (LightBack). Both null: no such picture this frame, and the denoiser must
    // not run on the scene's target, which holds the display's values.
    void* light = nullptr;
    void* light_out = nullptr;
    float world_to_view[12] = {};      // the scene camera, rows of a 3x4 matrix (the eye looks down -z)
    bool valid = false;
};

// A scene target of the renderer's as a pass of the tracer takes it, around an outside denoiser.
struct ScenePicture {
    TextureView picture{};
    unsigned width = 0u, height = 0u;              // the part drawn, from the corner
    unsigned image_width = 0u, image_height = 0u;  // the target's own size
    unsigned output_width = 0u, output_height = 0u;  // the upscaler's
    bool wide = false;  // it holds the wide encoding (HDR output: rt_tone.hlsli kRtSceneWide), else the display's
};
// Records the denoised light into the scene's output target (the frame's commands and descriptors, the target in storage
// use): given once a frame with the guides, called right after the upscaler. False: not recorded.
using LightBack = std::function<bool(void* commands, void* descriptors, const ScenePicture& output)>;

// The form a denoiser takes its guides in (rt_rr_guides.hlsl). Its light and its albedos are both in Rec.2020, the display curve's own
// primaries: a cyan lamp's light lies outside Rec.709 (rt_light_boundary.hlsl).
struct GuideForm {
    bool roughness_apart = false;  // the roughness in an image of its own, and no specular motion and no bounce ray's length
    // The clear layer (water, glass, ice) comes filtered by the tracer's own pass and marked to be left alone: for a denoiser
    // whose history smooths the waves away, which have no motion to give. With roughness_apart only.
    bool clear_apart = false;
    float clear_reactive = 0.0f;  // with clear_apart: the least the reactive mask holds over that layer (rt_reactive.hlsl)
    friend bool operator==(const GuideForm&, const GuideForm&) = default;
};

// What the renderer's denoiser asks of the tracer.
class Denoiser {
public:
    virtual ~Denoiser() = default;
    // The signals to hand over raw this frame (0: the built-in filters run).
    [[nodiscard]] virtual std::uint32_t raw_signals() const noexcept = 0;
    [[nodiscard]] virtual GuideForm guide_form() const noexcept { return {}; }
    // This frame's guides (after the tracer's passes, before the scene ends).
    virtual void guides(const DenoiseGuides& guides) noexcept = 0;
    // The guides it holds for this frame (not yet used), for the renderer to hand over with its other textures.
    [[nodiscard]] virtual DenoiseGuides pending_guides() const noexcept = 0;
    [[nodiscard]] virtual const char* name() const noexcept = 0;
};

}  // namespace galaxy::render::rt
