// SPDX-License-Identifier: GPL-3.0-only
// The GPU's list walked on Metal with the game's own programs (their MSL: pbr_shader_msl), with no window: the picture of
// a small scene against what looks from the same pixels say of it (gpu_scene.h), as sky_post_vk_tests.cpp holds Vulkan's.
// On the Mac's own GPU; one without argument buffers of tier 2 runs nothing. What Metal says of a command buffer that
// fails on the GPU (its encoders' execution status) is counted as the API's faults; Metal's validation layer
// (MTL_DEBUG_LAYER=1) stops the program at the first misuse. Metal tracks what a pass writes for the next that reads it,
// so a list with a change of use left out is no fault here: the planted list is reported, not refused.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include "gpu_scene.h"
#include "pbr_tests.h"

#include "galaxy/render/pbr/pbr_shaders.h"
#include "galaxy/render/pbr/sky_post_mtl.h"
#if defined(GALAXY_PBR_SEAT)
#include "galaxy/render/gpu_upload_ring.h"
#include "galaxy/render/mtl/mtl_context.h"
#include "galaxy/render/pbr/sky_post_seat_mtl.h"
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string_view>

using namespace galaxy::pbr;
using namespace pbr_tests;

namespace {

std::uint32_t texel_bytes(MTLPixelFormat format) {
    switch (format) {
        case MTLPixelFormatR8Unorm: return 1;
        case MTLPixelFormatRG8Unorm:
        case MTLPixelFormatR16Unorm:
        case MTLPixelFormatDepth16Unorm: return 2;
        case MTLPixelFormatRG16Float:
        case MTLPixelFormatR32Float:
        case MTLPixelFormatR32Uint:
        case MTLPixelFormatDepth32Float:
        case MTLPixelFormatRGBA8Unorm:
        case MTLPixelFormatRG11B10Float:
        case MTLPixelFormatRGB9E5Float: return 4;
        case MTLPixelFormatRG32Float:
        case MTLPixelFormatRG32Uint:
        case MTLPixelFormatRGBA16Float: return 8;
        default: return 16;
    }
}

#if defined(GALAXY_PBR_SEAT)
using galaxy::render::mtl::Context;

// The walker through the renderer's own ring, context and deferred releases (sky_post_seat_mtl.h), as the game has it. The
// device is the one the renderer's context makes; the scene's tables lie in a buffer of the context's, by its address.
class Walker {
public:
    bool start(id<MTLDevice>, const ShaderMsl& shaders, std::string& why) {
        uploads_.initialize(static_cast<galaxy::render::gpu::Device*>(Context::get().device()), "sky and post test", std::size_t{64} << 10, kFrames, 0, true);
        seat_.emplace(SkyPostSeatMtl::Renderer{&uploads_});
        return seat_->start(shaders, why);
    }
    // `room`: the buffer the scene's tables lie in, and its address.
    void tables(id<MTLBuffer> room, std::uint64_t address) { room_ = room, address_ = address; }
    bool begin(const GpuPlan& plan, MtlHost& host, std::string& why) {
        uploads_.begin_frame(++frame_ % kFrames);
        const MtlHost::Scene from = host.scene();
        const auto at = [&](const MtlHost::Buffer& b) { return b.buffer == room_ ? galaxy::render::rt::BufferView{address_ + b.offset, 256} : galaxy::render::rt::BufferView{}; };
        scene_ = {};
        scene_.tables.constants = at(from.frame);
        scene_.tables.buffers[0] = at(from.items);
        for (std::size_t n = 0; n < from.meshes.size(); ++n) {
            scene_.tables.mesh[n] = at(from.meshes[n]);
        }
        scene_.casters = host.casters();
        for (const GpuImage i : {GpuImage::Depth, GpuImage::Visibility, GpuImage::Motion, GpuImage::Interface, GpuImage::Upscaled, GpuImage::Output}) {
            scene_.image(i) = {(__bridge void*)host.image(i), 0};
        }
        return seat_->begin(plan, scene_, {from.textures.buffer, from.textures.offset, from.compute_resident, from.render_resident}, why);
    }
    bool next(id<MTLCommandBuffer> commands, MtlHost&, const GpuPass*& step, std::string& why) { return seat_->next(commands, step, why); }
    id<MTLTexture> image(GpuImage image) const { return seat_->made(image); }
    void forget(MtlHost&) { seat_->forget(); }
    void stop(MtlHost&) { seat_->stop(), uploads_.reset(); }
    bool started() const { return seat_ && seat_->started(); }

private:
    static constexpr unsigned kFrames = 2;
    unsigned frame_ = 0;
    id<MTLBuffer> room_ = nil;
    std::uint64_t address_ = 0;
    galaxy::render::UploadRing uploads_;
    std::optional<SkyPostSeatMtl> seat_;
    SkyPostScene scene_;
};
#else
using Walker = SkyPostMtl;
#endif

class TestHost final : public MtlHost {
public:
    // False: no Metal device here has what the passes need.
    bool start() {
#if defined(GALAXY_PBR_SEAT)
        if (!Context::get().initialize("")) {
            return false;
        }
        device_ = (__bridge id<MTLDevice>)Context::get().device();
        queue_ = (__bridge id<MTLCommandQueue>)Context::get().queue();
#else
        device_ = MTLCreateSystemDefaultDevice();
        queue_ = [device_ newCommandQueue];
#endif
        if (device_ == nil || device_.argumentBuffersSupport != MTLArgumentBuffersTier2) {
            return false;
        }
        if (@available(macOS 14.0, iOS 17.0, *)) {
        } else {
            return false;
        }
        name_ = device_.name.UTF8String;
#if defined(GALAXY_PBR_SEAT)
        tables_memory_ = Context::get().create_buffer(kRoom, galaxy::render::mtl::Storage::Shared, "scene tables");
        room_ = (__bridge id<MTLBuffer>)tables_memory_->buffer;
        walker_.tables(room_, tables_memory_->address);
#else
        room_ = [device_ newBufferWithLength:kRoom options:MTLResourceStorageModeShared];
#endif
        stain_ = [device_ newBufferWithLength:kStain options:MTLResourceStorageModeShared];
        auto* words = static_cast<std::uint32_t*>(stain_.contents);
        std::fill(words, words + kStain / 4, kNoNumber);
        own(GpuImage::Depth, MTLPixelFormatR32Float);
        own(GpuImage::Visibility, MTLPixelFormatRG32Uint);
        own(GpuImage::Motion, MTLPixelFormatRG32Float);
        own(GpuImage::Interface, MTLPixelFormatRGBA8Unorm);
        own(GpuImage::Upscaled, MTLPixelFormatRGBA16Float);
        own(GpuImage::Output, MTLPixelFormatRGBA8Unorm);
        own(GpuImage::None, MTLPixelFormatRGBA8Unorm);  // the scene's texture
        new_.clear();
        // The scene's table of texture handles: every place names the one texture (Vulkan's set binds its first alone).
        table_ = [device_ newBufferWithLength:kTablePlaces * sizeof(std::uint64_t) options:MTLResourceStorageModeShared];
        if (@available(macOS 13.0, iOS 16.0, *)) {
            static_assert(sizeof(MTLResourceID) == sizeof(std::uint64_t), "a handle in the table is 64 bits");
            auto* places = static_cast<MTLResourceID*>(table_.contents);
            for (std::size_t n = 0; n < kTablePlaces; ++n) {
                places[n] = images_[GpuImage::None].gpuResourceID;
            }
        }

        std::string why;
        if (!walker_.start(device_, pbr_shader_msl, why)) {
            std::printf("FAILED: the passes do not start: %s\n", why.c_str());
            std::exit(1);
        }
        expect(true, "the passes' pipelines start on Metal");
        return true;
    }

    // What start says of programs that are not the game's: one left out, one whose table puts a register at another kind.
    void the_refused_starts() {
        std::string why;
        SkyPostMtl lacking;
        const bool started_lacking = lacking.start(device_, [](std::string_view file, std::string_view entry) -> std::optional<PbrMsl> {
            return file == "karis_bloom.hlsl" && entry == "up" ? std::nullopt : pbr_shader_msl(file, entry);
        }, why);
        expect(!started_lacking && why.find("karis_bloom.hlsl up is not in this build") != std::string::npos, "a program left out is refused at start: " + why);
        std::vector<PbrMslBinding> changed;
        SkyPostMtl wrong;
        const bool started_wrong = wrong.start(device_, [&](std::string_view file, std::string_view entry) -> std::optional<PbrMsl> {
            std::optional<PbrMsl> msl = pbr_shader_msl(file, entry);
            if (msl && file == "rcas_sharpen.hlsl") {
                changed.assign(msl->bindings.begin(), msl->bindings.end());
                for (PbrMslBinding& b : changed) {
                    if (b.reg_class == 'u') {
                        b.kind = 'b';  // the written image named a buffer
                    }
                }
                msl->bindings = changed;
            }
            return msl;
        }, why);
        expect(!started_wrong && why.find("rcas_sharpen.hlsl main: u") != std::string::npos && why.find("is a buffer in its MSL's table") != std::string::npos,
               "a register at another kind of place is refused at start: " + why);
        SkyPostMtl none;
        expect(!none.start(device_, [](std::string_view, std::string_view) -> std::optional<PbrMsl> { return std::nullopt; }, why), "a build with no MSL starts nothing");
    }

    Shown walk(const GpuPlan& p, const GpuScene& s, const GpuScene::Picture& pic, const EnhancedView& v) {
        Shown out;
        plan_ = &p, picture_ = &pic;
        used_ = 0;
        backs_used_ = 0;
        MTLCommandBufferDescriptor* cd = [MTLCommandBufferDescriptor new];
        cd.errorOptions = MTLCommandBufferErrorOptionEncoderExecutionStatus;
        commands_ = [queue_ commandBufferWithDescriptor:cd];
        casters_ = s.casters(v);
        const auto frame = s.frame_words(), items = s.items(), meshes = s.meshes(v);
        tables_ = {};
        tables_.frame = put(frame.data(), frame.size());
        tables_.items = put(items.data(), items.size());
        tables_.meshes[0] = tables_.meshes[8] = put(meshes.data(), meshes.size());  // the first arena and the matrices; no other is
        tables_.textures = {table_, 0};
        id<MTLTexture> art = images_[GpuImage::None];
        tables_.compute_resident = [art](id<MTLComputeCommandEncoder> e) { [e useResource:art usage:MTLResourceUsageRead]; };
        tables_.render_resident = [art](id<MTLRenderCommandEncoder> e) {
            [e useResource:art usage:MTLResourceUsageRead stages:MTLRenderStageVertex | MTLRenderStageFragment];
        };
        if (s.cut_out) {
            const std::vector<std::uint32_t> texels = s.art();
            fill(GpuImage::None, texels.data(), 4);
        }

        std::string why;
        bool walked = walker_.begin(p, *this, why);
        stain();
        const GpuPass* now = nullptr;
        while (walked && (walked = walker_.next(commands_, *this, now, why)) && now != nullptr) {
            step(*now);
        }
        expect(walked, "the list is walked: " + why);
        const Back shown = quiet ? Back{} : read_back(images_[GpuImage::Output], GpuScene::width, GpuScene::height, 4);
        std::vector<std::string> said;
#if defined(GALAXY_PBR_SEAT)
        Context& context = Context::get();
        if (!context.wait(context.commit_frame((__bridge void*)commands_))) {
            said.push_back("the frame's command buffer failed");
        }
        context.collect();
#else
        [commands_ commit];
        [commands_ waitUntilCompleted];
#endif
        if (commands_.status == MTLCommandBufferStatusError) {
            said.push_back(commands_.error != nil ? commands_.error.localizedDescription.UTF8String : "the command buffer failed");
        }
        if (light_.offset != kNone) {
            out.light.width = GpuScene::width, out.light.height = GpuScene::height;
            out.light.texels = halves(light_);
        }
        if (about_.offset != kNone) {
            out.about = halves(about_);
        }
        if (shown.offset != kNone) {
            out.output.resize(shown.count / 4);
            std::memcpy(out.output.data(), bytes_of(shown), shown.count);
        }
        light_ = about_ = {};
        gone_.clear();  // the GPU is past them: ARC lets go
        commands_ = nil;
        out.faults = static_cast<std::uint32_t>(said.size());
        out.fault = said.empty() ? "" : said.front();
        return out;
    }
    void forget() {
        walker_.forget(*this);
        gone_.clear();
    }
    void stop() {
        walker_.stop(*this);
        gone_.clear();
        expect(!walker_.started(), "the passes stop");
#if defined(GALAXY_PBR_SEAT)
        tables_memory_.reset();
        Context::get().wait(Context::get().submitted_value());
        Context::get().collect();
        Context::get().shutdown();
#endif
    }

    Room upload(std::size_t bytes, std::size_t align) override {
        used_ = (used_ + align - 1) / align * align;
        if (used_ + bytes > kRoom) {
            return {};
        }
        const Room r{static_cast<std::byte*>(room_.contents) + used_, room_, used_};
        used_ += bytes;
        return r;
    }
    id<MTLTexture> make(MTLTextureDescriptor* descriptor, const char* name) override {
        id<MTLTexture> made = [device_ newTextureWithDescriptor:descriptor];
        made.label = [NSString stringWithUTF8String:name];
        if (made != nil) {
            new_.push_back({made, nil});
        }
        return made;
    }
    id<MTLBuffer> make(std::size_t bytes, const char* name) override {
        id<MTLBuffer> made = [device_ newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
        made.label = [NSString stringWithUTF8String:name];
        if (made != nil) {
            new_.push_back({nil, made});
        }
        return made;
    }
    void release(Gone gone) override { gone_.push_back(std::move(gone)); }
    id<MTLTexture> image(GpuImage image) override { return images_.at(image); }
    Scene scene() override { return tables_; }
    std::span<const GpuCaster> casters() override { return casters_; }

    void step(const GpuPass& pass) {
        switch (pass.step) {
            case RendererStep::Visibility:
                if (quiet && filled_) {
                    break;
                }
                fill(GpuImage::Depth, picture_->depth.data(), 4);
                fill(GpuImage::Visibility, picture_->visibility.data(), 8);
                fill(GpuImage::Motion, picture_->motion.data(), 8);
                fill(GpuImage::Interface, picture_->interface_.data(), 4);
                filled_ = true;
                break;
            case RendererStep::Trace: {
                const auto about = std::find_if(plan_->targets.begin(), plan_->targets.end(), [](const GpuTarget& t) { return t.image == GpuImage::SkyPicture; });
                about_ = read_back(walker_.image(GpuImage::SkyPicture), about->width, about->height, 8);
                // The tracer's stand-in: one light over the whole picture (4, 4, 4, 1 in halves).
                id<MTLTexture> lit = walker_.image(GpuImage::Lit);
                const std::size_t texels = lit.width * lit.height;
                const Room grey = upload(texels * 8, 16);
                auto* h = reinterpret_cast<std::uint16_t*>(grey.cpu);
                for (std::size_t n = 0; n < texels; ++n) {
                    h[n * 4] = h[n * 4 + 1] = h[n * 4 + 2] = 0x4400, h[n * 4 + 3] = 0x3C00;
                }
                id<MTLBlitCommandEncoder> blit = [commands_ blitCommandEncoder];
                [blit copyFromBuffer:grey.buffer sourceOffset:grey.offset sourceBytesPerRow:lit.width * 8 sourceBytesPerImage:texels * 8
                          sourceSize:MTLSizeMake(lit.width, lit.height, 1) toTexture:lit destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
                [blit endEncoding];
                break;
            }
            case RendererStep::Upscale: {
                id<MTLTexture> from = walker_.image(plan_->light), to = images_[GpuImage::Upscaled];
                if (!quiet) {
                    light_ = read_back(from, GpuScene::width, GpuScene::height, 8);
                }
                id<MTLBlitCommandEncoder> blit = [commands_ blitCommandEncoder];
                [blit copyFromTexture:from sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(GpuScene::width, GpuScene::height, 1)
                            toTexture:to destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
                [blit endEncoding];
                break;
            }
            case RendererStep::Air:
            case RendererStep::Mods:
            case RendererStep::Show: break;
        }
    }

    const std::string& name() const { return name_; }
    bool quiet = false;

private:
    static constexpr std::size_t kRoom = std::size_t{256} << 20;
    static constexpr std::size_t kStain = std::size_t{64} << 20;
    static constexpr std::size_t kBacks = std::size_t{64} << 20;
    static constexpr std::size_t kTablePlaces = 16;
    static constexpr std::uint32_t kNoNumber = 0x7FC07FC0;  // as one number of 32 bits and as two of 16
    static constexpr std::size_t kNone = ~std::size_t{0};
    struct Back {
        std::size_t offset = kNone;
        std::size_t count = 0;
    };
    struct New {
        id<MTLTexture> texture;
        id<MTLBuffer> buffer;
    };

    void own(GpuImage image, MTLPixelFormat format) {
        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:GpuScene::width height:GpuScene::height mipmapped:NO];
        d.storageMode = MTLStorageModePrivate;
        d.usage = MTLTextureUsageShaderRead | (image == GpuImage::Output ? MTLTextureUsageShaderWrite : 0);
        images_[image] = [device_ newTextureWithDescriptor:d];
        expect(images_[image] != nil, gpu_image_name(image));
    }
    // What was just made holds what was there before, as a renderer's memory does (Metal gives a program zeros the first
    // time): here what is no number, which no share of nought takes out again, so that a place read before it is written
    // shows in the picture. A map holds a near depth instead.
    void stain() {
        if (new_.empty()) {
            return;
        }
        id<MTLBlitCommandEncoder> blit = [commands_ blitCommandEncoder];
        blit.label = @"stain";
        Room near_{};
        for (const New& n : new_) {
            if (n.buffer != nil) {
                for (std::size_t at = 0; at < n.buffer.length; at += kStain) {
                    [blit copyFromBuffer:stain_ sourceOffset:0 toBuffer:n.buffer destinationOffset:at size:std::min(kStain, n.buffer.length - at)];
                }
                continue;
            }
            id<MTLTexture> t = n.texture;
            const std::uint32_t texel = texel_bytes(t.pixelFormat);
            const bool map = t.pixelFormat == MTLPixelFormatDepth32Float || t.pixelFormat == MTLPixelFormatDepth16Unorm;
            const std::size_t slices = t.textureType == MTLTextureTypeCube || t.textureType == MTLTextureTypeCubeArray ? t.arrayLength * 6 : t.arrayLength;
            for (std::size_t level = 0; level < t.mipmapLevelCount; ++level) {
                const std::size_t w = std::max<std::size_t>(t.width >> level, 1), h = std::max<std::size_t>(t.height >> level, 1);
                const std::size_t bytes = w * h * texel;
                id<MTLBuffer> from = stain_;
                std::size_t offset = 0;
                if (map) {
                    near_ = upload(bytes, 16);
                    if (t.pixelFormat == MTLPixelFormatDepth32Float) {
                        std::fill(reinterpret_cast<float*>(near_.cpu), reinterpret_cast<float*>(near_.cpu) + w * h, 0.1f);
                    } else {
                        std::fill(reinterpret_cast<std::uint16_t*>(near_.cpu), reinterpret_cast<std::uint16_t*>(near_.cpu) + w * h, std::uint16_t{6554});
                    }
                    from = near_.buffer, offset = near_.offset;
                }
                if (bytes > kStain) {
                    continue;
                }
                for (std::size_t slice = 0; slice < slices; ++slice) {
                    [blit copyFromBuffer:from sourceOffset:offset sourceBytesPerRow:w * texel sourceBytesPerImage:bytes sourceSize:MTLSizeMake(w, h, 1)
                               toTexture:t destinationSlice:slice destinationLevel:level destinationOrigin:MTLOriginMake(0, 0, 0)];
                }
            }
        }
        [blit endEncoding];
        new_.clear();
    }
    Buffer put(const void* from, std::size_t bytes) {
        const Room r = upload(bytes, 256);
        std::memcpy(r.cpu, from, bytes);
        return {r.buffer, r.offset};
    }
    void fill(GpuImage image, const void* from, std::size_t texel) {
        id<MTLTexture> to = images_.at(image);
        const std::size_t bytes = std::size_t{GpuScene::width} * GpuScene::height * texel;
        const Room r = upload(bytes, 16);
        std::memcpy(r.cpu, from, bytes);
        id<MTLBlitCommandEncoder> blit = [commands_ blitCommandEncoder];
        [blit copyFromBuffer:r.buffer sourceOffset:r.offset sourceBytesPerRow:GpuScene::width * texel sourceBytesPerImage:bytes
                  sourceSize:MTLSizeMake(GpuScene::width, GpuScene::height, 1) toTexture:to destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
        [blit endEncoding];
    }
    Back read_back(id<MTLTexture> from, std::uint32_t width, std::uint32_t height, std::size_t texel) {
        const std::size_t bytes = std::size_t{width} * height * texel;
        if (backs_ == nil) {
            backs_ = [device_ newBufferWithLength:kBacks options:MTLResourceStorageModeShared];
        }
        if (backs_used_ + bytes > kBacks) {
            expect(false, "room to read a picture back");
            return {};
        }
        const Back b{backs_used_, bytes};
        backs_used_ = (backs_used_ + bytes + 255) / 256 * 256;
        id<MTLBlitCommandEncoder> blit = [commands_ blitCommandEncoder];
        [blit copyFromTexture:from sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(width, height, 1)
                     toBuffer:backs_ destinationOffset:b.offset destinationBytesPerRow:width * texel destinationBytesPerImage:bytes];
        [blit endEncoding];
        return b;
    }
    const std::byte* bytes_of(const Back& b) const { return static_cast<const std::byte*>(backs_.contents) + b.offset; }
    std::vector<float> halves(const Back& b) const {
        std::vector<float> out(b.count / 2);
        const std::byte* at = bytes_of(b);
        for (std::size_t n = 0; n < out.size(); ++n) {
            std::uint16_t h;
            std::memcpy(&h, at + n * 2, 2);
            out[n] = half_value(h);
        }
        return out;
    }

    id<MTLDevice> device_ = nil;
    id<MTLCommandQueue> queue_ = nil;
    id<MTLCommandBuffer> commands_ = nil;
    std::string name_;
    id<MTLBuffer> room_ = nil, stain_ = nil, table_ = nil, backs_ = nil;
    std::size_t used_ = 0, backs_used_ = 0;
    std::map<GpuImage, id<MTLTexture>> images_;
    bool filled_ = false;
    std::vector<Gone> gone_;
    std::vector<New> new_;  // since the last list
#if defined(GALAXY_PBR_SEAT)
    std::shared_ptr<galaxy::render::mtl::Buffer> tables_memory_;
#endif
    Walker walker_;

    const GpuPlan* plan_ = nullptr;
    const GpuScene::Picture* picture_ = nullptr;
    Scene tables_{};
    std::vector<GpuCaster> casters_;
    Back light_, about_;
};

}  // namespace

// The folder of the importer's golden files, another for the pictures (or "").
int main(int argc, char** argv) {
    @autoreleasepool {
        GpuScene::folder = argc > 1 ? argv[1] : ".";
        TestHost host;
        if (!host.start()) {
            std::printf("NOT RUN: no Metal device here has argument buffers of tier 2 and macOS 14\n");
            return 77;  // nothing was judged: skipped, never passed
        }
#if defined(GALAXY_PBR_SEAT)
        std::printf("Metal on %s, through the renderer's seat (its context, ring and deferred releases)\n", host.name().c_str());
#else
        std::printf("Metal on %s\n", host.name().c_str());
#endif
        host.the_refused_starts();
        const WalkGpu walk = [&](const GpuPlan& p, const GpuScene& s, const GpuScene::Picture& pic, const EnhancedView& v) { return host.walk(p, s, pic, v); };
        the_picture("metal", walk, [&] { host.forget(); }, argc > 2 ? argv[2] : "");
        the_planted_list("metal", walk, [&] { host.forget(); }, false);
        host.stop();
        return result();
    }
}
