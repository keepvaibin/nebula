// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// MetalFX on Metal: the spatial scaler (mtl/metalfx_mtl.h) and the temporal scaler (mtl/temporal_upscaler_mtl.h).
// The framework is linked weakly (it came with macOS 13 and iOS 16): every use is behind an availability check and
// the device's own word (DeviceCaps::metalfx_spatial, metalfx_temporal).
//
// The temporal scaler's inputs are the other temporal upscalers' (vk/temporal_upscaler_vk.h), which are what Apple's
// header asks for: motion in render pixels pointing to where each pixel was in the frame before
// (motionVectorScale 1), the jitter as the offset that returns to the unjittered frame (the projection's offset, as
// sgsr2.hlsl adds it), and a reversed depth.
//
// The denoised scaler (OS 26) takes the whole picture as light with the tracer's guides (rt_denoiser.h DenoiseGuides) and
// gives it denoised at the output size.
#import <Metal/Metal.h>
// The iOS Simulator's SDK has no MetalFX: there the makers below give none, and the renderer takes FSR 1 and its own
// temporal upscalers, as on a device whose GPU has no MetalFX (DeviceCaps::metalfx_spatial, metalfx_temporal false).
#if __has_include(<MetalFX/MetalFX.h>)
#define NEBULA_METALFX 1
#import <MetalFX/MetalFX.h>
#else
#define NEBULA_METALFX 0
#endif

#include "galaxy/render/halton.h"
#include "galaxy/render/mtl/metalfx_mtl.h"
#include "galaxy/render/mtl/temporal_upscaler_mtl.h"
#include "galaxy/render/mtl/utility_msl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <utility>

namespace galaxy::render::mtl {

#if NEBULA_METALFX
namespace {

[[nodiscard]] id<MTLDevice> device() noexcept {
    return (__bridge id<MTLDevice>)Context::get().device();
}
[[nodiscard]] id<MTLTexture> metal(const Texture& texture) noexcept {
    return (__bridge id<MTLTexture>)texture.texture;
}

// As FSR's sequence: eight phases at native size, more the larger the enlargement.
[[nodiscard]] unsigned jitter_phases(unsigned render_width, unsigned output_width) noexcept {
    const float ratio = render_width != 0u ? static_cast<float>(output_width) / static_cast<float>(render_width) : 1.0f;
    return static_cast<unsigned>(std::clamp(std::lround(8.0f * ratio * ratio), 8l, 64l));
}
void jitter_at(unsigned index, unsigned phase_count, float& x, float& y) noexcept {
    const unsigned i = phase_count != 0u ? index % phase_count + 1u : index + 1u;
    x = halton(i, 2u) - 0.5f;
    y = halton(i, 3u) - 0.5f;
}

API_AVAILABLE(macos(13.0), ios(16.0))
class MetalFxSpatial final : public SpatialScaler {
public:
    bool create(unsigned input_width, unsigned input_height, unsigned output_width, unsigned output_height, Format color_format,
                Format output_format) {
        @autoreleasepool {
            MTLFXSpatialScalerDescriptor* const descriptor = [MTLFXSpatialScalerDescriptor new];
            descriptor.inputWidth = input_width;
            descriptor.inputHeight = input_height;
            descriptor.outputWidth = output_width;
            descriptor.outputHeight = output_height;
            descriptor.colorTextureFormat = static_cast<MTLPixelFormat>(color_format);
            descriptor.outputTextureFormat = static_cast<MTLPixelFormat>(output_format);
            // The picture is display values (gamma), as the window shows them.
            descriptor.colorProcessingMode = MTLFXSpatialScalerColorProcessingModePerceptual;
            scaler_ = [descriptor newSpatialScalerWithDevice:device()];
        }
        input_width_ = input_width;
        input_height_ = input_height;
        output_width_ = output_width;
        output_height_ = output_height;
        color_format_ = color_format;
        output_format_ = output_format;
        return scaler_ != nil;
    }
    bool matches(unsigned input_width, unsigned input_height, unsigned output_width, unsigned output_height, Format color_format,
                 Format output_format) const noexcept override {
        return input_width == input_width_ && input_height == input_height_ && output_width == output_width_ &&
               output_height == output_height_ && color_format == color_format_ && output_format == output_format_;
    }
    std::uint32_t output_use() const noexcept override { return static_cast<std::uint32_t>(scaler_.outputTextureUsage); }
    void encode(Object commands, const Texture& color, const Texture& output) override {
        scaler_.colorTexture = metal(color);
        scaler_.outputTexture = metal(output);
        scaler_.inputContentWidth = input_width_;
        scaler_.inputContentHeight = input_height_;
        [scaler_ encodeToCommandBuffer:(__bridge id<MTLCommandBuffer>)commands];
        scaler_.colorTexture = nil;
        scaler_.outputTexture = nil;
    }

private:
    id<MTLFXSpatialScaler> scaler_ = nil;
    unsigned input_width_ = 0u, input_height_ = 0u, output_width_ = 0u, output_height_ = 0u;
    Format color_format_ = Format::None, output_format_ = Format::None;
};

API_AVAILABLE(macos(13.0), ios(16.0))
class MetalFxTemporal final : public TemporalUpscaler {
public:
    bool create(unsigned render_width, unsigned render_height, unsigned output_width, unsigned output_height, Format color_format,
                Format output_format) {
        render_width_ = render_width;
        render_height_ = render_height;
        output_width_ = output_width;
        output_height_ = output_height;
        color_format_ = color_format;
        // Dynamic resolution: the scene may be drawn in a smaller part of the input textures each frame (the scaler's
        // inputContentWidth and inputContentHeight), at scale factors (output over input content) between the one at the
        // whole render size and the device's largest. The device's range is known from macOS 14 and iOS 17; before
        // that, or where the whole render size is outside it, the scaler takes the whole render size alone.
        float whole_scale = 0.0f, largest_scale = 0.0f;
        if (@available(macOS 14.0, iOS 17.0, *)) {
            const float device_min = [MTLFXTemporalScalerDescriptor supportedInputContentMinScaleForDevice:device()];
            const float device_max = [MTLFXTemporalScalerDescriptor supportedInputContentMaxScaleForDevice:device()];
            whole_scale = std::min(static_cast<float>(output_width) / static_cast<float>(std::max(render_width, 1u)),
                                   static_cast<float>(output_height) / static_cast<float>(std::max(render_height, 1u)));
            if (whole_scale >= device_min && whole_scale <= device_max && device_max > 0.0f) {
                largest_scale = device_max;
            }
        }
        @autoreleasepool {
            // The scene's own depth (with its stencil) first; a scaler that refuses it gets a copy of the depth alone.
            // With dynamic content first, then without, should the scaler refuse it.
            for (const bool dynamic : {largest_scale > 0.0f, false}) {
            for (const bool direct_depth : {true, false}) {
                MTLFXTemporalScalerDescriptor* const descriptor = [MTLFXTemporalScalerDescriptor new];
                descriptor.inputWidth = render_width;
                descriptor.inputHeight = render_height;
                descriptor.outputWidth = output_width;
                descriptor.outputHeight = output_height;
                descriptor.colorTextureFormat = static_cast<MTLPixelFormat>(color_format);
                descriptor.depthTextureFormat = direct_depth ? MTLPixelFormatDepth32Float_Stencil8 : MTLPixelFormatDepth32Float;
                descriptor.motionTextureFormat = MTLPixelFormatRG16Float;
                descriptor.outputTextureFormat = static_cast<MTLPixelFormat>(output_format);
                // The scene is display values, in half floats too (the scene drawn for the denoised scaler): nothing to expose.
                descriptor.autoExposureEnabled = NO;
                descriptor.inputContentPropertiesEnabled = dynamic ? YES : NO;
                if (dynamic) {
                    descriptor.inputContentMinScale = whole_scale;
                    descriptor.inputContentMaxScale = largest_scale;
                }
                // The reactive mask (macOS 14.4, iOS 17.4): the blended draws' alpha (the scene's aux 2 target, R8),
                // where the scaler keeps less history, so particles and other fast transparent draws leave no trail.
                bool reactive = false;
                if (@available(macOS 14.4, iOS 17.4, *)) {
                    descriptor.reactiveMaskTextureEnabled = YES;
                    descriptor.reactiveMaskTextureFormat = MTLPixelFormatR8Unorm;
                    reactive = true;
                }
                scaler_ = [descriptor newTemporalScalerWithDevice:device()];
                if (scaler_ != nil) {
                    direct_depth_ = direct_depth;
                    dynamic_ = dynamic;
                    reactive_ = reactive;
                    break;
                }
            }
            if (scaler_ != nil) {
                break;
            }
            }
            if (scaler_ == nil) {
                return false;
            }
            if (!direct_depth_ && !make_depth_copy()) {
                return false;
            }
            // The mask is drawn and sampled (kUseTarget | kUseSample): a scaler that wants more of it reads none.
            if (reactive_) {
                if (@available(macOS 14.4, iOS 17.4, *)) {
                    const MTLTextureUsage wanted = scaler_.reactiveTextureUsage;
                    if ((wanted & ~(MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget)) != 0u) {
                        std::fprintf(stderr, "[metalfx] the reactive mask wants usage 0x%lx: not read\n",
                                     static_cast<unsigned long>(wanted));
                        reactive_ = false;
                    }
                }
            }
        }
        // The narrowest content at the largest factor (each axis: a step takes the same share of both): wide enough
        // that output over content stays within it.
        smallest_width_ = render_width_;
        if (dynamic_) {
            const double by_width = static_cast<double>(output_width_) / largest_scale;
            const double by_height = static_cast<double>(output_height_) / largest_scale * render_width_ / render_height_;
            unsigned width = static_cast<unsigned>(std::ceil(std::max(by_width, by_height)));
            while (width < render_width_ && static_cast<double>(output_width_) / width > largest_scale) {
                ++width;
            }
            smallest_width_ = std::clamp(width, 1u, render_width_);
        }
        return true;
    }

    unsigned smallest_render_width() const noexcept override { return smallest_width_; }
    bool reads_reactive() const noexcept override { return reactive_; }

    bool evaluate(const TemporalUpscaleInputs& in) override {
        // The scene's part of the inputs: the whole render size, or with dynamic content any part of it.
        const bool part_ok = dynamic_ ? in.render_width != 0u && in.render_height != 0u && in.render_width <= render_width_ &&
                                            in.render_height <= render_height_
                                      : in.render_width == render_width_ && in.render_height == render_height_;
        if (in.commands == nullptr || in.color == nullptr || in.depth == nullptr || in.motion == nullptr || in.output == nullptr ||
            in.color->format != color_format_ || !part_ok || in.output_width != output_width_ || in.output_height != output_height_) {
            return false;
        }
        id<MTLCommandBuffer> const commands = (__bridge id<MTLCommandBuffer>)in.commands;
        @autoreleasepool {
            id<MTLTexture> depth = metal(*in.depth);
            if (!direct_depth_) {
                MTLRenderPassDescriptor* const pass = [MTLRenderPassDescriptor renderPassDescriptor];
                pass.depthAttachment.texture = metal(*depth_copy_);
                pass.depthAttachment.loadAction = MTLLoadActionDontCare;
                pass.depthAttachment.storeAction = MTLStoreActionStore;
                id<MTLRenderCommandEncoder> const copy = [commands renderCommandEncoderWithDescriptor:pass];
                if (copy == nil) {
                    return false;  // no encoder (memory, or a lost device): this frame is not upscaled
                }
                copy.label = @"depth for MetalFX";
                [copy setRenderPipelineState:depth_pipeline_];
                [copy setDepthStencilState:depth_write_];
                [copy setFragmentTexture:depth atIndex:0];
                [copy drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [copy endEncoding];
                depth = metal(*depth_copy_);
            }
            scaler_.colorTexture = metal(*in.color);
            scaler_.depthTexture = depth;
            scaler_.motionTexture = metal(*in.motion);
            scaler_.outputTexture = metal(*in.output);
            scaler_.inputContentWidth = in.render_width;
            scaler_.inputContentHeight = in.render_height;
            scaler_.jitterOffsetX = in.jitter_x;
            scaler_.jitterOffsetY = in.jitter_y;
            scaler_.motionVectorScaleX = 1.0f;
            scaler_.motionVectorScaleY = 1.0f;
            scaler_.depthReversed = YES;
            scaler_.reset = in.reset ? YES : NO;
            const bool reactive = reactive_ && in.reactive != nullptr;
            if (reactive) {
                if (@available(macOS 14.4, iOS 17.4, *)) {
                    scaler_.reactiveMaskTexture = metal(*in.reactive);
                }
            }
            [scaler_ encodeToCommandBuffer:commands];
            scaler_.colorTexture = nil;
            scaler_.depthTexture = nil;
            scaler_.motionTexture = nil;
            scaler_.outputTexture = nil;
            if (reactive) {
                if (@available(macOS 14.4, iOS 17.4, *)) {
                    scaler_.reactiveMaskTexture = nil;
                }
            }
        }
        return true;
    }

    unsigned jitter_phase_count(unsigned render_width, unsigned output_width) const override {
        return jitter_phases(render_width, output_width);
    }
    void jitter_offset(unsigned index, unsigned phase_count, float& x, float& y) const override { jitter_at(index, phase_count, x, y); }
    const char* name() const noexcept override { return "MetalFX temporal"; }
    bool writes_output() const noexcept override { return true; }
    [[nodiscard]] std::uint32_t output_use() const noexcept { return static_cast<std::uint32_t>(scaler_.outputTextureUsage); }

private:
    bool make_depth_copy() {
        depth_copy_ = Context::get().create_texture(render_width_, render_height_, 1u, Format::Depth32f, kUseTarget | kUseSample,
                                                    Storage::Private, "depth for MetalFX");
        // The scene's depth as a texture of depth alone, where the scaler takes no depth with a stencil beside it: a
        // full-target draw that writes each pixel's depth (utility_msl.h kDepthCopyVsMsl and kDepthCopyPsMsl, from
        // utility.metallib).
        id<MTLFunction> const corner = (__bridge_transfer id<MTLFunction>)renderer_function(kDepthCopyVsMsl);
        id<MTLFunction> const depth_of = (__bridge_transfer id<MTLFunction>)renderer_function(kDepthCopyPsMsl);
        if (!depth_copy_ || corner == nil || depth_of == nil) {
            std::fprintf(stderr, "[metalfx] the depth copy: %s\n", !depth_copy_ ? "no texture" : "its functions could not be made");
            return false;
        }
        NSError* error = nil;
        MTLRenderPipelineDescriptor* const descriptor = [MTLRenderPipelineDescriptor new];
        descriptor.vertexFunction = corner;
        descriptor.fragmentFunction = depth_of;
        descriptor.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
        depth_pipeline_ = [device() newRenderPipelineStateWithDescriptor:descriptor error:&error];
        MTLDepthStencilDescriptor* const depth = [MTLDepthStencilDescriptor new];
        depth.depthCompareFunction = MTLCompareFunctionAlways;
        depth.depthWriteEnabled = YES;
        depth_write_ = [device() newDepthStencilStateWithDescriptor:depth];
        return depth_pipeline_ != nil && depth_write_ != nil;
    }

    id<MTLFXTemporalScaler> scaler_ = nil;
    bool direct_depth_ = true;
    bool dynamic_ = false;            // inputContentPropertiesEnabled: each frame's content may be a part of the inputs
    bool reactive_ = false;           // reactiveMaskTextureEnabled: evaluate reads the reactive mask
    Format color_format_ = Format::None;
    unsigned smallest_width_ = 0u;    // the narrowest content the scaler takes (dynamic resolution's floor)
    std::shared_ptr<Texture> depth_copy_;
    id<MTLRenderPipelineState> depth_pipeline_ = nil;
    id<MTLDepthStencilState> depth_write_ = nil;
    unsigned render_width_ = 0u, render_height_ = 0u, output_width_ = 0u, output_height_ = 0u;
};

// The SDK has the denoised scaler from 26 on. A build with an older one has none, as on an older system.
#if (defined(__MAC_26_0) && defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_26_0) || \
    (defined(__IPHONE_26_0) && defined(__IPHONE_OS_VERSION_MAX_ALLOWED) && __IPHONE_OS_VERSION_MAX_ALLOWED >= __IPHONE_26_0)
#define NEBULA_METALFX_DENOISED 1

API_AVAILABLE(macos(26.0), ios(26.0))
class MetalFxDenoised final : public TemporalUpscaler, public rt::Denoiser {
public:
    ~MetalFxDenoised() override {
        std::fprintf(stderr, "[metalfx] the denoised scaler ends: %llu frames denoised, %llu by the plain one, %llu refused\n",
                     static_cast<unsigned long long>(denoised_), static_cast<unsigned long long>(plain_frames_),
                     static_cast<unsigned long long>(refused_));
    }

    bool create(unsigned render_width, unsigned render_height, unsigned output_width, unsigned output_height) {
        render_width_ = render_width;
        render_height_ = render_height;
        output_width_ = output_width;
        output_height_ = output_height;
        @autoreleasepool {
            MTLFXTemporalDenoisedScalerDescriptor* const descriptor = [MTLFXTemporalDenoisedScalerDescriptor new];
            descriptor.inputWidth = render_width;
            descriptor.inputHeight = render_height;
            descriptor.outputWidth = output_width;
            descriptor.outputHeight = output_height;
            // The picture as light (rt_light_boundary.hlsl) and the guides, in the formats the tracer writes (rt_walk.cpp kInfo).
            descriptor.colorTextureFormat = MTLPixelFormatRGBA16Float;
            descriptor.outputTextureFormat = MTLPixelFormatRGBA16Float;
            descriptor.depthTextureFormat = MTLPixelFormatDepth32Float_Stencil8;
            descriptor.motionTextureFormat = MTLPixelFormatRG16Float;
            descriptor.diffuseAlbedoTextureFormat = MTLPixelFormatRGBA16Float;
            descriptor.specularAlbedoTextureFormat = MTLPixelFormatRGBA16Float;
            descriptor.normalTextureFormat = MTLPixelFormatRGBA16Float;
            descriptor.roughnessTextureFormat = MTLPixelFormatR16Float;
            descriptor.specularHitDistanceTextureEnabled = YES;
            descriptor.specularHitDistanceTextureFormat = MTLPixelFormatR16Float;
            descriptor.reactiveMaskTextureEnabled = YES;
            descriptor.reactiveMaskTextureFormat = MTLPixelFormatR8Unorm;
            // Water and glass, which the tracer's own filter takes: their waves have no motion to give (GuideForm::clear_apart).
            descriptor.denoiseStrengthMaskTextureEnabled = YES;
            descriptor.denoiseStrengthMaskTextureFormat = MTLPixelFormatR16Float;
            // 1 is reference white in the light given (display_transform.hlsli): no exposure to find.
            descriptor.autoExposureEnabled = NO;
            descriptor.requiresSynchronousInitialization = YES;  // whole from its first frame: it is made on a worker
            scaler_ = [descriptor newTemporalDenoisedScalerWithDevice:device()];
            if (scaler_ == nil) {
                return false;
            }
            // What each texture was made with covers what the scaler asks of it, or it is not used.
            constexpr MTLTextureUsage kGuide = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
            constexpr MTLTextureUsage kDrawn = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
            const MTLTextureUsage guides = scaler_.colorTextureUsage | scaler_.diffuseAlbedoTextureUsage | scaler_.specularAlbedoTextureUsage |
                                           scaler_.normalTextureUsage | scaler_.roughnessTextureUsage | scaler_.specularHitDistanceTextureUsage |
                                           scaler_.denoiseStrengthMaskTextureUsage;
            const MTLTextureUsage drawn = scaler_.depthTextureUsage | scaler_.motionTextureUsage | scaler_.reactiveTextureUsage;
            const MTLTextureUsage beyond = (guides & ~kGuide) | (drawn & ~kDrawn) | (scaler_.outputTextureUsage & ~(kGuide | kDrawn));
            if (beyond != 0u) {
                std::fprintf(stderr, "[metalfx] the denoised scaler wants usage 0x%lx of a texture that has it not\n",
                             static_cast<unsigned long>(beyond));
                return false;
            }
        }
        return true;
    }

    // rt::Denoiser: every signal raw, the roughness apart.
    [[nodiscard]] std::uint32_t raw_signals() const noexcept override { return given_up_ ? 0u : rt::kSignalAll; }
    [[nodiscard]] rt::GuideForm guide_form() const noexcept override {
        rt::GuideForm form;
        form.roughness_apart = true;
        form.clear_apart = true;
        // Waves have no motion vectors: without a floor the scaler's own history smoothed the water's ripples away. Measured on an M6
        // at 1920x928 to 3840x1856, Beach Bowl: at 0.3 and 0.6 the shallows stayed smooth, at 0.9 they match the tracer's own filters'.
        form.clear_reactive = 0.9f;
        return form;
    }
    void guides(const rt::DenoiseGuides& guides) noexcept override { guides_ = guides; }
    [[nodiscard]] rt::DenoiseGuides pending_guides() const noexcept override { return guides_; }

    [[nodiscard]] rt::Denoiser* denoiser() noexcept override { return this; }
    void take_plain(std::unique_ptr<TemporalUpscaler> plain) override { plain_ = std::move(plain); }
    // It has no content size of its own: the whole render size each frame.
    [[nodiscard]] unsigned smallest_render_width() const noexcept override { return render_width_; }
    [[nodiscard]] bool reads_reactive() const noexcept override { return true; }
    [[nodiscard]] const char* name() const noexcept override { return "MetalFX denoised"; }
    [[nodiscard]] bool writes_output() const noexcept override { return true; }
    [[nodiscard]] unsigned jitter_phase_count(unsigned render_width, unsigned output_width) const override {
        return jitter_phases(render_width, output_width);
    }
    void jitter_offset(unsigned index, unsigned phase_count, float& x, float& y) const override { jitter_at(index, phase_count, x, y); }

    bool evaluate(const TemporalUpscaleInputs& in) override {
        const rt::DenoiseGuides guides = std::exchange(guides_, rt::DenoiseGuides{});
        // A frame without guides or without its light (the title, a menu: no traced picture) goes through the plain scaler. Each
        // of the two starts over after the other's frames: its history is of the pictures before them.
        if (!guides.valid || guides.light == nullptr || guides.light_out == nullptr) {
            given_up_ = given_up_ || (guides.valid && refusals_.last(false));
            TemporalUpscaleInputs plain = in;
            plain.reset = in.reset || last_ != Last::Plain;
            last_ = Last::Plain;
            ++plain_frames_;
            return plain_ != nullptr && plain_->evaluate(plain);
        }
        const Texture* const taken[] = {static_cast<const Texture*>(guides.light), static_cast<const Texture*>(guides.diffuse_albedo),
                                        static_cast<const Texture*>(guides.specular_albedo), static_cast<const Texture*>(guides.normal_roughness),
                                        static_cast<const Texture*>(guides.roughness), static_cast<const Texture*>(guides.hit_distance),
                                        static_cast<const Texture*>(guides.left_alone),
                                        in.depth, in.motion, in.reactive};
        bool whole = in.commands != nullptr && in.render_width == render_width_ && in.render_height == render_height_ &&
                     in.output_width == output_width_ && in.output_height == output_height_;
        for (const Texture* texture : taken) {
            whole = whole && texture != nullptr && texture->width == render_width_ && texture->height == render_height_;
        }
        const auto* const out = static_cast<const Texture*>(guides.light_out);
        if (!whole || out->width != output_width_ || out->height != output_height_) {
            given_up_ = given_up_ || refusals_.last(false);
            last_ = Last::None;
            if (refused_++ == 0u) {
                std::fprintf(stderr, "[metalfx] a frame the denoised scaler does not take (%ux%u of %ux%u, its light %ux%u): not upscaled\n",
                             in.render_width, in.render_height, render_width_, render_height_, out->width, out->height);
            }
            return false;
        }
        (void)refusals_.last(true);
        @autoreleasepool {
            scaler_.colorTexture = metal(*taken[0]);
            scaler_.diffuseAlbedoTexture = metal(*taken[1]);
            scaler_.specularAlbedoTexture = metal(*taken[2]);
            scaler_.normalTexture = metal(*taken[3]);
            scaler_.roughnessTexture = metal(*taken[4]);
            scaler_.specularHitDistanceTexture = metal(*taken[5]);
            scaler_.denoiseStrengthMaskTexture = metal(*taken[6]);
            scaler_.depthTexture = metal(*in.depth);
            scaler_.motionTexture = metal(*in.motion);
            scaler_.reactiveMaskTexture = metal(*in.reactive);
            scaler_.outputTexture = metal(*out);
            scaler_.jitterOffsetX = in.jitter_x;
            scaler_.jitterOffsetY = in.jitter_y;
            scaler_.motionVectorScaleX = 1.0f;
            scaler_.motionVectorScaleY = 1.0f;
            scaler_.depthReversed = YES;
            scaler_.preExposure = 1.0f;
            scaler_.shouldResetHistory = in.reset || last_ != Last::Denoised ? YES : NO;
            scaler_.worldToViewMatrix = view_of(guides.world_to_view);
            scaler_.viewToClipMatrix = clip_of(in);
            [scaler_ encodeToCommandBuffer:(__bridge id<MTLCommandBuffer>)in.commands];
            // The command buffer holds them until it completes; let go here, so a resize frees them.
            scaler_.colorTexture = nil;
            scaler_.diffuseAlbedoTexture = nil;
            scaler_.specularAlbedoTexture = nil;
            scaler_.normalTexture = nil;
            scaler_.roughnessTexture = nil;
            scaler_.specularHitDistanceTexture = nil;
            scaler_.denoiseStrengthMaskTexture = nil;
            scaler_.depthTexture = nil;
            scaler_.motionTexture = nil;
            scaler_.reactiveMaskTexture = nil;
            scaler_.outputTexture = nil;
        }
        last_ = Last::Denoised;
        ++denoised_;
        return true;
    }

private:
    enum class Last : std::uint8_t { None, Plain, Denoised };

    // The rows of a 3x4 matrix (the eye looks down -z) as Metal's columns.
    static simd_float4x4 view_of(const float (&rows)[12]) noexcept {
        simd_float4x4 m = matrix_identity_float4x4;
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 4; ++column) {
                m.columns[column][row] = rows[row * 4 + column];
            }
        }
        return m;
    }
    // The projection without its jitter: 1 at the near plane, 0 at the far one.
    static simd_float4x4 clip_of(const TemporalUpscaleInputs& in) noexcept {
        const float down = 1.0f / std::tan(0.5f * in.fov_y);
        const float aspect = static_cast<float>(in.output_width) / static_cast<float>(std::max(in.output_height, 1u));
        const float room = std::max(in.camera_far - in.camera_near, 1e-6f);
        simd_float4x4 m{};
        m.columns[0][0] = down / aspect;
        m.columns[1][1] = down;
        m.columns[2][2] = in.camera_near / room;
        m.columns[2][3] = -1.0f;
        m.columns[3][2] = in.camera_near * in.camera_far / room;
        return m;
    }

    id<MTLFXTemporalDenoisedScaler> scaler_ = nil;
    std::unique_ptr<TemporalUpscaler> plain_;
    rt::DenoiseGuides guides_{};
    rt::DenoiserRefusals refusals_;
    bool given_up_ = false;  // it refused frame after frame: the built-in denoiser, or no tracing, until the next one is made
    Last last_ = Last::None;
    unsigned render_width_ = 0u, render_height_ = 0u, output_width_ = 0u, output_height_ = 0u;
    std::uint64_t denoised_ = 0u, plain_frames_ = 0u, refused_ = 0u;
};
#endif

}  // namespace
#endif

std::unique_ptr<SpatialScaler> create_spatial_scaler(unsigned input_width, unsigned input_height, unsigned output_width,
                                                     unsigned output_height, Format color_format, Format output_format) {
    if (!NEBULA_METALFX || !Context::get().caps().metalfx_spatial) {
        return nullptr;
    }
#if NEBULA_METALFX
    if (@available(macOS 13.0, iOS 16.0, *)) {
        auto scaler = std::make_unique<MetalFxSpatial>();
        if (scaler->create(input_width, input_height, output_width, output_height, color_format, output_format)) {
            return scaler;
        }
        std::fprintf(stderr, "[metalfx] no spatial scaler for %ux%u -> %ux%u\n", input_width, input_height, output_width,
                     output_height);
    }
#else
    (void)input_width, (void)input_height, (void)output_width, (void)output_height, (void)color_format, (void)output_format;
#endif
    return nullptr;
}

std::unique_ptr<TemporalUpscaler> create_metalfx_upscaler(unsigned render_width, unsigned render_height, unsigned output_width,
                                                          unsigned output_height, Format color_format, Format output_format) {
    if (!NEBULA_METALFX || !Context::get().caps().metalfx_temporal) {
        return nullptr;
    }
#if NEBULA_METALFX
    if (@available(macOS 13.0, iOS 16.0, *)) {
        auto scaler = std::make_unique<MetalFxTemporal>();
        if (scaler->create(render_width, render_height, output_width, output_height, color_format, output_format)) {
            return scaler;
        }
        std::fprintf(stderr, "[metalfx] no temporal scaler for %ux%u -> %ux%u\n", render_width, render_height, output_width,
                     output_height);
    }
#else
    (void)render_width, (void)render_height, (void)output_width, (void)output_height, (void)color_format, (void)output_format;
#endif
    return nullptr;
}

std::unique_ptr<TemporalUpscaler> create_metalfx_denoised_upscaler(unsigned render_width, unsigned render_height, unsigned output_width,
                                                                   unsigned output_height) {
#if defined(NEBULA_METALFX_DENOISED)
    if (!Context::get().caps().metalfx_denoised) {
        return nullptr;
    }
    if (@available(macOS 26.0, iOS 26.0, *)) {
        auto scaler = std::make_unique<MetalFxDenoised>();
        if (scaler->create(render_width, render_height, output_width, output_height)) {
            return scaler;
        }
        std::fprintf(stderr, "[metalfx] no denoised scaler for %ux%u -> %ux%u\n", render_width, render_height, output_width,
                     output_height);
    }
#else
    (void)render_width, (void)render_height, (void)output_width, (void)output_height;
#endif
    return nullptr;
}

}  // namespace galaxy::render::mtl
