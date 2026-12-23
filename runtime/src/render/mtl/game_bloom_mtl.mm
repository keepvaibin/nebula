// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The game's bloom on Metal (mtl/game_bloom_mtl.h): game_bloom.cpp's chain, pass for pass vk/game_bloom_vk.cpp's.
#import <Metal/Metal.h>

#include "galaxy/render/mtl/game_bloom_mtl.h"

#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/frame_pass.h"
#include "galaxy/render/mtl/utility_msl.h"
#include "galaxy/render/idle_clock.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <utility>

namespace galaxy::render::mtl {

namespace {

constexpr Format kWorkFormat = Format::Rgba16f;
// game_bloom.hlsl's registers (vk/utility_spirv_sources.h kBloomBindings): t0-t2 at textures 0-2, u0-u2 at 3-5, the
// linear sampler in set 1, the constants pushed.
constexpr NSUInteger kLinearSampler = kUtilitySetStride + 0u;
constexpr UtilityShader kShaders[] = {UtilityShader::BloomDownCs, UtilityShader::BloomBoxCs, UtilityShader::BloomBlurCs,
                                      UtilityShader::BloomCompositeVs, UtilityShader::BloomCompositePs,
                                      UtilityShader::BloomCompositeAddPs};

[[nodiscard]] id<MTLDevice> device() noexcept {
    return (__bridge id<MTLDevice>)Context::get().device();
}
[[nodiscard]] id<MTLTexture> metal(const Texture* texture) noexcept {
    return texture != nullptr ? (__bridge id<MTLTexture>)texture->texture : nil;
}
[[nodiscard]] Object own(id object) noexcept {
    return (__bridge_retained void*)object;
}

}  // namespace

bool GameBloom::initialize(Format depth_format, std::span<const ScenePassFormat> passes) {
    shutdown();
    depth_format_ = depth_format;
    // From utility.metallib (utility_msl.h renderer_function).
    bool made = true;
    for (unsigned program = 0; program < kProgramCount; ++program) {
        functions_[program] = renderer_function(utility_msl(kShaders[program]));
        if (functions_[program] == nullptr) {
            std::fprintf(stderr, "[bloom] program %u could not be made\n", program);
            made = false;
        }
    }
    ready_ = made && build();
    if (!ready_) {
        destroy();
        std::cerr << "[bloom] Metal passes unavailable: the game draws its own bloom\n";
        return false;
    }
    for (const ScenePassFormat& pass : passes) {
        static_cast<void>(composite_pipeline(pass.color, pass.samples, false));
        static_cast<void>(composite_pipeline(pass.color, pass.samples, true));
    }
    return true;
}

void GameBloom::destroy() noexcept {
    for (Object& pipeline : compute_) {
        release(pipeline);
        pipeline = nullptr;
    }
    for (Composite& composite : composites_) {
        release(composite.pipeline);
    }
    composites_.clear();
    release(sampler_);
    sampler_ = nullptr;
    release(no_depth_);
    no_depth_ = nullptr;
}

void GameBloom::shutdown() noexcept {
    destroy();
    for (Object& function : functions_) {
        release(function);
        function = nullptr;
    }
    ready_ = false;
    kept_ = false;
    glow_given_ = false;
    pending_ = false;
    pending_additive_ = false;
    for (std::shared_ptr<Texture>* t : {&dummy_, &dummy_out_, &keep_, &glow_, &lit_, &work_, &box_tmp_, &mask_, &level1_, &level2_in_, &level2_}) {
        t->reset();
    }
    for (auto& t : blur_h_) t.reset();
    for (auto& t : blur2_h_) t.reset();
}

bool GameBloom::build() {
    @autoreleasepool {
        MTLSamplerDescriptor* const sampler = [MTLSamplerDescriptor new];
        sampler.minFilter = sampler.magFilter = MTLSamplerMinMagFilterLinear;
        sampler.mipFilter = MTLSamplerMipFilterNotMipmapped;
        sampler.sAddressMode = sampler.tAddressMode = sampler.rAddressMode = MTLSamplerAddressModeClampToEdge;
        sampler_ = own([device() newSamplerStateWithDescriptor:sampler]);
        MTLDepthStencilDescriptor* const depth = [MTLDepthStencilDescriptor new];
        depth.depthCompareFunction = MTLCompareFunctionAlways;
        depth.depthWriteEnabled = NO;
        no_depth_ = own([device() newDepthStencilStateWithDescriptor:depth]);
        if (sampler_ == nullptr || no_depth_ == nullptr) {
            std::fprintf(stderr, "[bloom] the sampler or depth state could not be made\n");
            return false;
        }
        for (unsigned program = 0; program < 3u; ++program) {
            NSError* error = nil;
            id<MTLComputePipelineState> const state =
                [device() newComputePipelineStateWithFunction:(__bridge id<MTLFunction>)functions_[program] error:&error];
            if (state == nil) {
                std::fprintf(stderr, "[bloom] compute pipeline %u: %s\n", program,
                             error != nil ? error.localizedDescription.UTF8String : "");
                return false;
            }
            compute_[program] = own(state);
        }
    }
    return true;
}

Object GameBloom::composite_pipeline(Format color_format, unsigned samples, bool additive) {
    for (const Composite& composite : composites_) {
        if (composite.color == color_format && composite.samples == samples && composite.additive == additive) {
            return composite.pipeline;  // null for a key that could not be made: reported once, not tried again
        }
    }
    @autoreleasepool {
        MTLRenderPipelineDescriptor* const descriptor = [MTLRenderPipelineDescriptor new];
        descriptor.vertexFunction = (__bridge id<MTLFunction>)functions_[kCompositeVs];
        descriptor.fragmentFunction = (__bridge id<MTLFunction>)functions_[additive ? kCompositeAddPs : kCompositePs];
        descriptor.colorAttachments[0].pixelFormat = static_cast<MTLPixelFormat>(color_format);
        if (additive) {
            descriptor.colorAttachments[0].blendingEnabled = YES;
            descriptor.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
            descriptor.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
            descriptor.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne;
            descriptor.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOne;
            descriptor.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorZero;
            descriptor.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOne;
            descriptor.colorAttachments[0].writeMask =
                MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue;
        } else {
            descriptor.colorAttachments[0].writeMask = MTLColorWriteMaskAll;
        }
        descriptor.depthAttachmentPixelFormat = static_cast<MTLPixelFormat>(depth_format_);
        descriptor.stencilAttachmentPixelFormat = static_cast<MTLPixelFormat>(depth_format_);
        descriptor.rasterSampleCount = samples;
        NSError* error = nil;
        id<MTLRenderPipelineState> const state = [device() newRenderPipelineStateWithDescriptor:descriptor error:&error];
        if (state == nil) {
            std::fprintf(stderr, "[bloom] composite%s pipeline: %s\n", additive ? " add" : "",
                         error != nil ? error.localizedDescription.UTF8String : "");
            composites_.push_back(Composite{color_format, samples, additive, nullptr, true});
            return nullptr;
        }
        composites_.push_back(Composite{color_format, samples, additive, own(state), false});
    }
    return composites_.back().pipeline;
}

bool GameBloom::ensure(std::shared_ptr<Texture>& target, unsigned width, unsigned height, Format format, bool work,
                       const char* name) {
    if (target && target->width == width && target->height == height && target->format == format) {
        return true;
    }
    target = Context::get().create_texture(width, height, 1u, format, work ? kUseWrite | kUseSample : std::uint32_t{kUseSample},
                                           Storage::Private, name);
    return target != nullptr;
}

// The frame's pixels of the scene target into `target`, made at the scene target's size (the frame is the part of it
// drawn in): a kept or source image trades places with the scene target's own (take_kept_image, take_source_image).
bool GameBloom::copy_frame(Object commands, const Inputs& in, std::shared_ptr<Texture>& target, const char* name) {
    if (!ensure(target, in.whole_width(), in.whole_height(), in.color->format, false, name)) {
        return false;
    }
    @autoreleasepool {
        id<MTLBlitCommandEncoder> const blit = [(__bridge id<MTLCommandBuffer>)commands blitCommandEncoder];
        if (blit == nil) {
            return false;
        }
        blit.label = @(name);
        [blit copyFromTexture:metal(in.color)
                  sourceSlice:0
                  sourceLevel:0
                 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(in.frame_width, in.frame_height, 1)
                    toTexture:metal(target.get())
             destinationSlice:0
             destinationLevel:0
            destinationOrigin:MTLOriginMake(0, 0, 0)];
        [blit endEncoding];
    }
    return true;
}

std::shared_ptr<Texture> GameBloom::take_kept_image() {
    if (glow_) {
        return std::move(glow_);
    }
    return std::move(keep_);
}

void GameBloom::keep_picture(std::shared_ptr<Texture> picture) {
    keep_ = std::move(picture);
    keep_used_ = idle_clock();
    kept_ = true;
}

bool GameBloom::kept_by_trade(const Inputs& in) const {
    return kept_ && keep_ && in.color != nullptr && keep_->width == in.color->width &&
           keep_->height == in.color->height && keep_->format == in.color->format && keep_->samples == 1u;
}

std::shared_ptr<Texture> GameBloom::take_kept_back() {
    kept_ = false;
    return std::move(keep_);
}

void GameBloom::set_aside(std::shared_ptr<Texture> picture) {
    glow_ = std::move(picture);
    glow_used_ = idle_clock();
    kept_ = false;
}

void GameBloom::give_glow(std::shared_ptr<Texture> glow) {
    glow_ = std::move(glow);
    glow_used_ = idle_clock();
    glow_given_ = glow_ != nullptr;
}

void GameBloom::trim_idle() {
    const auto idle = [&](std::uint64_t used) { return idle_since(used); };
    if (idle(keep_used_)) keep_.reset();
    if (idle(glow_used_)) glow_.reset();
    if (idle(lit_used_)) lit_.reset();
    if (idle(work_used_)) {
        for (std::shared_ptr<Texture>* t : {&work_, &box_tmp_, &mask_, &level1_, &blur_h_[0]}) t->reset();
    }
    if (idle(normal_used_)) {
        for (std::shared_ptr<Texture>* t :
             {&blur_h_[1], &blur_h_[2], &level2_in_, &level2_, &blur2_h_[0], &blur2_h_[1], &blur2_h_[2]}) {
            t->reset();
        }
    }
}

bool GameBloom::keep(Object commands, const Inputs& in) {
    kept_ = ready_ && in.color != nullptr && in.frame_width != 0u && in.frame_height != 0u &&
            copy_frame(commands, in, keep_, "bloom kept scene");
    keep_used_ = idle_clock();
    return kept_;
}

void GameBloom::dispatch(Object compute_encoder, Program program, const Constants& c, std::array<const Texture*, 3> sampled,
                         std::array<const Texture*, 3> storage, unsigned width, unsigned height) const {
    id<MTLComputeCommandEncoder> const compute = (__bridge id<MTLComputeCommandEncoder>)compute_encoder;
    [compute setComputePipelineState:(__bridge id<MTLComputePipelineState>)compute_[program]];
    for (unsigned i = 0; i < 3u; ++i) {
        [compute setTexture:metal(sampled[i] != nullptr ? sampled[i] : dummy_.get()) atIndex:i];
        [compute setTexture:metal(storage[i] != nullptr ? storage[i] : dummy_out_.get()) atIndex:3u + i];
    }
    [compute setSamplerState:(__bridge id<MTLSamplerState>)sampler_ atIndex:kLinearSampler];
    [compute setBytes:&c length:sizeof(c) atIndex:kUtilityPushBuffer];
    [compute dispatchThreadgroups:MTLSizeMake((width + 7u) / 8u, (height + 7u) / 8u, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
}

bool GameBloom::prepare(Object commands, const Inputs& in, const Params& p) {
    pending_ = false;
    pending_additive_ = false;
    const bool kept = std::exchange(kept_, false);
    const bool given = std::exchange(glow_given_, false);
    const bool restore = p.kind == Kind::Restore;
    const bool normal = p.kind == Kind::Normal;
    if (!ready_ || in.color == nullptr || in.frame_width == 0u || in.frame_height == 0u ||
        (restore && !kept) || (normal && !kept && !given)) {
        return false;
    }
    const bool additive = !restore && (!normal || given);
    if (restore) {
        keep_used_ = idle_clock();
        composite_width_ = in.frame_width;
        composite_height_ = in.frame_height;
        composite_constants_ = {};
        composite_inputs_[0] = composite_inputs_[1] = composite_inputs_[2] = keep_.get();
        pending_ = true;
        return true;
    }
    if (additive && bloom::adds_nothing(p.threshold, normal ? 0u : p.channel, p.tap1, p.intensity, p.strength)) {
        return false;
    }
    keep_used_ = idle_clock();
    work_used_ = idle_clock();
    if (normal) {
        normal_used_ = idle_clock();
    }
    composite_width_ = in.frame_width;
    composite_height_ = in.frame_height;
    composite_constants_ = {};
    if (!additive && bloom::adds_nothing(p.threshold, 0u, p.tap1, p.intensity, p.strength)) {
        composite_inputs_[0] = composite_inputs_[1] = composite_inputs_[2] = keep_.get();
        pending_ = true;
        return true;
    }
    // A traced frame's glow is light on light (game_bloom_shape.h light_glow): the composite reads the scene it writes over.
    // Its target holds the display's own encoding in every output (RendererMtl::float_scene is false).
    const float light = bloom::light_glow(in.traced, normal, false);
    const bool added = additive && light == 0.0f;
    const bloom::Shape s = bloom::shape_of(in.frame_width, in.frame_height, in.scale);
    // The images at the largest shape of every step the frame may take: a step change makes none again.
    const bloom::Capacity cap = bloom::largest_shape(in.whole_width(), in.whole_height(), kAuthoredLines,
                                                     in.lowest_sixteenths);
    const unsigned blurs1 = normal ? 2u : 1u;
    bool made = ensure(dummy_, 1u, 1u, kWorkFormat, true, "bloom unused slot") &&
                ensure(dummy_out_, 1u, 1u, kWorkFormat, true, "bloom unused slot") &&
                ensure(work_, cap.w1, cap.h1, kWorkFormat, true, "bloom work") &&
                ensure(box_tmp_, cap.w1, cap.h1, kWorkFormat, true, "bloom box") &&
                ensure(mask_, cap.w1, cap.h1, kWorkFormat, true, "bloom mask") &&
                ensure(level1_, cap.w1, cap.h1, kWorkFormat, true, "bloom level 1");
    for (unsigned i = 0; made && i < blurs1; ++i) {
        made = ensure(blur_h_[i], cap.w1, cap.h1, kWorkFormat, true, "bloom level 1 blur");
    }
    if (made && normal) {
        made = ensure(level2_in_, cap.w2, cap.h2, kWorkFormat, true, "bloom level 2 source") &&
               ensure(level2_, cap.w2, cap.h2, kWorkFormat, true, "bloom level 2");
        for (unsigned i = 0; made && i < 3u; ++i) {
            made = ensure(blur2_h_[i], cap.w2, cap.h2, kWorkFormat, true, "bloom level 2 blur");
        }
    }
    if (!made) {
        return false;
    }
    const bloom::Widths w = bloom::widths_of(normal, s, in.frame_width, in.frame_height, p.ring_x, p.ring_y);
    @autoreleasepool {
        id<MTLComputeCommandEncoder> const compute = [(__bridge id<MTLCommandBuffer>)commands computeCommandEncoder];
        if (compute == nil) {
            return false;  // no encoder (memory, or a lost device): the frame goes without the bloom
        }
        compute.label = @"game bloom";
        const Object encoder = (__bridge void*)compute;
        // Selection source: dedicated glow target (`given`), or live `in.color` in place (simple or MSAA normal fallback).
        {
            Constants c{};
            c.size[0] = s.w1;
            c.size[1] = s.h1;
            c.size[2] = s.f;
            c.sigma[0] = light;
            c.sigma[1] = bloom::halo_light(light, normal);
            c.uv[0] = static_cast<float>(in.frame_width);
            c.uv[1] = static_cast<float>(in.frame_height);
            dispatch(encoder, kDown, c, {given ? glow_.get() : in.color, nullptr, nullptr}, {work_.get(), nullptr, nullptr},
                     s.w1, s.h1);
        }
        // The game's 4 x 4 pixel footprint (across, then down with the selection).
        const bool across = s.box > 1.0f;
        if (across) {
            Constants c{};
            c.size[0] = s.w1;
            c.size[1] = s.h1;
            c.params[0] = s.box;
            c.params[1] = -1.0f;
            dispatch(encoder, kBox, c, {work_.get(), nullptr, nullptr}, {box_tmp_.get(), nullptr, nullptr}, s.w1, s.h1);
        }
        {
            Constants c{};
            c.size[0] = s.w1;
            c.size[1] = s.h1;
            c.size[3] = 1u;
            c.params[0] = s.box;
            c.params[1] = light != 0.0f ? -1.0f : bloom::selection_boundary(p.threshold, normal ? 0u : p.channel);  // light: chosen above
            c.params[2] = static_cast<float>(normal ? 0u : std::min(p.channel, 3u));
            dispatch(encoder, kBox, c, {(across ? box_tmp_ : work_).get(), nullptr, nullptr}, {mask_.get(), nullptr, nullptr},
                     s.w1, s.h1);
        }
        // Level 1: the rings' Gaussians across, then down, summed at the taps' weight (normal: clamped, as the scene
        // target holds it).
        {
            Constants c{};
            c.size[0] = s.w1;
            c.size[1] = s.h1;
            c.size[2] = blurs1;
            for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = w.x1[i];
            dispatch(encoder, kBlur, c, {mask_.get(), nullptr, nullptr},
                     {blur_h_[0].get(), blurs1 > 1u ? blur_h_[1].get() : nullptr, nullptr}, s.w1, s.h1);
            c.size[3] = 1u;
            for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = w.y1[i];
            c.params[0] = light != 0.0f ? 1.0f / static_cast<float>(blurs1)
                                        : (normal ? bloom::kLevel1Taps : bloom::kSimpleTaps) * std::clamp(p.tap1, 0.0f, 1.0f);
            c.params[1] = normal && light == 0.0f ? 1.0f : 0.0f;
            dispatch(encoder, kBlur, c, {blur_h_[0].get(), blurs1 > 1u ? blur_h_[1].get() : nullptr, nullptr},
                     {level1_.get(), nullptr, nullptr}, s.w1, s.h1);
        }
        // Level 2 (normal): level 1 in n x n boxes, its three rings' Gaussians.
        if (normal) {
            Constants c{};
            c.size[0] = s.w2;
            c.size[1] = s.h2;
            c.size[2] = s.n;
            c.params[0] = bloom::source_ceiling(light != 0.0f);
            c.uv[0] = static_cast<float>(s.w1);
            c.uv[1] = static_cast<float>(s.h1);
            dispatch(encoder, kDown, c, {level1_.get(), nullptr, nullptr}, {level2_in_.get(), nullptr, nullptr}, s.w2, s.h2);
            c = {};
            c.size[0] = s.w2;
            c.size[1] = s.h2;
            c.size[2] = 3u;
            for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = w.x2[i];
            dispatch(encoder, kBlur, c, {level2_in_.get(), nullptr, nullptr},
                     {blur2_h_[0].get(), blur2_h_[1].get(), blur2_h_[2].get()}, s.w2, s.h2);
            c.size[3] = 1u;
            for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = w.y2[i];
            c.params[0] = light != 0.0f ? 1.0f / 3.0f : bloom::kLevel2Taps * std::clamp(p.tap2, 0.0f, 1.0f);
            c.params[1] = light != 0.0f ? 0.0f : 1.0f;
            dispatch(encoder, kBlur, c, {blur2_h_[0].get(), blur2_h_[1].get(), blur2_h_[2].get()},
                     {level2_.get(), nullptr, nullptr}, s.w2, s.h2);
        }
        [compute endEncoding];
    }
    if (additive && !added && !copy_frame(commands, in, lit_, "bloom lit scene")) {
        return false;
    }
    Constants& c = composite_constants_;
    c.params[0] = std::clamp(p.intensity, 0.0f, 1.0f);
    c.params[1] = std::max(p.strength, 0.0f) * bloom::glow_share(in.traced, normal);
    c.params[2] = normal ? 1.0f : 2.0f;
    c.params[3] = light != 0.0f ? 1.0f + light : 0.0f;
    // The simple bloom's second level is level 1 again.
    const bloom::CompositeUv uv = bloom::composite_uv(s, normal ? cap : bloom::Capacity{cap.w1, cap.h1, cap.w1, cap.h1});
    std::copy(std::begin(uv.uv), std::end(uv.uv), c.uv);
    std::copy(std::begin(uv.limit), std::end(uv.limit), c.sigma);
    lit_used_ = idle_clock();
    composite_inputs_[0] = added ? level1_.get() : additive ? lit_.get() : keep_.get();
    composite_inputs_[1] = level1_.get();
    composite_inputs_[2] = normal ? level2_.get() : level1_.get();
    pending_ = true;
    pending_additive_ = added;
    return true;
}

bool GameBloom::prepare_draw_back(Format color_format, unsigned samples) {
    return ready_ && composite_pipeline(color_format, samples, false) != nullptr;
}

void GameBloom::draw_back(Object encoder, Format color_format, unsigned samples, const Texture& picture, unsigned width,
                          unsigned height) {
    const Object pipeline = composite_pipeline(color_format, samples, false);  // made by prepare_draw_back
    if (pipeline == nullptr) {
        return;  // not made (the key failed): no composite, the pass goes on with what it has
    }
    const Constants constants{};  // kind 0: the picture alone
    id<MTLRenderCommandEncoder> const pass = (__bridge id<MTLRenderCommandEncoder>)encoder;
    [pass setRenderPipelineState:(__bridge id<MTLRenderPipelineState>)pipeline];
    [pass setDepthStencilState:(__bridge id<MTLDepthStencilState>)no_depth_];
    [pass setCullMode:MTLCullModeNone];
    [pass setTriangleFillMode:MTLTriangleFillModeFill];
    [pass setDepthClipMode:MTLDepthClipModeClip];
    [pass setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];
    for (unsigned i = 0; i < 3u; ++i) {
        [pass setFragmentTexture:metal(&picture) atIndex:i];
    }
    [pass setFragmentSamplerState:(__bridge id<MTLSamplerState>)sampler_ atIndex:kLinearSampler];
    [pass setVertexBytes:&constants length:sizeof(Constants) atIndex:kUtilityPushBuffer];
    [pass setFragmentBytes:&constants length:sizeof(Constants) atIndex:kUtilityPushBuffer];
    [pass setViewport:MTLViewport{0.0, 0.0, static_cast<double>(width), static_cast<double>(height), 0.0, 1.0}];
    [pass setScissorRect:MTLScissorRect{0u, 0u, width, height}];
    [pass drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
}

void GameBloom::finish(Object encoder, Format color_format, unsigned samples) {
    if (!std::exchange(pending_, false)) {
        pending_additive_ = false;
        return;
    }
    const bool additive = std::exchange(pending_additive_, false);
    const Object pipeline = composite_pipeline(color_format, samples, additive);
    if (pipeline == nullptr) {
        return;
    }
    id<MTLRenderCommandEncoder> const pass = (__bridge id<MTLRenderCommandEncoder>)encoder;
    [pass setRenderPipelineState:(__bridge id<MTLRenderPipelineState>)pipeline];
    [pass setDepthStencilState:(__bridge id<MTLDepthStencilState>)no_depth_];
    [pass setCullMode:MTLCullModeNone];
    [pass setTriangleFillMode:MTLTriangleFillModeFill];
    [pass setDepthClipMode:MTLDepthClipModeClip];
    [pass setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];
    for (unsigned i = 0; i < 3u; ++i) {
        [pass setFragmentTexture:metal(composite_inputs_[i]) atIndex:i];
    }
    [pass setFragmentSamplerState:(__bridge id<MTLSamplerState>)sampler_ atIndex:kLinearSampler];
    [pass setVertexBytes:&composite_constants_ length:sizeof(Constants) atIndex:kUtilityPushBuffer];
    [pass setFragmentBytes:&composite_constants_ length:sizeof(Constants) atIndex:kUtilityPushBuffer];
    [pass setViewport:MTLViewport{0.0, 0.0, static_cast<double>(composite_width_), static_cast<double>(composite_height_), 0.0, 1.0}];
    [pass setScissorRect:MTLScissorRect{0u, 0u, composite_width_, composite_height_}];
    [pass drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
}

}  // namespace galaxy::render::mtl
