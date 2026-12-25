// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The tracer on Vulkan (rt_backend.h): VK_KHR_acceleration_structure in pages, VK_KHR_ray_query in compute shaders.
#include "galaxy/render/gpu_wait.h"
#include "galaxy/render/rt/rt_backend.h"

#include "galaxy/benchmark.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/gpu_pass_times.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/vk/vk_context.h"

#include "barriers_vk.h"
#include "rt_vk_backend.h"

#include <vk_mem_alloc.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>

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

// A program from outside this build (ProgramCode): its two descriptor sets' layouts by their numbers, the pipeline's own, the pipeline (none: refused).
struct CodeProgram {
    ProgramCode code{};
    VkDescriptorSetLayout sets[2]{};
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

// A start's passes: the layouts and the sampler they are made over, a pipeline a shader, and the threads that make them
// (RtMaking). Apart from the State, for ray tracing turned off while a pass still compiles leaves this alone behind
// (Backend::stop) and the State goes at once.
struct PassSet {
    VkDevice device = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;  // s0
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;  // over the passes' set and the renderer's image set (use_images_layout)
    VkDescriptorSetLayout images_layout = VK_NULL_HANDLE;
    VkPipeline pipelines[static_cast<unsigned>(RtShader::Count)]{};
    bool refused[static_cast<unsigned>(RtShader::Count)]{};
    [[nodiscard]] bool make_pipeline(unsigned index);  // false: refused (remembered), or no layout yet
    // The programs from outside: the start's (g_start_codes), made by the same threads after the passes, then those asked for since. They share the
    // two clamping samplers and no layout of the passes'.
    std::array<CodeProgram, kStartCodesMost> codes;
    unsigned code_count = 0u;
    VkSampler code_samplers[2]{};  // nearest, linear
    [[nodiscard]] bool make_code_samplers();
    void make_code(unsigned at);
    // What its threads and its end call, and the cache they compile with, as they were at its making: a set can outlive its
    // device's place in the Context (rt_release_left), whose volk pointers and cache are the next device's by then.
    PFN_vkCreateShaderModule create_module = vkCreateShaderModule;
    PFN_vkDestroyShaderModule destroy_module = vkDestroyShaderModule;
    PFN_vkCreateComputePipelines create_pipelines = vkCreateComputePipelines;
    PFN_vkCreateDescriptorSetLayout create_set_layout = vkCreateDescriptorSetLayout;
    PFN_vkCreatePipelineLayout create_layout = vkCreatePipelineLayout;
    PFN_vkDestroyPipeline destroy_pipeline = vkDestroyPipeline;
    PFN_vkDestroyPipelineLayout destroy_layout = vkDestroyPipelineLayout;
    PFN_vkDestroySampler destroy_sampler = vkDestroySampler;
    PFN_vkDestroyDescriptorSetLayout destroy_set_layout = vkDestroyDescriptorSetLayout;
    VkPipelineCache cache = VK_NULL_HANDLE;
    std::chrono::steady_clock::time_point making_since{};
    unsigned making_count = 0u, making_later = 0u;
    RtMaking maker;
    PassSet() = default;
    PassSet(const PassSet&) = delete;
    PassSet& operator=(const PassSet&) = delete;
    ~PassSet() {
        maker.wait();  // nothing its threads use goes before they are done
        for (const VkPipeline pipeline : pipelines) {
            if (pipeline != VK_NULL_HANDLE) {
                destroy_pipeline(device, pipeline, nullptr);
            }
        }
        for (const CodeProgram& program : codes) {
            if (program.pipeline != VK_NULL_HANDLE) {
                destroy_pipeline(device, program.pipeline, nullptr);
            }
            if (program.layout != VK_NULL_HANDLE) {
                destroy_layout(device, program.layout, nullptr);
            }
            for (const VkDescriptorSetLayout set : program.sets) {
                if (set != VK_NULL_HANDLE) {
                    destroy_set_layout(device, set, nullptr);
                }
            }
        }
        if (layout != VK_NULL_HANDLE) {
            destroy_layout(device, layout, nullptr);
        }
        for (const VkSampler one : {sampler, code_samplers[0], code_samplers[1]}) {
            if (one != VK_NULL_HANDLE) {
                destroy_sampler(device, one, nullptr);
            }
        }
        if (set_layout != VK_NULL_HANDLE) {
            destroy_set_layout(device, set_layout, nullptr);
        }
    }
};
// The passes of a start turned off while they were being made (Backend::stop): one set, the render thread's. A start on the
// same device and image layout takes it up (nothing is compiled twice), else that start or the device's end frees it: never
// a static's destructor at exit, after the device.
PassSet* g_left = nullptr;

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
    // Heaps placed images share (make_heap): VMA memory of a type every storage image of the tracer's may use.
    struct Heap {
        VmaAllocation allocation = nullptr;
        std::uint64_t bytes = 0u;
        std::uint32_t memory_type = 0u;
    };
    std::vector<Heap> heaps;
    std::vector<std::uint32_t> image_heap;  // by image: its heap (kNoHeap: memory of its own)
    // The async compute queue (use_async_queue): a second queue of the graphics family, so nothing the tracer owns
    // changes family; a command pool and buffer a frame slot, and a timeline semaphore its submissions signal.
    VkQueue async_queue = VK_NULL_HANDLE;
    VkCommandPool async_pools[kFramesInFlight]{};
    VkCommandBuffer async_commands[kFramesInFlight]{};
    VkSemaphore async_timeline = VK_NULL_HANDLE;
    std::uint64_t async_value = 0u;
    bool async_follows = false;  // the open async commands wait for the graphics queue's submissions so far
    std::uint64_t async_slot_value[kFramesInFlight]{};
    std::uint64_t async_wait_value = 0u;  // wait_async's: the renderer's next graphics submission waits for it
    unsigned async_slot = 0u;
    bool async_open = false;
    void drop_async() noexcept {
        if (async_timeline != VK_NULL_HANDLE && async_value != 0u) {
            VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wait.semaphoreCount = 1u;
            wait.pSemaphores = &async_timeline;
            wait.pValues = &async_value;
            vkWaitSemaphores(device, &wait, kGpuLostAfterNs);
        }
        for (VkCommandPool& pool : async_pools) {
            if (pool != VK_NULL_HANDLE) {
                vkDestroyCommandPool(device, pool, nullptr);
                pool = VK_NULL_HANDLE;
            }
        }
        for (VkCommandBuffer& commands_of_slot : async_commands) {
            commands_of_slot = VK_NULL_HANDLE;
        }
        if (async_timeline != VK_NULL_HANDLE) {
            vkDestroySemaphore(device, async_timeline, nullptr);
            async_timeline = VK_NULL_HANDLE;
        }
        async_queue = VK_NULL_HANDLE;
        async_value = async_wait_value = 0u;
        async_open = false;
    }
    std::unique_ptr<PassSet> set;  // its passes and who makes them (make_passes); kept past a stop while busy
    // Fills a pass's set in one call from a block of vk_pass::kSlotCount descriptors (rt_vk_backend.h), each slot in
    // the layout's order.
    VkDescriptorUpdateTemplate set_template = VK_NULL_HANDLE;
    VkDescriptorSet texture_set = VK_NULL_HANDLE;  // the renderer's textures, set 1
    // Every pass's but the reference's; false: one refused. `behind`: begun on threads of their own (maker), true.
    [[nodiscard]] bool make_pipelines(bool behind = false);
    // The passes' pipeline layout over `images` (the renderer's image set layout) and every pass's pipeline with it;
    // false when the layout or a pass is refused. `failed`: so it was after the start (Backend::failed). `behind`: the
    // start's, its pipelines made on threads of their own (Backend::poll).
    [[nodiscard]] bool use_images_layout(VkDescriptorSetLayout image_set_layout, bool behind = false);
    bool failed = false;
    bool running = false;  // the start's pipelines all made (Backend::poll)
    // Counters: the GPU adds to `counters`; a frame slot's copy is read a frame later.
    VkBuffer counters = VK_NULL_HANDLE;
    VmaAllocation counters_allocation = nullptr;
    std::shared_ptr<vk::Buffer> counters_read[kFramesInFlight];
    bool counters_bound = false;
    unsigned counter_words = kCounters;  // filled and copied: kCounterWords while the occluder bins count
    // The timed stretch (time_mark): two timestamps a frame slot (none: no measure).
    VkQueryPool times = VK_NULL_HANDLE;
    bool timed[kFramesInFlight][kTimedStretches]{};
    // The async submission's two timestamps a frame slot, past the stretches' in `times` (kAsyncTimesFirst + slot * 2),
    // written on the async queue's own commands: on the device's one time domain, as the graphics queue's are.
    bool async_timed[kFramesInFlight]{};
    static constexpr std::uint32_t kAsyncTimesFirst = 2u * kTimedStretches * kFramesInFlight;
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
    // Programs of their own layout (make_program): a descriptor set layout a register space, a pipeline layout and
    // pipeline each; the immutable samplers (linear: clamped, wrapped); the names refused, told once each.
    struct Program {
        std::array<VkDescriptorSetLayout, kProgramSpaces> sets{};
        std::uint32_t set_count = 0u;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        std::vector<ProgramBinding> bindings;
    };
    std::vector<Program> programs;
    std::vector<std::string> program_refused;
    const char* program_check_told = nullptr;  // the last refused dispatch's reason told (once until another)
    VkSampler program_samplers[2]{};
    // Their images: the image, its views made so far (kept with it), whether it is in the general layout yet, and
    // whether its format lets programs write it.
    struct ProgramImage {
        struct View {
            VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D;
            std::uint32_t first = 0u, count = 0u, layer = 0u, layers = 0u;
            VkImageView view = VK_NULL_HANDLE;
        };
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        ProgramImageDesc desc;
        VkFormat format = VK_FORMAT_UNDEFINED;
        std::uint64_t bytes = 0u;
        bool general = false;
        bool storage = false;
        std::vector<View> views;
    };
    std::vector<ProgramImage> program_images;
    std::vector<VkDescriptorPool> program_pools[kFramesInFlight];
    std::size_t program_pool_at[kFramesInFlight]{};
    // Whether a program wrote since the last memory dependency after programs, the graphics and async streams' each
    // (rt_vk_backend.h vk_async::Written): which one begin() named.
    vk_async::Written program_written;
    [[nodiscard]] VkImageView program_view(ProgramImage& image, VkImageViewType type, std::uint32_t first, std::uint32_t count,
                                           std::uint32_t layer, std::uint32_t layers);
    void program_general(ProgramImage& image);
    void destroy_program_image(ProgramImage& image) noexcept;
    void destroy_program(Program& program) noexcept;
    [[nodiscard]] VkDescriptorSet allocate_program_set(VkDescriptorSetLayout set_layout_of);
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
    std::vector<std::uint32_t> buffers_apart;    // u9 written by passes that each take a range of their own (PassBinds::write_apart)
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
    // The device's address of the input's indices (0: none): in a buffer of the tracer's (a water ring's, named by
    // buffer_address) the address is the device's already, as the walk's instances are (build_scene); else it is the
    // renderer's own, resolved to the device's.
    [[nodiscard]] std::uint64_t index_address(const TriangleInput& input) const;
};

namespace {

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
    case ImageFormat::Rg32f: return VK_FORMAT_R32G32_SFLOAT;
    case ImageFormat::R16ui: return VK_FORMAT_R16_UINT;
    case ImageFormat::R11g11b10f: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case ImageFormat::R32f: return VK_FORMAT_R32_SFLOAT;
    case ImageFormat::Rg8: return VK_FORMAT_R8G8_UNORM;
    case ImageFormat::Rgba16: return VK_FORMAT_R16G16B16A16_UNORM;
    case ImageFormat::Rg16: return VK_FORMAT_R16G16_UNORM;
    }
    return VK_FORMAT_UNDEFINED;
}

constexpr ImageFormat kImageFormats[] = {ImageFormat::Rgba8, ImageFormat::Rgba16f, ImageFormat::Rg16f,   ImageFormat::R16f,
                                         ImageFormat::R8,    ImageFormat::Rgb10a2, ImageFormat::Rgba32f, ImageFormat::Rgba32ui,
                                         ImageFormat::Rg32ui, ImageFormat::R32ui,   ImageFormat::R32f};
// The tracer's own formats (every one written and sampled by its passes, asked at the start); Rg32f and R16ui are the
// programs' (make_program_image asks for what each image needs as it is made), and those after R32f the denoiser plug-in's (make_image asks).
static_assert(std::size(kImageFormats) == static_cast<std::size_t>(ImageFormat::R32ui) + 2u, "every tracer ImageFormat once");

constexpr VkFormatFeatureFlags kStoredAndSampled = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
bool stores_and_samples(ImageFormat format) {
    VkFormatProperties formats{};
    vkGetPhysicalDeviceFormatProperties(vk::Context::get().physical_device(), format_of(format), &formats);
    return (formats.optimalTilingFeatures & kStoredAndSampled) == kStoredAndSampled;
}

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
        shared = shared || (mark(write) & (binds.write_apart ? kRead : kWritten | kRead)) != 0u;
        copied = copied || (mark(write) & kCopied) != 0u;  // a copy read it: the write waits for the copy
    }
    if (binds.write_buffer != kNoBuffer) {
        shared = shared || std::find(buffers_written.begin(), buffers_written.end(), binds.write_buffer) != buffers_written.end() ||
                 (!binds.write_apart && std::find(buffers_apart.begin(), buffers_apart.end(), binds.write_buffer) != buffers_apart.end());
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
        std::vector<std::uint32_t>& list = binds.write_apart ? buffers_apart : buffers_written;
        if (std::find(list.begin(), list.end(), binds.write_buffer) == list.end()) {
            list.push_back(binds.write_buffer);
        }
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
    buffers_apart.clear();
    textures_written.clear();
    counters_copied = counters_copied && !copies;
}

VkDescriptorSet Backend::State::allocate_set() {
    constexpr std::uint32_t kSets = 256u;
    std::vector<VkDescriptorPool>& slot_pools = pools[frame_slot];
    std::size_t& at = pool_at[frame_slot];
    for (unsigned tries = 0; tries < 64u; ++tries, ++at) {
        if (at == slot_pools.size()) {
            // Each type as many times as a pass's set holds it (rt_vk_backend.h), and the fixed sampler.
            using vk_pass::count_of;
            const VkDescriptorPoolSize sizes[] = {
                {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kSets * count_of(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)},
                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSets * count_of(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)},
                {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSets * count_of(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)},
                {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSets * count_of(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)},
                {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSets * count_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)},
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
        info.pSetLayouts = &set->set_layout;
        VkDescriptorSet made = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(device, &info, &made) == VK_SUCCESS) {
            return made;
        }
    }
    return VK_NULL_HANDLE;
}

bool Backend::State::make_passes() {
    const bool taken = set != nullptr;  // the one left by a start turned off (Backend::start): its sampler and layout as they are
    if (!taken) {
        set = std::make_unique<PassSet>();
        set->device = device;
        // The renderer's pipeline cache (written to its file): a later start, or ray tracing turned on again, loads a pass from
        // it instead of compiling it, whatever the driver's own disk cache holds.
        set->cache = vk::shared_pipeline_cache();
    }
    // The pass slots in their order (rt_vk_backend.h), then the fixed sampler.
    VkDescriptorSetLayoutBinding bindings[vk_pass::kSlotCount + 1u]{};
    std::uint32_t count = 0u;
    for (const vk_pass::Slot& slot : vk_pass::slots()) {
        bindings[count++] = {slot.binding, slot.type, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    // s0: one sampler for the renderer's textures (linear, repeating), fixed in the layout.
    VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.maxLod = VK_LOD_CLAMP_NONE;
    if (!taken && vkCreateSampler(device, &sampler_info, nullptr, &set->sampler) != VK_SUCCESS) {
        set->sampler = VK_NULL_HANDLE;
        return false;
    }
    bindings[count++] = {vk_pass::kSamplerBinding, VK_DESCRIPTOR_TYPE_SAMPLER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, &set->sampler};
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
    if (!taken && vkCreateDescriptorSetLayout(device, &set_info, nullptr, &set->set_layout) != VK_SUCCESS) {
        set->set_layout = VK_NULL_HANDLE;
        return false;
    }
    // Every slot of a pass's set in one call (dispatch), in place of a write per slot built and checked on each one.
    const std::array<VkDescriptorUpdateTemplateEntry, vk_pass::kSlotCount> entries = vk_pass::template_entries();
    VkDescriptorUpdateTemplateCreateInfo template_info{VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO};
    template_info.descriptorUpdateEntryCount = static_cast<std::uint32_t>(entries.size());
    template_info.pDescriptorUpdateEntries = entries.data();
    template_info.templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET;
    template_info.descriptorSetLayout = set->set_layout;
    if (vkCreateDescriptorUpdateTemplate == nullptr ||
        vkCreateDescriptorUpdateTemplate(device, &template_info, nullptr, &set_template) != VK_SUCCESS) {
        set_template = VK_NULL_HANDLE;
        return false;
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
                                               std::uint64_t indices, VkAccelerationStructureTrianglesOpacityMicromapEXT& omm,
                                               VkMicromapUsageEXT& usage, std::uint64_t omm_indices) {
    VkAccelerationStructureGeometryKHR g{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    // Opaque here; an instance whose material tests alpha says so itself.
    g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR | (input.once ? VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR : 0u);
    g.geometry.triangles = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
    g.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    g.geometry.triangles.vertexData.deviceAddress = own != 0u ? own + input.positions : device_address(device, input.positions);
    g.geometry.triangles.vertexStride = input.position_stride;
    g.geometry.triangles.maxVertex = input.vertex_count != 0u ? input.vertex_count - 1u : 0u;
    g.geometry.triangles.indexType = input.indices == 0u ? VK_INDEX_TYPE_NONE_KHR : input.index_bytes == 2u ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    if (input.indices != 0u) {
        g.geometry.triangles.indexData.deviceAddress = indices;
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

std::uint64_t Backend::State::index_address(const TriangleInput& input) const {
    if (input.indices == 0u) {
        return 0u;
    }
    for (const OwnBuffer& own : buffers) {
        if (own.buffer != VK_NULL_HANDLE && input.indices >= own.address && input.indices < own.address + own.bytes) {
            return input.indices;
        }
    }
    return device_address(device, input.indices);
}

Backend::Backend() = default;

Backend::~Backend() { stop(); }

bool Backend::started() const noexcept { return state_ != nullptr; }

bool Backend::failed() const noexcept { return state_ != nullptr && (state_->failed || (state_->set != nullptr && state_->set->maker.result() < 0)); }

bool Backend::poll() noexcept {
    if (state_ == nullptr || state_->running) {
        return state_ != nullptr;
    }
    (void)state_->set->maker.resume();  // those left out while ray tracing was off
    if (state_->set->maker.result() <= 0) {
        return false;  // still making, or refused (failed)
    }
    state_->set->maker.wait();
    std::fprintf(stderr, "[rt] passes: %u pipelines made after the start in %.1f ms, %u at their first use\n", state_->set->making_count,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state_->set->making_since).count(),
                 state_->set->making_later);
    state_->running = true;
    note_backend_started();
    return true;
}

// The device goes, lost: a pass still in the driver is not waited for (23 s of a cold compile held the game, F-027). Its set,
// and the device under it, go behind the new device's start.
void rt_release_left() noexcept {
    PassSet* const left = std::exchange(g_left, nullptr);
    if (left != nullptr && left->maker.busy()) {
        vk::Context::get().retire_with([left] { delete left; });  // (its end waits for its threads)
    } else {
        delete left;
    }
}
void Backend::wait() noexcept {
    if (state_ != nullptr) {
        state_->set->maker.wait();
    }
}

std::uint32_t Backend::make_every_pass() {
    std::uint32_t missing = 0u;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        if (index == static_cast<unsigned>(RtShader::Probe) || (index == static_cast<unsigned>(RtShader::Omm) && (state_ == nullptr || !state_->micromaps))) {
            continue;  // shaders_load's own layout; the micromaps' pass on a device without them
        }
        if (state_ == nullptr) {
            ++missing;
            continue;
        }
        state_->set->maker.wait();
        if (state_->set->pipelines[index] == VK_NULL_HANDLE && !state_->set->make_pipeline(index)) {
            ++missing;
        }
    }
    return missing;
}

// --diagnostics rt-cold-pipelines: the pass's code with a string of this run's own in its debug part (OpString), which no
// instruction reads. A driver's cache holds a pipeline by its code, so every pass compiles, and the player's cached
// pipelines stay where they are (Direct3D 12's way: a sampler no shader reads, rt_backend_d3d12.cpp). Where the driver
// reads a switch for its cache, vk_context.cpp sets that too; NVIDIA's on Windows reads none. Empty: not a module.
static std::vector<std::uint32_t> cold_code(const RtShaderBytes& code) {
    constexpr std::size_t kHeader = 5u;
    constexpr std::uint32_t kOpString = 7u, kOpExtension = 10u, kOpExtInstImport = 11u, kOpMemoryModel = 14u, kOpEntryPoint = 15u,
                            kOpExecutionMode = 16u, kOpCapability = 17u, kOpExecutionModeId = 331u;
    // One number for the whole process, as Direct3D 12's: a start's passes and a later start's are the same pipelines.
    static const std::uint64_t run = static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    std::vector<std::uint32_t> words(code.size / 4u);
    if (words.size() <= kHeader) {
        return {};
    }
    std::memcpy(words.data(), code.data, words.size() * 4u);
    // The debug part begins after the capabilities, extensions, imports, memory model, entry points and modes.
    std::size_t at = kHeader;
    while (at < words.size()) {
        const std::uint32_t op = words[at] & 0xFFFFu, count = words[at] >> 16u;
        if (count == 0u || (op != kOpExtension && op != kOpExtInstImport && op != kOpMemoryModel && op != kOpEntryPoint &&
                            op != kOpExecutionMode && op != kOpCapability && op != kOpExecutionModeId)) {
            break;
        }
        at += count;
    }
    char text[20]{};  // sixteen digits and the string's end, in whole words
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(run));
    std::uint32_t line[7] = {7u << 16u | kOpString, words[3]++};  // the module's id bound: one more id
    std::memcpy(&line[2], text, sizeof(text));
    words.insert(words.begin() + static_cast<std::ptrdiff_t>(std::min(at, words.size())), std::begin(line), std::end(line));
    return words;
}

bool PassSet::make_pipeline(unsigned index) {
    if (refused[index] || layout == VK_NULL_HANDLE) {
        return false;  // no layout yet is no refusal: the passes are made with it (make_pipelines)
    }
    const RtShaderBytes code = rt_shader(static_cast<RtShader>(index));
    VkShaderModule module = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = code.size;
    module_info.pCode = static_cast<const std::uint32_t*>(code.data);
    const bool cold = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseColdPipelines);
    const std::vector<std::uint32_t> own = cold ? cold_code(code) : std::vector<std::uint32_t>{};
    if (!own.empty()) {
        module_info.codeSize = own.size() * 4u;
        module_info.pCode = own.data();
    }
    bool made = code.size != 0u && create_module(device, &module_info, nullptr, &module) == VK_SUCCESS;
    if (made) {
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = module;
        info.stage.pName = "main";
        info.layout = layout;
        // --diagnostics memory: what the driver takes for itself with each pass, which no allocation of ours names (its shaders'
        // working memory). One pass at a time then, so that a step is one pass's.
        const bool weighed = ::galaxy::diagnosing(::galaxy::kDiagnoseMemory);
        static std::mutex one_at_a_time;
        std::unique_lock<std::mutex> alone(one_at_a_time, std::defer_lock);
        std::uint64_t before = 0u;
        if (weighed) {
            alone.lock();
            before = vk::Context::get().driver_usage_now();
        }
        const auto began = std::chrono::steady_clock::now();
        made = create_pipelines(device, cold ? VK_NULL_HANDLE : cache, 1u, &info, nullptr, &pipelines[index]) == VK_SUCCESS;
        if (weighed) {
            const std::uint64_t after = vk::Context::get().driver_usage_now();
            std::fprintf(stderr, "[vram] pass %s: the driver's usage %.1f -> %.1f MB\n", kRtShaderNames[index],
                         static_cast<double>(before) / 1048576.0, static_cast<double>(after) / 1048576.0);
            alone.unlock();
        }
        destroy_module(device, module, nullptr);
        if (made) {
            rt_note_slow_pass(index, began);
            ::galaxy::bench::note_pipeline(kRtShaderNames[index], ::galaxy::bench::PipelineSet::Tracer, began, !cold);
        }
    }
    if (!made) {
        pipelines[index] = VK_NULL_HANDLE;
        refused[index] = true;
        std::fprintf(stderr, "[rt] pass %u: the driver refused its pipeline\n", index);
    }
    return made;
}

bool PassSet::make_code_samplers() {
    for (unsigned i = 0; i < 2u; ++i) {
        if (code_samplers[i] != VK_NULL_HANDLE) {
            continue;
        }
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter = info.minFilter = i == 0u ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(device, &info, nullptr, &code_samplers[i]) != VK_SUCCESS) {
            code_samplers[i] = VK_NULL_HANDLE;
            return false;
        }
    }
    return true;
}

void PassSet::make_code(unsigned at) {
    CodeProgram& program = codes[at];
    const ProgramCode& code = program.code;
    const auto refuse = [&](std::string_view why) {
        std::fprintf(stderr, "[rt] program %s: %.*s\n", code.name, static_cast<int>(why.size()), why.data());
    };
    if (const std::string_view fault = program_code_fault(code); !fault.empty()) {
        return refuse(fault);
    }
    if (code.picture_space + code.other_space != 1u || code.bytes.size() % 4u != 0u || code_samplers[1] == VK_NULL_HANDLE) {
        return refuse("its sets, its code or its samplers cannot be bound");
    }
    std::vector<VkDescriptorSetLayoutBinding> slots;
    const auto slot = [&slots](std::uint32_t binding, VkDescriptorType type, const VkSampler* sampler_of) {
        VkDescriptorSetLayoutBinding one{};
        one.binding = binding;
        one.descriptorType = type;
        one.descriptorCount = 1u;
        one.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        one.pImmutableSamplers = sampler_of;
        slots.push_back(one);
    };
    const auto set_of = [&](std::uint32_t number) {
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = static_cast<std::uint32_t>(slots.size());
        info.pBindings = slots.data();
        const bool made = create_set_layout(device, &info, nullptr, &program.sets[number]) == VK_SUCCESS;
        slots.clear();
        return made;
    };
    for (std::uint32_t i = 0; i < code.reads; ++i) {
        slot(code.read_at + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, nullptr);
    }
    for (std::uint32_t i = 0; i < code.writes; ++i) {
        slot(code.write_at + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr);
    }
    bool made = set_of(code.picture_space);
    slot(code.constants_at, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr);
    slot(code.sampler_at, VK_DESCRIPTOR_TYPE_SAMPLER, &code_samplers[0]);
    slot(code.sampler_at + 1u, VK_DESCRIPTOR_TYPE_SAMPLER, &code_samplers[1]);
    made = made && set_of(code.other_space);
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 2u;
    layout_info.pSetLayouts = program.sets;
    if (!made || create_layout(device, &layout_info, nullptr, &program.layout) != VK_SUCCESS) {
        program.layout = VK_NULL_HANDLE;
        return refuse("its layout was refused");
    }
    // (The words of a module are read as 32 bits: the plug-in's bytes may lie anywhere.)
    std::vector<std::uint32_t> words(code.bytes.size() / 4u);
    std::memcpy(words.data(), code.bytes.data(), code.bytes.size());
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = code.bytes.size();
    module_info.pCode = words.data();
    VkShaderModule module = VK_NULL_HANDLE;
    if (create_module(device, &module_info, nullptr, &module) != VK_SUCCESS) {
        return refuse("its shader module was refused");
    }
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = module;
    info.stage.pName = code.entry;
    info.layout = program.layout;
    const bool cold = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseColdPipelines);
    const auto began = std::chrono::steady_clock::now();
    made = create_pipelines(device, cold ? VK_NULL_HANDLE : cache, 1u, &info, nullptr, &program.pipeline) == VK_SUCCESS;
    destroy_module(device, module, nullptr);
    if (!made) {
        program.pipeline = VK_NULL_HANDLE;
        return refuse("the driver refused its pipeline");
    }
    ::galaxy::bench::note_pipeline(code.name, ::galaxy::bench::PipelineSet::Tracer, began, !cold);
}

// Every pass's pipeline, made with the passes' layout (a pass's first use in a frame never waits on the driver's
// compile): at the start, and again only should the renderer's image set layout change (begin). The reference's
// (rt_shader_made_on_first_use) are made at their first dispatch instead, unless a diagnostic draws them
// (rt_shader_made_at_start). False at the first pass refused.
bool Backend::State::make_pipelines(bool behind) {
    const auto making = std::chrono::steady_clock::now();
    unsigned later = 0u;
    std::vector<unsigned> passes;
    const bool reference_drawn = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseReference | ::galaxy::kRtDiagnosePaths);
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        if (index == static_cast<unsigned>(RtShader::Omm) && !micromaps) {
            continue;
        }
        if (index == static_cast<unsigned>(RtShader::Probe)) {
            continue;  // shaders_load's own layout (its u0 a buffer, not the passes' image): never a pass
        }
        if (!rt_shader_made_at_start(static_cast<RtShader>(index), reference_drawn)) {
            ++later;
            continue;
        }
        if (set->pipelines[index] == VK_NULL_HANDLE) {
            passes.push_back(index);
        }
    }
    // The programs from outside once, whatever becomes of the renderer's image set.
    constexpr unsigned kPassCount = static_cast<unsigned>(RtShader::Count);
    if (set->code_count == 0u && set->make_code_samplers()) {
        set->code_count = static_cast<unsigned>(std::min<std::size_t>(g_start_codes.size(), kStartCodesMost));
        for (unsigned at = 0; at < set->code_count; ++at) {
            set->codes[at].code = g_start_codes[at];
            passes.push_back(kPassCount + at);
        }
    }
    const auto make = [of = set.get()](unsigned index) {
        if (index < kPassCount) {
            return of->make_pipeline(index);
        }
        of->make_code(index - kPassCount);
        return true;  // (a refused one is told: the tracer runs without the plug-in)
    };
    // Side by side (rt_make_each): each pass's module and pipeline its own; the start's on threads of their own.
    const auto made = static_cast<unsigned>(passes.size());
    if (behind) {
        set->making_since = making;
        set->making_count = made;
        set->making_later = later;
        set->maker.begin(std::move(passes), make);
        return true;
    }
    if (!rt_make_each(passes, make)) {
        return false;  // (make_pipeline named the pass)
    }
    std::fprintf(stderr, "[rt] passes: %u pipelines made in %.1f ms, %u at their first use\n", made,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - making).count(), later);
    return true;
}

bool Backend::State::use_images_layout(VkDescriptorSetLayout image_set_layout, bool behind) {
    // The pipelines and the layout made with an earlier image set layout go (after the GPU's use of them).
    for (VkPipeline& pipeline : set->pipelines) {
        if (pipeline != VK_NULL_HANDLE) {
            const VkPipeline old = pipeline;
            vk::Context::get().defer([device = device, old] { vkDestroyPipeline(device, old, nullptr); });
            pipeline = VK_NULL_HANDLE;
        }
    }
    if (set->layout != VK_NULL_HANDLE) {
        const VkPipelineLayout old = set->layout;
        vk::Context::get().defer([device = device, old] { vkDestroyPipelineLayout(device, old, nullptr); });
        set->layout = VK_NULL_HANDLE;
    }
    set->images_layout = image_set_layout;
    // A refusal was the driver's over the old layout: each pass is asked again with this one.
    std::fill(std::begin(set->refused), std::end(set->refused), false);
    const VkDescriptorSetLayout sets[2] = {set->set_layout, image_set_layout};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 2u;
    layout_info.pSetLayouts = sets;
    if (vkCreatePipelineLayout(device, &layout_info, nullptr, &set->layout) != VK_SUCCESS) {
        set->layout = VK_NULL_HANDLE;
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
    constexpr std::uint32_t kStorageBuffers = vk_pass::count_of(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    static_assert(kStorageBuffers == kPassBuffers + 2u + kPassMeshBuffers + 4u, "every storage buffer slot counted");
    // Work groups: rt_omm.hlsl [numthreads(256, 1, 1)] and rt_sun.hlsl [numthreads(16, 16, 1)] are above the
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
        if (!stores_and_samples(format)) {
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
    // On again while the passes of the start before were being made: the same ones go on, over their own layouts.
    const bool taken = g_left != nullptr && g_left->device == device &&
                       g_left->images_layout == static_cast<VkDescriptorSetLayout>(texture_layout) && g_left->maker.result() >= 0;
    if (taken) {
        state->set.reset(std::exchange(g_left, nullptr));
    }
    delete std::exchange(g_left, nullptr);
    if (!state->make_passes()) {
        stop();
        return false;
    }
    state->micromaps = galaxy::render::rt_caps().micromaps && context.pipeline_barrier2() != nullptr && vkCreateMicromapEXT != nullptr &&
                       vkCmdBuildMicromapsEXT != nullptr && vkGetMicromapBuildSizesEXT != nullptr;
    if (context.properties().limits.timestampComputeAndGraphics == VK_TRUE) {
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = State::kAsyncTimesFirst + 2u * kFramesInFlight;
        if (vkCreateQueryPool(state->device, &info, nullptr, &state->times) != VK_SUCCESS) {
            state->times = VK_NULL_HANDLE;
        }
    }
    if (taken) {
        state->set->maker.take_up();
        std::fprintf(stderr, "[rt] passes: on again while they are being made: the same ones go on\n");
        return true;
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
    state_->drop_async();
    for (std::uint32_t heap = 0; heap < state_->heaps.size(); ++heap) {
        free_heap(heap);
    }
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
    if (state_->set_template != VK_NULL_HANDLE) {
        vkDestroyDescriptorUpdateTemplate(state_->device, state_->set_template, nullptr);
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
    for (State::ProgramImage& image : state_->program_images) {
        state_->destroy_program_image(image);
    }
    for (State::Program& program : state_->programs) {
        state_->destroy_program(program);
    }
    for (const VkSampler sampler : state_->program_samplers) {
        if (sampler != VK_NULL_HANDLE) {
            vkDestroySampler(state_->device, sampler, nullptr);
        }
    }
    for (const std::vector<VkDescriptorPool>& slot_pools : state_->program_pools) {
        for (const VkDescriptorPool pool : slot_pools) {
            vkDestroyDescriptorPool(state_->device, pool, nullptr);
        }
    }
    if (state_->running) {
        note_backend_stopped();
    }
    // Passes still being made are never waited for: the render thread goes on (a compile cannot be cut short).
    if (state_->set != nullptr) {
        state_->set->maker.let_go();
        if (state_->set->maker.busy()) {
            std::fprintf(stderr, "[rt] passes: off while they are being made: those begun go on behind, the rest are left out\n");
            delete std::exchange(g_left, state_->set.release());  // (none was there: each start takes or frees the one left)
        }
    }
    delete state_;
    state_ = nullptr;
}

BuildSizes Backend::sizes(const TriangleInput& input, BuildKind kind) const {
    VkAccelerationStructureTrianglesOpacityMicromapEXT omm{};
    VkMicromapUsageEXT usage{};
    const VkAccelerationStructureGeometryKHR geometry = geometry_of(state_->device, input, state_->own_address(input),
                                                                    state_->index_address(input), omm, usage, state_->micromap_indices(input));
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
    for (const VkDescriptorPool pool : state_->program_pools[state_->frame_slot]) {
        vkResetDescriptorPool(state_->device, pool, 0u);
    }
    state_->program_pool_at[state_->frame_slot] = 0u;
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
    // The async queue's commands are its own stream: the submission before them is waited for (end_async), and what the
    // graphics stream depended on orders nothing there.
    const bool async_stream = s.async_open && s.commands != VK_NULL_HANDLE && s.commands == s.async_commands[s.async_slot];
    s.program_written.use(async_stream ? vk_async::Stream::Async : vk_async::Stream::Graphics);
    if (!async_stream && !s.joined && s.commands != VK_NULL_HANDLE) {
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
        // (Not while the start's pipelines are being made: they are made with the start's layout, and a change after
        // is met here at the first begin once they are.)
        if (s.running && !s.failed && s.set->images_layout != images_layout && !s.use_images_layout(images_layout)) {
            s.failed = true;  // the caller stops the tracer (Backend::failed)
        }
    }
}

void Backend::end() noexcept {}  // (Vulkan's commands are the renderer's own: nothing to close)

void Backend::build(const TriangleInput& input, BuildKind kind, const Structure& to, const Range& scratch, bool refit) {
    VkAccelerationStructureTrianglesOpacityMicromapEXT omm{};
    VkMicromapUsageEXT usage{};
    const VkAccelerationStructureGeometryKHR geometry = geometry_of(state_->device, input, state_->own_address(input),
                                                                    state_->index_address(input), omm, usage, state_->micromap_indices(input));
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
    if (width == 0u || height == 0u || (std::find(std::begin(kImageFormats), std::end(kImageFormats), format) == std::end(kImageFormats) && !stores_and_samples(format))) {
        return kNoImage;  // (of the tracer's own formats start has asked)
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
        if (image < state_->image_heap.size()) {
            state_->image_heap[image] = kNoHeap;
        }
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
            live.image_bytes += image->allocation_bytes;  // 0 for a placed image: its memory is its heap's
        }
    }
    for (const State::Heap& heap : state_->heaps) {
        if (heap.allocation != nullptr) {
            ++live.heaps;
            live.heap_bytes += heap.bytes;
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

void* Backend::image_to_write(std::uint32_t image) {
    if (image >= state_->images.size() || state_->images[image] == nullptr) {
        return nullptr;
    }
    vk::Texture& texture = *state_->images[image];
    image_to(state_->commands, texture, VK_IMAGE_LAYOUT_GENERAL);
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
    if (!s.running || index >= static_cast<unsigned>(RtShader::Count) || s.set->refused[index] || groups_x == 0u || groups_y == 0u ||
        s.set->layout == VK_NULL_HANDLE || s.texture_set == VK_NULL_HANDLE) {
        return false;
    }
    if (s.set->pipelines[index] == VK_NULL_HANDLE && !s.set->make_pipeline(index)) {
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
    // Every slot starts empty: a null descriptor of its type (the device has them: rt_caps.h empty_slots), as Direct3D
    // 12's null views, which read zero. Left alone a slot would hold what an earlier set in the reset pool left there, a
    // buffer or image freed since among it. Then each slot the pass binds, at its place (rt_vk_backend.h fill), and the
    // whole set in one call through the template.
    std::array<vk_pass::Descriptor, vk_pass::kSlotCount> descriptors;
    vk_pass::fill(
        descriptors, binds,
        [&](std::uint32_t image, VkImageView& view, VkImageLayout& layout) {
            const vk::Texture* const texture = image_of(image);
            if (texture == nullptr) {
                return false;
            }
            view = texture->view;
            layout = texture->layout;
            return true;
        },
        [&](std::uint32_t buffer, VkDescriptorBufferInfo& info) {
            if (buffer >= s.buffers.size() || s.buffers[buffer].buffer == VK_NULL_HANDLE) {
                return false;
            }
            const State::OwnBuffer& own = s.buffers[buffer];
            info = {own.buffer, own.offset, own.bytes};
            return true;
        },
        [](const BufferView& view) -> VkDescriptorBufferInfo {
            const vk::Context::BufferOffset at = vk::Context::get().resolve(view.at);
            return {at.buffer, at.offset, view.bytes};
        },
        VkDescriptorBufferInfo{s.counters, 0u, kCountersBytes});
    vkUpdateDescriptorSetWithTemplate(s.device, set, s.set_template, descriptors.data());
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
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, s.set->pipelines[index]);
    const VkDescriptorSet sets[2] = {set, s.texture_set};
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, s.set->layout, 0u, 2u, sets, 0u, nullptr);
    if (binds.groups < s.buffers.size()) {
        vkCmdDispatchIndirect(commands, s.buffers[binds.groups].buffer, s.buffers[binds.groups].offset + binds.groups_at);
    } else {
        vkCmdDispatch(commands, groups_x, groups_y, 1u);
    }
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
void Backend::prepare(const PassBinds*, std::size_t, std::span<const ImageUse>) {}
void Backend::change(std::span<const ImageUse>) {}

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
    return timestamp_ticks(ticks[0], ticks[1], vk::Context::get().timestamp_valid_bits()).value_or(0u);
}

std::uint64_t Backend::timed_since(unsigned from, unsigned to, unsigned frame_slot) const {
    const State& s = *state_;
    const unsigned slot = frame_slot % kFramesInFlight;
    if (s.times == VK_NULL_HANDLE || from >= kTimedStretches || to >= kTimedStretches || !s.timed[slot][from] || !s.timed[slot][to]) {
        return ~std::uint64_t{0};
    }
    std::uint64_t first = 0u, last = 0u;
    if (vkGetQueryPoolResults(s.device, s.times, (slot * kTimedStretches + from) * 2u, 1u, sizeof(first), &first, sizeof(first),
                              VK_QUERY_RESULT_64_BIT) != VK_SUCCESS ||
        vkGetQueryPoolResults(s.device, s.times, (slot * kTimedStretches + to) * 2u + 1u, 1u, sizeof(last), &last, sizeof(last),
                              VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
        return ~std::uint64_t{0};
    }
    return timestamp_ticks(first, last, vk::Context::get().timestamp_valid_bits()).value_or(~std::uint64_t{0});
}

bool Backend::queue_times(unsigned frame_slot, void*, QueueTimes& out) const {
    State& s = *state_;
    const unsigned slot = frame_slot % kFramesInFlight;
    out = {};
    const double ms_tick = ms_per_tick();
    if (s.times == VK_NULL_HANDLE || !s.timed[slot][kTimedTracer] || ms_tick <= 0.0) {
        return false;
    }
    std::uint64_t graphics[2]{};
    if (vkGetQueryPoolResults(s.device, s.times, (slot * kTimedStretches + kTimedTracer) * 2u, 2u, sizeof(graphics), graphics,
                              sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS ||
        graphics[1] <= graphics[0]) {
        return false;
    }
    // Both queues' timestamps count the device's one clock (VK_TIME_DOMAIN_DEVICE_KHR): taken from the graphics
    // stretch's first, so the milliseconds stay small.
    const std::uint64_t base = graphics[0];
    const auto ms_of = [&](std::uint64_t ticks) { return static_cast<double>(static_cast<std::int64_t>(ticks - base)) * ms_tick; };
    out.graphics_begin_ms = 0.0;
    out.graphics_end_ms = ms_of(graphics[1]);
    if (s.async_timed[slot]) {
        s.async_timed[slot] = false;
        std::uint64_t async[2]{};
        out.async = vkGetQueryPoolResults(s.device, s.times, State::kAsyncTimesFirst + slot * 2u, 2u, sizeof(async), async,
                                          sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
                    async[1] > async[0];
        if (out.async) {
            out.async_begin_ms = ms_of(async[0]);
            out.async_end_ms = ms_of(async[1]);
        }
    }
    return true;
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
                        VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |  // PassBinds::groups
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT;      // make_filled_buffer's copy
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

std::uint32_t Backend::make_filled_image(ImageFormat format, std::uint32_t width, std::uint32_t height,
                                         std::span<const std::uint8_t> texels, const char* name) {
    State& s = *state_;
    const std::uint64_t row = std::uint64_t{width} * image_texel_bytes(format);
    if (width == 0u || height == 0u || texels.size() != row * height || s.commands == VK_NULL_HANDLE) {
        return kNoImage;
    }
    std::shared_ptr<vk::Buffer> upload =
        vk::Context::get().create_buffer(texels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "Nebula RT Upload", vk::BufferPlace::Host);
    if (upload == nullptr || upload->mapped == nullptr) {
        return kNoImage;
    }
    std::memcpy(upload->mapped, texels.data(), texels.size());
    // make_image's usage and a copy's destination.
    std::shared_ptr<vk::Texture> image = vk::Context::get().create_texture(
        width, height, 1u, format_of(format),
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, name);
    if (image == nullptr) {
        return kNoImage;
    }
    image_to(s.commands, *image, VK_IMAGE_LAYOUT_GENERAL);  // a copy's destination in the general layout, as passes take it
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1u;
    region.imageExtent = {width, height, 1u};
    vkCmdCopyBufferToImage(s.commands, upload->buffer, image->image, VK_IMAGE_LAYOUT_GENERAL, 1u, &region);
    // The copy before any pass that reads the image after it.
    VkMemoryBarrier copied{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    copied.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    copied.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u, &copied, 0u, nullptr,
                         0u, nullptr);
    s.uploads.emplace_back(s.frames, std::move(upload));
    for (std::uint32_t i = 0; i < s.images.size(); ++i) {
        if (s.images[i] == nullptr) {
            s.images[i] = std::move(image);
            return i;
        }
    }
    s.images.push_back(std::move(image));
    return static_cast<std::uint32_t>(s.images.size() - 1u);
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
    return state_ != nullptr && state_->micromaps && state_->set->pipelines[static_cast<unsigned>(RtShader::Omm)] != VK_NULL_HANDLE;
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
// The instances pass writes the rows Direct3D 12 and Vulkan build from (rt_scene.h Instance).
InstanceForm Backend::instance_form() const noexcept { return InstanceForm::Rows; }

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
    // Read by the structures' builds, by passes (the radiance cache's tables) or as a dispatch's groups.
    constexpr VkPipelineStageFlags kReaders = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                              VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
    constexpr VkAccessFlags kReads = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    barrier.srcAccessMask = builds ? VK_ACCESS_SHADER_WRITE_BIT : kReads;
    barrier.dstAccessMask = builds ? kReads : VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(state_->commands,
                         builds ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : kReaders,
                         builds ? kReaders : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u,
                         &barrier, 0u, nullptr, 0u, nullptr);
    state_->buffers[buffer].for_builds = builds;
}

// A storage buffer's view starts at a multiple of the device's alignment (256 bytes covers every device).
BufferView Backend::view_of(gpu::Address at, std::uint64_t bytes, std::uint32_t& offset) const {
    const vk::Context::BufferOffset place = vk::Context::get().resolve(at);
    offset = static_cast<std::uint32_t>(place.offset % kRangeAlign);
    return {at - offset, bytes + offset};
}

namespace {

// The image make_image would make (2D: storage, sampled, copied from; 3D: storage, sampled), not yet bound to memory.
VkImageCreateInfo placed_image_info(ImageFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t depth) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = depth > 1u ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = format_of(format);
    info.extent = {width, height, depth > 1u ? depth : 1u};
    info.mipLevels = 1u;
    info.arrayLayers = 1u;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = depth > 1u ? VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
                            : VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    return info;
}

// What such an image asks of memory: made, asked and let go.
bool image_requirements(VkDevice device, const VkImageCreateInfo& info, VkMemoryRequirements& out) {
    VkImage image = VK_NULL_HANDLE;
    if (vkCreateImage(device, &info, nullptr, &image) != VK_SUCCESS) {
        return false;
    }
    vkGetImageMemoryRequirements(device, image, &out);
    vkDestroyImage(device, image, nullptr);
    return true;
}

}  // namespace

ImageFootprint Backend::image_footprint(ImageFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t depth) const {
    VkMemoryRequirements needs{};
    if (state_ == nullptr || width == 0u || height == 0u ||
        !image_requirements(state_->device, placed_image_info(format, width, height, depth), needs)) {
        return {};
    }
    return {needs.size, needs.alignment};
}

bool Backend::heap_ready(std::uint64_t) { return true; }
bool Backend::sizes_ready() const { return true; }

std::uint32_t Backend::make_heap(std::uint64_t bytes, const char* name) {
    if (state_ == nullptr || bytes == 0u) {
        return kNoHeap;
    }
    // A memory type every placed image may take: the types a 2D and a 3D storage image of the tracer's both allow
    // (formats of one usage share their types on every driver the tracer starts on; make_placed_image checks).
    VkMemoryRequirements flat{}, volume{};
    if (!image_requirements(state_->device, placed_image_info(ImageFormat::Rgba16f, 64u, 64u, 1u), flat) ||
        !image_requirements(state_->device, placed_image_info(ImageFormat::Rgba16f, 64u, 64u, 4u), volume)) {
        return kNoHeap;
    }
    VkMemoryRequirements needs{};
    needs.size = bytes;
    needs.alignment = std::max<VkDeviceSize>({flat.alignment, volume.alignment, 65536u});
    needs.memoryTypeBits = flat.memoryTypeBits & volume.memoryTypeBits;
    if (needs.memoryTypeBits == 0u) {
        return kNoHeap;
    }
    VmaAllocationCreateInfo create{};
    // Asked for by its flags: VMA's AUTO usages are refused for memory with no image or buffer named.
    create.usage = VMA_MEMORY_USAGE_UNKNOWN;
    create.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    create.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    State::Heap heap;
    VmaAllocationInfo allocated{};
    if (vmaAllocateMemory(vk::Context::get().allocator(), &needs, &create, &heap.allocation, &allocated) != VK_SUCCESS) {
        return kNoHeap;
    }
    if (name != nullptr) {
        vmaSetAllocationName(vk::Context::get().allocator(), heap.allocation, name);
    }
    heap.bytes = allocated.size;
    heap.memory_type = allocated.memoryType;
    for (std::uint32_t i = 0; i < state_->heaps.size(); ++i) {
        if (state_->heaps[i].allocation == nullptr) {
            state_->heaps[i] = heap;
            return i;
        }
    }
    state_->heaps.push_back(heap);
    return static_cast<std::uint32_t>(state_->heaps.size() - 1u);
}

void Backend::free_heap(std::uint32_t heap) noexcept {
    if (state_ == nullptr || heap >= state_->heaps.size() || state_->heaps[heap].allocation == nullptr) {
        return;
    }
    // Its images' ends are deferred until the frames that used them finish; so is the memory's.
    VmaAllocator_T* const allocator = vk::Context::get().allocator();
    VmaAllocation const allocation = state_->heaps[heap].allocation;
    vk::Context::get().defer([=] { vmaFreeMemory(allocator, allocation); }, true);
    state_->heaps[heap] = State::Heap{};
}

std::uint32_t Backend::make_placed_image(std::uint32_t heap, std::uint64_t offset, ImageFormat format, std::uint32_t width,
                                         std::uint32_t height, const char* name, std::uint32_t depth) {
    if (state_ == nullptr || heap >= state_->heaps.size() || state_->heaps[heap].allocation == nullptr || width == 0u || height == 0u) {
        return kNoImage;
    }
    const State::Heap& memory = state_->heaps[heap];
    const VkImageCreateInfo info = placed_image_info(format, width, height, depth);
    auto texture = std::make_shared<vk::Texture>();
    if (vkCreateImage(state_->device, &info, nullptr, &texture->image) != VK_SUCCESS) {
        texture->image = VK_NULL_HANDLE;
        return kNoImage;
    }
    // From here the texture's end lets the image go (vmaDestroyImage with no allocation of its own: vkDestroyImage).
    VkMemoryRequirements needs{};
    vkGetImageMemoryRequirements(state_->device, texture->image, &needs);
    if ((needs.memoryTypeBits & (1u << memory.memory_type)) == 0u || offset % needs.alignment != 0u || offset + needs.size > memory.bytes ||
        vmaBindImageMemory2(vk::Context::get().allocator(), memory.allocation, offset, texture->image, nullptr) != VK_SUCCESS) {
        return kNoImage;
    }
    texture->format = info.format;
    texture->usage = info.usage;
    texture->width = width;
    texture->height = height;
    texture->levels = 1u;
    texture->allocation_bytes = 0u;
    texture->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_info.image = texture->image;
    view_info.viewType = depth > 1u ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = info.format;
    view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    if (vkCreateImageView(state_->device, &view_info, nullptr, &texture->view) != VK_SUCCESS) {
        texture->view = VK_NULL_HANDLE;
        return kNoImage;
    }
    if (name != nullptr) {
        vk::Context::get().set_name(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<std::uint64_t>(texture->image), name);
    }
    std::uint32_t index = static_cast<std::uint32_t>(state_->images.size());
    for (std::uint32_t i = 0; i < state_->images.size(); ++i) {
        if (state_->images[i] == nullptr) {
            index = i;
            break;
        }
    }
    if (index == state_->images.size()) {
        state_->images.push_back(std::move(texture));
    } else {
        state_->images[index] = std::move(texture);
    }
    if (state_->image_heap.size() < state_->images.size()) {
        state_->image_heap.resize(state_->images.size(), kNoHeap);
    }
    state_->image_heap[index] = heap;
    return index;
}

void Backend::alias(std::uint32_t image) {
    State& s = *state_;
    if (s.commands == VK_NULL_HANDLE || image >= s.images.size() || s.images[image] == nullptr) {
        return;
    }
    // Every earlier access to the memory (the images that held it, whatever they were) before the new image's first write;
    // the new image from no layout, its contents undefined.
    vk::Texture& next = *s.images[image];
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = next.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    vkCmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 0u, nullptr, 0u, nullptr,
                         1u, &barrier);
    next.layout = VK_IMAGE_LAYOUT_GENERAL;
}

bool Backend::async_compute() const noexcept { return state_ != nullptr && state_->async_queue != VK_NULL_HANDLE; }

void Backend::use_async_queue(void* queue, std::uint32_t family) noexcept {
    if (state_ == nullptr) {
        return;
    }
    state_->drop_async();
    vk::Context& context = vk::Context::get();
    // Only a second queue of the graphics family (no ownership transfers for what the tracer owns), with timeline
    // semaphores to wait on.
    if (queue == nullptr || family != context.queue_family() || !context.timeline_semaphores()) {
        return;
    }
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = 0u;
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    semaphore.pNext = &type;
    bool made = vkCreateSemaphore(state_->device, &semaphore, nullptr, &state_->async_timeline) == VK_SUCCESS;
    for (unsigned slot = 0; made && slot < kFramesInFlight; ++slot) {
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool.queueFamilyIndex = family;
        made = vkCreateCommandPool(state_->device, &pool, nullptr, &state_->async_pools[slot]) == VK_SUCCESS;
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = state_->async_pools[slot];
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1u;
        made = made && vkAllocateCommandBuffers(state_->device, &allocate, &state_->async_commands[slot]) == VK_SUCCESS;
    }
    if (!made) {
        state_->drop_async();
        return;
    }
    state_->async_queue = static_cast<VkQueue>(queue);
}

// (The walk's own submission needs the frame's commands sent in its middle, which this API's renderer does not do: RtFrameInput::submit_so_far.)
void* Backend::begin_async(unsigned frame_slot, unsigned lane) {
    State& s = *state_;
    if (s.async_queue == VK_NULL_HANDLE || lane != kAsyncWater) {
        return nullptr;
    }
    if (s.async_open) {
        return s.async_commands[s.async_slot];
    }
    const unsigned slot = frame_slot % kFramesInFlight;
    if (s.async_slot_value[slot] != 0u) {
        VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wait.semaphoreCount = 1u;
        wait.pSemaphores = &s.async_timeline;
        wait.pValues = &s.async_slot_value[slot];
        if (vkWaitSemaphores(s.device, &wait, kGpuLostAfterNs) != VK_SUCCESS) {
            throw std::runtime_error("device lost: the async compute queue never finished its work");
        }
    }
    VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkResetCommandPool(s.device, s.async_pools[slot], 0u) != VK_SUCCESS ||
        vkBeginCommandBuffer(s.async_commands[slot], &begin_info) != VK_SUCCESS) {
        return nullptr;
    }
    s.async_slot = slot;
    s.async_open = true;
    s.async_follows = false;
    s.program_written.begin_async();
    if (s.times != VK_NULL_HANDLE) {
        const std::uint32_t at = State::kAsyncTimesFirst + slot * 2u;
        vkCmdResetQueryPool(s.async_commands[slot], s.times, at, 2u);
        vkCmdWriteTimestamp(s.async_commands[slot], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.times, at);
    }
    return s.async_commands[slot];
}

std::uint64_t Backend::end_async() {
    State& s = *state_;
    if (!s.async_open) {
        return 0u;
    }
    s.async_open = false;
    VkCommandBuffer commands = s.async_commands[s.async_slot];
    if (s.times != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.times, State::kAsyncTimesFirst + s.async_slot * 2u + 1u);
    }
    if (vkEndCommandBuffer(commands) != VK_SUCCESS) {
        return 0u;
    }
    // After the submission before it on this queue (vk_async::chain): the frame before's FFT may still be reading the rows,
    // counting its mips in the counters and stepping the ripples this one writes and reads. A begin_async wait on the CPU
    // covers only the work of the frame two back (the slot's), and the frame's first barrier was the graphics stream's.
    const vk_async::Step step = vk_async::chain(s.async_value);
    const std::uint64_t value = step.signal;
    constexpr VkPipelineStageFlags waits_in[2] = {VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT};
    VkSemaphore waits[2] = {};
    std::uint64_t wait_values[2] = {};
    std::uint32_t wait_count = 0u;
    if (step.wait != 0u) {
        waits[wait_count] = s.async_timeline;
        wait_values[wait_count++] = step.wait;
    }
    if (s.async_follows) {
        std::uint64_t last = 0u;
        if (const VkSemaphore graphics = vk::Context::get().timeline(last); graphics != VK_NULL_HANDLE && last != 0u) {
            waits[wait_count] = graphics;
            wait_values[wait_count++] = last;
        }
    }
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timeline.signalSemaphoreValueCount = 1u;
    timeline.pSignalSemaphoreValues = &value;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.pNext = &timeline;
    timeline.waitSemaphoreValueCount = submit.waitSemaphoreCount = wait_count;
    timeline.pWaitSemaphoreValues = wait_values;
    submit.pWaitSemaphores = waits;
    submit.pWaitDstStageMask = waits_in;
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &commands;
    submit.signalSemaphoreCount = 1u;
    submit.pSignalSemaphores = &s.async_timeline;
    if (vkQueueSubmit(s.async_queue, 1u, &submit, VK_NULL_HANDLE) != VK_SUCCESS) {
        return 0u;
    }
    s.async_value = value;
    s.async_slot_value[s.async_slot] = value;
    s.async_timed[s.async_slot] = s.times != VK_NULL_HANDLE;
    return value;
}

void Backend::async_follows(void*) { state_->async_follows = state_->async_open; }

// Vulkan orders a wait only inside the submission that names it: the renderer adds async_semaphore() at this value to
// the wait list of its next graphics submission (the one that holds the top-level build).
void Backend::wait_async(void*, std::uint64_t value) {
    if (state_ != nullptr && state_->async_timeline != VK_NULL_HANDLE) {
        state_->async_wait_value = std::max(state_->async_wait_value, value);
    }
}

void* Backend::async_semaphore(std::uint64_t& value) const noexcept {
    value = state_ != nullptr ? state_->async_wait_value : 0u;
    return state_ != nullptr && state_->async_timeline != VK_NULL_HANDLE ? reinterpret_cast<void*>(state_->async_timeline) : nullptr;
}

// ---- Programs of their own layout (rt_backend.h). Their images stay in the general layout from their first use (a
// program reads and writes them, a copy fills them): what orders one program after another is a memory dependency on
// the compute stage, recorded before a dispatch whenever a program wrote since the last one.

namespace {

// compile_rt_shaders.py's shifts: t +0, s +100, u +200, b +300 in each space.
[[nodiscard]] std::uint32_t program_binding_number(const ProgramBinding& b) noexcept {
    switch (b.kind) {
    case ProgramBind::Texture:
    case ProgramBind::Buffer: return b.reg;
    case ProgramBind::Sampler: return 100u + b.reg;
    case ProgramBind::RwTexture:
    case ProgramBind::RwBuffer: return 200u + b.reg;
    case ProgramBind::Constants: return 300u + b.reg;
    }
    return b.reg;
}

[[nodiscard]] VkDescriptorType program_descriptor(ProgramBind kind) noexcept {
    switch (kind) {
    case ProgramBind::Constants: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case ProgramBind::Texture: return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    case ProgramBind::Buffer:
    case ProgramBind::RwBuffer: return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case ProgramBind::RwTexture: return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    case ProgramBind::Sampler: return VK_DESCRIPTOR_TYPE_SAMPLER;
    }
    return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
}

[[nodiscard]] VkImageViewType program_view_type(ProgramDim dim) noexcept {
    switch (dim) {
    case ProgramDim::Tex2DArray: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    case ProgramDim::Tex3D: return VK_IMAGE_VIEW_TYPE_3D;
    case ProgramDim::Cube: return VK_IMAGE_VIEW_TYPE_CUBE;
    case ProgramDim::Tex2D:
    case ProgramDim::None: break;
    }
    return VK_IMAGE_VIEW_TYPE_2D;
}

[[nodiscard]] std::uint32_t program_layers_vk(const ProgramImageDesc& desc) noexcept {
    return desc.dim == ProgramDim::Tex3D ? 1u : desc.dim == ProgramDim::Cube ? 6u : desc.layers;
}

}  // namespace

// A view of `image`: `type`, mips [first, first + count), layers [layer, layer + layers); made once, kept with the image.
VkImageView Backend::State::program_view(ProgramImage& image, VkImageViewType type, std::uint32_t first, std::uint32_t count,
                                         std::uint32_t layer, std::uint32_t layers) {
    for (const ProgramImage::View& view : image.views) {
        if (view.type == type && view.first == first && view.count == count && view.layer == layer && view.layers == layers) {
            return view.view;
        }
    }
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image.image;
    info.viewType = type;
    info.format = image.format;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, first, count, layer, layers};
    VkImageView made = VK_NULL_HANDLE;
    if (vkCreateImageView(device, &info, nullptr, &made) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    image.views.push_back({type, first, count, layer, layers, made});
    return made;
}

void Backend::State::destroy_program_image(ProgramImage& image) noexcept {
    for (const ProgramImage::View& view : image.views) {
        vkDestroyImageView(device, view.view, nullptr);
    }
    if (image.image != VK_NULL_HANDLE) {
        vmaDestroyImage(vk::Context::get().allocator(), image.image, image.allocation);
    }
    image = ProgramImage{};
}

// The image's first use: from undefined into the general layout, before anything else touches it.
void Backend::State::program_general(ProgramImage& image) {
    if (image.general || commands == VK_NULL_HANDLE) {
        return;
    }
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = 0u;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, VK_REMAINING_MIP_LEVELS, 0u, VK_REMAINING_ARRAY_LAYERS};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
    image.general = true;
}

VkDescriptorSet Backend::State::allocate_program_set(VkDescriptorSetLayout set_layout_of) {
    constexpr std::uint32_t kSets = 256u;
    std::vector<VkDescriptorPool>& slot_pools = program_pools[frame_slot];
    std::size_t& at = program_pool_at[frame_slot];
    for (unsigned tries = 0; tries < 64u; ++tries, ++at) {
        if (at == slot_pools.size()) {
            const VkDescriptorPoolSize sizes[] = {
                {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSets * 2u},
                {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSets * 16u},
                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSets * 4u},
                {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSets * 2u * kProgramMipsMost},
                {VK_DESCRIPTOR_TYPE_SAMPLER, kSets * 2u},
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
        info.pSetLayouts = &set_layout_of;
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(device, &info, &set) == VK_SUCCESS) {
            return set;
        }
    }
    return VK_NULL_HANDLE;
}

std::uint32_t Backend::make_program(std::string_view name, std::span<const ProgramBinding> layout) {
    if (state_ == nullptr) {
        return kNoProgram;
    }
    State& s = *state_;
    const std::string named(name);
    if (std::find(s.program_refused.begin(), s.program_refused.end(), named) != s.program_refused.end()) {
        return kNoProgram;
    }
    State::Program program;
    const auto refuse = [&](std::string_view why) {
        std::fprintf(stderr, "[rt] program %s: %.*s\n", named.c_str(), static_cast<int>(why.size()), why.data());
        s.program_refused.push_back(named);
        s.destroy_program(program);
        return kNoProgram;
    };
    const RtShaderBytes code = rt_extra_shader(name);
    if (code.size == 0u) {
        return refuse("not in this build");
    }
    if (const std::string_view fault = program_layout_fault(layout); !fault.empty()) {
        return refuse(fault);
    }
    // The immutable samplers, made with the first program: linear, clamped and wrapped.
    for (unsigned i = 0; i < 2u; ++i) {
        if (s.program_samplers[i] != VK_NULL_HANDLE) {
            continue;
        }
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter = info.minFilter = VK_FILTER_LINEAR;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.addressModeU = info.addressModeV = info.addressModeW =
            i == 0u ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        info.maxLod = VK_LOD_CLAMP_NONE;
        if (vkCreateSampler(s.device, &info, nullptr, &s.program_samplers[i]) != VK_SUCCESS) {
            s.program_samplers[i] = VK_NULL_HANDLE;
            return refuse("no sampler");
        }
    }
    program.bindings.assign(layout.begin(), layout.end());
    std::uint32_t spaces = 1u;
    for (const ProgramBinding& b : layout) {
        spaces = std::max(spaces, b.space + 1u);
    }
    for (std::uint32_t space = 0; space < spaces; ++space) {
        std::vector<VkDescriptorSetLayoutBinding> slots;
        for (const ProgramBinding& b : layout) {
            if (b.space != space) {
                continue;
            }
            VkDescriptorSetLayoutBinding slot{};
            slot.binding = program_binding_number(b);
            slot.descriptorType = program_descriptor(b.kind);
            slot.descriptorCount = b.count;
            slot.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            slot.pImmutableSamplers = b.kind == ProgramBind::Sampler ? &s.program_samplers[b.sampler == ProgramSampler::Wrap ? 1u : 0u] : nullptr;
            slots.push_back(slot);
        }
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = static_cast<std::uint32_t>(slots.size());
        info.pBindings = slots.empty() ? nullptr : slots.data();
        // As the passes' set: a binding the dispatch leaves empty holds a null descriptor, every binding partially bound.
        std::vector<VkDescriptorBindingFlags> flags(slots.size(), VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT);
        VkDescriptorSetLayoutBindingFlagsCreateInfo binding_flags{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
        if (vk::Context::get().bindless() && !slots.empty()) {
            binding_flags.bindingCount = static_cast<std::uint32_t>(flags.size());
            binding_flags.pBindingFlags = flags.data();
            info.pNext = &binding_flags;
        }
        if (vkCreateDescriptorSetLayout(s.device, &info, nullptr, &program.sets[space]) != VK_SUCCESS) {
            program.sets[space] = VK_NULL_HANDLE;
            return refuse("its descriptor set layout was refused");
        }
        program.set_count = space + 1u;
    }
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = program.set_count;
    layout_info.pSetLayouts = program.sets.data();
    if (vkCreatePipelineLayout(s.device, &layout_info, nullptr, &program.layout) != VK_SUCCESS) {
        program.layout = VK_NULL_HANDLE;
        return refuse("its pipeline layout was refused");
    }
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = code.size;
    module_info.pCode = static_cast<const std::uint32_t*>(code.data);
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(s.device, &module_info, nullptr, &module) != VK_SUCCESS) {
        return refuse("its shader module was refused");
    }
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = module;
    info.stage.pName = "main";
    info.layout = program.layout;
    const bool made = vkCreateComputePipelines(s.device, vk::shared_pipeline_cache(), 1u, &info, nullptr, &program.pipeline) == VK_SUCCESS;
    vkDestroyShaderModule(s.device, module, nullptr);
    if (!made) {
        program.pipeline = VK_NULL_HANDLE;
        return refuse("the driver refused its pipeline");
    }
    g_rt_pipelines_made.fetch_add(1u, std::memory_order_release);  // the driver cache's file is written again (Pipelines::follow_saves)
    vk::Context::get().set_name(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<std::uint64_t>(program.pipeline), named.c_str());
    s.programs.push_back(std::move(program));
    return static_cast<std::uint32_t>(s.programs.size() - 1u);
}

std::uint32_t Backend::make_program_bytecode(const ProgramCode& code) {
    if (state_ == nullptr || !state_->running || code.name == nullptr) {
        return kNoProgram;  // (the start's threads may be making it)
    }
    PassSet& set = *state_->set;
    const std::string_view name = code.name;
    unsigned at = 0u;
    while (at < set.code_count && name != set.codes[at].code.name) {
        ++at;
    }
    if (at == set.code_count) {
        if (at == kStartCodesMost || !set.make_code_samplers()) {
            return kNoProgram;
        }
        set.codes[at].code = code;
        ++set.code_count;
        set.make_code(at);
        g_rt_pipelines_made.fetch_add(1u, std::memory_order_release);  // the driver cache's file is written again (Pipelines::follow_saves)
    }
    return set.codes[at].pipeline != VK_NULL_HANDLE ? at : kNoProgram;
}

bool Backend::dispatch_bytecode(std::uint32_t program, std::span<const std::uint32_t> images, const BufferView& constants, std::uint32_t groups_x,
                                std::uint32_t groups_y) {
    if (state_ == nullptr) {
        return false;
    }
    State& s = *state_;
    if (!s.running || program >= s.set->code_count || s.commands == VK_NULL_HANDLE || groups_x == 0u || groups_y == 0u || constants.at == 0u) {
        return false;
    }
    const CodeProgram& of = s.set->codes[program];
    const ProgramCode& code = of.code;
    if (of.pipeline == VK_NULL_HANDLE || images.size() != std::size_t{code.reads} + code.writes ||
        std::any_of(images.begin(), images.end(), [&s](std::uint32_t image) { return image >= s.images.size() || s.images[image] == nullptr; })) {
        return false;
    }
    VkDescriptorSet sets[2]{};
    for (unsigned number = 0; number < 2u; ++number) {
        sets[number] = s.allocate_program_set(of.sets[number]);
        if (sets[number] == VK_NULL_HANDLE) {
            return false;
        }
    }
    // The images as a pass's reads and writes: the same layouts and the same waits (dispatch).
    PassBinds binds;
    std::array<VkDescriptorImageInfo, kCodeReadsMost + kCodeWritesMost> views{};
    std::array<VkWriteDescriptorSet, kCodeReadsMost + kCodeWritesMost + 1u> writes{};
    for (std::size_t i = 0; i < images.size(); ++i) {
        const bool written = i >= code.reads;
        vk::Texture& image = *s.images[images[i]];
        if (written || image.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            image_to(s.commands, image, VK_IMAGE_LAYOUT_GENERAL);
        }
        (written ? binds.writes[i - code.reads] : binds.reads[i]) = images[i];
    }
    for (std::size_t i = 0; i < images.size(); ++i) {
        const bool written = i >= code.reads;
        const vk::Texture& image = *s.images[images[i]];
        views[i] = {VK_NULL_HANDLE, image.view, image.layout};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = sets[code.picture_space];
        writes[i].dstBinding = written ? code.write_at + static_cast<std::uint32_t>(i) - code.reads : code.read_at + static_cast<std::uint32_t>(i);
        writes[i].descriptorCount = 1u;
        writes[i].descriptorType = written ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        writes[i].pImageInfo = &views[i];
    }
    const vk::Context::BufferOffset place = vk::Context::get().resolve(constants.at);
    const VkDescriptorBufferInfo block{place.buffer, place.offset, constants.bytes};
    VkWriteDescriptorSet& last = writes[images.size()];
    last = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    last.dstSet = sets[code.other_space];
    last.dstBinding = code.constants_at;
    last.descriptorCount = 1u;
    last.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    last.pBufferInfo = &block;
    vkUpdateDescriptorSets(s.device, static_cast<std::uint32_t>(images.size() + 1u), writes.data(), 0u, nullptr);
    if (const VkPipelineStageFlags2 after = s.waits_for(binds); after != 0u) {
        vk::BarriersVk barriers(s.commands);
        barriers.memory(after, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        barriers.issue();
        s.forget((after & VK_PIPELINE_STAGE_2_COPY_BIT) != 0u);
    }
    s.touched(binds);
    vkCmdBindPipeline(s.commands, VK_PIPELINE_BIND_POINT_COMPUTE, of.pipeline);
    vkCmdBindDescriptorSets(s.commands, VK_PIPELINE_BIND_POINT_COMPUTE, of.layout, 0u, 2u, sets, 0u, nullptr);
    vkCmdDispatch(s.commands, groups_x, groups_y, 1u);
    return true;
}

void Backend::State::destroy_program(Program& program) noexcept {
    if (program.pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, program.pipeline, nullptr);
    }
    if (program.layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, program.layout, nullptr);
    }
    for (const VkDescriptorSetLayout set : program.sets) {
        if (set != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, set, nullptr);
        }
    }
    program = Program{};
}

std::uint32_t Backend::make_program_image(const ProgramImageDesc& desc, const char* name) {
    if (state_ == nullptr || !program_image_fault(desc).empty()) {
        return kNoImage;
    }
    State& s = *state_;
    vk::Context& context = vk::Context::get();
    State::ProgramImage image;
    image.desc = desc;
    image.format = format_of(desc.format);
    VkFormatProperties formats{};
    vkGetPhysicalDeviceFormatProperties(context.physical_device(), image.format, &formats);
    if ((formats.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0u) {
        return kNoImage;  // every program image is read by some program
    }
    image.storage = (formats.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0u && desc.dim != ProgramDim::Cube;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.flags = desc.dim == ProgramDim::Cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0u;
    info.imageType = desc.dim == ProgramDim::Tex3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = image.format;
    info.extent = {desc.width, desc.height, desc.dim == ProgramDim::Tex3D ? desc.depth : 1u};
    info.mipLevels = desc.mips;
    info.arrayLayers = program_layers_vk(desc);
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 (image.storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0u);
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo alloc_info{};
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VmaAllocationInfo allocated{};
    if (vmaCreateImage(context.allocator(), &info, &alloc_info, &image.image, &image.allocation, &allocated) != VK_SUCCESS) {
        return kNoImage;
    }
    image.bytes = allocated.size;
    if (name != nullptr) {
        context.set_name(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<std::uint64_t>(image.image), name);
    }
    for (std::uint32_t i = 0; i < s.program_images.size(); ++i) {
        if (s.program_images[i].image == VK_NULL_HANDLE) {
            s.program_images[i] = std::move(image);
            return i;
        }
    }
    s.program_images.push_back(std::move(image));
    return static_cast<std::uint32_t>(s.program_images.size() - 1u);
}

std::uint32_t Backend::make_filled_program_image(const ProgramImageDesc& desc, std::span<const std::uint8_t> texels, const char* name) {
    if (state_ == nullptr || state_->commands == VK_NULL_HANDLE || !program_image_fault(desc).empty() ||
        texels.size() != program_image_bytes(desc)) {
        return kNoImage;
    }
    State& s = *state_;
    std::shared_ptr<vk::Buffer> upload =
        vk::Context::get().create_buffer(texels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "Nebula RT Upload", vk::BufferPlace::Host);
    if (upload == nullptr || upload->mapped == nullptr) {
        return kNoImage;
    }
    std::memcpy(upload->mapped, texels.data(), texels.size());
    const std::uint32_t handle = make_program_image(desc, name);
    if (handle == kNoImage) {
        return kNoImage;
    }
    State::ProgramImage& image = s.program_images[handle];
    s.program_general(image);
    const std::uint32_t layers = program_layers_vk(desc);
    const std::uint64_t layer_bytes = program_image_bytes(desc) / layers;
    std::vector<VkBufferImageCopy> regions(layers);
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
        VkBufferImageCopy& region = regions[layer];
        region.bufferOffset = layer_bytes * layer;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, layer, 1u};
        region.imageExtent = {desc.width, desc.height, desc.dim == ProgramDim::Tex3D ? desc.depth : 1u};
    }
    vkCmdCopyBufferToImage(s.commands, upload->buffer, image.image, VK_IMAGE_LAYOUT_GENERAL, layers, regions.data());
    // The copy before any program that reads the image after it.
    VkMemoryBarrier copied{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    copied.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    copied.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u, &copied, 0u, nullptr, 0u,
                         nullptr);
    s.uploads.emplace_back(s.frames, std::move(upload));
    return handle;
}

void Backend::free_program_image(std::uint32_t image) noexcept {
    if (state_ != nullptr && image < state_->program_images.size()) {
        state_->destroy_program_image(state_->program_images[image]);
    }
}

bool Backend::dispatch_program(std::uint32_t index, const ProgramBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y,
                               std::uint32_t groups_z) {
    if (state_ == nullptr) {
        return false;
    }
    State& s = *state_;
    if (index >= s.programs.size() || groups_x == 0u || groups_y == 0u || groups_z == 0u || s.commands == VK_NULL_HANDLE) {
        return false;
    }
    const State::Program& program = s.programs[index];
    const std::vector<ProgramBinding>& layout = program.bindings;
    const ProgramCheck check = program_check(
        layout, binds, &s,
        [](const void* context, std::uint32_t handle) -> const ProgramImageDesc* {
            const State& st = *static_cast<const State*>(context);
            return handle < st.program_images.size() && st.program_images[handle].image != VK_NULL_HANDLE ? &st.program_images[handle].desc : nullptr;
        },
        [](const void* context, std::uint32_t handle) {
            const State& st = *static_cast<const State*>(context);
            return handle < st.buffers.size() && st.buffers[handle].buffer != VK_NULL_HANDLE;
        });
    if (!check.ok) {
        if (check.why != s.program_check_told) {
            s.program_check_told = check.why;
            std::fprintf(stderr, "[rt] a program's dispatch was refused at binding %u: %s\n", check.binding, check.why != nullptr ? check.why : "?");
        }
        return false;
    }
    // The views first (an image a format leaves without storage is refused here, before anything is recorded).
    std::array<VkDescriptorImageInfo, kProgramBindingsMost * kProgramMipsMost> images{};
    std::array<VkDescriptorBufferInfo, kProgramBindingsMost> buffers{};
    std::array<VkWriteDescriptorSet, kProgramBindingsMost> writes{};
    std::array<std::uint32_t, kProgramBindingsMost> write_space{};  // each write's register space: its set, once allocated
    std::array<VkDescriptorSet, kProgramSpaces> sets{};
    std::uint32_t write_count = 0u, image_count = 0u, buffer_count = 0u, constants = 0u;
    bool writes_any = false;
    // A binding given nothing holds a null descriptor (the device has them: rt_caps.h empty_slots), as Direct3D 12's
    // null views: it reads zero, never what an earlier set from the reset pool left there.
    static constexpr VkDescriptorBufferInfo kNoBufferInfo{VK_NULL_HANDLE, 0u, VK_WHOLE_SIZE};
    static constexpr VkDescriptorImageInfo kNoImageInfo{VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramBinding& b = layout[i];
        const ProgramRef& r = binds.refs[i];
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstBinding = program_binding_number(b);
        write.descriptorType = program_descriptor(b.kind);
        write.descriptorCount = 1u;
        const auto empty = [&]() {
            if (b.kind == ProgramBind::Texture || b.kind == ProgramBind::RwTexture) {
                write.descriptorCount = b.count;
                write.pImageInfo = &images[image_count];
                for (std::uint32_t k = 0; k < b.count; ++k) {
                    images[image_count++] = kNoImageInfo;
                }
            } else {
                write.pBufferInfo = &kNoBufferInfo;
            }
        };
        switch (b.kind) {
        case ProgramBind::Sampler: continue;  // immutable
        case ProgramBind::Constants: {
            const BufferView view = constants < binds.constants.size() ? binds.constants[constants] : BufferView{};
            ++constants;
            if (view.at == 0u) {
                empty();
                break;
            }
            const vk::Context::BufferOffset at = vk::Context::get().resolve(view.at);
            buffers[buffer_count] = {at.buffer, at.offset, view.bytes};
            write.pBufferInfo = &buffers[buffer_count++];
            break;
        }
        case ProgramBind::Buffer:
        case ProgramBind::RwBuffer: {
            if (r.kind != ProgramRef::Kind::Buffer) {
                empty();
                break;
            }
            const State::OwnBuffer& own = s.buffers[r.handle];
            buffers[buffer_count] = {own.buffer, own.offset, own.bytes};
            write.pBufferInfo = &buffers[buffer_count++];
            writes_any = writes_any || b.kind == ProgramBind::RwBuffer;
            break;
        }
        case ProgramBind::Texture: {
            if (r.kind == ProgramRef::Kind::View) {
                images[image_count] = {VK_NULL_HANDLE, static_cast<VkImageView>(r.view.texture), static_cast<VkImageLayout>(r.view.format)};
            } else if (r.kind == ProgramRef::Kind::Image) {
                State::ProgramImage& image = s.program_images[r.handle];
                const VkImageView view = s.program_view(image, program_view_type(b.dim), r.mip, check.read_end[i] - r.mip, 0u,
                                                        program_layers_vk(image.desc));
                if (view == VK_NULL_HANDLE) {
                    return false;
                }
                images[image_count] = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
            } else {
                empty();
                break;
            }
            write.pImageInfo = &images[image_count++];
            break;
        }
        case ProgramBind::RwTexture: {
            if (r.kind == ProgramRef::Kind::View) {
                // The renderer's storage view, in the general layout (as PassBinds::write_texture's).
                images[image_count] = {VK_NULL_HANDLE, static_cast<VkImageView>(r.view.texture), VK_IMAGE_LAYOUT_GENERAL};
                write.pImageInfo = &images[image_count++];
                writes_any = true;
                break;
            }
            if (r.kind != ProgramRef::Kind::Image) {
                empty();
                break;
            }
            State::ProgramImage& image = s.program_images[r.handle];
            if (!image.storage) {
                return false;
            }
            write.pImageInfo = &images[image_count];
            write.descriptorCount = b.count;
            VkImageView last = VK_NULL_HANDLE;
            for (std::uint32_t k = 0; k < b.count; ++k) {
                const std::uint32_t mip = r.mip + k;
                VkImageView view = last;  // an array element past the image's mips repeats its last (never written)
                if (mip < image.desc.mips) {
                    view = r.layer != ProgramRef::kAllLayers
                               ? s.program_view(image, VK_IMAGE_VIEW_TYPE_2D, mip, 1u, r.layer, 1u)
                               : s.program_view(image, program_view_type(b.dim), mip, 1u, 0u, program_layers_vk(image.desc));
                }
                if (view == VK_NULL_HANDLE) {
                    return false;
                }
                images[image_count++] = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
                last = view;
            }
            writes_any = true;
            break;
        }
        }
        write_space[write_count] = b.space;
        writes[write_count++] = write;
    }
    for (std::uint32_t space = 0; space < program.set_count; ++space) {
        sets[space] = s.allocate_program_set(program.sets[space]);
        if (sets[space] == VK_NULL_HANDLE) {
            return false;
        }
    }
    for (std::uint32_t w = 0; w < write_count; ++w) {
        writes[w].dstSet = sets[write_space[w]];
    }
    vkUpdateDescriptorSets(s.device, write_count, writes.data(), 0u, nullptr);
    // Each program image's first use, then what programs wrote before this one.
    for (std::size_t i = 0; i < layout.size(); ++i) {
        if (binds.refs[i].kind == ProgramRef::Kind::Image) {
            s.program_general(s.program_images[binds.refs[i].handle]);
        }
    }
    if (s.program_written.before_dispatch()) {
        VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        written.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        written.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u, &written, 0u,
                             nullptr, 0u, nullptr);
    }
    vkCmdBindPipeline(s.commands, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline);
    vkCmdBindDescriptorSets(s.commands, VK_PIPELINE_BIND_POINT_COMPUTE, program.layout, 0u, program.set_count, sets.data(), 0u, nullptr);
    vkCmdDispatch(s.commands, groups_x, groups_y, groups_z);
    s.program_written.after_dispatch(writes_any);
    return true;
}

void Backend::program_reads(std::span<const std::uint32_t> images, std::span<const std::uint32_t> buffers) {
    if (state_ == nullptr || state_->commands == VK_NULL_HANDLE) {
        return;
    }
    State& s = *state_;
    for (const std::uint32_t handle : images) {
        if (handle < s.program_images.size() && s.program_images[handle].image != VK_NULL_HANDLE) {
            s.program_general(s.program_images[handle]);
        }
    }
    // What programs wrote, before the tracer's passes, its builds and the renderer's draws read it.
    VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    written.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    written.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         0u, 1u, &written, 0u, nullptr, 0u, nullptr);
    s.program_written.depended();  // the stream recorded into's alone
    for (const std::uint32_t buffer : buffers) {
        buffer_for(buffer, true);
    }
}

TextureView Backend::program_image_to_read(std::uint32_t image) {
    if (state_ == nullptr || image >= state_->program_images.size() || state_->program_images[image].image == VK_NULL_HANDLE) {
        return {};
    }
    const std::uint32_t one[] = {image};
    program_reads(one, {});
    State::ProgramImage& made = state_->program_images[image];
    const VkImageView view =
        state_->program_view(made, program_view_type(made.desc.dim), 0u, made.desc.mips, 0u, program_layers_vk(made.desc));
    return view != VK_NULL_HANDLE ? TextureView{view, static_cast<std::uint32_t>(VK_IMAGE_LAYOUT_GENERAL)} : TextureView{};
}

std::uint32_t Backend::program_images_live(std::uint64_t& bytes) const noexcept {
    bytes = 0u;
    std::uint32_t count = 0u;
    if (state_ != nullptr) {
        for (const State::ProgramImage& image : state_->program_images) {
            if (image.image != VK_NULL_HANDLE) {
                ++count;
                bytes += image.bytes;
            }
        }
    }
    return count;
}

}  // namespace galaxy::render::rt
