// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// draw.post on Metal (docs/modding/reference/services/draw.md), as RendererVk::record_mod_post (vk/mod_post_vk.cpp):
// a post program draws in a pass of its own over the scene target's colour, reading the frame so far, the scene's
// depth and its motion. The program's stages are MSL texts (mod_shader_compile_mtl.cpp compile_mod_post_stage, the
// prelude's Vulkan bindings at plain indices: shader_msl.h MslOptions::utility), compiled here when a pass first needs
// them.
#include "renderer_mtl_internal.h"

#include "galaxy/render/mod_post.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/render/mtl/shader_msl.h"

#include <algorithm>
#include <cstdio>
#include <iostream>

namespace galaxy::render {

using namespace mtl_detail;

namespace {

// The prelude's bindings at MslOptions::utility's indices (set 0, set_stride 8): frame t0, depth t1, motion t2 at
// textures 0 to 2; the linear and point clamp samplers (bindings 3 and 4) at samplers 3 and 4; the block (push
// constants) at buffer 8 * 3.
constexpr NSUInteger kFrameTexture = 0u, kDepthTexture = 1u, kMotionTexture = 2u;
constexpr NSUInteger kLinearSampler = 3u, kPointSampler = 4u;
constexpr NSUInteger kImageTexture = 5u;  // the pass's pictures (bindings 5 to 8)
constexpr NSUInteger kBlockBuffer = 24u;

[[nodiscard]] id<MTLFunction> mod_post_function(const std::vector<std::uint8_t>& text, std::uint32_t program, bool pixel) {
    if (text.empty()) {
        return nil;
    }
    MTLCompileOptions* const options = [MTLCompileOptions new];
    options.languageVersion = MTLLanguageVersion2_4;  // spirv_to_msl's for utility modules
    options.fastMathEnabled = NO;
    NSString* const source = [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
    NSError* error = nil;
    id<MTLLibrary> const library = source != nil ? [metal_device() newLibraryWithSource:source options:options error:&error] : nil;
    id<MTLFunction> const function = library != nil ? [library newFunctionWithName:@"main0"] : nil;
    if (function == nil) {
        std::fprintf(stderr, "[draw.post] program %u: the %s function does not compile: %s\n", program, pixel ? "pixel" : "vertex",
                     error != nil ? error.localizedDescription.UTF8String : "no function main0");
    }
    return function;
}

}  // namespace

void RendererMtl::release_mod_post() noexcept {
    for (ModPostPipelineMtl& kept : mod_post_pipelines_) {
        if (kept.pipeline != nullptr) {
            mtl::release(kept.pipeline);
        }
    }
    mod_post_pipelines_.clear();
    if (mod_post_point_ != nullptr) {
        mtl::release(mod_post_point_);
        mod_post_point_ = nullptr;
    }
}

// The pipeline of a program for a target format and samples, made once and kept by program id until the program
// leaves (mod_post_epoch). Null when it cannot be made, kept so: the pass draws nothing for it from then on.
mtl::Object RendererMtl::mod_post_pipeline(const ModPostProgram& program, mtl::Format format, unsigned samples) {
    const std::uint64_t epoch = mod_post_epoch();
    if (epoch != mod_post_epoch_) {
        mod_post_epoch_ = epoch;
        // A pipeline the frames in flight still use is kept alive by their command buffers.
        std::erase_if(mod_post_pipelines_, [](ModPostPipelineMtl& kept) {
            if (mod_post_program(kept.program) != nullptr) {
                return false;
            }
            if (kept.pipeline != nullptr) {
                mtl::release(kept.pipeline);
            }
            return true;
        });
    }
    for (const ModPostPipelineMtl& kept : mod_post_pipelines_) {
        if (kept.program == program.id && kept.format == format && kept.samples == samples) {
            return kept.pipeline;
        }
    }
    ModPostPipelineMtl made{program.id, format, samples, nullptr};
    @autoreleasepool {
        id<MTLFunction> const vertex = mod_post_function(program.vertex, program.id, false);
        id<MTLFunction> const pixel = mod_post_function(program.pixel, program.id, true);
        if (vertex != nil && pixel != nil) {
            MTLRenderPipelineDescriptor* const descriptor = [MTLRenderPipelineDescriptor new];
            descriptor.label = @"draw.post";
            descriptor.vertexFunction = vertex;
            descriptor.fragmentFunction = pixel;
            descriptor.colorAttachments[0].pixelFormat = static_cast<MTLPixelFormat>(format);
            descriptor.rasterSampleCount = samples;
            NSError* error = nil;
            id<MTLRenderPipelineState> const state = [metal_device() newRenderPipelineStateWithDescriptor:descriptor error:&error];
            if (state != nil) {
                made.pipeline = own(state);
            } else {
                std::fprintf(stderr, "[draw.post] program %u pipeline failed: %s\n", program.id,
                             error != nil ? error.localizedDescription.UTF8String : "no reason given");
            }
        }
    }
    mod_post_pipelines_.push_back(made);
    return made.pipeline;
}

void RendererMtl::record_mod_post(const ModPostProgram& program, ModPostConstants constants, const gpu::TextureRef& picture,
                                  bool depth_known, const TextureHandle* images, const TextureStore& store) {
    if (!picture || !live_->color) {
        return;
    }
    const GpuPassScope pass_scope{*this, GpuPass::FramePass};
    // Metal allows one encoder on a command buffer at a time: the scene pass stores what it drew and ends.
    end_scene_pass("mod_post");
    const unsigned samples = std::max(live_->samples, 1u);
    if (samples > 1u && !live_->ms_color) {
        return;
    }
    const mtl::Object pipeline = mod_post_pipeline(program, live_->color->format, samples);
    if (pipeline == nullptr) {
        return;
    }
    if (mod_post_point_ == nullptr) {
        @autoreleasepool {
            MTLSamplerDescriptor* const descriptor = [MTLSamplerDescriptor new];
            descriptor.minFilter = descriptor.magFilter = MTLSamplerMinMagFilterNearest;
            descriptor.sAddressMode = descriptor.tAddressMode = descriptor.rAddressMode = MTLSamplerAddressModeClampToEdge;
            id<MTLSamplerState> const point = [metal_device() newSamplerStateWithDescriptor:descriptor];
            mod_post_point_ = point != nil ? own(point) : nullptr;
        }
        if (mod_post_point_ == nullptr || linear_clamp_ == nullptr) {
            return;
        }
    }
    const std::uint32_t width = live_map_->width;
    const std::uint32_t height = live_map_->height;
    constants.size[0] = static_cast<float>(width);
    constants.size[1] = static_cast<float>(height);
    constants.inv_size[0] = 1.0f / static_cast<float>(width);
    constants.inv_size[1] = 1.0f / static_cast<float>(height);
    constants.flags = 0u;

    // The scene's depth (RendererVk::record_mod_post): the scene target's own (multisampled: its resolve), or with the
    // output scene target in place the internal one the scene was drawn at. None inside a target pass.
    const mtl::Texture* depth = nullptr;
    if (depth_known && (program.reads & kModPostReadsDepth) != 0u && !target_pass_active_) {
        if (!output_scene_active_) {
            if (live_->depth && live_->samples > 1u && live_->depth_dirty) {
                resolve_scene_depth();
            }
            depth = live_->depth.get();
        } else if (alt_scene_.depth) {
            // The scene ended with its samples' depth unresolved (begin_output_scene carries its colour only): that set
            // in place for its resolve, then the output scene target back.
            if (alt_scene_.samples > 1u && alt_scene_.depth_dirty) {
                swap_scene_sets();
                resolve_scene_depth();
                swap_scene_sets();
            }
            if (alt_scene_.samples <= 1u || !alt_scene_.depth_dirty) {
                depth = alt_scene_.depth.get();
            }
        }
    }
    // The scene's part of its targets (dynamic resolution's rectangle), as a share of their size.
    const FrameMap& scene_part = output_scene_active_ ? alt_scene_map_ : *live_map_;
    const FrameMap& scene_whole = output_scene_active_ ? alt_scene_extent_ : *live_extent_;
    if (scene_whole.width != 0u && scene_whole.height != 0u) {
        constants.scene_share[0] = static_cast<float>(scene_part.width) / static_cast<float>(scene_whole.width);
        constants.scene_share[1] = static_cast<float>(scene_part.height) / static_cast<float>(scene_whole.height);
    }
    // The motion target, when this frame's scene wrote it (a temporal scene), in the scene's pixels.
    const mtl::Texture* motion = nullptr;
    if ((program.reads & kModPostReadsMotion) != 0u && !target_pass_active_ && scene_motion_ && motion_.motion &&
        motion_.map == scene_whole && scene_part.width != 0u && scene_part.height != 0u) {
        motion = motion_.motion.get();
        constants.motion_scale[0] = 1.0f / static_cast<float>(scene_part.width);
        constants.motion_scale[1] = 1.0f / static_cast<float>(scene_part.height);
    }
    if (depth != nullptr) {
        constants.flags |= kModPostHasDepth;
    }
    if (motion != nullptr) {
        constants.flags |= kModPostHasMotion;
    }
    for (std::uint32_t i = 0; i < kModPostImages; ++i) {
        if (images[i].resource != nullptr) {
            constants.flags |= kModPostHasImage << i;
        }
    }

    @autoreleasepool {
        // Every pixel is drawn (no load). Multisampled, every sample is drawn and resolved into the scene target's
        // colour, as the scene's own pass ends: the samples and the resolve stay one picture.
        MTLRenderPassDescriptor* const descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
        MTLRenderPassColorAttachmentDescriptor* const color = descriptor.colorAttachments[0];
        color.loadAction = MTLLoadActionDontCare;
        if (samples > 1u) {
            live_->samples_dead = false;  // the program draws every sample
            color.texture = texture_of(live_->ms_color);
            color.resolveTexture = texture_of(live_->color);
            color.storeAction = MTLStoreActionStoreAndMultisampleResolve;
        } else {
            color.texture = texture_of(live_->color);
            color.storeAction = MTLStoreActionStore;
        }
        id<MTLRenderCommandEncoder> const pass = [commands_of(commands_) renderCommandEncoderWithDescriptor:descriptor];
        if (pass == nil) {
            std::cerr << "[draw.post] no encoder: the pass is skipped\n";
        } else {
            pass.label = @"draw.post";
            [pass setRenderPipelineState:(__bridge id<MTLRenderPipelineState>)pipeline];
            [pass setViewport:MTLViewport{0.0, 0.0, static_cast<double>(width), static_cast<double>(height), 0.0, 1.0}];
            [pass setScissorRect:MTLScissorRect{0u, 0u, width, height}];
            // An input without its source reads the frame (a valid texture of the kind; the flags keep the program
            // from reading it).
            id<MTLTexture> const frame = (__bridge id<MTLTexture>)picture->texture;
            [pass setFragmentTexture:frame atIndex:kFrameTexture];
            [pass setFragmentTexture:depth != nullptr ? (__bridge id<MTLTexture>)depth->texture : frame atIndex:kDepthTexture];
            [pass setFragmentTexture:motion != nullptr ? (__bridge id<MTLTexture>)motion->texture : frame atIndex:kMotionTexture];
            for (std::uint32_t i = 0; i < kModPostImages; ++i) {
                id<MTLTexture> const image = images[i].resource != nullptr
                                                 ? (__bridge id<MTLTexture>)images[i].resource->view()
                                                 : frame;
                [pass setFragmentTexture:image atIndex:kImageTexture + i];
            }
            [pass setFragmentSamplerState:(__bridge id<MTLSamplerState>)linear_clamp_ atIndex:kLinearSampler];
            [pass setFragmentSamplerState:(__bridge id<MTLSamplerState>)mod_post_point_ atIndex:kPointSampler];
            [pass setFragmentBytes:&constants length:sizeof(constants) atIndex:kBlockBuffer];
            [pass drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [pass endEncoding];
        }
    }
    // The next draw opens the scene's pass again with its own pipeline and bindings.
    reset_draw_bindings();
    bind_scene();
}

}  // namespace galaxy::render
