// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/pipelines.h"

#include "render/core/fade_stencil.h"
#include "render/core/pipeline_part_state.h"
#include "render/core/pipeline_cache_file.h"
#include "render/core/spirv_outputs.h"
#include "galaxy/benchmark.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/program_table.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/renderer_common.h"
#include "galaxy/render/vk/device_quirks_vk.h"
#include "galaxy/render/vk/renderer_vk.h"
#include "galaxy/render/vk/shader_compile_vk.h"
#include "galaxy/render/vk/vk_context.h"

#include <nebula_model.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace galaxy::render {
namespace {
std::atomic<std::uint64_t> g_pipelines_made{0};
}  // namespace

std::uint64_t vk_pipelines_made() noexcept {
    return g_pipelines_made.load(std::memory_order_relaxed);
}
}  // namespace galaxy::render

namespace galaxy::render::core {
namespace {

// The vertex inputs' locations (shader_compile_vk.cpp semantic_location): the fixed attributes, then the coordinates,
// as many as a program names.
enum Location : std::uint32_t {
    kPosition = 0u,
    kNormal = 1u,
    kTangent = 2u,
    kBinormal = 3u,
    kColor0 = 4u,
    kColor1 = 5u,
    kMatrix = 6u,
    kBefore = 7u,
    kWiden = 8u,
    kCoord0 = 9u,
};
constexpr std::uint32_t kNoLocation = ~0u;

VkFormat location_format(std::uint32_t location) noexcept {
    switch (location) {
    case kColor0:
    case kColor1: return VK_FORMAT_R8G8B8A8_UNORM;
    case kMatrix:
    case kWiden: return VK_FORMAT_R32_UINT;
    case kPosition:
    case kNormal:
    case kTangent:
    case kBinormal:
    case kBefore: return VK_FORMAT_R32G32B32_SFLOAT;
    default: return VK_FORMAT_R32G32_SFLOAT;
    }
}

VkFormat input_format(std::uint32_t format) noexcept {
    switch (format) {
    case 0: return VK_FORMAT_R32G32B32_SFLOAT;
    case 1: return VK_FORMAT_R32G32_SFLOAT;
    case 2: return VK_FORMAT_R8G8B8A8_UNORM;
    default: return VK_FORMAT_R32_UINT;
    }
}

std::uint32_t input_location(std::uint32_t semantic) noexcept {
    switch (semantic) {
    case NEBULA_INPUT_NORMAL: return kNormal;
    case NEBULA_INPUT_COLOR0: return kColor0;
    case NEBULA_INPUT_COLOR1: return kColor1;
    case NEBULA_INPUT_TANGENT: return kTangent;
    case NEBULA_INPUT_BINORMAL: return kBinormal;
    case NEBULA_INPUT_WIDEN: return kWiden;
    case NEBULA_INPUT_MATRIX: return kMatrix;
    default: return semantic >= NEBULA_INPUT_COORD0 ? kCoord0 + (semantic - NEBULA_INPUT_COORD0) : kNoLocation;
    }
}

// The locations of a program's stage inputs, one flag for each up to the highest.
std::vector<bool> input_locations(const ProgramBytes& program) {
    constexpr std::uint32_t kOpVariable = 59u, kOpDecorate = 71u, kDecorationLocation = 30u, kStorageInput = 1u;
    const auto* spirv = static_cast<const std::uint32_t*>(program.data);
    const std::size_t words = program.size / 4u;
    std::unordered_map<std::uint32_t, std::uint32_t> locations;
    std::vector<std::uint32_t> inputs;
    for (std::size_t at = 5u; at < words && (spirv[at] >> 16u) != 0u; at += spirv[at] >> 16u) {
        const std::uint32_t op = spirv[at] & 0xFFFFu;
        const std::size_t length = spirv[at] >> 16u;
        if (length > words - at) {
            break;  // a cut instruction: nothing past it is read
        }
        if (op == kOpDecorate && length >= 4u && spirv[at + 2u] == kDecorationLocation) {
            locations[spirv[at + 1u]] = spirv[at + 3u];
        } else if (op == kOpVariable && length >= 4u && spirv[at + 3u] == kStorageInput) {
            inputs.push_back(spirv[at + 2u]);
        }
    }
    std::vector<bool> reads;
    for (const std::uint32_t input : inputs) {
        if (const auto it = locations.find(input); it != locations.end()) {
            if (it->second >= reads.size()) {
                reads.resize(std::size_t{it->second} + 1u, false);
            }
            reads[it->second] = true;
        }
    }
    return reads;
}

VkBlendFactor blend_factor(std::uint32_t f) noexcept {
    switch (f) {
    case NEBULA_FACTOR_ZERO: return VK_BLEND_FACTOR_ZERO;
    case NEBULA_FACTOR_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR;
    case NEBULA_FACTOR_INV_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case NEBULA_FACTOR_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
    case NEBULA_FACTOR_INV_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case NEBULA_FACTOR_DST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case NEBULA_FACTOR_INV_DST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case NEBULA_FACTOR_DST_COLOR: return VK_BLEND_FACTOR_DST_COLOR;
    case NEBULA_FACTOR_INV_DST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    default: return VK_BLEND_FACTOR_ONE;
    }
}

// Colour factors are invalid on the alpha channel.
VkBlendFactor alpha_factor(VkBlendFactor factor) noexcept {
    switch (factor) {
    case VK_BLEND_FACTOR_SRC_COLOR: return VK_BLEND_FACTOR_SRC_ALPHA;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case VK_BLEND_FACTOR_DST_COLOR: return VK_BLEND_FACTOR_DST_ALPHA;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    default: return factor;
    }
}

VkBlendFactor no_destination_alpha(VkBlendFactor factor) noexcept {
    return factor == VK_BLEND_FACTOR_DST_ALPHA             ? VK_BLEND_FACTOR_ONE
           : factor == VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA ? VK_BLEND_FACTOR_ZERO
                                                           : factor;
}

// The one device's shader modules and the driver's pipeline cache, shared by the building threads.
struct Modules {
    std::mutex lock;
    VkDevice device = VK_NULL_HANDLE;
    VkPipelineCache cache = VK_NULL_HANDLE;
    std::filesystem::path cache_file;
    std::unordered_map<const void*, VkShaderModule> modules;
    std::uint64_t on_disk = 0u;  // the hash of the bytes the file holds: an unchanged cache is not written again
    std::uint64_t accepted = 0u; // the hash of the data the cache was made from at the start (0: none, or refused)
    bool stale = false;          // the last write failed: the file lacks pipelines the cache has
    bool file_read = false;      // the cache file has been read since the device came up (once, even when creating fails)
    std::vector<char> initial;   // its data until the cache exists
};
Modules gModules;

// Graphics pipeline library parts (VK_EXT_graphics_pipeline_library), shared by every pipeline that has the same state for that part:
// the vertex input, the pre-raster shaders (vertex program, raster state), the fragment shader (pixel program, depth and
// stencil) and the fragment output (blend, targets). A pipeline is these four linked. Kept for the device's life.
struct LibraryParts {
    std::mutex lock;
    std::unordered_map<std::uint64_t, VkPipeline> input, pre_raster, fragment, output;
    std::atomic<bool> told{false};
};
LibraryParts gParts;

// A key from the values that decide a part's compiled state (a mix of 64-bit words).
class PartKey {
public:
    void add(std::uint64_t value) noexcept {
        hash_ = (hash_ ^ value) * 0x9E3779B97F4A7C15ull;
        hash_ ^= hash_ >> 29u;
    }
    // A Vulkan handle: a pointer on 64-bit targets, a 64-bit integer on 32-bit ones.
    template <typename T>
    void handle(T value) noexcept {
        if constexpr (std::is_pointer_v<T>) {
            add(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(value)));
        } else {
            add(static_cast<std::uint64_t>(value));
        }
    }
    [[nodiscard]] std::uint64_t value() const noexcept { return hash_; }

private:
    std::uint64_t hash_ = 0xCBF29CE484222325ull;
};

// One creation in the driver. A worker's goes through its crew (pipeline_crew.h): none begins once a stop has, and one the stop
// went on without ends its worker here, the new pipeline kept for the lost device's end. The driver's function is read before the
// crew is told: volk's pointers are the next device's from the moment the stop may go on.
VkResult create_pipeline(VkDevice device, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo& info, VkPipeline& made) {
    const PFN_vkCreateGraphicsPipelines create = vkCreateGraphicsPipelines;
    const PipelineSeat seat = pipeline_seat();
    if (seat.crew == nullptr) {
        return create(device, cache, 1u, &info, nullptr, &made);
    }
    if (!seat.crew->enter(seat.worker)) {
        note_pipeline_device_lost();  // the stop's doing, not the pipeline's: the next device is asked for it
        return VK_ERROR_DEVICE_LOST;
    }
    const VkResult result = create(device, cache, 1u, &info, nullptr, &made);
    if (!seat.crew->leave(seat.worker, (std::uint64_t)made)) {
        throw PipelineWorkerLeft{};
    }
    return result;
}

// The part under `key`, made from `info` (a library create info) the first time. Two threads may both make it; one is kept.
VkPipeline library_part(std::unordered_map<std::uint64_t, VkPipeline>& parts, std::uint64_t key, VkDevice device, VkPipelineCache cache,
                        const VkGraphicsPipelineCreateInfo& info) {
    {
        std::lock_guard guard(gParts.lock);
        if (const auto it = parts.find(key); it != parts.end()) {
            return it->second;
        }
    }
    VkPipeline made = VK_NULL_HANDLE;
    if (create_pipeline(device, cache, info, made) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    std::lock_guard guard(gParts.lock);
    const auto [at, inserted] = parts.emplace(key, made);
    if (!inserted) {
        vkDestroyPipeline(device, made, nullptr);  // another thread made it first; nothing has used this one
    }
    return at->second;
}

std::uint64_t bytes_hash(const std::vector<char>& bytes) noexcept {
    return cache_bytes_hash(bytes.data(), bytes.size());
}

// The cache file: a header (pipeline_cache_file.h) then the driver's cache data. The header names what the data is good for (the
// programs' compiler revision and the device's vendor, id, driver version and pipeline cache UUID); a file that differs, is
// short, or whose data does not hash to the header's is never handed to the driver, so the cache starts empty and is written
// again.
static_assert(VK_UUID_SIZE == kCacheUuidSize);

VkCacheIdentity cache_identity() noexcept {
    const VkPhysicalDeviceProperties& properties = vk::Context::get().properties();
    VkCacheIdentity identity{};
    identity.compiler_revision = vk::kCompilerRevision;
    identity.vendor_id = properties.vendorID;
    identity.device_id = properties.deviceID;
    identity.driver_version = properties.driverVersion;
    std::memcpy(identity.uuid, properties.pipelineCacheUUID, kCacheUuidSize);
    return identity;
}

// The driver data inside a cache file; empty when the file is not this device's with the same programs.
std::vector<char> unwrap_cache_file(const std::vector<char>& file) {
    return unwrap_vk_cache(cache_identity(), file);
}

// The cache is internally synchronised, so the workers keep building while a copy goes out; one writer at a time.
std::size_t write_driver_cache() noexcept {
    static std::mutex writing;
    std::lock_guard one(writing);
    VkDevice device = VK_NULL_HANDLE;
    VkPipelineCache cache = VK_NULL_HANDLE;
    std::filesystem::path file;
    std::uint64_t on_disk = 0u;
    {
        std::lock_guard guard(gModules.lock);
        device = gModules.device;
        cache = gModules.cache;
        file = gModules.cache_file;
        on_disk = gModules.on_disk;
    }
    std::size_t size = 0u;
    if (cache == VK_NULL_HANDLE || vk::Context::get().quirks().no_cache_file) {
        return 0u;
    }
    if (vkGetPipelineCacheData(device, cache, &size, nullptr) != VK_SUCCESS) {
        std::lock_guard guard(gModules.lock);
        gModules.stale = true;
        return 0u;
    }
    if (size == 0u) {
        return 0u;  // nothing made: nothing the file lacks
    }
    std::vector<char> bytes(size);
    if (vkGetPipelineCacheData(device, cache, &size, bytes.data()) != VK_SUCCESS) {
        std::lock_guard guard(gModules.lock);
        gModules.stale = true;
        return 0u;
    }
    bytes.resize(size);
    const std::uint64_t hash = bytes_hash(bytes);
    if (hash == on_disk) {
        return 0u;
    }
    const std::vector<char> out = wrap_vk_cache(cache_identity(), bytes.data(), bytes.size());
    if (!replace_file(file, out.data(), out.size())) {
        std::lock_guard guard(gModules.lock);
        gModules.stale = true;
        return 0u;
    }
    std::lock_guard guard(gModules.lock);
    gModules.on_disk = hash;
    gModules.stale = false;
    return bytes.size();
}

// `mask_moved`: the module of a reactive program for the shared pass, its mask at output 2 (spirv_outputs.h).
VkShaderModule module_of(VkDevice device, const ProgramBytes& program, bool mask_moved = false) {
    std::lock_guard guard(gModules.lock);
    // Programs are whole words, so the byte after a program's start names no other: its moved module is kept under that.
    const void* const key = static_cast<const std::byte*>(program.data) + (mask_moved ? 1u : 0u);
    if (const auto it = gModules.modules.find(key); it != gModules.modules.end()) {
        return it->second;
    }
    std::vector<std::uint32_t> moved;
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = program.size;
    info.pCode = static_cast<const std::uint32_t*>(program.data);
    if (mask_moved) {
        moved = move_spirv_output(static_cast<const std::uint32_t*>(program.data), program.size / 4u, 1u, 2u);
        info.pCode = moved.data();
    }
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &info, nullptr, &module) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    gModules.modules.emplace(key, module);
    return module;
}

VkPipelineCache driver_cache(VkDevice device) {
    std::lock_guard guard(gModules.lock);
    if (gModules.cache != VK_NULL_HANDLE) {
        return gModules.cache;
    }
    gModules.device = device;
    if (!gModules.file_read) {
        gModules.file_read = true;
        // Named for what the data is valid for: the device, its driver build and the driver's cache UUID.
        gModules.cache_file = shader_cache_directory() / ("vk_pipelines-" + vk::driver_key(vk::Context::get().identity()) + ".bin");
        std::error_code ignored;
        std::filesystem::remove(shader_cache_directory() / "vk_pipelines.bin", ignored);  // the one file every GPU shared
        if (vk::Context::get().quirks().no_cache_file) {
            // Nothing is read; write_driver_cache writes nothing either.
        } else if (std::ifstream in(gModules.cache_file, std::ios::binary | std::ios::ate); in) {
            std::vector<char> file(static_cast<std::size_t>(in.tellg()));
            in.seekg(0);
            in.read(file.data(), static_cast<std::streamsize>(file.size()));
            gModules.initial = unwrap_cache_file(file);
        }
        gModules.on_disk = gModules.initial.empty() ? 0u : bytes_hash(gModules.initial);
        gModules.stale = false;
    }
    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    info.initialDataSize = gModules.initial.size();
    info.pInitialData = gModules.initial.empty() ? nullptr : gModules.initial.data();
    gModules.accepted = 0u;
    if (vkCreatePipelineCache(device, &info, nullptr, &gModules.cache) != VK_SUCCESS) {
        info.initialDataSize = 0u;
        info.pInitialData = nullptr;
        vkCreatePipelineCache(device, &info, nullptr, &gModules.cache);
    } else if (!gModules.initial.empty()) {
        gModules.accepted = gModules.on_disk;
    }
    if (gModules.cache != VK_NULL_HANDLE) {
        std::vector<char>().swap(gModules.initial);
    }
    return gModules.cache;
}

}  // namespace

gpu::Pipeline* Pipelines::build(const PipelineEntry& entry, unsigned variant, unsigned aux) {
    return build_vk(entry, variant, aux, false);
}

gpu::Pipeline* Pipelines::build_fast(const PipelineEntry& entry, unsigned variant, unsigned aux) {
    return vk::Context::get().pipeline_libraries() ? build_vk(entry, variant, aux, true) : nullptr;
}

// `fast`: only the quick link of library parts, or null (the caller builds the whole pipeline); else the optimised link when
// the device has libraries, and the monolithic pipeline when that is not possible.
gpu::Pipeline* Pipelines::build_vk(const PipelineEntry& entry, unsigned variant, unsigned aux, bool fast) {
    const NebulaPipelineDesc& desc = entry.desc;
    const auto* layout = static_cast<const vk::RenderLayout*>(root_);
    const VkDevice device = device_;
    const unsigned samples_log2 = variant & kSceneVariantSamplesMask;
    const unsigned program = program_variant(desc.vertex, desc.pixel, aux,
        (desc.state & NEBULA_STATE_PIXEL_SHADING) != 0u ? 0u : samples_log2);
    const ProgramBytes vs = program_bytes(desc.vertex, program, false);
    const ProgramBytes ps = program_bytes(desc.pixel, program, true);
    if (vs.size == 0u || ps.size == 0u) {
        std::fprintf(stderr, "[pipelines] no program %llx %llx variant %u\n", static_cast<unsigned long long>(desc.vertex),
                     static_cast<unsigned long long>(desc.pixel), program);
        return nullptr;
    }
    const unsigned bound = aux;  // the targets beside the colour (program_table.h)
    // 7, the clear layer's first interface: the visibility form alone writes its word (none: the draw names nothing).
    const bool vis_written = aux_vis_form(bound) && program == kProgramVis;
    if (bound == kAuxFirstInterface && !vis_written) {
        return nullptr;
    }
    const VkShaderModule vs_module = module_of(device, vs);
    // The shared pass has the motion at output 1 and the mask at 2; a reactive program writes its mask to output 1.
    const VkShaderModule ps_module = module_of(device, ps, bound == kAuxSharedReactive);
    if (vs_module == VK_NULL_HANDLE || ps_module == VK_NULL_HANDLE) {
        return nullptr;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs_module;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps_module;
    stages[1].pName = "main";

    // What the vertex program reads; each from the list if named there, else the stream of zeros. A stride belongs to a
    // pipeline here, so the description's input strides decide the bindings.
    const std::vector<bool> reads = input_locations(vs);
    std::vector<VkVertexInputAttributeDescription> attributes;
    attributes.reserve(reads.size());
    std::vector<bool> placed(reads.size(), false);
    VkVertexInputBindingDescription bindings[gpu::kStreamCount]{};
    std::uint32_t binding_count = 0u;
    const auto bind = [&](std::uint32_t slot, std::uint32_t stride) {
        for (std::uint32_t i = 0; i < binding_count; ++i) {
            if (bindings[i].binding == slot) {
                return;
            }
        }
        bindings[binding_count++] = {slot, stride, VK_VERTEX_INPUT_RATE_VERTEX};
    };
    const auto add = [&](std::uint32_t location, VkFormat format, std::uint32_t slot, std::uint32_t stride, std::uint32_t offset) {
        if (location >= reads.size() || !reads[location] || placed[location]) {
            return;
        }
        placed[location] = true;
        attributes.push_back({location, slot, format, offset});
        bind(slot, stride);
    };
    const std::uint32_t position_stride = desc.position_stride != 0u ? desc.position_stride : 12u;
    add(kPosition, VK_FORMAT_R32G32B32_SFLOAT, gpu::kStreamPosition, position_stride, 0u);
    if (desc.position_stride == 0u) {
        add(kMatrix, VK_FORMAT_R32_UINT, gpu::kStreamMatrix, 4u, 0u);
    }
    if (aux_motion_form(aux)) {
        add(kBefore, VK_FORMAT_R32G32B32_SFLOAT, gpu::kStreamBefore, position_stride, 0u);
    }
    for (const NebulaLayoutInput& input : entry.inputs) {
        const bool zero = input.stream == NEBULA_STREAM_ZERO;
        const std::uint32_t slot = zero ? std::uint32_t{gpu::kStreamZero} : std::uint32_t{input.stream};
        if (slot >= gpu::kStreamCount) {
            continue;  // no such buffer slot: the input reads zero like one a program names without a list entry
        }
        add(input_location(input.semantic), input_format(input.format), slot, zero ? 0u : input.stride, input.offset);
    }
    for (std::uint32_t location = 0; location < reads.size(); ++location) {
        add(location, location_format(location), gpu::kStreamZero, 0u, 0u);
    }
    VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex_input.vertexBindingDescriptionCount = binding_count;
    vertex_input.pVertexBindingDescriptions = bindings;
    vertex_input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
    vertex_input.pVertexAttributeDescriptions = attributes.data();

    VkPipelineInputAssemblyStateCreateInfo input_assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1u;
    viewport.scissorCount = 1u;

    const std::uint32_t state = desc.state;
    // The viewport flips y as D3D's does, so clockwise is front as there. Culling all has no state: the walker draws nothing.
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;
    switch ((state >> 15u) & 3u) {
    case NEBULA_CULL_BACK: raster.cullMode = VK_CULL_MODE_BACK_BIT; break;
    case NEBULA_CULL_FRONT: raster.cullMode = VK_CULL_MODE_FRONT_BIT; break;
    default: raster.cullMode = VK_CULL_MODE_NONE; break;
    }
    // D3D clamps fragment depth to the viewport's range and clips primitives to it (depth clears at the far plane rely on
    // the clamp).
    VkPipelineRasterizationDepthClipStateCreateInfoEXT depth_clip{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_DEPTH_CLIP_STATE_CREATE_INFO_EXT};
    if (layout->depth_clamp && layout->depth_clip_enable) {
        raster.depthClampEnable = VK_TRUE;
        depth_clip.depthClipEnable = VK_TRUE;
        raster.pNext = &depth_clip;
    }

    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(1u << samples_log2);

    // Depth is reversed: the game's less is greater.
    static constexpr VkCompareOp kDepth[8] = {
        VK_COMPARE_OP_NEVER, VK_COMPARE_OP_GREATER,   VK_COMPARE_OP_EQUAL,         VK_COMPARE_OP_GREATER_OR_EQUAL,
        VK_COMPARE_OP_LESS,  VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_LESS_OR_EQUAL, VK_COMPARE_OP_ALWAYS,
    };
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    if ((state & (1u << 10u)) != 0u) {
        depth.depthTestEnable = VK_TRUE;
        depth.depthCompareOp = kDepth[(state >> 11u) & 7u];
        depth.depthWriteEnable = (state & (1u << 14u)) != 0u ? VK_TRUE : VK_FALSE;
    }
    // The game's stencil in its four bits, a fading draw's test or the fade pattern's write (core/fade_stencil.h); the
    // reference of the last two is the draw's (dynamic).
    const core::StencilState stencil = core::stencil_state(state);
    if (stencil.enabled) {
        static constexpr VkCompareOp kCompare[5] = {VK_COMPARE_OP_ALWAYS, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_NOT_EQUAL,
                                                    VK_COMPARE_OP_GREATER, VK_COMPARE_OP_LESS_OR_EQUAL};
        static constexpr VkStencilOp kOp[7] = {VK_STENCIL_OP_KEEP,    VK_STENCIL_OP_INCREMENT_AND_CLAMP,
                                               VK_STENCIL_OP_DECREMENT_AND_CLAMP, VK_STENCIL_OP_ZERO,
                                               VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_INCREMENT_AND_WRAP,
                                               VK_STENCIL_OP_DECREMENT_AND_WRAP};
        depth.stencilTestEnable = VK_TRUE;
        const auto face = [&stencil](const core::StencilFace& side) {
            VkStencilOpState s{};
            s.failOp = VK_STENCIL_OP_KEEP;
            s.depthFailOp = VK_STENCIL_OP_KEEP;
            s.passOp = kOp[static_cast<unsigned>(side.pass)];
            s.compareOp = kCompare[static_cast<unsigned>(side.compare)];
            s.compareMask = stencil.compare_mask;
            s.writeMask = stencil.write_mask;
            return s;
        };
        depth.front = face(stencil.front);
        depth.back = face(stencil.back);
        // A clamped volume (NEBULA_STENCIL_VOLUME_CLAMPED): its depth clamped, never clipped (a back face past the far
        // plane still counts). The clip control off where the device has it; plain depthClampEnable clamps without
        // clipping otherwise. A device without depthClamp clips a face past the far plane as before.
        if (stencil.depth_clamp && layout->depth_clamp) {
            raster.depthClampEnable = VK_TRUE;
            if (layout->depth_clip_enable) {
                depth_clip.depthClipEnable = VK_FALSE;
                raster.pNext = &depth_clip;
            } else {
                raster.pNext = nullptr;
            }
        }
    }
    if (bound == kAuxFirstInterface) {
        // The first interface's own depth: the nearest water or glass draw stands (reversed: greater is nearer), whatever
        // the draw's own test, write or stencil (the scene's depth and stencil are not attached).
        const VkStencilOpState front = depth.front, back = depth.back;
        depth = VkPipelineDepthStencilStateCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.front = front;  // the dynamic reference's faces kept, the test off
        depth.back = back;
        depth.depthTestEnable = VK_TRUE;
        depth.depthCompareOp = VK_COMPARE_OP_GREATER;
        depth.depthWriteEnable = VK_TRUE;
        // Never cut by the near plane (pipelines_d3d12.cpp).
        if (layout->depth_clamp) {
            raster.depthClampEnable = VK_TRUE;
            depth_clip.depthClipEnable = VK_FALSE;
            raster.pNext = layout->depth_clip_enable ? &depth_clip : nullptr;
        }
    }

    const bool target = (variant & kSceneVariantTarget) != 0u;
    VkPipelineColorBlendAttachmentState color{};
    color.colorWriteMask =
        ((state & NEBULA_STATE_COLOR_WRITE) != 0u ? VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT : 0u) |
        ((state & (NEBULA_STATE_ALPHA_WRITE | NEBULA_STATE_ALPHA_PASS)) != 0u && target ? VK_COLOR_COMPONENT_A_BIT : 0u);
    const std::uint32_t op = state & 3u;
    if (op != NEBULA_BLEND_REPLACE) {
        color.blendEnable = VK_TRUE;
        if (op == NEBULA_BLEND_SUBTRACT) {
            color.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            color.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            color.colorBlendOp = VK_BLEND_OP_REVERSE_SUBTRACT;
        } else {
            color.srcColorBlendFactor = blend_factor((state >> 2u) & 15u);
            color.dstColorBlendFactor = blend_factor((state >> 6u) & 15u);
            color.colorBlendOp = VK_BLEND_OP_ADD;
            if (!target) {
                // No destination alpha in the scene: it reads as one.
                color.srcColorBlendFactor = no_destination_alpha(color.srcColorBlendFactor);
                color.dstColorBlendFactor = no_destination_alpha(color.dstColorBlendFactor);
            }
        }
        color.srcAlphaBlendFactor = alpha_factor(color.srcColorBlendFactor);
        color.dstAlphaBlendFactor = alpha_factor(color.dstColorBlendFactor);
        color.alphaBlendOp = color.colorBlendOp;
    }
    VkPipelineColorBlendAttachmentState targets[4]{color, {}, {}, {}};
    // Aux 4: the motion pass's second target is there and left as it is; 6 its visibility target too. 5 writes the motion
    // and the word (a program without a visibility form leaves the word), 7 the word alone.
    if (bound == 1u || bound == 5u || bound == kAuxSharedMotion) {
        targets[1].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
    }
    if (vis_written) {
        targets[2].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
    }
    if (bound == kAuxFirstInterface) {
        targets[0] = VkPipelineColorBlendAttachmentState{};
    }
    // The mask's target: beside the motion's in the shared pass (8 to 10: each draw writes its own and leaves the other).
    if (bound == 2u || bound == 3u || bound == kAuxSharedReactive) {
        VkPipelineColorBlendAttachmentState& mask = targets[bound == kAuxSharedReactive ? 2u : 1u];
        mask.blendEnable = VK_TRUE;
        mask.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        mask.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        mask.colorBlendOp = VK_BLEND_OP_MAX;
        mask.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        mask.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        mask.alphaBlendOp = VK_BLEND_OP_MAX;
        mask.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
    }
    if (bound == 3u) {
        // The effects layer: render target 2 takes the colour as the scene target blends it, 3 the product of the
        // destination factors (nothing from the source: it keeps what the destination factor lets through). Colour only.
        constexpr VkColorComponentFlags kRgb = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
        targets[2] = color;
        targets[2].colorWriteMask = kRgb;
        targets[3] = targets[2];
        targets[3].srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
        targets[3].colorBlendOp = VK_BLEND_OP_ADD;
        targets[3].dstColorBlendFactor = color.colorBlendOp == VK_BLEND_OP_ADD ? color.dstColorBlendFactor : VK_BLEND_FACTOR_ONE;
        targets[3].srcAlphaBlendFactor = alpha_factor(targets[3].srcColorBlendFactor);
        targets[3].dstAlphaBlendFactor = alpha_factor(targets[3].dstColorBlendFactor);
        targets[3].alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = aux_targets(bound);
    blend.pAttachments = targets;

    // The dynamic states of the whole pipeline and of each library part (core/pipeline_part_state.h): the stencil reference
    // is the fragment shader part's.
    struct Dynamic {
        VkDynamicState states[3]{};
        VkPipelineDynamicStateCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        explicit Dynamic(std::uint32_t kinds) {
            if ((kinds & core::kDynamicViewport) != 0u) states[info.dynamicStateCount++] = VK_DYNAMIC_STATE_VIEWPORT;
            if ((kinds & core::kDynamicScissor) != 0u) states[info.dynamicStateCount++] = VK_DYNAMIC_STATE_SCISSOR;
            if ((kinds & core::kDynamicStencilReference) != 0u) states[info.dynamicStateCount++] = VK_DYNAMIC_STATE_STENCIL_REFERENCE;
            info.pDynamicStates = states;
        }
        Dynamic(const Dynamic&) = delete;
        Dynamic& operator=(const Dynamic&) = delete;
    };
    const Dynamic dynamic_whole(core::part_dynamic_states(core::PipelinePart::Whole, stencil.draw_reference));
    const Dynamic dynamic_pre(core::part_dynamic_states(core::PipelinePart::PreRasterization, stencil.draw_reference));
    const Dynamic dynamic_fragment(core::part_dynamic_states(core::PipelinePart::FragmentShader, stencil.draw_reference));
    const VkPipelineDynamicStateCreateInfo& dynamic = dynamic_whole.info;

    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = 2u;
    info.pStages = stages;
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout->layout;
    info.renderPass = bound != 0u ? layout->aux_pass_for(variant, bound) : layout->pass_for(variant, false);
    if (info.renderPass == VK_NULL_HANDLE) {
        // The device cannot draw this variant (the effects layer's pass is absent): the walker misses this draw.
        return nullptr;
    }

    const VkPipelineCache cache = driver_cache(device);
    if (vk::Context::get().pipeline_libraries()) {
        // The four parts (made once for each distinct state of that part), linked: quickly for a draw that waits, with the
        // link-time optimisation on a worker. Any part the driver refuses sends the pipeline down the monolithic path.
        if (!gParts.told.exchange(true)) {
            std::fprintf(stderr, "[pipelines] graphics pipeline libraries: draws link their pipeline from parts at once, workers optimise the link\n");
        }
        constexpr VkPipelineCreateFlags kPart = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR | VK_PIPELINE_CREATE_RETAIN_LINK_TIME_OPTIMIZATION_INFO_BIT_EXT;
        const auto part_info = [&](VkGraphicsPipelineLibraryCreateInfoEXT& kind, VkGraphicsPipelineLibraryFlagsEXT flags) {
            kind = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT};
            kind.flags = flags;
            VkGraphicsPipelineCreateInfo part{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            part.pNext = &kind;
            part.flags = kPart;
            part.layout = layout->layout;
            part.renderPass = info.renderPass;
            part.basePipelineIndex = -1;
            return part;
        };
        PartKey input_key;
        for (std::uint32_t i = 0; i < binding_count; ++i) {
            input_key.add(std::uint64_t{bindings[i].binding} << 32u | bindings[i].stride);
        }
        for (const VkVertexInputAttributeDescription& attribute : attributes) {
            input_key.add(std::uint64_t{attribute.location} << 40u | std::uint64_t{attribute.binding} << 32u | static_cast<std::uint32_t>(attribute.format));
            input_key.add(attribute.offset);
        }
        PartKey pre_key;
        pre_key.handle(vs_module);
        pre_key.handle(info.renderPass);
        pre_key.handle(layout->layout);
        const auto u = [](auto value) { return static_cast<std::uint64_t>(value); };
        pre_key.add(u(raster.cullMode) << 8u | u(raster.depthClampEnable) << 1u | u(depth_clip.depthClipEnable));
        PartKey fragment_key;
        fragment_key.handle(ps_module);
        fragment_key.handle(info.renderPass);
        fragment_key.handle(layout->layout);
        fragment_key.add(u(depth.depthTestEnable) | u(depth.depthWriteEnable) << 1u | u(depth.depthCompareOp) << 4u |
                         u(depth.stencilTestEnable) << 8u | u(depth.front.compareOp) << 12u | u(depth.front.passOp) << 16u |
                         u(multisample.rasterizationSamples) << 24u | u(depth.back.passOp) << 32u);
        // The rest of the depth and stencil state the part is made with: two pipelines whose stencil differs only in a fail
        // operation, a mask or the reference must never share a fragment part.
        fragment_key.add(u(depth.front.failOp) | u(depth.front.depthFailOp) << 4u | u(depth.back.failOp) << 8u |
                         u(depth.back.depthFailOp) << 12u | u(depth.back.compareOp) << 16u | u(depth.depthBoundsTestEnable) << 20u |
                         u(multisample.sampleShadingEnable) << 21u | u(multisample.alphaToCoverageEnable) << 22u);
        fragment_key.add(u(depth.front.compareMask) | u(depth.front.writeMask) << 32u | u(stencil.draw_reference) << 40u);
        fragment_key.add(u(depth.front.reference) | u(depth.back.compareMask) << 32u);
        fragment_key.add(u(depth.back.writeMask) | u(depth.back.reference) << 32u);
        PartKey output_key;
        output_key.handle(info.renderPass);
        output_key.add(u(blend.attachmentCount) | u(multisample.rasterizationSamples) << 8u | u(multisample.alphaToCoverageEnable) << 16u);
        for (std::uint32_t i = 0; i < blend.attachmentCount; ++i) {
            const VkPipelineColorBlendAttachmentState& a = targets[i];
            output_key.add(u(a.blendEnable) | u(a.srcColorBlendFactor) << 4u | u(a.dstColorBlendFactor) << 9u | u(a.colorBlendOp) << 14u |
                           u(a.srcAlphaBlendFactor) << 18u | u(a.dstAlphaBlendFactor) << 23u | u(a.alphaBlendOp) << 28u |
                           u(a.colorWriteMask) << 32u);
        }
        VkGraphicsPipelineLibraryCreateInfoEXT input_kind{}, pre_kind{}, fragment_kind{}, output_kind{};
        VkGraphicsPipelineCreateInfo input_info = part_info(input_kind, VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT);
        input_info.pVertexInputState = &vertex_input;
        input_info.pInputAssemblyState = &input_assembly;
        VkGraphicsPipelineCreateInfo pre_info = part_info(pre_kind, VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT);
        pre_info.stageCount = 1u;
        pre_info.pStages = &stages[0];
        pre_info.pViewportState = &viewport;
        pre_info.pRasterizationState = &raster;
        pre_info.pDynamicState = &dynamic_pre.info;
        VkGraphicsPipelineCreateInfo fragment_info = part_info(fragment_kind, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT);
        fragment_info.stageCount = 1u;
        fragment_info.pStages = &stages[1];
        fragment_info.pMultisampleState = &multisample;
        fragment_info.pDepthStencilState = &depth;
        fragment_info.pDynamicState = dynamic_fragment.info.dynamicStateCount != 0u ? &dynamic_fragment.info : nullptr;
        VkGraphicsPipelineCreateInfo output_info = part_info(output_kind, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT);
        output_info.pMultisampleState = &multisample;
        output_info.pColorBlendState = &blend;
        const VkPipeline parts[4] = {library_part(gParts.input, input_key.value(), device, cache, input_info),
                                     library_part(gParts.pre_raster, pre_key.value(), device, cache, pre_info),
                                     library_part(gParts.fragment, fragment_key.value(), device, cache, fragment_info),
                                     library_part(gParts.output, output_key.value(), device, cache, output_info)};
        if (parts[0] != VK_NULL_HANDLE && parts[1] != VK_NULL_HANDLE && parts[2] != VK_NULL_HANDLE && parts[3] != VK_NULL_HANDLE) {
            VkPipelineLibraryCreateInfoKHR libraries{VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR};
            libraries.libraryCount = 4u;
            libraries.pLibraries = parts;
            VkGraphicsPipelineCreateInfo linked{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            linked.pNext = &libraries;
            linked.flags = fast ? 0u : VK_PIPELINE_CREATE_LINK_TIME_OPTIMIZATION_BIT_EXT;
            linked.layout = layout->layout;
            linked.renderPass = info.renderPass;
            linked.basePipelineIndex = -1;
            VkPipeline whole = VK_NULL_HANDLE;
            if (create_pipeline(device, cache, linked, whole) == VK_SUCCESS) {
                g_pipelines_made.fetch_add(1u, std::memory_order_relaxed);
                std::lock_guard guard(lock_);
                owned_.push_back(whole);
                return whole;
            }
        }
        if (fast) {
            return nullptr;  // the caller builds the whole pipeline (the optimised path, then the monolithic one)
        }
    }
    VkPipeline pipeline = VK_NULL_HANDLE;
    const auto began = std::chrono::steady_clock::now();
    VkResult result = create_pipeline(device, cache, info, pipeline);
    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST && raster.depthClampEnable == VK_TRUE) {
        // A driver that refuses the depth-clip control still draws, unclamped.
        raster.depthClampEnable = VK_FALSE;
        raster.pNext = nullptr;
        result = create_pipeline(device, cache, info, pipeline);
    }
    if (result != VK_SUCCESS) {
        if (result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            note_pipeline_out_of_memory();
        } else if (result == VK_ERROR_DEVICE_LOST) {
            note_pipeline_device_lost();
            return nullptr;  // told once, by the loss itself: every job in the queue would say it again
        }
        std::fprintf(stderr, "[pipelines] create failed %d: %llx %llx state %08x variant %u aux %u\n", static_cast<int>(result),
                     static_cast<unsigned long long>(desc.vertex), static_cast<unsigned long long>(desc.pixel), state, variant, aux);
        return nullptr;
    }
    g_pipelines_made.fetch_add(1u, std::memory_order_relaxed);
    char name[64];
    std::snprintf(name, sizeof(name), "draw %llx %llx %08x", static_cast<unsigned long long>(desc.vertex),
                  static_cast<unsigned long long>(desc.pixel), state);
    galaxy::bench::note_pipeline(name, galaxy::bench::PipelineSet::Raster, began, true);
    std::lock_guard guard(lock_);
    owned_.push_back(pipeline);
    return pipeline;
}

// The cache goes, or to the thread that ends a lost device still compiling with it (Context::retire_with). Under gModules.lock.
static void drop_driver_cache(VkDevice device) {
    const VkPipelineCache cache = std::exchange(gModules.cache, VkPipelineCache{VK_NULL_HANDLE});
    if (cache == VK_NULL_HANDLE) {
        return;
    }
    if (vk::Context::get().retiring()) {
        vk::Context::get().retire_cache(cache);
    } else {
        vkDestroyPipelineCache(device, cache, nullptr);
    }
}

// What the workers a stop left behind may still be compiling with or over, freed once they are out of the driver: on the thread
// that ends their lost device (Context::retire_with), with that device's own functions.
struct LeftBehind {
    VkDevice device = VK_NULL_HANDLE;
    std::shared_ptr<PipelineCrew> crew;
    std::vector<std::thread> threads;
    std::vector<VkPipeline> pipelines;
    std::vector<VkShaderModule> modules;
    PFN_vkDestroyPipeline destroy_pipeline = vkDestroyPipeline;
    PFN_vkDestroyShaderModule destroy_module = vkDestroyShaderModule;
    void finish() {
        for (std::thread& thread : threads) {
            thread.join();
        }
        for (const std::uint64_t stray : crew->strays()) {
            destroy_pipeline(device, (VkPipeline)stray, nullptr);
        }
        for (const VkPipeline pipeline : pipelines) {
            destroy_pipeline(device, pipeline, nullptr);
        }
        for (const VkShaderModule module : modules) {
            destroy_module(device, module, nullptr);
        }
    }
};

void Pipelines::destroy_all() noexcept {
    const VkDevice device = device_;
    if (!left_threads_.empty()) {
        // Everything the lost device's pipelines are made of goes with it; only the cache is written here, for the next one.
        const auto left = std::make_shared<LeftBehind>();
        left->device = device;
        left->crew = std::move(crew_);
        left->threads = std::move(left_threads_);
        left_threads_.clear();
        {
            std::lock_guard guard(lock_);
            left->pipelines.assign(owned_.begin(), owned_.end());
            owned_.clear();
        }
        {
            std::lock_guard parts(gParts.lock);
            for (auto* map : {&gParts.input, &gParts.pre_raster, &gParts.fragment, &gParts.output}) {
                for (const auto& [key, part] : *map) {
                    left->pipelines.push_back(part);
                }
                map->clear();
            }
            gParts.told.store(false);
        }
        {
            std::lock_guard guard(gModules.lock);
            for (const auto& [data, module] : gModules.modules) {
                left->modules.push_back(module);
            }
            gModules.modules.clear();
        }
        vk::Context::get().retire_with([left] { left->finish(); });
        write_driver_cache();
        std::lock_guard guard(gModules.lock);
        drop_driver_cache(device);
        gModules.file_read = false;
        std::vector<char>().swap(gModules.initial);
        return;
    }
    // A simulated loss leaves the queue alive; complete its references before destroying pipelines.
    // On a real loss this returns VK_ERROR_DEVICE_LOST and teardown can continue.
    if (device != VK_NULL_HANDLE) (void)vkDeviceWaitIdle(device);
    {
        // The workers are joined before this (Pipelines::shutdown); the lock keeps the list's rule the same everywhere.
        std::lock_guard guard(lock_);
        for (const VkPipeline pipeline : owned_) {
            vkDestroyPipeline(device, pipeline, nullptr);
        }
        owned_.clear();
    }
    {
        std::lock_guard parts(gParts.lock);
        for (auto* map : {&gParts.input, &gParts.pre_raster, &gParts.fragment, &gParts.output}) {
            for (const auto& [key, part] : *map) {
                vkDestroyPipeline(device, part, nullptr);
            }
            map->clear();
        }
        gParts.told.store(false);
    }
    write_driver_cache();
    std::lock_guard guard(gModules.lock);
    for (const auto& [data, module] : gModules.modules) {
        vkDestroyShaderModule(device, module, nullptr);
    }
    gModules.modules.clear();
    drop_driver_cache(device);
    gModules.file_read = false;
    std::vector<char>().swap(gModules.initial);
}

std::size_t Pipelines::save_cache() noexcept {
    return write_driver_cache();
}

bool Pipelines::cache_file_state(std::filesystem::path& file, std::uint64_t& accepted) {
    if (vk::Context::get().quirks().no_cache_file || driver_cache(device_) == VK_NULL_HANDLE) {
        return false;
    }
    std::lock_guard guard(gModules.lock);
    file = gModules.cache_file;
    accepted = gModules.accepted;
    return true;
}

std::uint64_t Pipelines::cache_file_hash() noexcept {
    std::lock_guard guard(gModules.lock);
    return gModules.stale ? 0u : gModules.on_disk;
}

}  // namespace galaxy::render::core

namespace galaxy::render::vk {

VkPipelineCache shared_pipeline_cache() {
    return core::driver_cache(Context::get().device());
}

void release_shared_pipeline_cache() noexcept {
    (void)core::write_driver_cache();
    std::lock_guard guard(core::gModules.lock);
    core::drop_driver_cache(core::gModules.device);
    core::gModules.file_read = false;
    std::vector<char>().swap(core::gModules.initial);
}

}  // namespace galaxy::render::vk
