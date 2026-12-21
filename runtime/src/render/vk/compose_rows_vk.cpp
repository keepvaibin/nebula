// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/vk/compose_rows_vk.h"

#include "galaxy/render/vk/utility_spirv.h"

#include "barriers_vk.h"

#include <iostream>

namespace galaxy::render::vk {

// compose_rows.hlsl's registers (utility_spirv_sources.h kComposeBindings): u0, the ring, a storage buffer at set 0
// binding 0; the constants pushed.
bool ComposeRowsVk::initialize() {
    shutdown();
    const VkDevice device = Context::get().device();
    const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = 1;
    set_info.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &set_layout_) != VK_SUCCESS) {
        set_layout_ = VK_NULL_HANDLE;
        return false;
    }
    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(compose::Constants)};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &set_layout_;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(device, &layout_info, nullptr, &layout_) != VK_SUCCESS) {
        layout_ = VK_NULL_HANDLE;
        shutdown();
        return false;
    }
    const std::span<const std::uint32_t> spirv = utility_spirv(UtilitySpirv::ComposeRowsCs);
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = spirv.size_bytes();
    module_info.pCode = spirv.data();
    VkShaderModule shader = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &module_info, nullptr, &shader) != VK_SUCCESS) {
        shutdown();
        return false;
    }
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = shader;
    info.stage.pName = "ComposeCS";
    info.layout = layout_;
    const VkResult result = vkCreateComputePipelines(device, shared_pipeline_cache(), 1, &info, nullptr, &pipeline_);
    vkDestroyShaderModule(device, shader, nullptr);
    if (result != VK_SUCCESS) {
        pipeline_ = VK_NULL_HANDLE;
        std::cerr << "[compose] Vulkan pipeline failed\n";
        shutdown();
        return false;
    }
    return true;
}

void ComposeRowsVk::shutdown() noexcept {
    Context& context = Context::get();
    if (!context.ready()) {
        pipeline_ = VK_NULL_HANDLE;
        layout_ = VK_NULL_HANDLE;
        set_layout_ = VK_NULL_HANDLE;
        return;
    }
    const VkDevice device = context.device();
    if (pipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(device, pipeline_, nullptr);
    if (layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, layout_, nullptr);
    if (set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, set_layout_, nullptr);
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    set_layout_ = VK_NULL_HANDLE;
}

void ComposeRowsVk::record(VkCommandBuffer commands, VkBuffer ring, const compose::Constants& constants,
                           const SetAllocator& allocate) {
    if (!ready() || ring == VK_NULL_HANDLE || constants.job_count == 0u) {
        return;
    }
    const VkDescriptorSet set = allocate(set_layout_);
    if (set == VK_NULL_HANDLE) {
        return;
    }
    const VkDescriptorBufferInfo buffer{ring, 0u, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(Context::get().device(), 1, &write, 0, nullptr);
    constexpr VkPipelineStageFlags2 kDrawStages =
        VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    constexpr VkAccessFlags2 kDrawReads = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_UNIFORM_READ_BIT;
    {
        // The draws before read other rows of the ring: their reads finish before the pass writes (an execution
        // dependency; the CPU's writes are the queue submission's to make visible).
        BarriersVk barriers(commands);
        barriers.memory(kDrawStages, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        barriers.issue();
    }
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(commands, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
    vkCmdDispatch(commands, (constants.job_count + compose::kGroupThreads - 1u) / compose::kGroupThreads, 1u, 1u);
    BarriersVk barriers(commands);
    barriers.memory(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kDrawStages, kDrawReads);
    barriers.issue();
}

}  // namespace galaxy::render::vk
