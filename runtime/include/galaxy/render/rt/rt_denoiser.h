// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// An outside denoiser of the traced light. The built-in filters are
// the default and run unless the renderer runs a denoiser that takes the signals raw: today DLSS Ray Reconstruction
// through Streamline, which replaces the filters and the upscaler both while the player has chosen DLSS, the tracer
// runs and NVIDIA's plug-in is installed and supported. Then the built-in denoiser is not run: the programs composite
// this frame's signals as traced (g_more.z bit 2048), and the tracer hands the guides below to the
// renderer, which tags them for the denoiser with the composited picture, depth and motion.

#include "galaxy/render/frame_snapshot.h"
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/rt/rt_shaders.h"

#include <cstddef>
#include <cstdint>
#include <functional>

namespace galaxy::render::rt {

// The outside tiers, best first, and none: the built-in denoiser (BuiltInDenoiser below). One is chosen from what the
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

// The built-in denoiser: what runs whenever no outside tier does (DenoiserTier::None), on every API. Six passes (rt_walk.h
// kRtNodes, "denoise-"), each over two signals together, the surface's colours divided out: the diffuse, the lamps' light and the sky and bounce
// light in one (D + I), and the specular, the reflections and the lamps' highlights in one (R + S). Between the
// passes and in the memories a light is one word, nine bits a channel and an exponent (rt_denoise_packed.hlsli), and what comes out half floats.
// Light is averaged as light and compared as the eye tells it apart: log2(1 + luma) with both chromas (rt_history.hlsli rt_perceive).
//   1 PreBlur     rt_denoise_preblur.hlsl      this frame's rays over a small turned disc of the pixel's surface, the checkerboard's
//                                              other pixels filled, every ray whole; the two signals made; where the specular's image stood in the frame before;
//   2 Gradient    rt_denoise_gradient.hlsl     one sample in each 3 x 3 pixels traced again as the frame before traced it: how the light itself changes;
//   3 Confidence  rt_denoise_confidence.hlsl   by those, how sure the memories still are, a texel a block of 3 x 3;
//   4 Temporal    rt_denoise_temporal.hlsl     two averages of fixed lengths, whatever the frame rate: a slow one of up to 30 frames, fewer where
//                                              it is not sure, shown, held to a fast one of 5 within its own noise in luma and chroma; the specular
//                                              followed by its image's move, the diffuse by its surface's; the variance over space and time;
//   5 Blur        rt_denoise_blur.hlsl         a turned disc of eight taps, as wide as the light's distance or the lobe's footprint allows,
//                                              drawn in as the noise goes, stopped by plane, facing and light; a pixel under four frames
//                                              old filled from its surface's older ones by a wider one of sixteen;
//   6 PostBlur    rt_denoise_postblur.hlsl     specks drawn to the 3 x 3's median, a third of this frame over what was shown.
// Low has a short form (core/rt_walk.h rt_short_denoiser): 1, 4 with a memory of one length (rt_history.hlsli kRtShortSure), and 5, whose picture is then the
// last (rt_denoise_blur_last.hlsl), its disc turned one way for good.
// The sun's visibility keeps its own filter (rt_sun_time, rt_sun_blur: a penumbra as wide as its caster's distance).
// While an outside denoiser takes the signals raw (raw_signals() != 0: Ray Reconstruction) none of these is planned (rt_walk.cpp rt_plan):
// never both denoisers in one frame.
enum class BuiltInStep : std::uint8_t { PreBlur, Gradient, Confidence, Temporal, Blur, PostBlur };
struct BuiltInPass {
    BuiltInStep step;
    RtShader shader;
    ImageFormat writes;  // the images it writes of the signals
    const char* node;    // its node in rt_walk.h kRtNodes
};
inline constexpr std::size_t kBuiltInPassCount = 6u;
[[nodiscard]] const BuiltInPass* builtin_denoiser_passes() noexcept;  // kBuiltInPassCount of them, in order
// Whether an image format holds light past a display's range: a half float, or two packed lights.
[[nodiscard]] constexpr bool holds_light(ImageFormat format) noexcept {
    return format == ImageFormat::Rgba16f || format == ImageFormat::Rg16f || format == ImageFormat::R16f || format == ImageFormat::Rg32ui;
}
// The facing a tap or a history must keep to count as the pixel's own surface: the dot of the two normals (the shaders'
// rt_same_surface.hlsli kRtSameFacing, the same number: rt_shader_rules_tests.cpp reads it there). The guide's packed
// normal is 5:5 bits on the octahedral map; its own error is under this, so no flat surface is split by it.
inline constexpr float kRtSameFacing = 0.96f;

// The built-in denoiser's histories over the shots (frame_snapshot.h): they start over once at each new shot, at its
// first picture, however many pictures the step that cut has (four at 240 Hz), and never within one. A
// ShotContinuityTracker of the tracer's histories (TemporalConsumer::RtHistory: every cut, a camera's too) decides it.
class BuiltInDenoiser {
public:
    // One picture: whether the histories start over at it (RtFrameInput::cut). A picture of a shot older than one already
    // seen resets nothing.
    bool reset_at(const PictureRequest& picture) noexcept {
        const ShotTransition t = shots_.observe(picture);
        return t.reset && !t.stale;
    }
    // The histories were lost another way (a resize, a recreated device): the next picture starts over.
    void forget() noexcept { shots_.forget(); }
    [[nodiscard]] std::uint64_t resets() const noexcept { return shots_.resets(); }
    [[nodiscard]] std::uint64_t shot() const noexcept { return shots_.shot(); }

private:
    ShotContinuityTracker shots_{TemporalConsumer::RtHistory};
};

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
    // The whole picture as light (rt_light_boundary.hlsl, RGBA16F, linear, in the primaries of GuideForm): `light` at the render size, what the
    // denoiser takes for its colour, and `light_out` at the output size, in storage use, where its answer goes; the
    // renderer then shows that in its own target (LightBack). Both null: no such picture this frame, and the denoiser must
    // not run on the scene's target, which holds the display's values.
    void* light = nullptr;
    void* light_out = nullptr;
    void* light_before = nullptr;  // `light` without what was drawn over the traced picture (sparks, glows, smoke); null where it is not asked for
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

// The form a denoiser takes its guides and its light in (rt_rr_guides.hlsl, rt_light_boundary.hlsl). One word for both, so the
// albedos and the light they divide are never in two sets of primaries.
struct GuideForm {
    bool roughness_apart = false;  // the roughness in an image of its own, and no specular motion and no bounce ray's length
    // The clear layer (water, glass, ice) comes filtered by the tracer's own pass and marked to be left alone: for a denoiser
    // whose history smooths the waves away, which have no motion to give. With roughness_apart only.
    bool clear_apart = false;
    float clear_reactive = 0.0f;  // with clear_apart: the least the reactive mask holds over that layer (rt_reactive.hlsl)
    // Albedos and light in Rec.709, else in Rec.2020. Light may lie outside Rec.709: cut to it, or paled until it fits, a cyan lamp's comes
    // back another colour. So the way in has an exact way out (rt_light_wide.hlsli rt_light_given, rt_light_answered). DLSS Ray Reconstruction asks for it.
    bool rec709 = false;
    bool light_before = false;  // it takes DenoiseGuides::light_before too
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
