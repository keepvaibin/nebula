// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Ray tracing's hooks on Metal (renderer_mtl.h; the render core's core/rt_glue.cpp drives them), as RendererVk's: the
// device's record, the frame's command buffer and texture table for the tracer's passes (rt_mtl_backend.mm), the scene's
// depth as a pass reads it, and the tracer's factor drawn over the scene's colour.
#include "renderer_mtl_internal.h"

#include "galaxy/render/render_config.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/texture_store.h"

namespace galaxy::render {

// What the tracer needs of the device (rt/rt_caps.h): inline ray tracing in compute functions and acceleration
// structures (supportsRaytracing; the back end's MSL 3.1 needs macOS 14 or iOS 17), the texture array (argument
// buffers of tier 2: the texture store keeps it for the tracer even where the draws bind tables of sixteen), and this
// build's shaders. Metal enables nothing per device.
void RendererMtl::rt_record_caps() {
    RtCaps rt{};
    id<MTLDevice> const device = mtl_detail::metal_device();
    bool traces = false;
    if (@available(macOS 14.0, iOS 17.0, *)) {
        traces = device != nil && device.supportsRaytracing;
    }
    rt.ray_queries = traces;
    rt.acceleration_structures = traces;
    rt.bindless = mtl::Context::get().caps().texture_arrays || mtl::Context::get().caps().argument_buffers_tier2;
    rt.shaders = rt_shaders_present();
    rt.unified_memory = device != nil && device.hasUnifiedMemory;
    rt.enabled = true;
    rt::set_rt_wanted(get_render_config().ray_tracing_enabled);
    set_rt_caps(rt);
    set_ray_tracing_offered(rt_capable(rt));
    log_rt_caps("metal", rt, get_render_config().ray_tracing_enabled);
}

// The scene pass ends for the tracer's compute work; the table is the texture array the draws read (null before the
// first texture: the passes that read it are refused until then) and the call that names its textures to an encoder.
RendererMtl::RtCommands RendererMtl::rt_commands_begin() {
    end_scene_pass();
    if (!rt_resident_) {
        rt_resident_ = [this](void* encoder) {
            if (mirrored_store_ != nullptr) {
                mirrored_store_->backend().use_textures_compute(encoder);
            }
        };
    }
    rt_textures_.set = mirrored_store_ != nullptr ? mirrored_store_->backend().texture_array() : nullptr;
    rt_textures_.layout = &rt_resident_;
    return {commands_, &rt_textures_};
}

// The scene pass opens again (its contents loaded), and the tracer's factor, one pixel to one from the scene's corner,
// multiplies the scene's colour; what it adds (rt_add) is added over that.
void RendererMtl::rt_commands_end() {
    begin_scene_pass();
    reset_draw_bindings();
    const mtl::Texture* const factor = rt_factor_;
    const mtl::Texture* const added = rt_added_;
    rt_factor_ = nullptr;
    rt_added_ = nullptr;
    if (factor == nullptr) {
        return;
    }
    rt_draw_over(*factor, UtilityBlend::Multiply, rt_factor_width_, rt_factor_height_);
    if (added != nullptr) {
        rt_draw_over(*added, UtilityBlend::Add, rt_factor_width_, rt_factor_height_);
    }
}

void RendererMtl::rt_draw_over(const mtl::Texture& picture, UtilityBlend blend, unsigned width, unsigned height) {
    const SceneConversionShaderConstants constants =
        make_scene_conversion_constants(0u, 0.0f, 0.0f, 1.0f, 1.0f, static_cast<float>(width), static_cast<float>(height));
    constexpr auto kWriteRgb = static_cast<std::uint8_t>(MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue);
    // The factor and what is added are a word a pixel (renderer_common.cpp kTracedPs), the clear layer's colour a picture.
    const auto shader = blend == UtilityBlend::Over ? mtl::UtilityShader::SceneConversionPs : mtl::UtilityShader::TracedPs;
    utility_draw(pass_, scene_pass_pipeline(shader, kWriteRgb, blend), DepthUse::None, pass_width_,
                 pass_height_, gpu::rect(0, 0, static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)), &constants,
                 sizeof(constants), picture.texture);
    reset_draw_bindings();
    bind_scene();
}

bool RendererMtl::rt_reactive_begin(rt::TextureView& reactive) {
    if (!reactive_scene_ || !motion_.reactive || (motion_.reactive->use & mtl::kUseWrite) == 0u) {
        return false;
    }
    reactive = {motion_.reactive->texture, 0u};  // Metal orders the pass between the draws before and after it
    return true;
}

bool RendererMtl::rt_scene_color_begin(rt::ScenePicture& scene) {
    if (!scene_temporal_ || !live_->color || live_->samples > 1u || output_scene_active_ || live_->wide || temporal_output_w_ == 0u) {
        return false;
    }
    const mtl::Texture& color = *live_->color;
    scene.picture = {color.texture, 0u};
    scene.width = live_map_->width;
    scene.height = live_map_->height;
    scene.image_width = color.width;
    scene.image_height = color.height;
    scene.output_width = temporal_output_w_;
    scene.output_height = temporal_output_h_;
    return true;
}

bool RendererMtl::rt_over_ready() const noexcept {
    return live_->color && live_->samples <= 1u;
}

// In the middle of the scene pass (draw_walker.cpp: at the clear layer's first draw, the draws made at once on pass_), or at
// the scene's end, its pass perhaps closed by a copy or a compute pass: opened again then, as on Vulkan.
void RendererMtl::rt_over(void* picture, unsigned width, unsigned height) {
    if (picture == nullptr || !rt_over_ready() || width == 0u || height == 0u) {
        return;
    }
    if (!scene_pass_open_) {
        begin_scene_pass();
        reset_draw_bindings();
    }
    if (pass_ == nullptr) {
        return;
    }
    rt_draw_over(*static_cast<const mtl::Texture*>(picture), UtilityBlend::Over, width, height);
}

bool RendererMtl::rt_depth_begin(rt::TextureView& depth, unsigned& width, unsigned& height) {
    if (!live_->color || !live_->depth || live_->samples > 1u || target_pass_active_) {
        return false;
    }
    // The tracer reads the depth the pass leaves: stored as the pass ends, whatever the plan says of later passes
    // (set_scene_depth_needed; the walk sets it again at its next pass).
    scene_depth_needed_ = true;
    end_scene_pass();
    depth = {live_->depth->texture, 0u};
    const FrameMap part = scene_part();
    width = part.width;
    height = part.height;
    return true;
}

void RendererMtl::rt_apply(void* factor, unsigned width, unsigned height) noexcept {
    rt_factor_ = live_->samples > 1u || width == 0u || height == 0u ? nullptr : static_cast<const mtl::Texture*>(factor);
    rt_factor_width_ = width;
    rt_factor_height_ = height;
}

bool RendererMtl::rt_target_read_begin(std::uint64_t key, rt::TextureView& view) {
    const auto found = target_slots_.find(key);
    if (found == target_slots_.end() || !found->second.set.color || (target_pass_active_ && target_key_ == key)) {
        return false;
    }
    end_scene_pass();
    view = {found->second.set.color->texture, 0u};
    return true;
}

void RendererMtl::rt_add(void* added, unsigned width, unsigned height) noexcept {
    // Drawn with the factor's size (rt_apply, called first): the two images are the same picture's.
    rt_added_ = rt_factor_ != nullptr && width == rt_factor_width_ && height == rt_factor_height_ ? static_cast<const mtl::Texture*>(added) : nullptr;
}

}  // namespace galaxy::render
