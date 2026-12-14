// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/sky_post_vk.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string_view>

namespace galaxy::pbr {
namespace {

// The registers' bindings (runtime/shaders/pbr/compile_pbr_shaders.py): t at 0, s at 100, u at 200, b at 300.
constexpr std::uint32_t kSamplers = 100, kWrites = 200, kConstants = 300;
constexpr VkShaderStageFlags kCasterStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

VkFormat format_of(GpuFormat format) {
    switch (format) {
        case GpuFormat::R8: return VK_FORMAT_R8_UNORM;
        case GpuFormat::Rg8: return VK_FORMAT_R8G8_UNORM;
        case GpuFormat::R16: return VK_FORMAT_R16_UNORM;
        case GpuFormat::R32f: return VK_FORMAT_R32_SFLOAT;
        case GpuFormat::R32ui: return VK_FORMAT_R32_UINT;
        case GpuFormat::D16: return VK_FORMAT_D16_UNORM;
        case GpuFormat::D32: return VK_FORMAT_D32_SFLOAT;
        case GpuFormat::Rgba8: return VK_FORMAT_R8G8B8A8_UNORM;
        case GpuFormat::Rg11b10f: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        case GpuFormat::Rgb9e5: return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
        case GpuFormat::Rg32f: return VK_FORMAT_R32G32_SFLOAT;
        case GpuFormat::Rgba16f: return VK_FORMAT_R16G16B16A16_SFLOAT;
        case GpuFormat::Buffer: break;
    }
    return VK_FORMAT_UNDEFINED;
}
bool depth(GpuFormat format) { return format == GpuFormat::D16 || format == GpuFormat::D32; }
VkImageAspectFlags aspect(GpuFormat format) { return depth(format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT; }

struct Use {
    VkPipelineStageFlags stages;
    VkAccessFlags access;
    VkImageLayout layout;
};
Use use_of(GpuState state) {
    switch (state) {
        case GpuState::New: break;
        case GpuState::Read: return {VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        case GpuState::Write: return {VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL};
        case GpuState::Target:
            return {VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        case GpuState::Copy: return {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL};
    }
    return {VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_IMAGE_LAYOUT_UNDEFINED};
}

// A scene's samplers are the wrapping one, the clamping one and the one that compares; the others' are the last two.
std::uint32_t sampler_of(bool scene, std::uint32_t number) {
    constexpr GpuSampler kScene[3] = {GpuSampler::LinearWrap, GpuSampler::LinearClamp, GpuSampler::NoNearer};
    constexpr GpuSampler kPlain[3] = {GpuSampler::LinearClamp, GpuSampler::NoNearer, GpuSampler::NoNearer};
    return static_cast<std::uint32_t>(scene ? kScene[number] : kPlain[number]);
}

std::vector<VkDescriptorSetLayoutBinding> bindings_of(const GpuProgram& p, const VkSampler (&samplers)[3], VkShaderStageFlags stages) {
    std::vector<VkDescriptorSetLayoutBinding> out;
    const auto add = [&](std::uint32_t at, VkDescriptorType type, const VkSampler* sampler = nullptr) { out.push_back({at, type, 1, stages, sampler}); };
    for (const GpuRegister& r : gpu_registers(p)) {
        switch (r.use) {
            case GpuUse::Constants: add(kConstants + r.number, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER); break;
            case GpuUse::Read: add(r.number, r.buffer ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE); break;
            case GpuUse::Write: add(kWrites + r.number, r.buffer ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE); break;
            case GpuUse::Sampler: add(kSamplers + r.number, VK_DESCRIPTOR_TYPE_SAMPLER, &samplers[sampler_of(p.scene, r.number)]); break;
        }
    }
    if (p.scene) {
        add(kConstants, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        add(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        for (std::uint32_t n = 0; n < 9; ++n) {
            add(21 + n, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        }
        add(kSamplers, VK_DESCRIPTOR_TYPE_SAMPLER, &samplers[sampler_of(true, 0)]);
    }
    return out;
}

}  // namespace

bool SkyPostVk::start(VkDevice device, const ShaderWords& shaders, VkDescriptorSetLayout textures, VkPipelineCache cache, std::string& why) {
    device_ = device;
    const auto refused = [&](const std::string& what) {
        why = what;
        return false;
    };
    for (std::uint32_t n = 0; n < 3; ++n) {
        const auto kind = static_cast<GpuSampler>(n);
        VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        s.magFilter = s.minFilter = VK_FILTER_LINEAR;
        s.mipmapMode = kind == GpuSampler::NoNearer ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
        s.addressModeU = s.addressModeV = s.addressModeW = kind == GpuSampler::LinearWrap ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        s.compareEnable = kind == GpuSampler::NoNearer ? VK_TRUE : VK_FALSE;
        s.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        s.maxLod = VK_LOD_CLAMP_NONE;
        if (vkCreateSampler(device, &s, nullptr, &samplers_[n]) != VK_SUCCESS) {
            return refused("the passes' samplers were refused");
        }
    }
    for (std::uint32_t n = 0; n < 2; ++n) {
        // What was drawn before stays: a lamp's map is one square of an atlas, and is cleared by itself.
        VkAttachmentDescription a{};
        a.format = n == 1 ? VK_FORMAT_D16_UNORM : VK_FORMAT_D32_SFLOAT;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        const VkAttachmentReference r{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription s{};
        s.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        s.pDepthStencilAttachment = &r;
        VkRenderPassCreateInfo p{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        p.attachmentCount = p.subpassCount = 1;
        p.pAttachments = &a;
        p.pSubpasses = &s;
        if (vkCreateRenderPass(device, &p, nullptr, &maps_[n]) != VK_SUCCESS) {
            return refused("the maps' render pass was refused");
        }
    }
    for (const GpuProgram& p : gpu_programs()) {
        const std::string name = std::string(p.file) + " " + p.entry;
        const std::span<const std::byte> bytes = shaders(p.file, p.entry);
        if (bytes.empty()) {
            return refused(name + " is not in this build");
        }
        Program& made = programs_[{p.file, p.entry}];
        const std::vector<VkDescriptorSetLayoutBinding> slots = bindings_of(p, samplers_, VK_SHADER_STAGE_COMPUTE_BIT);
        VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set.bindingCount = static_cast<std::uint32_t>(slots.size());
        set.pBindings = slots.data();
        VkShaderModuleCreateInfo words{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        words.codeSize = bytes.size();
        words.pCode = reinterpret_cast<const std::uint32_t*>(bytes.data());
        VkShaderModule module = VK_NULL_HANDLE;
        bool whole = vkCreateDescriptorSetLayout(device, &set, nullptr, &made.layout) == VK_SUCCESS;
        const VkDescriptorSetLayout sets[2] = {made.layout, textures};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = p.scene ? 2 : 1;
        layout.pSetLayouts = sets;
        whole = whole && vkCreatePipelineLayout(device, &layout, nullptr, &made.pipeline_layout) == VK_SUCCESS &&
                vkCreateShaderModule(device, &words, nullptr, &module) == VK_SUCCESS;
        if (whole) {
            VkComputePipelineCreateInfo c{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            c.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            c.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            c.stage.module = module;
            c.stage.pName = "main";
            c.layout = made.pipeline_layout;
            whole = vkCreateComputePipelines(device, cache, 1, &c, nullptr, &made.pipeline) == VK_SUCCESS;
        }
        vkDestroyShaderModule(device, module, nullptr);
        if (!whole) {
            return refused(name + " was refused");
        }
    }
    return start_casters(shaders, textures, cache, why);
}

bool SkyPostVk::start_casters(const ShaderWords& shaders, VkDescriptorSetLayout textures, VkPipelineCache cache, std::string& why) {
    const std::span<const GpuProgram, 2> programs = gpu_caster_programs();
    const std::vector<VkDescriptorSetLayoutBinding> slots = bindings_of(programs[0], samplers_, kCasterStages);
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.bindingCount = static_cast<std::uint32_t>(slots.size());
    set.pBindings = slots.data();
    bool whole = vkCreateDescriptorSetLayout(device_, &set, nullptr, &casts_.layout) == VK_SUCCESS;
    const VkDescriptorSetLayout sets[2] = {casts_.layout, textures};
    const VkPushConstantRange words{kCasterStages, 0, sizeof(GpuCasterDraw)};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 2;
    layout.pSetLayouts = sets;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &words;
    whole = whole && vkCreatePipelineLayout(device_, &layout, nullptr, &casts_.pipeline_layout) == VK_SUCCESS;

    VkShaderModule modules[2] = {};
    VkPipelineShaderStageCreateInfo stages[2] = {};
    for (std::uint32_t n = 0; n < 2 && whole; ++n) {
        const std::span<const std::byte> bytes = shaders(programs[n].file, programs[n].entry);
        if (bytes.empty()) {
            why = std::string(programs[n].file) + " " + programs[n].entry + " is not in this build";
            vkDestroyShaderModule(device_, modules[0], nullptr);
            return false;
        }
        VkShaderModuleCreateInfo m{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        m.codeSize = bytes.size();
        m.pCode = reinterpret_cast<const std::uint32_t*>(bytes.data());
        whole = vkCreateShaderModule(device_, &m, nullptr, &modules[n]) == VK_SUCCESS;
        stages[n].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[n].stage = n == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[n].module = modules[n];
        stages[n].pName = "main";
    }
    const VkPipelineVertexInputStateCreateInfo none{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vs.viewportCount = vs.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.depthClampEnable = VK_TRUE;   // what stands nearer the light than the map is held at its edge
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS;
    const VkDynamicState moving[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = static_cast<std::uint32_t>(std::size(moving));
    dy.pDynamicStates = moving;
    for (std::uint32_t n = 0; n < 4 && whole; ++n) {
        VkGraphicsPipelineCreateInfo g{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        g.stageCount = 1 + n % 2;
        g.pStages = stages;
        g.pVertexInputState = &none;
        g.pInputAssemblyState = &ia;
        g.pViewportState = &vs;
        g.pRasterizationState = &rs;
        g.pMultisampleState = &ms;
        g.pDepthStencilState = &ds;
        g.pDynamicState = &dy;
        g.layout = casts_.pipeline_layout;
        g.renderPass = maps_[n / 2];
        whole = vkCreateGraphicsPipelines(device_, cache, 1, &g, nullptr, &casters_[n / 2][n % 2]) == VK_SUCCESS;
    }
    for (const VkShaderModule m : modules) {
        vkDestroyShaderModule(device_, m, nullptr);
    }
    if (!whole) {
        why = std::string(programs[0].file) + " was refused";
    }
    return whole;
}

bool SkyPostVk::shadows(VkCommandBuffer commands, const float4 (&clip)[4], GpuFormat format, VkHost& host) {
    if (cast_[0] == VK_NULL_HANDLE) {
        cast_[0] = host.set(casts_.layout);
        if (cast_[0] == VK_NULL_HANDLE) {
            return false;
        }
        const VkHost::Scene scene = host.scene();
        cast_[1] = scene.textures;
        std::array<VkDescriptorBufferInfo, 11> buffers{scene.frame, scene.items};
        std::array<VkWriteDescriptorSet, 11> writes{};
        for (std::uint32_t n = 0; n < buffers.size(); ++n) {
            if (n > 1) {
                buffers[n] = scene.meshes[n - 2].buffer != VK_NULL_HANDLE ? scene.meshes[n - 2] : scene.items;
            }
            writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, cast_[0], n == 0 ? kConstants : n == 1 ? 1 : 19 + n, 0, 1,
                         n == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &buffers[n], nullptr};
        }
        vkUpdateDescriptorSets(device_, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, casts_.pipeline_layout, 0, 2, cast_, 0, nullptr);
    GpuCasterDraw draw{{clip[0], clip[1], clip[2], clip[3]}, 0};
    VkPipeline bound = VK_NULL_HANDLE;
    for (const GpuCaster& c : host.casters()) {
        if (c.triangles == 0 || !gpu_caster_in(clip, c)) {
            continue;
        }
        const VkPipeline pipeline = casters_[format == GpuFormat::D16 ? 1 : 0][c.holes ? 1 : 0];
        if (pipeline != bound) {
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = pipeline);
        }
        draw.item = c.item;
        vkCmdPushConstants(commands, casts_.pipeline_layout, kCasterStages, 0, sizeof draw, &draw);
        vkCmdDraw(commands, c.triangles * 3, 1, 0, 0);
    }
    return true;
}

void SkyPostVk::drop(Made& made, VkHost& host) {
    VkHost::Gone gone;
    gone.framebuffers = std::move(made.framebuffers);
    gone.views = std::move(made.slices);
    for (const auto& [levels, view] : made.views) {
        gone.views.push_back(view);
    }
    gone.image = made.image;
    gone.buffer = made.buffer;
    gone.memory = made.memory;
    host.release(std::move(gone));
}

void SkyPostVk::forget(VkHost& host) {
    for (auto& [image, made] : made_) {
        drop(made, host);
    }
    made_.clear();
}

void SkyPostVk::stop(VkHost& host) {
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    forget(host);
    for (const auto& [name, p] : programs_) {
        vkDestroyPipeline(device_, p.pipeline, nullptr);
        vkDestroyPipelineLayout(device_, p.pipeline_layout, nullptr);
        vkDestroyDescriptorSetLayout(device_, p.layout, nullptr);
    }
    programs_.clear();
    for (auto& kind : casters_) {
        for (VkPipeline& p : kind) {
            vkDestroyPipeline(device_, std::exchange(p, VK_NULL_HANDLE), nullptr);
        }
    }
    vkDestroyPipelineLayout(device_, casts_.pipeline_layout, nullptr);
    vkDestroyDescriptorSetLayout(device_, casts_.layout, nullptr);
    casts_ = {};
    for (VkRenderPass& p : maps_) {
        vkDestroyRenderPass(device_, std::exchange(p, VK_NULL_HANDLE), nullptr);
    }
    for (VkSampler& s : samplers_) {
        vkDestroySampler(device_, std::exchange(s, VK_NULL_HANDLE), nullptr);
    }
    device_ = VK_NULL_HANDLE;
}

VkImage SkyPostVk::image(GpuImage image) const {
    const auto at = made_.find(image);
    return at == made_.end() ? VK_NULL_HANDLE : at->second.image;
}
VkImageView SkyPostVk::view(GpuImage image) {
    const auto at = made_.find(image);
    return at == made_.end() ? VK_NULL_HANDLE : view_of(at->second, 0, 0, false);
}

bool SkyPostVk::make(const GpuTarget& t, VkHost& host, Made& out) {
    out.target = t;
    if (t.shape == GpuShape::Buffer) {
        VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        b.size = t.width;
        b.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        return host.make(b, gpu_image_name(t.image), out.buffer, out.memory);
    }
    VkImageCreateInfo i{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    i.flags = t.shape == GpuShape::Cube ? VkImageCreateFlags{VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT} : 0u;
    i.imageType = VK_IMAGE_TYPE_2D;
    i.format = format_of(t.format);
    i.extent = {t.width, t.height, 1};
    i.mipLevels = t.levels;
    i.arrayLayers = t.layers;
    i.samples = VK_SAMPLE_COUNT_1_BIT;
    i.tiling = VK_IMAGE_TILING_OPTIMAL;
    i.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    if (depth(t.format)) {
        i.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    } else {
        // The renderer copies from the light where it upscales nothing.
        i.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (t.format == GpuFormat::Rgb9e5 ? 0u : VkImageUsageFlags{VK_IMAGE_USAGE_STORAGE_BIT});
    }
    if (!host.make(i, gpu_image_name(t.image), out.image, out.memory)) {
        return false;
    }
    for (std::uint32_t n = 0; depth(t.format) && n < t.layers; ++n) {
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        v.image = out.image;
        v.viewType = VK_IMAGE_VIEW_TYPE_2D;
        v.format = i.format;
        v.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, n, 1};
        if (vkCreateImageView(device_, &v, nullptr, &out.slices.emplace_back()) != VK_SUCCESS) {
            return false;
        }
        VkFramebufferCreateInfo f{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        f.renderPass = maps_[t.format == GpuFormat::D16 ? 1 : 0];
        f.attachmentCount = 1;
        f.pAttachments = &out.slices.back();
        f.width = t.width, f.height = t.height, f.layers = 1;
        if (vkCreateFramebuffer(device_, &f, nullptr, &out.framebuffers.emplace_back()) != VK_SUCCESS) {
            return false;
        }
    }
    return true;
}

// `levels` 0: from `level` on. A written view is one level of a plane.
VkImageView SkyPostVk::view_of(Made& made, std::uint32_t level, std::uint32_t levels, bool write) {
    const GpuTarget& t = made.target;
    const std::uint32_t many = write ? 1 : levels == 0 ? t.levels - level : levels;
    VkImageView& view = made.views[{level, many}];
    if (view == VK_NULL_HANDLE) {
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        v.image = made.image;
        v.viewType = t.shape == GpuShape::Cube ? VK_IMAGE_VIEW_TYPE_CUBE : t.shape == GpuShape::Array ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        v.format = format_of(t.format);
        v.subresourceRange = {aspect(t.format), level, many, 0, t.layers};
        vkCreateImageView(device_, &v, nullptr, &view);
    }
    return view;
}

void SkyPostVk::change(VkCommandBuffer commands, const GpuPass& pass) {
    std::vector<VkImageMemoryBarrier> images;
    std::vector<VkBufferMemoryBarrier> buffers;
    VkPipelineStageFlags before = 0, after = 0;
    for (const GpuChange& c : pass.changes) {
        const Made& m = made_.at(c.image);
        const Use from = use_of(c.from), to = use_of(c.to);
        if (c.from == c.to && c.to != GpuState::Write) {
            continue;
        }
        before |= from.stages, after |= to.stages;
        if (m.buffer != VK_NULL_HANDLE) {
            buffers.push_back({VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, from.access, to.access, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, m.buffer, 0, VK_WHOLE_SIZE});
        } else {
            const bool every = c.level == kEveryLevel;
            images.push_back({VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, from.access, to.access, from.layout, to.layout, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, m.image,
                              {aspect(m.target.format), every ? 0 : c.level, every ? m.target.levels : 1, 0, m.target.layers}});
        }
    }
    if (after != 0) {
        vkCmdPipelineBarrier(commands, before, after, 0, 0, nullptr, static_cast<std::uint32_t>(buffers.size()), buffers.data(), static_cast<std::uint32_t>(images.size()), images.data());
    }
}

bool SkyPostVk::fill(VkCommandBuffer commands, const GpuFill& f, VkHost& host) {
    const Made& to = made_.at(f.image);
    const VkHost::Room room = host.upload(f.bytes.size(), 16);
    if (room.cpu == nullptr) {
        return false;
    }
    std::memcpy(room.cpu, f.bytes.data(), f.bytes.size());
    if (to.buffer != VK_NULL_HANDLE) {
        const VkBufferCopy c{room.offset, 0, f.bytes.size()};
        vkCmdCopyBuffer(commands, room.buffer, to.buffer, 1, &c);
        return true;
    }
    VkBufferImageCopy c{};
    c.bufferOffset = room.offset;
    c.bufferRowLength = f.row / gpu_format_bytes(to.target.format);
    c.imageSubresource = {aspect(to.target.format), f.level, f.layer, 1};
    c.imageExtent = {std::max(to.target.width >> f.level, 1u), std::max(to.target.height >> f.level, 1u), 1};
    vkCmdCopyBufferToImage(commands, room.buffer, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    return true;
}

bool SkyPostVk::compute(VkCommandBuffer commands, const GpuPass& p, VkHost& host, std::string& why) {
    const Program& program = programs_.at({p.file, p.entry});
    const VkDescriptorSet set = host.set(program.layout);
    if (set == VK_NULL_HANDLE) {
        why = std::string("no descriptor set for ") + p.file + " " + p.entry;
        return false;
    }
    // As many of either as a scene's program can have.
    std::array<VkDescriptorImageInfo, 32> images{};
    std::array<VkDescriptorBufferInfo, 32> buffers{};
    std::vector<VkWriteDescriptorSet> writes;
    std::uint32_t image_count = 0, buffer_count = 0;
    const auto put_buffer = [&](std::uint32_t at, VkDescriptorType type, const VkDescriptorBufferInfo& b) {
        buffers[buffer_count] = b;
        writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, at, 0, 1, type, nullptr, &buffers[buffer_count++], nullptr});
    };
    const auto put_image = [&](std::uint32_t at, VkDescriptorType type, const VkHost::Image& i) {
        images[image_count] = {VK_NULL_HANDLE, i.view, i.layout};
        writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, at, 0, 1, type, &images[image_count++], nullptr, nullptr});
    };
    for (const GpuBind& b : p.binds) {
        const bool write = b.use == GpuUse::Write;
        const std::uint32_t at = (write ? kWrites : 0) + b.number;
        const auto own = made_.find(b.image);
        if (b.use == GpuUse::Sampler) {
            continue;  // the layout's own
        }
        if (b.use == GpuUse::Constants) {
            put_buffer(kConstants + b.number, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {constants_.buffer, constants_.offset + b.at, b.bytes});
        } else if (own != made_.end() && own->second.buffer != VK_NULL_HANDLE) {
            put_buffer(at, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {own->second.buffer, 0, VK_WHOLE_SIZE});
        } else {
            put_image(at, write ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                      own != made_.end() ? VkHost::Image{view_of(own->second, b.level, b.levels, write), write ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
                                         : host.image(b.image));
        }
    }
    std::array<VkDescriptorSet, 2> sets{set, VK_NULL_HANDLE};
    if (p.scene) {
        const VkHost::Scene scene = host.scene();
        put_buffer(kConstants, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, scene.frame);
        put_buffer(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, scene.items);
        for (std::uint32_t n = 0; n < scene.meshes.size(); ++n) {
            put_buffer(21 + n, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, scene.meshes[n].buffer != VK_NULL_HANDLE ? scene.meshes[n] : scene.items);
        }
        sets[1] = scene.textures;
    }
    vkUpdateDescriptorSets(device_, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline_layout, 0, p.scene ? 2 : 1, sets.data(), 0, nullptr);
    vkCmdDispatch(commands, p.groups[0], p.groups[1], p.groups[2]);
    return true;
}

bool SkyPostVk::begin(const GpuPlan& plan, VkHost& host, std::string& why) {
    plan_ = nullptr;
    for (auto at = made_.begin(); at != made_.end();) {
        const bool stays = std::find(plan.targets.begin(), plan.targets.end(), at->second.target) != plan.targets.end() &&
                           std::find(plan.fresh.begin(), plan.fresh.end(), at->first) == plan.fresh.end();
        if (!stays) {
            drop(at->second, host);
        }
        at = stays ? std::next(at) : made_.erase(at);
    }
    for (const GpuTarget& t : plan.targets) {
        if (!made_.contains(t.image) && !make(t, host, made_[t.image])) {
            why = std::string("no memory for the ") + gpu_image_name(t.image);
            drop(made_[t.image], host);
            made_.erase(t.image);
            return false;
        }
    }
    constants_ = host.upload(plan.constants.size(), 256);
    if (constants_.cpu == nullptr) {
        why = "no memory for the passes' constants";
        return false;
    }
    std::memcpy(constants_.cpu, plan.constants.data(), plan.constants.size());
    plan_ = &plan;
    at_ = 0;
    cast_[0] = cast_[1] = VK_NULL_HANDLE;
    return true;
}

bool SkyPostVk::next(VkCommandBuffer commands, VkHost& host, const GpuPass*& step, std::string& why) {
    step = nullptr;
    if (plan_ == nullptr) {
        why = "no list was begun";
        return false;
    }
    const GpuPlan& plan = *plan_;
    while (at_ < plan.passes.size()) {
        const GpuPass& p = plan.passes[at_++];
        change(commands, p);
        if (p.work == GpuWork::Renderer) {
            step = &p;
            return true;
        }
        host.mark(commands, p.part, false);
        switch (p.work) {
            case GpuWork::Fill:
                if (!fill(commands, plan.fills[p.index], host)) {
                    why = std::string("no memory to fill the ") + gpu_image_name(p.image);
                    return false;
                }
                break;
            case GpuWork::Clear: vkCmdFillBuffer(commands, made_.at(p.image).buffer, 0, VK_WHOLE_SIZE, 0); break;
            case GpuWork::SunMap:
            case GpuWork::LampFace: {
                const bool sun = p.work == GpuWork::SunMap;
                const Made& m = made_.at(p.image);
                std::uint32_t x = 0, y = 0, side = m.target.width;
                if (!sun) {
                    const LampDraw& d = plan.enhanced.faces[p.index];
                    x = d.x, y = d.y, side = d.side;
                }
                VkRenderPassBeginInfo b{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
                b.renderPass = maps_[m.target.format == GpuFormat::D16 ? 1 : 0];
                b.framebuffer = m.framebuffers[sun ? plan.enhanced.sun[p.index].map : 0];
                b.renderArea = {{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)}, {side, side}};
                vkCmdBeginRenderPass(commands, &b, VK_SUBPASS_CONTENTS_INLINE);
                VkClearAttachment clear{VK_IMAGE_ASPECT_DEPTH_BIT, 0, {}};
                clear.clearValue.depthStencil = {1.0f, 0};
                const VkClearRect square{b.renderArea, 0, 1};
                vkCmdClearAttachments(commands, 1, &clear, 1, &square);
                // Up is up, as the rows have it: the viewport is turned over.
                const VkViewport port{static_cast<float>(x), static_cast<float>(y + side), static_cast<float>(side), -static_cast<float>(side), 0.0f, 1.0f};
                vkCmdSetViewport(commands, 0, 1, &port);
                vkCmdSetScissor(commands, 0, 1, &b.renderArea);
                const bool drawn = shadows(commands, sun ? plan.enhanced.sun[p.index].clip : plan.enhanced.faces[p.index].clip, m.target.format, host);
                vkCmdEndRenderPass(commands);
                if (!drawn) {
                    why = "no descriptor set for the casters";
                    return false;
                }
                break;
            }
            case GpuWork::Renderer: break;
            case GpuWork::Compute:
                if (!compute(commands, p, host, why)) {
                    return false;
                }
                break;
        }
        host.mark(commands, p.part, true);
    }
    plan_ = nullptr;
    return true;
}

}  // namespace galaxy::pbr
