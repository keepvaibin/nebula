// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/sky_post_seat_vk.h"

#include <utility>

#include <vk_mem_alloc.h>

#include "galaxy/render/gpu_upload_ring.h"
#include "galaxy/render/vk/vk_context.h"

namespace galaxy::pbr {

using render::vk::Context;

bool SkyPostSeatVk::start(const ShaderWords& shaders, VkDescriptorSetLayout textures, VkPipelineCache cache, std::string& why) {
    return walker_.start(Context::get().device(), shaders, textures, cache, why);
}

bool SkyPostSeatVk::begin(const GpuPlan& plan, const SkyPostScene& scene, VkDescriptorSet textures, std::string& why) {
    scene_ = &scene;
    textures_ = textures;
    return walker_.begin(plan, *this, why);
}

VkHost::Room SkyPostSeatVk::upload(std::size_t bytes, std::size_t align) {
    if (bytes <= kSkyPostRingPiece) {
        const render::UploadRing::Allocation at = renderer_.uploads->try_allocate(bytes, align);
        if (at.cpu != nullptr) {
            return {at.cpu, renderer_.uploads->resource_of(at), at.offset};
        }
    }
    const render::vk::MappedBuffer made = Context::get().create_mapped_buffer(
        bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "sky and post upload", render::vk::BufferPlace::Host, true);
    if (made.mapped == nullptr) {
        return {};
    }
    Context::get().defer([buffer = made.buffer, memory = made.allocation] { vmaDestroyBuffer(Context::get().allocator(), buffer, memory); }, true);
    return {made.mapped, made.buffer, 0};
}

bool SkyPostSeatVk::make(const VkImageCreateInfo& info, const char* name, VkImage& image, void*& memory) {
    VmaAllocationCreateInfo place{};
    place.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VmaAllocation made = VK_NULL_HANDLE;
    const bool whole = vmaCreateImage(Context::get().allocator(), &info, &place, &image, &made, nullptr) == VK_SUCCESS;
    memory = made;
    if (whole) {
        Context::get().set_name(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<std::uint64_t>(image), name);
        Context::get().name_allocation(made, name);
    }
    return whole;
}

bool SkyPostSeatVk::make(const VkBufferCreateInfo& info, const char* name, VkBuffer& buffer, void*& memory) {
    VmaAllocationCreateInfo place{};
    place.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VmaAllocation made = VK_NULL_HANDLE;
    const bool whole = vmaCreateBuffer(Context::get().allocator(), &info, &place, &buffer, &made, nullptr) == VK_SUCCESS;
    memory = made;
    if (whole) {
        Context::get().set_name(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<std::uint64_t>(buffer), name);
        Context::get().name_allocation(made, name);
    }
    return whole;
}

void SkyPostSeatVk::release(Gone gone) {
    Context::get().defer(
        [gone = std::move(gone)] {
            const Context& context = Context::get();
            for (const VkFramebuffer f : gone.framebuffers) {
                vkDestroyFramebuffer(context.device(), f, nullptr);
            }
            for (const VkImageView v : gone.views) {
                vkDestroyImageView(context.device(), v, nullptr);
            }
            const auto memory = static_cast<VmaAllocation>(gone.memory);
            if (gone.image != VK_NULL_HANDLE) {
                vmaDestroyImage(context.allocator(), gone.image, memory);
            } else if (gone.buffer != VK_NULL_HANDLE) {
                vmaDestroyBuffer(context.allocator(), gone.buffer, memory);
            }
        },
        true);
}

VkHost::Image SkyPostSeatVk::image(GpuImage image) {
    const render::rt::TextureView& v = scene_->image(image);
    return {static_cast<VkImageView>(v.texture), static_cast<VkImageLayout>(v.format)};
}

VkHost::Scene SkyPostSeatVk::scene() {
    const render::rt::PassBinds& t = scene_->tables;
    const auto at = [](const render::rt::BufferView& v) {
        const Context::BufferOffset o = Context::get().resolve(v.at);
        return VkDescriptorBufferInfo{o.buffer, o.offset, v.bytes};
    };
    Scene s;
    static_assert(std::tuple_size_v<decltype(s.meshes)> == render::rt::kPassMeshBuffers);
    s.frame = at(t.constants);
    s.items = at(t.buffers[0]);
    for (std::size_t n = 0; n < s.meshes.size(); ++n) {
        s.meshes[n] = at(t.mesh[n]);
    }
    s.textures = textures_;
    return s;
}

}  // namespace galaxy::pbr
