#pragma once

// The compose pass on Vulkan (compose_rows.hlsl; its inputs in compose_rows_shape.h): one dispatch a walk, outside a
// render pass, that writes the compose blocks' rows into the rows ring the draws read.

#include "galaxy/render/compose_rows_shape.h"
#include "galaxy/render/vk/vk_context.h"

#include <functional>

namespace galaxy::render::vk {

class ComposeRowsVk {
public:
    using SetAllocator = std::function<VkDescriptorSet(VkDescriptorSetLayout)>;

    ComposeRowsVk() = default;
    ComposeRowsVk(const ComposeRowsVk&) = delete;
    ComposeRowsVk& operator=(const ComposeRowsVk&) = delete;
    ~ComposeRowsVk() { shutdown(); }

    bool initialize();
    void shutdown() noexcept;
    [[nodiscard]] bool ready() const noexcept { return pipeline_ != VK_NULL_HANDLE; }

    // The pass over `ring` (the rows ring's buffer, whole), between the draws before that read it and the draws after.
    void record(VkCommandBuffer commands, VkBuffer ring, const compose::Constants& constants, const SetAllocator& allocate);

private:
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

}  // namespace galaxy::render::vk
