// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RendererMtl: the scene target's sets, the scene pass, clears, target passes and pictures, the renderer's own
// pipelines. As vk/renderer_vk_frame.cpp's first half; where Vulkan changes an image's layout Metal needs nothing.
#include "renderer_mtl_internal.h"

#include "galaxy/crash_report.h"
#include "galaxy/host_extension.h"
#include "galaxy/display_aspect.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/dynamic_resolution_live.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/render/idle_clock.h"
#include "galaxy/render/resolution_fit.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "render/core/frame_core.h"

#include <nebula_frame_list.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace galaxy::render {

using namespace mtl_detail;

std::size_t RendererMtl::UtilityKeyHasher::operator()(const UtilityKey& key) const noexcept {
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    mix(static_cast<std::uint64_t>(key.vertex));
    mix(static_cast<std::uint64_t>(key.fragment));
    for (const mtl::Format format : key.colors) {
        mix(static_cast<std::uint64_t>(format));
    }
    mix(key.color_count);
    mix(key.write_mask);
    mix(key.samples);
    mix(key.depth ? 1u : 0u);
    mix(static_cast<std::uint64_t>(key.blend));
    return static_cast<std::size_t>(hash);
}

// ---- the renderer's own pipelines ----

mtl::Object RendererMtl::utility_function(mtl::UtilityShader shader) {
    mtl::Object& function = utility_functions_[static_cast<std::size_t>(shader)];
    if (function != nullptr) {
        return function;
    }
    // From utility.metallib, taken at the renderer's start (prepare_renderer_functions): here a lookup.
    function = mtl::renderer_function(mtl::utility_msl(shader));
    if (function == nullptr) {
        throw std::runtime_error(std::string("a renderer shader could not be made: ") +
                                 mtl::utility_function_name(mtl::utility_msl(shader)).text);
    }
    return function;
}

mtl::Object RendererMtl::utility_pipeline(const UtilityKey& key) {
    if (const auto it = utility_pipelines_.find(key); it != utility_pipelines_.end()) {
        return it->second;
    }
    @autoreleasepool {
        MTLRenderPipelineDescriptor* const descriptor = [MTLRenderPipelineDescriptor new];
        descriptor.vertexFunction = (__bridge id<MTLFunction>)utility_function(key.vertex);
        descriptor.fragmentFunction = (__bridge id<MTLFunction>)utility_function(key.fragment);
        for (unsigned i = 0; i < key.color_count; ++i) {
            descriptor.colorAttachments[i].pixelFormat = static_cast<MTLPixelFormat>(key.colors[i]);
            descriptor.colorAttachments[i].writeMask = i == 0u ? key.write_mask : MTLColorWriteMaskNone;
        }
        if (key.blend != UtilityBlend::None) {
            // As Vulkan's (renderer_vk.cpp create_utility_pipeline): the colour times the output, plus it, or the output
            // over it by its alpha; the target's alpha kept in each.
            MTLRenderPipelineColorAttachmentDescriptor* const target = descriptor.colorAttachments[0];
            target.blendingEnabled = YES;
            target.sourceRGBBlendFactor = key.blend == UtilityBlend::Multiply ? MTLBlendFactorZero
                                        : key.blend == UtilityBlend::Add      ? MTLBlendFactorOne
                                                                              : MTLBlendFactorSourceAlpha;
            target.destinationRGBBlendFactor = key.blend == UtilityBlend::Multiply ? MTLBlendFactorSourceColor
                                             : key.blend == UtilityBlend::Add      ? MTLBlendFactorOne
                                                                                   : MTLBlendFactorOneMinusSourceAlpha;
            target.rgbBlendOperation = MTLBlendOperationAdd;
            target.sourceAlphaBlendFactor = MTLBlendFactorZero;
            target.destinationAlphaBlendFactor = MTLBlendFactorOne;
            target.alphaBlendOperation = MTLBlendOperationAdd;
        }
        if (key.depth) {
            descriptor.depthAttachmentPixelFormat = static_cast<MTLPixelFormat>(draw_layout_.depth);
            descriptor.stencilAttachmentPixelFormat = static_cast<MTLPixelFormat>(draw_layout_.depth);
        }
        descriptor.rasterSampleCount = key.samples;
        NSError* error = nil;
        id<MTLRenderPipelineState> const made = [metal_device() newRenderPipelineStateWithDescriptor:descriptor error:&error];
        if (made == nil) {
            throw std::runtime_error(std::string("a renderer pipeline could not be made: ") +
                                     (error != nil ? error.localizedDescription.UTF8String : ""));
        }
        const mtl::Object pipeline = own(made);
        utility_pipelines_.emplace(key, pipeline);
        return pipeline;
    }
}

std::vector<unsigned> RendererMtl::scene_sample_counts() const {
    std::vector<unsigned> counts{1u};
    id<MTLDevice> const device = metal_device();
    for (unsigned samples = 2u; samples <= draw_layout_.max_samples; samples *= 2u) {
        if ([device supportsTextureSampleCount:samples]) {
            counts.push_back(samples);
        }
    }
    return counts;
}

// The pipelines a frame asks for whatever it draws, made at the start (on a worker, initialize), as Vulkan's
// create_utility_pipelines makes its own: the present's blit into the window's format, the depth copy, the depth
// resolve where the scene can be multisampled, and the scene pass's clears and copies (scene_pass_pipeline's keys with
// no extra targets) for each scene pass, 8-bit and wide colour at each sample count. A key beyond these (a picture's own
// format, a texture target's pass, a pass with extra targets) is made at its first use, from functions already taken.
// One that cannot be made here is logged and left to its first use, which reports it as it always has.
void RendererMtl::prepare_utility_pipelines() {
    const auto make = [this](const UtilityKey& key) {
        try {
            static_cast<void>(utility_pipeline(key));
        } catch (const std::exception& error) {
            std::fprintf(stderr, "[Renderer] not made at the start: %s\n", error.what());
        }
    };
    UtilityKey present;
    present.vertex = mtl::UtilityShader::PresentVs;
    present.fragment = mtl::UtilityShader::BlitPs;
    present.colors[0] = layer_.format;
    present.color_count = 1u;
    present.write_mask = static_cast<std::uint8_t>(kWriteAll);
    make(present);
    UtilityKey depth_copy;
    depth_copy.fragment = mtl::UtilityShader::DepthCopyPs;
    depth_copy.colors[0] = depth_copy_format_;
    depth_copy.color_count = 1u;
    depth_copy.write_mask = static_cast<std::uint8_t>(MTLColorWriteMaskRed);
    make(depth_copy);
    const std::vector<unsigned> counts = scene_sample_counts();
    if (counts.size() > 1u) {
        UtilityKey resolve;
        resolve.fragment = mtl::UtilityShader::DepthResolvePs;
        resolve.depth = true;
        make(resolve);
    }
    for (const unsigned samples : counts) {
        for (const mtl::Format color : {draw_layout_.scene_color, draw_layout_.wide_color}) {
            UtilityKey key;
            key.vertex = mtl::UtilityShader::BlitVs;
            key.colors[0] = color;
            key.color_count = 1u;
            key.samples = static_cast<std::uint8_t>(samples);
            key.depth = true;
            key.fragment = mtl::UtilityShader::ClearPs;
            key.write_mask = static_cast<std::uint8_t>(kWriteAll);
            make(key);
            key.fragment = mtl::UtilityShader::ClearDepthPs;
            key.write_mask = 0u;
            make(key);
            key.write_mask = static_cast<std::uint8_t>(kWriteAll);
            for (const mtl::UtilityShader copy : {mtl::UtilityShader::SceneConversionPs, mtl::UtilityShader::DisplayFilterPs}) {
                key.fragment = copy;
                make(key);
            }
        }
    }
}

mtl::Object RendererMtl::scene_pass_pipeline(mtl::UtilityShader fragment, std::uint8_t write_mask, UtilityBlend blend) {
    UtilityKey key;
    key.vertex = mtl::UtilityShader::BlitVs;
    key.fragment = fragment;
    key.colors[0] = target_pass_active_ ? draw_layout_.target_color : live_->half ? draw_layout_.wide_color : draw_layout_.scene_color;
    key.color_count = 1u;
    const unsigned aux = scene_pass_aux_;
    if (aux == 1u || aux_vis(aux) || aux == kAuxFirstInterface) {
        key.colors[key.color_count++] = draw_layout_.motion;
        if (aux != 1u) {
            key.colors[key.color_count++] = draw_layout_.vis;
        }
    } else if (aux == 2u || aux == 3u) {
        key.colors[key.color_count++] = draw_layout_.reactive;
    }
    if (aux == 3u) {
        key.colors[key.color_count++] = draw_layout_.layer;
        key.colors[key.color_count++] = draw_layout_.layer;
    }
    key.write_mask = write_mask;
    key.samples = static_cast<std::uint8_t>(aux != 0u ? 1u : live_->samples);
    key.depth = true;
    key.blend = blend;
    return utility_pipeline(key);
}

void RendererMtl::utility_draw(mtl::Object encoder, mtl::Object pipeline, DepthUse depth, std::uint32_t width,
                               std::uint32_t height, const gpu::Rect& scissor, const void* constants,
                               std::size_t constant_bytes, mtl::Object texture, const gpu::Rect* viewport) {
    const std::int64_t left = std::clamp<std::int64_t>(scissor.left, 0, width);
    const std::int64_t top = std::clamp<std::int64_t>(scissor.top, 0, height);
    const std::int64_t right = std::clamp<std::int64_t>(scissor.right, left, width);
    const std::int64_t bottom = std::clamp<std::int64_t>(scissor.bottom, top, height);
    if (right <= left || bottom <= top) {
        return;
    }
    id<MTLRenderCommandEncoder> const pass = pass_of(encoder);
    [pass setRenderPipelineState:(__bridge id<MTLRenderPipelineState>)pipeline];
    [pass setDepthStencilState:(__bridge id<MTLDepthStencilState>)depth_uses_[static_cast<std::size_t>(depth)]];
    [pass setCullMode:MTLCullModeNone];
    [pass setTriangleFillMode:MTLTriangleFillModeFill];
    [pass setDepthClipMode:MTLDepthClipModeClip];
    [pass setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];
    if (viewport != nullptr) {
        [pass setViewport:MTLViewport{static_cast<double>(viewport->left), static_cast<double>(viewport->top),
                                      static_cast<double>(viewport->right - viewport->left),
                                      static_cast<double>(viewport->bottom - viewport->top), 0.0, 1.0}];
    } else {
        [pass setViewport:MTLViewport{0.0, 0.0, static_cast<double>(width), static_cast<double>(height), 0.0, 1.0}];
    }
    [pass setScissorRect:MTLScissorRect{static_cast<NSUInteger>(left), static_cast<NSUInteger>(top),
                                        static_cast<NSUInteger>(right - left), static_cast<NSUInteger>(bottom - top)}];
    if (constants != nullptr && constant_bytes != 0u) {
        // The shaders' constants are one block of 64 bytes at most, read by either function.
        std::uint8_t block[64]{};
        std::memcpy(block, constants, std::min(constant_bytes, sizeof(block)));
        [pass setVertexBytes:block length:sizeof(block) atIndex:mtl::kUtilityPushBuffer];
        [pass setFragmentBytes:block length:sizeof(block) atIndex:mtl::kUtilityPushBuffer];
    }
    if (texture != nullptr) {
        [pass setFragmentTexture:texture_of(texture) atIndex:0];
        [pass setFragmentSamplerState:(__bridge id<MTLSamplerState>)linear_clamp_ atIndex:1];
    }
    [pass drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
}

mtl::Object RendererMtl::begin_color_pass(mtl::Object color, bool clear, const char* name) {
    @autoreleasepool {
        MTLRenderPassDescriptor* const descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
        descriptor.colorAttachments[0].texture = texture_of(color);
        descriptor.colorAttachments[0].loadAction = clear ? MTLLoadActionClear : MTLLoadActionDontCare;
        descriptor.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 1.0);
        descriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> const pass = [commands_of(commands_) renderCommandEncoderWithDescriptor:descriptor];
        if (name != nullptr) {
            pass.label = @(name);
        }
        return own(pass);
    }
}

void RendererMtl::end_own_pass(mtl::Object encoder) {
    [pass_of(encoder) endEncoding];
    mtl::release(encoder);
}

void RendererMtl::clear_textures(const mtl::Texture* const* textures, const float (*values)[4], unsigned count) {
    @autoreleasepool {
        MTLRenderPassDescriptor* const descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
        for (unsigned i = 0; i < count; ++i) {
            descriptor.colorAttachments[i].texture = texture_of(*textures[i]);
            descriptor.colorAttachments[i].loadAction = MTLLoadActionClear;
            descriptor.colorAttachments[i].clearColor = MTLClearColorMake(values[i][0], values[i][1], values[i][2], values[i][3]);
            descriptor.colorAttachments[i].storeAction = MTLStoreActionStore;
        }
        id<MTLRenderCommandEncoder> const pass = [commands_of(commands_) renderCommandEncoderWithDescriptor:descriptor];
        pass.label = @"clear";
        [pass endEncoding];
    }
}

// ---- scene sets ----

bool RendererMtl::create_scene_set(SceneSet& set, const FrameMap& map, unsigned samples, unsigned set_width,
                                   unsigned set_height, bool target) {
    mtl::Context& context = mtl::Context::get();
    const auto width = static_cast<std::uint32_t>(std::lround(static_cast<double>(set_width) * map.sx));
    const auto height = static_cast<std::uint32_t>(std::lround(static_cast<double>(set_height) * map.sy));
    // The scene's own in half floats for a denoiser that takes light (light_scene), the output set's not.
    const bool half = !target && light_scene_ && &set != &alt_scene_;
    const mtl::Format scene_color = half ? draw_layout_.wide_color : draw_layout_.scene_color;
    gpu::TextureRef color = context.create_texture(
        width, height, 1u, target ? draw_layout_.target_color : scene_color,
        mtl::kUseTarget | mtl::kUseSample | (scene_set_storage_ ? mtl::kUseWrite : 0u), mtl::Storage::Private,
        "scene target color");
    gpu::TextureRef depth = context.create_texture(width, height, 1u, draw_layout_.depth, mtl::kUseTarget | mtl::kUseSample,
                                                   mtl::Storage::Private, "scene target depth");
    if (!color || !depth) {
        std::cerr << "[Renderer] scene target " << width << 'x' << height << " allocation failed\n";
        return false;
    }
    gpu::TextureRef ms_color;
    gpu::TextureRef ms_depth;
    if (samples > 1u) {
        ms_color = context.create_texture(width, height, 1u, scene_color, mtl::kUseTarget, mtl::Storage::Private,
                                          "scene target color MSAA", samples);
        ms_depth = context.create_texture(width, height, 1u, draw_layout_.depth, mtl::kUseTarget | mtl::kUseSample,
                                          mtl::Storage::Private, "scene target depth MSAA", samples);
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
    set.depth_serial = ++scene_depth_serial_;
    set.wide = false;
    set.half = half;
    return true;
}

// Releases a set's targets once the GPU is past the commands recorded so far.
void RendererMtl::destroy_scene_set(SceneSet& set) {
    retire(std::move(set.color));
    retire(std::move(set.depth));
    retire(std::move(set.ms_color));
    retire(std::move(set.ms_depth));
    set.samples = 1u;
}

bool RendererMtl::create_scene_targets(const FrameMap& map, unsigned samples) {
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

unsigned RendererMtl::wanted_msaa_samples() const {
    // A temporal upscaler antialiases the scene itself; under ray tracing the tracer reads the scene's single-sample
    // depth, and a multisampled scene gave no ray tracing at all.
    if (temporal_mode() || rt::rt_will_trace()) {
        return 1u;
    }
    return std::min(std::bit_floor(std::clamp(get_render_config().msaa_samples, 1u, 8u)), draw_layout_.max_samples);
}

// Before the scene target's single-sample depth is read: the multisampled depth drawn since the last resolve, each
// pixel's first sample. The colour resolves as each scene pass ends. The scene pass is closed.
void RendererMtl::resolve_scene_depth() {
    SceneSet& set = *live_;
    if (set.samples <= 1u || !set.depth_dirty) {
        return;
    }
    const GpuPassScope scope{*this, GpuPass::Resolve};
    @autoreleasepool {
        MTLRenderPassDescriptor* const descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
        descriptor.depthAttachment.texture = texture_of(set.depth);
        descriptor.depthAttachment.loadAction = MTLLoadActionDontCare;
        descriptor.depthAttachment.storeAction = MTLStoreActionStore;
        descriptor.stencilAttachment.texture = texture_of(set.depth);
        descriptor.stencilAttachment.loadAction = MTLLoadActionDontCare;
        descriptor.stencilAttachment.storeAction = MTLStoreActionDontCare;
        id<MTLRenderCommandEncoder> const pass = [commands_of(commands_) renderCommandEncoderWithDescriptor:descriptor];
        pass.label = @"depth resolve";
        UtilityKey key;
        key.fragment = mtl::UtilityShader::DepthResolvePs;
        key.depth = true;
        // The drawn part (dynamic resolution's rectangle): nothing reads the depth past it.
        const std::uint32_t width = std::min(live_map_->width, set.depth->width);
        const std::uint32_t height = std::min(live_map_->height, set.depth->height);
        utility_draw((__bridge void*)pass, utility_pipeline(key), DepthUse::Write, width, height,
                     gpu::rect(0, 0, static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)), nullptr, 0u,
                     set.ms_depth->texture);  // the shader loads each pixel's first sample
        [pass endEncoding];
    }
    set.depth_dirty = false;
    reset_draw_bindings();
}

bool RendererMtl::video_memory(std::uint64_t& usage, std::uint64_t& budget) const noexcept {
    return mtl::Context::get().device_memory_budget(usage, budget);
}

// What the picture's sizes add must fit the device's budget (resolution_fit.h picture_fits, the one rule of the renderers).
bool RendererMtl::scene_fits_memory(const FrameMap& scene, const FrameMap& target, unsigned samples) const {
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    if (!mtl::Context::get().device_memory_budget(usage, budget) || budget == 0u) {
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
    now.temporal = temporal_ != nullptr;
    now.spatial = get_render_config().upscaler != 0u && !temporal_mode();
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
void RendererMtl::apply_window_size() {
    if (live_->wide) {
        return;
    }
    if (host_window::move_size_active.load(std::memory_order_acquire)) {
        return;
    }
    const FrameMap output = output_frame_for_window();
    if (output.empty()) {
        return;
    }
    content_output_ = output;
    const auto config = get_render_config();
    const SceneExtents sizes =
        host_window::scene_extents(config, {output.width, output.height}, mtl::Context::get().caps().max_texture_size);
    const FrameMap target(sizes.target.first, sizes.target.second);
    const FrameMap wanted(sizes.scene.first, sizes.scene.second);
    const unsigned samples = wanted_msaa_samples();
    const bool light_wanted = denoiser_takes_light() && !scene_wide(config);  // RendererVk::apply_window_size
    // Not while the output scene target holds the scene target's place (its scale is the window's).
    const bool same_scene = wanted == scene_extent_ && samples == live_->samples && light_wanted == light_scene_;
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
    // Frames in flight keep reading the old targets (a command buffer keeps what it names until it completes): they go with the frame slot
    // last recorded and the new ones are made beside them, with no wait for the GPU (P-028).
    for (auto& [key, target] : frame_pass_targets_) {
        retire(std::move(target.texture));
    }
    frame_pass_targets_.clear();
    const FrameMap previous = scene_extent_;
    const bool light_before = std::exchange(light_scene_, light_wanted);
    if (!create_scene_targets(wanted, samples)) {
        light_scene_ = light_before;
        return;
    }
    upscale_output_ = target;
    reset_draw_bindings();
    std::cout << "[Renderer] internal resolution " << previous.width << "x" << previous.height << " -> " << wanted.width << "x"
              << wanted.height;
    if (target != wanted) {
        std::cout << " of " << target.width << "x" << target.height;
    }
    std::cout << '\n';
}

// ---- the scene pass ----

mtl::Object RendererMtl::scene_pass_descriptor(unsigned aux, const SceneClearValues* clear, bool discard_color,
                                               unsigned clears, bool store_later) {
    MTLRenderPassDescriptor* const descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
    const bool multisampled = live_->samples > 1u && aux == 0u;
    // Which of the pass's targets begin cleared: everything (a whole clear), the depth or the stencil (`clears`: the
    // colour loads), or nothing. A colour that is about to be replaced whole is not loaded; the frame's depth and
    // stencil are not loaded where nothing needs them (set_scene_depth_needed).
    const bool frame_depth = aux == 0u && !target_pass_active_;
    const bool depth_cleared = clear != nullptr && (clears & kOpenDepthCleared) != 0u && frame_depth;
    const bool stencil_cleared = clear != nullptr && (clears & kOpenStencilCleared) != 0u && frame_depth;
    const bool drop_color = discard_color && frame_depth;
    const bool clear_all = clear != nullptr && !depth_cleared && !stencil_cleared && !drop_color;
    const bool drop_depth = frame_depth && !scene_depth_needed_;
    const MTLLoadAction kept = drop_depth ? MTLLoadActionDontCare : MTLLoadActionLoad;
    const MTLStoreAction stored = !frame_depth ? MTLStoreActionStore
                                  : store_later ? MTLStoreActionUnknown
                                  : drop_depth  ? MTLStoreActionDontCare
                                                : MTLStoreActionStore;
    MTLRenderPassColorAttachmentDescriptor* const color = descriptor.colorAttachments[0];
    color.texture = texture_of(multisampled ? live_->ms_color : live_->color);
    if (multisampled) {
        // The frame's pass picks at its end whether the samples are kept or only resolved (end_scene_pass).
        color.resolveTexture = texture_of(live_->color);
        color.storeAction = store_later ? MTLStoreActionUnknown : MTLStoreActionStoreAndMultisampleResolve;
    } else {
        color.storeAction = MTLStoreActionStore;
    }
    color.loadAction = clear_all ? MTLLoadActionClear : drop_color ? MTLLoadActionDontCare : MTLLoadActionLoad;
    if (clear_all) {
        color.clearColor = MTLClearColorMake(clear->color[0], clear->color[1], clear->color[2], clear->color[3]);
    }
    // The clear layer's first interface draws over its own depth (aux 7), the scene's depth and stencil not attached.
    const bool first_interface = aux == kAuxFirstInterface;
    id<MTLTexture> const depth = first_interface ? texture_of(motion_.water_depth)
                                                 : texture_of(multisampled ? live_->ms_depth : live_->depth);
    descriptor.depthAttachment.texture = depth;
    descriptor.depthAttachment.loadAction = clear_all || depth_cleared ? MTLLoadActionClear : kept;
    descriptor.depthAttachment.clearDepth = clear != nullptr ? clear->reversed_depth : 0.0;  // reversed: the far plane is 0
    descriptor.depthAttachment.storeAction = stored;
    descriptor.stencilAttachment.texture = first_interface ? nil : depth;
    descriptor.stencilAttachment.loadAction = clear_all || stencil_cleared ? MTLLoadActionClear : kept;
    descriptor.stencilAttachment.clearStencil = 0u;
    descriptor.stencilAttachment.storeAction = stored;
    if (aux != 0u) {
        // A temporal scene's second target clears to zero with the scene; the layer's two keep what
        // begin_layer_window cleared them to.
        MTLRenderPassColorAttachmentDescriptor* const second = descriptor.colorAttachments[1];
        const bool vis = aux_vis(aux) || first_interface;
        second.texture = texture_of(aux == 1u || vis ? motion_.motion : motion_.reactive);
        second.loadAction = clear_all ? MTLLoadActionClear : MTLLoadActionLoad;
        second.clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 0.0);
        second.storeAction = MTLStoreActionStore;
        if (vis) {
            // The visibility word keeps what begin_motion_scene (or rt_water_vis_begin) cleared it to.
            descriptor.colorAttachments[2].texture = texture_of(first_interface ? motion_.water_vis : motion_.vis);
            descriptor.colorAttachments[2].loadAction = MTLLoadActionLoad;
            descriptor.colorAttachments[2].storeAction = MTLStoreActionStore;
        }
        if (aux == 3u) {
            descriptor.colorAttachments[2].texture = texture_of(motion_.layer_color);
            descriptor.colorAttachments[2].loadAction = MTLLoadActionLoad;
            descriptor.colorAttachments[2].storeAction = MTLStoreActionStore;
            descriptor.colorAttachments[3].texture = texture_of(motion_.layer_trans);
            descriptor.colorAttachments[3].loadAction = MTLLoadActionLoad;
            descriptor.colorAttachments[3].storeAction = MTLStoreActionStore;
        }
    }
    // The caller's now (it takes it back with a transfer).
    return (__bridge_retained void*)descriptor;
}

void RendererMtl::begin_scene_pass(const SceneClearValues* clear, const char* caller) {
    begin_scene_pass_with(0u, clear, false, caller);
}

void RendererMtl::begin_scene_pass_with(unsigned aux, const SceneClearValues* clear, bool discard_color, const char* caller,
                                        unsigned clears) {
    if (scene_pass_open_) {
        if (scene_pass_aux_ == aux) {
            return;
        }
        end_scene_pass();
    }
    scene_pass_aux_ = aux;
    // Loading a pass, tone mapping and occlusion compositing do not modify depth; native depth-writing draws and
    // explicit clears make the resolved depth stale.
    live_->depth_dirty |= clear != nullptr && live_->samples > 1u;
    // Timed: the scene pass's draws are the scene's, whichever part begins the pass again to draw its result.
    if (profile_frame_ && list_pass_ != GpuPass::Scene) {
        next_command_buffer(GpuPass::Scene);
    }
    pass_width_ = live_->color->width;
    pass_height_ = live_->color->height;
    @autoreleasepool {
        const bool frame_depth = aux == 0u && !target_pass_active_;
        pass_store_later_ = frame_depth;
        pass_depth_dropped_ = frame_depth && !scene_depth_needed_;
        MTLRenderPassDescriptor* const descriptor = (__bridge_transfer MTLRenderPassDescriptor*)scene_pass_descriptor(
            aux, clear, discard_color, clears, pass_store_later_);
        // A multisampled colour left unstored (enter_output_scene) is written whole by the list's first touch; a pass
        // that loads it reads what no store kept.
        if (aux == 0u && live_->samples > 1u && std::exchange(live_->samples_dead, false) &&
            descriptor.colorAttachments[0].loadAction == MTLLoadActionLoad) {
            note_samples_loaded(caller);
        }
        id<MTLRenderCommandEncoder> pass = nil;
        if (parallel_scene_pass_) {
            id<MTLParallelRenderCommandEncoder> const parallel =
                [commands_of(commands_) parallelRenderCommandEncoderWithDescriptor:descriptor];
            if (parallel != nil) {
                parallel.label = @(caller);
                scene_parallel_ = own(parallel);
                pass = [parallel renderCommandEncoder];
            }
        } else {
            pass = [commands_of(commands_) renderCommandEncoderWithDescriptor:descriptor];
        }
        if (pass == nil) {
            throw std::runtime_error("device lost: the scene pass could not begin");
        }
        pass.label = @(caller);
        pass_ = own(pass);
    }
    scene_pass_open_ = true;
    ++gpu_window_.passes;
    for (GpuWindow::Open& open : gpu_window_.opens) {
        if (open.count == 0u) {
            open = GpuWindow::Open{scene_pass_closed_by_, caller, clear != nullptr, 1u};
            break;
        }
        if (open.cleared == (clear != nullptr) && std::strcmp(open.closed, scene_pass_closed_by_) == 0 &&
            std::strcmp(open.opened, caller) == 0) {
            ++open.count;
            break;
        }
    }
    attach_scene_encoder();
}

void RendererMtl::attach_scene_encoder() {
    const unsigned aux = scene_pass_aux_;
    if (bindless_ && mirrored_store_ != nullptr) {
        // Every texture a draw may read through the array is named to the pass, but those it draws into.
        const mtl::Object targets[] = {live_->color->texture,
                                       live_->depth->texture,
                                       live_->ms_color ? live_->ms_color->texture : nullptr,
                                       live_->ms_depth ? live_->ms_depth->texture : nullptr,
                                       aux != 0u && motion_.motion ? motion_.motion->texture : nullptr,
                                       aux != 0u && motion_.reactive ? motion_.reactive->texture : nullptr,
                                       aux == 3u && motion_.layer_color ? motion_.layer_color->texture : nullptr,
                                       aux == 3u && motion_.layer_trans ? motion_.layer_trans->texture : nullptr,
                                       aux_vis(aux) && motion_.vis ? motion_.vis->texture : nullptr,
                                       aux == kAuxFirstInterface && motion_.water_vis ? motion_.water_vis->texture : nullptr,
                                       aux == kAuxFirstInterface && motion_.water_depth ? motion_.water_depth->texture : nullptr};
        TextureBackend& backend = mirrored_store_->backend();
        backend.use_textures(pass_, targets, std::size(targets));
        backend.set_open_pass(pass_);
    }
    // A new encoder has nothing bound: the walker's bindings are set again by its next draw, and the scene's
    // viewport and scissor now.
    encoder_.attach(pass_, pass_width_, pass_height_);
    if (bound_.viewport_valid) {
        [pass_of(pass_) setViewport:MTLViewport{bound_.viewport.x, bound_.viewport.y, bound_.viewport.width,
                                                bound_.viewport.height, bound_.viewport.min_depth, bound_.viewport.max_depth}];
    }
    if (bound_.scissor_valid) {
        const std::int64_t left = std::clamp<std::int64_t>(bound_.scissor.left, 0, pass_width_);
        const std::int64_t top = std::clamp<std::int64_t>(bound_.scissor.top, 0, pass_height_);
        const std::int64_t right = std::clamp<std::int64_t>(bound_.scissor.right, left, pass_width_);
        const std::int64_t bottom = std::clamp<std::int64_t>(bound_.scissor.bottom, top, pass_height_);
        if (right > left && bottom > top) {
            [pass_of(pass_) setScissorRect:MTLScissorRect{static_cast<NSUInteger>(left), static_cast<NSUInteger>(top),
                                                          static_cast<NSUInteger>(right - left),
                                                          static_cast<NSUInteger>(bottom - top)}];
        }
    }
}

void RendererMtl::end_scene_pass(const char* caller) {
    if (!scene_pass_open_) {
        return;
    }
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_open_pass(nullptr);
    }
    if (pass_store_later_) {
        // The frame's depth and stencil stored only when the walk still needs them (P-006). With MSAA the colour
        // always resolves; its samples are stored unless the scene ends here and nothing loads them again.
        const MTLStoreAction store = scene_depth_needed_ ? MTLStoreActionStore : MTLStoreActionDontCare;
        const bool multisampled = live_->samples > 1u && scene_pass_aux_ == 0u;
        const bool samples_end = multisampled && samples_end_;
        const MTLStoreAction color_store =
            samples_end ? MTLStoreActionMultisampleResolve : MTLStoreActionStoreAndMultisampleResolve;
        if (scene_parallel_ != nullptr) {
            id<MTLParallelRenderCommandEncoder> const parallel = (__bridge id<MTLParallelRenderCommandEncoder>)scene_parallel_;
            if (multisampled) {
                [parallel setColorStoreAction:color_store atIndex:0];
            }
            [parallel setDepthStoreAction:store];
            [parallel setStencilStoreAction:store];
        } else {
            if (multisampled) {
                [pass_of(pass_) setColorStoreAction:color_store atIndex:0];
            }
            [pass_of(pass_) setDepthStoreAction:store];
            [pass_of(pass_) setStencilStoreAction:store];
        }
        if (samples_end) {
            live_->samples_dead = true;
            static bool noted = false;
            if (!std::exchange(noted, true)) {
                std::cerr << "[msaa-store] the multisampled colour is left unstored where the scene ends\n";
            }
        }
    }
    pass_store_later_ = false;
    pass_depth_dropped_ = false;
    [pass_of(pass_) endEncoding];
    drop(pass_);
    if (scene_parallel_ != nullptr) {
        [(__bridge id<MTLParallelRenderCommandEncoder>)scene_parallel_ endEncoding];
        drop(scene_parallel_);
    }
    encoder_.attach(nullptr, 0u, 0u);
    scene_pass_open_ = false;
    scene_pass_closed_by_ = caller;
    gpu_pass(current_pass_);
}

void RendererMtl::reset_draw_bindings() noexcept {
    bound_ = Bound{};
    encoder_.reset();
}

void RendererMtl::bind_scene() {
    // The drawn part: the scene target (dynamic resolution's rectangle of it), or a target pass's smaller target.
    const FrameMap part = scene_part();
    const auto width = static_cast<float>(part.width);
    const auto height = static_cast<float>(part.height);
    bound_.viewport = gpu::ViewportRect{0.0f, 0.0f, width, height, 0.0f, 1.0f};
    bound_.viewport_valid = true;
    bound_.scissor = gpu::rect(0, 0, static_cast<std::int32_t>(part.width), static_cast<std::int32_t>(part.height));
    bound_.scissor_valid = true;
    if (scene_pass_open_) {
        [pass_of(pass_) setViewport:MTLViewport{0.0, 0.0, width, height, 0.0, 1.0}];
        [pass_of(pass_) setScissorRect:MTLScissorRect{0u, 0u, part.width, part.height}];
        encoder_.forget_rects();
    }
}

void RendererMtl::clear_scene(std::uint32_t clear_rgba, bool color, bool depth) {
    // The drawn part (dynamic resolution's rectangle; the whole target without it): nothing is read past it.
    const FrameMap part = scene_part();
    const gpu::Rect rect = gpu::rect(0, 0, static_cast<std::int32_t>(part.width), static_cast<std::int32_t>(part.height));
    const SceneClearValues clear = make_scene_clear_values(clear_rgba);
    live_->depth_dirty |= depth && live_->samples > 1u;
    // The colour and depth while the pass is closed: the pass begins cleared.
    if (!scene_pass_open_ && color && depth) {
        begin_scene_pass(&clear);
        return;
    }
    const char* kind = color ? (depth ? "clear_scene(colour+depth)" : "clear_scene(colour)") : "clear_scene(depth)";
    // The depth while the pass is closed: the pass opens with the depth and stencil cleared instead of loading what the
    // clear replaces; the colour is not loaded when the clear replaces it.
    const bool open_cleared_depth = !scene_pass_open_ && depth && !target_pass_active_;
    begin_scene_pass_with(0u, open_cleared_depth ? &clear : nullptr, !scene_pass_open_ && color, kind,
                          open_cleared_depth ? kOpenDepthCleared | kOpenStencilCleared : 0u);
    if (color) {
        // A full-target triangle cut to the drawn part.
        utility_draw(pass_, scene_pass_pipeline(mtl::UtilityShader::ClearPs, static_cast<std::uint8_t>(kWriteAll)),
                     DepthUse::None, pass_width_, pass_height_, rect, clear.color.data(), sizeof(float) * 4u, nullptr);
        reset_draw_bindings();
        bind_scene();
    }
    if (depth && !open_cleared_depth) {
        clear_depth_in_pass(clear.reversed_depth, rect);
    }
}

void RendererMtl::clear_scene_stencil() {
    live_->depth_dirty |= live_->samples > 1u;
    if (!target_pass_active_ && (!scene_pass_open_ || scene_pass_aux_ != 0u)) {
        // The pass opens with the stencil cleared (P-239); one with a temporal scene's second target opens again.
        end_scene_pass("clear_scene(stencil)");
        const SceneClearValues clear = make_scene_clear_values(0u);
        begin_scene_pass_with(0u, &clear, false, "clear_scene(stencil)", kOpenStencilCleared);
        return;
    }
    begin_scene_pass_with(0u, nullptr, false, "clear_scene(stencil)");
    // In the open pass: a draw over the drawn part writing the stencil 0, nothing else.
    const FrameMap part = scene_part();
    const gpu::Rect rect = gpu::rect(0, 0, static_cast<std::int32_t>(part.width), static_cast<std::int32_t>(part.height));
    const float value[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    utility_draw(pass_, scene_pass_pipeline(mtl::UtilityShader::ClearDepthPs, 0u), DepthUse::StencilZero, pass_width_,
                 pass_height_, rect, value, sizeof(value), nullptr);
    reset_draw_bindings();
    bind_scene();
}

void RendererMtl::set_scene_depth_needed(bool needed, bool) {
    if (needed && scene_pass_open_ && pass_depth_dropped_) {
        end_scene_pass("depth needed again");
    }
    scene_depth_needed_ = needed;
}

// In the open scene pass (aux 0): the depth clear's draw, which keeps the stencil.
void RendererMtl::clear_depth_in_pass(float reversed_depth, const gpu::Rect& rect) {
    const float value[4] = {reversed_depth, 0.0f, 0.0f, 0.0f};
    utility_draw(pass_, scene_pass_pipeline(mtl::UtilityShader::ClearDepthPs, 0u), DepthUse::Write, pass_width_, pass_height_,
                 rect, value, sizeof(value), nullptr);
    reset_draw_bindings();
    bind_scene();
}

FrameMap RendererMtl::output_frame_for_window() const {
    if (display_ != nullptr) {
        return content_output_;  // the display's fitted picture (begin_display)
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

// The scene target and the output scene target trade places.
void RendererMtl::note_samples_loaded(const char* caller) {
    if (!std::exchange(samples_kept_, true)) {
        std::cerr << "[msaa-store] " << (caller != nullptr ? caller : "a pass")
                  << " loaded the multisampled colour left unstored: stored from here on\n";
    }
}

void RendererMtl::swap_scene_sets() {
    end_scene_pass();
    std::swap(*live_, alt_scene_);
    std::swap(*live_map_, alt_scene_map_);
    std::swap(*live_extent_, alt_scene_extent_);
    output_scene_active_ = !output_scene_active_;
    reset_draw_bindings();
}

void RendererMtl::name_target_attachments(TargetSlot& slot) {
    end_scene_pass();
    slot.extent = slot.map;
    live_ = &slot.set;
    live_map_ = &slot.map;
    live_extent_ = &slot.extent;
    target_pass_active_ = true;
    reset_draw_bindings();
}

void RendererMtl::name_scene_attachments() {
    end_scene_pass();
    live_ = &scene_set_;
    live_map_ = &scene_set_map_;
    live_extent_ = &scene_set_extent_;
    target_pass_active_ = false;
    reset_draw_bindings();
}

// ---- target passes and pictures ----

bool RendererMtl::begin_target_pass(std::uint64_t key, std::uint32_t width, std::uint32_t height) {
    if (target_pass_active_ || width == 0u || height == 0u) {
        return false;
    }
    const FrameMap map(width, height);
    take_spare_target_slot(target_slots_, key, map, [](const TargetSlot& spare) { return spare.map; });
    TargetSlot& slot = target_slots_[key];
    // The test hook NEBULA_EXT_REMAKE_TARGETS makes it again at the same size, as a size change does (P-028).
    const bool kept = slot.set.color && slot.map == map && (galaxy::extensions::flags() & NEBULA_EXT_REMAKE_TARGETS) == 0u;
    if (!kept) {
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

void RendererMtl::end_target_pass(std::uint8_t channels, TextureStore& textures) {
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

void RendererMtl::retire_target_slot(TargetSlot& slot) {
    destroy_scene_set(slot.set);
}

// The keys target_sweep_ lets go give back their render resources (their pictures stay).
void RendererMtl::sweep_target_slots(bool swept) {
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

bool RendererMtl::target_picture(std::uint64_t key, TextureHandle& out) const {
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

void RendererMtl::drop_picture(Picture& picture, TextureStore& textures) {
    textures.retire_view(picture.view, std::move(picture.viewed));
    if (picture.sampled != nullptr) {
        retire_object(std::exchange(picture.sampled, nullptr));
    }
    picture.view = ~0u;
}

bool RendererMtl::publish_picture(std::uint64_t key, std::uint32_t width, std::uint32_t height, gpu::TextureRef texture,
                                  std::uint8_t channels, TextureStore& textures) {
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
    const std::array<std::uint8_t, 4> swizzle = target_channel_swizzle(channels);
    if (swizzle != std::array<std::uint8_t, 4>{0, 1, 2, 3}) {
        static constexpr MTLTextureSwizzle kChannel[5] = {MTLTextureSwizzleRed, MTLTextureSwizzleGreen, MTLTextureSwizzleBlue,
                                                          MTLTextureSwizzleAlpha, MTLTextureSwizzleOne};
        id<MTLTexture> const whole = texture_of(picture.viewed);
        id<MTLTexture> const view = [whole newTextureViewWithPixelFormat:whole.pixelFormat
                                                             textureType:MTLTextureType2D
                                                                  levels:NSMakeRange(0, 1)
                                                                  slices:NSMakeRange(0, 1)
                                                                 swizzle:MTLTextureSwizzleChannelsMake(
                                                                             kChannel[swizzle[0]], kChannel[swizzle[1]],
                                                                             kChannel[swizzle[2]], kChannel[swizzle[3]])];
        if (view == nil) {
            throw std::runtime_error("device lost: a picture's channel view could not be made");
        }
        picture.sampled = own(view);
    }
    textures.backend().write_view(picture.view, picture.sampled != nullptr ? picture.sampled : picture.viewed->view());
    return true;
}

bool RendererMtl::publish_frame_pass(const FramePassRequest& params, gpu::TextureRef texture, TextureStore& textures) {
    const FrameExtent size = frame_pass_extent(*live_extent_);
    return publish_picture(params.key, size.width, size.height, std::move(texture), frame_copy_channels(params.channels),
                           textures);
}

void RendererMtl::free_target(std::uint32_t id, TextureStore& textures) {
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
    // The displays' own copies (and, while one is drawn, the main screen's, which it holds).
    for (const std::shared_ptr<DisplayState>& state : displays_) {
        if (state != nullptr) {
            free_display_copies(*state, id);
        }
    }
    // A target pass's set for this texture: ids are not used again, so no pass draws into it under this key after this. It
    // waits as a spare for the next scene's target of its size (kSpareTargetSlot, idle_clock.h).
    spare_target_slots(target_slots_, [&](std::uint64_t key) {
        return static_cast<std::uint32_t>(key) == id && !(target_pass_active_ && key == target_key_);
    }, spare_target_serial_);
}

// A texture the GPU may still read: released once the submissions that can name it completed.
void RendererMtl::retire(gpu::TextureRef texture) {
    if (!texture) {
        return;
    }
    const std::uint64_t bytes = allocation_bytes(texture.get());
    retire_ring_.retire(frame_slot_, std::move(texture), bytes);
}

void RendererMtl::retire_object(mtl::Object object) {
    if (object != nullptr) {
        retire_ring_.retire(frame_slot_, [object] { mtl::release(object); });
    }
}

// ---- copies of the scene target ----

// The scene target's colour drawn into `dest` through the conversion shader: `copy_format` its layout
// (frame_copy_layout: kCopyLayoutDisplay for the frame shown, else every channel), the source rectangle from
// (src_x, src_y) in steps of (step_x, step_y) frame pixels a picture pixel.
void RendererMtl::record_conversion_blit(mtl::Texture& dest, unsigned dest_w, unsigned dest_h, std::uint8_t copy_format,
                                         float src_x, float src_y, float step_x, float step_y, mtl::Texture* source) {
    end_scene_pass();
    // A display copy one scene target pixel to one picture pixel without gamma: its filter alone.
    const bool display_filter = copy_format == kCopyLayoutDisplay && step_x == 1.0f && step_y == 1.0f;
    // The source is the bound target: its drawn part (dynamic resolution's rectangle) bounds every sample.
    const FrameMap part = scene_part();
    UtilityKey key;
    key.fragment = display_filter ? mtl::UtilityShader::DisplayFilterPs : mtl::UtilityShader::SceneConversionPs;
    key.colors[0] = dest.format;
    key.color_count = 1u;
    key.write_mask = static_cast<std::uint8_t>(kWriteAll);
    const mtl::Object pipeline = utility_pipeline(key);
    const SceneConversionShaderConstants constants = make_scene_conversion_constants(
        copy_format, src_x, src_y, step_x, step_y, static_cast<float>(part.width), static_cast<float>(part.height));
    const mtl::Object pass = begin_color_pass(dest.texture, false, "scene copy");
    utility_draw(pass, pipeline, DepthUse::None, dest_w, dest_h,
                 gpu::rect(0, 0, static_cast<std::int32_t>(dest_w), static_cast<std::int32_t>(dest_h)), &constants,
                 sizeof(constants), source != nullptr ? source->texture : live_->color->texture);
    end_own_pass(pass);
    reset_draw_bindings();
    bind_scene();
}

bool RendererMtl::can_trade_scene() const noexcept {
    return !frame_generation_running() && live_->color && !output_scene_active_ && !target_pass_active_ &&
           live_->samples <= 1u && !live_->wide;
}

// The game is given the picture whole: only where the frame is all of the scene target.
bool RendererMtl::can_take_scene() const noexcept {
    return can_trade_scene() && *live_map_ == *live_extent_;
}

void RendererMtl::apply_dynamic_resolution() {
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

unsigned RendererMtl::dynamic_resolution_floor() const {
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

void RendererMtl::begin_scene_rectangle() {
    if (display_ != nullptr) {
        display_scene_rectangle();
        return;
    }
    // The main scene target only, at the size the rectangle is taken from (a target pass, the output scene and the wide
    // scene are each their own size).
    if (output_scene_active_ || target_pass_active_ || live_->wide || *live_extent_ != scene_extent_) {
        return;
    }
    if (rectangle_frame_ != frame_index_) {
        // Once a scene picture: the governor takes the scene pictures' GPU time against the picture's budget.
        rectangle_frame_ = frame_index_;
        scene_rectangle_ = dynamic_resolution_.picture_step(get_render_config(), live_resolution_inputs(display_refresh_hz_),
                                                            scene_extent_, dynamic_resolution_floor(), frame_gpu_.scene_ema_ms(),
                                                            frame_index_, samplers_.size());
    }
    if (!(scene_rectangle_.width <= live_extent_->width && scene_rectangle_.height <= live_extent_->height) ||
        scene_rectangle_.empty() || *live_map_ == scene_rectangle_) {
        return;
    }
    // From here the scene's viewport and scissor are the rectangle's (an open pass takes them now).
    *live_map_ = scene_rectangle_;
    reset_draw_bindings();
    bind_scene();
}

bool RendererMtl::publish_scene_depth_copy(std::uint64_t key, TextureStore& textures) {
    const GpuPassScope scope{*this, GpuPass::FramePass};
    const FrameExtent extent = frame_pass_extent(*live_extent_);
    if (extent.width == 0u || extent.height == 0u || !live_->depth) {
        return false;
    }
    UtilityKey copy_key;
    copy_key.fragment = mtl::UtilityShader::DepthCopyPs;
    copy_key.colors[0] = depth_copy_format_;
    copy_key.color_count = 1u;
    copy_key.write_mask = static_cast<std::uint8_t>(MTLColorWriteMaskRed);
    const mtl::Object pipeline = utility_pipeline(copy_key);
    if (pipeline == nullptr) {
        return false;
    }
    // Its own key beside the colour captures' (channels in bits 48 and up, at most 4): freed with the texture's id.
    const std::uint64_t dest_key = static_cast<std::uint64_t>(static_cast<std::uint32_t>(key)) | (0xFFull << 48u);
    FramePassTarget& dest = frame_pass_targets_[dest_key];
    if (!dest.texture || dest.width != extent.width || dest.height != extent.height) {
        if (dest.texture) {
            retire(std::move(dest.texture));
        }
        dest.texture = mtl::Context::get().create_texture(extent.width, extent.height, 1u, depth_copy_format_,
                                                          mtl::kUseTarget | mtl::kUseSample, mtl::Storage::Private,
                                                          "scene depth picture");
        if (!dest.texture) {
            frame_pass_targets_.erase(dest_key);
            return false;
        }
        dest.width = extent.width;
        dest.height = extent.height;
    }
    end_scene_pass();
    resolve_scene_depth();
    // The whole picture is written (the pass drops what it held), each pixel the nearest depth of the drawn part.
    const FrameMap part = scene_part();
    const FramePassGeometry sampling = frame_pass_geometry(extent.width, extent.height, *live_map_);
    const SceneConversionShaderConstants constants =
        make_scene_conversion_constants(0u, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y,
                                        static_cast<float>(part.width), static_cast<float>(part.height));
    const mtl::Object pass = begin_color_pass(dest.texture->texture, false, "scene depth picture");
    utility_draw(pass, pipeline, DepthUse::None, extent.width, extent.height,
                 gpu::rect(0, 0, static_cast<std::int32_t>(extent.width), static_cast<std::int32_t>(extent.height)), &constants,
                 sizeof(constants), live_->depth->texture);
    end_own_pass(pass);
    reset_draw_bindings();
    bind_scene();
    return publish_picture(key, extent.width, extent.height, dest.texture, 0u, textures);
}

bool RendererMtl::take_scene(std::uint64_t key, gpu::TextureRef fresh, TextureStore& textures, gpu::TextureRef& released) {
    end_scene_pass();
    if (const auto it = pictures_.find(key); it != pictures_.end()) {
        released = it->second.viewed;
    }
    gpu::TextureRef picture = swap_scene_color(std::move(fresh));
    const FrameExtent size = frame_pass_extent(*live_extent_);
    return publish_picture(key, size.width, size.height, std::move(picture), 0u, textures);
}

void RendererMtl::open_frame_for_pass(std::uint64_t color_key, std::uint8_t channels, std::uint64_t depth_key,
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
    const FrameExtent size = frame_pass_extent(*live_extent_);
    if (color_key != 0u) {
        (void)publish_picture(color_key, size.width, size.height, live_->color, channels, textures);
    }
    if (depth_key != 0u) {
        resolve_scene_depth();
        (void)publish_picture(depth_key, size.width, size.height, live_->depth, 0u, textures);
    }
    frame_pass_color_key_ = color_key;
    frame_pass_depth_key_ = depth_key;
}

void RendererMtl::close_frame_for_pass(TextureStore& textures) {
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
gpu::TextureRef RendererMtl::swap_scene_color(gpu::TextureRef fresh) {
    const GpuPassScope scope{*this, GpuPass::DisplayCopy};
    end_scene_pass();
    const mtl::Texture& picture = *live_->color;
    if (fresh && (fresh->width != picture.width || fresh->height != picture.height || fresh->format != picture.format ||
                  (fresh->use & picture.use) != picture.use || fresh->samples != 1u)) {
        retire(std::move(fresh));
    }
    if (!fresh) {
        fresh = mtl::Context::get().create_texture(picture.width, picture.height, 1u, picture.format, picture.use,
                                                   mtl::Storage::Private, "scene target color");
        if (!fresh) {
            throw std::runtime_error(galaxy::crash::gpu_allocation_failure("the scene target colour", false));
        }
    }
    gpu::TextureRef handed = std::move(live_->color);
    live_->color = std::move(fresh);
    reset_draw_bindings();
    bind_scene();
    return handed;
}

gpu::TextureRef RendererMtl::take_frame_picture(gpu::TextureRef fresh) {
    if (live_->wide) {
        end_wide_scene();
    }
    end_scene_pass();
    return swap_scene_color(std::move(fresh));
}

bool RendererMtl::draw_shown_frame_pass(const FramePassRequest& params, const DisplayTexture& shown, TextureStore& textures) {
    if (!shown.texture || output_scene_active_ || target_pass_active_ || live_->wide) {
        return draw_frame_pass(params, textures);
    }
    mtl::Texture& picture = *shown.texture;
    const auto fits = [&](const gpu::TextureRef& color) {
        return color && color != shown.texture && color->width == picture.width && color->height == picture.height &&
               color->format == picture.format && color->samples == 1u;
    };
    // An upscaler's frame is the scene's alone at the render size here: the picture is the output scene target's size.
    const bool output = !fits(live_->color);
    if (output && !fits(alt_scene_.color)) {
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

bool RendererMtl::draw_frame_pass(const FramePassRequest& params, TextureStore& textures, mtl::Texture* source) {
    const GpuPassScope scope{*this, GpuPass::FramePass};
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
    // As RendererVk::draw_frame_pass: a single-sample scene target of the capture's size and format is
    // taken with the scene target's texture, and the scene goes on in the capture's last texture with the frame drawn back
    // into it as the pass opens (the bloom composite's kind 0). On Apple's tiled GPUs the frame is stored once and read
    // once, where the copy stored it, read it, wrote the capture and loaded the scene target again.
    if (source == nullptr && layout == 0u && can_take_scene() && scene_pass_aux_ == 0u && live_->color->width == w &&
        live_->color->height == h && live_->color->format == draw_layout_.scene_color) {
        end_scene_pass();
        if (bloom_.prepare_draw_back(draw_layout_.scene_color, live_->samples)) {
            // The last capture's texture, or one made for it (swap_scene_color: one of another size or use is retired).
            gpu::TextureRef picture = swap_scene_color(std::move(dest.texture));
            dest.texture = picture;
            dest.width = w;
            dest.height = h;
            // The colour opens unloaded: the draw writes every pixel. The depth loads.
            begin_scene_pass_with(0u, nullptr, true);
            bloom_.draw_back(pass_, draw_layout_.scene_color, live_->samples, *picture, w, h);
            reset_draw_bindings();
            bind_scene();
            return publish_frame_pass(params, std::move(picture), textures);
        }
    }
    if (!dest.texture || dest.width != w || dest.height != h) {
        if (dest.texture) {
            retire(std::move(dest.texture));
        }
        dest.texture = mtl::Context::get().create_texture(w, h, 1u, draw_layout_.scene_color, mtl::kUseTarget | mtl::kUseSample,
                                                          mtl::Storage::Private, "frame pass");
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
    return publish_frame_pass(params, dest.texture, textures);
}

void RendererMtl::set_draw_aux(unsigned aux) {
    // Aux 3 needs the layer's window open (the walker asks for it only then); otherwise it is a reactive draw. Aux 4
    // draws in the motion pass.
    const unsigned wanted = effective_draw_aux(aux);
    if (scene_pass_open_ && scene_pass_aux_ == wanted) {
        return;
    }
    begin_scene_pass_with(wanted, nullptr);
}

}  // namespace galaxy::render
