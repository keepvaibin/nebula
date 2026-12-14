#pragma once

// native_call_pass's barriers on Vulkan.

#include "barriers_vk.h"
#include "render/native_call_pass.h"

namespace galaxy::render {

class NativeCallVk {
public:
    NativeCallVk(VkCommandBuffer commands, VkImage colour, VkImage depth, VkImageAspectFlags depth_aspect) noexcept
        : barriers_(commands), colour_(colour), depth_(depth), depth_aspect_(depth_aspect) {}
    // With the caller's vkCmdPipelineBarrier2 (or none: the version-1 barrier).
    NativeCallVk(VkCommandBuffer commands, PFN_vkCmdPipelineBarrier2 barrier2, VkImage colour, VkImage depth,
                 VkImageAspectFlags depth_aspect) noexcept
        : barriers_(commands, barrier2), colour_(colour), depth_(depth), depth_aspect_(depth_aspect) {}

    void wait_all() noexcept {
        barriers_.memory(kAll, VK_ACCESS_2_MEMORY_WRITE_BIT, kAll, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    }
    // A use kept is kept by wait_all's dependency, which covers every image; a changed one is a layout to change.
    void change(NativeTarget target, gpu::Use from, gpu::Use to) noexcept {
        const bool colour = target == NativeTarget::Colour;
        if (from == to) {
            return;
        }
        const VkImageAspectFlags aspect = colour ? VkImageAspectFlags{VK_IMAGE_ASPECT_COLOR_BIT} : depth_aspect_;
        barriers_.image_scoped(colour ? colour_ : depth_, aspect, vk::scope_of(from, !colour).layout, vk::scope_of(to, !colour).layout, kAll,
                               VK_ACCESS_2_MEMORY_WRITE_BIT, kAll, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    }
    void issue() noexcept { barriers_.flush(); }
    // Vulkan has one kind of barrier.
    void give(bool) const noexcept {}
    void take(bool) const noexcept {}

private:
    static constexpr VkPipelineStageFlags2 kAll = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    vk::BarriersVk barriers_;
    VkImage colour_;
    VkImage depth_;
    VkImageAspectFlags depth_aspect_;
};

}  // namespace galaxy::render
