// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The game's bloom on Vulkan (game_bloom_vk.h): game_bloom.cpp's chain with Vulkan's resources.
#include "galaxy/render/vk/game_bloom_vk.h"

#include "barriers_vk.h"
#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/frame_pass.h"
#include "galaxy/render/vk/utility_spirv.h"
#include "galaxy/render/idle_clock.h"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <utility>

namespace galaxy::render::vk {
namespace {

constexpr VkFormat kWorkFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkShaderStageFlags kStages =
    VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

// A pass's writes before the next pass's (or the composite's) reads.
void written(VkCommandBuffer commands) {
    shader_written(commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
}

}  // namespace

bool GameBloomVk::initialize(std::vector<ScenePass> scene_passes) {
    shutdown();
    scene_passes_ = std::move(scene_passes);
    ready_ = build();
    if (!ready_) {
        destroy();
        std::cerr << "[bloom] Vulkan passes unavailable: the game draws its own bloom\n";
    }
    return ready_;
}

void GameBloomVk::shutdown() noexcept {
    destroy();
    ready_ = false;
    kept_ = false;
    glow_given_ = false;
    pending_ = false;
    pending_additive_ = false;
    for (std::shared_ptr<Texture>* t : {&dummy_, &keep_, &glow_, &lit_, &work_, &box_tmp_, &mask_, &level1_, &level2_in_,
                                        &level2_}) {
        t->reset();
    }
    for (auto& t : blur_h_) t.reset();
    for (auto& t : blur2_h_) t.reset();
}

VkShaderModule GameBloomVk::module(Program program) const {
    static constexpr UtilitySpirv kShaders[kProgramCount] = {
        UtilitySpirv::BloomDownCs, UtilitySpirv::BloomBoxCs, UtilitySpirv::BloomBlurCs,
        UtilitySpirv::BloomCompositeVs, UtilitySpirv::BloomCompositePs, UtilitySpirv::BloomCompositeAddPs};
    const std::span<const std::uint32_t> code = utility_spirv(kShaders[program]);
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = code.size_bytes();
    info.pCode = code.data();
    VkShaderModule shader = VK_NULL_HANDLE;
    return vkCreateShaderModule(Context::get().device(), &info, nullptr, &shader) == VK_SUCCESS ? shader
                                                                                                 : VK_NULL_HANDLE;
}

bool GameBloomVk::build() {
    const VkDevice device = Context::get().device();
    VkDescriptorSetLayoutBinding images[6]{};
    for (std::uint32_t i = 0; i < 6u; ++i) {
        images[i] = {i, i < 3u ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, kStages,
                     nullptr};
    }
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = 6;
    set_info.pBindings = images;
    if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &image_layout_) != VK_SUCCESS) {
        return false;
    }
    VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.maxLod = VK_LOD_CLAMP_NONE;
    if (vkCreateSampler(device, &sampler_info, nullptr, &sampler_) != VK_SUCCESS) {
        return false;
    }
    const VkDescriptorSetLayoutBinding sampler{0, VK_DESCRIPTOR_TYPE_SAMPLER, 1, kStages, &sampler_};
    set_info.bindingCount = 1;
    set_info.pBindings = &sampler;
    if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &sampler_layout_) != VK_SUCCESS) {
        return false;
    }
    const VkDescriptorSetLayout sets[2] = {image_layout_, sampler_layout_};
    const VkPushConstantRange push{kStages, 0, sizeof(Constants)};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 2;
    layout_info.pSetLayouts = sets;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(device, &layout_info, nullptr, &layout_) != VK_SUCCESS) {
        return false;
    }
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 1;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &size;
    if (vkCreateDescriptorPool(device, &pool_info, nullptr, &sampler_pool_) != VK_SUCCESS) {
        return false;
    }
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = sampler_pool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &sampler_layout_;
    if (vkAllocateDescriptorSets(device, &allocate, &sampler_set_) != VK_SUCCESS) {
        return false;
    }
    const Program programs[3] = {kDown, kBox, kBlur};
    const char* const entries[3] = {"DownCS", "BoxCS", "BlurCS"};
    for (unsigned i = 0; i < 3u; ++i) {
        const VkShaderModule shader = module(programs[i]);
        if (shader == VK_NULL_HANDLE) {
            return false;
        }
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = shader;
        info.stage.pName = entries[i];
        info.layout = layout_;
        const VkResult result = vkCreateComputePipelines(device, shared_pipeline_cache(), 1, &info, nullptr, &compute_[i]);
        vkDestroyShaderModule(device, shader, nullptr);
        if (result != VK_SUCCESS) {
            compute_[i] = VK_NULL_HANDLE;
            return false;
        }
    }
    // The composite's pipelines (overwrite + additive) for every scene target pass, now rather than at first use.
    for (const ScenePass& scene : scene_passes_) {
        (void)composite_pipeline(scene.pass, scene.samples_log2, false);
        (void)composite_pipeline(scene.pass, scene.samples_log2, true);
    }
    return true;
}

void GameBloomVk::destroy() noexcept {
    Context& context = Context::get();
    if (!context.ready()) {
        return;
    }
    const VkDevice device = context.device();
    for (VkPipeline& pipeline : compute_) {
        if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, pipeline, nullptr);
        pipeline = VK_NULL_HANDLE;
    }
    for (const Composite& composite : composites_) {
        if (composite.pipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, composite.pipeline, nullptr);
        if (composite.add_pipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, composite.add_pipeline, nullptr);
    }
    composites_.clear();
    if (layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, layout_, nullptr);
    if (sampler_pool_ != VK_NULL_HANDLE) vkDestroyDescriptorPool(device, sampler_pool_, nullptr);
    for (VkDescriptorSetLayout set_layout : {image_layout_, sampler_layout_}) {
        if (set_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
    }
    if (sampler_ != VK_NULL_HANDLE) vkDestroySampler(device, sampler_, nullptr);
    layout_ = VK_NULL_HANDLE;
    sampler_pool_ = VK_NULL_HANDLE;
    sampler_set_ = VK_NULL_HANDLE;
    image_layout_ = sampler_layout_ = VK_NULL_HANDLE;
    sampler_ = VK_NULL_HANDLE;
}

// Overwrite composite (draw_back / MSAA fallback) or additive composite (R8.6: ONE + ONE, RGB mask).
VkPipeline GameBloomVk::composite_pipeline(VkRenderPass pass, unsigned samples_log2, bool additive) {
    samples_log2 = std::min(samples_log2, 3u);
    Composite* slot = nullptr;
    for (Composite& existing : composites_) {
        if (existing.pass == pass) {
            slot = &existing;
            break;
        }
    }
    if (slot == nullptr) {
        composites_.push_back({pass, VK_NULL_HANDLE, VK_NULL_HANDLE});
        slot = &composites_.back();
    }
    VkPipeline& cached = additive ? slot->add_pipeline : slot->pipeline;
    if (cached != VK_NULL_HANDLE) {
        return cached;
    }
    const VkDevice device = Context::get().device();
    const VkShaderModule vs = module(kCompositeVs);
    const VkShaderModule ps = module(additive ? kCompositeAddPs : kCompositePs);
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vs != VK_NULL_HANDLE && ps != VK_NULL_HANDLE) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs,
                     "CompositeVS", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, ps,
                     additive ? "CompositeAddPS" : "CompositePS", nullptr};
        VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo input_assembly{
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(1u << samples_log2);
        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendAttachmentState target{};
        if (additive) {
            target.blendEnable = VK_TRUE;
            target.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            target.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            target.colorBlendOp = VK_BLEND_OP_ADD;
            target.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            target.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            target.alphaBlendOp = VK_BLEND_OP_ADD;
            target.colorWriteMask =
                VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
        } else {
            target.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                    VK_COLOR_COMPONENT_A_BIT;
        }
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1;
        blend.pAttachments = &target;
        const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamic_states;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount = 2;
        info.pStages = stages;
        info.pVertexInputState = &vertex_input;
        info.pInputAssemblyState = &input_assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = layout_;
        info.renderPass = pass;
        if (vkCreateGraphicsPipelines(device, shared_pipeline_cache(), 1, &info, nullptr, &pipeline) != VK_SUCCESS) {
            pipeline = VK_NULL_HANDLE;
            std::cerr << "[bloom] composite" << (additive ? " add" : "") << " pipeline failed for "
                      << (1u << samples_log2) << " samples\n";
        }
    }
    if (vs != VK_NULL_HANDLE) vkDestroyShaderModule(device, vs, nullptr);
    if (ps != VK_NULL_HANDLE) vkDestroyShaderModule(device, ps, nullptr);
    cached = pipeline;
    return pipeline;
}

// A work image (storage and sampled, kept in GENERAL) or a copy target (the scene target's format, transfer destination and
// sampled), made again when its size or format changes; the old one lives while submissions name it.
bool GameBloomVk::ensure(std::shared_ptr<Texture>& target, unsigned width, unsigned height, VkFormat format, bool work,
                         const char* name) {
    if (target && target->width == width && target->height == height && target->format == format) {
        return true;
    }
    const VkImageUsageFlags usage = work ? VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
                                         : VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    target = Context::get().create_texture(width, height, 1u, format, usage, false, name);
    return target != nullptr;
}

// The frame's pixels of the scene target into `target`, made at the scene target's size (the frame is the part of it
// drawn in): a kept or source image trades places with the scene target's own (take_kept_image, take_source_image).
bool GameBloomVk::copy_frame(VkCommandBuffer commands, const Inputs& in, std::shared_ptr<Texture>& target,
                             const char* name) {
    if (!ensure(target, in.whole_width(), in.whole_height(), in.color->format, false, name)) {
        return false;
    }
    // The scene colour to a copy source; the last reads of the copy (an earlier composite) finish before it is written again.
    BarriersVk before(commands);
    before.image(in.color->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ColorWrite, gpu::Use::CopySource,
                 gpu::Contents::Keep, 1u);
    before.image(target->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ShaderRead, gpu::Use::CopyDest,
                 gpu::Contents::Discard, 1u);
    before.issue();
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {in.frame_width, in.frame_height, 1};
    vkCmdCopyImage(commands, in.color->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target->image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    BarriersVk after(commands);
    after.image(in.color->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::CopySource, gpu::Use::ColorWrite,
                gpu::Contents::Keep, 1u);
    after.image(target->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::CopyDest, gpu::Use::ShaderRead,
                gpu::Contents::Keep, 1u);
    after.issue();
    target->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return true;
}

std::shared_ptr<Texture> GameBloomVk::take_kept_image() {
    if (glow_) {
        return std::move(glow_);
    }
    return std::move(keep_);
}

void GameBloomVk::keep_picture(std::shared_ptr<Texture> picture) {
    keep_ = std::move(picture);
    keep_used_ = idle_clock();
    kept_ = true;
}

bool GameBloomVk::kept_by_trade(const Inputs& in) const {
    return kept_ && keep_ && in.color != nullptr && keep_->width == in.color->width &&
           keep_->height == in.color->height && keep_->format == in.color->format;
}

std::shared_ptr<Texture> GameBloomVk::take_kept_back() {
    kept_ = false;
    return std::move(keep_);
}

void GameBloomVk::set_aside(std::shared_ptr<Texture> picture) {
    glow_ = std::move(picture);
    glow_used_ = idle_clock();
    kept_ = false;
}

void GameBloomVk::give_glow(std::shared_ptr<Texture> glow) {
    glow_ = std::move(glow);
    glow_used_ = idle_clock();
    glow_given_ = glow_ != nullptr;
}

void GameBloomVk::swap_targets(Targets& other) noexcept {
    std::swap(kept_, other.kept);
    std::swap(glow_given_, other.glow_given);
    std::swap(pending_, other.pending);
    std::swap(pending_additive_, other.pending_additive);
    std::swap(composite_constants_, other.composite_constants);
    std::swap(composite_width_, other.composite_width);
    std::swap(composite_height_, other.composite_height);
    std::swap(keep_, other.keep);
    std::swap(glow_, other.glow);
    std::swap(lit_, other.lit);
    std::swap(work_, other.work);
    std::swap(box_tmp_, other.box_tmp);
    std::swap(mask_, other.mask);
    std::swap(level1_, other.level1);
    std::swap(level2_in_, other.level2_in);
    std::swap(level2_, other.level2);
    std::swap(blur_h_, other.blur_h);
    std::swap(blur2_h_, other.blur2_h);
    std::swap(keep_used_, other.keep_used);
    std::swap(lit_used_, other.lit_used);
    std::swap(glow_used_, other.glow_used);
    std::swap(work_used_, other.work_used);
    std::swap(normal_used_, other.normal_used);
    for (std::size_t i = 0; i < other.composite_inputs.size(); ++i) {
        std::swap(composite_inputs_[i], other.composite_inputs[i]);
    }
}

void GameBloomVk::trim_idle() {
    const auto idle = [&](std::uint64_t used) { return idle_since(used); };
    if (idle(keep_used_)) keep_.reset();
    if (idle(glow_used_)) glow_.reset();
    if (idle(lit_used_)) lit_.reset();
    if (idle(work_used_)) {
        for (std::shared_ptr<Texture>* t : {&work_, &box_tmp_, &mask_, &level1_, &blur_h_[0]}) t->reset();
    }
    if (idle(normal_used_)) {
        for (std::shared_ptr<Texture>* t : {&blur_h_[1], &blur_h_[2], &level2_in_, &level2_, &blur2_h_[0], &blur2_h_[1],
                                            &blur2_h_[2]}) {
            t->reset();
        }
    }
}

bool GameBloomVk::keep(VkCommandBuffer commands, const Inputs& in) {
    kept_ = ready_ && in.color != nullptr && in.frame_width != 0u && in.frame_height != 0u &&
            copy_frame(commands, in, keep_, "bloom kept scene");
    keep_used_ = idle_clock();
    return kept_;
}

VkDescriptorSet GameBloomVk::set_of(const SetAllocator& allocate, std::array<const Texture*, 3> sampled,
                                    std::array<const Texture*, 3> storage, VkImageLayout first_layout) const {
    const VkDescriptorSet set = allocate(image_layout_);
    VkDescriptorImageInfo infos[6]{};
    VkWriteDescriptorSet writes[6]{};
    for (unsigned i = 0; i < 6u; ++i) {
        const Texture* const t = i < 3u ? sampled[i] : storage[i - 3u];
        const Texture* const used = t != nullptr ? t : dummy_.get();
        // Copies are read shader-read-only, work images in GENERAL; the first slot's layout may be given (the scene target).
        const VkImageLayout layout = i == 0u && first_layout != VK_IMAGE_LAYOUT_UNDEFINED ? first_layout
                                     : used->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                         ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                         : VK_IMAGE_LAYOUT_GENERAL;
        infos[i] = {VK_NULL_HANDLE, used->view, layout};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = i < 3u ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[i].pImageInfo = &infos[i];
    }
    vkUpdateDescriptorSets(Context::get().device(), 6, writes, 0, nullptr);
    return set;
}

void GameBloomVk::dispatch(VkCommandBuffer commands, Program program, const Constants& c, VkDescriptorSet set,
                           unsigned width, unsigned height) const {
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, compute_[program]);
    const VkDescriptorSet sets[2] = {set, sampler_set_};
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(commands, layout_, kStages, 0, sizeof(Constants), &c);
    vkCmdDispatch(commands, (width + 7u) / 8u, (height + 7u) / 8u, 1u);
    written(commands);
}

bool GameBloomVk::prepare(VkCommandBuffer commands, const Inputs& in, const Params& p, const SetAllocator& allocate) {
    pending_ = false;
    pending_additive_ = false;
    const bool kept = std::exchange(kept_, false);
    const bool given = std::exchange(glow_given_, false);
    const bool restore = p.kind == Kind::Restore;
    const bool normal = p.kind == Kind::Normal;
    if (!ready_ || in.color == nullptr || in.frame_width == 0u || in.frame_height == 0u ||
        (restore && !kept) || (normal && !kept && !given)) {
        return false;
    }
    const bool additive = !restore && (!normal || given);
    if (restore) {
        keep_used_ = idle_clock();
        composite_width_ = in.frame_width;
        composite_height_ = in.frame_height;
        composite_constants_ = {};
        composite_inputs_[0] = composite_inputs_[1] = composite_inputs_[2] = keep_.get();
        pending_ = true;
        return true;
    }
    if (additive && bloom::adds_nothing(p.threshold, normal ? 0u : p.channel, p.tap1, p.intensity, p.strength)) {
        return false;  // untouched scene already in place
    }
    keep_used_ = idle_clock();
    work_used_ = idle_clock();
    if (normal) {
        normal_used_ = idle_clock();
    }
    composite_width_ = in.frame_width;
    composite_height_ = in.frame_height;
    composite_constants_ = {};
    if (!additive && bloom::adds_nothing(p.threshold, 0u, p.tap1, p.intensity, p.strength)) {
        if (!ensure_unused_slot(commands)) {
            return false;
        }
        composite_inputs_[0] = composite_inputs_[1] = composite_inputs_[2] = keep_.get();
        pending_ = true;
        return true;
    }
    // A traced frame's glow is light on light (game_bloom_shape.h light_glow): the composite reads the scene it writes over.
    const float light = bloom::light_glow(in.traced, normal, in.unclamped);
    const bool added = additive && light == 0.0f;
    const unsigned most_lines =
        bloom::level1_lines(Context::get().properties().deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
    const bloom::Shape s = bloom::shape_of(in.frame_width, in.frame_height, in.scale, most_lines);
    // The images at the largest shape of every step the frame may take: a step change makes none again.
    const bloom::Capacity cap = bloom::largest_shape(in.whole_width(), in.whole_height(), kAuthoredLines,
                                                     in.lowest_sixteenths, most_lines);
    const unsigned blurs1 = normal ? 2u : 1u;
    bool made = ensure(dummy_, 1u, 1u, kWorkFormat, true, "bloom unused slot") &&
                ensure(work_, cap.w1, cap.h1, kWorkFormat, true, "bloom work") &&
                ensure(box_tmp_, cap.w1, cap.h1, kWorkFormat, true, "bloom box") &&
                ensure(mask_, cap.w1, cap.h1, kWorkFormat, true, "bloom mask") &&
                ensure(level1_, cap.w1, cap.h1, kWorkFormat, true, "bloom level 1");
    for (unsigned i = 0; made && i < blurs1; ++i) {
        made = ensure(blur_h_[i], cap.w1, cap.h1, kWorkFormat, true, "bloom level 1 blur");
    }
    if (made && normal) {
        made = ensure(level2_in_, cap.w2, cap.h2, kWorkFormat, true, "bloom level 2 source") &&
               ensure(level2_, cap.w2, cap.h2, kWorkFormat, true, "bloom level 2");
        for (unsigned i = 0; made && i < 3u; ++i) {
            made = ensure(blur2_h_[i], cap.w2, cap.h2, kWorkFormat, true, "bloom level 2 blur");
        }
    }
    if (!made) {
        return false;
    }
    // The work images live in GENERAL (written as storage, read as sampled images); the earlier frame's reads of them
    // finish before this one writes.
    BarriersVk work(commands);
    for (std::shared_ptr<Texture>* t : {&dummy_, &work_, &box_tmp_, &mask_, &level1_, &blur_h_[0], &blur_h_[1],
                                        &level2_in_, &level2_, &blur2_h_[0], &blur2_h_[1], &blur2_h_[2]}) {
        if (*t && (*t)->layout != VK_IMAGE_LAYOUT_GENERAL) {
            work.image_scoped((*t)->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                              VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                              VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, 1u);
            (*t)->layout = VK_IMAGE_LAYOUT_GENERAL;
        }
    }
    // Execution only: the earlier frame's reads of the work images finish before this frame writes them.
    work.memory(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE);
    work.issue();

    const bloom::Widths w = bloom::widths_of(normal, s, in.frame_width, in.frame_height, p.ring_x, p.ring_y);
    // Selection source: dedicated glow target (`given`), or live `in.color` in place (simple or MSAA normal fallback).
    const bool read_scene = !given;
    if (read_scene) {
        image_barrier(commands, in.color->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ColorWrite, gpu::Use::ComputeRead,
                      gpu::Contents::Keep, 1u);
    }
    {
        Constants c{};
        c.size[0] = s.w1;
        c.size[1] = s.h1;
        c.size[2] = s.f;
        c.params[0] = bloom::source_ceiling(in.unclamped);
        c.sigma[0] = light;
        c.uv[0] = static_cast<float>(in.frame_width);
        c.uv[1] = static_cast<float>(in.frame_height);
        dispatch(commands, kDown, c,
                 set_of(allocate, {given ? glow_.get() : in.color, nullptr, nullptr}, {work_.get(), nullptr, nullptr},
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
                 s.w1, s.h1);
    }
    if (read_scene) {
        image_barrier(commands, in.color->image, VK_IMAGE_ASPECT_COLOR_BIT, gpu::Use::ComputeRead, gpu::Use::ColorWrite,
                      gpu::Contents::Keep, 1u);
    }
    // The game's 4 x 4 pixel footprint (across, then down with the selection).
    const bool across = s.box > 1.0f;
    if (across) {
        Constants c{};
        c.size[0] = s.w1;
        c.size[1] = s.h1;
        c.params[0] = s.box;
        c.params[1] = -1.0f;
        dispatch(commands, kBox, c, set_of(allocate, {work_.get(), nullptr, nullptr}, {box_tmp_.get(), nullptr, nullptr}),
                 s.w1, s.h1);
    }
    {
        Constants c{};
        c.size[0] = s.w1;
        c.size[1] = s.h1;
        c.size[3] = 1u;
        c.params[0] = s.box;
        c.params[1] = light != 0.0f ? -1.0f : bloom::selection_boundary(p.threshold, normal ? 0u : p.channel);  // light: chosen above
        c.params[2] = static_cast<float>(normal ? 0u : std::min(p.channel, 3u));
        dispatch(commands, kBox, c,
                 set_of(allocate, {(across ? box_tmp_ : work_).get(), nullptr, nullptr}, {mask_.get(), nullptr, nullptr}),
                 s.w1, s.h1);
    }
    // Level 1: the rings' Gaussians across, then down, summed at the taps' weight (normal: clamped, as the scene target holds
    // it).
    {
        Constants c{};
        c.size[0] = s.w1;
        c.size[1] = s.h1;
        c.size[2] = blurs1;
        for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = w.x1[i];
        dispatch(commands, kBlur, c,
                 set_of(allocate, {mask_.get(), nullptr, nullptr},
                        {blur_h_[0].get(), blurs1 > 1u ? blur_h_[1].get() : nullptr, nullptr}),
                 s.w1, s.h1);
        c.size[3] = 1u;
        for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = w.y1[i];
        c.params[0] = light != 0.0f ? 1.0f / static_cast<float>(blurs1)
                                    : (normal ? bloom::kLevel1Taps : bloom::kSimpleTaps) * std::clamp(p.tap1, 0.0f, 1.0f);
        c.params[1] = normal && !in.unclamped && light == 0.0f ? 1.0f : 0.0f;
        dispatch(commands, kBlur, c,
                 set_of(allocate, {blur_h_[0].get(), blurs1 > 1u ? blur_h_[1].get() : nullptr, nullptr},
                        {level1_.get(), nullptr, nullptr}),
                 s.w1, s.h1);
    }
    // Level 2 (normal): level 1 in n x n boxes, its three rings' Gaussians.
    if (normal) {
        Constants c{};
        c.size[0] = s.w2;
        c.size[1] = s.h2;
        c.size[2] = s.n;
        c.params[0] = bloom::source_ceiling(in.unclamped || light != 0.0f);
        c.uv[0] = static_cast<float>(s.w1);
        c.uv[1] = static_cast<float>(s.h1);
        dispatch(commands, kDown, c, set_of(allocate, {level1_.get(), nullptr, nullptr}, {level2_in_.get(), nullptr, nullptr}),
                 s.w2, s.h2);
        c = {};
        c.size[0] = s.w2;
        c.size[1] = s.h2;
        c.size[2] = 3u;
        for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = w.x2[i];
        dispatch(commands, kBlur, c,
                 set_of(allocate, {level2_in_.get(), nullptr, nullptr},
                        {blur2_h_[0].get(), blur2_h_[1].get(), blur2_h_[2].get()}),
                 s.w2, s.h2);
        c.size[3] = 1u;
        for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = w.y2[i];
        c.params[0] = light != 0.0f ? 1.0f / 3.0f : bloom::kLevel2Taps * std::clamp(p.tap2, 0.0f, 1.0f);
        c.params[1] = in.unclamped || light != 0.0f ? 0.0f : 1.0f;
        dispatch(commands, kBlur, c,
                 set_of(allocate, {blur2_h_[0].get(), blur2_h_[1].get(), blur2_h_[2].get()},
                        {level2_.get(), nullptr, nullptr}),
                 s.w2, s.h2);
    }
    // Add bloom over live scene (additive) or write kept scene + bloom (MSAA fallback, light).
    if (additive && !added && !copy_frame(commands, in, lit_, "bloom lit scene")) {
        return false;
    }
    Constants& c = composite_constants_;
    c.params[0] = std::clamp(p.intensity, 0.0f, 1.0f);
    c.params[1] = std::max(p.strength, 0.0f) * bloom::glow_share(in.traced, normal);
    c.params[2] = normal ? 1.0f : 2.0f;
    c.params[3] = light != 0.0f ? 1.0f + light : in.unclamped ? 1.0f : 0.0f;
    // The simple bloom's second level is level 1 again.
    const bloom::CompositeUv uv = bloom::composite_uv(s, normal ? cap : bloom::Capacity{cap.w1, cap.h1, cap.w1, cap.h1});
    std::copy(std::begin(uv.uv), std::end(uv.uv), c.uv);
    std::copy(std::begin(uv.limit), std::end(uv.limit), c.sigma);
    lit_used_ = idle_clock();
    composite_inputs_[0] = added ? level1_.get() : additive ? lit_.get() : keep_.get();
    composite_inputs_[1] = level1_.get();
    composite_inputs_[2] = normal ? level2_.get() : level1_.get();
    pending_ = true;
    pending_additive_ = added;
    return true;
}

bool GameBloomVk::prepare_draw_back(VkCommandBuffer commands, VkRenderPass pass, unsigned samples_log2) {
    return ready_ && composite_pipeline(pass, samples_log2, false) != VK_NULL_HANDLE && ensure_unused_slot(commands);
}

bool GameBloomVk::ensure_unused_slot(VkCommandBuffer commands) {
    if (dummy_ && dummy_->layout == VK_IMAGE_LAYOUT_GENERAL) {
        return true;
    }
    if (!ensure(dummy_, 1u, 1u, kWorkFormat, true, "bloom unused slot")) {
        return false;
    }
    // The unused slot is never read; its descriptor names it in GENERAL, as prepare() leaves it.
    BarriersVk slot(commands);
    slot.image_scoped(dummy_->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                      VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_NONE, 1u);
    slot.issue();
    dummy_->layout = VK_IMAGE_LAYOUT_GENERAL;
    return true;
}

void GameBloomVk::draw_back(VkCommandBuffer commands, VkRenderPass pass, unsigned samples_log2,
                            const SetAllocator& allocate, const Texture& picture, unsigned width, unsigned height) {
    const VkPipeline pipeline = composite_pipeline(pass, samples_log2, false);  // made by prepare_draw_back
    const VkDescriptorSet set = set_of(allocate, {&picture, &picture, &picture}, {nullptr, nullptr, nullptr});
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDescriptorSet sets[2] = {set, sampler_set_};
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 2, sets, 0, nullptr);
    const Constants constants{};  // kind 0: the picture alone
    vkCmdPushConstants(commands, layout_, kStages, 0, sizeof(Constants), &constants);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {width, height}};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
    vkCmdDraw(commands, 3, 1, 0, 0);
}

void GameBloomVk::finish(VkCommandBuffer commands, VkRenderPass pass, unsigned samples_log2,
                         const SetAllocator& allocate) {
    if (!std::exchange(pending_, false)) {
        pending_additive_ = false;
        return;
    }
    const bool additive = std::exchange(pending_additive_, false);
    const VkPipeline pipeline = composite_pipeline(pass, samples_log2, additive);
    if (pipeline == VK_NULL_HANDLE) {
        return;
    }
    if (!dummy_ && !ensure(dummy_, 1u, 1u, kWorkFormat, true, "bloom unused slot")) {
        return;
    }
    const VkDescriptorSet set =
        set_of(allocate, {composite_inputs_[0], composite_inputs_[1], composite_inputs_[2]}, {nullptr, nullptr, nullptr});
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDescriptorSet sets[2] = {set, sampler_set_};
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(commands, layout_, kStages, 0, sizeof(Constants), &composite_constants_);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(composite_width_), static_cast<float>(composite_height_),
                              0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {composite_width_, composite_height_}};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
    vkCmdDraw(commands, 3, 1, 0, 0);
}

}  // namespace galaxy::render::vk
