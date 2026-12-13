// SPDX-License-Identifier: GPL-3.0-only
// The tracer on Vulkan (rt_backend.h): VK_KHR_acceleration_structure in pages, VK_KHR_ray_query in compute shaders.
#include "galaxy/render/rt/rt_backend.h"

#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/vk/vk_context.h"

#include "barriers_vk.h"

#include <vk_mem_alloc.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>

namespace galaxy::render::rt {

bool shaders_load(gpu::Device* device) {
    const RtShaderBytes probe = rt_shader(RtShader::Probe);
    if (device == nullptr || probe.size == 0u) {
        std::fprintf(stderr, "[rt] shaders: none in this build\n");
        return false;
    }
    // rt_probe.hlsl as compile_rt_shaders.py places its registers: the scene (t0) at binding 0, its output (u0) at 200,
    // its constants (b0) at 300, all of set 0.
    const VkDescriptorSetLayoutBinding bindings[3] = {
        {0u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {200u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {300u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
    };
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = 3u;
    set_info.pBindings = bindings;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule module = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    bool ok = vkCreateDescriptorSetLayout(device, &set_info, nullptr, &set_layout) == VK_SUCCESS;
    if (ok) {
        VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout_info.setLayoutCount = 1u;
        layout_info.pSetLayouts = &set_layout;
        ok = vkCreatePipelineLayout(device, &layout_info, nullptr, &layout) == VK_SUCCESS;
    }
    if (ok) {
        VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        module_info.codeSize = probe.size;
        module_info.pCode = static_cast<const std::uint32_t*>(probe.data);
        ok = vkCreateShaderModule(device, &module_info, nullptr, &module) == VK_SUCCESS;
    }
    if (ok) {
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = module;
        info.stage.pName = "main";
        info.layout = layout;
        ok = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1u, &info, nullptr, &pipeline) == VK_SUCCESS;
    }
    if (pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, pipeline, nullptr);
    }
    if (module != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, module, nullptr);
    }
    if (layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, layout, nullptr);
    }
    if (set_layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
    }
    std::fprintf(stderr, ok ? "[rt] shaders: loaded (vulkan, %zu bytes)\n" : "[rt] shaders: the driver refused the measuring pipeline (%zu bytes)\n",
                 probe.size);
    return ok;
}

struct Backend::State {
    struct Page {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        std::uint64_t bytes = 0u;
        std::uint64_t address = 0u;
    };
    VkDevice device = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    std::vector<Page> pages;
    // Compacted sizes: a pool of queries per frame slot, reset at the slot's first ask of a frame.
    VkQueryPool queries[kFramesInFlight]{};
    unsigned frame_slot = 0u;
    bool asked = false;
    // The frame's first begin has joined the last frame's tracer work: cleared by frame().
    bool joined = true;

    // Passes: one set layout for every pass (rt_bindings.hlsli as compile_rt_shaders.py places the registers: t at its
    // number, u at 200, b at 300), a pipeline a shader made at its first dispatch.
    // A frame slot's passes take their sets from that slot's pools, reset when the slot comes round; a frame that
    // fills them adds one.
    std::vector<VkDescriptorPool> pools[kFramesInFlight];
    std::size_t pool_at[kFramesInFlight]{};  // each slot's first pool that may still have room
    [[nodiscard]] VkDescriptorSet allocate_set();
    std::vector<std::shared_ptr<vk::Texture>> images;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSetLayoutBinding> slots;  // the set's bindings a pass writes (every one but the fixed sampler)
    VkPipelineLayout layout = VK_NULL_HANDLE;  // over the passes' set and the renderer's image set (use_images_layout)
    VkSampler sampler = VK_NULL_HANDLE;        // s0
    VkDescriptorSet texture_set = VK_NULL_HANDLE;  // the renderer's textures, set 1
    VkDescriptorSetLayout images_layout = VK_NULL_HANDLE;
    VkPipeline pipelines[static_cast<unsigned>(RtShader::Count)]{};
    bool refused[static_cast<unsigned>(RtShader::Count)]{};
    [[nodiscard]] bool make_pipeline(unsigned index);  // false: refused (remembered), or no layout yet
    // Every pass's but the reference's; false: one refused. `behind`: begun on threads of their own (maker), true.
    [[nodiscard]] bool make_pipelines(bool behind = false);
    // The passes' pipeline layout over `images` (the renderer's image set layout) and every pass's pipeline with it;
    // false when the layout or a pass is refused. `failed`: so it was after the start (Backend::failed). `behind`: the
    // start's, its pipelines made on threads of their own (Backend::poll).
    [[nodiscard]] bool use_images_layout(VkDescriptorSetLayout images, bool behind = false);
    bool failed = false;
    bool counted = false;  // the start's pipelines all made (Backend::clear_ready)
    bool running = false;  // all but the clear layer's made (or all), note_backend_started called for it (rt_active.h)
    VkDescriptorSetLayout seen_layout = VK_NULL_HANDLE;  // the renderer's image set layout at the last begin
    RtMaking maker;
    std::chrono::steady_clock::time_point making_since{};
    unsigned making_count = 0u, making_later = 0u;
    // Counters: the GPU adds to `counters`; a frame slot's copy is read a frame later.
    VkBuffer counters = VK_NULL_HANDLE;
    VmaAllocation counters_allocation = nullptr;
    std::shared_ptr<vk::Buffer> counters_read[kFramesInFlight];
    bool counters_bound = false;
    unsigned counter_words = kCounters;  // filled and copied: kCounterWords while the occluder bins count
    // The timed stretch (time_mark): two timestamps a frame slot (none: no measure).
    VkQueryPool times = VK_NULL_HANDLE;
    bool timed[kFramesInFlight][kTimedStretches]{};
    // Buffers passes write and builds read. `address` is a multiple of kRangeAlign (a micromap's input), `offset` where
    // it lies in the buffer (a pass binds the buffer from there).
    struct OwnBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        std::uint64_t bytes = 0u;
        std::uint64_t address = 0u;
        std::uint64_t offset = 0u;
        bool for_builds = false;
    };
    std::vector<OwnBuffer> buffers;
    // The upload copies of make_filled_buffer, each held until the frame that recorded its copy has finished (the frames
    // counted by Backend::frame).
    std::vector<std::pair<std::uint64_t, std::shared_ptr<vk::Buffer>>> uploads;
    std::uint64_t frames = 0u;
    // Opacity micromaps: the device builds them (the extension's feature and synchronization2).
    bool micromaps = false;
    // What passes wrote and read since the last barrier between passes (or the frame's join), from their PassBinds: a
    // pass waits only for an earlier one it shares an image or a buffer with, or for the counters' copy (Direct3D 12's
    // transitions and UAV barriers order the same pairs). An image's marks: kWritten, kRead, kCopied (image_to_copy).
    std::vector<std::uint8_t> marks;
    std::vector<std::uint32_t> buffers_written;  // u9, u10, u11
    std::vector<void*> textures_written;         // u7, the renderer's image
    bool counters_copied = false;  // end_counters' copy read them: the next pass that adds waits for it
    [[nodiscard]] VkPipelineStageFlags2 waits_for(const PassBinds& binds) const;  // the stages to wait for; 0: none
    void touched(const PassBinds& binds);
    void forget(bool copies) noexcept;  // after a barrier; `copies`: it waited for the copies too

    [[nodiscard]] bool make_passes();
    [[nodiscard]] std::uint64_t own_address(const TriangleInput& input) const {
        return input.own_buffer < buffers.size() ? buffers[input.own_buffer].address : 0u;
    }
    [[nodiscard]] std::uint64_t micromap_indices(const TriangleInput& input) const {
        return input.micromap_buffer < buffers.size() && buffers[input.micromap_buffer].buffer != VK_NULL_HANDLE
                   ? buffers[input.micromap_buffer].address + input.micromap_indices
                   : 0u;
    }
};

namespace {

constexpr std::uint32_t kMeshBinding = 1u + kPassBuffers + kPassTextures + kPassReads;
constexpr std::uint32_t kSamplerBinding = 100u;  // s0 (the shaders' samplers are shifted by 100)
constexpr std::uint32_t kImageBinding = 200u, kCountersBinding = 200u + kPassWrites, kWriteBufferBinding = kCountersBinding + 1u,
                        kConstantsBinding = 300u, kPassConstantsBinding = 301u;
// The SHaRC cache (rt_bindings.hlsli): t30 and t31 keep their numbers, u10 and u11 sit at 200 + 10 and 200 + 11.
constexpr std::uint32_t kSharcBindings[4] = {kSharcHashReadRegister, kSharcDataReadRegister, 200u + kSharcHashWriteRegister,
                                             200u + kSharcDataWriteRegister};
static_assert(kSharcBindings[2] > kWriteBufferBinding && kSharcBindings[3] < kConstantsBinding, "u10 and u11 follow u9 below b0's 300");
constexpr VkDeviceSize kCountersBytes = VkDeviceSize{kCounterWords} * 4u;  // the occluder bins after the counters

constexpr VkFormat format_of(ImageFormat format) noexcept {
    switch (format) {
    case ImageFormat::Rgba8: return VK_FORMAT_R8G8B8A8_UNORM;
    case ImageFormat::Rgba16f: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case ImageFormat::Rg16f: return VK_FORMAT_R16G16_SFLOAT;
    case ImageFormat::R16f: return VK_FORMAT_R16_SFLOAT;
    case ImageFormat::R8: return VK_FORMAT_R8_UNORM;
    case ImageFormat::Rgb10a2: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case ImageFormat::Rgba32ui: return VK_FORMAT_R32G32B32A32_UINT;
    case ImageFormat::Rgba32f: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case ImageFormat::Rg32ui: return VK_FORMAT_R32G32_UINT;
    case ImageFormat::R32ui: return VK_FORMAT_R32_UINT;
    }
    return VK_FORMAT_UNDEFINED;
}

constexpr ImageFormat kImageFormats[] = {ImageFormat::Rgba8, ImageFormat::Rgba16f, ImageFormat::Rg16f,   ImageFormat::R16f,
                                         ImageFormat::R8,    ImageFormat::Rgb10a2, ImageFormat::Rgba32f, ImageFormat::Rgba32ui,
                                         ImageFormat::Rg32ui, ImageFormat::R32ui};
static_assert(std::size(kImageFormats) == static_cast<std::size_t>(ImageFormat::R32ui) + 1u, "every ImageFormat once");

constexpr std::uint8_t kWritten = 1u, kRead = 2u, kCopied = 4u;

constexpr std::uint64_t align_up(std::uint64_t value) noexcept { return (value + kRangeAlign - 1u) & ~(kRangeAlign - 1u); }

}  // namespace

VkPipelineStageFlags2 Backend::State::waits_for(const PassBinds& binds) const {
    const auto mark = [&](std::uint32_t image) -> std::uint8_t { return image < marks.size() ? marks[image] : std::uint8_t{0u}; };
    // The counters are no hazard between passes: each only adds to them (atomics, whole on their own) and none reads
    // them, so two passes that count run side by side; only end_counters' copy, which reads them, is waited for.
    bool shared = false;
    bool copied = binds.counters && counters_copied;
    for (const std::uint32_t read : binds.reads) {
        shared = shared || (mark(read) & kWritten) != 0u;
    }
    for (const std::uint32_t write : binds.writes) {
        shared = shared || (mark(write) & (kWritten | kRead)) != 0u;
        copied = copied || (mark(write) & kCopied) != 0u;  // a copy read it: the write waits for the copy
    }
    if (binds.write_buffer != kNoBuffer) {
        shared = shared || std::find(buffers_written.begin(), buffers_written.end(), binds.write_buffer) != buffers_written.end();
    }
    // The SHaRC cache: a pass that reads or writes a cell buffer an earlier pass wrote waits for it.
    for (const std::uint32_t cache : {binds.sharc_hash_read, binds.sharc_data_read, binds.sharc_hash_write, binds.sharc_data_write}) {
        shared = shared || (cache != kNoBuffer && std::find(buffers_written.begin(), buffers_written.end(), cache) != buffers_written.end());
    }
    if (binds.write_texture.texture != nullptr) {
        shared = shared ||
                 std::find(textures_written.begin(), textures_written.end(), binds.write_texture.texture) != textures_written.end();
    }
    return shared || copied ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | (copied ? VK_PIPELINE_STAGE_2_COPY_BIT : VkPipelineStageFlags2{0u})
                            : VkPipelineStageFlags2{0u};
}

void Backend::State::touched(const PassBinds& binds) {
    const auto mark = [&](std::uint32_t image, std::uint8_t bit) {
        if (image < images.size()) {
            if (marks.size() < images.size()) {
                marks.resize(images.size(), 0u);
            }
            marks[image] = static_cast<std::uint8_t>(marks[image] | bit);
        }
    };
    for (const std::uint32_t read : binds.reads) {
        mark(read, kRead);
    }
    for (const std::uint32_t write : binds.writes) {
        mark(write, kWritten);
    }
    if (binds.write_buffer != kNoBuffer) {
        buffers_written.push_back(binds.write_buffer);
    }
    for (const std::uint32_t cache : {binds.sharc_hash_write, binds.sharc_data_write}) {
        if (cache != kNoBuffer) {
            buffers_written.push_back(cache);
        }
    }
    if (binds.write_texture.texture != nullptr) {
        textures_written.push_back(binds.write_texture.texture);
    }
}

void Backend::State::forget(bool copies) noexcept {
    for (std::uint8_t& mark : marks) {
        mark = copies ? std::uint8_t{0u} : static_cast<std::uint8_t>(mark & kCopied);
    }
    buffers_written.clear();
    textures_written.clear();
    counters_copied = counters_copied && !copies;
}

VkDescriptorSet Backend::State::allocate_set() {
    constexpr std::uint32_t kSets = 256u;
    std::vector<VkDescriptorPool>& slot_pools = pools[frame_slot];
    std::size_t& at = pool_at[frame_slot];
    for (unsigned tries = 0; tries < 64u; ++tries, ++at) {
        if (at == slot_pools.size()) {
            const VkDescriptorPoolSize sizes[] = {
                {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kSets},
                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSets * (kPassBuffers + 2u + kPassMeshBuffers + 4u)},
                {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSets * (kPassTextures + kPassReads)},
                {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSets * kPassWrites},
                {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSets * 2u},
                {VK_DESCRIPTOR_TYPE_SAMPLER, kSets},
            };
            VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            info.maxSets = kSets;
            info.poolSizeCount = static_cast<std::uint32_t>(std::size(sizes));
            info.pPoolSizes = sizes;
            VkDescriptorPool pool = VK_NULL_HANDLE;
            if (vkCreateDescriptorPool(device, &info, nullptr, &pool) != VK_SUCCESS) {
                return VK_NULL_HANDLE;
            }
            slot_pools.push_back(pool);
        }
        VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        info.descriptorPool = slot_pools[at];
        info.descriptorSetCount = 1u;
        info.pSetLayouts = &set_layout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(device, &info, &set) == VK_SUCCESS) {
            return set;
        }
    }
    return VK_NULL_HANDLE;
}

bool Backend::State::make_passes() {
    VkDescriptorSetLayoutBinding bindings[1u + kPassBuffers + kPassTextures + kPassReads + kPassWrites + 5u + kPassMeshBuffers + 4u]{};
    std::uint32_t count = 0u;
    bindings[count++] = {0u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    for (std::uint32_t i = 0; i < kPassBuffers; ++i) {
        bindings[count++] = {1u + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    for (std::uint32_t i = 0; i < kPassTextures + kPassReads; ++i) {
        bindings[count++] = {1u + kPassBuffers + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    for (std::uint32_t i = 0; i < kPassWrites; ++i) {
        bindings[count++] = {kImageBinding + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    bindings[count++] = {kCountersBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    bindings[count++] = {kWriteBufferBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    bindings[count++] = {kConstantsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    bindings[count++] = {kPassConstantsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    // s0: one sampler for the renderer's textures (linear, repeating), fixed in the layout.
    VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.maxLod = VK_LOD_CLAMP_NONE;
    if (vkCreateSampler(device, &sampler_info, nullptr, &sampler) != VK_SUCCESS) {
        return false;
    }
    bindings[count++] = {kSamplerBinding, VK_DESCRIPTOR_TYPE_SAMPLER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, &sampler};
    for (std::uint32_t i = 0; i < kPassMeshBuffers; ++i) {  // t21 up: the mesh memory
        bindings[count++] = {kMeshBinding + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    for (const std::uint32_t binding : kSharcBindings) {  // t30, t31, u10, u11: the SHaRC cache
        bindings[count++] = {binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = count;
    set_info.pBindings = bindings;
    // A pass binds only what it has (an image not made yet: the second layer's body before glass is seen, a filter
    // step's pictures it does not read; the mesh arenas the frame does not use): dispatch writes a null descriptor in
    // each slot it leaves empty, as Direct3D 12's null views. Every binding partially bound as well; the device has it
    // with bindless (the tracer needs it).
    VkDescriptorBindingFlags flags[std::size(bindings)]{};
    VkDescriptorSetLayoutBindingFlagsCreateInfo binding_flags{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    if (vk::Context::get().bindless()) {
        for (std::uint32_t i = 0; i < count; ++i) {
            flags[i] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
        }
        binding_flags.bindingCount = count;
        binding_flags.pBindingFlags = flags;
        set_info.pNext = &binding_flags;
    }
    if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &set_layout) != VK_SUCCESS) {
        return false;
    }
    slots.clear();
    for (std::uint32_t i = 0; i < count; ++i) {
        if (bindings[i].descriptorType != VK_DESCRIPTOR_TYPE_SAMPLER) {
            slots.push_back(bindings[i]);
        }
    }
    // The pipeline layout waits for the renderer's image set's layout (begin's `descriptors`): the passes' set is
    // set 0, the renderer's textures set 1.
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = kCountersBytes;
    buffer_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo alloc_info{};
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateBuffer(vk::Context::get().allocator(), &buffer_info, &alloc_info, &counters, &counters_allocation, nullptr) != VK_SUCCESS) {
        counters = VK_NULL_HANDLE;
        return false;
    }
    for (std::shared_ptr<vk::Buffer>& read : counters_read) {
        read = vk::Context::get().create_readback_buffer(kCountersBytes, "Nebula RT Counters Read");
        if (read == nullptr || read->mapped == nullptr) {
            return false;
        }
        std::memset(read->mapped, 0, kCountersBytes);
    }
    return true;
}

namespace {

// The device address of a place in one of the renderer's buffers (made with the address usage while ray tracing is on).
std::uint64_t device_address(VkDevice device, gpu::Address address) {
    const vk::Context::BufferOffset at = vk::Context::get().resolve(address);
    if (at.buffer == VK_NULL_HANDLE) {
        return 0u;
    }
    VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    info.buffer = at.buffer;
    return vkGetBufferDeviceAddress(device, &info) + at.offset;
}

// `own`: the address of the tracer's buffer the input names, or 0. With a micromap, `omm` and `usage` (the caller's,
// alive while the geometry is) carry it, its indices at `omm_indices`.
VkAccelerationStructureGeometryKHR geometry_of(VkDevice device, const TriangleInput& input, std::uint64_t own,
                                               VkAccelerationStructureTrianglesOpacityMicromapEXT& omm, VkMicromapUsageEXT& usage,
                                               std::uint64_t omm_indices) {
    VkAccelerationStructureGeometryKHR g{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    // Opaque here; an instance whose material tests alpha says so itself.
    g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    g.geometry.triangles = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
    g.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    g.geometry.triangles.vertexData.deviceAddress = own != 0u ? own + input.positions : device_address(device, input.positions);
    g.geometry.triangles.vertexStride = input.position_stride;
    g.geometry.triangles.maxVertex = input.vertex_count != 0u ? input.vertex_count - 1u : 0u;
    g.geometry.triangles.indexType = input.indices == 0u ? VK_INDEX_TYPE_NONE_KHR : input.index_bytes == 2u ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    if (input.indices != 0u) {
        g.geometry.triangles.indexData.deviceAddress = device_address(device, input.indices);
    }
    if (input.micromap != 0u && omm_indices != 0u) {
        // Its micromap decides where a triangle is opaque, transparent or asks (the geometry's opaque flag stands where an
        // instance turns micromaps off).
        usage = {input.triangles(), input.micromap_level, VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT};
        omm = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT};
        omm.indexType = VK_INDEX_TYPE_UINT32;
        omm.indexBuffer.deviceAddress = omm_indices;
        omm.indexStride = 4u;
        omm.usageCountsCount = 1u;
        omm.pUsageCounts = &usage;
        omm.micromap = reinterpret_cast<VkMicromapEXT>(input.micromap);
        g.geometry.triangles.pNext = &omm;
    }
    return g;
}

VkMicromapBuildInfoEXT micromap_info(const VkMicromapUsageEXT& usage) {
    VkMicromapBuildInfoEXT info{VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT};
    info.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
    info.flags = VK_BUILD_MICROMAP_PREFER_FAST_TRACE_BIT_EXT;
    info.mode = VK_BUILD_MICROMAP_MODE_BUILD_EXT;
    info.usageCountsCount = 1u;
    info.pUsageCounts = &usage;
    info.triangleArrayStride = 8u;
    return info;
}

// (A structure over a micromap also lets its instances turn the micromap off: Scene's kInstanceNoMicromaps.)
VkBuildAccelerationStructureFlagsKHR flags_of(BuildKind kind) {
    return kind == BuildKind::Static
               ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR
               : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
}

}  // namespace

Backend::Backend() = default;

Backend::~Backend() { stop(); }

bool Backend::started() const noexcept { return state_ != nullptr; }

bool Backend::failed() const noexcept { return state_ != nullptr && (state_->failed || state_->maker.result() < 0); }

bool Backend::poll() noexcept {
    if (state_ == nullptr || state_->counted || state_->running) {
        return state_ != nullptr;
    }
    if (state_->maker.result() > 0) {
        return clear_ready();  // every one made
    }
    if (!state_->maker.core_made()) {
        return false;  // still making, or refused (failed)
    }
    // Every pass but the clear layer's made (RtMaking::core_made): the tracer runs, the clear layer the raster's until
    // clear_ready finds its passes made too (a cold driver cache: transmit's compile some 20 s, RTQA-051).
    std::fprintf(stderr, "[rt] passes: the start's made in %.1f ms but the clear layer's: the tracer runs, water, glass and crystals "
                 "the raster's until they are made\n",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state_->making_since).count());
    state_->running = true;
    note_backend_started();
    return true;
}

bool Backend::clear_ready() noexcept {
    if (state_ == nullptr || state_->counted) {
        return state_ != nullptr;
    }
    if (state_->maker.result() <= 0) {
        return false;  // still making, or refused (failed)
    }
    state_->maker.wait();
    std::fprintf(stderr, "[rt] passes: %u pipelines made after the start in %.1f ms, %u at their first use\n", state_->making_count,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state_->making_since).count(),
                 state_->making_later);
    state_->counted = true;
    if (!state_->running) {
        note_backend_started();
    }
    state_->running = true;
    return true;
}

void Backend::wait() noexcept {
    if (state_ != nullptr) {
        state_->maker.wait();
    }
}

bool Backend::State::make_pipeline(unsigned index) {
    if (refused[index] || layout == VK_NULL_HANDLE) {
        return false;  // no layout yet is no refusal: the passes are made with it (make_pipelines)
    }
    const RtShaderBytes code = rt_shader(static_cast<RtShader>(index));
    VkShaderModule module = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = code.size;
    module_info.pCode = static_cast<const std::uint32_t*>(code.data);
    bool made = code.size != 0u && vkCreateShaderModule(device, &module_info, nullptr, &module) == VK_SUCCESS;
    if (made) {
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = module;
        info.stage.pName = "main";
        info.layout = layout;
        // With the renderer's pipeline cache (written to its file): a later start, or ray tracing turned on again, loads
        // the pass from it instead of compiling it, whatever the driver's own disk cache holds.
        const auto began = std::chrono::steady_clock::now();
        made = vkCreateComputePipelines(device, vk::shared_pipeline_cache(), 1u, &info, nullptr, &pipelines[index]) ==
               VK_SUCCESS;
        vkDestroyShaderModule(device, module, nullptr);
        if (made) {
            rt_note_slow_pass(index, began);
        }
    }
    if (!made) {
        pipelines[index] = VK_NULL_HANDLE;
        refused[index] = true;
        std::fprintf(stderr, "[rt] pass %u: the driver refused its pipeline\n", index);
    }
    return made;
}

// Every pass's pipeline, made with the passes' layout (a pass's first use in a frame never waits on the driver's
// compile): at the start, and again only should the renderer's image set layout change (begin). The reference's
// (rt_shader_made_on_first_use) are made at their first dispatch instead. False at the first pass refused.
bool Backend::State::make_pipelines(bool behind) {
    const auto making = std::chrono::steady_clock::now();
    unsigned later = 0u;
    std::vector<unsigned> passes;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        if (index == static_cast<unsigned>(RtShader::Omm) && !micromaps) {
            continue;
        }
        if (index == static_cast<unsigned>(RtShader::Probe)) {
            continue;  // shaders_load's own layout (its u0 a buffer, not the passes' image): never a pass
        }
        if (rt_shader_made_on_first_use(static_cast<RtShader>(index))) {
            ++later;
            continue;
        }
        if (pipelines[index] == VK_NULL_HANDLE) {
            passes.push_back(index);
        }
    }
    // Side by side (rt_make_each): each pass's module and pipeline its own; the start's on threads of their own.
    const auto made = static_cast<unsigned>(passes.size());
    if (behind) {
        making_since = making;
        making_count = made;
        making_later = later;
        maker.begin(std::move(passes), [this](unsigned index) { return make_pipeline(index); });
        return true;
    }
    if (!rt_make_each(passes, [this](unsigned index) { return make_pipeline(index); })) {
        return false;  // (make_pipeline named the pass)
    }
    std::fprintf(stderr, "[rt] passes: %u pipelines made in %.1f ms, %u at their first use\n", made,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - making).count(), later);
    return true;
}

bool Backend::State::use_images_layout(VkDescriptorSetLayout images, bool behind) {
    // The pipelines and the layout made with an earlier image set layout go (after the GPU's use of them).
    for (VkPipeline& pipeline : pipelines) {
        if (pipeline != VK_NULL_HANDLE) {
            const VkPipeline old = pipeline;
            vk::Context::get().defer([device = device, old] { vkDestroyPipeline(device, old, nullptr); });
            pipeline = VK_NULL_HANDLE;
        }
    }
    if (layout != VK_NULL_HANDLE) {
        const VkPipelineLayout old = layout;
        vk::Context::get().defer([device = device, old] { vkDestroyPipelineLayout(device, old, nullptr); });
        layout = VK_NULL_HANDLE;
    }
    images_layout = images;
    // A refusal was the driver's over the old layout: each pass is asked again with this one.
    std::fill(std::begin(refused), std::end(refused), false);
    const VkDescriptorSetLayout sets[2] = {set_layout, images};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 2u;
    layout_info.pSetLayouts = sets;
    if (vkCreatePipelineLayout(device, &layout_info, nullptr, &layout) != VK_SUCCESS) {
        layout = VK_NULL_HANDLE;
        std::fprintf(stderr, "[rt] the driver refused the passes' pipeline layout\n");
        return false;
    }
    return make_pipelines(behind);
}

bool Backend::start(gpu::Device* device, void* texture_layout) {
    stop();
    if (!rt_start_allowed("vulkan")) {
        return false;  // the setting is off or the device cannot trace: nothing is made
    }
    const vk::Context& context = vk::Context::get();
    if (device == nullptr || !galaxy::render::rt_caps().enabled) {
        return false;
    }
    if (texture_layout == nullptr) {
        std::fprintf(stderr, "[rt] the renderer has no image array for the passes to read\n");
        return false;
    }
    // (Build scratch: every device aligns it to 256 bytes at most, kRangeAlign; pages start at a multiple of it.)
    // The passes' set (make_passes) beside the texture array: more storage buffers and images in a stage than every Vulkan
    // device must take (4 of each), as a phone's may not. (Its 16 sampled images, 2 uniform buffers and 2 sets are within
    // every device's.)
    const VkPhysicalDeviceLimits& device_limits = context.properties().limits;
    // The pass's buffers, the counters and the written buffer, the mesh arenas and rows, and the SHaRC cache's four
    // (kSharcBindings; the pool counts them alike): without the four a device short of them passed the check and failed
    // at the first set (C10).
    constexpr std::uint32_t kStorageBuffers = kPassBuffers + 2u + kPassMeshBuffers + 4u;
    // Work groups: rt_omm.hlsl [numthreads(256, 1, 1)] and rt_sun_tiles.hlsl [numthreads(16, 16, 1)] are above the
    // minimum every Vulkan device must take (128 invocations, 128 across); a change there changes these.
    if (device_limits.maxComputeWorkGroupInvocations < 256u || device_limits.maxComputeWorkGroupSize[0] < 256u ||
        device_limits.maxComputeWorkGroupSize[1] < 16u) {
        std::fprintf(stderr, "[rt] the device's compute work groups are smaller than the passes' (%u invocations, %u x %u)\n",
                     device_limits.maxComputeWorkGroupInvocations, device_limits.maxComputeWorkGroupSize[0],
                     device_limits.maxComputeWorkGroupSize[1]);
        return false;
    }
    if (device_limits.maxPerStageDescriptorStorageBuffers < kStorageBuffers || device_limits.maxPerStageDescriptorStorageImages < kPassWrites) {
        std::fprintf(stderr, "[rt] a pass binds more than the device takes in a stage (storage buffers %u, storage images %u)\n",
                     device_limits.maxPerStageDescriptorStorageBuffers, device_limits.maxPerStageDescriptorStorageImages);
        return false;
    }
    // Every image of the tracer's is written and sampled by passes: a device that cannot store one of its formats (only
    // some are a requirement of every Vulkan device) does not start, rather than give up image by image.
    for (const ImageFormat format : kImageFormats) {
        VkFormatProperties formats{};
        vkGetPhysicalDeviceFormatProperties(context.physical_device(), format_of(format), &formats);
        constexpr VkFormatFeatureFlags kNeeded = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((formats.optimalTilingFeatures & kNeeded) != kNeeded) {
            std::fprintf(stderr, "[rt] the device cannot write and sample format %d in a pass\n", static_cast<int>(format_of(format)));
            return false;
        }
    }
    // What the passes' SPIR-V declares beyond what the device was made with for rt_caps().enabled (the renderer's record; RayQueryKHR: rayQuery;
    // RuntimeDescriptorArray and SampledImageArrayNonUniformIndexing over the texture table: runtimeDescriptorArray and
    // shaderSampledImageArrayNonUniformIndexing; ShaderNonUniform, ImageQuery, StorageImageExtendedFormats: core): the
    // wave operations in compute (GroupNonUniform, -Ballot, -Arithmetic: the subgroup properties' operations and stages),
    // and writes to an image whose format the renderer chooses (the view's and the signal's: StorageImageWriteWithoutFormat).
    VkPhysicalDeviceSubgroupProperties subgroups{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 properties2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties2.pNext = &subgroups;
    vkGetPhysicalDeviceProperties2(context.physical_device(), &properties2);
    VkPhysicalDeviceFeatures features{};
    vkGetPhysicalDeviceFeatures(context.physical_device(), &features);
    constexpr VkSubgroupFeatureFlags kWaves = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT;
    if ((subgroups.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) == 0u || (subgroups.supportedOperations & kWaves) != kWaves ||
        features.shaderStorageImageWriteWithoutFormat != VK_TRUE) {
        std::fprintf(stderr, "[rt] the device lacks what the passes' shaders use (wave stages %#x, wave operations %#x, image writes "
                             "without a format %u)\n",
                     static_cast<unsigned>(subgroups.supportedStages), static_cast<unsigned>(subgroups.supportedOperations),
                     static_cast<unsigned>(features.shaderStorageImageWriteWithoutFormat));
        return false;
    }
    auto state = new State{};
    state->device = device;
    for (VkQueryPool& pool : state->queries) {
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
        info.queryCount = kSizeSlots;
        if (vkCreateQueryPool(device, &info, nullptr, &pool) != VK_SUCCESS) {
            pool = VK_NULL_HANDLE;
            state_ = state;
            stop();
            return false;
        }
    }
    state_ = state;
    if (!state->make_passes()) {
        stop();
        return false;
    }
    state->micromaps = galaxy::render::rt_caps().micromaps && context.pipeline_barrier2() != nullptr && vkCreateMicromapEXT != nullptr &&
                       vkCmdBuildMicromapsEXT != nullptr && vkGetMicromapBuildSizesEXT != nullptr;
    if (context.properties().limits.timestampComputeAndGraphics == VK_TRUE) {
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = 2u * kTimedStretches * kFramesInFlight;
        if (vkCreateQueryPool(state->device, &info, nullptr, &state->times) != VK_SUCCESS) {
            state->times = VK_NULL_HANDLE;
        }
    }
    // Every pass now, the micromaps' opt-in settled: a pass the driver refuses leaves no tracer to run.
    if (!state->use_images_layout(static_cast<VkDescriptorSetLayout>(texture_layout), true)) {
        stop();
        return false;
    }
    return true;  // counted when poll finds the pipelines all made
}

void Backend::stop() noexcept {
    if (state_ == nullptr) {
        return;
    }
    state_->maker.wait();  // nothing it writes goes before it is done
    if (state_->times != VK_NULL_HANDLE) {
        vkDestroyQueryPool(state_->device, state_->times, nullptr);
    }
    for (const VkQueryPool pool : state_->queries) {
        if (pool != VK_NULL_HANDLE) {
            vkDestroyQueryPool(state_->device, pool, nullptr);
        }
    }
    for (std::uint32_t page = 0; page < state_->pages.size(); ++page) {
        free_page(page);
    }
    for (const VkPipeline pipeline : state_->pipelines) {
        if (pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(state_->device, pipeline, nullptr);
        }
    }
    if (state_->layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(state_->device, state_->layout, nullptr);
    }
    if (state_->sampler != VK_NULL_HANDLE) {
        vkDestroySampler(state_->device, state_->sampler, nullptr);
    }
    if (state_->set_layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(state_->device, state_->set_layout, nullptr);
    }
    if (state_->counters != VK_NULL_HANDLE) {
        vmaDestroyBuffer(vk::Context::get().allocator(), state_->counters, state_->counters_allocation);
    }
    for (const std::vector<VkDescriptorPool>& slot_pools : state_->pools) {
        for (const VkDescriptorPool pool : slot_pools) {
            vkDestroyDescriptorPool(state_->device, pool, nullptr);
        }
    }
    for (std::uint32_t buffer = 0; buffer < state_->buffers.size(); ++buffer) {
        free_buffer(buffer);
    }
    if (state_->running) {
        note_backend_stopped();
    }
    delete state_;
    state_ = nullptr;
}

BuildSizes Backend::sizes(const TriangleInput& input, BuildKind kind) const {
    VkAccelerationStructureTrianglesOpacityMicromapEXT omm{};
    VkMicromapUsageEXT usage{};
    const VkAccelerationStructureGeometryKHR geometry =
        geometry_of(state_->device, input, state_->own_address(input), omm, usage, state_->micromap_indices(input));
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    info.flags = flags_of(kind) |
                 (input.micromap != 0u ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DISABLE_OPACITY_MICROMAPS_BIT_EXT : 0u);  // see flags_of
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = 1u;
    info.pGeometries = &geometry;
    const std::uint32_t triangles = input.triangles();
    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(state_->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &triangles, &sizes);
    return {sizes.accelerationStructureSize, sizes.buildScratchSize, sizes.updateScratchSize};
}

std::uint32_t Backend::make_page(std::uint64_t bytes, bool scratch) {
    // A scratch page's address is a multiple of kRangeAlign, so every range's is: a build's scratch address must be a
    // multiple of the device's scratch alignment (at most 256), and the memory under a buffer is aligned only to the
    // buffer's own requirement (vkGetBufferDeviceAddress): the page is kRangeAlign larger and its address rounded up.
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = scratch ? bytes + kRangeAlign : bytes;
    buffer_info.usage = (scratch ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR) |
                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    if (!scratch && state_->micromaps) {
        buffer_info.usage |= VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT;  // micromaps lie in the structures' pages
    }
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo alloc_info{};
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    State::Page page;
    // (A structure page's ranges are buffer offsets, multiples of 256 as a structure's must be: its address is not used.)
    if (vmaCreateBufferWithAlignment(vk::Context::get().allocator(), &buffer_info, &alloc_info, kRangeAlign, &page.buffer, &page.allocation,
                                     nullptr) != VK_SUCCESS) {
        return ~0u;
    }
    vk::Context::get().set_name(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<std::uint64_t>(page.buffer),
                                scratch ? "Nebula RT Scratch" : "Nebula RT Structures");
    page.bytes = bytes;
    VkBufferDeviceAddressInfo address{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    address.buffer = page.buffer;
    page.address = vkGetBufferDeviceAddress(state_->device, &address);
    page.address = scratch ? align_up(page.address) : page.address;
    for (std::uint32_t i = 0; i < state_->pages.size(); ++i) {
        if (state_->pages[i].buffer == VK_NULL_HANDLE) {
            state_->pages[i] = page;
            return i;
        }
    }
    state_->pages.push_back(page);
    return static_cast<std::uint32_t>(state_->pages.size() - 1u);
}

void Backend::free_page(std::uint32_t page) noexcept {
    if (state_ == nullptr || page >= state_->pages.size() || state_->pages[page].buffer == VK_NULL_HANDLE) {
        return;
    }
    vmaDestroyBuffer(vk::Context::get().allocator(), state_->pages[page].buffer, state_->pages[page].allocation);
    state_->pages[page] = State::Page{};
}

Structure Backend::make_structure(const Range& range, bool top_level) {
    VkAccelerationStructureCreateInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    info.buffer = state_->pages[range.page].buffer;
    info.offset = range.offset;
    info.size = range.size;
    info.type = top_level ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    if (vkCreateAccelerationStructureKHR(state_->device, &info, nullptr, &handle) != VK_SUCCESS) {
        return {};
    }
    VkAccelerationStructureDeviceAddressInfoKHR address{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    address.accelerationStructure = handle;
    Structure out;
    out.range = range;
    out.handle = reinterpret_cast<std::uint64_t>(handle);
    out.name = vkGetAccelerationStructureDeviceAddressKHR(state_->device, &address);
    return out;
}

void Backend::free_structure(Structure& structure) noexcept {
    if (state_ != nullptr && structure.handle != 0u) {
        vkDestroyAccelerationStructureKHR(state_->device, reinterpret_cast<VkAccelerationStructureKHR>(structure.handle), nullptr);
    }
    structure = Structure{};
}

void Backend::frame(unsigned frame_slot) noexcept {
    state_->frame_slot = frame_slot % kFramesInFlight;
    for (const VkDescriptorPool pool : state_->pools[state_->frame_slot]) {
        vkResetDescriptorPool(state_->device, pool, 0u);
    }
    state_->pool_at[state_->frame_slot] = 0u;
    state_->counters_bound = false;  // the frame's first pass that counts zeroes them
    state_->joined = false;          // the frame's first begin waits for the last frame's tracer work
    ++state_->frames;
    std::erase_if(state_->uploads, [&](const auto& upload) { return state_->frames > upload.first + kFramesToRelease; });
}

void Backend::begin(void* commands, unsigned frame_slot, void* descriptors) noexcept {
    State& s = *state_;
    s.commands = static_cast<VkCommandBuffer>(commands);
    s.frame_slot = frame_slot % kFramesInFlight;
    s.asked = false;
    s.texture_set = VK_NULL_HANDLE;  // this frame's, below; none until the renderer has made its image set
    // The last frame's builds, micromap builds and passes before this frame's. Nothing else orders two
    // submissions on one queue, and this frame takes the same build scratch again from its start, builds the top level
    // into the same structure, refits Moving structures in place and writes the buffers builds read. The copies of its
    // images (image_to_copy) before this frame's passes write them again; the passes' marks start anew.
    if (!s.joined && s.commands != VK_NULL_HANDLE) {
        s.joined = true;
        s.forget(true);
        if (const PFN_vkCmdPipelineBarrier2 barrier2 = vk::Context::get().pipeline_barrier2(); barrier2 != nullptr) {
            VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            VkAccessFlags2 writes = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT;
            VkAccessFlags2 reads = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT;
            if (s.micromaps) {
                stages |= VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT;
                writes |= VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT;
                reads |= VK_ACCESS_2_MICROMAP_READ_BIT_EXT;
            }
            VkMemoryBarrier2 join{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
            join.srcStageMask = stages | VK_PIPELINE_STAGE_2_COPY_BIT;
            join.srcAccessMask = writes;
            join.dstStageMask = stages;
            join.dstAccessMask = reads | writes;
            VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dependency.memoryBarrierCount = 1u;
            dependency.pMemoryBarriers = &join;
            barrier2(s.commands, &dependency);
        } else {
            VkMemoryBarrier join{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            join.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_SHADER_WRITE_BIT;
            join.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                                 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
            vkCmdPipelineBarrier(s.commands, stages | VK_PIPELINE_STAGE_TRANSFER_BIT, stages, 0u, 1u, &join, 0u, nullptr, 0u, nullptr);
        }
    }
    if (const auto* textures = static_cast<const TextureTable*>(descriptors); textures != nullptr && textures->layout != nullptr) {
        s.texture_set = static_cast<VkDescriptorSet>(textures->set);
        const auto images_layout = static_cast<VkDescriptorSetLayout>(textures->layout);
        s.seen_layout = images_layout;
        // (Not while the start's pipelines are being made: they are made with the start's layout, and a change after
        // is met here at the first begin once they are.)
        if (s.counted && !s.failed && s.images_layout != images_layout && !s.use_images_layout(images_layout)) {
            s.failed = true;  // the caller stops the tracer (Backend::failed)
        }
    }
}

void Backend::end() noexcept {}  // (Vulkan's commands are the renderer's own: nothing to close)

void Backend::build(const TriangleInput& input, BuildKind kind, const Structure& to, const Range& scratch, bool refit) {
    VkAccelerationStructureTrianglesOpacityMicromapEXT omm{};
    VkMicromapUsageEXT usage{};
    const VkAccelerationStructureGeometryKHR geometry =
        geometry_of(state_->device, input, state_->own_address(input), omm, usage, state_->micromap_indices(input));
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    info.flags = flags_of(kind) |
                 (input.micromap != 0u ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DISABLE_OPACITY_MICROMAPS_BIT_EXT : 0u);  // see flags_of
    info.mode = refit ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    const auto handle = reinterpret_cast<VkAccelerationStructureKHR>(to.handle);
    info.srcAccelerationStructure = refit ? handle : VK_NULL_HANDLE;
    info.dstAccelerationStructure = handle;
    info.geometryCount = 1u;
    info.pGeometries = &geometry;
    info.scratchData.deviceAddress = state_->pages[scratch.page].address + scratch.offset;
    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = input.triangles();
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
    vkCmdBuildAccelerationStructuresKHR(state_->commands, 1u, &info, &ranges);
}

namespace {

VkAccelerationStructureGeometryKHR instances_of(std::uint64_t device_address_of_instances) {
    VkAccelerationStructureGeometryKHR g{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    g.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    g.geometry.instances.arrayOfPointers = VK_FALSE;
    g.geometry.instances.data.deviceAddress = device_address_of_instances;
    return g;
}

}  // namespace

BuildSizes Backend::scene_sizes(std::uint32_t instances) const {
    const VkAccelerationStructureGeometryKHR geometry = instances_of(0u);
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = 1u;
    info.pGeometries = &geometry;
    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(state_->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &instances, &sizes);
    return {sizes.accelerationStructureSize, sizes.buildScratchSize, 0u};
}

void Backend::build_scene(gpu::Address instances, std::uint32_t count, const Structure& to, const Range& scratch) {
    // The instances lie in a buffer of the tracer's (buffer_address: already the device's address, as the walk's
    // instance pass writes them) or in the renderer's memory (its own addresses, resolved to the device's).
    std::uint64_t at = 0u;
    for (const State::OwnBuffer& own : state_->buffers) {
        if (own.buffer != VK_NULL_HANDLE && instances >= own.address && instances < own.address + own.bytes) {
            at = instances;
            break;
        }
    }
    at = at != 0u ? at : device_address(state_->device, instances);
    if (at == 0u) {
        std::fprintf(stderr, "[rt] vulkan: the instances' address names no buffer: the scene is not built\n");
        return;
    }
    const VkAccelerationStructureGeometryKHR geometry = instances_of(at);
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.dstAccelerationStructure = reinterpret_cast<VkAccelerationStructureKHR>(to.handle);
    info.geometryCount = 1u;
    info.pGeometries = &geometry;
    info.scratchData.deviceAddress = state_->pages[scratch.page].address + scratch.offset;
    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = count;
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
    vkCmdBuildAccelerationStructuresKHR(state_->commands, 1u, &info, &ranges);
}

// The builds and copies before (a copy runs in the build stage: the device has no ray tracing maintenance) and the
// passes that traced before, then the builds, copies and traces after: Direct3D 12's barrier on every UAV orders the
// passes too, so a structure a pass traced is never rebuilt or refitted under it.
void Backend::barrier() {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    constexpr VkPipelineStageFlags kStages = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    vkCmdPipelineBarrier(state_->commands, kStages, kStages, 0u, 1u, &barrier, 0u, nullptr, 0u, nullptr);
}

void Backend::ask_compacted_size(const Structure& structure, std::uint32_t slot) {
    const VkQueryPool pool = state_->queries[state_->frame_slot];
    if (!state_->asked) {
        vkCmdResetQueryPool(state_->commands, pool, 0u, kSizeSlots);
        state_->asked = true;
    }
    const auto handle = reinterpret_cast<VkAccelerationStructureKHR>(structure.handle);
    vkCmdWriteAccelerationStructuresPropertiesKHR(state_->commands, 1u, &handle, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
                                                  pool, slot);
}

void Backend::end_size_asks() { state_->asked = false; }

std::uint64_t Backend::compacted_size(std::uint32_t slot, unsigned frame_slot) const {
    std::uint64_t bytes = 0u;
    const VkResult result = vkGetQueryPoolResults(state_->device, state_->queries[frame_slot % kFramesInFlight], slot, 1u, sizeof(bytes),
                                                  &bytes, sizeof(bytes), VK_QUERY_RESULT_64_BIT);
    return result == VK_SUCCESS ? bytes : 0u;
}

void Backend::compact(const Structure& from, const Structure& to) {
    VkCopyAccelerationStructureInfoKHR info{VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR};
    info.src = reinterpret_cast<VkAccelerationStructureKHR>(from.handle);
    info.dst = reinterpret_cast<VkAccelerationStructureKHR>(to.handle);
    info.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
    vkCmdCopyAccelerationStructureKHR(state_->commands, &info);
}

namespace {

// A volume of `depth` slices, read and written by passes (Texture3D): its own image and a 3D view.
std::shared_ptr<vk::Texture> make_volume(std::uint32_t width, std::uint32_t height, std::uint32_t depth, VkFormat format) {
    vk::Context& context = vk::Context::get();
    auto texture = std::make_shared<vk::Texture>();
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.imageType = VK_IMAGE_TYPE_3D;
    image_info.format = format;
    image_info.extent = {width, height, depth};
    image_info.mipLevels = 1u;
    image_info.arrayLayers = 1u;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo alloc_info{};
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VmaAllocationInfo allocated{};
    if (vmaCreateImage(context.allocator(), &image_info, &alloc_info, &texture->image, &texture->allocation, &allocated) != VK_SUCCESS) {
        texture->image = VK_NULL_HANDLE;
        texture->allocation = nullptr;
        return {};
    }
    texture->format = format;
    texture->usage = image_info.usage;
    texture->width = width;
    texture->height = height;
    texture->levels = 1u;
    texture->allocation_bytes = allocated.size;
    VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_info.image = texture->image;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_3D;
    view_info.format = format;
    view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    if (vkCreateImageView(context.device(), &view_info, nullptr, &texture->view) != VK_SUCCESS) {
        texture->view = VK_NULL_HANDLE;
        return {};  // the texture's end lets the image go
    }
    return texture;
}

}  // namespace

std::uint32_t Backend::make_image(ImageFormat format, std::uint32_t width, std::uint32_t height, const char* name, std::uint32_t depth) {
    if (width == 0u || height == 0u) {
        return kNoImage;  // (every format stores and samples: start asked)
    }
    std::shared_ptr<vk::Texture> image =
        depth > 1u ? make_volume(width, height, depth, format_of(format))
                   : vk::Context::get().create_texture(width, height, 1u, format_of(format),
                                                       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                                       false, name);
    if (image == nullptr) {
        return kNoImage;
    }
    for (std::uint32_t i = 0; i < state_->images.size(); ++i) {
        if (state_->images[i] == nullptr) {
            state_->images[i] = std::move(image);
            return i;
        }
    }
    state_->images.push_back(std::move(image));
    return static_cast<std::uint32_t>(state_->images.size() - 1u);
}

void Backend::free_image(std::uint32_t image) noexcept {
    if (state_ != nullptr && image < state_->images.size()) {
        state_->images[image].reset();
    }
}

Backend::Live Backend::live() const noexcept {
    Live live;
    if (state_ == nullptr) {
        return live;
    }
    for (const std::shared_ptr<vk::Texture>& image : state_->images) {
        if (image != nullptr) {
            ++live.images;
            live.image_bytes += image->allocation_bytes;
        }
    }
    for (const State::OwnBuffer& buffer : state_->buffers) {
        if (buffer.buffer != VK_NULL_HANDLE) {
            ++live.buffers;
            live.buffer_bytes += buffer.bytes;
        }
    }
    return live;
}

std::uint64_t Backend::memory_budget() const noexcept {
    std::uint64_t usage = 0u, budget = 0u;
    return state_ != nullptr && vk::Context::get().device_memory_budget(usage, budget) ? budget : 0u;
}

namespace {

// The use an image of the tracer's is in by its layout (only these three occur), and whether a change from it keeps the
// contents (an image no pass wrote has none to keep).
gpu::Use use_of(VkImageLayout layout) noexcept {
    return layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ? gpu::Use::ShaderRead : gpu::Use::ComputeWrite;
}

gpu::Contents contents_of(VkImageLayout layout) noexcept {
    return layout == VK_IMAGE_LAYOUT_UNDEFINED ? gpu::Contents::Discard : gpu::Contents::Keep;
}

// The image into `layout` (general for passes and copies, read-only for the draws), its contents kept.
void image_to(VkCommandBuffer commands, vk::Texture& texture, VkImageLayout layout) {
    if (texture.layout == layout) {
        return;
    }
    vk::image_barrier(commands, texture.image, VK_IMAGE_ASPECT_COLOR_BIT, use_of(texture.layout),
                      layout == VK_IMAGE_LAYOUT_GENERAL ? gpu::Use::ComputeWrite : gpu::Use::ShaderRead, contents_of(texture.layout), 1u);
    texture.layout = layout;
}

}  // namespace

// The copy reads it in the general layout (rt_copy_to_scene), once the pass's writes are done; the next pass that
// writes it waits for the copy (kCopied).
void* Backend::image_to_copy(std::uint32_t image) {
    State& s = *state_;
    if (image >= s.images.size() || s.images[image] == nullptr) {
        return nullptr;
    }
    vk::Texture& texture = *s.images[image];
    image_to(s.commands, texture, VK_IMAGE_LAYOUT_GENERAL);
    if (s.marks.size() < s.images.size()) {
        s.marks.resize(s.images.size(), 0u);
    }
    s.marks[image] = static_cast<std::uint8_t>(s.marks[image] | kCopied);
    VkMemoryBarrier written_out{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    written_out.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    written_out.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 1u, &written_out, 0u,
                         nullptr, 0u, nullptr);
    return &texture;
}

// The draws' programs sample it in the read-only layout (the texture array's), an image no pass wrote too; the next
// pass that writes it takes it back to the general one.
void* Backend::image_to_sample(std::uint32_t image) {
    if (image >= state_->images.size() || state_->images[image] == nullptr) {
        return nullptr;
    }
    vk::Texture& texture = *state_->images[image];
    image_to(state_->commands, texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return &texture;
}

// A renderer's texture slot takes a view and the layout it is in (dispatch's set 0 image views).
TextureView Backend::image_to_read(std::uint32_t image) {
    auto* const texture = static_cast<vk::Texture*>(image_to_sample(image));
    return texture != nullptr ? TextureView{texture->view, static_cast<std::uint32_t>(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)}
                              : TextureView{};
}

bool Backend::dispatch(RtShader shader, const PassBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y) {
    State& s = *state_;
    const auto index = static_cast<unsigned>(shader);
    // No pass runs before the renderer's image set exists (its first texture): the passes' layout names set 1.
    // Nor before the start's pipelines are all made (poll).
    if (!s.running || index >= static_cast<unsigned>(RtShader::Count) || s.refused[index] || groups_x == 0u || groups_y == 0u ||
        s.layout == VK_NULL_HANDLE || s.texture_set == VK_NULL_HANDLE) {
        return false;
    }
    // The clear layer's passes still being made on the start's threads (clear_ready): never made twice at once. And while
    // any are, an image set layout other than the one they are made with runs nothing (begin applies it once they are).
    if (!s.counted && (rt_shader_clear_layer(shader) || s.images_layout != s.seen_layout)) {
        return false;
    }
    if (s.pipelines[index] == VK_NULL_HANDLE && !s.make_pipeline(index)) {
        return false;  // made with the layout (begin), or here at the first use (rt_shader_made_on_first_use); false: refused
    }
    const VkCommandBuffer commands = s.commands;
    const auto image_of = [&](std::uint32_t image) -> vk::Texture* {
        return image < s.images.size() ? s.images[image].get() : nullptr;
    };
    // An image written goes to the general layout, its contents kept as Direct3D 12 keeps them (a pass may write part
    // of it, or read what it wrote before); a new one there from no layout.
    for (const std::uint32_t write : binds.writes) {
        if (vk::Texture* const image = image_of(write)) {
            image_to(commands, *image, VK_IMAGE_LAYOUT_GENERAL);
        }
    }
    // So does an image read before any pass wrote it (the filter's history on its first frame): a descriptor names
    // no image without a layout, whatever the pass makes of its contents.
    for (const std::uint32_t read : binds.reads) {
        vk::Texture* const image = image_of(read);
        if (image != nullptr && image->layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            image_to(commands, *image, VK_IMAGE_LAYOUT_GENERAL);
        }
    }
    if (binds.counters && !s.counters_bound) {
        // The last frame's passes added to them and its copy read them: both before this fill.
        VkMemoryBarrier last{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        last.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        last.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0u, 1u, &last, 0u, nullptr, 0u, nullptr);
        vkCmdFillBuffer(commands, s.counters, 0u, VkDeviceSize{s.counter_words} * 4u, 0u);
        VkMemoryBarrier filled{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        filled.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        filled.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u, &filled, 0u, nullptr,
                             0u, nullptr);
        s.counters_bound = true;
    }

    const VkDescriptorSet set = s.allocate_set();
    if (set == VK_NULL_HANDLE) {
        return false;  // the device has no pool left for it: the pass is left out this frame
    }
    constexpr unsigned kMost = 5u + kPassBuffers + kPassTextures + kPassReads + kPassWrites + kPassMeshBuffers + 4u;
    VkWriteDescriptorSet writes[kMost]{};
    VkDescriptorBufferInfo buffers[kPassBuffers + 4u + kPassMeshBuffers + 4u]{};
    VkDescriptorImageInfo views[kPassTextures + kPassReads + kPassWrites]{};
    std::uint32_t write_count = 0u, buffer_count = 0u, view_count = 0u;
    const auto next = [&](std::uint32_t binding, VkDescriptorType type) -> VkWriteDescriptorSet& {
        VkWriteDescriptorSet& write = writes[write_count++];
        write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = binding;
        write.descriptorCount = 1u;
        write.descriptorType = type;
        return write;
    };
    const auto buffer_at = [&](const BufferView& view) -> const VkDescriptorBufferInfo* {
        const vk::Context::BufferOffset at = vk::Context::get().resolve(view.at);
        buffers[buffer_count] = {at.buffer, at.offset, view.bytes};
        return &buffers[buffer_count++];
    };
    const auto handle = reinterpret_cast<VkAccelerationStructureKHR>(binds.scene.handle);
    VkWriteDescriptorSetAccelerationStructureKHR scene{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    scene.accelerationStructureCount = 1u;
    scene.pAccelerationStructures = &handle;
    if (binds.scene.handle != 0u) {
        next(0u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR).pNext = &scene;
    }
    for (std::uint32_t i = 0; i < kPassBuffers; ++i) {
        if (binds.buffers[i].at != 0u) {
            next(1u + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = buffer_at(binds.buffers[i]);
        }
    }
    for (std::uint32_t i = 0; i < kPassTextures; ++i) {
        if (binds.textures[i].texture != nullptr) {
            views[view_count] = {VK_NULL_HANDLE, static_cast<VkImageView>(binds.textures[i].texture),
                                 static_cast<VkImageLayout>(binds.textures[i].format)};
            next(1u + kPassBuffers + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &views[view_count++];
        }
    }
    for (std::uint32_t i = 0; i < kPassReads; ++i) {
        if (const vk::Texture* image = image_of(binds.reads[i])) {
            // As it lies: the general layout, or read-only once the draws sampled it (image_to_sample).
            views[view_count] = {VK_NULL_HANDLE, image->view, image->layout};
            next(1u + kPassBuffers + kPassTextures + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &views[view_count++];
        }
    }
    // u7 is the renderer's image where the pass names one (as on Direct3D 12, it takes writes[7]'s place).
    for (std::uint32_t i = 0; i < kPassWrites; ++i) {
        const vk::Texture* image = image_of(binds.writes[i]);
        if (image != nullptr && (i + 1u < kPassWrites || binds.write_texture.texture == nullptr)) {
            views[view_count] = {VK_NULL_HANDLE, image->view, VK_IMAGE_LAYOUT_GENERAL};
            next(kImageBinding + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE).pImageInfo = &views[view_count++];
        }
    }
    if (binds.write_texture.texture != nullptr) {
        views[view_count] = {VK_NULL_HANDLE, static_cast<VkImageView>(binds.write_texture.texture), VK_IMAGE_LAYOUT_GENERAL};
        next(kImageBinding + kPassWrites - 1u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE).pImageInfo = &views[view_count++];
    }
    if (binds.counters) {
        buffers[buffer_count] = {s.counters, 0u, kCountersBytes};
        next(kCountersBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &buffers[buffer_count++];
    }
    if (binds.write_buffer < s.buffers.size() && s.buffers[binds.write_buffer].buffer != VK_NULL_HANDLE) {
        const State::OwnBuffer& own = s.buffers[binds.write_buffer];
        buffers[buffer_count] = {own.buffer, own.offset, own.bytes};
        next(kWriteBufferBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &buffers[buffer_count++];
    }
    if (binds.constants.at != 0u) {
        next(kConstantsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER).pBufferInfo = buffer_at(binds.constants);
    }
    if (binds.pass_constants.at != 0u) {
        next(kPassConstantsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER).pBufferInfo = buffer_at(binds.pass_constants);
    }
    for (std::uint32_t i = 0; i < kPassMeshBuffers; ++i) {
        if (binds.mesh[i].at != 0u) {
            next(kMeshBinding + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = buffer_at(binds.mesh[i]);
        }
    }
    const std::uint32_t sharc[4] = {binds.sharc_hash_read, binds.sharc_data_read, binds.sharc_hash_write, binds.sharc_data_write};
    for (unsigned i = 0; i < 4u; ++i) {
        if (sharc[i] < s.buffers.size() && s.buffers[sharc[i]].buffer != VK_NULL_HANDLE) {
            const State::OwnBuffer& own = s.buffers[sharc[i]];
            buffers[buffer_count] = {own.buffer, own.offset, own.bytes};
            next(kSharcBindings[i], VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &buffers[buffer_count++];
        }
    }
    // Every slot the pass leaves empty gets a null descriptor (the device has them: rt_caps.h empty_slots), as Direct3D
    // 12's null views: it reads zero. Left alone it would hold what an earlier set in the reset pool left there, a buffer
    // or image freed since among it.
    static constexpr VkDescriptorBufferInfo kNoBuffer{VK_NULL_HANDLE, 0u, VK_WHOLE_SIZE};
    static constexpr VkDescriptorImageInfo kNoImage{VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    const VkAccelerationStructureKHR no_scene = VK_NULL_HANDLE;
    VkWriteDescriptorSetAccelerationStructureKHR empty_scene{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    empty_scene.accelerationStructureCount = 1u;
    empty_scene.pAccelerationStructures = &no_scene;
    static_assert(kMost == 1u + kPassBuffers + kPassTextures + kPassReads + kPassWrites + 4u + kPassMeshBuffers + 4u,
                  "a write for every binding of the layout but the fixed sampler");
    const std::uint32_t given = write_count;
    for (const VkDescriptorSetLayoutBinding& slot : s.slots) {
        bool written = false;
        for (std::uint32_t i = 0; i < given && !written; ++i) {
            written = writes[i].dstBinding == slot.binding;
        }
        if (written) {
            continue;
        }
        VkWriteDescriptorSet& empty = next(slot.binding, slot.descriptorType);
        switch (slot.descriptorType) {
            case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR: empty.pNext = &empty_scene; break;
            case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
            case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: empty.pImageInfo = &kNoImage; break;
            default: empty.pBufferInfo = &kNoBuffer; break;
        }
    }
    vkUpdateDescriptorSets(s.device, write_count, writes, 0u, nullptr);
    // What an earlier pass wrote that this one reads or writes, or read that it writes (the counters' atomics too), and
    // a copy of an image it writes or of the counters it adds to: made available and visible before it (V18). Passes that share nothing overlap; what
    // the draws, copies and builds take from a pass waits in image_to_sample, image_to_copy, buffer_for, build_micromap,
    // end_counters and the next frame's join.
    if (const VkPipelineStageFlags2 after = s.waits_for(binds); after != 0u) {
        vk::BarriersVk barriers(commands);
        barriers.memory(after, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        barriers.issue();
        s.forget((after & VK_PIPELINE_STAGE_2_COPY_BIT) != 0u);
    }
    s.touched(binds);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipelines[index]);
    const VkDescriptorSet sets[2] = {set, s.texture_set};
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0u, 2u, sets, 0u, nullptr);
    vkCmdDispatch(commands, groups_x, groups_y, 1u);
    return true;
}

void Backend::end_counters() {
    State& s = *state_;
    if (!s.counters_bound) {
        return;
    }
    // The passes' adds before the copy reads them, and this frame's copy before (the same frame slot's buffer is written
    // by each call: the last holds them all).
    VkMemoryBarrier added{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    added.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    added.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0u, 1u, &added, 0u, nullptr, 0u, nullptr);
    const VkBufferCopy all{0u, 0u, VkDeviceSize{s.counter_words} * 4u};
    vkCmdCopyBuffer(s.commands, s.counters, s.counters_read[s.frame_slot]->buffer, 1u, &all);
    s.counters_copied = true;
    // What the copy wrote, for the host's read once the frame's fence is signalled (a fence makes no device write
    // visible to the host by itself).
    VkMemoryBarrier read_back{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    read_back.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    read_back.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 1u, &read_back, 0u, nullptr, 0u,
                         nullptr);
}

void Backend::read_counters(unsigned frame_slot, std::uint32_t out[kCounters]) const {
    const vk::Buffer& read = *state_->counters_read[frame_slot % kFramesInFlight];
    vk::Context::get().invalidate(read);
    std::memcpy(out, read.mapped, std::size_t{kCounters} * 4u);
}

void Backend::count_occluders(bool on) noexcept {
    state_->counter_words = on ? kCounterWords : kCounters;
}

void Backend::read_occluders(unsigned frame_slot, std::uint32_t out[2u * kOccluderBins]) const {
    const vk::Buffer& read = *state_->counters_read[frame_slot % kFramesInFlight];
    vk::Context::get().invalidate(read);
    std::memcpy(out, read.mapped + std::size_t{kCounters} * 4u, std::size_t{2u * kOccluderBins} * 4u);
}

double Backend::ms_per_tick() const noexcept {
    return state_ != nullptr && state_->times != VK_NULL_HANDLE
               ? static_cast<double>(vk::Context::get().properties().limits.timestampPeriod) / 1'000'000.0
               : 0.0;
}

// The marks (waits_for) already place a barrier only where a pass reads or writes what one since the last barrier
// wrote: passes recorded a level at a time meet one barrier at the level's first pass and none after it.
void Backend::prepare(const PassBinds*, std::size_t) {}

void Backend::time_mark(unsigned stretch, bool end) {
    State& s = *state_;
    if (s.times == VK_NULL_HANDLE || stretch >= kTimedStretches) {
        return;
    }
    const std::uint32_t at = (s.frame_slot * kTimedStretches + stretch) * 2u;
    if (!end) {
        vkCmdResetQueryPool(s.commands, s.times, at, 2u);
    }
    // Each mark when every command before it has finished.
    vkCmdWriteTimestamp(s.commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.times, at + (end ? 1u : 0u));
    if (end) {
        s.timed[s.frame_slot][stretch] = true;
    }
}

std::uint64_t Backend::timed_ticks(unsigned stretch, unsigned frame_slot) const {
    State& s = *state_;
    const unsigned slot = frame_slot % kFramesInFlight;
    if (s.times == VK_NULL_HANDLE || stretch >= kTimedStretches || !s.timed[slot][stretch]) {
        return 0u;
    }
    s.timed[slot][stretch] = false;
    std::uint64_t ticks[2]{};
    if (vkGetQueryPoolResults(s.device, s.times, (slot * kTimedStretches + stretch) * 2u, 2u, sizeof(ticks), ticks, sizeof(std::uint64_t),
                              VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
        return 0u;
    }
    return ticks[1] > ticks[0] ? ticks[1] - ticks[0] : 0u;
}

std::uint32_t Backend::make_buffer(std::uint64_t bytes, const char* name) {
    // Its address a multiple of 256, as a micromap build reads its input (VUID-vkCmdBuildMicromapsEXT-pInfos-07515): the
    // memory under a buffer is aligned only to the buffer's own requirement (vkGetBufferDeviceAddress), so the buffer is
    // kRangeAlign larger, its address rounded up, and a pass binds it from there (the step is a multiple of that
    // requirement, which is at least the storage-buffer offset alignment).
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = bytes + kRangeAlign;
    buffer_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT;  // make_filled_buffer's copy
    if (state_->micromaps) {
        buffer_info.usage |= VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT;  // a micromap's input
    }
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo alloc_info{};
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    State::OwnBuffer made;
    if (vmaCreateBufferWithAlignment(vk::Context::get().allocator(), &buffer_info, &alloc_info, kRangeAlign, &made.buffer, &made.allocation,
                                     nullptr) != VK_SUCCESS) {
        return kNoBuffer;
    }
    if (name != nullptr) {
        vk::Context::get().set_name(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<std::uint64_t>(made.buffer), name);
    }
    made.bytes = bytes;
    VkBufferDeviceAddressInfo address{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    address.buffer = made.buffer;
    const std::uint64_t start = vkGetBufferDeviceAddress(state_->device, &address);
    made.address = align_up(start);
    made.offset = made.address - start;
    for (std::uint32_t i = 0; i < state_->buffers.size(); ++i) {
        if (state_->buffers[i].buffer == VK_NULL_HANDLE) {
            state_->buffers[i] = made;
            return i;
        }
    }
    state_->buffers.push_back(made);
    return static_cast<std::uint32_t>(state_->buffers.size() - 1u);
}

std::uint32_t Backend::make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name) {
    State& s = *state_;
    if (bytes.empty() || s.commands == VK_NULL_HANDLE) {
        return kNoBuffer;
    }
    std::shared_ptr<vk::Buffer> upload =
        vk::Context::get().create_buffer(bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "Nebula RT Upload", vk::BufferPlace::Host);
    if (upload == nullptr || upload->mapped == nullptr) {
        return kNoBuffer;
    }
    std::memcpy(upload->mapped, bytes.data(), bytes.size());
    const std::uint32_t buffer = make_buffer(bytes.size(), name);
    if (buffer == kNoBuffer) {
        return kNoBuffer;
    }
    const State::OwnBuffer& own = s.buffers[buffer];
    // Host memory written before this submission is seen by its transfers (vkQueueSubmit's host-write guarantee).
    VkBufferCopy copy{};
    copy.srcOffset = 0u;
    copy.dstOffset = own.offset;  // the aligned start everything reads it from (make_buffer)
    copy.size = bytes.size();
    vkCmdCopyBuffer(s.commands, upload->buffer, own.buffer, 1u, &copy);
    // The copy before any pass, build or micromap build that reads or writes the buffer after it (a micromap build's
    // stage is synchronization2's: the device builds micromaps only with it, State::micromaps).
    if (const PFN_vkCmdPipelineBarrier2 barrier2 = vk::Context::get().pipeline_barrier2(); barrier2 != nullptr) {
        VkMemoryBarrier2 copied{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        copied.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        copied.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        copied.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        copied.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
        if (s.micromaps) {
            copied.dstStageMask |= VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT;
            copied.dstAccessMask |= VK_ACCESS_2_MICROMAP_READ_BIT_EXT;
        }
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.memoryBarrierCount = 1u;
        dependency.pMemoryBarriers = &copied;
        barrier2(s.commands, &dependency);
    } else {
        VkMemoryBarrier copied{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        copied.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        copied.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0u, 1u, &copied,
                             0u, nullptr, 0u, nullptr);
    }
    s.uploads.emplace_back(s.frames, std::move(upload));
    return buffer;
}

void Backend::free_buffer(std::uint32_t buffer) noexcept {
    if (state_ == nullptr || buffer >= state_->buffers.size() || state_->buffers[buffer].buffer == VK_NULL_HANDLE) {
        return;
    }
    vmaDestroyBuffer(vk::Context::get().allocator(), state_->buffers[buffer].buffer, state_->buffers[buffer].allocation);
    state_->buffers[buffer] = State::OwnBuffer{};
}

// Only with the pass that writes a micromap's input made (as Direct3D 12): a micromap built over input no pass wrote
// reads where its garbage points.
bool Backend::micromaps() const noexcept {
    return state_ != nullptr && state_->micromaps && state_->pipelines[static_cast<unsigned>(RtShader::Omm)] != VK_NULL_HANDLE;
}

BuildSizes Backend::micromap_sizes(const MicromapInput& input) const {
    const VkMicromapUsageEXT usage{input.triangles, input.level, VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT};
    const VkMicromapBuildInfoEXT info = micromap_info(usage);
    VkMicromapBuildSizesInfoEXT sizes{VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT};
    vkGetMicromapBuildSizesEXT(state_->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &sizes);
    return {sizes.micromapSize, sizes.buildScratchSize, 0u};
}

Structure Backend::make_micromap(const Range& range) {
    VkMicromapCreateInfoEXT info{VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT};
    info.buffer = state_->pages[range.page].buffer;
    info.offset = range.offset;
    info.size = range.size;
    info.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
    VkMicromapEXT handle = VK_NULL_HANDLE;
    if (vkCreateMicromapEXT(state_->device, &info, nullptr, &handle) != VK_SUCCESS) {
        return {};
    }
    Structure out;
    out.range = range;
    out.handle = reinterpret_cast<std::uint64_t>(handle);
    out.name = out.handle;
    return out;
}

void Backend::free_micromap(Structure& micromap) noexcept {
    if (state_ != nullptr && micromap.handle != 0u) {
        vkDestroyMicromapEXT(state_->device, reinterpret_cast<VkMicromapEXT>(micromap.handle), nullptr);
    }
    micromap = Structure{};
}

void Backend::build_micromap(const MicromapInput& input, const Structure& to, const Range& scratch) {
    State& s = *state_;
    const PFN_vkCmdPipelineBarrier2 barrier2 = vk::Context::get().pipeline_barrier2();
    if (barrier2 == nullptr || input.buffer >= s.buffers.size() || s.buffers[input.buffer].buffer == VK_NULL_HANDLE) {
        return;
    }
    s.buffers[input.buffer].for_builds = true;  // as buffer_for(input.buffer, true): the barrier below is its change of use
    const std::uint64_t at = s.buffers[input.buffer].address;
    // The pass's writes before this build and the structure's build read them (the indices), and the scratch's last
    // use by a build before this one writes it.
    VkMemoryBarrier2 before[2] = {{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2}, {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2}};
    before[0].srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    before[0].srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
    before[0].dstStageMask = VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    before[0].dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
    before[1].srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT;
    before[1].srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT;
    before[1].dstStageMask = VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT;
    before[1].dstAccessMask = VK_ACCESS_2_MICROMAP_READ_BIT_EXT | VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 2u;
    dependency.pMemoryBarriers = before;
    barrier2(s.commands, &dependency);
    const VkMicromapUsageEXT usage{input.triangles, input.level, VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT};
    VkMicromapBuildInfoEXT info = micromap_info(usage);
    info.dstMicromap = reinterpret_cast<VkMicromapEXT>(to.handle);
    info.data.deviceAddress = at;
    info.scratchData.deviceAddress = s.pages[scratch.page].address + scratch.offset;
    info.triangleArray.deviceAddress = at + input.triangles_at;
    vkCmdBuildMicromapsEXT(s.commands, 1u, &info);
    // The micromap whole for the structure built over it next, and the scratch free for that build.
    VkMemoryBarrier2 after{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    after.srcStageMask = VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT;
    after.srcAccessMask = VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT;
    after.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT;
    after.dstAccessMask = VK_ACCESS_2_MICROMAP_READ_BIT_EXT | VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT |
                          VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    dependency.memoryBarrierCount = 1u;
    dependency.pMemoryBarriers = &after;
    barrier2(s.commands, &dependency);
}

// What the passes wrote before a build reads it, and a build's reads before the passes write again.
// The aligned start a pass binds the buffer from (make_buffer), which is where its first byte is.
gpu::Address Backend::buffer_address(std::uint32_t buffer) const noexcept {
    if (state_ == nullptr || buffer >= state_->buffers.size() || state_->buffers[buffer].buffer == VK_NULL_HANDLE) {
        return 0u;
    }
    return state_->buffers[buffer].address;
}

void Backend::buffer_for(std::uint32_t buffer, bool builds) {
    if (buffer >= state_->buffers.size() || state_->buffers[buffer].buffer == VK_NULL_HANDLE || state_->buffers[buffer].for_builds == builds) {
        return;
    }
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = builds ? VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
    barrier.dstAccessMask = builds ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(state_->commands,
                         builds ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         builds ? VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u,
                         &barrier, 0u, nullptr, 0u, nullptr);
    state_->buffers[buffer].for_builds = builds;
}

// A storage buffer's view starts at a multiple of the device's alignment (256 bytes covers every device).
BufferView Backend::view_of(gpu::Address at, std::uint64_t bytes, std::uint32_t& offset) const {
    const vk::Context::BufferOffset place = vk::Context::get().resolve(at);
    offset = static_cast<std::uint32_t>(place.offset % kRangeAlign);
    return {at - offset, bytes + offset};
}

}  // namespace galaxy::render::rt
