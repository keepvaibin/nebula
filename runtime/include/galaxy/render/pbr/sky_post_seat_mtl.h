// SPDX-License-Identifier: GPL-3.0-only
// The list's walker (sky_post_mtl.h) in the Metal renderer: its uploads from one of the renderer's upload rings, its
// images from the context's device, and what it lets go of to the context's deferred releases (mtl_context.h defer), as
// sky_post_seat_vk.h does on Vulkan. Objective-C++ with ARC only.
#pragma once

#if !defined(__OBJC__)
#error "sky_post_seat_mtl.h is for Objective-C++ (ARC) translation units"
#endif

#include <functional>
#include <string>

#include "galaxy/render/pbr/sky_post_mtl.h"
#include "galaxy/render/pbr/sky_post_seat.h"

namespace galaxy::render {
class UploadRing;
}

namespace galaxy::pbr {

class SkyPostSeatMtl final : private MtlHost {
public:
    struct Renderer {
        render::UploadRing* uploads = nullptr;
    };
    // The scene's texture table this frame: the argument buffer of the handles the draws bind, and what makes its textures
    // resident for an encoder (the renderer's TextureTable on Metal and its residency, for compute and for drawing).
    struct Textures {
        id<MTLBuffer> table = nil;
        std::uint64_t offset = 0;
        std::function<void(id<MTLComputeCommandEncoder>)> compute_resident;
        std::function<void(id<MTLRenderCommandEncoder>)> render_resident;
    };
    explicit SkyPostSeatMtl(Renderer renderer) : renderer_(renderer) {}

    // Every pipeline, once, out of `shaders` (pbr_shader_msl), on the context's device.
    bool start(const ShaderMsl& shaders, std::string& why);
    bool started() const { return walker_.started(); }
    // As SkyPostSeatVk's; the renderer's images in `scene` are id<MTLTexture> (__bridge) in TextureView::texture. No
    // encoder of the renderer's is open while the list encodes.
    bool begin(const GpuPlan& plan, const SkyPostScene& scene, Textures textures, std::string& why);
    bool next(id<MTLCommandBuffer> commands, const GpuPass*& step, std::string& why) { return walker_.next(commands, *this, step, why); }
    id<MTLTexture> made(GpuImage image) const { return walker_.image(image); }
    void forget() { walker_.forget(*this); }
    // The GPU is past every frame.
    void stop() { walker_.stop(*this); }

private:
    Room upload(std::size_t bytes, std::size_t align) override;
    id<MTLTexture> make(MTLTextureDescriptor* descriptor, const char* name) override;
    id<MTLBuffer> make(std::size_t bytes, const char* name) override;
    void release(Gone gone) override;
    id<MTLTexture> image(GpuImage image) override;
    Scene scene() override;
    std::span<const GpuCaster> casters() override { return scene_->casters; }

    Renderer renderer_;
    SkyPostMtl walker_;
    const SkyPostScene* scene_ = nullptr;
    Textures textures_;
};

}  // namespace galaxy::pbr
