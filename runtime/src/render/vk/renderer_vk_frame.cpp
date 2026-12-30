// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Vulkan renderer's scene target (renderer_vk.h): its targets, draws, clears, copies and test captures.

#include "galaxy/render/xr_bridge.h"
#include "galaxy/render/screenshot.h"
#include "galaxy/host_extension.h"
#include "galaxy/render/gpu_wait.h"
#include "galaxy/render/dynamic_resolution_live.h"
#include "galaxy/render/gpu_drains.h"
#include "galaxy/render/program_table.h"
#include "attachment_usage_vk.h"
#include "renderer_vk_internal.h"
#include "galaxy/render/vk/renderer_vk.h"

#include "render/core/frame_core.h"
#include "render/core/sampler_renewal.h"
#include <nebula_frame_list.h>

#include "galaxy/content_viewport.h"
#include "galaxy/display_aspect.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/vk/streamline_vk.h"
#if defined(_WIN32)
#include "galaxy/render/streamline_bridge.h"
#endif
#include "galaxy/render/rt/rt_active.h"  // the tracer's gate on every build: constant false on Direct3D 11 and Android
#include "galaxy/platform_time.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/render/idle_clock.h"
#include "galaxy/render/resolution_fit.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/release_worker.h"
#include "galaxy/launch_args.h"
#include "galaxy/crash_report.h"

#include <span>
#include <tuple>
#include <vk_mem_alloc.h>

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>

namespace galaxy::render {

namespace {

using namespace vk_detail;

// A conversion input (utility_set_layout_, its sampler the linear clamp): `view`, shader-readable.
void write_conversion_input(VkDescriptorSet set, VkImageView view) {
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(vk::Context::get().device(), 1, &write, 0, nullptr);
}

}  // namespace

// A scene target set at `scale`: targets in their attachment layouts, the framebuffer, and its own inputs (take_source_set;
// a set given up gives them back through the retire ring, so none is written while the GPU may read it).
bool RendererVk::create_scene_set(SceneSet& set, const FrameMap& map, unsigned samples, unsigned set_width,
                                unsigned set_height, bool target) {
    vk::Context& context = vk::Context::get();
    const VkDevice device = context.device();
    const std::uint32_t width = static_cast<std::uint32_t>(std::lround(static_cast<double>(set_width) * map.sx));
    const std::uint32_t height = static_cast<std::uint32_t>(std::lround(static_cast<double>(set_height) * map.sy));
    // A texture target's colour is RGBA8; the scene's and the output set's RGBA16F with HDR output (float_scene_).
    // The scene's own with it for a denoiser that takes light (light_scene_), the output set's not.
    const bool wide = !target && (float_scene_ || (light_scene_ && &set != &alt_scene_));
    const VkFormat scene_format = wide ? VK_FORMAT_R16G16B16A16_SFLOAT : vk::kSceneColorFormat;
    gpu::TextureRef color = context.create_texture(
        width, height, 1u, target ? vk::kTargetColorFormat : scene_format,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | (scene_set_storage_ ? VK_IMAGE_USAGE_STORAGE_BIT : 0u),
        true, "scene target color");
    gpu::TextureRef depth = context.create_texture(
        width, height, 1u, depth_format_,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        true, "scene target depth");
    if (!color || !depth) {
        std::cerr << "[Renderer] scene target " << width << 'x' << height << " allocation failed\n";
        return false;
    }
    gpu::TextureRef ms_color;
    gpu::TextureRef ms_depth;
    if (samples > 1u) {
        const auto count = static_cast<VkSampleCountFlagBits>(samples);
        // Nothing reads its samples outside a pass: no memory behind it where they stay on the chip (attachment_usage_vk.h).
        ms_color = context.create_texture(width, height, 1u, scene_format,
                                          vk::attachment_usage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT), true,
                                          "scene target color MSAA", count);
        ms_depth = context.create_texture(width, height, 1u, depth_format_,
                                          VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                          true, "scene target depth MSAA", count);
        if (!ms_color || !ms_depth) {
            std::cerr << "[Renderer] scene target MSAA " << samples << "x allocation failed; single-sample\n";
            ms_color.reset();
            ms_depth.reset();
            samples = 1u;
        }
    }
    const auto make_framebuffer = [&](VkRenderPass pass, std::span<const VkImageView> views) {
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = pass;
        info.attachmentCount = static_cast<std::uint32_t>(views.size());
        info.pAttachments = views.data();
        info.width = width;
        info.height = height;
        info.layers = 1;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        vk::check(vkCreateFramebuffer(device, &info, nullptr, &framebuffer), "scene target framebuffer");
        const std::string what = "scene target, " + std::to_string(views.size()) + " attachments";
        vk::Context::get().note_tiles(framebuffer, what.c_str(), width, height);
        return framebuffer;
    };
    const VkImageView single[2] = {color->target_view, depth->target_view};
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    if (samples > 1u) {
        const VkImageView multi[3] = {ms_color->target_view, ms_depth->target_view, color->target_view};
        framebuffer = make_framebuffer(
            draw_layout_.pass_for(static_cast<unsigned>(std::countr_zero(samples)) | (wide ? kSceneVariantHdr : 0u), false),
            multi);
    } else {
        framebuffer = make_framebuffer(target ? draw_layout_.target_pass
                                       : wide ? draw_layout_.pass_for(kSceneVariantHdr, false)
                                              : draw_layout_.scene_pass,
                                       single);
    }
    // The new targets enter their attachment layouts before the frame's commands use them.
    enter_attachment_layouts({color.get(), ms_color.get()}, {depth.get(), ms_depth.get()});
    set.color = std::move(color);
    set.depth = std::move(depth);
    set.framebuffer = framebuffer;
    set.ms_color = std::move(ms_color);
    set.ms_depth = std::move(ms_depth);
    set.samples = samples;
    set.depth_dirty = false;
    set.turned = false;
    set.wide = wide;
    set.wide_read = false;
    set.depth_serial = ++scene_depth_serial_;
    retire_source_set(set.color_source);  // the GPU may still read the old one
    set.color_source = take_source_set();
    if (!set.borrows_depth) {
        retire_source_set(set.ms_depth_source);
    }
    set.ms_depth_source = VK_NULL_HANDLE;
    set.borrows_depth = false;
    if (samples > 1u) {
        set.ms_depth_source = take_source_set();
        const VkDescriptorImageInfo ms_info{VK_NULL_HANDLE, set.ms_depth->view, kDepthSampleLayout};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set.ms_depth_source;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        write.pImageInfo = &ms_info;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    }
    write_conversion_input(set.color_source, set.color->view);
    return true;
}

// Releases a set's targets, framebuffer and inputs once the GPU is past the commands recorded so far (a borrowed depth
// and its input stay with the set that owns them).
void RendererVk::destroy_scene_set(SceneSet& set) {
    const VkDevice device = vk::Context::get().device();
    if (set.framebuffer != VK_NULL_HANDLE) {
        const VkFramebuffer retired = set.framebuffer;
        vk::Context::get().defer([device, retired] { vkDestroyFramebuffer(device, retired, nullptr); });
        set.framebuffer = VK_NULL_HANDLE;
    }
    retire(std::move(set.color));
    retire(std::move(set.depth));
    retire(std::move(set.ms_color));
    retire(std::move(set.ms_depth));
    retire_source_set(set.color_source);
    if (!set.borrows_depth) {
        retire_source_set(set.ms_depth_source);
    }
    set.ms_depth_source = VK_NULL_HANDLE;
    set.borrows_depth = false;
    set.samples = 1u;
}

VkDescriptorSet RendererVk::take_source_set() {
    if (!target_free_sources_.empty()) {
        const VkDescriptorSet set = target_free_sources_.back();
        target_free_sources_.pop_back();
        return set;
    }
    return allocate_persistent_set(utility_set_layout_);
}

void RendererVk::retire_source_set(VkDescriptorSet& set) {
    if (set != VK_NULL_HANDLE) {
        retire_ring_.retire(frame_slot_, [this, given = set] { target_free_sources_.push_back(given); });
        set = VK_NULL_HANDLE;
    }
}

void RendererVk::enter_attachment_layouts(std::initializer_list<const vk::Texture*> colors,
                                          std::initializer_list<const vk::Texture*> depths) {
    std::vector<PendingLayout> layouts;
    for (const vk::Texture* target : colors) {
        if (target != nullptr) layouts.push_back({target->image, false});
    }
    for (const vk::Texture* target : depths) {
        if (target != nullptr) layouts.push_back({target->image, true});
    }
    record_ahead([this, layouts = std::move(layouts)](VkCommandBuffer commands) { record_attachment_layouts(commands, layouts); });
}

void RendererVk::record_ahead(std::function<void(VkCommandBuffer)> record) {
    if (uploads_open_) {
        record(frames_[frame_slot_].uploads);
    } else if (frame_setup_) {
        pending_setup_.push_back(std::move(record));
    } else {
        run_one_time(record);
    }
}

void RendererVk::record_attachment_layouts(VkCommandBuffer commands, std::span<const PendingLayout> layouts) const {
    for (const PendingLayout& layout : layouts) {
        if (layout.depth) {
            image_barrier(commands, layout.image, depth_aspects(depth_format_), VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                          VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        } else {
            image_barrier(commands, layout.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
    }
}

bool RendererVk::create_scene_targets(const FrameMap& map, unsigned samples) {
    SceneSet made;
    if (!create_scene_set(made, map, samples)) {
        return false;
    }
    if (live_->framebuffer != VK_NULL_HANDLE) {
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

unsigned RendererVk::wanted_msaa_samples() const {
    // A temporal upscaler antialiases the scene itself; under ray tracing the tracer reads the scene's single-sample
    // depth and guides, and a multisampled scene left its pictures black (C4).
    if (temporal_mode() || rt::rt_will_trace()) {
        return 1u;
    }
    return std::min(std::bit_floor(std::clamp(get_render_config().msaa_samples, 1u, 8u)), msaa_max_samples_);
}

void RendererVk::resolve_scene_depth(VkCommandBuffer commands) {
    SceneSet& set = *live_;
    if (set.samples <= 1u || !set.depth_dirty || depth_resolve_pipeline_ == VK_NULL_HANDLE) {
        return;
    }
    const GpuPassScope pass{*this, GpuPass::Resolve};
    image_barrier(commands, set.ms_depth->image, depth_aspects(depth_format_),
                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kDepthSampleLayout,
                  VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    const std::uint32_t width = live_map_->width;
    const std::uint32_t height = live_map_->height;
    // The single-sample depth target alone (depth_alone_pass_: depth cleared, stencil loaded and stored). The draw
    // writes every pixel's depth with the compare ALWAYS, so the clear never survives; the scene colour is neither loaded
    // nor stored, as the scene pass did. A wide set shares this depth target (ensure_wide_set).
    vk::Texture& depth = *set.depth;
    if (depth.framebuffer == VK_NULL_HANDLE) {
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = depth_alone_pass_;
        info.attachmentCount = 1;
        info.pAttachments = &depth.target_view;
        info.width = depth.width;
        info.height = depth.height;
        info.layers = 1;
        vk::check(vkCreateFramebuffer(vk::Context::get().device(), &info, nullptr, &depth.framebuffer), "depth framebuffer");
    }
    VkClearValue clear{};
    clear.depthStencil = {0.0f, 0u};
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = depth_alone_pass_;
    begin.framebuffer = depth.framebuffer;
    begin.renderArea = {{0, 0}, {width, height}};
    begin.clearValueCount = 1;
    begin.pClearValues = &clear;
    vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0.0f, static_cast<float>(height), static_cast<float>(width),
                              -static_cast<float>(height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {width, height}};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_resolve_pipeline_);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, utility_layout_, 0, 1, &set.ms_depth_source,
                            0, nullptr);
    vkCmdDraw(commands, 3, 1, 0, 0);
    vkCmdEndRenderPass(commands);
    image_barrier(commands, set.ms_depth->image, depth_aspects(depth_format_), kDepthSampleLayout,
                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    if (commands == commands_) {
        // Another command buffer resolves what the frame submitted before it; the frame's own draws since stay due.
        set.depth_dirty = false;
        reset_draw_bindings();
    }
}

void RendererVk::run_one_time(const std::function<void(VkCommandBuffer)>& record) {
    vk::Context& context = vk::Context::get();
    const VkDevice device = context.device();
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = utility_pool_;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    vk::check(vkAllocateCommandBuffers(device, &alloc, &commands), "vkAllocateCommandBuffers");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk::check(vkBeginCommandBuffer(commands, &begin), "vkBeginCommandBuffer");
    record(commands);
    vk::check(vkEndCommandBuffer(commands), "vkEndCommandBuffer");
    const bool done = context.wait(context.submit(commands), kGpuLostAfterNs);
    vkFreeCommandBuffers(device, utility_pool_, 1, &commands);
    if (!done) {
        throw std::runtime_error("one-time GPU work timed out or the device was lost");
    }
}

bool RendererVk::video_memory(std::uint64_t& usage, std::uint64_t& budget) const noexcept {
    return vk::Context::get().device_memory_budget(usage, budget);
}

// `[vram] breakdown`: every 600 game frames with --diagnostics memory (RenderCore's table log). The allocator's blocks and used bytes are the device-local
// heap's (images and buffers together); the images listed are each texture's allocation size. Textures of the store, the post
// chain's, ambient occlusion's and bloom's targets and the rings are in `used`, not in `accounted`, so the rest is `unlisted`.
// Upload rings in video memory (a CPU-mapped one) are counted in `rings local`.
void RendererVk::log_video_memory(const VideoMemoryOutside& outside) {
    const auto mb = [](std::uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    (void)video_memory(usage, budget);
    vk::Context::HeapStats local;
    vk::Context::HeapStats other;
    (void)vk::Context::get().heap_stats(local, other);

    const auto set_bytes = [](const SceneSet& set) {
        return allocation_bytes(set.color.get()) + allocation_bytes(set.depth.get()) + allocation_bytes(set.ms_color.get()) +
               allocation_bytes(set.ms_depth.get());
    };
    // The scene targets: the live set, the wide, output-resolution and open target pass's, and the motion, reactive and
    // effects-layer targets, the frame-generation and HDR captures.
    std::uint64_t scene = set_bytes(scene_set_) + set_bytes(wide_scene_) + set_bytes(alt_scene_);
    for (const gpu::TextureRef* texture : {&motion_.motion, &motion_.reactive, &motion_.layer_color, &motion_.layer_trans,
                                           &fg_hudless_scene_color_, &fg_hudless_display_, &fg_hudless_target_, &hdr_capture_}) {
        scene += allocation_bytes(texture->get());
    }
    std::uint64_t slots = 0u;
    for (const auto& entry : target_slots_) {
        slots += set_bytes(entry.second.set);
    }
    std::uint64_t frame_pass = 0u;
    for (const auto& entry : frame_pass_targets_) {
        frame_pass += allocation_bytes(entry.second.texture.get());
    }
    // Textures waiting out their frames (retire_ring_; buffers are not counted).
    const std::uint64_t retired_textures = retire_ring_.bytes();
    std::uint64_t ring_local = 0u;
    std::uint64_t ring_host = 0u;
    std::uint64_t chunk_local = 0u;
    std::uint64_t chunk_host = 0u;
    for (const UploadRing* ring : {&vertex_ring_, &index_ring_, &constant_ring_, &matrix_ring_}) {
        (ring->local() ? ring_local : ring_host) += ring->capacity();
        (ring->local() ? chunk_local : chunk_host) += ring->live_chunk_bytes();
    }
    const std::uint64_t accounted =
        scene + slots + frame_pass + outside.picture_bytes + retired_textures + ring_local + chunk_local + outside.mesh_local_bytes;
    std::fprintf(stderr,
                 "[vram] breakdown os-usage=%.0f budget=%.0f MB | allocator blocks=%u %.0f used=%.1f allocations=%u | "
                 "scene-targets=%.1f target-slots=%zu %.1f frame-pass=%zu %.1f pictures=%u %.1f retired=%.1f | "
                 "rings local=%.0f chunks=%.0f | accounted=%.0f unlisted=%.0f | other-heaps blocks=%u %.0f used=%.0f | "
                 "host: staging=%.0f mesh-pages=%u (empty %u) %.0f (%.0f in video memory) live %.1f slots=%u %.1f rings=%.0f chunks=%.0f "
                 "| pipelines=%llu\n",
                 mb(usage), mb(budget), local.blocks, mb(local.block_bytes), mb(local.allocation_bytes), local.allocations,
                 mb(scene), target_slots_.size(), mb(slots), frame_pass_targets_.size(), mb(frame_pass), outside.picture_count,
                 mb(outside.picture_bytes), mb(retired_textures), mb(ring_local), mb(chunk_local), mb(accounted),
                 local.allocation_bytes > accounted ? mb(local.allocation_bytes - accounted) : 0.0, other.blocks,
                 mb(other.block_bytes), mb(other.allocation_bytes), mb(outside.staging_bytes), outside.mesh_pages,
                 outside.mesh_empty_pages, mb(outside.mesh_page_bytes), mb(outside.mesh_local_bytes), mb(outside.mesh_live_bytes),
                 outside.slots,
                 mb(outside.slot_bytes), mb(ring_host), mb(chunk_host),
                 static_cast<unsigned long long>(outside.pipelines));
    // Where the blocks' unused bytes lie, by memory type (a line of its own: vram_ab.py reads the breakdown's fields).
    const std::string types = vk::Context::get().memory_type_stats();
    if (!types.empty()) {
        std::fprintf(stderr, "[vram] memory types %s\n", types.c_str());
    }
    // The driver's count of every heap (its own memory too: command buffers, pipelines, descriptor pools) and the
    // secondary command buffers' pools the frame slots keep (P-343: what grows outside the allocator).
    std::size_t record_pools = 0u;
    for (const std::vector<RecordCommands>& records : record_commands_) {
        record_pools += records.size();
    }
    std::fprintf(stderr, "[vram] driver heaps %s | command pools %zu\n", vk::Context::get().driver_heaps().c_str(), record_pools);
    // The allocator's whole map with each breakdown (read offline by vma_map.py; vram_ab.py does not read it).
    const std::string map = vk::Context::get().allocator_map();
    if (!map.empty()) {
        std::fprintf(stderr, "[vram] allocator map %s\n", map.c_str());
    }
}

// What the picture's sizes add must fit the device's budget (resolution_fit.h picture_fits, the one rule of the renderers):
// depth 4 bytes for D24S8; D32F with stencil counted at 8, as drivers pad it.
bool RendererVk::scene_fits_memory(const FrameMap& scene, const FrameMap& target, unsigned samples) const {
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    if (!vk::Context::get().device_memory_budget(usage, budget)) {
        return true;
    }
    if (const std::uint64_t asked = galaxy::extensions::vram_budget_bytes(); asked != 0u) {
        budget = asked;
    }
    const auto extent = [](const FrameMap& m) { return Extent{m.width, m.height}; };
    PictureMemory now;
    now.scene = extent(scene_extent_);
    now.target = extent(upscale_output_.empty() ? scene_extent_ : upscale_output_);
    now.output = extent(content_output_);
    now.samples = live_->samples;
    now.color_bytes = float_scene_ ? 8u : 4u;
    now.depth_bytes = depth_format_ == VK_FORMAT_D24_UNORM_S8_UINT ? 4u : 8u;
    now.temporal = temporal_ != nullptr;
    now.spatial = get_render_config().upscaler == 1u;
    now.tracer_held = static_cast<double>(g_rt_scaled_bytes.load(std::memory_order_relaxed));
    now.tracer_pixels = static_cast<double>(g_rt_scaled_pixels.load(std::memory_order_relaxed));
    PictureMemory then = now;
    then.scene = extent(scene);
    then.target = extent(target);
    then.samples = samples;
    then.temporal = temporal_mode();
    return picture_fits(now, then, usage, budget);
}

// A changed internal resolution, between frames: the GPU finishes with the old targets and every scaled copy.
void RendererVk::apply_window_size() {
    // A size or format change, between frames: its wait for the GPU is named apart from play's (gpu_drains.h).
    const gpu_drains::BetweenFrames between_frames;
    if (wide_live_ || layer2d_live_) {
        return;
    }
    // An edge drag resizes every frame: settle first, then re-create once.
    if (host_window::move_size_active.load(std::memory_order_acquire)) {
        return;
    }
    // The picture's exact size on the screen, square pixels.
    const auto aspect = galaxy::drawn_display_aspect();
    const galaxy::ContentViewport content = galaxy::fit_content_viewport(
        static_cast<int>(host_window::backbuffer_width), static_cast<int>(host_window::backbuffer_height),
        aspect ? aspect->content_aspect : galaxy::kDesignContentAspect);
    if (content.width <= 0 || content.height <= 0) {
        return;
    }
    content_output_ = FrameMap(static_cast<unsigned>(content.width), static_cast<unsigned>(content.height));
    const auto config = get_render_config();
    const SceneExtents sizes = host_window::scene_extents(config, {content_output_.width, content_output_.height},
                                                          vk::Context::get().properties().limits.maxImageDimension2D);
    const FrameMap target(sizes.target.first, sizes.target.second);
    const FrameMap wanted(sizes.scene.first, sizes.scene.second);
    const unsigned samples = wanted_msaa_samples();
    // HDR output keeps the scene's light past white: the scene's sets in RGBA16F (float_scene_), the post chain's pictures
    // with them.
    const bool float_wanted = (swapchain_.hdr || test_wide_scene()) && post_.ready();
    const bool format_changes = float_wanted != float_scene_;
    // The 3D scene's set alone in that format for a denoiser that takes light (RendererD3D12::apply_window_size).
    const bool light_wanted = !float_wanted && denoiser_takes_light() && !scene_wide(config);
    const bool light_changes = light_wanted != light_scene_;
    // Not while the output scene target holds the scene target's place (its scale is the window's).
    const bool same_scene = wanted == scene_extent_ && samples == live_->samples && !format_changes && !light_changes;
    if ((same_scene && target == upscale_output_) || !live_->color || output_scene_active_) {
        return;
    }
    // The internal resolution and the scene are taken together or not at all (RendererD3D12::apply_window_size).
    if (!scene_fits_memory(wanted, target, samples)) {
        if (galaxy::steady_ms() >= window_size_refused_ms_) {
            window_size_refused_ms_ = galaxy::steady_ms() + 10'000u;
            std::cerr << "[Renderer] " << wanted.width << "x" << wanted.height << " of " << target.width << "x" << target.height
                      << " exceeds the video-memory budget; staying at " << scene_extent_.width << "x" << scene_extent_.height
                      << " of " << upscale_output_.width << "x" << upscale_output_.height << '\n';
        }
        return;
    }
    if (same_scene) {
        // The scene keeps its size: the upscaler alone is made again (prepare_temporal_upscaler).
        if (!upscale_output_.empty()) {  // else the first one taken, the scene's own
            std::cout << "[Renderer] internal resolution of " << target.width << "x" << target.height << ", the scene still "
                      << wanted.width << "x" << wanted.height << '\n';
        }
        upscale_output_ = target;
        return;
    }
    // Frames in flight keep reading the old targets: they go with the frame slot last recorded, the new ones are made
    // beside them (P-028). A format change replaces the post chain's pipelines, which frames in flight still use: it
    // waits, as the swap chain made again with it does.
    if (format_changes) {
        wait_for_gpu_idle();
    }
    for (auto& [key, target] : frame_pass_targets_) {
        retire(std::move(target.texture));
    }
    frame_pass_targets_.clear();
    const FrameMap previous = scene_extent_;
    if (format_changes) {
        float_scene_ = float_wanted;
        // The output set and the frame shown's pictures are made again in the new format when next asked for.
        if (alt_scene_.color) {
            destroy_scene_set(alt_scene_);
            alt_scene_map_ = alt_scene_extent_ = FrameMap{};
        }
    }
    const bool light_before = std::exchange(light_scene_, light_wanted);
    if (!create_scene_targets(wanted, samples)) {
        light_scene_ = light_before;
        float_scene_ = format_changes ? !float_wanted : float_scene_;
        return;
    }
    upscale_output_ = target;
    if (format_changes) {
        post_.set_wide(float_scene_, draw_layout_.pass_for(float_scene_ ? kSceneVariantHdr : 0u, false),
                       float_scene_ ? color_pass_wide_ : color_pass_);
        post_.prepare_pipelines(scene_passes(float_scene_));
        std::cerr << "[hdr] scene " << (float_scene_ ? "float: light past white kept" : "10-bit") << '\n';
    }
    reset_draw_bindings();
    std::cout << "[Renderer] internal resolution " << previous.width << "x" << previous.height << " -> " << wanted.width
              << "x" << wanted.height;
    if (target != wanted) {
        std::cout << " of " << target.width << "x" << target.height;
    }
    std::cout << '\n';
}

void RendererVk::begin_scene_pass(const SceneClearValues* clear, const char* caller) {
    begin_scene_pass_with(0u, clear, false, caller);
}

void RendererVk::begin_scene_pass_with(unsigned aux, const SceneClearValues* clear, bool discard_color, const char* caller,
                                       unsigned clears, bool secondary) {
    if (scene_pass_open_) {
        if (scene_pass_aux_ == aux) {
            return;
        }
        end_scene_pass();
    }
    const VkCommandBuffer commands = commands_;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    // The frame's own depth (not a target's, not a motion pass's attachments).
    const bool frame_depth = aux == 0u && !target_pass_active_;
    unsigned ops = 0u;
    bool spoil_samples = false;
    if (aux != 0u) {
        begin.renderPass = draw_layout_.aux_pass_for(scene_variant(), aux, clear != nullptr);
    } else if (!frame_depth) {
        begin.renderPass = draw_layout_.pass_for(scene_variant(), clear != nullptr);
    } else {
        // The scene target's: everything cleared (a whole clear), or the depth and stencil as `clears` says, the colour
        // not loaded where the pass replaces it whole, the depth and stencil neither loaded nor stored where nothing needs
        // them (P-006).
        ops = clear != nullptr && clears == 0u ? kColorClear | kDepthClear | kStencilClear
                                               : (discard_color ? kColorDiscard : 0u) | (clear != nullptr ? clears : 0u);
        if (!scene_depth_needed_ && !secondary) {
            ops |= kDepthDropped | kDepthUnstored;
        }
        // A multisampled colour left unstored (enter_output_scene) is written whole by the list's first touch; a pass
        // that would load it reads what no store kept (spoil_samples).
        if (std::exchange(live_->samples_dead, false) && (ops & (kColorClear | kColorDiscard)) == 0u) {
            spoil_samples = note_samples_loaded(caller);
            ops |= spoil_samples ? kColorClear : 0u;
        }
        begin.renderPass = scene_render_pass(scene_variant(), ops);
    }
    begin.framebuffer = aux != 0u ? motion_framebuffer(aux) : scene_framebuffer();
    scene_pass_aux_ = aux;
    VkClearValue values[4]{};  // an aux target clears to zero
    // Loading a pass, tone mapping and AO compositing do not modify depth.
    // Native depth-writing draws and explicit clears invalidate the resolved image.
    live_->depth_dirty |= clear != nullptr && live_->samples > 1u;
    // The set's drawn part: the scene target (dynamic resolution's rectangle of it), or a target pass's smaller target
    // (E-07). Nothing is read past it.
    begin.renderArea = {{0, 0}, scene_part()};
    if (clear != nullptr) {
        std::memcpy(values[0].color.float32, clear->color.data(), sizeof(float) * 4u);
        values[1].depthStencil = {clear->reversed_depth, 0u};  // reversed-Z, as clear_scene's
        begin.clearValueCount = aux_shared(aux) ? 4u : aux != 0u ? 3u : 2u;
        begin.pClearValues = values;
    }
    if (spoil_samples) {  // store-check: magenta, which no frame of the game has as its whole colour
        values[0].color = VkClearColorValue{{1.0f, 0.0f, 1.0f, 1.0f}};
        begin.clearValueCount = std::max(begin.clearValueCount, 1u);
        begin.pClearValues = values;
    }
    // A pass is held (recorded in secondary command buffers, begun as it ends) where its depth dies later in the list, to
    // store the depth as the walk then has it, and in a list with a pass recorded in parallel, whose chunks then run inside
    // it. Not while the frame's statistics query runs without inherited queries.
    const bool stats_open = profile_frame_ && stats_queries_ != VK_NULL_HANDLE;
    pass_depth_unstored_ = (ops & kDepthUnstored) != 0u;
    pass_framebuffer_ = begin.framebuffer;
    pass_variant_ = scene_variant();
    pass_area_ = begin.renderArea;
    const bool hold_depth = frame_depth && !pass_depth_unstored_ && scene_depth_dies_;
    // And with MSAA where the list writes the colour whole first: the pass the output scene ends leaves its samples
    // unstored (P-006).
    const bool hold_samples = frame_depth && live_->samples > 1u && scene_color_fresh_ && !samples_kept_;
    if (!secondary && vk::scene_pass_held(vk::Context::get().quirks(), hold_depth || hold_samples || scene_records_parallel_) &&
        (!stats_open || vk::Context::get().inherited_queries())) {
        const VkCommandBuffer held = take_record_commands();
        if (held != VK_NULL_HANDLE) {
            VkCommandBufferInheritanceInfo& inherit = held_pass_.inherit;
            inherit = VkCommandBufferInheritanceInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
            inherit.renderPass = begin.renderPass;
            inherit.subpass = 0u;
            inherit.framebuffer = begin.framebuffer;
            if (stats_open) {
                inherit.pipelineStatistics = kStatsQueryFlags;
            }
            begin_held_commands(held);
            held_pass_.open = true;
            held_pass_.frame_depth = frame_depth;
            held_pass_.pass = begin.renderPass;
            held_pass_.framebuffer = begin.framebuffer;
            held_pass_.area = begin.renderArea;
            held_pass_.value_count = begin.clearValueCount;
            std::memcpy(held_pass_.values.data(), values, sizeof(values));
            held_pass_.caller = caller;
            held_pass_.mark = current_pass_;
            held_pass_.variant = pass_variant_;
            held_pass_.ops = ops;
        }
    }
    if (!held_pass_.open) {
        next_mark_label_ = caller;
        open_pass_mark_ = gpu_pass_mark(current_pass_, true);
        next_mark_label_ = nullptr;
        vkCmdBeginRenderPass(commands, &begin,
                             secondary ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE);
    }
    scene_pass_open_ = true;
    ++gpu_window_.passes;
    ++frame_shape_.passes;
    pass_open_entry_ = -1;
    pass_opened_cleared_ = clear != nullptr || spoil_samples;
    pass_commands_at_open_ = vk::Context::pass_commands();
    for (GpuWindow::Open& open : gpu_window_.opens) {
        if (open.count == 0u) {
            open = GpuWindow::Open{scene_pass_closed_by_, caller, clear != nullptr, 1u};
            pass_open_entry_ = static_cast<int>(&open - gpu_window_.opens.data());
            break;
        }
        if (open.cleared == (clear != nullptr) && std::strcmp(open.closed, scene_pass_closed_by_) == 0 &&
            std::strcmp(open.opened, caller) == 0) {
            ++open.count;
            pass_open_entry_ = static_cast<int>(&open - gpu_window_.opens.data());
            break;
        }
    }
    encoder_.forget_rects();
    if (secondary) {
        return;  // only secondary command buffers run in this pass: each sets its own dynamic state
    }
    // Dynamic state and bindings outlive the pass, but the renderer's own passes in between changed them (a held pass's
    // secondary command buffer inherits none).
    if (bound_.viewport_valid) {
        vkCmdSetViewport(commands_, 0, 1, &bound_.viewport);
    }
    if (bound_.scissor_valid) {
        vkCmdSetScissor(commands_, 0, 1, &bound_.scissor);
    }
}

void RendererVk::end_scene_pass(const char* caller) {
    if (!scene_pass_open_) {
        return;
    }
    // --diagnostics gpu-passes: a pass that opened without a clear and recorded no draw or clear (P-053).
    if (pass_open_entry_ >= 0 && !pass_opened_cleared_ && pass_commands_at_open_ != 0u &&
        vk::Context::pass_commands() == pass_commands_at_open_) [[unlikely]] {
        ++gpu_window_.opens[static_cast<std::size_t>(pass_open_entry_)].empty;
    }
    pass_open_entry_ = -1;
    const bool unstored = pass_depth_unstored_;
    pass_depth_unstored_ = false;
    if (held_pass_.open) {
        scene_pass_closed_by_ = caller;
        end_held_pass();
        return;
    }
    vkCmdEndRenderPass(commands_);
    scene_pass_open_ = false;
    open_pass_mark_ = kNoPassMark;
    scene_pass_closed_by_ = caller;
    if (unstored && store_check_) [[unlikely]] {
        spoil_unstored_depth(pass_framebuffer_, pass_variant_, pass_area_);
    }
    gpu_pass(current_pass_);
}

void RendererVk::spoil_unstored_depth(VkFramebuffer framebuffer, unsigned variant, const VkRect2D& area) {
    VkClearValue values[3]{};
    values[1].depthStencil = {0.37f, 0x5Au};
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = scene_render_pass(variant, kDepthClear | kStencilClear);
    begin.framebuffer = framebuffer;
    begin.renderArea = area;
    begin.clearValueCount = 2u;
    begin.pClearValues = values;
    vkCmdBeginRenderPass(commands_, &begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(commands_);
}

bool RendererVk::note_samples_loaded(const char* caller) {
    ++gpu_window_.samples_loaded;
    if (!std::exchange(samples_kept_, true)) {
        std::cerr << "[msaa-store] " << (caller != nullptr ? caller : "a pass")
                  << " loaded the multisampled colour left unstored: stored from here on\n";
    }
    return store_check_;
}

void RendererVk::begin_held_commands(VkCommandBuffer commands) {
    VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
    info.pInheritanceInfo = &held_pass_.inherit;
    vk::check(vkBeginCommandBuffer(commands, &info), "vkBeginCommandBuffer (held scene pass)");
    held_pass_.commands = commands;
    commands_ = commands;
    encoder_.attach(commands);
}

// The held pass ends: begun in the frame's command buffer (the scene target's with its depth stored only if the walk still
// needs it), its recorded commands run in order, ended. Its timestamps stand where an inline pass's would.
void RendererVk::end_held_pass() {
    vk::check(vkEndCommandBuffer(held_pass_.commands), "vkEndCommandBuffer (held scene pass)");
    held_pass_.ran.push_back(held_pass_.commands);
    const VkCommandBuffer frame = frames_[frame_slot_].commands;
    commands_ = frame;
    encoder_.attach(frame);
    scene_pass_open_ = false;
    held_pass_.open = false;
    const GpuPass at_end = current_pass_;
    next_mark_label_ = held_pass_.caller;
    (void)gpu_pass_mark(held_pass_.mark, true);
    next_mark_label_ = nullptr;
    unsigned ops = held_pass_.ops | (scene_depth_needed_ ? 0u : kDepthUnstored);
    samples_unstored_ = samples_end_ && held_pass_.frame_depth && (held_pass_.variant & kSceneVariantSamplesMask) != 0u;
    ops |= samples_unstored_ ? kColorUnstored : 0u;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = held_pass_.frame_depth ? scene_render_pass(held_pass_.variant, ops) : held_pass_.pass;
    begin.framebuffer = held_pass_.framebuffer;
    begin.renderArea = held_pass_.area;
    begin.clearValueCount = held_pass_.value_count;
    begin.pClearValues = held_pass_.value_count != 0u ? held_pass_.values.data() : nullptr;
    vkCmdBeginRenderPass(frame, &begin, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
    ++frame_shape_.held;
    vkCmdExecuteCommands(frame, static_cast<std::uint32_t>(held_pass_.ran.size()), held_pass_.ran.data());
    vkCmdEndRenderPass(frame);
    if (held_pass_.frame_depth && (ops & kDepthUnstored) != 0u && store_check_) [[unlikely]] {
        spoil_unstored_depth(held_pass_.framebuffer, held_pass_.variant, held_pass_.area);
    }
    held_pass_.commands = VK_NULL_HANDLE;
    held_pass_.ran.clear();
    open_pass_mark_ = kNoPassMark;
    current_pass_ = at_end;
    gpu_pass(current_pass_);
}

VkCommandBuffer RendererVk::take_record_commands() {
    constexpr unsigned kMaxRecordBuffers = 256u;
    std::vector<RecordCommands>& list = record_commands_[frame_slot_];
    if (record_used_[frame_slot_] >= kMaxRecordBuffers) {
        return VK_NULL_HANDLE;
    }
    const VkDevice device = vk::Context::get().device();
    while (list.size() <= record_used_[frame_slot_]) {
        RecordCommands made;
        VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool_info.queueFamilyIndex = vk::Context::get().queue_family();
        vk::check(vkCreateCommandPool(device, &pool_info, nullptr, &made.pool), "vkCreateCommandPool (held pass)");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = made.pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        allocate.commandBufferCount = 1u;
        const VkResult result = vkAllocateCommandBuffers(device, &allocate, &made.commands);
        if (result != VK_SUCCESS) {
            vkDestroyCommandPool(device, made.pool, nullptr);
            vk::check(result, "vkAllocateCommandBuffers (held pass)");
        }
        list.push_back(made);
    }
    return list[record_used_[frame_slot_]++].commands;
}

void RendererVk::set_scene_depth_needed(bool needed, bool dies) {
    if (needed && scene_pass_open_ && pass_depth_unstored_) {
        end_scene_pass("depth needed again");
    }
    scene_depth_needed_ = needed;
    scene_depth_dies_ = dies;
}

void RendererVk::clear_scene_stencil() {
    if ((depth_aspects(depth_format_) & VK_IMAGE_ASPECT_STENCIL_BIT) == 0u) {
        return;
    }
    live_->depth_dirty |= live_->samples > 1u;
    if (!target_pass_active_ && (!scene_pass_open_ || vk::Context::get().quirks().clear_with_draw)) {
        // The pass opens with the stencil cleared (P-239); open on a device whose attachment clears race with draws
        // (DeviceQuirks::clear_with_draw), it ends and opens again.
        end_scene_pass("clear_scene(stencil)");
        const SceneClearValues clear = make_scene_clear_values(0u);
        begin_scene_pass_with(0u, &clear, false, "clear_scene(stencil)", kStencilClear);
        return;
    }
    if (!scene_pass_open_) {
        begin_scene_pass_with(0u, nullptr, false, "clear_scene(stencil)");
    }
    VkClearAttachment attachment{};
    attachment.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    attachment.clearValue.depthStencil = {0.0f, 0u};
    const VkClearRect rect{{{0, 0}, scene_part()}, 0, 1};
    vkCmdClearAttachments(commands_, 1, &attachment, 1, &rect);
}

void RendererVk::reset_draw_bindings() noexcept {
    bound_ = Bound{};
    encoder_.reset();
}

void RendererVk::bind_scene() {
    const VkExtent2D part = scene_part();
    const float x = 0.0f, y = 0.0f;
    const float w = static_cast<float>(part.width);
    const float h = static_cast<float>(part.height);
    bound_.viewport = VkViewport{x, y + h, w, -h, 0.0f, 1.0f};
    bound_.viewport_valid = true;
    bound_.scissor = VkRect2D{{0, 0}, part};
    bound_.scissor_valid = true;
    if (scene_pass_open_) {
        const VkCommandBuffer commands = commands_;
        vkCmdSetViewport(commands, 0, 1, &bound_.viewport);
        vkCmdSetScissor(commands, 0, 1, &bound_.scissor);
    }
}

void RendererVk::clear_scene(std::uint32_t clear_rgba, bool color, bool depth) {
    // The drawn part (the render area of the scene pass).
    const VkRect2D rect{{0, 0}, scene_part()};
    const SceneClearValues clear = make_scene_clear_values(clear_rgba);
    live_->depth_dirty |= depth && live_->samples > 1u;
    // The colour and depth while the pass is closed: the pass begins cleared.
    if (!scene_pass_open_ && color && depth) {
        begin_scene_pass(&clear);
        return;
    }
    // The colour alone while the pass is closed (the bloom's fresh target over the scene's depth): the pass opens without
    // reading the colour the clear replaces, which a tiled GPU would load from memory. The opening's name in the [vk-gpu]
    // report says what the clear was.
    const char* kind = color ? (depth ? "clear_scene(colour+depth)" : "clear_scene(colour)") : "clear_scene(depth)";
    // The depth while the pass is closed: the pass opens with the depth and stencil cleared instead of loading what the
    // clear replaces.
    const bool open_cleared_depth = !scene_pass_open_ && depth && !target_pass_active_;
    begin_scene_pass_with(0u, open_cleared_depth ? &clear : nullptr, !scene_pass_open_ && color, kind,
                          open_cleared_depth ? kDepthClear | kStencilClear : 0u);
    const VkCommandBuffer commands = commands_;
    if (color) {
        const VkPipeline rgba = scene_utility_pipeline(SceneUtility::ClearRgba);
        if (rgba != VK_NULL_HANDLE) {
            // Drawn: vkCmdClearAttachments races with draws on this driver (DeviceQuirks::clear_with_draw).
            const VkViewport viewport{0.0f, static_cast<float>(rect.extent.height), static_cast<float>(rect.extent.width),
                                      -static_cast<float>(rect.extent.height), 0.0f, 1.0f};
            vkCmdSetViewport(commands, 0, 1, &viewport);
            vkCmdSetScissor(commands, 0, 1, &rect);
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, rgba);
            vkCmdPushConstants(commands, utility_layout_, kPushStages, 0, sizeof(float) * 4u, clear.color.data());
            vkCmdDraw(commands, 3, 1, 0, 0);
            reset_draw_bindings();
            bind_scene();
        } else {
            VkClearAttachment attachment{};
            attachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            attachment.colorAttachment = 0;
            std::memcpy(attachment.clearValue.color.float32, clear.color.data(), sizeof(float) * 4u);
            const VkClearRect clear_rect{rect, 0, 1};
            vkCmdClearAttachments(commands, 1, &attachment, 1, &clear_rect);
        }
    }
    if (depth && !open_cleared_depth) {
        clear_depth_in_pass(clear.reversed_depth, rect);
    }
}

VkDescriptorSet RendererVk::allocate_frame_set(VkDescriptorSetLayout layout) {
    Frame& frame = *frame_;
    const VkDevice device = vk::Context::get().device();
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = frame.overflow_used == 0u ? frame.descriptors : frame.overflow_descriptors[frame.overflow_used - 1u];
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkResult result = vkAllocateDescriptorSets(device, &info, &set);
    while (result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL) {
        // A frame with more distinct tables than the pool holds: the slot's next kept pool, or a new one (twice the last's
        // sets) when it has taken them all; a new pool that cannot hold one set is a real failure (checked below).
        const bool made = frame.overflow_used == frame.overflow_descriptors.size();
        if (made) {
            frame.overflow_sets = frame.overflow_sets == 0u ? vk_detail::kFrameSets
                                  : frame.overflow_sets <= vk_detail::kMaxOverflowSets / 2u ? frame.overflow_sets * 2u
                                                                                            : vk_detail::kMaxOverflowSets;
            frame.overflow_descriptors.push_back(
                vk_detail::create_pool(device, frame.overflow_sets, vk_detail::frame_pool(!bindless_, frame.overflow_sets)));
        }
        info.descriptorPool = frame.overflow_descriptors[frame.overflow_used++];
        result = vkAllocateDescriptorSets(device, &info, &set);
        if (made) {
            break;
        }
    }
    vk::check(result, "vkAllocateDescriptorSets");
    return set;
}

FrameMap RendererVk::output_frame_for_window() const {
    if (display_ != nullptr) {
        return content_output_;  // the output's fitted size (make_display_scene)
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

// The scene target and the output scene target trade places: targets, scale and their copy sources.
void RendererVk::swap_scene_sets() {
    end_scene_pass();
    std::swap(*live_, alt_scene_);
    std::swap(*live_map_, alt_scene_map_);
    std::swap(*live_extent_, alt_scene_extent_);
    output_scene_active_ = !output_scene_active_;
    reset_draw_bindings();
}

void RendererVk::name_target_attachments(TargetSlot& slot) {
    end_scene_pass();
    slot.extent = slot.map;
    live_ = &slot.set;
    live_map_ = &slot.map;
    live_extent_ = &slot.extent;
    target_pass_active_ = true;
    reset_draw_bindings();
}

void RendererVk::name_scene_attachments() {
    end_scene_pass();
    live_ = &scene_set_;
    live_map_ = &scene_set_map_;
    live_extent_ = &scene_set_extent_;
    target_pass_active_ = false;
    reset_draw_bindings();
}

bool RendererVk::begin_target_pass(std::uint64_t key, std::uint32_t width, std::uint32_t height) {
    if (target_pass_active_ || width == 0u || height == 0u) {
        return false;
    }
    take_spare_target_slot(target_slots_, key, FrameMap(width, height), [](const TargetSlot& spare) { return spare.map; });
    TargetSlot& slot = target_slots_[key];
    const FrameMap map(width, height);
    // The test hook NEBULA_EXT_REMAKE_TARGETS makes it again at the same size, as a size change does (P-028).
    const bool kept = slot.set.color && slot.map == map && (galaxy::extensions::flags() & NEBULA_EXT_REMAKE_TARGETS) == 0u;
    if (!kept) {
        if (slot.set.color || slot.set.depth) {
            destroy_scene_set(slot.set);
        }
        // A new set enters its attachment layouts (create_scene_set); the pass's first clear (RenderCore) fills it.
        if (!create_scene_set(slot.set, map, 1u, kFrameUnits, kFrameUnits, true)) {
            target_slots_.erase(key);
            return false;
        }
        slot.set.color->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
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
    if (live_->color->layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
        // Sampled since its last pass: drawn into again, after those reads.
        image_barrier(commands_, live_->color->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        live_->color->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    bind_scene();
    return true;
}

void RendererVk::end_target_pass(std::uint8_t channels, TextureStore& textures) {
    if (!target_pass_active_) {
        return;
    }
    name_scene_attachments();
    if (frame_pass_color_key_ != 0u || frame_pass_depth_key_ != 0u) {
        close_frame_for_pass(textures);
    }
    // The picture is sampled until the key's next pass.
    TargetSlot& slot = target_slots_[target_key_];
    vk::Texture& picture = *slot.set.color;
    image_barrier(commands_, picture.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    picture.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    (void)publish_picture(target_key_, slot.width, slot.height, slot.set.color, channels, textures);
    bind_scene();
}

// A slot's targets and colour input go with the open frame's slot (destroy_scene_set).
void RendererVk::retire_target_slot(TargetSlot& slot) {
    destroy_scene_set(slot.set);
}

// The keys target_sweep_ lets go give back their render resources (their pictures stay).
void RendererVk::sweep_target_slots(bool swept) {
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

bool RendererVk::target_picture(std::uint64_t key, TextureHandle& out) const {
    if (pictures_.empty()) {
        return false;
    }
    const auto it = pictures_.find(key);
    if (it == pictures_.end()) {
        return false;
    }
    out = TextureHandle{};
    out.resource = gpu::raw(it->second.viewed);
    out.srv_index = it->second.view;
    out.width = static_cast<std::uint32_t>(it->second.viewed->width);
    out.height = static_cast<std::uint32_t>(it->second.viewed->height);
    out.mip_levels = 1u;
    return true;
}

bool RendererVk::publish_picture(std::uint64_t key, std::uint32_t width, std::uint32_t height, gpu::TextureRef texture,
                                 std::uint8_t channels, TextureStore& textures) {
    const VkDevice device = vk::Context::get().device();
    Picture& picture = pictures_[key];
    if (picture.view != ~0u && picture.viewed == texture && picture.channels == channels && picture.width == width &&
        picture.height == height) {
        return false;
    }
    if (picture.view != ~0u) {
        textures.retire_view(picture.view, std::move(picture.viewed));
    }
    picture.view = textures.allocate_view();
    picture.viewed = std::move(texture);
    picture.width = width;
    picture.height = height;
    picture.channels = channels;
    const std::array<std::uint8_t, 4> swizzle = target_channel_swizzle(channels);
    if (picture.sampled != VK_NULL_HANDLE) {
        const VkImageView old = picture.sampled;
        vk::Context::get().defer([device, old] { vkDestroyImageView(device, old, nullptr); });
        picture.sampled = VK_NULL_HANDLE;
    }
    if (swizzle != std::array<std::uint8_t, 4>{0, 1, 2, 3}) {
        static constexpr VkComponentSwizzle kChannel[5] = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G,
                                                         VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A,
                                                         VK_COMPONENT_SWIZZLE_ONE};
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = picture.viewed->image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = picture.viewed->format;
        info.components = {kChannel[swizzle[0]], kChannel[swizzle[1]], kChannel[swizzle[2]], kChannel[swizzle[3]]};
        info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
        vk::check(vkCreateImageView(device, &info, nullptr, &picture.sampled), "vkCreateImageView (picture channels)");
    }
    textures.backend().write_view(picture.view, picture.sampled != VK_NULL_HANDLE ? picture.sampled
                                                                                 : picture.viewed->view);
    return true;
}

// svc.xr: the eye's image is the picture's size; the runtime scales it to the headset through the eye's field of view. The
// picture is blitted to RGBA8 and its bytes copied into the runtime's image: a blit into an sRGB image would encode the
// already encoded colour once more.
void RendererVk::xr_eye(std::uint64_t key, std::uint32_t eye, std::uint32_t serial) {
    const auto found = pictures_.find(key);
    if (found == pictures_.end() || !found->second.viewed) {
        return;
    }
    vk::Texture& source = *found->second.viewed;
    vk::Context& context = vk::Context::get();
    galaxy::xr::Graphics graphics;
    graphics.api = galaxy::xr::Api::Vulkan;
    graphics.vk_instance = context.instance();
    graphics.vk_physical_device = context.physical_device();
    graphics.vk_device = context.device();
    graphics.vk_queue_family = context.queue_family();
    graphics.finish = [](void* self) {
        auto* const renderer = static_cast<RendererVk*>(self);
        renderer->wait_for_fence_value(renderer->last_submitted_);
    };
    graphics.renderer = this;
    const VkImage image = (VkImage)galaxy::xr::eye_image(graphics, eye, serial, source.width, source.height);
    if (image == VK_NULL_HANDLE) {
        return;
    }
    end_scene_pass();
    if (!xr_image_ || xr_image_->width != source.width || xr_image_->height != source.height) {
        xr_image_ = context.create_texture(source.width, source.height, 1u, VK_FORMAT_R8G8B8A8_UNORM,
                                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                               VK_IMAGE_USAGE_SAMPLED_BIT,
                                           false, "xr eye");
        if (!xr_image_) {
            return;
        }
    }
    const auto change = [&](VkImage which, VkImageLayout from, VkImageLayout to) {
        vk::image_barrier(commands_, which, VK_IMAGE_ASPECT_COLOR_BIT, from, to, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    };
    const VkImageLayout held = source.layout;
    change(source.image, held, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    change(xr_image_->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkOffset3D corner{static_cast<std::int32_t>(source.width), static_cast<std::int32_t>(source.height), 1};
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
    blit.srcOffsets[1] = corner;
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[1] = corner;
    vkCmdBlitImage(commands_, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, xr_image_->image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &blit, VK_FILTER_NEAREST);
    change(xr_image_->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    change(image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy copy{};
    copy.srcSubresource = blit.srcSubresource;
    copy.dstSubresource = blit.srcSubresource;
    copy.extent = {source.width, source.height, 1u};
    vkCmdCopyImage(commands_, xr_image_->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
    change(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    change(source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, held);
    reset_draw_bindings();
}

bool RendererVk::publish_frame_pass(const FramePassRequest& params, gpu::TextureRef texture, TextureStore& textures) {
    const FrameExtent size = frame_pass_extent(*live_extent_);
    return publish_picture(params.key, size.width, size.height, std::move(texture), frame_copy_channels(params.channels),
                           textures);
}

namespace {

// The temporal upscaler that runs here for the configured one, 0 none: as Direct3D 12's, DLSS or XeSS that cannot run on this
// device with what is installed gives way to FSR 3.1 at the same render scale (render_config.h temporal_upscaler_run).
unsigned temporal_upscaler_here(unsigned upscaler) {
    const vk::Context& context = vk::Context::get();
    if (upscaler == 5u) {
        return context.independent_blend() ? 5u : 0u;  // SGSR 2's motion pass blends the scene colour apart from the motion target
    }
#if defined(_WIN32)
    const bool dlss = streamline::dlss_supported();
#else
    const bool dlss = false;
#endif
    return temporal_upscaler_run(upscaler, fsr3_available() && context.temporal_upscaling(), dlss, context.xess_upscaling());
}

}  // namespace

bool RendererVk::temporal_mode() const {
    // An output's picture (svc.display) has no temporal upscaler.
    return display_ == nullptr && temporal_upscaler_here(get_render_config().upscaler) != 0u;
}

// The settings ask for DLSS Ray Reconstruction when DLSS upscales and the denoiser is DLSS or Auto (Auto: it, where it
// runs), or when the denoiser is DLSS whatever the upscaler.
const char* RendererVk::rt_denoiser_refusal() const {
#if defined(NEBULA_RT_HOST) && defined(_WIN32)
    const RenderConfig cfg = get_render_config();
    const bool asked =
        cfg.ray_tracing_denoiser == RenderConfig::kRtDenoiserDlss || (cfg.upscaler == 3u && cfg.ray_tracing_denoiser_allows_rr());
    if (!asked || !rt::rt_active()) {
        return nullptr;
    }
    if (cfg.upscaler != 3u) {
        return "it runs with DLSS upscaling, and another upscaler is chosen";
    }
    if (!streamline::dlss_supported()) {
        return "DLSS does not run here (the [streamline] lines say why)";
    }
    if (!streamline::dlss_rr_supported()) {
        return "not installed (sl.dlss_d.dll, nvngx_dlssd.dll), or this adapter does not run it";
    }
    if (!true) {
        return "DLSS upscaling is not running yet";
    }
    return nullptr;
#else
    return nullptr;
#endif
}

bool RendererVk::denoiser_takes_light() const { return rt::rt_active() && rt_denoiser_ahead(); }

bool RendererVk::rt_denoiser_ahead() const {
#if defined(NEBULA_RT_HOST) && defined(_WIN32)
    const RenderConfig cfg = get_render_config();
    return cfg.upscaler == 3u && streamline::dlss_supported() && streamline::dlss_rr_supported() && cfg.ray_tracing_denoiser_allows_rr();
#else
    return false;
#endif
}

bool RendererVk::motion_pass_only() const {
    return get_render_config().upscaler == 5u;
}

bool RendererVk::temporal_targets_shared() const {
    return draw_layout_.aux_passes[0][vk::RenderLayout::aux_pass_index(kAuxSharedMotion)] != VK_NULL_HANDLE &&
           !motion_pass_only() && !rt::rt_will_trace() && !rt::rt_active();
}

void RendererVk::prepare_temporal_upscaler() {
    // The context's largest render size: the scene targets' (dynamic resolution's steps are within it).
    const FrameMap render_map = scene_extent_;
    const FrameMap output_map = upscale_output_;
    if (!temporal_mode() || output_map.empty() || render_map.width > output_map.width) {
        // Frames in flight may still read the old context: it goes with this frame's slot.
        retire_upscaler();
        drop_pending_upscaler();
        temporal_render_w_ = temporal_render_h_ = 0u;
        temporal_output_w_ = temporal_output_h_ = 0u;
        temporal_history_valid_ = false;
        return;
    }
    const unsigned rw = render_map.width;
    const unsigned rh = render_map.height;
    const unsigned ow = output_map.width;
    const unsigned oh = output_map.height;
    const RenderConfig cfg = get_render_config();
    const unsigned kind = temporal_upscaler_here(cfg.upscaler);
    const unsigned quality = std::min(cfg.temporal_quality, 5u);
    // DLSS as Ray Reconstruction while the tracer runs, where it is installed and supported (it falls back to DLSS alone for a frame
    // the tracer left no guides for).
    const bool rr = denoiser_takes_light();
    // A failed creation is not retried until its sizes or mode change.
    const bool wide = float_scene_;
    if (rw == temporal_render_w_ && rh == temporal_render_h_ && ow == temporal_output_w_ && oh == temporal_output_h_ &&
        kind == temporal_kind_ && wide == temporal_wide_ &&
        (kind < 3u || (quality == temporal_quality_ && rr == temporal_rr_))) {
        if (temporal_pending_.valid() &&
            temporal_pending_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            temporal_ = temporal_pending_.get();
            temporal_history_valid_ = false;
            if (temporal_) {
                std::cout << "[Renderer] " << temporal_->name() << " " << rw << "x" << rh << " -> " << ow << "x" << oh << "\n";
            } else if (kind != 5u) {
                // The game goes on: the scene is drawn at the render size and shown without the upscaler (the reason is the
                // line the upscaler printed when it gave up).
                std::cout << "[Renderer] the temporal upscaler could not be made on this device: the game goes on without it\n";
            }
        }
        return;
    }
    retire_upscaler();
    drop_pending_upscaler();
    temporal_history_valid_ = false;
    temporal_render_w_ = rw;
    temporal_render_h_ = rh;
    temporal_output_w_ = ow;
    temporal_output_h_ = oh;
    temporal_kind_ = kind;
    temporal_quality_ = quality;
    temporal_rr_ = rr;
    temporal_wide_ = wide;
    if (kind != cfg.upscaler) {
        std::cout << "[upscaler] " << temporal_upscaler_name(cfg.upscaler)
                  << " was chosen and cannot run here (its files are not installed, or not for this graphics card): "
                  << temporal_upscaler_name(kind) << " runs instead at the same render size, " << rw << "x" << rh << " -> " << ow
                  << "x" << oh << "\n";
    }
#if defined(_WIN32)
    if (kind == 3u) {
        temporal_ = vk::streamline_vk::create_dlss_upscaler(rw, rh, ow, oh, quality, rr, wide);
        if (temporal_) {
            std::cout << "[Renderer] " << temporal_->name() << " " << rw << "x" << rh << " -> " << ow << "x" << oh << "\n";
        }
        return;
    }
#endif
    const vk::Context& context = vk::Context::get();
    // Until it is ready the scene renders at the render scale without the upscale. SGSR 2 (two pipelines, three images, its
    // own samplers and pool; P-057) is made there too: nothing it makes is shared with the render thread but the pipeline
    // cache, which Vulkan synchronizes.
    temporal_pending_ = std::async(std::launch::async, [instance = context.instance(), device = context.device(),
                                                        physical = context.physical_device(), rw, rh, ow, oh, kind, quality,
                                                        wide]() -> std::unique_ptr<vk::TemporalUpscaler> {
        if (kind == 5u) {
            return vk::create_sgsr2_upscaler(rw, rh, ow, oh, wide ? VK_FORMAT_R16G16B16A16_SFLOAT : vk::kSceneColorFormat);
        }
        return kind == 4u ? vk::create_xess_upscaler(instance, physical, device, ow, oh, quality, wide)
                          : vk::create_fsr3_upscaler(device, physical, rw, rh, ow, oh, wide);
    });
}

void RendererVk::report_upscaler() {
    const RenderConfig cfg = get_render_config();
    const bool sized = !upscale_output_.empty();
    upscaler_report_.frame(cfg.upscaler, temporal_upscaler_here(cfg.upscaler), temporal_ != nullptr, temporal_pending_.valid() || !sized,
                           !sized || scene_extent_.width <= upscale_output_.width);
    if (!rt::rt_active()) {
        scene_denoised_ = false;
        upscaler_report_.denoiser(TracedDenoiser::None, TracedDenoiser::None, UpscalerReason::None);
        return;
    }
    const bool refused = rt_denoiser_refusal() != nullptr;
    const TracedDenoiser wanted = refused || denoiser_takes_light() ? TracedDenoiser::RayReconstruction : TracedDenoiser::Own;
    const bool seen = upscaler_status().state == UpscalerState::Running;
    const TracedDenoiser ran = !seen && !refused ? TracedDenoiser::None : scene_denoised_ ? TracedDenoiser::RayReconstruction : TracedDenoiser::Own;
    upscaler_report_.denoiser(ran, wanted, refused ? UpscalerReason::NotHere : UpscalerReason::None);
}

// Every kind goes to the retire ring: DLSS's contexts each have their own viewport (P-049, P-057), so freeing an old
// one's resources leaves its replacement's alone, and no frame waits for the GPU.
void RendererVk::retire_upscaler() {
    if (!temporal_) {
        return;
    }
    retire_ring_.retire(frame_slot_, std::move(temporal_));
}

void RendererVk::drop_pending_upscaler() {
    if (!temporal_pending_.valid()) {
        return;
    }
    auto pending = std::make_shared<std::future<std::unique_ptr<vk::TemporalUpscaler>>>(std::move(temporal_pending_));
    release_later([pending] {
        try {
            (void)pending->get();  // made for sizes no longer wanted: destroyed here, never used
        } catch (...) {
        }
    });
}

bool RendererVk::scene_temporal_begin(float& jitter_x, float& jitter_y) {
    jitter_x = 0.0f;
    jitter_y = 0.0f;
    scene_temporal_ = false;
    scene_motion_ = false;
    if (display_ != nullptr) {
        return false;  // the main screen's history stays
    }
    const unsigned rw = live_map_->width;
    const unsigned ow = temporal_output_w_;
    // The context is replaced only by begin_frame (prepare_temporal_upscaler).
    if (!temporal_ || !temporal_mode() || output_scene_active_ || target_pass_active_ ||
        live_extent_->width != temporal_render_w_ || live_extent_->height != temporal_render_h_ || rw > temporal_render_w_ ||
        live_map_->height > temporal_render_h_) {
        temporal_history_valid_ = false;
        return false;
    }
    const unsigned phases = std::max(temporal_->jitter_phase_count(rw, ow), 1u);
    temporal_->jitter_offset(temporal_frame_ % phases, phases, jitter_x, jitter_y);
    scene_jitter_index_ = static_cast<unsigned>(temporal_frame_ % phases);
    scene_jitter_phases_ = phases;
    ++temporal_frame_;
    scene_jitter_[0] = jitter_x;
    scene_jitter_[1] = jitter_y;
    scene_temporal_ = true;
    scene_motion_ = true;
    return true;
}

void RendererVk::destroy_motion_framebuffers() {
    const VkDevice device = vk::Context::get().device();
    for (VkFramebuffer& framebuffer : motion_.framebuffers) {
        if (framebuffer != VK_NULL_HANDLE) {
            const VkFramebuffer retired = framebuffer;
            vk::Context::get().defer([device, retired] { vkDestroyFramebuffer(device, retired, nullptr); });
            framebuffer = VK_NULL_HANDLE;
        }
    }
    motion_.framebuffer_color = VK_NULL_HANDLE;
    motion_.framebuffer_depth = VK_NULL_HANDLE;
}

void RendererVk::trim_idle_effect_targets() {
    if (frame_generation_running()) {
        fg_hudless_used_step_ = idle_clock();
    }
    if (idle_since(fg_hudless_used_step_)) {
        retire(std::move(fg_hudless_scene_color_));
        retire(std::move(fg_hudless_display_));
        retire(std::move(fg_hudless_target_));
        fg_hudless_scene_ = fg_hudless_taken_ = fg_hudless_ready_ = false;
    }
    if (upscaled_ && idle_since(upscaled_used_step_)) {
        retire(std::move(upscaled_));
    }
    if (hdr_capture_ && idle_since(hdr_capture_used_step_)) {
        retire(std::move(hdr_capture_));
    }
    if (motion_.motion && !layer_window_ && idle_since(motion_used_step_)) {
        destroy_motion_framebuffers();
        retire(std::move(motion_.motion));
        retire(std::move(motion_.reactive));
        retire(std::move(motion_.layer_color));
        retire(std::move(motion_.layer_trans));
        reactive_scene_ = false;
        motion_.map = FrameMap{};
        retire_vis_targets();
    }
    // The tracer stopped: its visibility targets go (a scene draws none until it runs again).
    if (motion_.vis && !rt::rt_active() && !rt::rt_warming() && !vis_scene_) {
        retire_vis_targets();
    }
    // The output set and the wide set are the live scene target while a swap holds them; between scenes they are idle
    // sets of their own.
    if (alt_scene_.color && !output_scene_active_ && !wide_live_ && idle_since(output_scene_used_step_)) {
        destroy_scene_set(alt_scene_);
        alt_scene_map_ = alt_scene_extent_ = FrameMap{};
    }
    if (wide_scene_.color && !wide_live_ && !output_scene_active_ && !target_pass_active_ &&
        idle_since(wide_scene_used_step_)) {
        destroy_scene_set(wide_scene_);
    }
    if (layer2d_set_.color && !layer2d_live_ && !output_scene_active_ && !target_pass_active_ &&
        idle_since(layer2d_used_step_)) {
        destroy_scene_set(layer2d_set_);
        retire(std::move(layer2d_base_));
    }
}

bool RendererVk::ensure_motion_targets() {
    motion_used_frame_ = frame_index_;  // mod post: motion drawn this frame
    motion_used_step_ = idle_clock();
    if (motion_.motion && motion_.map == *live_extent_) {
        return true;
    }
    destroy_motion_framebuffers();
    retire(std::move(motion_.motion));
    retire(std::move(motion_.reactive));
    retire(std::move(motion_.layer_color));
    retire(std::move(motion_.layer_trans));
    layer_window_ = false;
    reactive_scene_ = false;
    motion_.map = FrameMap{};
    vk::Context& context = vk::Context::get();
    const std::uint32_t width = live_->color->width;
    const std::uint32_t height = live_->color->height;
    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    gpu::TextureRef motion = context.create_texture(width, height, 1u, VK_FORMAT_R16G16_SFLOAT, usage, true, "motion vectors");
    // A device that traces writes the mask from the tracer's reactive pass too (rt_reactive_begin): a storage image where
    // the format allows it.
    VkFormatProperties mask{};
    vkGetPhysicalDeviceFormatProperties(context.physical_device(), vk::kReactiveFormat, &mask);
    reactive_storable_ = context.rt_caps().enabled && (mask.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0u;
    gpu::TextureRef reactive = context.create_texture(width, height, 1u, vk::kReactiveFormat,
                                                      usage | (reactive_storable_ ? VK_IMAGE_USAGE_STORAGE_BIT : 0u), true, "reactive mask");
    if (!motion || !reactive) {
        std::cerr << "[Renderer] motion targets " << width << 'x' << height << " allocation failed\n";
        return false;
    }
    // The effects layer's two targets, at the scene target's size and, as the Direct3D 12 renderer's, in its own encoding;
    // without them the scene runs as before (begin_layer_window does nothing).
    gpu::TextureRef layer_color, layer_trans;
    if (layer_targets_ok_) {
        layer_color = context.create_texture(width, height, 1u, vk::kLayerFormat, usage, true, "effects layer colour");
        layer_trans = context.create_texture(width, height, 1u, vk::kLayerFormat, usage, true, "effects layer transmittance");
        if (!layer_color || !layer_trans) {
            std::cerr << "[Renderer] effects layer targets " << width << 'x' << height << " allocation failed\n";
            layer_color.reset();
            layer_trans.reset();
        }
    }
    const std::array<VkImage, 2> motion_images{motion->image, reactive->image};
    const std::array<VkImage, 2> layer_images{layer_color ? layer_color->image : VK_NULL_HANDLE,
                                              layer_trans ? layer_trans->image : VK_NULL_HANDLE};
    record_ahead([motion_images, layer_images](VkCommandBuffer commands) {
        for (const VkImage image : motion_images) {
            image_barrier(commands, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
        // The layer targets start as an empty layer (nothing added, everything let through), as clear_layer_targets leaves them,
        // so a read before the first layer window sees that and not undefined contents.
        const VkClearColorValue nothing{};
        VkClearColorValue through{};
        for (float& channel : through.float32) {
            channel = 1.0f;
        }
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
        for (unsigned index = 0u; index < 2u; ++index) {
            if (layer_images[index] == VK_NULL_HANDLE) {
                continue;
            }
            image_barrier(commands, layer_images[index], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                          VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            vkCmdClearColorImage(commands, layer_images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, index == 0u ? &nothing : &through,
                                 1u, &range);
            image_barrier(commands, layer_images[index], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
    });
    motion_.motion = std::move(motion);
    motion_.reactive = std::move(reactive);
    motion_.layer_color = std::move(layer_color);
    motion_.layer_trans = std::move(layer_trans);
    motion_.map = *live_extent_;
    return true;
}

VkFramebuffer RendererVk::motion_framebuffer(unsigned aux) {
    const VkImageView color = live_->color->target_view;
    const VkImageView depth = live_->depth->target_view;
    if (motion_.framebuffer_color != color || motion_.framebuffer_depth != depth) {
        destroy_motion_framebuffers();
        motion_.framebuffer_color = color;
        motion_.framebuffer_depth = depth;
    }
    VkFramebuffer& framebuffer = motion_.framebuffers[vk::RenderLayout::aux_pass_index(aux)];
    if (framebuffer == VK_NULL_HANDLE) {
        // Aux 3: the reactive mask, then the effects layer's colour and transmittance (attachments 2, 3 and 4). Aux 5 and
        // 6: the motion, then the visibility word (attachment 3); aux 7: the first interface's depth in the scene depth's
        // place and its word at attachment 3. Aux 8 to 10: the motion, then the reactive mask (attachment 3).
        const bool vis = aux_vis(aux) || aux == kAuxFirstInterface;
        const bool water = aux == kAuxFirstInterface;
        const bool shared = aux_shared(aux);
        const VkImageView views[5] = {color, water ? motion_.water_depth->target_view : depth,
                                      aux == 1u || vis || shared ? motion_.motion->target_view : motion_.reactive->target_view,
                                      aux == 3u ? motion_.layer_color->target_view
                                      : shared  ? motion_.reactive->target_view
                                      : vis     ? (water ? motion_.water_vis->target_view : motion_.vis->target_view)
                                                : VK_NULL_HANDLE,
                                      aux == 3u ? motion_.layer_trans->target_view : VK_NULL_HANDLE};
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = draw_layout_.aux_pass_for(scene_variant(), aux);
        info.attachmentCount = aux == 3u ? 5u : vis || shared ? 4u : 3u;
        info.pAttachments = views;
        info.width = live_->color->width;
        info.height = live_->color->height;
        info.layers = 1;
        vk::check(vkCreateFramebuffer(vk::Context::get().device(), &info, nullptr, &framebuffer), "temporal scene framebuffer");
    }
    return framebuffer;
}

bool RendererVk::begin_motion_scene() {
    if (display_ != nullptr) {
        return false;  // no temporal pass and no tracer: nothing of the main screen's motion targets is touched
    }
    const bool cleared = std::exchange(motion_cleared_, false);
    reactive_scene_ = false;
    layer_window_ = false;
    vis_scene_ = false;
    water_vis_drawn_ = false;
    // The tracer reads the raster's visibility buffer, drawn in the motion pass: while it runs on a device that draws it
    // the scene has one, with a temporal upscaler or without (the motion target then drawn for the tracer alone).
    const bool vis = rt::rt_active() && draw_layout_.vis_passes && live_->samples <= 1u;
    if (rt::rt_warming() && draw_layout_.vis_passes && live_->samples <= 1u) {
        // The tracer starts soon: what its first frame draws into is made in the frames before, one part a frame.
        const bool motion_made = motion_.motion && motion_.map == *live_extent_;
        if (ensure_motion_targets() && motion_made) {
            (void)ensure_vis_targets();
        }
    }
    if ((!scene_motion_ && !vis) || !ensure_motion_targets()) {
        return false;
    }
    if (!cleared) {
        clear_motion_targets();
    }
    reactive_scene_ = !motion_pass_only();
    if (vis && ensure_vis_targets()) {
        end_scene_pass("begin_motion_scene");
        clear_vis_target(*motion_.vis, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        vis_scene_ = true;
    }
    return true;
}

bool RendererVk::ensure_vis_targets() {
    if (motion_.vis && motion_.water_vis && motion_.water_depth && motion_.vis_map == *live_extent_) {
        return true;
    }
    retire_vis_targets();
    vk::Context& context = vk::Context::get();
    const std::uint32_t width = live_->color->width;
    const std::uint32_t height = live_->color->height;
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    gpu::TextureRef vis = context.create_texture(width, height, 1u, vk::kVisFormatVk, usage, true, "visibility buffer");
    gpu::TextureRef water_vis =
        context.create_texture(width, height, 1u, vk::kVisFormatVk, usage, true, "visibility buffer: the clear layer's first interface");
    gpu::TextureRef water_depth =
        context.create_texture(width, height, 1u, vk::kWaterDepthFormatVk,
                               VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, true,
                               "visibility buffer: the first interface's depth");
    if (!vis || !water_vis || !water_depth) {
        std::cerr << "[Renderer] visibility targets " << width << 'x' << height << " allocation failed\n";
        return false;
    }
    const std::array<VkImage, 2> words{vis->image, water_vis->image};
    const VkImage depth = water_depth->image;
    record_ahead([words, depth](VkCommandBuffer commands) {
        for (const VkImage image : words) {
            image_barrier(commands, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
        image_barrier(commands, depth, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    });
    // The framebuffers of aux 5 and 7 name the new views.
    destroy_motion_framebuffers();
    motion_.vis = std::move(vis);
    motion_.water_vis = std::move(water_vis);
    motion_.water_depth = std::move(water_depth);
    motion_.vis_map = *live_extent_;
    return true;
}

void RendererVk::retire_vis_targets() {
    if (motion_.vis || motion_.water_vis || motion_.water_depth) {
        destroy_motion_framebuffers();
    }
    retire(std::move(motion_.vis));
    retire(std::move(motion_.water_vis));
    retire(std::move(motion_.water_depth));
    motion_.vis_map = FrameMap{};
    vis_scene_ = false;
    water_vis_drawn_ = false;
}

// (0, kVisNoPrimitive) outside a pass, the target left as a colour attachment.
void RendererVk::clear_vis_target(const vk::Texture& target, VkImageLayout from) {
    VkClearColorValue none{};
    none.uint32[1] = 0xFFFFFFFFu;
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    image_barrier(commands_, target.image, VK_IMAGE_ASPECT_COLOR_BIT, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_CLEAR_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdClearColorImage(commands_, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &none, 1u, &range);
    image_barrier(commands_, target.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

bool RendererVk::rt_water_vis_begin() {
    if (!vis_scene_ || !motion_.water_vis || !motion_.water_depth) {
        return false;
    }
    end_scene_pass("rt_water_vis_begin");
    clear_vis_target(*motion_.water_vis, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    // Reversed depth: 0 the farthest.
    const VkClearDepthStencilValue farthest{0.0f, 0u};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 1u, 0u, 1u};
    image_barrier(commands_, motion_.water_depth->image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdClearDepthStencilImage(commands_, motion_.water_depth->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &farthest, 1u, &range);
    image_barrier(commands_, motion_.water_depth->image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    water_vis_drawn_ = true;
    return true;
}

void RendererVk::rt_water_vis_end() {
    end_scene_pass("rt_water_vis_end");  // the scene's pass begins again at the next draw
}

bool RendererVk::rt_vis_begin(rt::TextureView& vis, rt::TextureView& water_vis) {
    vis = {};
    water_vis = {};
    if (!vis_scene_ || !motion_.vis) {
        return false;
    }
    end_scene_pass("rt_vis_begin");
    for (const vk::Texture* target : {motion_.vis.get(), water_vis_drawn_ ? motion_.water_vis.get() : nullptr}) {
        if (target == nullptr) {
            continue;
        }
        image_barrier(commands_, target->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    vis = {motion_.vis->view, static_cast<std::uint32_t>(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)};
    if (water_vis_drawn_) {
        water_vis = {motion_.water_vis->view, static_cast<std::uint32_t>(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)};
    }
    return true;
}

void RendererVk::rt_vis_end() {
    if (!vis_scene_ || !motion_.vis) {
        return;
    }
    for (const vk::Texture* target : {motion_.vis.get(), water_vis_drawn_ ? motion_.water_vis.get() : nullptr}) {
        if (target == nullptr) {
            continue;
        }
        image_barrier(commands_, target->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    }
}

// The layer opens when a scene writes the reactive mask and both targets exist: it is cleared (nothing added, everything
// let through) and the scene's blended draws that never read the scene write it too until the next scene.
void RendererVk::begin_layer_window() {
    if (!reactive_scene_ || layer_window_ || !motion_.layer_color || !motion_.layer_trans ||
        draw_layout_.aux_pass_for(scene_variant(), 3u) == VK_NULL_HANDLE) {
        return;
    }
    clear_layer_targets();
    layer_window_ = true;
}

void RendererVk::clear_layer_targets() {
    end_scene_pass("clear_layer_targets");
    const vk::Texture* targets[2] = {motion_.layer_color.get(), motion_.layer_trans.get()};
    vk::BarriersVk uses(commands_);
    for (const vk::Texture* target : targets) {
        uses.image(target->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ColorWrite, gpu::Use::CopyDest);
    }
    uses.issue();
    const VkClearColorValue nothing{};
    VkClearColorValue through{};
    for (float& channel : through.float32) {
        channel = 1.0f;
    }
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    vkCmdClearColorImage(commands_, targets[0]->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &nothing, 1u, &range);
    vkCmdClearColorImage(commands_, targets[1]->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &through, 1u, &range);
    uses.undo();
}

// In the open scene pass (aux 0): the depth clear's draw keeps the stencil; without it, vkCmdClearAttachments clears both.
void RendererVk::clear_depth_in_pass(float reversed_depth, const VkRect2D& rect) {
    const VkCommandBuffer commands = commands_;
    const VkPipeline depth_clear = scene_utility_pipeline(SceneUtility::ClearDepth);
    if (depth_clear != VK_NULL_HANDLE) {
        const float scene_w = static_cast<float>(live_->color->width);
        const float scene_h = static_cast<float>(live_->color->height);
        const VkViewport viewport{0.0f, scene_h, scene_w, -scene_h, 0.0f, 1.0f};
        const float value[4] = {reversed_depth, 0.0f, 0.0f, 0.0f};
        vkCmdSetViewport(commands, 0, 1, &viewport);
        vkCmdSetScissor(commands, 0, 1, &rect);
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_clear);
        vkCmdPushConstants(commands, utility_layout_, kPushStages, 0, sizeof(value), value);
        vkCmdDraw(commands, 3, 1, 0, 0);
        reset_draw_bindings();
        bind_scene();
    } else {
        // Reversed Z: the far plane is 0.
        VkClearAttachment attachment{};
        attachment.aspectMask = depth_aspects(depth_format_);
        attachment.clearValue.depthStencil = {reversed_depth, 0u};
        const VkClearRect clear_rect{rect, 0, 1};
        vkCmdClearAttachments(commands, 1, &attachment, 1, &clear_rect);
    }
}


bool RendererVk::begin_cleared_motion_scene(std::uint32_t clear_rgba) {
    // scene_temporal_begin's conditions, which the scene's begin tests next.
    if (scene_pass_open_ || target_pass_active_ || output_scene_active_ || !temporal_ || !temporal_mode() ||
        live_extent_->width != temporal_render_w_ || live_extent_->height != temporal_render_h_ ||
        live_map_->width > temporal_render_w_ || live_map_->height > temporal_render_h_ || live_->samples != 1u ||
        !ensure_motion_targets()) {
        return false;
    }
    const bool shared = temporal_targets_shared();  // its pass clears the reactive mask too
    if (!motion_pass_only() && !shared) {
        clear_motion_targets(false);  // the reactive mask, while no pass is open
    }
    const SceneClearValues clear = make_scene_clear_values(clear_rgba);
    begin_scene_pass_with(shared ? kAuxSharedMotion : 1u, &clear, false, "begin_cleared_motion_scene");
    motion_cleared_ = true;
    return true;
}

void RendererVk::clear_motion_targets(bool motion) {
    end_scene_pass();
    const VkClearColorValue zero{};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    // Nothing reads the reactive mask when the scene is one pass (motion_pass_only), and nothing writes it.
    const bool reactive = !motion_pass_only();
    for (const vk::Texture* target : {motion_.motion.get(), motion_.reactive.get()}) {
        if ((target == motion_.reactive.get() && !reactive) || (target == motion_.motion.get() && !motion)) {
            continue;
        }
        image_barrier(commands_, target->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_CLEAR_BIT,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdClearColorImage(commands_, target->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1u, &range);
        image_barrier(commands_, target->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    }
}

bool RendererVk::ensure_output_set(const FrameMap& output, bool storage) {
    output_scene_used_step_ = idle_clock();
    if (alt_scene_.color && alt_scene_map_ == output && (alt_scene_storage_ || !storage) && alt_scene_.wide == float_scene_) {
        return true;
    }
    if (alt_scene_.color) {
        destroy_scene_set(alt_scene_);
    }
    scene_set_storage_ = storage;
    const bool made = create_scene_set(alt_scene_, output);
    scene_set_storage_ = false;
    if (!made) {
        alt_scene_map_ = alt_scene_extent_ = FrameMap{};
        return false;
    }
    alt_scene_map_ = alt_scene_extent_ = output;
    alt_scene_storage_ = storage;
    return true;
}

bool RendererVk::ensure_upscaled(const FrameMap& map, bool storage) {
    upscaled_used_step_ = idle_clock();
    const VkFormat format = float_scene_ ? VK_FORMAT_R16G16B16A16_SFLOAT : vk::kSceneColorFormat;
    if (upscaled_ && upscaled_->width == map.width && upscaled_->height == map.height && upscaled_->format == format &&
        (upscaled_storage_ || !storage)) {
        return true;
    }
    retire(std::move(upscaled_));  // frames in flight may still read it
    upscaled_ = vk::Context::get().create_texture(
        map.width, map.height, 1u, format,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | (storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0u), true,
        "upscaled scene");
    upscaled_storage_ = storage;
    return upscaled_ != nullptr;
}

vk::TemporalUpscaleInputs RendererVk::temporal_inputs(const vk::Texture& color, const vk::Texture& depth, const vk::Texture& motion,
                                                       const vk::Texture& reactive, const vk::Texture& output) const {
    const auto image = [](const vk::Texture& texture, VkFormat format, VkImageUsageFlags usage) {
        return vk::TemporalImage{texture.image, texture.view, VK_IMAGE_ASPECT_COLOR_BIT, format, texture.width, texture.height, usage};
    };
    constexpr VkImageUsageFlags kColor = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    vk::TemporalUpscaleInputs in{};
    in.color = image(color, color.format, kColor);
    in.depth = image(depth, depth_format_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    in.depth.barrier_aspects = depth_aspects(depth_format_);
    in.motion = image(motion, VK_FORMAT_R16G16_SFLOAT, kColor | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    // The usage the mask was made with (ensure_motion_targets): Streamline is told what the image is, not less.
    in.reactive = image(reactive, vk::kReactiveFormat, kColor | (reactive_storable_ ? VK_IMAGE_USAGE_STORAGE_BIT : 0u));
    in.output = image(output, output.format, kColor | VK_IMAGE_USAGE_STORAGE_BIT);
    in.output.view = output.target_view;
    in.camera_near = scene_lens_[0];
    in.camera_far = scene_lens_[1];
    in.fov_y = scene_lens_[2];
    in.view = scene_view_;
    in.view_known = scene_view_known_;
    return in;
}


bool RendererVk::record_temporal_upscale(const vk::Texture& picture, const FrameMap& output) {
    const rt::LightBack light_back = std::exchange(rt_light_back_, nullptr);
    end_scene_pass();
    const GpuPassScope pass{*this, GpuPass::Upscale};
    // The scene's rectangle within the context's render size (dynamic resolution's step: the dispatch names the size it
    // reads).
    if (!temporal_ || !motion_.motion || !live_->color || live_extent_->width != temporal_render_w_ ||
        live_extent_->height != temporal_render_h_ || live_map_->width > temporal_render_w_ ||
        live_map_->height > temporal_render_h_ || live_map_->empty() || output.width != temporal_output_w_ ||
        output.height != temporal_output_h_ || wide_live_) {
        temporal_history_valid_ = false;
        return false;
    }
    vk::TemporalUpscaleInputs in = temporal_inputs(*live_->color, *live_->depth, *motion_.motion, *motion_.reactive, picture);
    in.commands = commands_;
    in.render_width = live_map_->width;
    in.render_height = live_map_->height;
    in.output_width = output.width;
    in.output_height = output.height;
    in.jitter_x = scene_jitter_[0];
    in.jitter_y = scene_jitter_[1];
    // The time since the last upscale, as measured.
    const std::int64_t now_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    in.frame_ms = temporal_last_upscale_us_ != 0 ? static_cast<float>(now_us - temporal_last_upscale_us_) * 0.001f : 0.0f;
    temporal_last_upscale_us_ = now_us;
    in.reset = !temporal_history_valid_;
    bool recorded = temporal_->evaluate(in);
    if (recorded && swapchain_fsr_) {
        const unsigned width = swapchain_.image.width;
        const unsigned height = swapchain_.image.height;
        // Its context was matched at the frame's start (prepare_frame_generation); one refused draws no generated frame.
        if (fsr_generation_.matches(temporal_render_w_, temporal_render_h_, width, height, swapchain_.format, swapchain_.hdr)) {
            (void)fsr_generation_.prepare(commands_, in);
        }
    } else if (recorded && frame_generation_running()) {
        // Back in their attachment layouts (temporal_barriers).
        vk::streamline_vk::tag_generation_inputs(commands_, in.depth, in.motion, in.render_width, in.render_height,
                                                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
    if (recorded && light_back) {
        // The denoiser gave light: shown in the upscaler's picture, where the rest of the frame goes on.
        const vk::Texture& shown = picture;
        image_barrier(commands_, shown.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ColorWrite, gpu::Use::ComputeWrite);
        rt::ScenePicture scene{};
        scene.picture = {shown.target_view, static_cast<std::uint32_t>(VK_IMAGE_LAYOUT_GENERAL)};
        scene.width = scene.image_width = scene.output_width = output.width;
        scene.height = scene.image_height = scene.output_height = output.height;
        scene.wide = float_scene_;
        const RtCommands commands = rt_commands_begin();
        recorded = light_back(commands.commands, commands.descriptors, scene);
        image_barrier(commands_, shown.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ComputeWrite, gpu::Use::ColorWrite);
    }
    // The upscaler binds its own pipelines and descriptor sets.
    reset_draw_bindings();
    temporal_history_valid_ = recorded;
    scene_denoised_ = recorded && light_back;
    upscaler_report_.scene(recorded, in.render_height, in.output_height);
    return recorded;
}

// DLSS Frame Generation's HUD-less picture: the output scene right after the upscale, before the 2D layer draws into it.
void RendererVk::take_fg_hudless_scene() {
    fg_hudless_scene_ = false;
    if (!frame_generation_running() || !live_->color) {
        return;
    }
    vk::Context& context = vk::Context::get();
    const vk::Texture& color = *live_->color;
    if (!fg_hudless_scene_color_ || fg_hudless_scene_color_->width != color.width || fg_hudless_scene_color_->height != color.height) {
        retire(std::move(fg_hudless_scene_color_));  // frames in flight may still read it
        fg_hudless_scene_color_ = context.create_texture(color.width, color.height, 1u, color.format,
                                                         VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, true,
                                                         "frame generation scene");
        if (!fg_hudless_scene_color_) {
            return;
        }
    }
    const VkCommandBuffer commands = commands_;
    // The scene colour to a copy source and the (idle) copy target to a destination, in one call.
    vk::BarriersVk before(commands);
    before.image(color.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ColorWrite, gpu::Use::CopySource);
    before.image_scoped(fg_hudless_scene_color_->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    before.issue();
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
    region.dstSubresource = region.srcSubresource;
    region.extent = {color.width, color.height, 1u};
    vkCmdCopyImage(commands, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, fg_hudless_scene_color_->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1u, &region);
    vk::BarriersVk after(commands);
    after.image(color.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::CopySource, gpu::Use::ColorWrite);
    after.image(fg_hudless_scene_color_->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::CopyDest, gpu::Use::PixelRead);
    after.issue();
    fg_hudless_scene_color_->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    fg_hudless_scene_ = true;
}

// The display copy of the taken scene: the same copy into the HUD-less display picture.
void RendererVk::copy_fg_hudless_display(const DisplayTexture& dest) {
    const FramePassGeometry sampling = frame_pass_geometry(dest.width, dest.height, *live_map_);
    const bool taken = fg_hudless_scene_;
    fg_hudless_scene_ = false;
    if (!taken || !dest.texture || !fg_hudless_scene_color_) {
        return;
    }
    vk::Context& context = vk::Context::get();
    // In the shown picture's format: with HDR output it is float, and a 10-bit copy would cut its light past white.
    const bool wide = dest.texture->format == VK_FORMAT_R16G16B16A16_SFLOAT;
    const VkFormat format = wide ? VK_FORMAT_R16G16B16A16_SFLOAT : vk::kSceneColorFormat;
    if (!fg_hudless_display_ || fg_hudless_display_->width != dest.width || fg_hudless_display_->height != dest.height ||
        fg_hudless_display_->format != format) {
        retire(std::move(fg_hudless_display_));  // frames in flight may still read it
        fg_hudless_display_ = context.create_texture(dest.width, dest.height, 1u, format,
                                                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, true,
                                                     "frame generation display picture");
        if (!fg_hudless_display_) {
            return;
        }
    }
    end_scene_pass();
    const VkCommandBuffer commands = commands_;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = wide ? color_pass_wide_ : color_pass_;
    begin.framebuffer = framebuffer_for(*fg_hudless_display_);
    begin.renderArea = {{0, 0}, {dest.width, dest.height}};
    vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0.0f, static_cast<float>(dest.height), static_cast<float>(dest.width), -static_cast<float>(dest.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {dest.width, dest.height}};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
    const VkPipeline filter = wide ? display_filter_pipeline_wide_ : display_filter_pipeline_;
    const bool display_filter = sampling.step_x == 1.0f && sampling.step_y == 1.0f && filter != VK_NULL_HANDLE;
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      display_filter ? filter : wide ? conversion_pipeline_wide_ : conversion_pipeline_);
    const VkDescriptorSet source = allocate_frame_set(utility_set_layout_);
    write_conversion_input(source, fg_hudless_scene_color_->view);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, utility_layout_, 0, 1, &source, 0, nullptr);
    const SceneConversionShaderConstants constants =
        make_scene_conversion_constants(kCopyLayoutDisplay, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y);
    vkCmdPushConstants(commands, utility_layout_, kPushStages, 0, sizeof(constants), &constants);
    vkCmdDraw(commands, 3, 1, 0, 0);
    vkCmdEndRenderPass(commands);
    fg_hudless_display_->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    reset_draw_bindings();
    bind_scene();
    fg_hudless_taken_ = true;
    fg_hudless_slot_ = dest.slot;
}

// The HUD-less display picture of the presented copy, drawn as the frame is into a swap-chain-sized target that frame
// generation reads at the present; without one this frame, no HUD-less tag. The target is in the swap chain's format and
// written by the chain's present pipelines with the swap chain's levels (HDR10's encoding, 10-bit SDR's), so the picture
// frame generation compares with the presented one differs from it only by the HUD.
void RendererVk::present_fg_hudless(const DisplayTexture& source, const galaxy::ContentViewport& content) {
    vk::Context& context = vk::Context::get();
    const VkCommandBuffer commands = commands_;
    const bool ready = fg_hudless_display_ && fg_hudless_taken_ && fg_hudless_slot_ == source.slot && fg_hudless_display_->width == source.width &&
                       fg_hudless_display_->height == source.height && post_.ready() && !present_black_;
    fg_hudless_taken_ = false;
    if (!ready) {
        vk::streamline_vk::tag_hudless(commands, nullptr);
        return;
    }
    const std::uint32_t width = swapchain_.image.width;
    const std::uint32_t height = swapchain_.image.height;
    constexpr VkImageUsageFlags kUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (hudless_pass_ == VK_NULL_HANDLE) {
        vk::streamline_vk::tag_hudless(commands, nullptr);
        return;
    }
    if (!fg_hudless_target_ || fg_hudless_target_->width != width || fg_hudless_target_->height != height ||
        fg_hudless_target_->format != swapchain_.format) {
        retire(std::move(fg_hudless_target_));  // frames in flight may still read it
        fg_hudless_target_ = context.create_texture(width, height, 1u, swapchain_.format, kUsage, true, "frame generation HUD-less");
        if (!fg_hudless_target_) {
            vk::streamline_vk::tag_hudless(commands, nullptr);
            return;
        }
    }
    const auto allocate = [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); };
    const vk::PostProcessorVk::PresentStep step =
        post_.prepare_present(commands, *fg_hudless_display_, fg_hudless_display_->width, fg_hudless_display_->height,
                              static_cast<std::uint32_t>(content.width), static_cast<std::uint32_t>(content.height), true, allocate);
    if (step.pipeline == VK_NULL_HANDLE) {
        vk::streamline_vk::tag_hudless(commands, nullptr);
        return;
    }
    // Behind the generator's reads of the picture before.
    vkCmdPipelineBarrier(commands,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = hudless_pass_;
    begin.framebuffer = framebuffer_for(*fg_hudless_target_, hudless_pass_);
    begin.renderArea = {{0, 0}, {width, height}};
    vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
    VkClearValue clear{};
    clear.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    const VkClearAttachment attachment{VK_IMAGE_ASPECT_COLOR_BIT, 0, clear};
    const VkClearRect rect{{{0, 0}, {width, height}}, 0, 1};
    vkCmdClearAttachments(commands, 1, &attachment, 1, &rect);
    const VkRect2D area{{content.left, content.top}, {static_cast<std::uint32_t>(content.width), static_cast<std::uint32_t>(content.height)}};
    const VkViewport viewport{static_cast<float>(area.offset.x), static_cast<float>(area.offset.y) + static_cast<float>(area.extent.height),
                              static_cast<float>(area.extent.width), -static_cast<float>(area.extent.height), 0.0f, 1.0f};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &area);
    PostOutput shown = swapchain_.hdr ? hdr_output_ : PostOutput{};
    shown.ten_bit = swapchain_.ten_bit;
    post_.finish_present(commands, step, area, allocate, shown);
    vkCmdEndRenderPass(commands);
    VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    written.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    written.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    // From all commands: the pass's final layout change ends at its implicit dependency's BOTTOM_OF_PIPE.
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1,
                         &written, 0, nullptr, 0, nullptr);
    fg_hudless_target_->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    reset_draw_bindings();
    vk::TemporalImage picture{fg_hudless_target_->image, fg_hudless_target_->view, VK_IMAGE_ASPECT_COLOR_BIT, swapchain_.format, width, height, kUsage};
    vk::streamline_vk::tag_hudless(commands, &picture);
    fg_hudless_ready_ = true;
}

void RendererVk::begin_screenshot_frame() {
    if (!output_scene_active_) {
        use_shot_set(false);
    }
    shot_output_ = {};
    shot_due_ = screenshot::frame_begins();
    if (!shot_due_) {
        return;
    }
    const screenshot::Size size = screenshot::compose_size({content_output_.width, content_output_.height},
                                                           {upscale_output_.width, upscale_output_.height});
    if (content_output_.empty() || size.width == 0u) {
        return;
    }
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    if (vk::Context::get().device_memory_budget(usage, budget)) {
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

void RendererVk::use_shot_set(bool use) {
    if (use == shot_set_in_) {
        return;
    }
    std::swap(alt_scene_, shot_scene_);
    std::swap(alt_scene_map_, shot_scene_map_);
    std::swap(alt_scene_extent_, shot_scene_extent_);
    std::swap(alt_scene_storage_, shot_scene_storage_);
    shot_set_in_ = use;
    if (!use && shot_scene_.color) {
        destroy_scene_set(shot_scene_);
        shot_scene_map_ = shot_scene_extent_ = FrameMap{};
    }
}

bool RendererVk::begin_output_scene(bool resolve_msaa_only) {
    const RenderConfig cfg = get_render_config();
    // The 2D layer's size (hud_extent) in the output's place; a screenshot and Nebula's menus keep the output's own.
    const auto layer = [&](const FrameMap& full_size) {
        if (!shot_output_.empty() || sharp_2d_requested() || display_ != nullptr) return full_size;
        const Extent made = hud_extent(cfg, {full_size.width, full_size.height},
                                       upscale_output_.empty() ? Extent{full_size.width, full_size.height}
                                                               : Extent{upscale_output_.width, upscale_output_.height});
        return FrameMap(made.first, made.second);
    };
    if (resolve_msaa_only) {
        const FrameMap output = shot_output_.empty() ? layer(output_frame_for_window()) : shot_output_;
        if (output_scene_active_ || scene_temporal_ || live_->samples <= 1u || output != *live_map_) {
            return false;
        }
        return enter_output_scene(output);
    }
    const bool temporal = scene_temporal_;
    scene_temporal_ = false;
    if (output_scene_active_) {
        return false;
    }
    FrameMap output = !shot_output_.empty() ? shot_output_
                                             : layer(content_output_.empty() ? output_frame_for_window() : content_output_);
    if (!shot_output_.empty() && (temporal || output != *live_map_ || *live_map_ != *live_extent_)) {
        use_shot_set(true);
        if (!ensure_output_set(output, false)) {
            std::cerr << "[screenshot] no target of " << output.width << "x" << output.height << ": the window's size\n";
            use_shot_set(false);
            shot_output_ = {};
            output = layer(content_output_);
        }
    }
    if (output.empty()) {
        temporal_history_valid_ = temporal_history_valid_ && !temporal;
        return false;
    }
    const FrameMap target = upscale_output_.empty() ? output : upscale_output_;
    if (temporal) {
        // The upscaler makes the internal resolution: in the output set itself where the two are one size, else in a picture
        // of its own, which is fitted to the output before the 2D layer.
        const FrameMap made(temporal_output_w_, temporal_output_h_);
        const bool storage = temporal_kind_ != 5u;
        if (!made.empty() && made.width >= live_map_->width) {
            if (made == output) {  // as every frame's
                if (ensure_output_set(output, storage) && record_temporal_upscale(*alt_scene_.color, made)) {
                    swap_scene_sets();
                    take_fg_hudless_scene();
                    bind_scene();
                    clear_scene(0u, false, true);
                    return true;
                }
            } else if (ensure_upscaled(made, storage)) {
                end_scene_pass();
                // Every pixel is written: what it held, and the last frame's read of it, are dropped.
                image_barrier(commands_, upscaled_->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                              VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                              VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
                upscaled_->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                if (record_temporal_upscale(*upscaled_, made) && enter_output_scene(output, OutputPicture::Upscaled)) {
                    // A screenshot's one picture goes without its in-between (another size than the chain's).
                    if (frame_generation_running() && shot_output_.empty()) {
                        end_scene_pass();
                        take_fg_hudless_scene();
                        bind_scene();
                    }
                    return true;
                }
            }
        }
        temporal_history_valid_ = false;
    }
    // Nebula's screens with small text are drawn at the window's resolution whatever the HUD's (RendererD3D12::begin_output_scene).
    // Dynamic resolution's rectangle: the rest of the frame (post AA's result, the 2D layer, the display picture) at the
    // output's size, whatever the step (the HUD never follows it).
    const bool rectangle = *live_map_ != *live_extent_;
    const SceneExtents sizes{{target.width, target.height}, {live_map_->width, live_map_->height}};
    const bool full = temporal || rectangle || render_hud_at_output(cfg, {output.width, output.height}, sizes) || sharp_2d_requested() ||
                      ((!shot_output_.empty() || display_ != nullptr) && output != *live_map_);  // a screenshot's or an output's size
    if (!full || (!temporal && !rectangle && output == *live_map_)) {
        return false;
    }
    // A scene larger than the output is averaged down, and a spatial upscaler makes the internal resolution first.
    const bool finished = !rectangle && (output.width < live_map_->width || output.height < live_map_->height ||
                                         (cfg.upscaler != 0u && target != (shot_output_.empty() ? output : content_output_)));
    return enter_output_scene(output, finished ? OutputPicture::Finished : OutputPicture::Converted);
}

// The output scene target takes the scene target's place, its pass opening cleared (colour, depth to the far plane,
// stencil) with the whole scene target resampled into it as the first draw, with the display copy's identity settings
// (no filter, gamma 1.0, alpha kept; record_conversion_blit's shaders and constants). On a tiled GPU the resampled
// picture stays in tile memory for the 2D layer, where a copy pass of its own stored it and the scene pass loaded it.
bool RendererVk::enter_output_scene(const FrameMap& output, OutputPicture from) {
    if (!ensure_output_set(output, false)) {
        return false;
    }
    const auto allocate = [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); };
    const FramePassGeometry sampling = frame_pass_geometry(output.width, output.height, *live_map_);
    const bool display_filter = sampling.step_x == 1.0f && sampling.step_y == 1.0f;
    // The drawn part (dynamic resolution's rectangle) bounds every sample.
    const VkExtent2D part = scene_part();
    const SceneConversionShaderConstants constants =
        make_scene_conversion_constants(kCopyLayoutDisplay, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y,
                                        static_cast<float>(part.width), static_cast<float>(part.height));
    // The scene's samples end here: their resolve is sampled and the output target takes the set's place for the rest
    // of the frame. Where the list writes the colour whole first, the held pass leaves them unstored (P-006).
    samples_end_ = live_->samples > 1u && scene_color_fresh_ && !samples_kept_;
    end_scene_pass();
    samples_end_ = false;
    if (std::exchange(samples_unstored_, false)) {
        live_->samples_dead = true;
        ++gpu_window_.samples_unstored;
        static bool noted = false;
        if (!std::exchange(noted, true)) {
            std::cerr << "[msaa-store] the multisampled colour is left unstored where the scene ends\n";
        }
    }
    vk::PostProcessorVk::FinishStep step{};
    const Extent shown{output.width, output.height};
    if (from == OutputPicture::Upscaled) {
        image_barrier(commands_, upscaled_->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ColorWrite, gpu::Use::PixelRead);
        upscaled_->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        // It is the internal resolution already: nothing is left to enlarge to it.
        const Extent made{upscaled_->width, upscaled_->height};
        step = post_.prepare_finish(commands_, *upscaled_, made, made, shown, allocate);
        if (step.pipeline == VK_NULL_HANDLE) {
            return false;
        }
    }
    transition_scene_for_sampling(commands_, false);
    if (from == OutputPicture::Finished) {
        step = post_.prepare_finish(commands_, *live_->color, {live_map_->width, live_map_->height},
                                    {upscale_output_.width, upscale_output_.height}, shown, allocate);
    }
    const VkDescriptorSet source = scene_color_source();
    swap_scene_sets();
    output_source_sampled_ = true;
    // Every pixel is drawn: what the output scene target held is dropped.
    image_barrier(commands_, live_->color->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    live_->color->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    bind_scene();
    const SceneClearValues clear = make_scene_clear_values(0x000000FFu);
    begin_scene_pass(&clear, "enter_output_scene");
    const VkCommandBuffer commands = commands_;
    if (step.pipeline != VK_NULL_HANDLE) {
        post_.finish_scene(commands, step, allocate);
    } else {
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          scene_utility_pipeline(display_filter ? SceneUtility::DisplayFilter : SceneUtility::Conversion));
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, utility_layout_, 0, 1, &source, 0, nullptr);
        vkCmdPushConstants(commands, utility_layout_, kPushStages, 0, sizeof(constants), &constants);
        vkCmdDraw(commands, 3, 1, 0, 0);
    }
    reset_draw_bindings();
    bind_scene();
    return true;
}

void RendererVk::end_output_scene() {
    end_layer_2d();
    if (!output_scene_active_) {
        return;
    }

    swap_scene_sets();
    if (std::exchange(output_source_sampled_, false)) {
        transition_scene_to_attachment(commands_, false);
    }
    use_shot_set(false);
    bind_scene();
}

VkPipeline RendererVk::layer2d_merge_pipeline(unsigned samples_log2) {
    VkPipeline& pipeline = layer2d_merge_pipelines_[std::min(samples_log2, 3u)];
    if (pipeline == VK_NULL_HANDLE) {
        constexpr VkColorComponentFlags kRgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        pipeline = create_utility_pipeline(draw_layout_.pass_for(samples_log2 | kSceneVariantHdr, false), layer2d_layout_,
                                           vk::UtilitySpirv::BlitVs, vk::UtilitySpirv::LayerMergePs, kRgba, false, false,
                                           false, static_cast<VkSampleCountFlagBits>(1u << samples_log2));
    }
    return pipeline;
}

// The float scene's start of the 2D layer (RendererD3D12::begin_layer_2d): the layer's set opens with the scene drawn
// into it (each sample) in its 10-bit format, and the same picture is kept single-sample in layer2d_base_.
void RendererVk::begin_layer_2d() {
    if (!float_scene_ || !live_->wide || layer2d_live_ || layer2d_failed_ || wide_live_ || target_pass_active_ ||
        !live_->color || layer2d_layout_ == VK_NULL_HANDLE) {
        return;
    }
    layer2d_used_step_ = idle_clock();
    if (layer2d_merge_pipeline(scene_samples_log2()) == VK_NULL_HANDLE ||
        scene_utility_pipeline(SceneUtility::Conversion) == VK_NULL_HANDLE) {
        layer2d_failed_ = true;
        std::cerr << "[hdr] 2D layer pipelines failed: the HUD is drawn in the float scene\n";
        return;
    }
    end_scene_pass();
    if (!ensure_wide_set(layer2d_set_, vk::kSceneColorFormat)) {
        return;
    }
    vk::Context& context = vk::Context::get();
    const unsigned width = live_->color->width;
    const unsigned height = live_->color->height;
    if (!layer2d_base_ || layer2d_base_->width != width || layer2d_base_->height != height) {
        retire(std::move(layer2d_base_));
        layer2d_base_ = context.create_texture(width, height, 1u, vk::kSceneColorFormat,
                                               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, true,
                                               "2D layer start");
        if (!layer2d_base_) {
            return;
        }
    }
    const GpuPassScope pass{*this, GpuPass::FramePass};
    // Every channel, one pixel to one, within the drawn part (the same for the start and its copy).
    const VkExtent2D part = scene_part();
    const SceneConversionShaderConstants constants = make_scene_conversion_constants(
        0u, 0.0f, 0.0f, 1.0f, 1.0f, static_cast<float>(part.width), static_cast<float>(part.height));
    record_conversion_blit(*layer2d_base_, width, height, 0u, 0.0f, 0.0f, 1.0f, 1.0f);
    end_scene_pass();
    transition_scene_for_sampling(commands_, false);
    const VkDescriptorSet source = scene_color_source();
    std::swap(*live_, layer2d_set_);
    layer2d_live_ = true;
    image_barrier(commands_, live_->color->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    live_->color->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    reset_draw_bindings();
    bind_scene();
    // The colour opens unloaded (the draw writes every pixel of the part); the depth loads.
    begin_scene_pass_with(0u, nullptr, true, "begin_layer_2d");
    const VkCommandBuffer commands = commands_;
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, scene_utility_pipeline(SceneUtility::Conversion));
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, utility_layout_, 0, 1, &source, 0, nullptr);
    vkCmdPushConstants(commands, utility_layout_, kPushStages, 0, sizeof(constants), &constants);
    vkCmdDraw(commands, 3, 1, 0, 0);
    reset_draw_bindings();
    bind_scene();
}

// The pixels the 2D layer drew (those no longer as it started) into the float scene, which is live again.
void RendererVk::end_layer_2d() {
    if (!layer2d_live_) {
        return;
    }
    const GpuPassScope pass{*this, GpuPass::FramePass};
    end_scene_pass();  // a multisampled layer resolves at its pass's end
    transition_scene_for_sampling(commands_, false);
    live_->color->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkImageView drawn = live_->color->view;
    std::swap(*live_, layer2d_set_);
    layer2d_live_ = false;
    live_->depth_dirty = layer2d_set_.depth_dirty;
    transition_scene_to_attachment(commands_, false);  // the float scene was sampled by the layer's start
    live_->color->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkDescriptorSet set = allocate_frame_set(layer2d_set_layout_);
    const VkDescriptorImageInfo images[2] = {{VK_NULL_HANDLE, drawn, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                             {VK_NULL_HANDLE, layer2d_base_->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorCount = 2;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = images;
    vkUpdateDescriptorSets(vk::Context::get().device(), 1, &write, 0, nullptr);
    reset_draw_bindings();
    bind_scene();
    begin_scene_pass_with(0u, nullptr, false, "end_layer_2d");
    const VkCommandBuffer commands = commands_;
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layer2d_merge_pipeline(scene_samples_log2()));
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layer2d_layout_, 0, 1, &set, 0, nullptr);
    vkCmdDraw(commands, 3, 1, 0, 0);
    reset_draw_bindings();
    bind_scene();
}

void RendererVk::record_scene_aa() {
    // A temporal upscaler antialiases the jittered scene itself (RendererD3D12::record_scene_aa).
    if (!post_.ready() || scene_temporal_ || !live_->color || post_.settings().aa == PostProcessSettings::Aa::kOff) {
        return;
    }
    const GpuPassScope pass{*this, GpuPass::SceneAa};

    // The picture the display copy takes, against its size on screen, decides AUTO.
    const FrameMap content = output_frame_for_window();
    end_scene_pass();
    const unsigned width = live_->color->width;
    const unsigned height = live_->color->height;
    const auto allocate = [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); };
    // A scene target whose image may change hands (take_scene's) trades it to the passes instead of copying it; the
    // image that takes its place is then written whole, so the pass opens without loading it.
    vk::PostProcessorVk::SceneTrade trade;
    if (can_trade_scene()) {
        trade = [this](gpu::TextureRef spare) { return swap_scene_color(std::move(spare)); };
    }
    const AaRun ran = post_.prepare_scene_aa(
        commands_, *live_->color, width, height, live_map_->width, live_map_->height,
        std::max(content.width, 1u), std::max(content.height, 1u), allocate, trade);
    begin_scene_pass_with(0u, nullptr, post_.scene_traded(), "record_scene_aa");
    post_.finish_scene_aa(commands_, ran, width, height, allocate,
                          draw_layout_.pass_for(scene_samples_log2(), false), scene_samples_log2());
    reset_draw_bindings();
}

// The compose blocks' rows of the walk (draw_walker.cpp), outside a render pass (compose_ready), before its draws.
void RendererVk::compose_rows(const compose::Constants& constants) {
    const GpuPassScope pass{*this, GpuPass::Poses};
    const vk::Context::BufferOffset ring = vk::Context::get().resolve(matrix_ring_.gpu_base());
    compose_.record(commands_, ring.buffer, constants,
                    [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); });
    reset_draw_bindings();
}

// The occlusion of the opaque scene: the scene target pass ends for its compute passes and the multiplier's pass, which
// read the depth, and the multiply draws in it again.
// Ray tracing's hooks (core/rt_walk.h): the frame's command buffer and the image array's set for the tracer's passes (set 1 of a
// pass), and the scene's depth as a pass reads it, until rt_depth_end. A pass leaves its own pipeline and descriptors bound:
// rt_commands_end has the scene's pass draw with its own again.
RendererVk::RtCommands RendererVk::rt_commands_begin() {
    end_scene_pass();
    rt_textures_.set = bindless_images_;
    rt_textures_.layout = bindless_images_ != VK_NULL_HANDLE ? draw_layout_.sets[1] : VK_NULL_HANDLE;
    return {commands_, &rt_textures_};
}

bool RendererVk::rt_reactive_begin(rt::TextureView& reactive) {
    if (!reactive_scene_ || !motion_.reactive || !reactive_storable_) {
        return false;
    }
    image_barrier(commands_, motion_.reactive->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ColorWrite, gpu::Use::ComputeWrite);
    reactive = {motion_.reactive->view, static_cast<std::uint32_t>(VK_IMAGE_LAYOUT_GENERAL)};
    return true;
}

void RendererVk::rt_reactive_end() {
    image_barrier(commands_, motion_.reactive->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ComputeWrite, gpu::Use::ColorWrite);
}

bool RendererVk::rt_scene_color_begin(rt::ScenePicture& scene) {
    if (!scene_temporal_ || !live_->color || live_->samples > 1u || output_scene_active_ || wide_live_ || temporal_output_w_ == 0u) {
        return false;
    }
    const vk::Texture& color = *live_->color;
    image_barrier(commands_, color.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ColorWrite, gpu::Use::ShaderRead);
    scene.picture = {color.view, static_cast<std::uint32_t>(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)};
    scene.width = live_map_->width;
    scene.height = live_map_->height;
    scene.image_width = color.width;
    scene.image_height = color.height;
    scene.output_width = temporal_output_w_;
    scene.output_height = temporal_output_h_;
    scene.wide = float_scene_;
    return true;
}

void RendererVk::rt_scene_color_end() {
    image_barrier(commands_, live_->color->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ShaderRead, gpu::Use::ColorWrite);
}

void RendererVk::rt_commands_end() {
    begin_scene_pass();
    reset_draw_bindings();
    vk::Texture* const factor = rt_factor_;
    vk::Texture* const added = rt_added_;
    rt_factor_ = rt_added_ = nullptr;
    if (factor == nullptr) {
        return;
    }
    // The tracer's factor (rt_apply), one pixel to one from the scene's corner, times the scene's colour; then the traced
    // light (rt_add) added: a word a pixel each (renderer_common.cpp kTracedPs).
    rt_draw_over(*factor, SceneUtility::Multiply, rt_factor_width_, rt_factor_height_);
    if (added != nullptr) {
        rt_draw_over(*added, SceneUtility::Add, rt_factor_width_, rt_factor_height_);
    }
}

bool RendererVk::rt_over_ready() const noexcept {
    return live_->color && live_->samples <= 1u;
}

void RendererVk::rt_over(void* picture, unsigned width, unsigned height) {
    if (picture == nullptr || !rt_over_ready() || width == 0u || height == 0u) {
        return;
    }
    // Laid at the scene's end (draw_walker.cpp walk_scene_end) after a copy or a compute pass closed the scene's: opened
    // again. Left out with the pass closed, the crystal at Honeyclimb's start was in no Vulkan picture.
    if (!scene_pass_open_) {
        begin_scene_pass();
        reset_draw_bindings();
    }
    rt_draw_over(*static_cast<vk::Texture*>(picture), SceneUtility::Over, width, height);
}

void RendererVk::rt_draw_over(vk::Texture& image, SceneUtility kind, unsigned width, unsigned height) {
    const VkPipeline pipeline = scene_utility_pipeline(kind);
    if (pipeline == VK_NULL_HANDLE) {
        return;
    }
    const VkDescriptorSet source = allocate_frame_set(utility_set_layout_);
    write_conversion_input(source, image.view);
    const SceneConversionShaderConstants constants = make_scene_conversion_constants(
        0u, 0.0f, 0.0f, 1.0f, 1.0f, static_cast<float>(width), static_cast<float>(height));
    // The scene's part, as the clears' draws set it (the pass's dynamic state was reset with its bindings).
    const VkExtent2D part = scene_part();
    const VkViewport viewport{0.0f, static_cast<float>(part.height), static_cast<float>(part.width), -static_cast<float>(part.height),
                              0.0f, 1.0f};
    const VkRect2D rect{{0, 0}, part};
    vkCmdSetViewport(commands_, 0, 1, &viewport);
    vkCmdSetScissor(commands_, 0, 1, &rect);
    vkCmdBindPipeline(commands_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(commands_, VK_PIPELINE_BIND_POINT_GRAPHICS, utility_layout_, 0, 1, &source, 0, nullptr);
    vkCmdPushConstants(commands_, utility_layout_, kPushStages, 0, sizeof(constants), &constants);
    vkCmdDraw(commands_, 3, 1, 0, 0);
    reset_draw_bindings();
    bind_scene();
}

void RendererVk::rt_apply(void* factor, unsigned width, unsigned height) noexcept {
    rt_factor_ = live_->samples > 1u || width == 0u || height == 0u ? nullptr : static_cast<vk::Texture*>(factor);
    rt_factor_width_ = width;
    rt_factor_height_ = height;
}

void RendererVk::rt_add(void* added, unsigned width, unsigned height) noexcept {
    // Drawn with the factor's size (rt_apply, called first): the two images are the same picture's.
    rt_added_ = rt_factor_ != nullptr && width == rt_factor_width_ && height == rt_factor_height_ ? static_cast<vk::Texture*>(added) : nullptr;
}

void* RendererVk::rt_async_queue(std::uint32_t& family) const noexcept {
    family = vk::Context::get().queue_family();
    return vk::Context::get().async_queue();
}

void RendererVk::rt_wait_async(void* semaphore, std::uint64_t value) noexcept {
    vk::Context::get().wait_next_submit(static_cast<VkSemaphore>(semaphore), value);
}

void* RendererVk::rt_texture_layout() const noexcept {
    // The layout exists from the start with descriptor indexing; the set it names is made at the first texture.
    return bindless_ ? static_cast<void*>(draw_layout_.sets[1]) : nullptr;
}

bool RendererVk::rt_depth_begin(rt::TextureView& depth, unsigned& width, unsigned& height) {
    if (!live_->color || !live_->depth || live_->samples > 1u) {
        return false;
    }
    end_scene_pass();
    image_barrier(commands_, live_->depth->image, depth_aspects(depth_format_), VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                  kDepthSampleLayout, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    depth = {live_->depth->view, static_cast<std::uint32_t>(kDepthSampleLayout)};
    const VkExtent2D part = scene_part();
    width = part.width;
    height = part.height;
    return true;
}

void RendererVk::rt_depth_end() {
    image_barrier(commands_, live_->depth->image, depth_aspects(depth_format_), kDepthSampleLayout,
                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
}

bool RendererVk::rt_target_read_begin(std::uint64_t key, rt::TextureView& view) {
    const auto found = target_slots_.find(key);
    if (found == target_slots_.end() || !found->second.set.color || (target_pass_active_ && target_key_ == key)) {
        return false;
    }
    end_scene_pass();
    // end_target_pass left it read-only for the fragment stage: the compute stage reads it after its writes as well.
    const vk::Texture& color = *found->second.set.color;
    image_barrier(commands_, color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    view = {color.view, static_cast<std::uint32_t>(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)};
    return true;
}

void RendererVk::rt_target_read_end(std::uint64_t key) noexcept {
    const auto found = target_slots_.find(key);
    if (found == target_slots_.end() || !found->second.set.color) {
        return;
    }
    // Its next pass waits for the fragment stage's reads alone (begin_target_pass): the compute reads go first.
    end_scene_pass();
    image_barrier(commands_, found->second.set.color->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE);
}

void RendererVk::record_scene_ao() {
    if (!ao_.ready()) {
        return;
    }
    if (!live_->color || !live_->depth) {
        ao_misses_.note(false, frame_index_, "vulkan", "no scene target");
        return;
    }
    const GpuPassScope pass{*this, GpuPass::SceneAo};

    end_scene_pass();
    if (live_->samples > 1u) {
        resolve_scene_depth(commands_);
    }
    const VkImageAspectFlags aspects = depth_aspects(depth_format_);
    image_barrier(commands_, live_->depth->image, aspects, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                  kDepthSampleLayout, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    const auto allocate = [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); };
    const vk::AmbientOcclusionVk::StageMarker mark = profile_frame_
        ? vk::AmbientOcclusionVk::StageMarker{[this](vk::AmbientOcclusionVk::Stage stage) {
              static constexpr GpuPass passes[] = {GpuPass::AoDistance, GpuPass::AoOcclusion,
                                                   GpuPass::AoDenoise, GpuPass::AoUpsample};
              gpu_pass(passes[static_cast<unsigned>(stage)]);
          }} : vk::AmbientOcclusionVk::StageMarker{};
    const VkExtent2D part = scene_part();
    const unsigned lowest = *live_extent_ == scene_extent_ ? dynamic_resolution_.lowest_sixteenths() : 16u;
    const bool made = ao_.prepare(commands_, *live_->depth, kDepthSampleLayout, part.width, part.height, lowest, scene_ao_view_,
                                  get_render_config().ambient_occlusion_ssao, scene_ao_objects_, constant_ring_, allocate,
                                  mark);  // read in this frame alone; chunks take any count
    gpu_pass(GpuPass::AoApply);
    image_barrier(commands_, live_->depth->image, aspects, kDepthSampleLayout,
                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    begin_scene_pass();
    if (made) {
        ao_.finish(commands_, draw_layout_.pass_for(scene_variant(), false), scene_samples_log2(), allocate);
    }
    // A frame it could not draw is noted: the game's own shade comes back after a few (core/ao_misses.h).
    ao_misses_.note(made, frame_index_, "vulkan", "its pipeline, targets or upload memory");
    reset_draw_bindings();
}

// The wide colour targets for the live scene target's size and samples, over its depth (the depth resolve writes that
// depth alone). False when the device cannot make them: the scene stays in the scene target.
bool RendererVk::ensure_wide_set(SceneSet& set, VkFormat format) {
    if (set.color && set.depth_serial == live_->depth_serial && set.samples == live_->samples && set.color->format == format &&
        set.color->width == live_->color->width && set.color->height == live_->color->height) {
        return true;
    }
    vk::Context& context = vk::Context::get();
    const VkDevice device = context.device();
    const std::uint32_t width = live_->color->width;
    const std::uint32_t height = live_->color->height;
    if (set.framebuffer != VK_NULL_HANDLE) {
        const VkFramebuffer retired = set.framebuffer;
        context.defer([device, retired] { vkDestroyFramebuffer(device, retired, nullptr); });
        set.framebuffer = VK_NULL_HANDLE;
    }
    retire(std::move(set.color));
    retire(std::move(set.ms_color));
    const bool wide = format == VK_FORMAT_R16G16B16A16_SFLOAT;
    gpu::TextureRef color = context.create_texture(
        width, height, 1u, format,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        true, "wide scene color");
    gpu::TextureRef ms_color;
    if (live_->samples > 1u) {
        ms_color = context.create_texture(width, height, 1u, format,
                                          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, true,
                                          "wide scene color MSAA", static_cast<VkSampleCountFlagBits>(live_->samples));
    }
    if (!color || (live_->samples > 1u && !ms_color)) {
        std::cerr << "[scene-camera] wide scene " << width << 'x' << height << " allocation failed\n";
        return false;
    }
    const unsigned samples_log2 = scene_samples_log2();
    const VkImageView single[2] = {color->target_view, live_->depth->target_view};
    const VkImageView multi[3] = {live_->samples > 1u ? ms_color->target_view : VK_NULL_HANDLE,
                                  live_->samples > 1u ? live_->ms_depth->target_view : VK_NULL_HANDLE, color->target_view};
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = draw_layout_.pass_for(samples_log2 | (wide ? kSceneVariantHdr : 0u), false);
    info.attachmentCount = live_->samples > 1u ? 3u : 2u;
    info.pAttachments = live_->samples > 1u ? multi : single;
    info.width = width;
    info.height = height;
    info.layers = 1;
    vk::check(vkCreateFramebuffer(device, &info, nullptr, &set.framebuffer), "wide scene framebuffer");
    vk::Context::get().note_tiles(set.framebuffer, live_->samples > 1u ? "wide scene, 3 attachments" : "wide scene, 2 attachments",
                                  width, height);
    enter_attachment_layouts({color.get(), ms_color.get()}, {});
    set.color = std::move(color);
    set.ms_color = std::move(ms_color);
    set.depth = live_->depth;
    set.ms_depth = live_->ms_depth;
    set.ms_depth_source = live_->ms_depth_source;
    set.borrows_depth = true;
    set.samples = live_->samples;
    set.depth_serial = live_->depth_serial;
    set.wide = wide;
    set.wide_read = false;
    set.turned = false;
    retire_source_set(set.color_source);  // the GPU may still read the old one
    set.color_source = take_source_set();
    write_conversion_input(set.color_source, set.color->view);
    return true;
}

bool RendererVk::begin_wide_scene(bool wanted, const SceneClearValues* initial_clear) {
    end_layer_2d();  // a scene begins: the 2D layer before it goes back into the float scene
    if (!wanted || wide_live_ || float_scene_ || !live_->color || output_scene_active_ || target_pass_active_) {
        return false;
    }
    const unsigned samples = scene_samples_log2();
    const unsigned hdr = scene_variant() & kSceneVariantHdr;
    if (!scene_camera_.can_show(draw_layout_.pass_for(samples | hdr, false), draw_layout_.pass_for(hdr, false),
                                draw_layout_.pass_for(samples | kSceneVariantHdr, false), samples)) {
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
void RendererVk::record_wide_begin(const SceneClearValues* initial_clear) {
    const GpuPassScope pass{*this, GpuPass::Camera};
    end_scene_pass();
    SceneSet& set = wide_scene_;
    if (set.wide_read) {
        for (const vk::Texture* target : {set.color.get(), set.ms_color.get()}) {
            if (target == nullptr) continue;
            image_barrier(commands_, target->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
        set.wide_read = false;
    }
    if (initial_clear != nullptr) {
        // A full clear immediately before the first scene draw has no background picture to copy. Clear
        // the HDR attachment and its shared depth together, and keep the tile pass open for geometry.
        std::swap(*live_, set);
        wide_live_ = true;
        wide_base_sampled_ = false;
        begin_scene_pass(initial_clear);
        reset_draw_bindings();
        return;
    }
    gpu::TextureRef picture = live_->color;
    image_barrier(commands_, picture->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    set.depth_dirty = live_->depth_dirty;
    std::swap(*live_, set);
    wide_live_ = true;
    begin_scene_pass_with(0u, nullptr, true);
    const auto allocate = [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); };
    // The drawn part (dynamic resolution's rectangle; the whole target without it): the wide set is made at the same
    // size and the scene goes on in the same part of it.
    const VkExtent2D part = scene_part();
    scene_camera_.widen(commands_, draw_layout_.pass_for(scene_variant(), false), scene_samples_log2(), *picture, part.width,
                        part.height, allocate);
    // Single-sample depth needs no resolve into the base framebuffer. Keep this pass open for the scene's
    // geometry instead of spilling and reloading its full HDR colour just to restore an unused base image.
    wide_base_sampled_ = live_->samples == 1u;
    if (!wide_base_sampled_) {
        end_scene_pass();
        image_barrier(commands_, picture->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    }
    reset_draw_bindings();
}

void RendererVk::end_wide_scene() {
    if (!wide_live_) {
        return;
    }
    end_scene_pass();

    record_wide_end();
}

void RendererVk::record_wide_end() {
    if (!wide_live_) {
        return;
    }
    const GpuPassScope pass{*this, GpuPass::Camera};
    end_scene_pass();
    SceneSet& set = wide_scene_;
    const bool per_sample = live_->samples > 1u && vk::Context::get().sample_rate_shading();
    gpu::TextureRef wide = live_->color;
    gpu::TextureRef wide_ms = live_->ms_color;
    for (const vk::Texture* target : {wide.get(), wide_ms.get()}) {
        if (target == nullptr) continue;
        image_barrier(commands_, target->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    const auto allocate = [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); };
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const float seconds =
        camera_clock_.since(frame_index_, now, (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u);
    if (live_->samples > 1u) {
        resolve_scene_depth(commands_);
    }
    const VkImageAspectFlags aspects = depth_aspects(depth_format_);
    image_barrier(commands_, live_->depth->image, aspects, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kDepthSampleLayout,
                  VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    // The drawn part of the wide set: what the camera meters and writes.
    const VkExtent2D part = scene_part();
    scene_camera_.meter(commands_, *wide, *live_->depth, kDepthSampleLayout, part.width, part.height, seconds, allocate);
    image_barrier(commands_, live_->depth->image, aspects, kDepthSampleLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    const bool depth_dirty = live_->depth_dirty;
    const bool resolve_output = live_->samples > 1u && output_frame_for_window() == *live_map_ &&
                                ensure_output_set(*live_map_, false);
    if (wide_base_sampled_) {
        image_barrier(commands_, set.color->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        wide_base_sampled_ = false;
    }
    std::swap(*live_, set);
    wide_live_ = false;
    set.wide_read = true;
    live_->depth_dirty = depth_dirty;
    if (resolve_output) {
        // All 3D samples remain available to the tone mapper; its averaged result goes straight to the
        // single-sample picture used by post-AA and 2D. Do not expand it back into an MSAA attachment.
        swap_scene_sets();
        clear_scene(0u, false, true);
    }
    begin_scene_pass_with(0u, nullptr, true);
    scene_camera_.draw(commands_, draw_layout_.pass_for(scene_variant(), false), scene_samples_log2(),
                       resolve_output || per_sample ? *wide_ms : *wide, part.width, part.height, per_sample, allocate,
                       resolve_output);
    reset_draw_bindings();
}

// The game's bloom (game_bloom_vk.h) at this point of the stream: the scene target pass ends for the passes that copy or read
// the scene, and the composite is drawn in it again.
void RendererVk::game_bloom(std::uint32_t kind, const bloom::Values& v) {
    if (!bloom_.ready() || !live_->color) {
        return;
    }
    const float strength = static_cast<float>(std::min(get_render_config().bloom, kMaxBloom)) / 100.0f;
    if (kind == NEBULA_PASS_BLOOM_SIMPLE && live_->samples <= 1u &&
        bloom::adds_nothing(v.threshold, v.channel, v.tap1, v.intensity, strength)) {
        return;  // a simple bloom that adds nothing leaves the frame, and its pass open
    }
    const GpuPassScope pass{*this, GpuPass::Bloom};
    end_scene_pass();
    vk::GameBloomVk::Inputs in{};
    in.color = live_->color.get();
    in.scale = static_cast<float>(live_map_->height / kAuthoredLines);
    // HDR output's float scene: the bloom from the real brightness (P-289). The wide scene of SDR output keeps the
    // 8-bit target's clamp.
    in.unclamped = float_scene_;
    in.traced = rt::rt_active();
    in.frame_width = std::min(live_map_->width, live_->color->width);
    in.frame_height = std::min(live_map_->height, live_->color->height);
    in.extent_width = std::min(live_extent_->width, live_->color->width);
    in.extent_height = std::min(live_extent_->height, live_->color->height);
    in.lowest_sixteenths =
        display_ == nullptr && *live_extent_ == scene_extent_ ? dynamic_resolution_.lowest_sixteenths() : 16u;
    const auto allocate = [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); };
    end_scene_pass();
    if (kind == NEBULA_PASS_BLOOM_HOLD) {
        if (live_->samples <= 1u) {
            // The scene and the bloom's image trade places instead of the scene being copied (the wide scene's too: its
            // handed-over images take framebuffers of the wide pass, scene_framebuffer). The hold leaves the new target
            // black for the bloom's objects, over the same depth.
            bloom_.keep_picture(swap_scene_color(bloom_.take_kept_image()));
            clear_scene(0x000000FFu, true, false);
            return;
        }
        static_cast<void>(bloom_.keep(commands_, in));
        clear_scene(0x000000FFu, true, false);  // kept: the frame black for the bloom's objects
    } else {
        vk::GameBloomVk::Params p{};
        p.threshold = v.threshold;
        p.intensity = v.intensity;
        if (kind == NEBULA_PASS_BLOOM_NORMAL) {
            p.kind = vk::GameBloomVk::Kind::Normal;
            p.tap1 = v.tap1;
            p.tap2 = v.tap2;
            p.ring_x = v.ring;
        } else {
            p.kind = vk::GameBloomVk::Kind::Simple;
            p.channel = v.channel;
            p.tap1 = v.tap1;
            p.ring_y = v.ring;
        }
        if (!(p.ring_x > 0.0f && p.ring_x < 16.0f) || !(p.ring_y > 0.0f && p.ring_y < 16.0f)) {
            p.ring_x = p.ring_y = 1.0f;
        }
        p.strength = strength;
        const VkRenderPass scene_pass = draw_layout_.pass_for(scene_variant(), false);
        if (kind == NEBULA_PASS_BLOOM_NORMAL && live_->samples <= 1u && bloom_.kept_by_trade(in)) {
            // R8.6: trade the untouched scene back into live_->color (preserving pixels) and pass the glow target.
            gpu::TextureRef glow = swap_scene_color(bloom_.take_kept_back(), true);
            in.color = live_->color.get();
            if (bloom::adds_nothing(p.threshold, 0u, p.tap1, p.intensity, p.strength)) {
                bloom_.set_aside(std::move(glow));
                reset_draw_bindings();
                return;
            }
            bloom_.give_glow(std::move(glow));
        }
        if (bloom_.prepare(commands_, in, p, allocate)) {
            begin_scene_pass_with(0u, nullptr, false);
            bloom_.finish(commands_, scene_pass, scene_samples_log2(), allocate);
        }
    }
    reset_draw_bindings();
}

// A texture the GPU may still read: released once the submissions that can name it completed.
void RendererVk::retire(gpu::TextureRef texture) {
    if (!texture) {
        return;
    }
    const std::uint64_t bytes = allocation_bytes(texture.get());
    retire_ring_.retire(frame_slot_, std::move(texture), bytes);
}

VkDescriptorSet RendererVk::allocate_persistent_set(VkDescriptorSetLayout layout) {
    const VkDevice device = vk::Context::get().device();
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = persistent_overflow_.empty() ? persistent_pool_ : persistent_overflow_.back();
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkResult result = vkAllocateDescriptorSets(device, &info, &set);
    if (result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL) {
        // Twice the sets of the last pool (these pools live until the device does).
        persistent_overflow_sets_ = persistent_overflow_sets_ == 0u ? vk_detail::kPersistentSets : persistent_overflow_sets_ * 2u;
        const VkDescriptorPool pool = vk_detail::create_pool(
            device, persistent_overflow_sets_, vk_detail::scaled(vk_detail::kPersistentPool, persistent_overflow_sets_ / vk_detail::kPersistentSets));
        persistent_overflow_.push_back(pool);
        info.descriptorPool = pool;
        result = vkAllocateDescriptorSets(device, &info, &set);
    }
    vk::check(result, "vkAllocateDescriptorSets");
    return set;
}

void RendererVk::attach_texture_uploads(TextureStore& cache) {
    const VkCommandBuffer uploads = frames_[frame_slot_].uploads;
    if (uploads_store_ != &cache) {
        // New images are written on the transfer queue where the device has one of its own (texture_backend_vk.h).
        uploads_store_ = &cache;
        cache.backend().enable_async_uploads(kFramesInFlight, frame_slot_);
    }
    cache.backend().set_upload_list(uploads);
    cache.backend().prepare_null_view(uploads);
    if (bindless_ && mirrored_backend_ != &cache.backend() && cache.backend().ready()) {
        // Every view goes to the image array at its index from now on: a set for twice the views made so far (at least
        // kBindlessTextureSlotsMin), the null view in its last slot.
        const std::uint64_t wanted = std::max<std::uint64_t>(vk::kBindlessTextureSlotsFirst,
                                                             2u * std::uint64_t{cache.backend().live_views()});
        install_texture_array(cache, static_cast<std::uint32_t>(std::min<std::uint64_t>(wanted, texture_array_limit_)));
    }
}

// A set of `slots` image slots from a pool of its own (a pool is freed whole, so an old set goes with its pool).
void RendererVk::install_texture_array(TextureStore& cache, std::uint32_t slots) {
    const VkDevice device = vk::Context::get().device();
    if (texture_array_whole_) {
        slots = texture_array_limit_;  // the room of the layout's bound is taken whatever the length (renderer_vk.cpp)
    }
    VkDescriptorPool pool = VK_NULL_HANDLE;
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, slots};
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    pool_info.maxSets = 1;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &size;
    // A larger array the device refuses (its pool or its set) is told once and the array keeps its size, as at the
    // device's limit: publish_view reports a view past it. Only the first array, made before any draw, has none to keep.
    const auto refused = [&](VkResult result, const char* what) {
        if (bindless_images_ == VK_NULL_HANDLE) {
            vk::check(result, what);
        }
        if (!texture_array_refused_) {
            texture_array_refused_ = true;
            std::fprintf(stderr, "[textures] the device refused an image array of %u slots (%s, %d): it keeps %u\n", slots, what,
                         static_cast<int>(result), texture_array_slots_);
        }
    };
    if (const VkResult made_pool = vkCreateDescriptorPool(device, &pool_info, nullptr, &pool); made_pool != VK_SUCCESS) {
        refused(made_pool, "image array descriptor pool");
        return;
    }
    VkDescriptorSetVariableDescriptorCountAllocateInfo variable{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO};
    variable.descriptorSetCount = 1;
    variable.pDescriptorCounts = &slots;
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.pNext = &variable;
    allocate.descriptorPool = pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &draw_layout_.sets[1];
    VkDescriptorSet set = VK_NULL_HANDLE;
    const VkResult made = vkAllocateDescriptorSets(device, &allocate, &set);
    if (made != VK_SUCCESS) {
        vkDestroyDescriptorPool(device, pool, nullptr);
        refused(made, "image array descriptor set");
        return;
    }
    // Every slot of a new set holds the null view before any view is written (in chunks of kFillChunk), so a grow copies
    // defined descriptors only and a slot no view has taken yet reads an empty map.
    const std::uint32_t null_slot = slots - 1u;
    fill_slots(set, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 0u, slots,
               VkDescriptorImageInfo{VK_NULL_HANDLE, cache.backend().null_view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
    if (bindless_images_ == VK_NULL_HANDLE) {
        // First set: every view made so far is written, each later one when it is made.
        bindless_images_ = set;
        bindless_images_pool_ = pool;
        texture_array_slots_ = slots;
        null_texture_slot_ = null_slot;
        mirrored_store_ = &cache;
        mirrored_backend_ = &cache.backend();
        cache.backend().mirror_into(set, null_slot,
                                    [](void* renderer, std::uint32_t index) { static_cast<RendererVk*>(renderer)->grow_texture_array(index); },
                                    this);
        return;
    }
    // A larger set: every slot of the old one is copied (all hold a view or the null view; a slot of a view since freed
    // is copied as it is and read by nothing; the old null slot is the next view's index). Draws recorded so far keep the
    // old set; its pool is freed when this frame's slot comes round again, after its fence. The null slot moved, so the
    // walker writes its texture lists again (sampler_generation).
    VkCopyDescriptorSet copy{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
    copy.srcSet = bindless_images_;
    copy.srcBinding = 0;
    copy.dstSet = set;
    copy.dstBinding = 0;
    copy.descriptorCount = texture_array_slots_;
    vkUpdateDescriptorSets(device, 0, nullptr, 1, &copy);
    retire_ring_.retire(frame_slot_, [device, pool = bindless_images_pool_] { vkDestroyDescriptorPool(device, pool, nullptr); });
    bindless_images_ = set;
    bindless_images_pool_ = pool;
    texture_array_slots_ = slots;
    null_texture_slot_ = null_slot;
    cache.backend().move_mirror(set, null_slot);
    ++sampler_generation_;
}

// A view index reached the end of the image array (TextureBackend::publish_view): twice as large, or as large as the
// index needs, up to what the device allows.
void RendererVk::grow_texture_array(std::uint32_t index) {
    std::uint64_t slots = std::max<std::uint64_t>(texture_array_slots_, vk::kBindlessTextureSlotsMin);
    while (slots < std::uint64_t{index} + 2u) {
        slots *= 2u;
    }
    slots = std::min<std::uint64_t>(slots, texture_array_limit_);
    if (mirrored_store_ == nullptr || slots < std::uint64_t{index} + 2u || slots <= texture_array_slots_ || texture_array_refused_) {
        return;  // publish_view reports the limit
    }
    install_texture_array(*mirrored_store_, static_cast<std::uint32_t>(slots));
}

std::uint32_t RendererVk::texture_slot(const TextureHandle& handle) const noexcept {
    // A view past the image array (publish_view left it out) reads the null view, never a slot past the set.
    const bool placed = bindless_images_ == VK_NULL_HANDLE || handle.srv_index < null_texture_slot_;
    return handle.resource != nullptr && placed ? handle.srv_index : null_texture_slot_;
}

void RendererVk::write_sampler(unsigned slot, VkSampler sampler) {
    const VkDescriptorImageInfo image{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = bindless_samplers_;
    write.dstBinding = 0;
    write.dstArrayElement = slot;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(vk::Context::get().device(), 1, &write, 0, nullptr);
}

void RendererVk::fill_slots(VkDescriptorSet set, VkDescriptorType type, std::uint32_t first, std::uint32_t count,
                            const VkDescriptorImageInfo& info) {
    if (fill_infos_.size() != kFillChunk) {
        fill_infos_.resize(kFillChunk);
    }
    std::fill(fill_infos_.begin(), fill_infos_.end(), info);
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorType = type;
    write.pImageInfo = fill_infos_.data();
    while (count > 0u) {
        write.dstArrayElement = first;
        write.descriptorCount = std::min(count, kFillChunk);
        vkUpdateDescriptorSets(vk::Context::get().device(), 1, &write, 0, nullptr);
        first += write.descriptorCount;
        count -= write.descriptorCount;
    }
}

// Every slot of the sampler array holds `sampler`: a slot no draw named yet reads the default sampler.
void RendererVk::fill_sampler_array(VkSampler sampler) {
    fill_slots(bindless_samplers_, VK_DESCRIPTOR_TYPE_SAMPLER, 0u, vk::kBindlessSamplerSlots,
               VkDescriptorImageInfo{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
}

std::uint32_t RendererVk::sampler_slot(const SamplerKey& key) {
    const RenderConfig cfg = get_render_config();
    const auto allocation = sampler_slots_.get_within(make_sampler_slot_key(key, cfg), kSamplerHeapSlots);
    if (allocation.stand_in && sampler_slots_.nears() == 1u) {
        std::fprintf(stderr, "[samplers] the array is full inside a frame: new samplers draw with near ones until the next frame\n");
    }
    if (allocation.created) {
        write_sampler(allocation.index, sampler_for(key, cfg));
    }
    return allocation.index;
}

bool RendererVk::make_texture_list_chunk(std::uint32_t pairs, std::uint32_t*& mapped, gpu::Address& address) {
    std::shared_ptr<vk::Buffer> buffer =
        vk::Context::get().create_buffer(std::uint64_t{pairs} * 8u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "texture lists");
    if (!buffer) {
        return false;
    }
    mapped = reinterpret_cast<std::uint32_t*>(buffer->mapped);
    address = buffer->address;
    texture_list_chunks_.push_back(std::move(buffer));
    return true;
}

void RendererVk::bind_draw_textures(gpu::Address lists) {
    encoder_.set_texture_arrays(gpu::Table{reinterpret_cast<std::uint64_t>(bindless_images_)},
                                gpu::Table{reinterpret_cast<std::uint64_t>(bindless_samplers_)}, lists);
}

// Without descriptor indexing: a draw's table, as many maps as vk::kBoundTableSlots, the rest the null view.
void RendererVk::write_table(VkDescriptorSet set, const TextureHandle* handles, unsigned count, const TextureStore& cache) {
    std::array<VkDescriptorImageInfo, vk::kBoundTableSlots> images{};
    for (unsigned m = 0; m < vk::kBoundTableSlots; ++m) {
        const bool bound = m < count && handles[m].resource != nullptr;
        images[m] = {VK_NULL_HANDLE, bound ? cache.backend().view(handles[m].srv_index) : cache.backend().null_view(),
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorCount = vk::kBoundTableSlots;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = images.data();
    vkUpdateDescriptorSets(vk::Context::get().device(), 1, &write, 0, nullptr);
}

gpu::Table RendererVk::texture_table_for(const TextureHandle* handles, unsigned count, const TextureStore& cache) {
    const VkDescriptorSet set = allocate_frame_set(draw_layout_.sets[1]);
    write_table(set, handles, count, cache);
    return gpu::Table{reinterpret_cast<std::uint64_t>(set)};
}

gpu::Table RendererVk::persistent_texture_table(const TextureHandle* handles, unsigned count, const TextureStore& cache, gpu::Table old) {
    if (old.ptr != 0u) {
        retire_texture_table(old);
    }
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!free_tables_.empty()) {
        set = free_tables_.back();
        free_tables_.pop_back();
    } else {
        set = allocate_persistent_set(draw_layout_.sets[1]);
    }
    write_table(set, handles, count, cache);
    return gpu::Table{reinterpret_cast<std::uint64_t>(set)};
}

void RendererVk::retire_texture_table(gpu::Table table) {
    retire_ring_.retire(frame_slot_, [this, set = reinterpret_cast<VkDescriptorSet>(table.ptr)] { free_tables_.push_back(set); });
}

void RendererVk::free_target(std::uint32_t id, TextureStore& textures) {
    const VkDevice device = vk::Context::get().device();
    for (auto it = pictures_.begin(); it != pictures_.end();) {
        if (static_cast<std::uint32_t>(it->first) == id) {
            textures.retire_view(it->second.view, std::move(it->second.viewed));
            if (it->second.sampled != VK_NULL_HANDLE) {
                const VkImageView old = it->second.sampled;
                vk::Context::get().defer([device, old] { vkDestroyImageView(device, old, nullptr); });
            }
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
    // A target pass's set for this texture: ids are not used again, so no pass draws into it under this key after this. It
    // waits as a spare for the next scene's target of its size (kSpareTargetSlot, idle_clock.h); the sweep frees it once
    // kIdleSteps of play go by with no key taking it.
    spare_target_slots(target_slots_, [&](std::uint64_t key) {
        return static_cast<std::uint32_t>(key) == id && !(target_pass_active_ && key == target_key_);
    }, spare_target_serial_);
}

gpu::TextureRef RendererVk::take_frame_picture(gpu::TextureRef fresh) {
    if (wide_live_) {
        end_wide_scene();
    }
    end_layer_2d();
    end_scene_pass();
    return swap_scene_color(std::move(fresh));
}

void RendererVk::set_draw_aux(unsigned aux) {
    // Aux 3 needs the layer's window open (the walker asks for it only then); otherwise it is a reactive draw. Aux 4 draws in
    // the motion pass, 9 and 10 in 8's.
    const unsigned wanted = effective_draw_aux(aux);
    if (scene_pass_open_ && scene_pass_aux_ == wanted) {
        return;
    }
    begin_scene_pass_with(wanted, nullptr);
}

gpu::TextureArrays RendererVk::draw_texture_arrays(gpu::Address lists) {
    gpu::TextureArrays arrays;
    arrays.textures = gpu::Table{reinterpret_cast<std::uint64_t>(bindless_images_)};
    arrays.samplers = gpu::Table{reinterpret_cast<std::uint64_t>(bindless_samplers_)};
    arrays.lists = lists;
    return arrays;
}

// A chunk of a recorded pass replayed inline, as the walker would have drawn it.
void RendererVk::replay_draws(std::uint8_t aux, const gpu::DrawOp* ops, std::size_t count) {
    set_draw_aux(aux);
    gpu::replay_ops(encoder_, ops, count, [this](const gpu::TextureArrays& arrays) {
        encoder_.set_texture_arrays(arrays.textures, arrays.samplers, arrays.lists);
    });
}

bool RendererVk::parallel_record_begin(const std::uint8_t* chunk_aux, unsigned chunk_count) {
    constexpr unsigned kMaxRecordBuffers = 256u;
    std::vector<RecordCommands>& list = record_commands_[frame_slot_];
    if (chunk_count == 0u || record_used_[frame_slot_] + chunk_count > kMaxRecordBuffers ||
        vk::Context::get().quirks().no_secondary_passes) {
        return false;
    }
    const VkDevice device = vk::Context::get().device();
    record_base_ = record_used_[frame_slot_];
    while (list.size() < record_base_ + chunk_count) {
        RecordCommands made;
        VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool_info.queueFamilyIndex = vk::Context::get().queue_family();
        vk::check(vkCreateCommandPool(device, &pool_info, nullptr, &made.pool), "vkCreateCommandPool (chunk)");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = made.pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        allocate.commandBufferCount = 1u;
        const VkResult result = vkAllocateCommandBuffers(device, &allocate, &made.commands);
        if (result != VK_SUCCESS) {
            vkDestroyCommandPool(device, made.pool, nullptr);
            vk::check(result, "vkAllocateCommandBuffers (chunk)");
        }
        list.push_back(made);
    }
    record_used_[frame_slot_] += chunk_count;
    record_aux_.assign(chunk_aux, chunk_aux + chunk_count);
    record_variant_ = scene_variant();
    recording_parallel_.store(true, std::memory_order_release);
    ++frame_shape_.parallel;
    return true;
}

void RendererVk::parallel_record_chunk(unsigned chunk, const gpu::DrawOp* ops, std::size_t count) {
    const VkCommandBuffer commands = record_commands_[frame_slot_][record_base_ + chunk].commands;
    const unsigned aux = effective_draw_aux(record_aux_[chunk]);
    // The render pass the chunk runs in (any compatible one: the load and store operations are the primary's).
    VkCommandBufferInheritanceInfo inherit{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
    inherit.renderPass = aux != 0u ? draw_layout_.aux_pass_for(record_variant_, aux) : draw_layout_.pass_for(record_variant_, false);
    inherit.subpass = 0u;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
    begin.pInheritanceInfo = &inherit;
    vk::check(vkBeginCommandBuffer(commands, &begin), "vkBeginCommandBuffer (chunk)");
    gpu::Encoder encoder;
    encoder.configure(encoding_layout_);
    encoder.attach(commands);
    gpu::replay_ops(encoder, ops, count, [&encoder](const gpu::TextureArrays& arrays) {
        encoder.set_texture_arrays(arrays.textures, arrays.samplers, arrays.lists);
    });
    vk::check(vkEndCommandBuffer(commands), "vkEndCommandBuffer (chunk)");
}

void RendererVk::parallel_record_end() {
    recording_parallel_.store(false, std::memory_order_release);
    const std::vector<RecordCommands>& list = record_commands_[frame_slot_];
    // The held pass has the chunks' targets: they run inside it, after its commands so far, and it goes on in another
    // secondary command buffer (one render pass instance: nothing is stored and loaded again between, P-007).
    const bool inside = held_pass_.open && std::all_of(record_aux_.begin(), record_aux_.end(), [this](std::uint8_t aux) {
        return effective_draw_aux(aux) == scene_pass_aux_;
    });
    const VkCommandBuffer next = inside ? take_record_commands() : VK_NULL_HANDLE;
    if (next != VK_NULL_HANDLE) {
        vk::check(vkEndCommandBuffer(held_pass_.commands), "vkEndCommandBuffer (held scene pass)");
        held_pass_.ran.push_back(held_pass_.commands);
        for (std::size_t chunk = 0; chunk < record_aux_.size(); ++chunk) {
            held_pass_.ran.push_back(list[record_base_ + chunk].commands);
        }
        begin_held_commands(next);
        reset_draw_bindings();  // a new command buffer inherits no state
        return;
    }
    // Else the pass the walk had open ran its draws before; the chunks run in passes of their own (secondary buffers only).
    end_scene_pass("parallel recording");
    for (std::size_t first = 0; first < record_aux_.size();) {
        const unsigned aux = effective_draw_aux(record_aux_[first]);
        record_run_.clear();
        std::size_t next = first;
        while (next < record_aux_.size() && effective_draw_aux(record_aux_[next]) == aux) {
            record_run_.push_back(list[record_base_ + next].commands);
            ++next;
        }
        begin_scene_pass_with(aux, nullptr, false, "parallel recording", 0u, true);
        vkCmdExecuteCommands(commands_, static_cast<std::uint32_t>(record_run_.size()), record_run_.data());
        end_scene_pass("parallel recording");
        first = next;
    }
    // After secondary buffers ran, the primary's bound pipeline, sets, buffers and dynamic state are undefined.
    encoder_.reset();
    reset_draw_bindings();
}

gpu::Address RendererVk::zero_stream(std::uint32_t bytes) {
    if (bytes > zero_stream_bytes_) {
        // Frames in flight read the old one: it goes with them.
        if (zero_vertices_) {
            retire_ring_.retire(frame_slot_, std::move(zero_vertices_));  // upload memory: not in the textures' count
        }
        zero_stream_bytes_ = std::max(bytes, 1u << 16u);
        UploadBuffer memory = gpu::create_upload_memory(device(), zero_stream_bytes_, "zero stream");
        if (memory.cpu == nullptr) {
            zero_stream_bytes_ = 0u;
            throw std::runtime_error(galaxy::crash::gpu_allocation_failure("the zero stream", false));
        }
        std::memset(memory.cpu, 0, zero_stream_bytes_);
        zero_vertices_ = std::move(memory.buffer);
        zero_stream_address_ = memory.gpu;
    }
    return zero_stream_address_;
}

// The sampler a key describes (layout: make_sampler_key in render_core.cpp; the D3D12 renderer's
// build_sampler_desc_from_key).
VkSampler RendererVk::sampler_for(const SamplerKey& key, const RenderConfig& cfg) {
    const SamplerCacheKey cache_key{key, sampler_config_key(cfg)};
    if (const auto it = samplers_.find(cache_key); it != samplers_.end()) {
        return it->second;
    }
    const vk::Context& context = vk::Context::get();
    const auto wrap = [](std::uint32_t wrap) {
        switch (wrap) {
        case 0: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case 2: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        }
    };
    const float cfg_bias = static_cast<float>(std::clamp(cfg.texture_lod_bias, 0u, 8u)) * 0.5f;
    const unsigned anisotropy = std::clamp(cfg.anisotropic_filtering, 1u, 16u);
    const bool mag_linear = (key.filter & 16u) != 0u;
    const std::uint32_t minf = (key.filter >> 5u) & 7u;
    const float lod_bias = key.lod_bias;
    const float min_lod = key.min_lod, max_lod = key.max_lod;
    // The minified filter (texture_sampler.h min_filter_code): 4 linear, plus 1 the nearest level or 2 between levels.
    const bool min_linear = minf >= 4u;
    // 3: linear without anisotropy (make_sampler_key's arbitrary levels). Levels drawn by hand take neither anisotropy
    // nor the settings' bias (kSamplerAuthoredLevels).
    const bool authored = (key.filter & kSamplerAuthoredLevels) != 0u;
    const bool no_anisotropy = (minf & 3u) == 3u || authored;
    const unsigned mip_mode = (minf & 3u) == 3u ? 2u : minf & 3u;
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = mag_linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.minFilter = min_linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.addressModeU = wrap(key.filter & 3u);
    info.addressModeV = wrap((key.filter >> 2u) & 3u);
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    const float max_bias = context.properties().limits.maxSamplerLodBias;
    info.mipLodBias = std::clamp(lod_bias + (authored ? 0.0f : cfg_bias), -max_bias, max_bias);
    const bool use_anisotropic = anisotropy > 1u && mip_mode != 0u && min_linear && mag_linear &&
        !no_anisotropy && context.sampler_anisotropy();
    info.anisotropyEnable = use_anisotropic ? VK_TRUE : VK_FALSE;
    // D3D12_FILTER_ANISOTROPIC (the D3D12 renderer's) filters between mips linearly.
    info.mipmapMode = mip_mode == 2u || use_anisotropic ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.maxAnisotropy = use_anisotropic
        ? std::min(static_cast<float>(anisotropy), context.properties().limits.maxSamplerAnisotropy)
        : 1.0f;
    if (mip_mode == 0u) {
        info.minLod = 0.0f;
        info.maxLod = 0.0f;
    } else {
        info.minLod = min_lod;
        info.maxLod = max_lod > min_lod ? max_lod : min_lod;
    }
    VkSampler sampler = VK_NULL_HANDLE;
    vk::check(vkCreateSampler(context.device(), &info, nullptr, &sampler), "sampler");
    samplers_.emplace(cache_key, sampler);
    return sampler;
}

namespace {
constexpr SamplerKey kDefaultSamplerKey{1u | (1u << 2u) | (1u << 4u) | (5u << 5u), 0.0f, 32.0f, 0.0f};
}  // namespace

// A bound table's samplers (without descriptor indexing); the maps past `count` read the default sampler.
gpu::Table RendererVk::sampler_table_for(const SamplerKey* keys, unsigned count) {
    if (count == 0u) {
        return default_sampler_table_;
    }
    const RenderConfig cfg = get_render_config();
    const SamplerTableKey table_key = make_sampler_table_key(keys, count, cfg);
    if (const auto it = sampler_tables_.find(table_key); it != sampler_tables_.end()) {
        return gpu::Table{reinterpret_cast<std::uint64_t>(it->second)};
    }
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!free_sampler_tables_.empty()) {
        set = free_sampler_tables_.back();
        free_sampler_tables_.pop_back();
    } else {
        set = allocate_persistent_set(draw_layout_.sets[2]);
    }
    std::array<VkDescriptorImageInfo, vk::kBoundTableSlots> samplers{};
    for (unsigned i = 0; i < vk::kBoundTableSlots; ++i) {
        samplers[i] = {sampler_for(i < count ? keys[i] : kDefaultSamplerKey, cfg), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    }
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorCount = vk::kBoundTableSlots;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    write.pImageInfo = samplers.data();
    vkUpdateDescriptorSets(vk::Context::get().device(), 1, &write, 0, nullptr);
    sampler_tables_.emplace(table_key, set);
    return gpu::Table{reinterpret_cast<std::uint64_t>(set)};
}

// Between frames, with nothing recorded (core::renew_samplers): the samplers start again beside the old ones when the
// settings change, the array is nearly full (descriptor indexing) or half the device's maxSamplerAllocationCount is made
// (4000 on the Android baselines and on some desktop drivers): a new sampler array, or a new default table, every slot the
// default sampler (wrap, linear, mip point, every level), and the walker writes its lists and tables again
// (sampler_generation). What the frames in flight read goes to the retire ring. Samplers are made per key the game uses
// (the texture's own state: the frame's part of the bias is the programs', SamplerFrameBias) and per settings.
void RendererVk::reset_sampler_frame() {
    const RenderConfig cfg = get_render_config();
    const unsigned used = sampler_slots_.used();
    struct Samplers {
        RendererVk& renderer;
        const RenderConfig& cfg;
        [[nodiscard]] std::size_t samplers_made() const noexcept { return renderer.samplers_.size(); }
        void make_samplers(core::RetireRing& ring, unsigned slot, std::uint32_t config, bool all) {
            renderer.replace_samplers(ring, slot, cfg, config, all);
        }
    } samplers{*this, cfg};
    const std::size_t crowd = vk::Context::get().properties().limits.maxSamplerAllocationCount / 2u;
    bool restarted = false;
    if (core::renew_samplers(samplers, retire_ring_, frame_slot_,
                             {bindless_ ? &sampler_slots_ : nullptr, sampler_config_, sampler_slots_ready_, sampler_generation_},
                             sampler_config_key(cfg), bindless_ ? kSamplerHeapSlots : 0u,
                             bindless_ ? vk_detail::kSamplerFrameRoom : 0u, crowd, &restarted) &&
        restarted) {
        std::fprintf(stderr, "[samplers] %u of %u slots, %zu samplers made: new ones beside the old\n", used,
                     kSamplerHeapSlots, samplers_.size());
    }
}

// The old array's pool (or the old tables' sets) and the samplers of other settings (every one when `all`) go to the
// retire ring: destroyed, or free again, once this slot's fence has passed.
void RendererVk::replace_samplers(core::RetireRing& ring, unsigned slot, const RenderConfig& cfg, std::uint32_t config,
                                  bool all) {
    const VkDevice device = vk::Context::get().device();
    std::vector<VkSampler> gone;
    std::erase_if(samplers_, [&](const auto& entry) {
        if (!all && entry.first.config == config) {
            return false;
        }
        gone.push_back(entry.second);
        return true;
    });
    if (!gone.empty()) {
        ring.retire(slot, [device, gone = std::move(gone)] {
            for (const VkSampler sampler : gone) {
                vkDestroySampler(device, sampler, nullptr);
            }
        });
    }
    if (bindless_) {
        // The first array is the one made at the start; a start again makes its own.
        if (sampler_slots_ready_ && bindless_pool_ != VK_NULL_HANDLE) {
            ring.retire(slot, [device, pool = bindless_pool_] { vkDestroyDescriptorPool(device, pool, nullptr); });
            bindless_pool_ = VK_NULL_HANDLE;
            bindless_samplers_ = VK_NULL_HANDLE;
            make_sampler_array();
        }
        fill_sampler_array(sampler_for(kDefaultSamplerKey, cfg));
        return;
    }
    // Bound tables: their sets are written again as the walker asks for them, once the frames in flight are past them.
    std::vector<VkDescriptorSet> sets;
    sets.reserve(sampler_tables_.size());
    for (const auto& [key, set] : sampler_tables_) {
        sets.push_back(set);
    }
    sampler_tables_.clear();
    if (!sets.empty()) {
        ring.retire(slot, [this, sets = std::move(sets)] {
            free_sampler_tables_.insert(free_sampler_tables_.end(), sets.begin(), sets.end());
        });
    }
    std::array<SamplerKey, vk::kBoundTableSlots> keys{};
    keys.fill(kDefaultSamplerKey);
    default_sampler_table_ = sampler_table_for(keys.data(), vk::kBoundTableSlots);
}

void RendererVk::make_sampler_array() {
    const VkDevice device = vk::Context::get().device();
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLER, vk::kBindlessSamplerSlots};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    pool.maxSets = 1;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    vk::check(vkCreateDescriptorPool(device, &pool, nullptr, &bindless_pool_), "sampler array descriptor pool");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = bindless_pool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &draw_layout_.sets[2];
    vk::check(vkAllocateDescriptorSets(device, &allocate, &bindless_samplers_), "sampler array descriptor set");
}

namespace {
// A material's constants as a binding sees them: vk::kMaterialConstantRange, cut to the device's limit.
[[nodiscard]] VkDeviceSize material_constant_bytes() {
    return std::min<VkDeviceSize>(vk::kMaterialConstantRange, vk::Context::get().properties().limits.maxUniformBufferRange);
}
}  // namespace

// The constants stand-in (renderer_vk.cpp, core/constants_standin.h) is kMaterialConstantRange bytes: the view's binding too.
static_assert(sizeof(core::ViewRows) <= vk::kMaterialConstantRange, "the constants stand-in covers the view's binding");

VkDescriptorSet RendererVk::constants_set(const VkBuffer* buffers, gpu::Address rows, gpu::Address instances,
                                          gpu::Address lists) {
    std::unique_lock<std::mutex> lock(constants_mutex_, std::defer_lock);
    if (recording_parallel_.load(std::memory_order_acquire)) {
        lock.lock();
    }
    for (const ConstantsKey& key : constants_sets_) {
        if (key.rows == rows && key.instances == instances && key.lists == lists && key.buffers[0] == buffers[0] &&
            key.buffers[1] == buffers[1] && key.buffers[2] == buffers[2]) {
            return key.set;
        }
    }
    const VkDevice device = vk::Context::get().device();
    const VkDescriptorSet set = allocate_frame_set(draw_layout_.sets[0]);
    const vk::Context::BufferOffset rows_at = vk::Context::get().resolve(rows);
    const vk::Context::BufferOffset instances_at = vk::Context::get().resolve(instances);
    // A dynamic binding's range must fit at every offset: the upload memory has room past its end.
    // The texture lists (descriptor indexing only); a draw without them reads the instance table there, never indexing it.
    const vk::Context::BufferOffset lists_at = lists != 0u ? vk::Context::get().resolve(lists) : instances_at;
    const VkDescriptorBufferInfo infos[6] = {
        {buffers[0], 0u, sizeof(core::ViewRows)},
        {buffers[1], 0u, material_constant_bytes()},
        {buffers[2], 0u, material_constant_bytes()},
        {rows_at.buffer, rows_at.offset, VK_WHOLE_SIZE},
        {instances_at.buffer, instances_at.offset, VK_WHOLE_SIZE},
        {lists_at.buffer, lists_at.offset, VK_WHOLE_SIZE},
    };
    const std::uint32_t bindings = bindless_ ? 6u : 5u;
    VkWriteDescriptorSet writes[6]{};
    for (std::uint32_t i = 0; i < bindings; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1u;
        writes[i].descriptorType = i < 3u ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &infos[i];
    }
    vkUpdateDescriptorSets(device, bindings, writes, 0u, nullptr);
    constants_sets_.push_back({{buffers[0], buffers[1], buffers[2]}, rows, instances, lists, set});
    return set;
}

// `pass`: the pass the texture is written in where its format does not say (frame generation's HUD-less target, whose 10-bit
// format is also the scene's copies').
VkFramebuffer RendererVk::framebuffer_for(vk::Texture& texture, VkRenderPass pass) {
    if (texture.framebuffer == VK_NULL_HANDLE) {
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        // A target in the swap chain's format other than RGBA8 (frame generation's HUD-less) takes the HUD-less pass.
        info.renderPass = texture.format == vk::kSceneColorFormat         ? color_pass_
                          : texture.format == VK_FORMAT_R16G16B16A16_SFLOAT ? color_pass_wide_
                          : texture.format == depth_copy_format_           ? depth_copy_pass_
                          : texture.format != VK_FORMAT_R8G8B8A8_UNORM && texture.format == present_pass_format_ &&
                                    hudless_pass_ != VK_NULL_HANDLE
                              ? hudless_pass_
                              : rgba8_pass_;
        if (pass != VK_NULL_HANDLE) {
            info.renderPass = pass;
        }
        info.attachmentCount = 1;
        info.pAttachments = &texture.target_view;
        info.width = texture.width;
        info.height = texture.height;
        info.layers = 1;
        vk::check(vkCreateFramebuffer(vk::Context::get().device(), &info, nullptr, &texture.framebuffer),
                  "copy framebuffer");
    }
    return texture.framebuffer;
}

void RendererVk::transition_scene_for_sampling(VkCommandBuffer commands, bool depth, VkImage color_image) {
    if (depth) {
        resolve_scene_depth(commands);
        image_barrier(commands, live_->depth->image, depth_aspects(depth_format_),
                      VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kDepthSampleLayout,
                      VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    } else {
        image_barrier(commands, color_image != VK_NULL_HANDLE ? color_image : live_->color->image,
                      VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
}

void RendererVk::transition_scene_to_attachment(VkCommandBuffer commands, bool depth, VkImage color_image) {
    if (depth) {
        image_barrier(commands, live_->depth->image, depth_aspects(depth_format_), kDepthSampleLayout,
                      VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    } else {
        image_barrier(commands, color_image != VK_NULL_HANDLE ? color_image : live_->color->image,
                      VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    }
}

// The conversion blit (scene_conversion_shader_source): a full-screen triangle into `dest`, sampling the scene target colour
// or depth. The scene target leaves its attachment layout for the read and returns; `dest` ends shader-readable.
void RendererVk::record_conversion_blit(vk::Texture& dest, unsigned dest_w, unsigned dest_h, std::uint8_t copy_format,
                                        float src_x, float src_y, float step_x, float step_y, vk::Texture* source) {
    end_scene_pass();
    const VkCommandBuffer commands = commands_;
    if (source == nullptr) {
        transition_scene_for_sampling(commands, false);
    }
    // The frame shown keeps the scene's light past white in an RGBA16F picture (float_scene_).
    const bool wide = dest.format == VK_FORMAT_R16G16B16A16_SFLOAT;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = wide ? color_pass_wide_ : color_pass_;
    begin.framebuffer = framebuffer_for(dest);
    begin.renderArea = {{0, 0}, {dest_w, dest_h}};
    vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0.0f, static_cast<float>(dest_h), static_cast<float>(dest_w),
                              -static_cast<float>(dest_h), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {dest_w, dest_h}};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
    // A display copy one scene target pixel to one display picture pixel without gamma: its filter alone (display_filter_shader_source).
    const bool display_filter = copy_format == kCopyLayoutDisplay &&
                                step_x == 1.0f && step_y == 1.0f &&
                                (wide ? display_filter_pipeline_wide_ : display_filter_pipeline_) != VK_NULL_HANDLE;
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      display_filter ? (wide ? display_filter_pipeline_wide_ : display_filter_pipeline_)
                                     : (wide ? conversion_pipeline_wide_ : conversion_pipeline_));
    VkDescriptorSet input = VK_NULL_HANDLE;
    if (source != nullptr) {
        input = allocate_frame_set(utility_set_layout_);
        write_conversion_input(input, source->view);
    } else {
        input = scene_color_source();
    }
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, utility_layout_, 0, 1, &input, 0, nullptr);
    // The source is the bound target: its drawn part (dynamic resolution's rectangle) bounds every sample.
    const VkExtent2D part = scene_part();
    const SceneConversionShaderConstants constants = make_scene_conversion_constants(
        copy_format, src_x, src_y, step_x, step_y, static_cast<float>(part.width), static_cast<float>(part.height));
    vkCmdPushConstants(commands, utility_layout_, kPushStages, 0, sizeof(constants), &constants);
    vkCmdDraw(commands, 3, 1, 0, 0);
    vkCmdEndRenderPass(commands);
    dest.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (source == nullptr) {
        transition_scene_to_attachment(commands, false);
    }
    reset_draw_bindings();
    bind_scene();
}

bool RendererVk::can_trade_scene() const noexcept {
    return !frame_generation_running() && live_->color &&
           !output_scene_active_ && !target_pass_active_ &&
           live_->samples <= 1u && !wide_live_ && !layer2d_live_;
}

// The game is given the picture whole: only where the frame is all of the scene target.
bool RendererVk::can_take_scene() const noexcept {
    return can_trade_scene() && *live_map_ == *live_extent_;
}

void RendererVk::apply_dynamic_resolution() {
    // 2D-only pictures and anything drawn before the scene take the whole target; the main set is bound here, or held by
    // the output scene's swap.
    if (target_pass_active_ || wide_live_ || layer2d_live_) {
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

unsigned RendererVk::dynamic_resolution_floor() const {
    constexpr unsigned lowest = kResolutionSixteenths[kResolutionStepCount - 1u];
    if (!temporal_ || !temporal_mode() || scene_extent_.width == 0u) {
        return lowest;
    }
    const unsigned width = temporal_->smallest_render_width();
    if (width == 0u) {
        return lowest;
    }
    // The fewest sixteenths whose rectangle (rounded to the nearest pixel) is at least that wide.
    const unsigned sixteenths = static_cast<unsigned>(
        (static_cast<std::uint64_t>(width) * 16u + scene_extent_.width - 1u) / scene_extent_.width);
    return std::clamp(sixteenths, lowest, 16u);
}

void RendererVk::begin_scene_rectangle() {
    // The main scene target only, at the size the rectangle is taken from (a target pass, the output scene and the wide
    // scene are each their own size).
    if (display_ != nullptr || output_scene_active_ || target_pass_active_ || wide_live_ || layer2d_live_ || *live_extent_ != scene_extent_) {
        return;
    }
    if (rectangle_frame_ != frame_index_) {
        // Once a scene picture: the governor takes the scene pictures' GPU time against the picture's budget.
        rectangle_frame_ = frame_index_;
        scene_rectangle_ = dynamic_resolution_.picture_step(
            get_render_config(), live_resolution_inputs(display_refresh_hz_), scene_extent_, dynamic_resolution_floor(),
            frame_gpu_.scene_ema_ms(), frame_index_, samplers_.size());
    }
    if (!(scene_rectangle_.width <= live_extent_->width && scene_rectangle_.height <= live_extent_->height) ||
        scene_rectangle_.empty() || *live_map_ == scene_rectangle_) {
        return;
    }
    // An open pass keeps its render area (the whole target, which holds the rectangle); the next opens over the part.
    *live_map_ = scene_rectangle_;
    reset_draw_bindings();
    bind_scene();
}

bool RendererVk::publish_scene_depth_copy(std::uint64_t key, TextureStore& textures) {
    const GpuPassScope pass{*this, GpuPass::FramePass};
    const FrameExtent extent = frame_pass_extent(*live_extent_);
    if (extent.width == 0u || extent.height == 0u || depth_copy_pipeline_ == VK_NULL_HANDLE || !live_->depth) {
        return false;
    }
    // Its own key beside the colour captures' (channels in bits 48 and up, at most 4): freed with the texture's id.
    const std::uint64_t dest_key = static_cast<std::uint64_t>(static_cast<std::uint32_t>(key)) | (0xFFull << 48u);
    FramePassTarget& dest = frame_pass_targets_[dest_key];
    if (!dest.texture || dest.width != extent.width || dest.height != extent.height) {
        if (dest.texture) {
            retire(std::move(dest.texture));
        }
        dest.texture = vk::Context::get().create_texture(extent.width, extent.height, 1u, depth_copy_format_,
                                                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                                         true, "scene depth picture");
        if (!dest.texture) {
            frame_pass_targets_.erase(dest_key);
            return false;
        }
        dest.width = extent.width;
        dest.height = extent.height;
    }
    end_scene_pass();
    const VkCommandBuffer commands = commands_;
    resolve_scene_depth(commands);
    const VkImageAspectFlags aspects = depth_aspects(depth_format_);
    image_barrier(commands, live_->depth->image, aspects, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    // The whole picture is written (the pass drops what it held and ends shader-readable).
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = depth_copy_pass_;
    begin.framebuffer = framebuffer_for(*dest.texture);
    begin.renderArea = {{0, 0}, {extent.width, extent.height}};
    vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0.0f, static_cast<float>(extent.height), static_cast<float>(extent.width),
                              -static_cast<float>(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {extent.width, extent.height}};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_copy_pipeline_);
    const VkDescriptorSet source = allocate_frame_set(utility_set_layout_);
    write_conversion_input(source, live_->depth->view);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, utility_layout_, 0, 1, &source, 0, nullptr);
    const VkExtent2D part = scene_part();
    const FramePassGeometry sampling = frame_pass_geometry(extent.width, extent.height, *live_map_);
    const SceneConversionShaderConstants constants =
        make_scene_conversion_constants(0u, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y,
                                        static_cast<float>(part.width), static_cast<float>(part.height));
    vkCmdPushConstants(commands, utility_layout_, kPushStages, 0, sizeof(constants), &constants);
    vkCmdDraw(commands, 3, 1, 0, 0);
    vkCmdEndRenderPass(commands);
    dest.texture->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    image_barrier(commands, live_->depth->image, aspects, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    reset_draw_bindings();
    bind_scene();
    return publish_picture(key, extent.width, extent.height, dest.texture, 0u, textures);
}

bool RendererVk::take_scene(std::uint64_t key, gpu::TextureRef fresh, TextureStore& textures, gpu::TextureRef& released) {
    end_scene_pass();
    if (const auto it = pictures_.find(key); it != pictures_.end()) {
        released = it->second.viewed;
    }
    gpu::TextureRef picture = swap_scene_color(std::move(fresh));
    const FrameExtent size = frame_pass_extent(*live_extent_);
    return publish_picture(key, size.width, size.height, std::move(picture), 0u, textures);
}

void RendererVk::open_frame_for_pass(std::uint64_t color_key, std::uint8_t channels, std::uint64_t depth_key,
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
    const VkCommandBuffer commands = commands_;
    const FrameExtent size = frame_pass_extent(*live_map_);
    if (color_key != 0u) {
        transition_scene_for_sampling(commands, false);
        (void)publish_picture(color_key, size.width, size.height, live_->color, channels, textures);
    }
    if (depth_key != 0u) {
        // Materials read their textures in the shader-read layout (TextureBackend).
        resolve_scene_depth(commands);
        image_barrier(commands, live_->depth->image, depth_aspects(depth_format_),
                      VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        (void)publish_picture(depth_key, size.width, size.height, live_->depth, 0u, textures);
    }
    frame_pass_color_key_ = color_key;
    frame_pass_depth_key_ = depth_key;
}

void RendererVk::close_frame_for_pass(TextureStore& textures) {
    const VkDevice device = vk::Context::get().device();
    const VkCommandBuffer commands = commands_;
    for (const std::uint64_t key : {frame_pass_color_key_, frame_pass_depth_key_}) {
        if (key == 0u) {
            continue;
        }
        if (const auto it = pictures_.find(key); it != pictures_.end()) {
            textures.retire_view(it->second.view, std::move(it->second.viewed));
            if (it->second.sampled != VK_NULL_HANDLE) {
                const VkImageView old = it->second.sampled;
                vk::Context::get().defer([device, old] { vkDestroyImageView(device, old, nullptr); });
            }
            pictures_.erase(it);
        }
    }
    if (frame_pass_color_key_ != 0u) {
        transition_scene_to_attachment(commands, false);
    }
    if (frame_pass_depth_key_ != 0u) {
        image_barrier(commands, live_->depth->image, depth_aspects(depth_format_), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    }
    frame_pass_color_key_ = 0u;
    frame_pass_depth_key_ = 0u;
    reset_draw_bindings();
}

gpu::TextureRef RendererVk::swap_scene_color(gpu::TextureRef fresh, bool preserve_fresh) {
    const GpuPassScope pass{*this, GpuPass::DisplayCopy};
    end_scene_pass();
    vk::Texture& picture = *live_->color;
    if (fresh && (fresh->width != picture.width || fresh->height != picture.height ||
                  fresh->format != picture.format || fresh->target_view == VK_NULL_HANDLE ||
                  (fresh->usage & picture.usage) != picture.usage)) {
        retire(std::move(fresh));
        preserve_fresh = false;
    }
    if (!fresh) {
        fresh = vk::Context::get().create_texture(
            picture.width, picture.height, 1u, picture.format,
            picture.usage,
            true, "scene target color");
        preserve_fresh = false;
        if (!fresh) {
            // Out of memory, reported as such (crash::classify); a lost device fails the frame's submit and is borne there.
            throw std::runtime_error(galaxy::crash::gpu_allocation_failure("the scene target colour", false));
        }
    }
    const VkCommandBuffer commands = commands_;
    // The frame becomes a picture: shader-readable, as presentation or bloom compute reads it.
    image_barrier(commands, picture.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
    picture.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    // The idle picture becomes the scene target's colour (discarding stale pixels) or restores a preserved scene.
    image_barrier(commands, fresh->image, VK_IMAGE_ASPECT_COLOR_BIT,
                  preserve_fresh ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                  preserve_fresh ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    fresh->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    gpu::TextureRef handed = std::move(live_->color);
    live_->color = std::move(fresh);
    live_->turned = true;
    turn_source_ = VK_NULL_HANDLE;
    reset_draw_bindings();
    bind_scene();
    return handed;
}

VkFramebuffer RendererVk::scene_framebuffer() {
    const bool multisampled = live_->samples > 1u;
    if (!live_->turned) {
        return live_->framebuffer;
    }
    vk::Texture& color = *live_->color;
    if (color.scene_framebuffer == VK_NULL_HANDLE || color.scene_depth_serial != live_->depth_serial) {
        const VkDevice device = vk::Context::get().device();
        if (color.scene_framebuffer != VK_NULL_HANDLE) {
            const auto old = color.scene_framebuffer;
            vk::Context::get().defer([device, old] { vkDestroyFramebuffer(device, old, nullptr); });
            color.scene_framebuffer = VK_NULL_HANDLE;
        }
        const auto make = [&] {
            const bool ms = multisampled;
            const VkImageView views[] = {ms ? live_->ms_color->target_view : color.target_view,
                ms ? live_->ms_depth->target_view : live_->depth->target_view, color.target_view};
            VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            // The wide scene's own pass for its images (its colour format), as ensure_wide_set makes its framebuffer.
            info.renderPass = draw_layout_.pass_for((ms ? scene_samples_log2() : 0u) | (live_->wide ? kSceneVariantHdr : 0u), false);
            info.attachmentCount = ms ? 3u : 2u;
            info.pAttachments = views;
            info.width = color.width;
            info.height = color.height;
            info.layers = 1u;
            VkFramebuffer made = VK_NULL_HANDLE;
            vk::check(vkCreateFramebuffer(device, &info, nullptr, &made), "scene framebuffer (handed over)");
            return made;
        };
        color.scene_framebuffer = make();
        color.scene_depth_serial = live_->depth_serial;
    }
    return color.scene_framebuffer;
}

VkDescriptorSet RendererVk::scene_color_source() {
    if (!live_->turned) {
        return live_->color_source;
    }
    if (turn_source_ == VK_NULL_HANDLE || turn_source_image_ != live_->color.get() || turn_source_frame_ != frame_index_ ||
        frame_ != &frames_[frame_slot_]) {
        turn_source_ = allocate_frame_set(utility_set_layout_);
        write_conversion_input(turn_source_, live_->color->view);
        turn_source_image_ = live_->color.get();
        turn_source_frame_ = frame_index_;
    }
    return turn_source_;
}

bool RendererVk::draw_frame_pass(const FramePassRequest& params, TextureStore& textures, vk::Texture* source) {
    if (params.channels == kCopyLayoutDisplay) {
        end_layer_2d();  // the frame shown: the 2D layer's pixels in the float scene first
    }
    const GpuPassScope pass{*this, GpuPass::FramePass};
    ++gpu_window_.copies;
    // The picture is the bound target's allocated size whatever part of it the frame is drawn in (dynamic resolution's
    // rectangle, resampled into it below): its texture is not made again at each step.
    const FrameExtent extent = frame_pass_extent(*live_extent_);
    const unsigned w = extent.width;
    const unsigned h = extent.height;
    if (w == 0u || h == 0u) {
        return false;
    }
    // Keyed by the texture, the frame shown apart.
    const std::uint8_t layout = frame_copy_layout(params.channels);
    const std::uint64_t dest_key = static_cast<std::uint64_t>(params.key) | (static_cast<std::uint64_t>(layout) << 48u);
    FramePassTarget& dest = frame_pass_targets_[dest_key];
    // A single-sample scene target of the capture's size and format: the copy would write each pixel as
    // it is (one target pixel to one picture pixel, sampled at its centre). The capture takes the scene target's image
    // instead, and the scene goes on in the capture's last image with the frame drawn back into it as the pass opens
    // (the bloom composite's kind 0 loads each pixel and its alpha). On a tiled GPU the frame is stored once and read once,
    // where the copy stored it, read it, wrote the capture and loaded the scene target again. Not in a scene drawn with a
    // motion or reactive target (its draws open a pass of their own, which would load the frame again).
    if (source == nullptr && layout == 0u && can_take_scene() && scene_pass_aux_ == 0u && live_->color->width == w &&
        live_->color->height == h && live_->color->format == vk::kSceneColorFormat) {
        end_scene_pass();
        const VkRenderPass scene_pass = draw_layout_.pass_for(scene_variant(), false);
        const unsigned samples_log2 = scene_samples_log2();
        if (bloom_.prepare_draw_back(commands_, scene_pass, samples_log2)) {
            // The last capture's image, or one made for it (swap_scene_color: one of another size or use is retired).
            gpu::TextureRef picture = swap_scene_color(std::move(dest.texture));
            dest.texture = picture;
            dest.width = w;
            dest.height = h;
            // The colour opens unloaded: the draw writes every pixel. The depth loads.
            begin_scene_pass_with(0u, nullptr, true);
            bloom_.draw_back(commands_, scene_pass, samples_log2,
                             [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); }, *picture, w, h);
            if (::galaxy::diagnosing(::galaxy::kDiagnoseFramePassSplit)) {
                // No timestamp splits a pass on a tiled GPU: the test ends it here and opens it again, loading the frame.
                end_scene_pass("draw_back");
                begin_scene_pass_with(0u, nullptr, false, "after_draw_back");
            }
            reset_draw_bindings();
            bind_scene();
            return publish_frame_pass(params, std::move(picture), textures);
        }
    }
    // The frame shown keeps the scene's light past white with HDR output (float_scene_); a texture the game reads is
    // levels, as its copies always were.
    const VkFormat dest_format = (params.channels == kCopyLayoutDisplay || params.wide) && float_scene_
                                     ? VK_FORMAT_R16G16B16A16_SFLOAT
                                     : vk::kSceneColorFormat;
    if (static bool said = false; !said && params.wide && float_scene_) {
        said = true;  // the tests' word that a view's copy keeps the light past white
        std::fprintf(stderr, "[viewport] a view's picture keeps the light past white\n");
    }
    if (!dest.texture || dest.width != w || dest.height != h || dest.texture->format != dest_format) {
        if (dest.texture) {
            retire(std::move(dest.texture));
        }
        dest.texture = vk::Context::get().create_texture(
            w, h, 1u, dest_format,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            true, nullptr);
        if (!dest.texture) {
            frame_pass_targets_.erase(dest_key);
            static std::atomic<unsigned> reported{0u};
            if (reported.fetch_add(1u, std::memory_order_relaxed) < 8u) {
                std::cerr << "[frame-pass] destination allocation failed size=" << w << 'x' << h
                          << "; copy skipped\n";
            }
            return false;
        }
        dest.width = w;
        dest.height = h;
    }
    FramePassTarget& current = dest;
    vk::Texture& texture = *current.texture;
    const FramePassGeometry sampling = frame_pass_geometry(w, h, *live_map_);
    if (frame_copy_by_transfer(source == nullptr, layout)) {
        // The drawn part of the scene target is read by a transfer, so the target is never sampled. A part of the picture's
        // size is copied onto the picture (a float scene's clamped to its levels, as the draw ends them). A smaller one is
        // resampled: a linear blit need not clamp at the part's edge, so the part is copied as it is into a second picture
        // of the scene's size and format, and the conversion draw reads that.
        const VkExtent2D part = scene_part();
        const bool whole = part.width == w && part.height == h;
        vk::Texture& scene = *live_->color;
        FramePassTarget* aside = nullptr;
        if (!whole) {
            aside = &frame_pass_targets_[dest_key ^ (0xFEull << 48u)];
            if (!aside->texture || aside->texture->width != scene.width || aside->texture->height != scene.height ||
                aside->texture->format != scene.format) {
                if (aside->texture) {
                    retire(std::move(aside->texture));
                }
                aside->texture = vk::Context::get().create_texture(
                    scene.width, scene.height, 1u, scene.format,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, true, "scene part picture");
                if (!aside->texture) {
                    frame_pass_targets_.erase(dest_key ^ (0xFEull << 48u));
                    return false;
                }
            }
        }
        vk::Texture& to = whole ? texture : *aside->texture;
        end_scene_pass();
        image_barrier(commands_, scene.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ColorWrite, gpu::Use::CopySource,
                      gpu::Contents::Keep, 1u);
        image_barrier(commands_, to.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ShaderRead, gpu::Use::CopyDest,
                      gpu::Contents::Discard, 1u);
        VkImageBlit region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.srcOffsets[1] = region.dstOffsets[1] = {static_cast<std::int32_t>(part.width),
                                                       static_cast<std::int32_t>(part.height), 1};
        vkCmdBlitImage(commands_, scene.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
        image_barrier(commands_, scene.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::CopySource, gpu::Use::ColorWrite,
                      gpu::Contents::Keep, 1u);
        image_barrier(commands_, to.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::CopyDest, gpu::Use::ShaderRead,
                      gpu::Contents::Keep, 1u);
        to.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (whole) {
            reset_draw_bindings();
            bind_scene();
        } else {
            record_conversion_blit(texture, w, h, layout, sampling.src_x, sampling.src_y, sampling.step_x,
                                   sampling.step_y, &to);
        }
    } else {
        record_conversion_blit(texture, w, h, layout, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y,
                               source);
    }
    return publish_frame_pass(params, current.texture, textures);
}

bool RendererVk::draw_shown_frame_pass(const FramePassRequest& params, const DisplayTexture& shown, TextureStore& textures) {
    if (!shown.texture || output_scene_active_ || target_pass_active_ || wide_live_ || layer2d_live_) {
        return draw_frame_pass(params, textures);
    }
    vk::Texture& picture = *shown.texture;
    const auto fits = [&](const gpu::TextureRef& color) {
        return color && color != shown.texture && color->width == picture.width && color->height == picture.height &&
               color->format == picture.format;
    };
    // An upscaler's frame is the scene's alone at the render size here: the picture is the output scene target's size.
    const bool output = !fits(live_->color);
    if (picture.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || (output && !fits(alt_scene_.color))) {
        return draw_frame_pass(params, textures);
    }
    if (output) {
        swap_scene_sets();
    }
    // The picture stays the display's (shader-readable, as presentation reads it): the copy reads it where it is.
    const bool made = draw_frame_pass(params, textures, &picture);
    if (output) {
        swap_scene_sets();
    }
    return made;
}

void RendererVk::finish_pictures() {
    gpu_drains::end_play("vulkan");
    wait_for_gpu_idle();
    debug_log_backbuffer_readback();
    wait_picture_files();
}

void RendererVk::set_debug_capture_paths(std::string backbuffer_ppm_path) {
    if (display_ != nullptr) {
        display_capture(std::move(backbuffer_ppm_path));
        return;
    }
    backbuffer_capture_path_ = std::move(backbuffer_ppm_path);
}

std::shared_ptr<vk::Buffer> RendererVk::capture_buffer(std::uint64_t bytes, const char* name) {
    std::shared_ptr<vk::Buffer> readback =
        captures_.spare([bytes](const std::shared_ptr<vk::Buffer>& kept) { return kept->size >= bytes; });
    if (!readback) {
        readback = vk::Context::get().create_readback_buffer(bytes, name);
    }
    if (!readback) {
        std::cerr << "[capture] no readback for the " << name << " (" << bytes << " bytes): the picture is not written\n";
    }
    return readback;
}

bool RendererVk::debug_copy_selected_display_to_readback(const DisplayTexture& source) {
    if (backbuffer_capture_path_.empty() || !source.texture || source.width == 0u || source.height == 0u) {
        return false;
    }
    vk::Texture& texture = *source.texture;
    const bool ten_bit = texture.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    const bool wide = texture.format == VK_FORMAT_R16G16B16A16_SFLOAT;  // the float scene's (HDR output)
    // The picture's rows (a handed-over scene target is taller); the formats the display pictures have.
    if ((!ten_bit && !wide && texture.format != VK_FORMAT_R8G8B8A8_UNORM) || texture.width < source.width ||
        texture.height < source.height) {
        return false;
    }
    const unsigned pitch = source.width * (wide ? 8u : 4u);
    std::shared_ptr<vk::Buffer> readback = capture_buffer(static_cast<std::uint64_t>(pitch) * source.height, "display picture capture");
    if (!readback) {
        return false;
    }
    image_barrier(commands_, texture.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::PixelRead, gpu::Use::CopySource);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {source.width, source.height, 1};
    vkCmdCopyImageToBuffer(commands_, texture.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback->buffer, 1, &region);
    image_barrier(commands_, texture.image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::CopySource, gpu::Use::PixelRead);
    say_capture_sizes(live_map_->width, live_map_->height, source.width, source.height, host_window::backbuffer_width,
                      host_window::backbuffer_height);
    captures_.recorded({std::move(readback), 0u, backbuffer_capture_path_ + ".display.ppm", source.width, source.height, pitch,
                        wide ? Captures::Form::Half : ten_bit ? Captures::Form::TenBit : Captures::Form::Rgba8});
    return true;
}

void RendererVk::debug_log_backbuffer_readback() {
    captures_.finished(completed_fence_value(), [](Captures::Capture& capture) {
        vk::Context::get().invalidate(*capture.readback);
        if (capture.screenshot) {
            screenshot::deliver(capture.width, capture.height, reinterpret_cast<const std::uint8_t*>(capture.readback->mapped),
                                capture.pitch);
            return;
        }
        write_capture_rows(std::move(capture.path), reinterpret_cast<const std::uint8_t*>(capture.readback->mapped),
                           capture.width, capture.height, capture.pitch, capture.form);
    });
}


bool RendererVk::interpolation_mode() const {
    const RenderConfig cfg = get_render_config();
    const double rate = present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval, display_refresh_hz_);
    if (temporal_mode() && temporal_interp_hold_.held()) {
        return false;
    }
    return interpolated_frames_per_game_frame(rate) != 0u;
}

void RendererVk::suspend_temporal_interpolation(double ms_per_frame) {
    if (temporal_interp_hold_.held()) {
        return;
    }
    temporal_interp_hold_.hold(galaxy::qpc_to_ns(galaxy::qpc_now()));
    temporal_interp_key_ = temporal_interp_key();
    std::cerr << "[interp] temporal upscaling of generated frames off: " << ms_per_frame
              << " ms GPU per presented frame; tried again in " << temporal_interp_hold_.wait_ns() / 1000000000 << " s\n";
}

RendererVk::TemporalInterpKey RendererVk::temporal_interp_key() const {
    const RenderConfig cfg = get_render_config();
    TemporalInterpKey key{};
    key.upscaler = cfg.upscaler;
    key.quality = cfg.temporal_quality;
    key.scene_map = scene_extent_;  // the render scene target's size (a dynamic resolution step is not a new key)
    key.output_map = upscale_output_;
    key.max_fps = presented_max_fps(cfg);
    key.vsync = cfg.vsync_interval;
    key.refresh_hz = display_refresh_hz_;
    return key;
}

}  // namespace galaxy::render
