// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Temporal upscaling of the Metal scene: MetalFX's temporal scaler (Apple GPUs from the A14 and M1) and Snapdragon
// Game Super Resolution 2 (two fragment passes on any Metal device). As vk/temporal_upscaler_vk.h for Vulkan. And MetalFX's
// denoised scaler, which takes the tracer's light raw and upscales it (rt::DenoiserTier::MetalFxDenoised).
#pragma once

#include "galaxy/render/mtl/mtl_context.h"
#include "galaxy/render/rt/rt_denoiser.h"

#include <array>
#include <cstdint>
#include <memory>

namespace galaxy::render::mtl {

// Scene inputs for one temporal upscale, recorded with no encoder open on `commands`. Sizes are the regions used, from
// each texture's origin.
struct TemporalUpscaleInputs {
    Object commands = nullptr;        // id<MTLCommandBuffer>
    const Texture* color = nullptr;     // display values, jittered
    const Texture* depth = nullptr;     // reversed (near = 1)
    const Texture* motion = nullptr;    // RG16F, render pixels, current -> previous
    const Texture* reactive = nullptr;  // R8, blended draws' alpha
    const Texture* output = nullptr;    // the scene's format, written by the scaler
    unsigned render_width = 0u;  // the scene's part of the textures (dynamic resolution's rectangle), at most the made size
    unsigned render_height = 0u;
    unsigned output_width = 0u;
    unsigned output_height = 0u;
    float jitter_x = 0.0f;  // render pixels, the offset applied to the projection
    float jitter_y = 0.0f;
    float camera_near = 1.0f;
    float camera_far = 100000.0f;
    float fov_y = 1.0f;  // radians
    float frame_ms = 0.0f;
    bool reset = false;
    // The scene camera (world to eye, rows 3x4; the eye looks down -z), when known.
    std::array<float, 12> view{};
    bool view_known = false;
};

class TemporalUpscaler {
public:
    virtual ~TemporalUpscaler() = default;
    // False when the pass could not be recorded (the caller falls back to a resample for this frame).
    virtual bool evaluate(const TemporalUpscaleInputs& inputs) = 0;
    [[nodiscard]] virtual unsigned jitter_phase_count(unsigned render_width, unsigned output_width) const = 0;
    // Sub-pixel offset (render pixels, -0.5..0.5) for frame `index`.
    virtual void jitter_offset(unsigned index, unsigned phase_count, float& x, float& y) const = 0;
    [[nodiscard]] virtual const char* name() const noexcept = 0;
    // The output is written by a compute or MetalFX pass (the output texture needs kUseWrite), not drawn.
    [[nodiscard]] virtual bool writes_output() const noexcept = 0;
    // The narrowest scene (render pixels) an evaluate takes within the render size it was made for, for dynamic
    // resolution's steps; 0: any.
    [[nodiscard]] virtual unsigned smallest_render_width() const noexcept { return 0u; }
    // Whether evaluate reads TemporalUpscaleInputs::reactive; when false the scene writes no reactive mask.
    [[nodiscard]] virtual bool reads_reactive() const noexcept { return false; }
    // The denoiser it is as well (the traced light handed to it raw, with its guides); null: none.
    [[nodiscard]] virtual rt::Denoiser* denoiser() noexcept { return nullptr; }
    // The upscaler a denoising one uses for a frame the tracer left no guides for (the title, a menu): the one that ran
    // until it was ready.
    virtual void take_plain(std::unique_ptr<TemporalUpscaler>) {}
};

// Snapdragon Game Super Resolution 2 (sgsr2_mtl.mm). Null when a pipeline or texture cannot be made.
[[nodiscard]] std::unique_ptr<TemporalUpscaler> create_sgsr2_upscaler(unsigned render_width, unsigned render_height,
                                                                      unsigned output_width, unsigned output_height,
                                                                      Format output_format);
// MetalFX's temporal scaler (metalfx_mtl.mm). Null where the device has none (DeviceCaps::metalfx_temporal) or it
// refuses the sizes. A half float colour holds display values too (the scene drawn for the denoised scaler): no exposure.
[[nodiscard]] std::unique_ptr<TemporalUpscaler> create_metalfx_upscaler(unsigned render_width, unsigned render_height,
                                                                        unsigned output_width, unsigned output_height,
                                                                        Format color_format, Format output_format);

// MetalFX's denoised scaler (metalfx_mtl.mm; OS 26, by the device's own word: DeviceCaps::metalfx_denoised). Null where there is
// none or it refuses the sizes. Its first creation on a machine compiles for seconds (an M6: 1.0 to 4.5 s, then 0.1 s), so the
// renderer makes it on a worker.
[[nodiscard]] std::unique_ptr<TemporalUpscaler> create_metalfx_denoised_upscaler(unsigned render_width, unsigned render_height,
                                                                                 unsigned output_width, unsigned output_height);

}  // namespace galaxy::render::mtl
