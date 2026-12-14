// SPDX-License-Identifier: GPL-3.0-only
// Walks a frame's list (sky_post_gpu.h) on Metal, as sky_post_vk.h does on Vulkan and sky_post_d3d12.h on Direct3D 12:
// makes its images and its pipelines (MSL made from the same programs: pbr_shader_msl), binds each pass's registers where
// the program's table puts them, and calls back for what only the renderer can do. It encodes into the caller's command
// buffer, one encoder open at a time, and none is open when a renderer step or the list's end is given back.
//
// Metal tracks what a pass writes for the next pass that reads it within its own resources; a change of use in the list
// is a barrier on the encoder as well, for what the host makes in heaps without that tracking. What it needs of the device
// is Apple's GPU family 7 or a Mac's 2 (MSL 3.1, argument buffers of tier 2: the scene's textures are one buffer of their
// handles), depth clamping (a caster nearer the sun than its map) and writable r8, rg8, r16, rg32f and rg11b10f textures.
// Objective-C++ with ARC only.
#pragma once

#if !defined(__OBJC__)
#error "sky_post_mtl.h is for Objective-C++ (ARC) translation units"
#endif

#import <Metal/Metal.h>

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "galaxy/render/pbr/pbr_shaders.h"
#include "galaxy/render/pbr/sky_post_gpu.h"

namespace galaxy::pbr {

// What the renderer gives and does.
class MtlHost {
public:
    virtual ~MtlHost() = default;

    // Memory the CPU writes and the GPU reads this frame; `cpu` null: there is none.
    struct Room {
        std::byte* cpu = nullptr;
        id<MTLBuffer> buffer = nil;
        std::uint64_t offset = 0;
    };
    virtual Room upload(std::size_t bytes, std::size_t align) = 0;
    // An image or a buffer in the GPU's own memory; nil: there is none.
    virtual id<MTLTexture> make(MTLTextureDescriptor* descriptor, const char* name) = 0;
    virtual id<MTLBuffer> make(std::size_t bytes, const char* name) = 0;
    // Lets go of these once the GPU is past every frame so far.
    struct Gone {
        id<MTLTexture> texture = nil;
        id<MTLBuffer> buffer = nil;
        std::vector<id<MTLTexture>> views;
    };
    virtual void release(Gone gone) = 0;

    // One of its images (GpuImage::Depth to Output), ready for a compute program: read, or written for Output.
    virtual id<MTLTexture> image(GpuImage image) = 0;
    // The scene by the tracer's registers (rt_bindings.hlsli).
    struct Buffer {
        id<MTLBuffer> buffer = nil;
        std::uint64_t offset = 0;
    };
    struct Scene {
        Buffer frame;                  // b0
        Buffer items;                  // t1
        std::array<Buffer, 9> meshes;  // t21 to t29; one without a buffer is not read
        Buffer textures;               // space 1: the argument buffer of the textures' handles
        // Makes every texture the table names resident for the encoder given, which cannot see through the table.
        std::function<void(id<MTLComputeCommandEncoder>)> compute_resident;
        std::function<void(id<MTLRenderCommandEncoder>)> render_resident;
    };
    virtual Scene scene() = 0;
    // What throws a shadow (VkHost::casters).
    virtual std::span<const GpuCaster> casters() = 0;
    // Before (`end` false) and after each pass of the list, between encoders when `encoders` was asked of start.
    virtual void mark(id<MTLCommandBuffer>, GpuPart, bool) {}
};

// A program's MSL by its file and its entry (pbr_shader_msl); none: this build has none.
using ShaderMsl = std::function<std::optional<PbrMsl>(std::string_view file, std::string_view entry)>;

class SkyPostMtl {
public:
    // Every program's pipeline. `encoders`: each pass in an encoder of its own, so that a host's marks fall between them
    // (Metal times at an encoder's boundaries); otherwise the compute passes in a row share one. False, with why: the MSL
    // of a program is missing, does not bind what the list binds, or the device refused it.
    bool start(id<MTLDevice> device, const ShaderMsl& shaders, std::string& why, bool encoders = false);
    // The GPU is past every frame when this is called.
    void stop(MtlHost& host);
    void forget(MtlHost& host);  // as SkyPostD3D12::forget
    bool started() const { return device_ != nil; }

    // As SkyPostVk's: `begin` makes the list's images, `next` encodes on to the renderer's next step and gives it in `step`
    // with no encoder open; a null step: the list is done.
    bool begin(const GpuPlan& plan, MtlHost& host, std::string& why);
    bool next(id<MTLCommandBuffer> commands, MtlHost& host, const GpuPass*& step, std::string& why);

    // An image of the list's, for the renderer's own steps; nil: it is not made.
    id<MTLTexture> image(GpuImage image) const;
    id<MTLBuffer> buffer(GpuImage image) const;

private:
    struct Program {
        id<MTLComputePipelineState> pipeline = nil;
        MTLSize threads{1, 1, 1};
        std::vector<PbrMslBinding> bindings;
    };
    struct Made {
        GpuTarget target{};
        id<MTLTexture> texture = nil;
        id<MTLBuffer> buffer = nil;
        std::map<std::pair<std::uint32_t, std::uint32_t>, id<MTLTexture>> views;  // by the first level and how many; a
                                                                                    // written one: levels | kWritten
    };
    static constexpr std::uint32_t kWritten = 0x80000000u;
    bool make(const GpuTarget& target, MtlHost& host, Made& out);
    void drop(Made& made, MtlHost& host);
    id<MTLTexture> view_of(Made& made, std::uint32_t level, std::uint32_t levels, bool write);
    id<MTLComputeCommandEncoder> compute_encoder(id<MTLCommandBuffer> commands, MtlHost& host);
    void end_encoder();
    bool fill(id<MTLCommandBuffer> commands, const GpuFill& fill, MtlHost& host);
    bool compute(id<MTLCommandBuffer> commands, const GpuPass& pass, MtlHost& host, std::string& why);
    bool start_casters(const ShaderMsl& shaders, std::string& why);
    bool shadows(id<MTLCommandBuffer> commands, const Made& map, std::uint32_t slice, std::uint32_t x, std::uint32_t y, std::uint32_t side,
                 const float4 (&clip)[4], MtlHost& host);

    id<MTLDevice> device_ = nil;
    bool encoders_ = false;
    id<MTLSamplerState> samplers_[3] = {};                      // by GpuSampler
    id<MTLRenderPipelineState> casters_[2][2] = {};             // of 16 bits; with holes
    id<MTLRenderPipelineState> clears_[2] = {};                 // a square of a map to 1, of 32 bits, of 16
    id<MTLDepthStencilState> nearer_ = nil, always_ = nil;
    std::vector<PbrMslBinding> cast_bindings_;                  // the casters' (the same file for both stages)
    std::map<std::pair<std::string, std::string>, Program> programs_;
    std::map<GpuImage, Made> made_;
    const GpuPlan* plan_ = nullptr;                             // the frame's, and how far it is encoded
    std::size_t at_ = 0;
    MtlHost::Room constants_{};
    id<MTLComputeCommandEncoder> encoder_ = nil;                // the open one, if any
    bool resident_ = false;                                     // the scene's textures are resident for it
    bool dispatched_ = false;                                   // it has a dispatch already
};

}  // namespace galaxy::pbr
