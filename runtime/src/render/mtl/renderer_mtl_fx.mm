// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RendererMtl: where the renderer's parts (fx_mtl.h) meet the frame: the game's bloom, ambient occlusion, the scene's
// anti-aliasing and the wide scene with its camera. As the same functions of vk/renderer_vk_frame.cpp.
#include "renderer_mtl_internal.h"

#include "galaxy/host_extension.h"
#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/render/idle_clock.h"

#include <nebula_frame_list.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <iostream>
#include <utility>

namespace galaxy::render {

using namespace mtl_detail;

// SMAA or FXAA of the 3D scene in the scene target, before the 2D layer draws.
void RendererMtl::record_scene_aa() {
    // A temporal upscaler antialiases the jittered scene itself.
    if (!post_.ready() || scene_temporal_ || !live_->color || live_->half || target_pass_active_ ||
        post_.settings().aa == PostProcessSettings::Aa::kOff) {
        return;
    }
    const GpuPassScope scope{*this, GpuPass::SceneAa};
    // The picture the display copy takes, against its size on screen, decides AUTO.
    const FrameMap shown = output_frame_for_window();
    end_scene_pass();
    const unsigned width = live_->color->width;
    const unsigned height = live_->color->height;
    // A scene target whose image may change hands (take_scene's) trades it to the passes instead of copying it; the
    // image that takes its place is then written whole, so the pass opens without loading it.
    mtl::PostProcessor::SceneTrade trade;
    if (can_trade_scene()) {
        trade = [this](gpu::TextureRef spare) { return swap_scene_color(std::move(spare)); };
    }
    const AaRun ran = post_.prepare_scene_aa(commands_, *live_->color, width, height, live_map_->width, live_map_->height,
                                             std::max(shown.width, 1u), std::max(shown.height, 1u), trade);
    begin_scene_pass_with(0u, nullptr, post_.scene_traded(), "record_scene_aa");
    post_.finish_scene_aa(pass_, ran, width, height, live_->samples);
    reset_draw_bindings();
}

// The occlusion of the opaque scene: the scene pass ends for its compute passes, which read the depth, and the
// multiply draws in it again.
void RendererMtl::record_scene_ao() {
    if (!ao_.ready()) {
        return;
    }
    if (!live_->color || !live_->depth || target_pass_active_) {
        ao_misses_.note(false, frame_index_, "metal", target_pass_active_ ? "a texture target's pass is open" : "no scene target");
        return;
    }
    const GpuPassScope scope{*this, GpuPass::SceneAo};
    end_scene_pass();
    resolve_scene_depth();
    const FrameMap part = scene_part();
    const unsigned lowest = *live_extent_ == scene_extent_ ? dynamic_resolution_.lowest_sixteenths() : 16u;
    // Timed, each stage in a command buffer of its own (gpu_pass), as Vulkan marks them with timestamps.
    using Stage = mtl::AmbientOcclusion::Stage;
    const mtl::AmbientOcclusion::StageMarker mark = profile_frame_
        ? mtl::AmbientOcclusion::StageMarker{[this](Stage stage) -> mtl::Object {
              static constexpr GpuPass passes[] = {GpuPass::AoDistance, GpuPass::AoOcclusion, GpuPass::AoDenoise,
                                                   GpuPass::AoUpsample};
              gpu_pass(passes[static_cast<unsigned>(stage)]);
              return commands_;
          }}
        : mtl::AmbientOcclusion::StageMarker{};
    const bool made = ao_.prepare(commands_, *live_->depth, part.width, part.height, lowest, scene_ao_view_,
                                  get_render_config().ambient_occlusion_ssao, scene_ao_objects_,
                                  constant_ring_, mark);  // read in this frame alone; chunks take any count
    gpu_pass(GpuPass::AoApply);
    begin_scene_pass();
    if (made) {
        ao_.finish(pass_, live_->half ? draw_layout_.wide_color : draw_layout_.scene_color, live_->samples);
    }
    // A frame it could not draw is noted: the game's own shade comes back after a few (core/ao_misses.h).
    ao_misses_.note(made, frame_index_, "metal", "its pipeline, targets or upload memory");
    reset_draw_bindings();
}

// The game's bloom at this point of the stream: the scene pass ends for the passes that copy or read the scene, and
// the composite is drawn in it again.
void RendererMtl::game_bloom(std::uint32_t kind, const bloom::Values& v) {
    if (!bloom_.ready() || !live_->color || target_pass_active_) {
        return;
    }
    const float strength = static_cast<float>(std::min(get_render_config().bloom, kMaxBloom)) / 100.0f;
    if (kind == NEBULA_PASS_BLOOM_SIMPLE && live_->samples <= 1u &&
        bloom::adds_nothing(v.threshold, v.channel, v.tap1, v.intensity, strength)) {
        return;  // a simple bloom that adds nothing leaves the frame, and its pass open
    }
    const GpuPassScope scope{*this, GpuPass::Bloom};
    end_scene_pass();
    mtl::GameBloom::Inputs in{};
    in.color = live_->color.get();
    in.scale = static_cast<float>(live_map_->height / kAuthoredLines);
    in.traced = rt::rt_active();
    in.frame_width = std::min(live_map_->width, live_->color->width);
    in.frame_height = std::min(live_map_->height, live_->color->height);
    in.extent_width = std::min(live_extent_->width, live_->color->width);
    in.extent_height = std::min(live_extent_->height, live_->color->height);
    in.lowest_sixteenths = *live_extent_ == scene_extent_ ? dynamic_resolution_.lowest_sixteenths() : 16u;
    if (kind == NEBULA_PASS_BLOOM_HOLD) {
        if (live_->samples <= 1u) {
            // The scene and the bloom's texture trade places instead of the scene being copied (the wide scene's too: a
            // pass takes its target's format from the texture). The hold leaves the new target black for the bloom's
            // objects, over the same depth.
            bloom_.keep_picture(swap_scene_color(bloom_.take_kept_image()));
            clear_scene(0x000000FFu, true, false);
            return;
        }
        static_cast<void>(bloom_.keep(commands_, in));
        clear_scene(0x000000FFu, true, false);  // kept: the frame black for the bloom's objects
    } else {
        mtl::GameBloom::Params p{};
        p.threshold = v.threshold;
        p.intensity = v.intensity;
        if (kind == NEBULA_PASS_BLOOM_NORMAL) {
            p.kind = mtl::GameBloom::Kind::Normal;
            p.tap1 = v.tap1;
            p.tap2 = v.tap2;
            p.ring_x = v.ring;
        } else {
            p.kind = mtl::GameBloom::Kind::Simple;
            p.channel = v.channel;
            p.tap1 = v.tap1;
            p.ring_y = v.ring;
        }
        if (!(p.ring_x > 0.0f && p.ring_x < 16.0f) || !(p.ring_y > 0.0f && p.ring_y < 16.0f)) {
            p.ring_x = p.ring_y = 1.0f;
        }
        p.strength = strength;
        const mtl::Format color_format = live_->half ? draw_layout_.wide_color : draw_layout_.scene_color;
        if (kind == NEBULA_PASS_BLOOM_NORMAL && live_->samples <= 1u && bloom_.kept_by_trade(in)) {
            gpu::TextureRef glow = swap_scene_color(bloom_.take_kept_back());
            in.color = live_->color.get();
            if (bloom::adds_nothing(p.threshold, 0u, p.tap1, p.intensity, p.strength)) {
                bloom_.set_aside(std::move(glow));
                reset_draw_bindings();
                return;
            }
            bloom_.give_glow(std::move(glow));
        }
        if (bloom_.prepare(commands_, in, p)) {
            begin_scene_pass_with(0u, nullptr, false);
            bloom_.finish(pass_, color_format, live_->samples);
        }
    }
    reset_draw_bindings();
}

// ---- the wide scene: the 3D scene in a wide colour target over the scene target's depth, its camera at the end ----

// The wide colour targets for the live scene target's size and samples, over its depth. False when the device cannot
// make them: the scene stays in the scene target.
bool RendererMtl::ensure_wide_set(SceneSet& set) {
    if (set.color && set.depth_serial == live_->depth_serial && set.samples == live_->samples) {
        set.depth = live_->depth;
        set.ms_depth = live_->ms_depth;
        return true;
    }
    mtl::Context& context = mtl::Context::get();
    const std::uint32_t width = live_->color->width;
    const std::uint32_t height = live_->color->height;
    retire(std::move(set.color));
    retire(std::move(set.ms_color));
    gpu::TextureRef color = context.create_texture(width, height, 1u, draw_layout_.wide_color, mtl::kUseTarget | mtl::kUseSample,
                                                   mtl::Storage::Private, "wide scene color");
    gpu::TextureRef ms_color;
    if (live_->samples > 1u) {
        ms_color = context.create_texture(width, height, 1u, draw_layout_.wide_color, mtl::kUseTarget | mtl::kUseSample,
                                          mtl::Storage::Private, "wide scene color MSAA", live_->samples);
    }
    if (!color || (live_->samples > 1u && !ms_color)) {
        std::cerr << "[scene-camera] wide scene " << width << 'x' << height << " allocation failed\n";
        return false;
    }
    set.color = std::move(color);
    set.ms_color = std::move(ms_color);
    set.depth = live_->depth;
    set.ms_depth = live_->ms_depth;
    set.samples = live_->samples;
    set.depth_serial = live_->depth_serial;
    set.wide = true;
    set.half = true;
    return true;
}

bool RendererMtl::begin_wide_scene(bool wanted, const SceneClearValues* initial_clear) {
    if (!wanted || live_->wide || !live_->color || output_scene_active_ || target_pass_active_ ||
        !scene_camera_.can_show(draw_layout_.scene_color, draw_layout_.wide_color, live_->samples)) {
        return false;
    }
    end_scene_pass();
    wide_scene_used_step_ = idle_clock();
    if (!ensure_wide_set(wide_scene_)) {
        return false;
    }
    record_wide_begin(initial_clear);
    return true;
}

// What the scene target holds (its pass end resolved a multisampled one) goes on under the scene.
void RendererMtl::record_wide_begin(const SceneClearValues* initial_clear) {
    const GpuPassScope scope{*this, GpuPass::Camera};
    end_scene_pass();
    SceneSet& set = wide_scene_;
    if (initial_clear != nullptr) {
        // A full clear immediately before the first scene draw has no background picture to copy: the wide colour
        // and the shared depth clear together, and the pass stays open for the geometry.
        std::swap(*live_, set);
        begin_scene_pass(initial_clear);
        reset_draw_bindings();
        return;
    }
    const gpu::TextureRef picture = live_->color;
    set.depth_dirty = live_->depth_dirty;
    std::swap(*live_, set);
    begin_scene_pass_with(0u, nullptr, true);
    // The drawn part (dynamic resolution's rectangle; the whole target without it): the wide set is made at the same
    // size and the scene goes on in the same part of it.
    const FrameMap part = scene_part();
    scene_camera_.widen(pass_, draw_layout_.wide_color, live_->samples, *picture, part.width, part.height);
    // The pass stays open for the scene's geometry.
    reset_draw_bindings();
}

void RendererMtl::end_wide_scene() {
    if (!live_->wide) {
        return;
    }
    end_scene_pass();
    record_wide_end();
}

// The compose blocks' rows of the walk (draw_walker.cpp), with no encoder open (compose_ready), before its draws.
void RendererMtl::compose_rows(const compose::Constants& constants) {
    const GpuPassScope scope{*this, GpuPass::Poses};
    const mtl::Context::BufferOffset ring = mtl::Context::get().resolve(matrix_ring_.gpu_base());
    compose_.record(commands_, ring.buffer, constants);
}

void RendererMtl::record_wide_end() {
    if (!live_->wide) {
        return;
    }
    const GpuPassScope scope{*this, GpuPass::Camera};
    end_scene_pass();
    SceneSet& set = wide_scene_;  // the scene target's own set, waiting
    const bool per_sample = live_->samples > 1u;
    const gpu::TextureRef wide = live_->color;
    const gpu::TextureRef wide_ms = live_->ms_color;
    if (per_sample && wide_ms && std::exchange(live_->samples_dead, false)) {
        note_samples_loaded("camera");  // its samples are read one by one
    }
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const float seconds =
        camera_clock_.since(frame_index_, now, (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u);
    resolve_scene_depth();
    // The drawn part of the wide set: what the camera meters and writes.
    const FrameMap part = scene_part();
    scene_camera_.meter(commands_, *wide, *live_->depth, part.width, part.height, seconds);
    const bool depth_dirty = live_->depth_dirty;
    const bool resolve_output = live_->samples > 1u && output_frame_for_window() == *live_map_ &&
                                ensure_output_set(*live_map_, false);
    std::swap(*live_, set);
    live_->depth_dirty = depth_dirty;
    if (resolve_output) {
        // All 3D samples remain available to the tone mapper; its averaged result goes straight to the single-sample
        // picture used by post-AA and 2D, not back into a multisampled target.
        swap_scene_sets();
        clear_scene(0u, false, true);
    }
    begin_scene_pass_with(0u, nullptr, true);
    scene_camera_.draw(pass_, draw_layout_.scene_color, live_->samples, resolve_output || per_sample ? *wide_ms : *wide,
                       part.width, part.height, per_sample, resolve_output);
    reset_draw_bindings();
}

}  // namespace galaxy::render
