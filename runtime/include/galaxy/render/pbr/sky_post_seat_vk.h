// SPDX-License-Identifier: GPL-3.0-only
// The list's walker (sky_post_vk.h) in the Vulkan renderer: its sets from the frame's pools, its uploads from one of the
// renderer's upload rings, its images from the context's allocator, and what it lets go of to the context's deferred
// releases.
#pragma once

#include <functional>
#include <string>

#include "galaxy/render/pbr/sky_post_seat.h"
#include "galaxy/render/pbr/sky_post_vk.h"

namespace galaxy::render {
class UploadRing;
}

namespace galaxy::pbr {

class SkyPostSeatVk final : private VkHost {
public:
    struct Renderer {
        std::function<VkDescriptorSet(VkDescriptorSetLayout)> set;           // good for the frame being recorded
        render::UploadRing* uploads = nullptr;
    };
    explicit SkyPostSeatVk(Renderer renderer) : renderer_(std::move(renderer)) {}

    // Every pipeline, once, out of `shaders` (pbr_shader_spirv); `textures` the layout of the scene's image array.
    bool start(const ShaderWords& shaders, VkDescriptorSetLayout textures, VkPipelineCache cache, std::string& why);
    bool started() const { return walker_.started(); }
    // As SkyPostSeatD3D12's. `textures`: the scene's image array. The commands are outside any render pass.
    bool begin(const GpuPlan& plan, const SkyPostScene& scene, VkDescriptorSet textures, std::string& why);
    bool next(VkCommandBuffer commands, const GpuPass*& step, std::string& why) { return walker_.next(commands, *this, step, why); }
    VkImage made(GpuImage image) const { return walker_.image(image); }
    VkImageView view(GpuImage image) { return walker_.view(image); }
    void forget() { walker_.forget(*this); }
    // The GPU is past every frame.
    void stop() { walker_.stop(*this); }

private:
    VkDescriptorSet set(VkDescriptorSetLayout layout) override { return renderer_.set(layout); }
    Room upload(std::size_t bytes, std::size_t align) override;
    bool make(const VkImageCreateInfo& info, const char* name, VkImage& image, void*& memory) override;
    bool make(const VkBufferCreateInfo& info, const char* name, VkBuffer& buffer, void*& memory) override;
    void release(Gone gone) override;
    Image image(GpuImage image) override;
    Scene scene() override;
    std::span<const GpuCaster> casters() override { return scene_->casters; }

    Renderer renderer_;
    SkyPostVk walker_;
    const SkyPostScene* scene_ = nullptr;
    VkDescriptorSet textures_ = VK_NULL_HANDLE;
};

}  // namespace galaxy::pbr
