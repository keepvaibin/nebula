// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RendererD3D11's scene target (renderer_d3d11.h): its sets and passes, clears, resolves, the target passes and the
// pictures draws sample, copies of the frame, the output and wide scenes, where the renderer's parts meet the frame
// and the test captures.
//
// Direct3D 11 has no render passes: the scene pass is the scene target bound with its draws recorded (gpu::Encoder),
// replayed when it ends or the renderer draws in it (flush_draws). Every call here that reads or writes a target itself
// ends the pass first or runs the recorded draws, so the context sees each call in the stream's order.
#include "galaxy/render/screenshot.h"
#include "galaxy/host_extension.h"
#include "galaxy/render/d3d11/renderer_d3d11.h"

#include "galaxy/content_viewport.h"
#include "galaxy/display_aspect.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/dynamic_resolution_live.h"
#include "galaxy/render/gpu_drains.h"
#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/resolution_fit.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/render_api.h"
#include "galaxy/render/idle_clock.h"

#include <nebula_frame_list.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace galaxy::render {

namespace {

constexpr UINT kTargetBinds = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
constexpr UINT kDepthBinds = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;

D3D11_VIEWPORT whole_viewport(unsigned width, unsigned height) noexcept {
    return D3D11_VIEWPORT{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
}

gpu::Rect whole_rect(unsigned width, unsigned height) noexcept {
    return gpu::rect(0, 0, static_cast<std::int32_t>(width), static_cast<std::int32_t>(height));
}

// A CPU-readable copy of `width` x `height` pixels of `format`, kept while its size and format stay.
bool ensure_staging(d3d11::ComPtr<ID3D11Texture2D>& staging, unsigned width, unsigned height, DXGI_FORMAT format) {
    if (staging) {
        D3D11_TEXTURE2D_DESC had{};
        staging->GetDesc(&had);
        if (had.Width == width && had.Height == height && had.Format == format) {
            return true;
        }
        staging.Reset();
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1u;
    desc.ArraySize = 1u;
    desc.Format = format;
    desc.SampleDesc.Count = 1u;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    return SUCCEEDED(d3d11::Context::get().device()->CreateTexture2D(&desc, nullptr, &staging));
}

}  // namespace

// ---- scene target sets ----

bool RendererD3D11::create_scene_set(SceneSet& set, const FrameMap& map, unsigned samples, unsigned set_width,
                                     unsigned set_height, bool target) {
    d3d11::Context& context = d3d11::Context::get();
    const auto width = std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<double>(set_width) * map.sx)));
    const auto height = std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<double>(set_height) * map.sy)));
    const DXGI_FORMAT color_format = target ? draw_layout_.target_color : draw_layout_.scene_color;
    gpu::TextureRef color = context.create_texture(width, height, 1u, color_format, kTargetBinds, "scene target color");
    gpu::TextureRef depth = context.create_texture(width, height, 1u, draw_layout_.depth, kDepthBinds, "scene target depth");
    if (!color || !depth) {
        std::cerr << "[Renderer] scene target " << width << 'x' << height << " allocation failed\n";
        return false;
    }
    gpu::TextureRef ms_color;
    gpu::TextureRef ms_depth;
    if (samples > 1u) {
        ms_color = context.create_texture(width, height, 1u, color_format, kTargetBinds, "scene target color MSAA", samples);
        ms_depth = context.create_texture(width, height, 1u, draw_layout_.depth, kDepthBinds, "scene target depth MSAA", samples);
        if (!ms_color || !ms_depth) {
            std::cerr << "[Renderer] scene target MSAA " << samples << "x allocation failed; single-sample\n";
            ms_color.reset();
            ms_depth.reset();
            samples = 1u;
        }
    }
    set.color = std::move(color);
    set.depth = std::move(depth);
    set.ms_color = std::move(ms_color);
    set.ms_depth = std::move(ms_depth);
    set.samples = samples;
    set.depth_dirty = false;
    set.color_dirty = false;
    set.wide = false;
    return true;
}

// A set's targets go with the frame that may still read them.
void RendererD3D11::destroy_scene_set(SceneSet& set) {
    retire(std::move(set.color));
    retire(std::move(set.depth));
    retire(std::move(set.ms_color));
    retire(std::move(set.ms_depth));
    set.samples = 1u;
}

bool RendererD3D11::create_scene_targets(const FrameMap& map, unsigned samples) {
    SceneSet made;
    if (!create_scene_set(made, map, samples)) {
        return false;
    }
    if (live_->color) {
        destroy_scene_set(*live_);
    }
    *live_ = std::move(made);
    // Dynamic resolution starts again from the whole of the new size (apply_dynamic_resolution).
    *live_map_ = *live_extent_ = scene_extent_ = scene_rectangle_ = map;
    if (live_->samples > 1u) {
        std::cout << "[Renderer] scene target MSAA " << live_->samples << "x\n";
    }
    return true;
}

unsigned RendererD3D11::wanted_msaa_samples() const {
    return std::min(std::bit_floor(std::clamp(get_render_config().msaa_samples, 1u, 8u)), draw_layout_.max_samples);
}

// Before the scene target's single-sample colour is read: the multisampled colour drawn since the last resolve. The
// scene pass's draws recorded and not yet run are among them: running them is what marks the colour stale
// (flush_draws), so they run before the mark is read (P-387: a frame copy's resolve, then draws that read the copy, then
// the scene's end found the mark clear and left them out of the picture).
void RendererD3D11::resolve_scene_color() {
    SceneSet& set = *live_;
    if (set.samples <= 1u || !set.ms_color || !set.color) {
        return;
    }
    if (scene_pass_open_) {
        flush_draws();
    }
    if (!set.color_dirty) {
        return;
    }
    end_scene_pass();
    const GpuPassScope scope{*this, GpuPass::Resolve};
    context()->ResolveSubresource(set.color->texture.Get(), 0u, set.ms_color->texture.Get(), 0u, set.color->format);
    set.color_dirty = false;
}

// Before the scene target's single-sample depth is read: each pixel's first sample of the multisampled depth (the
// stencil is not resolved, as on the other renderers).
void RendererD3D11::resolve_scene_depth() {
    SceneSet& set = *live_;
    if (set.samples <= 1u || !set.depth_dirty || !set.ms_depth || !set.depth) {
        return;
    }
    end_scene_pass();
    const GpuPassScope scope{*this, GpuPass::Resolve};
    ID3D11DeviceContext* const ctx = context();
    ctx->OMSetRenderTargets(0u, nullptr, set.depth->depth.Get());
    utility_draw(Utility::DepthResolve, set.ms_depth->view.Get(), nullptr, 0u, whole_viewport(set.depth->width, set.depth->height),
                 whole_rect(set.depth->width, set.depth->height), 0u, DepthUse::Resolve);
    ctx->OMSetRenderTargets(0u, nullptr, nullptr);
    set.depth_dirty = false;
}

FrameMap RendererD3D11::output_frame_for_window() const {
    if (display_in_) {
        return content_output_;  // the display's picture, fitted into its window
    }
    const auto aspect = galaxy::drawn_display_aspect();
    const galaxy::ContentViewport content = galaxy::fit_content_viewport(
        static_cast<int>(host_window::backbuffer_width), static_cast<int>(host_window::backbuffer_height),
        aspect ? aspect->content_aspect : galaxy::kDesignContentAspect);
    if (content.width <= 0 || content.height <= 0) {
        return FrameMap{};
    }
    return FrameMap(static_cast<unsigned>(content.width), static_cast<unsigned>(content.height));
}

// A changed internal resolution, between frames (renderer_d3d12.cpp apply_window_size): the GPU finishes with the old
// targets and every scaled copy first.
void RendererD3D11::apply_window_size() {
    // A size or format change, between frames: its wait for the GPU is named apart from play's (gpu_drains.h).
    const gpu_drains::BetweenFrames between_frames;
    if (!live_->color || output_scene_active_ || live_->wide) {
        return;
    }
    if (host_window::move_size_active.load(std::memory_order_acquire)) {
        return;
    }
    const FrameMap output = output_frame_for_window();
    if (output.empty()) {
        return;
    }
    const RenderConfig config = get_render_config();
    content_output_ = output;
    const SceneExtents sizes = host_window::scene_extents(config, {output.width, output.height}, D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
    const FrameMap target(sizes.target.first, sizes.target.second);
    const FrameMap wanted(sizes.scene.first, sizes.scene.second);
    const unsigned samples = wanted_msaa_samples();
    const bool same_scene = wanted == scene_extent_ && samples == live_->samples;
    if (same_scene && target == target_map_) {
        return;
    }
    // The internal resolution and the scene are taken together or not at all, within the memory (resolution_fit.h picture_fits).
    const auto extent = [](const FrameMap& m) { return Extent{m.width, m.height}; };
    PictureMemory now;
    now.scene = extent(scene_extent_);
    now.target = extent(target_map_.empty() ? scene_extent_ : target_map_);
    now.output = extent(output);
    now.samples = live_->samples;
    now.spatial = config.upscaler != 0u;
    PictureMemory then = now;
    then.scene = extent(wanted);
    then.target = extent(target);
    then.samples = samples;
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    const bool told = video_memory(usage, budget);
    if (const std::uint64_t asked = galaxy::extensions::vram_budget_bytes(); asked != 0u) {
        budget = asked;
    }
    if (told && budget != 0u && !picture_fits(now, then, usage, budget)) {
        if (budget_warning_.due()) {
            std::cerr << "[Renderer] " << wanted.width << "x" << wanted.height << " of " << target.width << "x" << target.height
                      << " exceeds the video-memory budget; staying at " << scene_extent_.width << "x" << scene_extent_.height
                      << " of " << target_map_.width << "x" << target_map_.height << '\n';
        }
        return;
    }
    if (same_scene) {
        if (!target_map_.empty()) {  // else the first one taken, the scene's own
            std::cout << "[Renderer] internal resolution of " << target.width << "x" << target.height << ", the scene still "
                      << wanted.width << "x" << wanted.height << '\n';
        }
        target_map_ = target;
        return;
    }
    // Frames in flight keep reading the old targets (the runtime keeps a resource while the GPU uses it): they go with the frame slot
    // last recorded and the new ones are made beside them, with no wait for the GPU (P-028).
    for (auto& [key, held] : frame_pass_targets_) {
        retire(std::move(held.texture));
    }
    frame_pass_targets_.clear();
    const FrameMap previous = scene_extent_;
    if (!create_scene_targets(wanted, samples)) {
        return;
    }
    target_map_ = target;
    reset_draw_bindings();
    bind_scene();
    std::cout << "[Renderer] internal resolution " << previous.width << "x" << previous.height << " -> " << wanted.width << "x"
              << wanted.height;
    if (live_->samples > 1u) {
        std::cout << " MSAA " << live_->samples << 'x';
    }
    if (target != wanted) {
        std::cout << " of " << target.width << "x" << target.height;
    }
    std::cout << '\n';
}

// ---- the scene pass ----

void RendererD3D11::bind_pass_targets() {
    ID3D11DeviceContext* const ctx = context();
    ID3D11RenderTargetView* const rtv = live_->rtv();
    ID3D11DepthStencilView* dsv = live_->dsv();
    // The frame's depth sampled by this pass's draws (open_frame_for_pass) stays testable through the read-only view:
    // Direct3D 11 would unbind a view of a texture bound for writing.
    if (frame_pass_depth_key_ != 0u && live_->samples <= 1u && live_->depth && live_->depth->depth_read) {
        if (const auto it = pictures_.find(frame_pass_depth_key_); it != pictures_.end() && it->second.viewed == live_->depth) {
            dsv = live_->depth->depth_read.Get();
        }
    }
    ctx->OMSetRenderTargets(1u, &rtv, dsv);
    const FrameMap part = scene_part();
    const unsigned width = live_->color ? part.width : 1u;
    const unsigned height = live_->color ? part.height : 1u;
    const D3D11_VIEWPORT viewport =
        bound_.viewport_valid ? D3D11_VIEWPORT{bound_.viewport.x, bound_.viewport.y, bound_.viewport.width, bound_.viewport.height,
                                               bound_.viewport.min_depth, bound_.viewport.max_depth}
                              : whole_viewport(width, height);
    ctx->RSSetViewports(1u, &viewport);
    const gpu::Rect scissor = bound_.scissor_valid ? bound_.scissor : whole_rect(width, height);
    const D3D11_RECT rect{scissor.left, scissor.top, scissor.right, scissor.bottom};
    ctx->RSSetScissorRects(1u, &rect);
    // Whatever the walker bound before is bound again by its next draw.
    encoder_.reset();
}

void RendererD3D11::begin_scene_pass(const char*) {
    if (scene_pass_open_ || !live_->color) {
        return;
    }
    bind_pass_targets();
    scene_pass_open_ = true;
}

void RendererD3D11::end_scene_pass(const char* caller) {
    if (!scene_pass_open_) {
        return;
    }
    flush_draws();
    // The targets let go: a part may sample what the pass drew into.
    context()->OMSetRenderTargets(0u, nullptr, nullptr);
    scene_pass_open_ = false;
    scene_pass_closed_by_ = caller;
}

void RendererD3D11::bind_scene() {
    if (!live_->color) {
        return;
    }
    // The drawn part (dynamic resolution's rectangle; the whole target without it).
    const FrameMap part = scene_part();
    const auto width = static_cast<float>(part.width);
    const auto height = static_cast<float>(part.height);
    bound_.viewport = gpu::ViewportRect{0.0f, 0.0f, width, height, 0.0f, 1.0f};
    bound_.viewport_valid = true;
    bound_.scissor = whole_rect(part.width, part.height);
    bound_.scissor_valid = true;
    if (scene_pass_open_) {
        // The draws recorded so far run with the rectangles they were recorded with; the next ones with these.
        flush_draws();
        bind_pass_targets();
    }
}

// As renderer_d3d12.cpp clear_scene: the whole set by the clear calls (nothing past the drawn part is read). Into the
// multisampled targets with MSAA.
void RendererD3D11::clear_scene(std::uint32_t clear_rgba, bool color, bool depth) {
    if (!live_->color) {
        return;
    }
    const SceneClearValues clear = make_scene_clear_values(clear_rgba);
    // The draws before the clear run first.
    flush_draws();
    ID3D11DeviceContext* const ctx = context();
    if (color) {
        live_->color_dirty |= live_->samples > 1u;
        ctx->ClearRenderTargetView(live_->rtv(), clear.color.data());
    }
    if (depth) {
        live_->depth_dirty |= live_->samples > 1u;
        ctx->ClearDepthStencilView(live_->dsv(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, clear.reversed_depth, 0u);
    }
}

void RendererD3D11::clear_scene_stencil() {
    if (!live_->color) {
        return;
    }
    flush_draws();
    live_->depth_dirty |= live_->samples > 1u;
    context()->ClearDepthStencilView(live_->dsv(), D3D11_CLEAR_STENCIL, 0.0f, 0u);
}

void RendererD3D11::set_draw_aux(unsigned) {
    if (!scene_pass_open_) {
        begin_scene_pass();
    }
}

// The scene target and the output scene target trade places.
void RendererD3D11::swap_scene_sets() {
    end_scene_pass();
    std::swap(*live_, alt_scene_);
    std::swap(*live_map_, alt_scene_map_);
    std::swap(*live_extent_, alt_scene_extent_);
    output_scene_active_ = !output_scene_active_;
    reset_draw_bindings();
}

void RendererD3D11::name_target_attachments(TargetSlot& slot) {
    end_scene_pass();
    slot.extent = slot.map;
    live_ = &slot.set;
    live_map_ = &slot.map;
    live_extent_ = &slot.extent;
    target_pass_active_ = true;
    reset_draw_bindings();
}

void RendererD3D11::name_scene_attachments() {
    end_scene_pass();
    live_ = &scene_set_;
    live_map_ = &scene_set_map_;
    live_extent_ = &scene_set_extent_;
    target_pass_active_ = false;
    reset_draw_bindings();
}

bool RendererD3D11::ensure_output_set(const FrameMap& output) {
    output_scene_used_step_ = idle_clock();
    if (alt_scene_.color && alt_scene_map_ == output) {
        return true;
    }
    if (alt_scene_.color) {
        destroy_scene_set(alt_scene_);
    }
    if (!create_scene_set(alt_scene_, output)) {
        alt_scene_map_ = alt_scene_extent_ = FrameMap{};
        return false;
    }
    alt_scene_map_ = alt_scene_extent_ = output;
    return true;
}

// As renderer_d3d12.cpp begin_output_scene without a temporal upscaler: the whole scene target resampled into the output
// scene target with the display copy's identity settings, which then takes its place with its depth at the far plane.
void RendererD3D11::begin_screenshot_frame() {
    if (!output_scene_active_) {
        use_shot_set(false);
    }
    shot_output_ = {};
    shot_due_ = screenshot::frame_begins();
    if (!shot_due_) {
        return;
    }
    const screenshot::Size size = screenshot::compose_size({content_output_.width, content_output_.height},
                                                           {target_map_.width, target_map_.height});
    if (content_output_.empty() || size.width == 0u) {
        return;
    }
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    if (video_memory(usage, budget)) {
        if (const std::uint64_t asked = galaxy::extensions::vram_budget_bytes(); asked != 0u) {
            budget = asked;
        }
        if (usage + std::uint64_t{size.width} * size.height * screenshot::kBytesPerPixel > budget) {
            std::cerr << "[screenshot] no video memory for " << size.width << "x" << size.height << ": the window's size\n";
            return;
        }
    }
    shot_output_ = FrameMap(size.width, size.height);
}

void RendererD3D11::use_shot_set(bool use) {
    if (use == shot_set_in_) {
        return;
    }
    std::swap(alt_scene_, shot_scene_);
    std::swap(alt_scene_map_, shot_scene_map_);
    std::swap(alt_scene_extent_, shot_scene_extent_);
    shot_set_in_ = use;
    if (!use && shot_scene_.color) {
        destroy_scene_set(shot_scene_);
        shot_scene_map_ = shot_scene_extent_ = FrameMap{};
    }
}

bool RendererD3D11::begin_output_scene(bool resolve_msaa_only) {
    if (output_scene_active_ || !live_->color) {
        return false;
    }
    const RenderConfig cfg = get_render_config();
    FrameMap output = !shot_output_.empty()                        ? shot_output_
                      : resolve_msaa_only || content_output_.empty() ? output_frame_for_window()
                                                                      : content_output_;
    const FrameMap target = target_map_.empty() ? output : target_map_;
    if (!display_in_ && shot_output_.empty() && !sharp_2d_requested()) {  // the 2D layer's size (hud_extent)
        const Extent made = hud_extent(cfg, {output.width, output.height}, {target.width, target.height});
        output = FrameMap(made.first, made.second);
    }
    bool finished = false;
    if (resolve_msaa_only) {
        if (live_->samples <= 1u || output != *live_map_) {
            return false;
        }
    } else {
        // Dynamic resolution's rectangle: the rest of the frame (post AA's result, the 2D layer, the display picture)
        // at the output's size, whatever the step (the HUD never follows it).
        const bool rectangle = *live_map_ != *live_extent_;
        const SceneExtents sizes{{target.width, target.height}, {live_map_->width, live_map_->height}};
        const bool full = rectangle ||
                          (display_in_ ? output != *live_map_
                                       : render_hud_at_output(cfg, {output.width, output.height}, sizes) || sharp_2d_requested()) ||
                          (!shot_output_.empty() && output != *live_map_);  // a screenshot's size (RendererD3D12)
        if (!full || (output == *live_map_ && !rectangle)) {
            return false;
        }
        // A scene larger than the output is averaged down, and a spatial upscaler makes the internal resolution first.
        finished = !rectangle && (output.width < live_map_->width || output.height < live_map_->height ||
                                  (display_in_ && output != *live_map_) ||
                                  (cfg.upscaler != 0u && target != (shot_output_.empty() ? output : content_output_)));
    }
    if (!shot_output_.empty()) {
        use_shot_set(true);
        if (!ensure_output_set(output)) {
            std::cerr << "[screenshot] no target of " << output.width << "x" << output.height << ": the window's size\n";
            use_shot_set(false);
            shot_output_ = {};
            return begin_output_scene(resolve_msaa_only);
        }
    }
    if (output.empty() || !ensure_output_set(output)) {
        return false;
    }
    if (finished) {
        end_scene_pass();
        resolve_scene_color();
        finished = post_.record_finish(context(), *live_->color, {live_map_->width, live_map_->height}, {target.width, target.height},
                                       alt_scene_.rtv(), {output.width, output.height});
        reset_draw_bindings();
    }
    if (!finished) {
        const FramePassGeometry sampling = frame_pass_geometry(output.width, output.height, *live_map_);
        record_conversion_blit(*alt_scene_.color, output.width, output.height, kCopyLayoutDisplay, sampling.src_x, sampling.src_y,
                               sampling.step_x, sampling.step_y);
    }
    swap_scene_sets();
    bind_scene();
    clear_scene(0u, false, true);
    return true;
}

void RendererD3D11::end_output_scene() {
    if (!output_scene_active_) {
        return;
    }
    swap_scene_sets();
    use_shot_set(false);
    bind_scene();
}

// ---- target passes and pictures ----

bool RendererD3D11::begin_target_pass(std::uint64_t key, std::uint32_t width, std::uint32_t height) {
    if (target_pass_active_ || width == 0u || height == 0u) {
        return false;
    }
    const FrameMap map(width, height);
    take_spare_target_slot(target_slots_, key, map, [](const TargetSlot& spare) { return spare.map; });
    TargetSlot& slot = target_slots_[key];
    // The test hook NEBULA_EXT_REMAKE_TARGETS makes it again at the same size, as a size change does (P-028).
    if (!slot.set.color || !(slot.map == map) || (galaxy::extensions::flags() & NEBULA_EXT_REMAKE_TARGETS) != 0u) {
        if (slot.set.color || slot.set.depth) {
            destroy_scene_set(slot.set);
        }
        // The pass's first clear (RenderCore) fills a new set.
        if (!create_scene_set(slot.set, map, 1u, kFrameUnits, kFrameUnits, true)) {
            target_slots_.erase(key);
            return false;
        }
        slot.map = map;
        slot.width = width;
        slot.height = height;
        if (::galaxy::diagnosing(::galaxy::kDiagnoseMemory)) {  // where target sets are made: under a load's wipe or in play
            std::fprintf(stderr, "[target-slots] set made %ux%u %s, %llu game steps after the wipe, %zu slots\n", width, height,
                         target_sweep_.covered() ? "under the wipe" : "uncovered",
                         static_cast<unsigned long long>(target_sweep_.steps_since_wipe()), target_slots_.size());
        }
    }
    slot.used = idle_clock();
    target_key_ = key;
    name_target_attachments(slot);
    bind_scene();
    return true;
}

void RendererD3D11::end_target_pass(std::uint8_t channels, TextureStore& textures) {
    if (!target_pass_active_) {
        return;
    }
    name_scene_attachments();
    if (frame_pass_color_key_ != 0u || frame_pass_depth_key_ != 0u) {
        close_frame_for_pass(textures);
    }
    // The picture is sampled until the key's next pass.
    TargetSlot& slot = target_slots_[target_key_];
    (void)publish_picture(target_key_, slot.width, slot.height, slot.set.color, channels, textures);
    bind_scene();
}

void RendererD3D11::retire_target_slot(TargetSlot& slot) {
    destroy_scene_set(slot.set);
}

// The keys target_sweep_ lets go give back their targets (their pictures stay).
void RendererD3D11::sweep_target_slots(bool swept) {
    if (target_slots_.empty()) {
        return;
    }
    unsigned released = 0u;
    for (auto it = target_slots_.begin(); it != target_slots_.end();) {
        if (target_sweep_.goes(it->first, it->second.used, swept) && !(target_pass_active_ && it->first == target_key_)) {
            retire_target_slot(it->second);
            it = target_slots_.erase(it);
            ++released;
        } else {
            ++it;
        }
    }
    if (released != 0u && ::galaxy::diagnosing(::galaxy::kDiagnoseMemory)) {
        std::fprintf(stderr, "[target-slots] %u sets released %s, %zu left\n", released, swept ? "at the wipe" : "in play",
                     target_slots_.size());
    }
}

bool RendererD3D11::target_picture(std::uint64_t key, TextureHandle& out) const {
    const auto it = pictures_.find(key);
    if (it == pictures_.end() || !it->second.viewed) {
        return false;
    }
    out = TextureHandle{};
    out.resource = gpu::raw(it->second.viewed);
    out.srv_index = it->second.view;
    out.width = it->second.viewed->width;
    out.height = it->second.viewed->height;
    out.mip_levels = 1u;
    return true;
}

void RendererD3D11::drop_picture(Picture& picture, TextureStore& textures) {
    textures.retire_view(picture.view, std::move(picture.viewed));
    picture.view = ~0u;
}

// A picture's view slot names the texture, read in its channels' form (target_channel_swizzle's, which the programs
// apply: Direct3D 11 views cannot repeat a channel).
bool RendererD3D11::publish_picture(std::uint64_t key, std::uint32_t width, std::uint32_t height, gpu::TextureRef texture,
                                    std::uint8_t channels, TextureStore& textures) {
    if (!texture) {
        return false;
    }
    Picture& picture = pictures_[key];
    if (picture.view != ~0u && picture.viewed == texture && picture.channels == channels && picture.width == width &&
        picture.height == height) {
        return false;
    }
    if (picture.view != ~0u) {
        drop_picture(picture, textures);
    }
    picture.view = textures.allocate_view();
    picture.viewed = std::move(texture);
    picture.width = width;
    picture.height = height;
    picture.channels = channels;
    textures.backend().write_view(picture.view, picture.viewed.get(), 1u, channels);
    return true;
}

void RendererD3D11::free_target(std::uint32_t id, TextureStore& textures) {
    for (auto it = pictures_.begin(); it != pictures_.end();) {
        if (static_cast<std::uint32_t>(it->first) == id) {
            drop_picture(it->second, textures);
            it = pictures_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = frame_pass_targets_.begin(); it != frame_pass_targets_.end();) {
        if (static_cast<std::uint32_t>(it->first) == id) {
            retire(std::move(it->second.texture));
            it = frame_pass_targets_.erase(it);
        } else {
            ++it;
        }
    }
    // The texture's target slot waits as a spare for the next scene's target of its size (kSpareTargetSlot, idle_clock.h).
    spare_target_slots(target_slots_, [&](std::uint64_t key) {
        return static_cast<std::uint32_t>(key) == id && !(target_pass_active_ && key == target_key_);
    }, spare_target_serial_);
}

// A texture the GPU may still read: released once the frame that can name it is past.
void RendererD3D11::retire(gpu::TextureRef texture) {
    if (texture) {
        retire_ring_.retire(frame_slot_, std::move(texture), 0u, core::RetireRing::Release::Worker);
    }
}

// ---- copies of the scene target ----

void RendererD3D11::conversion_draw(ID3D11ShaderResourceView* source, d3d11::Texture& dest, unsigned dest_w, unsigned dest_h,
                                    std::uint8_t copy_format, float src_x, float src_y, float step_x, float step_y) {
    end_scene_pass();
    // A display copy one pixel to one picture pixel without gamma: its filter alone.
    const bool display_filter = copy_format == kCopyLayoutDisplay && step_x == 1.0f && step_y == 1.0f;
    // The source is the bound target: its drawn part (dynamic resolution's rectangle) bounds every sample.
    const FrameMap part = scene_part();
    const SceneConversionShaderConstants constants = make_scene_conversion_constants(
        copy_format, src_x, src_y, step_x, step_y, static_cast<float>(part.width), static_cast<float>(part.height));
    ID3D11DeviceContext* const ctx = context();
    ID3D11RenderTargetView* const target = dest.target.Get();
    ctx->OMSetRenderTargets(1u, &target, nullptr);
    utility_draw(display_filter ? Utility::DisplayFilter : Utility::Convert, source, &constants, sizeof(constants),
                 whole_viewport(dest_w, dest_h), whole_rect(dest_w, dest_h));
    ctx->OMSetRenderTargets(0u, nullptr, nullptr);
}

// The scene target's colour drawn into `dest`: `copy_format` its layout (frame_copy_layout: kCopyLayoutDisplay for the
// frame shown, else every channel), the source rectangle from (src_x, src_y) in steps of (step_x, step_y) frame pixels a
// picture pixel.
void RendererD3D11::record_conversion_blit(d3d11::Texture& dest, unsigned dest_w, unsigned dest_h, std::uint8_t copy_format,
                                           float src_x, float src_y, float step_x, float step_y, d3d11::Texture* source) {
    if (source == nullptr) {
        resolve_scene_color();
    }
    conversion_draw(source != nullptr ? source->view.Get() : live_->color->view.Get(), dest, dest_w, dest_h, copy_format,
                    src_x, src_y, step_x, step_y);
}

// The game is given the picture whole: only where the frame is all of the scene target.
bool RendererD3D11::can_take_scene() const noexcept {
    return live_->color && !output_scene_active_ && !target_pass_active_ && live_->samples <= 1u && !live_->wide &&
           *live_map_ == *live_extent_;
}

void RendererD3D11::apply_dynamic_resolution() {
    // 2D-only pictures and anything drawn before the scene take the whole target; the main set is bound here, or held by
    // the output scene's swap.
    if (target_pass_active_ || live_->wide) {
        return;
    }
    if (output_scene_active_) {
        if (alt_scene_extent_ == scene_extent_) {
            alt_scene_map_ = alt_scene_extent_;
        }
    } else if (*live_extent_ == scene_extent_ && *live_map_ != *live_extent_) {
        *live_map_ = *live_extent_;
        reset_draw_bindings();
        bind_scene();
    }
}

void RendererD3D11::begin_scene_rectangle() {
    // The main scene target only, at the size the rectangle is taken from (a target pass, the output scene and the wide
    // scene are each their own size).
    if (output_scene_active_ || target_pass_active_ || live_->wide || *live_extent_ != scene_extent_) {
        return;
    }
    if (rectangle_frame_ != frame_index_) {
        // Once a scene picture: the governor takes the scene pictures' GPU time against the picture's budget. No
        // temporal upscaler here: every step is open.
        rectangle_frame_ = frame_index_;
        constexpr unsigned kEveryStep = kResolutionSixteenths[kResolutionStepCount - 1u];
        scene_rectangle_ = dynamic_resolution_.picture_step(
            get_render_config(), live_resolution_inputs(display_refresh_hz_), scene_extent_, kEveryStep,
            frame_gpu_.scene_ema_ms(), frame_index_, samplers_.size());
    }
    if (!(scene_rectangle_.width <= live_extent_->width && scene_rectangle_.height <= live_extent_->height) ||
        scene_rectangle_.empty() || *live_map_ == scene_rectangle_) {
        return;
    }
    *live_map_ = scene_rectangle_;
    reset_draw_bindings();
    bind_scene();
}

bool RendererD3D11::publish_scene_depth_copy(std::uint64_t key, TextureStore& textures) {
    const GpuPassScope scope{*this, GpuPass::FramePass};
    const FrameExtent extent = frame_pass_extent(*live_extent_);
    if (extent.width == 0u || extent.height == 0u || !live_->depth || !live_->depth->view) {
        return false;
    }
    // Its own key beside the colour captures' (channels in bits 48 and up, at most 4): freed with the texture's id.
    const std::uint64_t dest_key = static_cast<std::uint64_t>(static_cast<std::uint32_t>(key)) | (0xFFull << 48u);
    FramePassTarget& dest = frame_pass_targets_[dest_key];
    if (!dest.texture || dest.width != extent.width || dest.height != extent.height) {
        retire(std::move(dest.texture));
        dest.texture = d3d11::Context::get().create_texture(extent.width, extent.height, 1u, depth_copy_format_,
                                                            kTargetBinds, "scene depth picture");
        if (!dest.texture) {
            frame_pass_targets_.erase(dest_key);
            return false;
        }
        dest.width = extent.width;
        dest.height = extent.height;
    }
    end_scene_pass();
    resolve_scene_depth();
    const FrameMap part = scene_part();
    const FramePassGeometry sampling = frame_pass_geometry(extent.width, extent.height, *live_map_);
    const SceneConversionShaderConstants constants =
        make_scene_conversion_constants(0u, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y,
                                        static_cast<float>(part.width), static_cast<float>(part.height));
    ID3D11DeviceContext* const ctx = context();
    ID3D11RenderTargetView* const target = dest.texture->target.Get();
    ctx->OMSetRenderTargets(1u, &target, nullptr);
    utility_draw(Utility::DepthCopy, live_->depth->view.Get(), &constants, sizeof(constants),
                 whole_viewport(extent.width, extent.height), whole_rect(extent.width, extent.height),
                 D3D11_COLOR_WRITE_ENABLE_RED);
    ctx->OMSetRenderTargets(0u, nullptr, nullptr);
    bind_scene();
    return publish_picture(key, extent.width, extent.height, dest.texture, 0u, textures);
}

bool RendererD3D11::take_scene(std::uint64_t key, gpu::TextureRef fresh, TextureStore& textures, gpu::TextureRef& released) {
    end_scene_pass();
    if (const auto it = pictures_.find(key); it != pictures_.end()) {
        released = it->second.viewed;
    }
    gpu::TextureRef picture = swap_scene_color(std::move(fresh));
    const FrameExtent size = frame_pass_extent(*live_extent_);
    return publish_picture(key, size.width, size.height, std::move(picture), 0u, textures);
}

void RendererD3D11::open_frame_for_pass(std::uint64_t color_key, std::uint8_t channels, std::uint64_t depth_key,
                                        TextureStore& textures) {
    if (*live_map_ != *live_extent_) {
        // Dynamic resolution's rectangle: the pass reads pictures of the whole frame at the extent's size, as at the
        // whole render size (the game samples a picture whole).
        if (color_key != 0u) {
            FramePassRequest request{};
            request.key = color_key;
            request.channels = channels;
            (void)draw_frame_pass(request, textures);
        }
        if (depth_key != 0u) {
            (void)publish_scene_depth_copy(depth_key, textures);
        }
        frame_pass_color_key_ = 0u;  // nothing of the scene target's own is lent: close_frame_for_pass returns nothing
        frame_pass_depth_key_ = 0u;
        return;
    }
    end_scene_pass();
    const FrameExtent size = frame_pass_extent(*live_map_);
    if (color_key != 0u) {
        resolve_scene_color();
        (void)publish_picture(color_key, size.width, size.height, live_->color, channels, textures);
    }
    if (depth_key != 0u) {
        resolve_scene_depth();
        (void)publish_picture(depth_key, size.width, size.height, live_->depth, 0u, textures);
    }
    frame_pass_color_key_ = color_key;
    frame_pass_depth_key_ = depth_key;
}

void RendererD3D11::close_frame_for_pass(TextureStore& textures) {
    end_scene_pass();
    for (const std::uint64_t key : {frame_pass_color_key_, frame_pass_depth_key_}) {
        if (key == 0u) {
            continue;
        }
        if (const auto it = pictures_.find(key); it != pictures_.end()) {
            drop_picture(it->second, textures);
            pictures_.erase(it);
        }
    }
    frame_pass_color_key_ = 0u;
    frame_pass_depth_key_ = 0u;
    reset_draw_bindings();
}

// The frame so far becomes a picture, and `fresh` (or a new target like it) the scene target's colour.
gpu::TextureRef RendererD3D11::swap_scene_color(gpu::TextureRef fresh) {
    const GpuPassScope scope{*this, GpuPass::DisplayCopy};
    end_scene_pass();
    resolve_scene_color();
    const d3d11::Texture& picture = *live_->color;
    if (fresh && (fresh->width != picture.width || fresh->height != picture.height || fresh->format != picture.format ||
                  fresh->samples != 1u || !fresh->target || !fresh->view)) {
        retire(std::move(fresh));
    }
    if (!fresh) {
        fresh = d3d11::Context::get().create_texture(picture.width, picture.height, 1u, picture.format, kTargetBinds,
                                                     "scene target color");
        if (!fresh) {
            allocation_failed("the scene target colour");
        }
    }
    gpu::TextureRef handed = std::move(live_->color);
    live_->color = std::move(fresh);
    reset_draw_bindings();
    bind_scene();
    return handed;
}

gpu::TextureRef RendererD3D11::take_frame_picture(gpu::TextureRef fresh) {
    if (live_->wide) {
        end_wide_scene();
    }
    end_scene_pass();
    return swap_scene_color(std::move(fresh));
}

bool RendererD3D11::draw_frame_pass(const FramePassRequest& params, TextureStore& textures, d3d11::Texture* source) {
    const GpuPassScope scope{*this, GpuPass::FramePass};
    // The picture is the bound target's allocated size whatever part of it the frame is drawn in (dynamic resolution's
    // rectangle, resampled into it below): its texture is not made again at each step.
    const FrameExtent extent = frame_pass_extent(*live_extent_);
    const unsigned w = extent.width;
    const unsigned h = extent.height;
    if (w == 0u || h == 0u || !live_->color) {
        return false;
    }
    // Keyed by the texture, the frame shown apart.
    const std::uint8_t layout = frame_copy_layout(params.channels);
    const std::uint64_t dest_key = static_cast<std::uint64_t>(params.key) | (static_cast<std::uint64_t>(layout) << 48u);
    FramePassTarget& dest = frame_pass_targets_[dest_key];
    if (!dest.texture || dest.width != w || dest.height != h) {
        retire(std::move(dest.texture));
        dest.texture = d3d11::Context::get().create_texture(w, h, 1u, draw_layout_.scene_color, kTargetBinds, "frame pass");
        if (!dest.texture) {
            frame_pass_targets_.erase(dest_key);
            static std::atomic<unsigned> reported{0u};
            if (reported.fetch_add(1u, std::memory_order_relaxed) < 8u) {
                std::cerr << "[frame-pass] destination allocation failed size=" << w << 'x' << h << "; copy skipped\n";
            }
            return false;
        }
        dest.width = w;
        dest.height = h;
    }
    const FramePassGeometry sampling = frame_pass_geometry(w, h, *live_map_);
    record_conversion_blit(*dest.texture, w, h, layout, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y,
                           source);
    return publish_picture(params.key, w, h, dest.texture, frame_copy_channels(params.channels), textures);
}

bool RendererD3D11::draw_shown_frame_pass(const FramePassRequest& params, const DisplayTexture& shown, TextureStore& textures) {
    if (live_->samples > 1u && scene_pass_open_) {
        flush_draws();  // the scene's draws recorded mark the multisampled colour stale when they run (resolve_scene_color)
    }
    if (!shown.texture || output_scene_active_ || target_pass_active_ || live_->wide || live_->color_dirty) {
        return draw_frame_pass(params, textures);
    }
    d3d11::Texture& picture = *shown.texture;
    const auto fits = [&](const gpu::TextureRef& color) {
        return color && color != shown.texture && color->width == picture.width && color->height == picture.height &&
               color->format == picture.format;
    };
    // An upscaler's frame is the scene's alone at the render size here: the picture is the output scene target's size.
    const bool output = !fits(live_->color);
    if (output && (alt_scene_.samples > 1u || !fits(alt_scene_.color))) {
        return draw_frame_pass(params, textures);
    }
    if (output) {
        swap_scene_sets();
    }
    const bool made = draw_frame_pass(params, textures, &picture);
    if (output) {
        swap_scene_sets();
    }
    return made;
}

// ---- the renderer's parts ----

// SMAA or FXAA of the 3D scene in the scene target, before the 2D layer draws (renderer_d3d12.cpp record_scene_aa).
void RendererD3D11::record_scene_aa() {
    if (!post_.ready() || !live_->color || post_.settings().aa == PostProcessSettings::Aa::kOff) {
        return;
    }
    const GpuPassScope scope{*this, GpuPass::SceneAa};
    end_scene_pass();
    resolve_scene_color();
    // The picture the display copy takes, against its size on screen, decides AUTO.
    const FrameMap shown = output_frame_for_window();
    // A scene target whose image may change hands trades it to the passes instead of copying it (P-063).
    d3d11::PostProcessor::SceneTrade trade;
    if (can_take_scene()) {
        trade = [this](gpu::TextureRef spare) {
            d3d11::PostProcessor::Traded traded;
            traded.image = swap_scene_color(std::move(spare));
            traded.target = live_->rtv();
            return traded;
        };
    }
    const d3d11::Texture& color = *live_->color;
    (void)post_.record_scene_aa(context(), color, live_->rtv(), color.width, color.height, live_map_->width, live_map_->height,
                                std::max(shown.width, 1u), std::max(shown.height, 1u), trade);
    live_->color_dirty |= live_->samples > 1u;
    reset_draw_bindings();
}

// The occlusion of the opaque scene (renderer_d3d12.cpp record_scene_ao): it reads the single-sample depth and
// multiplies into the scene target's colour.
void RendererD3D11::record_scene_ao() {
    if (!ao_.ready()) {
        return;
    }
    if (!live_->depth || !live_->color) {
        ao_misses_.note(false, frame_index_, "d3d11", "no scene target");
        return;
    }
    const GpuPassScope scope{*this, GpuPass::SceneAo};
    end_scene_pass();
    resolve_scene_depth();
    d3d11::AmbientOcclusion::Inputs in{};
    in.depth = live_->depth.get();
    const FrameMap part = scene_part();
    in.width = std::min(part.width, live_->depth->width);
    in.height = std::min(part.height, live_->depth->height);
    in.extent_width = live_->depth->width;
    in.extent_height = live_->depth->height;
    in.lowest_sixteenths = *live_extent_ == scene_extent_ ? dynamic_resolution_.lowest_sixteenths() : 16u;
    in.color = live_->rtv();
    in.samples = live_->samples;
    in.hdr = live_->wide;
    in.ssao = get_render_config().ambient_occlusion_ssao;
    in.objects = &scene_ao_objects_;
    in.ring = &matrix_ring_;
    in.view = scene_ao_view_;
    // A frame it could not draw is noted: the game's own shade comes back after a few (core/ao_misses.h).
    ao_misses_.note(ao_.record(context(), in), frame_index_, "d3d11", "its pipeline, targets or upload memory");
    live_->color_dirty |= live_->samples > 1u;
    reset_draw_bindings();
}

// The game's bloom on the scene target's single-sample colour (MSAA resolves it first); the composite lands on every
// sample of a multisampled scene target (renderer_d3d12.cpp game_bloom).
void RendererD3D11::game_bloom(std::uint32_t kind, const bloom::Values& v) {
    if (!bloom_.ready() || !live_->color) {
        return;
    }
    const float strength = static_cast<float>(std::min(get_render_config().bloom, kMaxBloom)) / 100.0f;
    if (kind == NEBULA_PASS_BLOOM_SIMPLE && live_->samples <= 1u &&
        bloom::adds_nothing(v.threshold, v.channel, v.tap1, v.intensity, strength)) {
        return;  // a simple bloom that adds nothing leaves the frame as it is
    }
    const GpuPassScope scope{*this, GpuPass::Bloom};
    end_scene_pass();
    resolve_scene_color();
    ID3D11DeviceContext* const ctx = context();
    d3d11::GameBloom::Inputs in{};
    in.scene_target = live_->color.get();
    in.rtv = live_->rtv();
    in.samples = live_->samples;
    in.hdr = live_->wide;
    in.scale = static_cast<float>(live_map_->height / kAuthoredLines);
    in.frame_width = std::min(live_map_->width, live_->color->width);
    in.frame_height = std::min(live_map_->height, live_->color->height);
    in.extent_width = std::min(live_extent_->width, live_->color->width);
    in.extent_height = std::min(live_extent_->height, live_->color->height);
    in.lowest_sixteenths = *live_extent_ == scene_extent_ ? dynamic_resolution_.lowest_sixteenths() : 16u;
    if (kind == NEBULA_PASS_BLOOM_HOLD) {
        if (live_->samples <= 1u) {
            // The scene and the bloom's image trade places instead of the scene being copied. The hold leaves the new
            // target black for the bloom's objects, over the same depth.
            gpu::TextureRef picture = swap_scene_color(bloom_.take_kept_image(ctx, in));
            bloom_.keep_picture(std::move(picture), in);
            clear_scene(0x000000FFu, true, false);
            return;
        }
        (void)bloom_.keep(ctx, in);
        clear_scene(0x000000FFu, true, false);  // kept: the frame black for the bloom's objects
        reset_draw_bindings();
        return;
    }
    d3d11::GameBloom::Params p{};
    p.threshold = v.threshold;
    p.intensity = v.intensity;
    if (kind == NEBULA_PASS_BLOOM_NORMAL) {
        p.kind = d3d11::GameBloom::Kind::Normal;
        p.tap1 = v.tap1;
        p.tap2 = v.tap2;
        p.ring_x = v.ring;
    } else {
        p.kind = d3d11::GameBloom::Kind::Simple;
        p.channel = v.channel;
        p.tap1 = v.tap1;
        p.ring_y = v.ring;
    }
    if (!(p.ring_x > 0.0f && p.ring_x < 16.0f) || !(p.ring_y > 0.0f && p.ring_y < 16.0f)) {
        p.ring_x = p.ring_y = 1.0f;
    }
    p.strength = strength;
    if (kind == NEBULA_PASS_BLOOM_NORMAL && live_->samples <= 1u && bloom_.kept_by_trade(in)) {
        if (bloom::adds_nothing(p.threshold, 0u, p.tap1, p.intensity, p.strength)) {
            bloom_.set_aside(swap_scene_color(bloom_.take_kept_back()), in);
            return;
        }
        bloom_.give_glow(swap_scene_color(bloom_.take_kept_back()), in);
        in.scene_target = live_->color.get();
        in.rtv = live_->rtv();
    }
    if (bloom_.apply(ctx, in, p)) {
        live_->color_dirty |= live_->samples > 1u;
    }
    reset_draw_bindings();
}

// The wide scene: the 3D scene in a wide colour target over the scene target's depth, its camera at the end
// (renderer_d3d12.cpp begin_wide_scene, end_wide_scene).
bool RendererD3D11::begin_wide_scene(bool wanted, const SceneClearValues* initial_clear) {
    if (!wanted || live_->wide || !scene_camera_.ready() || !live_->color || output_scene_active_ || target_pass_active_) {
        return false;
    }
    end_scene_pass();
    wide_scene_used_step_ = idle_clock();
    SceneSet& set = wide_scene_;
    const std::uint32_t width = live_->color->width;
    const std::uint32_t height = live_->color->height;
    if (!set.color || set.color->width != width || set.color->height != height || set.samples != live_->samples) {
        retire(std::move(set.color));
        retire(std::move(set.ms_color));
        d3d11::Context& device = d3d11::Context::get();
        gpu::TextureRef color = device.create_texture(width, height, 1u, draw_layout_.wide_color, kTargetBinds, "wide scene color");
        gpu::TextureRef ms_color;
        if (live_->samples > 1u) {
            ms_color = device.create_texture(width, height, 1u, draw_layout_.wide_color, kTargetBinds, "wide scene color MSAA",
                                             live_->samples);
        }
        if (!color || (live_->samples > 1u && !ms_color)) {
            std::cerr << "[scene-camera] wide scene " << width << 'x' << height << " allocation failed\n";
            return false;
        }
        set.color = std::move(color);
        set.ms_color = std::move(ms_color);
        set.samples = live_->samples;
        set.wide = true;
    }
    set.depth = live_->depth;
    set.ms_depth = live_->ms_depth;
    const GpuPassScope scope{*this, GpuPass::Camera};
    if (initial_clear != nullptr) {
        // A full clear right before the first scene draw has no picture to carry: the wide colour and the shared depth
        // clear together.
        set.depth_dirty = live_->depth_dirty;
        std::swap(*live_, set);
        context()->ClearRenderTargetView(live_->rtv(), initial_clear->color.data());
        context()->ClearDepthStencilView(live_->dsv(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, initial_clear->reversed_depth, 0u);
        live_->color_dirty = live_->samples > 1u;
        live_->depth_dirty = live_->samples > 1u;
        reset_draw_bindings();
        bind_scene();
        return true;
    }
    // What the scene target holds goes on under the scene.
    resolve_scene_color();
    d3d11::SceneCamera::WidenInputs in{};
    in.picture = live_->color.get();
    in.rtv = set.rtv();
    // The drawn part (dynamic resolution's rectangle; the whole target without it): the wide set is the same size and
    // the scene goes on in the same part of it.
    const FrameMap part = scene_part();
    in.width = part.width;
    in.height = part.height;
    in.samples = live_->samples;
    (void)scene_camera_.widen(context(), in);
    set.color_dirty = live_->samples > 1u;
    set.depth_dirty = live_->depth_dirty;
    std::swap(*live_, set);
    reset_draw_bindings();
    bind_scene();
    return true;
}

void RendererD3D11::end_wide_scene() {
    if (!live_->wide) {
        return;
    }
    const GpuPassScope scope{*this, GpuPass::Camera};
    end_scene_pass();
    resolve_scene_depth();
    resolve_scene_color();
    SceneSet& set = wide_scene_;  // the scene target's own set, waiting
    std::swap(*live_, set);
    live_->depth_dirty = set.depth_dirty;
    const bool resolve_output = set.samples > 1u && output_frame_for_window() == *live_map_ && ensure_output_set(*live_map_);
    if (resolve_output) {
        // All 3D samples reach the tone map, whose averaged result goes straight to the single-sample output scene target.
        swap_scene_sets();
        const SceneClearValues far_values = make_scene_clear_values(0x000000FFu);
        context()->ClearDepthStencilView(live_->dsv(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, far_values.reversed_depth, 0u);
    }
    const double now = static_cast<double>(galaxy::qpc_now()) / static_cast<double>(galaxy::qpc_frequency());
    const float seconds =
        camera_clock_.since(frame_index_, now, (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u);
    d3d11::SceneCamera::Inputs in{};
    in.wide = set.color.get();
    in.wide_ms = set.samples > 1u ? set.ms_color.get() : nullptr;
    in.depth = set.depth.get();
    in.rtv = live_->rtv();
    // The drawn part of the wide set (*live_map_ is the rectangle, or the output scene's size that equals it when the
    // camera resolves into it): what the camera meters and writes.
    in.width = std::min(live_map_->width, set.color->width);
    in.height = std::min(live_map_->height, set.color->height);
    in.samples = set.samples;
    in.resolve = resolve_output;
    in.seconds = seconds;
    (void)scene_camera_.record(context(), in);
    live_->color_dirty |= live_->samples > 1u;
    reset_draw_bindings();
    bind_scene();
}

// ---- test captures ----

void RendererD3D11::finish_pictures() {
    gpu_drains::end_play("d3d11");
    d3d11::Context& context = d3d11::Context::get();
    if (context.ready()) {
        // A copy recorded since the last frame's end is fenced here, as that end would have fenced it.
        const std::uint64_t fence = context.signal();
        captures_.submitted(fence);
        (void)context.wait(fence);
    }
    debug_log_backbuffer_readback();
    wait_picture_files();
}

void RendererD3D11::set_debug_capture_paths(std::string backbuffer_ppm_path) {
    backbuffer_capture_path_ = std::move(backbuffer_ppm_path);
}

d3d11::ComPtr<ID3D11Texture2D> RendererD3D11::capture_staging(unsigned width, unsigned height, DXGI_FORMAT format) {
    d3d11::ComPtr<ID3D11Texture2D> staging = captures_.spare([&](const d3d11::ComPtr<ID3D11Texture2D>& kept) {
        D3D11_TEXTURE2D_DESC had{};
        kept->GetDesc(&had);
        return had.Width == width && had.Height == height && had.Format == format;
    });
    if (!staging && !ensure_staging(staging, width, height, format)) {
        std::cerr << "[capture] no readback for the " << width << 'x' << height << " picture: the picture is not written\n";
        return {};
    }
    return staging;
}

bool RendererD3D11::debug_copy_selected_display_to_readback(const DisplayTexture& source) {
    if (backbuffer_capture_path_.empty() || !source.texture || source.width == 0u || source.height == 0u) {
        return false;
    }
    const d3d11::Texture& texture = *source.texture;
    // The picture's rows (a handed-over scene target is taller); the formats the display pictures have.
    if ((texture.format != DXGI_FORMAT_R10G10B10A2_UNORM && texture.format != DXGI_FORMAT_R8G8B8A8_UNORM) ||
        texture.width < source.width || texture.height < source.height || texture.samples != 1u) {
        return false;
    }
    d3d11::ComPtr<ID3D11Texture2D> staging = capture_staging(source.width, source.height, texture.format);
    if (!staging) {
        return false;
    }
    end_scene_pass();
    const D3D11_BOX box{0u, 0u, 0u, source.width, source.height, 1u};
    context()->CopySubresourceRegion(staging.Get(), 0u, 0u, 0u, 0u, texture.texture.Get(), 0u, &box);
    say_capture_sizes(frame_map().width, frame_map().height, source.width, source.height, host_window::backbuffer_width,
                      host_window::backbuffer_height);
    captures_.recorded({std::move(staging), 0u, backbuffer_capture_path_ + ".display.ppm", source.width, source.height, 0u,
                        texture.format == DXGI_FORMAT_R10G10B10A2_UNORM ? Captures::Form::TenBit : Captures::Form::Rgba8});
    return true;
}

void RendererD3D11::debug_log_backbuffer_readback() {
    captures_.finished(completed_fence_value(), [this](Captures::Capture& capture) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context()->Map(capture.readback.Get(), 0u, D3D11_MAP_READ, 0u, &mapped))) {
            std::cerr << "[capture] the picture's copy could not be read: " << capture.path << '\n';
            if (capture.screenshot) screenshot::abandon();
            return;
        }
        if (capture.screenshot) {
            screenshot::deliver(capture.width, capture.height, static_cast<const std::uint8_t*>(mapped.pData), mapped.RowPitch);
        } else {
            write_capture_rows(std::move(capture.path), static_cast<const std::uint8_t*>(mapped.pData), capture.width,
                               capture.height, mapped.RowPitch, capture.form);
        }
        context()->Unmap(capture.readback.Get(), 0u);
    });
}

}  // namespace galaxy::render
