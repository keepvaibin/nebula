// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/sky_post_seat_mtl.h"

#include <memory>
#include <utility>

#include "galaxy/render/gpu_upload_ring.h"
#include "galaxy/render/mtl/mtl_context.h"

namespace galaxy::pbr {

using render::mtl::Context;

bool SkyPostSeatMtl::start(const ShaderMsl& shaders, std::string& why) {
    id<MTLDevice> device = (__bridge id<MTLDevice>)Context::get().device();
    return walker_.start(device, shaders, why);
}

bool SkyPostSeatMtl::begin(const GpuPlan& plan, const SkyPostScene& scene, Textures textures, std::string& why) {
    scene_ = &scene;
    textures_ = std::move(textures);
    return walker_.begin(plan, *this, why);
}

MtlHost::Room SkyPostSeatMtl::upload(std::size_t bytes, std::size_t align) {
    if (bytes <= kSkyPostRingPiece && renderer_.uploads != nullptr) {
        const render::UploadRing::Allocation at = renderer_.uploads->try_allocate(bytes, align);
        if (at.cpu != nullptr) {
            const Context::BufferOffset o = Context::get().resolve(at.gpu);
            if (o.buffer != nullptr) {
                return {at.cpu, (__bridge id<MTLBuffer>)o.buffer, o.offset};
            }
        }
    }
    // More than a piece of the ring: memory of its own, let go of once the GPU is past this frame.
    std::shared_ptr<render::mtl::Buffer> made = Context::get().create_buffer(bytes, render::mtl::Storage::Shared, "sky and post upload");
    if (made == nullptr || made->mapped == nullptr) {
        return {};
    }
    const Room room{made->mapped, (__bridge id<MTLBuffer>)made->buffer, 0};
    Context::get().defer([made] {});
    return room;
}

id<MTLTexture> SkyPostSeatMtl::make(MTLTextureDescriptor* descriptor, const char* name) {
    id<MTLDevice> device = (__bridge id<MTLDevice>)Context::get().device();
    id<MTLTexture> made = [device newTextureWithDescriptor:descriptor];
    made.label = [NSString stringWithUTF8String:name];
    return made;
}

id<MTLBuffer> SkyPostSeatMtl::make(std::size_t bytes, const char* name) {
    id<MTLDevice> device = (__bridge id<MTLDevice>)Context::get().device();
    id<MTLBuffer> made = [device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
    made.label = [NSString stringWithUTF8String:name];
    return made;
}

void SkyPostSeatMtl::release(Gone gone) {
    // The lambda holds the objects; the context destroys it once the GPU is past the frames that used them.
    Context::get().defer([gone = std::move(gone)] {});
}

id<MTLTexture> SkyPostSeatMtl::image(GpuImage image) {
    return (__bridge id<MTLTexture>)scene_->image(image).texture;
}

MtlHost::Scene SkyPostSeatMtl::scene() {
    const render::rt::PassBinds& t = scene_->tables;
    const auto at = [](const render::rt::BufferView& v) {
        const Context::BufferOffset o = Context::get().resolve(v.at);
        return Buffer{(__bridge id<MTLBuffer>)o.buffer, o.offset};
    };
    Scene s;
    static_assert(std::tuple_size_v<decltype(s.meshes)> == render::rt::kPassMeshBuffers);
    s.frame = at(t.constants);
    s.items = at(t.buffers[0]);
    for (std::size_t n = 0; n < s.meshes.size(); ++n) {
        s.meshes[n] = at(t.mesh[n]);
    }
    s.textures = {textures_.table, textures_.offset};
    s.compute_resident = textures_.compute_resident;
    s.render_resident = textures_.render_resident;
    return s;
}

}  // namespace galaxy::pbr
