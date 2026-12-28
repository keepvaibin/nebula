// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Vulkan device's ray tracing (vk_context.h rt_caps, rt/rt_caps.h): on a device with ray queries and acceleration
// structures the context makes the device with them and stores the capability record; on any other device it makes the
// device as before; the upload ring's buffers carry the address and build-input usage and the memory allocator the
// address flag; the tracer's start() makes nothing while the setting is off; and with the setting on the build holds
// every shader of the table and the driver makes every pass, the reference's and the water programs too, none refused
// (a refusal, or a build without the tracer's SPIR-V, fails the test). This needs a Vulkan device (a machine without
// one prints SKIPPED and exits 77, which ctest counts as skipped). Before the device: the passes' set (rt_vk_backend.h) puts each slot at the binding its
// register shifts to, its update template reads each slot where a dispatch writes it, an empty one null, and a pass's
// binds land each at its own slot.
#include "galaxy/render/gpu_types.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/rt/rt_water_device.h"
#include "galaxy/render/vk/vk_context.h"

#include "rt_vk_backend.h"

#if defined(_WIN32)
#include "galaxy/render/render_config.h"
#include "galaxy/render/streamline_bridge.h"
#include "galaxy/render/vk/streamline_vk.h"
#endif

#include <vk_mem_alloc.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string_view>
#include <thread>
#include <type_traits>

namespace {

namespace vk = galaxy::render::vk;
using galaxy::render::RtCaps;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

bool same(const RtCaps& a, const RtCaps& b) {
    return a.ray_queries == b.ray_queries && a.acceleration_structures == b.acceleration_structures && a.bindless == b.bindless &&
           a.shaders == b.shaders && a.micromaps == b.micromaps && a.unified_memory == b.unified_memory && a.enabled == b.enabled &&
           a.triangle_ids == b.triangle_ids;
}

std::uint64_t allocations(const vk::Context& context) {
    VmaTotalStatistics totals{};
    vmaCalculateStatistics(context.allocator(), &totals);
    return totals.total.statistics.allocationCount;
}

bool the_record_follows_the_device(const vk::Context& context) {
    const RtCaps& caps = context.rt_caps();
    bool ok = expect(same(caps, galaxy::render::rt_caps()), "the stored record is what the context made the device with");
    ok &= expect(caps.enabled == (caps.ray_queries && caps.acceleration_structures && caps.bindless),
                 "the device is made with ray tracing exactly when it reports everything it needs");
    ok &= expect(caps.shaders == galaxy::render::rt_shaders_present(), "the record names the build's shaders");
    ok &= expect(context.device_extension_enabled("VK_KHR_acceleration_structure") == caps.enabled, "acceleration structures follow");
    ok &= expect(context.device_extension_enabled("VK_KHR_ray_query") == caps.enabled, "ray queries follow");
    ok &= expect(context.device_extension_enabled("VK_KHR_deferred_host_operations") == caps.enabled, "deferred host operations follow");
    ok &= expect(context.device_extension_enabled("VK_EXT_opacity_micromap") == (caps.enabled && caps.micromaps),
                 "micromaps are enabled only with the rest, where the device has them");
    ok &= expect(!caps.micromaps || (caps.ray_queries && caps.acceleration_structures), "micromaps never stand alone");
    return ok;
}

bool the_ring_buffers_have_the_address(vk::Context& context) {
    using namespace galaxy::render;
    gpu::UploadMemory memory = gpu::create_upload_memory(nullptr, 1u << 16, "rt context test ring", gpu::UploadPlace::Host,
                                                         gpu::UploadUse::Any);
    bool ok = expect(static_cast<bool>(memory), "an upload ring's memory can be made");
    if (ok && context.rt_caps().enabled) {
        const vk::Context::BufferOffset at = context.resolve(memory.gpu);
        ok &= expect(at.buffer != VK_NULL_HANDLE, "the ring's address names its buffer");
        VkBufferDeviceAddressInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        info.buffer = at.buffer;
        // A buffer made without VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, or from a memory block the allocator made
        // without the address flag, gives no address (and the validation layer calls it an error).
        ok &= expect(at.buffer != VK_NULL_HANDLE && vkGetBufferDeviceAddress(context.device(), &info) != 0u,
                     "a ring's buffer has a device address where the device was made with ray tracing");
    }
    return ok;
}

bool start_makes_nothing_while_the_setting_is_off(vk::Context& context) {
    using namespace galaxy::render;
    bool ok = true;
    const std::uint64_t before = allocations(context);
    rt::set_rt_wanted(false);
    {
        rt::Backend backend;
        ok &= expect(!backend.start(context.device(), nullptr), "start refuses with the setting off");
        ok &= expect(!backend.started() && !rt::rt_active(), "and nothing runs");
    }
    ok &= expect(allocations(context) == before, "and the memory allocator holds nothing more than before");
    return ok;
}

// A set layout of one image array: what the renderer gives start() (the real one is its image array's).
VkDescriptorSetLayout stand_in_images_layout(VkDevice device) {
    const VkDescriptorSetLayoutBinding binding{0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 16u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = 1u;
    info.pBindings = &binding;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    return vkCreateDescriptorSetLayout(device, &info, nullptr, &layout) == VK_SUCCESS ? layout : VK_NULL_HANDLE;
}

// Every shader of the table in this build: rt_sources.cmake compiles them at build (a Vulkan renderer with no tracer
// SPIR-V would start no tracer, every pass refused: what the test once passed through while logging the refusals).
std::uint32_t table_shaders_held() {
    using namespace galaxy::render;
    std::uint32_t held = 0u;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        held += rt_shader(static_cast<RtShader>(index)).size != 0u ? 1u : 0u;
    }
    return held;
}

bool start_with_the_setting_on(vk::Context& context) {
    using namespace galaxy::render;
    bool ok = true;
    const RtCaps real = context.rt_caps();
    const VkDescriptorSetLayout images = stand_in_images_layout(context.device());
    ok &= expect(images != VK_NULL_HANDLE, "the stand-in image set layout is made");
    rt::set_rt_wanted(true);
    if (!real.enabled) {
        rt::Backend backend;
        ok &= expect(!backend.start(context.device(), images) && !backend.started() && !rt::rt_active(),
                     "a device made without ray tracing starts no tracer");
    } else {
        // The build holds the whole table: shaders == kRtShaders, never a tracer without its passes.
        const std::uint32_t held = table_shaders_held();
        std::cout << "tracer shaders: " << held << " of " << static_cast<unsigned>(RtShader::Count) << " in this build\n";
        ok &= expect(real.shaders && rt_shaders_present(), "the build holds the tracer's SPIR-V (rt_sources.cmake compiles it)");
        ok &= expect(held == static_cast<std::uint32_t>(RtShader::Count), "every shader of the table is in the build");
        {
            rt::Backend backend;
            ok &= expect(backend.start(context.device(), images), "the Vulkan back end starts on a device with ray queries");
            ok &= expect(backend.started() && !rt::rt_active(), "the gate stays shut while its passes' pipelines are made");
            backend.wait();
            ok &= expect(backend.poll() && !backend.failed() && rt::rt_active(), "and opens once they are all made, none refused");
            // The passes made at their first dispatch (the reference's) too: every pass of the table on this driver.
            const std::uint32_t missing = backend.make_every_pass();
            std::cout << "tracer passes: " << missing << " refused\n";
            ok &= expect(missing == 0u, "the driver makes every pass of the table: none refused");
            ok &= expect(!backend.failed(), "and the tracer still runs");
            // A heap two images share, a flat one and a volume (the walk's transient images): the device gives the memory
            // and takes both images at its start.
            {
                const rt::ImageFootprint flat = backend.image_footprint(rt::ImageFormat::Rgba16f, 640u, 360u);
                const rt::ImageFootprint volume = backend.image_footprint(rt::ImageFormat::Rgba16f, 160u, 90u, 4u);
                ok &= expect(flat.bytes != 0u && volume.bytes != 0u, "both images tell their size");
                const std::uint32_t heap = backend.make_heap(std::max(flat.bytes, volume.bytes), "shared by two images");
                ok &= expect(heap != rt::kNoHeap, "the device gives the shared heap");
                const std::uint32_t a = backend.make_placed_image(heap, 0u, rt::ImageFormat::Rgba16f, 640u, 360u, "the flat one");
                const std::uint32_t b = backend.make_placed_image(heap, 0u, rt::ImageFormat::Rgba16f, 160u, 90u, "the volume", 4u);
                ok &= expect(a != rt::kNoImage && b != rt::kNoImage && a != b, "and takes both images at its start");
                backend.free_image(a);
                backend.free_image(b);
                backend.free_heap(heap);
            }
            // Every water program (its own layouts, rt_water_device.h) on the same device.
            {
                rt::RtWaterDevice water(backend);
                ok &= expect(water.make_programs(), "every water program's pipeline is made");
            }
            backend.stop();
            ok &= expect(!rt::rt_active(), "stopping closes it");
            ok &= expect(backend.make_every_pass() != 0u, "a tracer not started has no pass");
        }
        // The same device with the shaders taken as absent: start refuses at the gate, naming them, and makes nothing.
        RtCaps without_shaders = real;
        without_shaders.shaders = false;
        set_rt_caps(without_shaders);
        {
            rt::Backend backend;
            ok &= expect(!backend.start(context.device(), images) && !rt::rt_active(), "no shaders, no tracer");
            ok &= expect(std::strstr(rt_refusal(rt_caps()), "shaders") != nullptr, "and the refusal names the shaders");
        }
        set_rt_caps(real);
    }
    rt::set_rt_wanted(false);
    if (images != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(context.device(), images, nullptr);
    }
    return ok;
}

// The passes' set, with no device: each slot at its register's binding (t at its number, u at 200 + it, b at 300 + it,
// as compile_rt_shaders.py shifts them), each binding once, the template's entry i at slot i of the block a dispatch
// fills, and every slot left empty a null descriptor of its type.
bool the_pass_set_follows_the_registers() {
    namespace pass = galaxy::render::rt::vk_pass;
    using namespace galaxy::render::rt;
    const auto table = pass::slots();
    bool ok = true;
    const auto at = [&](std::uint32_t slot, std::uint32_t binding, VkDescriptorType type) {
        return table[slot].binding == binding && table[slot].type == type;
    };
    ok &= expect(at(pass::kSlotScene, 0u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR), "the scene is t0");
    for (std::uint32_t i = 0; i < kPassBuffers; ++i) {
        ok &= expect(at(pass::kSlotBuffers + i, 1u + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER), "the pass's buffers are t1 up");
    }
    for (std::uint32_t i = 0; i < kPassTextures; ++i) {
        ok &= expect(at(pass::kSlotTextures + i, 5u + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), "its textures are t5 up");
    }
    for (std::uint32_t i = 0; i < kPassReads; ++i) {
        ok &= expect(at(pass::kSlotReads + i, 9u + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), "the images it reads are t9 up");
    }
    for (std::uint32_t i = 0; i < kPassWrites; ++i) {
        ok &= expect(at(pass::kSlotWrites + i, 200u + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE), "the images it writes are u0 up");
    }
    ok &= expect(at(pass::kSlotCounters, 208u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER), "the counters are u8");
    ok &= expect(at(pass::kSlotWriteBuffer, 209u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER), "the written buffer is u9");
    ok &= expect(at(pass::kSlotConstants, 300u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), "the frame's constants are b0");
    ok &= expect(at(pass::kSlotPassConstants, 301u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), "the pass's constants are b1");
    for (std::uint32_t i = 0; i < kPassMeshBuffers; ++i) {
        ok &= expect(at(pass::kSlotMesh + i, 21u + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER), "the mesh memory is t21 up");
    }
    const std::uint32_t sharc[4] = {30u, 31u, 210u, 211u};
    for (std::uint32_t i = 0; i < 4u; ++i) {
        ok &= expect(at(pass::kSlotSharc + i, sharc[i], VK_DESCRIPTOR_TYPE_STORAGE_BUFFER), "the SHaRC cache is t30, t31, u10, u11");
    }
    for (std::uint32_t i = 0; i < kPassSea; ++i) {
        ok &= expect(at(pass::kSlotSea + i, 32u + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), "the sea's images are t32 up");
    }
    for (std::uint32_t i = 0; i < kPassMore; ++i) {
        ok &= expect(at(pass::kSlotMore + i, 36u + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), "the images it reads past the twelve are t36 up");
    }
    std::uint32_t repeated = 0u;
    for (std::uint32_t i = 0; i < pass::kSlotCount; ++i) {
        for (std::uint32_t j = i + 1u; j < pass::kSlotCount; ++j) {
            repeated += table[i].binding == table[j].binding ? 1u : 0u;
        }
        repeated += table[i].binding == pass::kSamplerBinding ? 1u : 0u;
    }
    ok &= expect(repeated == 0u, "each binding once, none the fixed sampler's s0");
    ok &= expect(pass::count_of(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR) == 1u &&
                     pass::count_of(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) == kPassBuffers + 2u + kPassMeshBuffers + 4u &&
                     pass::count_of(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) == kPassTextures + kPassReads + kPassSea + kPassMore &&
                     pass::count_of(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) == kPassWrites &&
                     pass::count_of(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) == 2u,
                 "the pools count each type as the set holds it");
    const auto entries = pass::template_entries();
    bool entries_match = true;
    for (std::uint32_t i = 0; i < pass::kSlotCount; ++i) {
        entries_match = entries_match && entries[i].dstBinding == table[i].binding && entries[i].descriptorType == table[i].type &&
                        entries[i].dstArrayElement == 0u && entries[i].descriptorCount == 1u &&
                        entries[i].offset == std::size_t{i} * sizeof(pass::Descriptor) && entries[i].stride == sizeof(pass::Descriptor);
    }
    ok &= expect(entries_match, "the template reads slot i's descriptor, of its binding and type, at slot i of the block");
    const auto empty = pass::empty_set();
    bool all_empty = true;
    for (std::uint32_t i = 0; i < pass::kSlotCount; ++i) {
        switch (table[i].type) {
        case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR: all_empty = all_empty && empty[i].scene == VK_NULL_HANDLE; break;
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
            all_empty = all_empty && empty[i].image.imageView == VK_NULL_HANDLE && empty[i].image.sampler == VK_NULL_HANDLE &&
                        empty[i].image.imageLayout == VK_IMAGE_LAYOUT_UNDEFINED;
            break;
        default:
            all_empty = all_empty && empty[i].buffer.buffer == VK_NULL_HANDLE && empty[i].buffer.offset == 0u &&
                        empty[i].buffer.range == VK_WHOLE_SIZE;
            break;
        }
    }
    ok &= expect(all_empty, "a slot the pass leaves empty is a null descriptor of its type");
    return ok;
}

// A handle of a test's own (no device): what each lookup gives back, told apart by its number.
template <class Handle>
Handle handle(std::uint64_t value) {
    if constexpr (std::is_pointer_v<Handle>) {
        return reinterpret_cast<Handle>(static_cast<std::uintptr_t>(value));
    } else {
        return static_cast<Handle>(value);
    }
}

// A pass's set from its binds (vk_pass::fill), with no device: each bind at its own slot (a read image at the reads', the
// renderer's image in u7's place over the pass's own eighth write, the cache's buffers each at its register), a read
// image the tracer has not made yet and every slot the pass leaves alone a null of its type.
bool a_pass_set_puts_each_bind_in_its_slot() {
    namespace pass = galaxy::render::rt::vk_pass;
    using namespace galaxy::render::rt;
    PassBinds binds;
    binds.scene.handle = 0xA0u;
    binds.buffers[1] = {0x1100u, 16u};
    binds.textures[2] = {handle<void*>(0x2200u), static_cast<std::uint32_t>(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)};
    binds.reads[0] = 3u;
    binds.reads[5] = 99u;  // no image made with that number
    binds.reads[11] = 4u;
    binds.reads[kPassReadsAll - 1u] = 3u;
    binds.writes[0] = 5u;
    binds.writes[7] = 6u;  // the renderer's image takes its place
    binds.write_texture = {handle<void*>(0x2700u), 0u};
    binds.constants = {0x7000u, 256u};
    binds.pass_constants = {0x7100u, 256u};
    binds.mesh[0] = {0x8000u, 64u};
    binds.mesh[kPassMeshBuffers - 1u] = {0x8800u, 32u};
    binds.counters = true;
    binds.write_buffer = 1u;
    binds.sharc_hash_read = 2u;
    binds.sharc_data_write = 3u;
    std::array<pass::Descriptor, pass::kSlotCount> set;
    pass::fill(
        set, binds,
        [](std::uint32_t image, VkImageView& view, VkImageLayout& layout) {
            if (image < 3u || image > 6u) {
                return false;
            }
            view = handle<VkImageView>(0x3000u + image);
            layout = image == 3u ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
            return true;
        },
        [](std::uint32_t buffer, VkDescriptorBufferInfo& info) {
            if (buffer < 1u || buffer > 3u) {
                return false;
            }
            info = {handle<VkBuffer>(0x4000u + buffer), 64u * buffer, 1024u};
            return true;
        },
        [](const BufferView& view) -> VkDescriptorBufferInfo { return {handle<VkBuffer>(0x5000u), view.at, view.bytes}; },
        VkDescriptorBufferInfo{handle<VkBuffer>(0x6000u), 0u, 4096u});
    std::array<bool, pass::kSlotCount> bound{};
    bool ok = true;
    const auto image_at = [&](std::uint32_t slot, std::uint64_t view, VkImageLayout layout, const char* message) {
        bound[slot] = true;
        ok &= expect(set[slot].image.imageView == handle<VkImageView>(view) && set[slot].image.imageLayout == layout &&
                         set[slot].image.sampler == VK_NULL_HANDLE,
                     message);
    };
    const auto buffer_at = [&](std::uint32_t slot, std::uint64_t buffer, VkDeviceSize offset, VkDeviceSize range, const char* message) {
        bound[slot] = true;
        ok &= expect(set[slot].buffer.buffer == handle<VkBuffer>(buffer) && set[slot].buffer.offset == offset &&
                         set[slot].buffer.range == range,
                     message);
    };
    bound[pass::kSlotScene] = true;
    ok &= expect(set[pass::kSlotScene].scene == handle<VkAccelerationStructureKHR>(0xA0u), "the scene at t0");
    buffer_at(pass::kSlotBuffers + 1u, 0x5000u, 0x1100u, 16u, "the pass's second buffer at t2, its range resolved");
    image_at(pass::kSlotTextures + 2u, 0x2200u, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "its third texture at t7, in its own layout");
    image_at(pass::kSlotReads + 0u, 0x3003u, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "the first read image at t9, as it lies");
    image_at(pass::kSlotReads + 11u, 0x3004u, VK_IMAGE_LAYOUT_GENERAL, "the twelfth read image at t20");
    image_at(pass::kSlotMore + kPassMore - 1u, 0x3003u, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "the last of them at t42");
    image_at(pass::kSlotWrites + 0u, 0x3005u, VK_IMAGE_LAYOUT_GENERAL, "the first written image at u0, general");
    image_at(pass::kSlotWrites + kPassWrites - 1u, 0x2700u, VK_IMAGE_LAYOUT_GENERAL, "the renderer's image at u7 over the pass's own");
    buffer_at(pass::kSlotCounters, 0x6000u, 0u, 4096u, "the counters at u8");
    buffer_at(pass::kSlotWriteBuffer, 0x4001u, 64u, 1024u, "the written buffer at u9, whole");
    buffer_at(pass::kSlotConstants, 0x5000u, 0x7000u, 256u, "the frame's constants at b0");
    buffer_at(pass::kSlotPassConstants, 0x5000u, 0x7100u, 256u, "the pass's constants at b1");
    buffer_at(pass::kSlotMesh + 0u, 0x5000u, 0x8000u, 64u, "the first mesh arena at t21");
    buffer_at(pass::kSlotMesh + kPassMeshBuffers - 1u, 0x5000u, 0x8800u, 32u, "the rows at t29");
    buffer_at(pass::kSlotSharc + 0u, 0x4002u, 128u, 1024u, "the cache's hash read at t30");
    buffer_at(pass::kSlotSharc + 3u, 0x4003u, 192u, 1024u, "the cache's data write at u11");
    const auto table = pass::slots();
    std::uint32_t stray = 0u;
    for (std::uint32_t slot = 0; slot < pass::kSlotCount; ++slot) {
        if (bound[slot]) {
            continue;
        }
        switch (table[slot].type) {
        case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR: stray += set[slot].scene != VK_NULL_HANDLE ? 1u : 0u; break;
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
            stray += set[slot].image.imageView != VK_NULL_HANDLE || set[slot].image.imageLayout != VK_IMAGE_LAYOUT_UNDEFINED ? 1u : 0u;
            break;
        default:
            stray += set[slot].buffer.buffer != VK_NULL_HANDLE || set[slot].buffer.range != VK_WHOLE_SIZE ? 1u : 0u;
            break;
        }
    }
    ok &= expect(stray == 0u, "every other slot null (a read image not made, an unused cache buffer, the eighth write given up)");
    return ok;
}

// The swap chain's present mode (vk::choose_present_mode): with VSync off IMMEDIATE before MAILBOX, as Direct3D 12's
// tearing present, MAILBOX where the surface has no IMMEDIATE, FIFO where it has neither; with VSync on FIFO. Needs no
// device: run on every machine.
bool vsync_off_presents_at_once() {
    bool ok = true;
    const VkPresentModeKHR all[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR,
                                    VK_PRESENT_MODE_FIFO_RELAXED_KHR};
    const VkPresentModeKHR mailbox_first[] = {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR};
    const VkPresentModeKHR no_immediate[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR};
    const VkPresentModeKHR fifo_only[] = {VK_PRESENT_MODE_FIFO_KHR};
    ok &= expect(vk::choose_present_mode(all, false) == VK_PRESENT_MODE_IMMEDIATE_KHR &&
                     vk::choose_present_mode(mailbox_first, false) == VK_PRESENT_MODE_IMMEDIATE_KHR,
                 "VSync off presents at once (IMMEDIATE) wherever the surface offers it, before MAILBOX, in any order listed");
    ok &= expect(vk::choose_present_mode(no_immediate, false) == VK_PRESENT_MODE_MAILBOX_KHR, "MAILBOX where there is no IMMEDIATE");
    ok &= expect(vk::choose_present_mode(fifo_only, false) == VK_PRESENT_MODE_FIFO_KHR, "waits for the display where the surface has neither");
    ok &= expect(vk::choose_present_mode(all, true) == VK_PRESENT_MODE_FIFO_KHR, "VSync on: waits for the display");
    // A FIFO swap chain's images: a present wait's three in flight and the one on the screen; without one the least and one.
    ok &= expect(vk::fifo_images(2u, true) == 4u && vk::fifo_images(3u, true) == 4u && vk::fifo_images(4u, true) == 4u && vk::fifo_images(6u, true) == 6u,
                 "FIFO with a present wait: four images at least, one more than a small surface's least, the least of a large one");
    ok &= expect(vk::fifo_images(1u, false) == 2u && vk::fifo_images(2u, false) == 3u && vk::fifo_images(4u, false) == 4u && vk::fifo_images(6u, false) == 6u,
                 "FIFO bounded by its images: one more than a small surface's least, the least of a large one");
    return ok;
}

// A display's turn that changes alone is followed once it holds (vk::surface_transform_settled): the unlock's back and forth
// of game (10).log (identity, a quarter turn, identity, a quarter turn within half a second) makes one swap chain, not
// four. Needs no device.
bool surface_turn_waits_until_it_holds() {
    bool ok = true;
    constexpr auto id = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    constexpr auto quarter = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
    constexpr std::int64_t ms = 1'000'000;
    vk::SurfaceTransformWatch watch;
    int remade = 0;
    VkSurfaceTransformFlagBitsKHR made = id;
    // Frames every 8 ms: a quarter turn at 0-120 ms, identity at 120-240, a quarter turn from 240 on.
    for (std::int64_t t = 0; t < 1000 * ms; t += 8 * ms) {
        const VkSurfaceTransformFlagBitsKHR current = t < 120 * ms ? quarter : t < 240 * ms ? id : quarter;
        if (vk::surface_transform_settled(watch, current, made, t)) {
            made = current;
            watch.armed = false;
            ++remade;
        }
    }
    ok &= expect(remade == 1 && made == quarter, "the unlock's turns back and forth make one swap chain, for the turn that held");
    vk::SurfaceTransformWatch still;
    ok &= expect(!vk::surface_transform_settled(still, id, id, 0) && !still.armed, "the same turn asks for nothing");
    ok &= expect(!vk::surface_transform_settled(still, quarter, id, 0) && !vk::surface_transform_settled(still, quarter, id, 249 * ms) &&
                     vk::surface_transform_settled(still, quarter, id, 250 * ms),
                 "a new turn is followed once it has held 250 ms");
    return ok;
}

// A lost device still in the driver's hands (a compile that cannot be cut short) holds nobody (F-027): shutdown() returns, the
// next device is made beside it, and the old one goes once `finish` is done. Linux (Context::kLostDeviceFirst): shutdown()
// waits for that compile, which ends by itself, and the old device is gone before the next is made.
bool a_device_that_still_compiles_is_left_behind(vk::Context& context) {
    const VkDevice old = context.device();
    const auto destroy = reinterpret_cast<PFN_vkDestroySampler>(vkGetDeviceProcAddr(old, "vkDestroySampler"));
    VkSampler sampler = VK_NULL_HANDLE;  // a child of the old device, freed by `finish`
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    bool ok = expect(vkCreateSampler(old, &info, nullptr, &sampler) == VK_SUCCESS, "a sampler of the old device");
    std::atomic<bool> release{false}, finished{false}, gave_up{false}, let_go{false};
    context.retire_with([&, old, sampler, destroy] {
        const auto began = std::chrono::steady_clock::now();
        while (!release.load() && !gave_up.load()) {
            // A shutdown that waits for this compile would wait for ever. Once it has let go, the new device takes its time.
            gave_up.store(!let_go.load() && std::chrono::steady_clock::now() - began > std::chrono::seconds(20));
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        destroy(old, sampler, nullptr);
        finished.store(true);
    });
    ok &= expect(context.retiring(), "the device is to be left behind");
    if constexpr (vk::Context::kLostDeviceFirst) {
        const std::uint32_t before = context.retired_ended();
        std::thread compile([&] {  // the compile ends by itself, whatever the renderer does
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            release.store(true);
        });
        context.shutdown();
        ok &= expect(release.load() && finished.load() && !gave_up.load(), "the shutdown waited for the compile");
        ok &= expect(context.retired_ended() == before + 1u, "and the old device went with it");
        compile.join();
        ok &= expect(!context.retiring() && context.device() == VK_NULL_HANDLE, "the context holds the old device no more");
        ok &= expect(context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME}), "a new device after the old one");
        return ok && start_with_the_setting_on(context);
    }
    context.shutdown();
    let_go.store(true);
    ok &= expect(!finished.load() && !gave_up.load(), "the shutdown did not wait for the compile");
    ok &= expect(!context.retiring() && context.device() == VK_NULL_HANDLE, "the context holds the old device no more");
    ok &= expect(context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME}), "a new device beside the old one");
    ok &= expect(context.device() != VK_NULL_HANDLE && context.device() != old && !finished.load(), "both devices live");
    ok &= start_with_the_setting_on(context);  // the tracer starts on the new one
    release.store(true);
    context.join_retired();
    ok &= expect(finished.load() && !gave_up.load(), "the old device went after its compile");
    return ok;
}

// A lost device's end holds up the next instance for seconds where every processor is busy (F-003): it waits for the new device.
// Linux (Context::kLostDeviceFirst): it is over before shutdown() returns.
bool a_lost_device_goes_after_the_new_one_is_made(vk::Context& context) {
    const std::uint32_t before = context.retired_ended();
    context.shutdown(true);
    bool ok = expect(context.device() == VK_NULL_HANDLE, "the context holds the lost device no more");
    if constexpr (vk::Context::kLostDeviceFirst) {
        ok &= expect(context.retired_ended() == before + 1u, "the lost device is gone before a new one can be made");
        return expect(context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME}), "the new device") && ok;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));  // several times what the end takes on an idle machine
    ok &= expect(context.retired_ended() == before, "the lost device is kept until there is a new one");
    ok &= expect(context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME}), "the new device");
    const auto began = std::chrono::steady_clock::now();
    while (context.retired_ended() == before && std::chrono::steady_clock::now() - began < std::chrono::seconds(60)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ok &= expect(context.retired_ended() == before + 1u, "the lost device goes by itself then");
    ok &= expect(std::chrono::steady_clock::now() - began >= vk::Context::kLostDeviceRest, "but leaves the new device alone at first");
    context.join_retired();
    if constexpr (vk::Context::kLostDeviceRest > std::chrono::milliseconds(0)) {
        // The end of the program waits for no rest: `losses` old devices, all at rest, end at once. Where every processor is busy
        // the end itself can take longer than that: such a try says nothing, and the next one is made. A rest makes every try long.
        const auto ends_at_once = [&](std::uint32_t losses, const auto& end) {
            for (int tries = 0; ok && tries < 12; ++tries) {
                const std::uint32_t ended = context.retired_ended();
                for (std::uint32_t loss = 0; loss < losses; ++loss) {
                    context.shutdown(true);
                    ok &= expect(context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME}), "a new device after each loss");
                }
                const auto asked = std::chrono::steady_clock::now();
                end();
                const auto took = std::chrono::steady_clock::now() - asked;
                ok &= expect(context.retired_ended() == ended + losses, "every lost device ends when the end is waited for");
                if (took < vk::Context::kLostDeviceRest / 2) return true;
            }
            return false;
        };
        ok &= expect(ends_at_once(1u, [&] { context.join_retired(); }), "and at once");
        // The program ends on another thread than the render thread's (RenderCore::save_pipelines_at_exit).
        ok &= expect(ends_at_once(2u, [&] { std::thread([&] { context.join_retired(); }).join(); }), "and neither of two rests first");
        const std::uint32_t before_two = context.retired_ended();
        context.join_retired();
        ok &= expect(context.retired_ended() == before_two && context.device() != VK_NULL_HANDLE, "a second wait changes nothing");
    }
    const std::uint32_t ended = context.retired_ended();
    // No new device comes: the end of the program lets the old one go.
    context.shutdown(true);
    context.join_retired();
    ok &= expect(context.retired_ended() == ended + 1u, "nothing is left behind at the end");
    ok &= expect(context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME}), "a device for what follows");
    return ok;
}

#if defined(_WIN32)
// Streamline starts again with each new device: nvngx_dlssg.dll outlives slShutdown with a pointer into sl.common.dll, which the
// next start calls, so that library comes back to its old address each time (streamline_common.h CommonPlace). Another thread's
// memory, asked for at that address between the two, goes elsewhere.
bool streamline_starts_again(vk::Context& context) {
    namespace streamline = galaxy::render::streamline;
    if (!streamline::dlss_supported()) {
        std::cout << "streamline: NOT RUN (no DLSS on this device, or its files are not installed)\n";
        return true;
    }
    const galaxy::render::RenderConfig chosen = galaxy::render::get_render_config();
    const bool rr = streamline::dlss_rr_supported();
    void* const common = GetModuleHandleW(L"sl.common.dll");
    bool ok = expect(common != nullptr, "sl.common.dll is loaded");
    std::uint32_t generations = 0u, with_generation = 0u;
    for (const unsigned generation : {1u, 0u, 1u, 0u}) {  // each start with another set of plugins
        for (const bool lost : {false, true}) {
            galaxy::render::RenderConfig config = chosen;
            config.frame_generation = generation;
            galaxy::render::set_render_config(config);
            context.shutdown(lost);
            void* const taken = VirtualAlloc(common, 1u, MEM_RESERVE, PAGE_NOACCESS);
            ok &= expect(taken == nullptr, "the library's addresses are kept for it");
            const bool made = context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME});
            ok &= expect(made && streamline::dlss_supported(), "DLSS again on the next device");
            ok &= expect(GetModuleHandleW(L"sl.common.dll") == common, "its library where it was");
            ok &= expect(streamline::dlss_rr_supported() == rr, "and Ray Reconstruction, where it was");
            ++generations;
            with_generation += streamline::frame_generation_supported() ? 1u : 0u;
            if (taken != nullptr) {
                VirtualFree(taken, 0u, MEM_RELEASE);
            }
            if (!ok) {
                break;
            }
        }
        if (!ok) {
            break;
        }
    }
    context.join_retired();
    std::cout << "streamline: " << generations << " starts after the first, " << with_generation << " with frame generation, Ray Reconstruction "
              << (rr ? "yes" : "no") << '\n';
    galaxy::render::set_render_config(chosen);
    return ok;
}

// Streamline refuses a device, or (`elsewhere`) its library finds its old addresses taken, where the next call could crash: the
// device is made all the same, without DLSS and with nothing of Streamline in its calls, and no later device asks Streamline again.
bool a_device_plays_without_streamline(vk::Context& context, bool elsewhere) {
    namespace streamline = galaxy::render::streamline;
    if (!streamline::dlss_supported()) {
        return true;
    }
    auto* const common = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(L"sl.common.dll"));
    context.shutdown();
    bool ok = true;
    if (elsewhere) {  // what CommonPlace keeps is given away, and the second 64 KB taken
        ok &= expect(VirtualFree(common, 0u, MEM_RELEASE) != 0, "the addresses were kept");
        ok &= expect(VirtualAlloc(common + 0x10000, 1u, MEM_RESERVE, PAGE_NOACCESS) != nullptr, "and are taken now");
    } else {
        vk::streamline_vk::fail_next_attach();
    }
    ok &= expect(context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME}), "a device without Streamline");
    const auto without = [&] {
        const auto own = vkGetDeviceProcAddr(context.device(), "vkQueuePresentKHR");
        bool none = expect(!streamline::dlss_supported() && !streamline::dlss_rr_supported() && !streamline::frame_generation_supported() &&
                               !streamline::latency_ready(),
                           "nothing of Streamline's is offered");
        none &= expect(!vk::streamline_vk::presents_through_streamline(), "no present goes through it");
        none &= expect(reinterpret_cast<void*>(vkQueuePresentKHR) == reinterpret_cast<void*>(own), "the present is the driver's own");
        none &= expect(galaxy::render::dlss_min_render_width(1u, 1920u, 1080u) == 0u, "the settings' question has no answer");
        return none;
    };
    ok &= without();
    for (const bool lost : {true, false}) {
        context.shutdown(lost);
        ok &= expect(!vk::streamline_vk::start(), "Streamline is not asked again");
        ok &= expect(context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME}), "the next device");
        ok &= without();
    }
    context.join_retired();
    return ok;
}
#endif

}  // namespace

// The async compute queue's submissions follow one another (W-2): each waits on the async timeline for the value the one before
// it signalled, the first for nothing. Planted: a chain that waits for nothing after the first.
bool the_async_queue_waits_for_its_last_submission() {
    namespace va = galaxy::render::rt::vk_async;
    bool ok = expect(va::chain(0u).wait == 0u && va::chain(0u).signal == 1u, "the first async submission waits for nothing and signals 1");
    std::uint64_t last = 0u;
    for (int i = 0; i < 4; ++i) {
        const va::Step step = va::chain(last);
        ok &= expect(step.wait == last && step.signal == last + 1u, "each later one waits for the value before it and signals the next");
        last = step.signal;
    }
    const auto unchained = [](std::uint64_t l) { return va::Step{0u, l + 1u}; };
    ok &= expect(unchained(3u).wait != va::chain(3u).wait, "planted: a submission that waits for nothing is told apart");
    return ok;
}

// A memory dependency after programs belongs to the stream it is recorded in (W-2): one recorded on the graphics queue
// (program_reads) leaves the async stream's writes owed, and the async stream's first dispatch after them takes its own.
// Planted: one flag for both streams, as it was, lets the graphics queue's dependency clear the async stream's.
bool a_dependency_orders_only_its_own_queue() {
    namespace va = galaxy::render::rt::vk_async;
    va::Written w;
    w.use(va::Stream::Async);
    bool ok = expect(!w.before_dispatch(), "an async stream's first dispatch has nothing written before it");
    w.after_dispatch(true);
    w.use(va::Stream::Graphics);
    ok &= expect(!w.before_dispatch(), "the graphics stream owes nothing for the async stream's writes");
    w.after_dispatch(true);
    w.depended();  // program_reads on the graphics queue
    ok &= expect(!w.written(va::Stream::Graphics) && w.written(va::Stream::Async), "the graphics queue's dependency clears its own flag alone");
    w.use(va::Stream::Async);
    ok &= expect(w.before_dispatch(), "the async stream's next dispatch takes its own dependency after its writes");
    ok &= expect(!w.before_dispatch(), "once taken, it is owed no more");
    w.after_dispatch(true);
    w.begin_async();
    ok &= expect(!w.written(va::Stream::Async), "a new async submission starts clean (the wait on the one before orders it)");
    // Planted: the same order with the single flag it was (async writes, graphics program_reads, async again): that async
    // dispatch took no barrier after its stream's writes, where the streams' own flags give it one.
    bool single = false;
    single = true;                          // the async dispatch wrote
    single = false;                         // program_reads on the graphics queue
    const bool single_barrier = single;     // the next async dispatch
    va::Written own;
    own.use(va::Stream::Async);
    (void)own.before_dispatch();
    own.after_dispatch(true);
    own.use(va::Stream::Graphics);
    own.depended();
    own.use(va::Stream::Async);
    ok &= expect(!single_barrier && own.before_dispatch(), "planted: one flag for both streams drops the async barrier; one each keeps it");
    return ok;
}

int main(int argc, char** argv) {
    if (!vsync_off_presents_at_once() || !surface_turn_waits_until_it_holds() || !the_pass_set_follows_the_registers() || !a_pass_set_puts_each_bind_in_its_slot() ||
        !the_async_queue_waits_for_its_last_submission() || !a_dependency_orders_only_its_own_queue()) {
        return 1;
    }
    vk::Context& context = vk::Context::get();
    if (!context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME})) {
        std::cout << "SKIPPED: no Vulkan device here (" << context.failure() << ")\n";
        return 77;  // nothing was judged: skipped, never passed
    }
    const RtCaps& caps = context.rt_caps();
    std::cout << "device \"" << context.device_name() << "\": ray-queries=" << caps.ray_queries
              << " acceleration-structures=" << caps.acceleration_structures << " bindless=" << caps.bindless
              << " micromaps=" << caps.micromaps << " triangle-ids=" << caps.triangle_ids << " shaders=" << caps.shaders
              << " enabled=" << caps.enabled << '\n';
    bool ok = the_record_follows_the_device(context);
    // A device takes seconds to make on a busy PC where Streamline starts with it, so on Windows each of these checks is a run of
    // its own beside the first (rt_sources.cmake). After "refused" and "elsewhere" Streamline is off in the program.
    const std::string_view part = argc > 1 ? argv[1] : "";
    if (part == "lost") {
        ok &= a_lost_device_goes_after_the_new_one_is_made(context);
#if defined(_WIN32)
    } else if (part == "again") {
        ok &= streamline_starts_again(context);
    } else if (part == "refused" || part == "elsewhere") {
        ok &= a_device_plays_without_streamline(context, part == "elsewhere");
#endif
    } else if (!part.empty()) {
        ok = expect(false, "a part this test has");
    } else {
        ok &= the_ring_buffers_have_the_address(context);
        ok &= start_makes_nothing_while_the_setting_is_off(context);
        ok &= start_with_the_setting_on(context);
        ok &= a_device_that_still_compiles_is_left_behind(context);
#if !defined(_WIN32)
        ok &= a_lost_device_goes_after_the_new_one_is_made(context);
#endif
    }
    context.shutdown();
    ok &= expect(!galaxy::render::rt_caps().enabled, "shutting the device down clears the record");
    if (ok) {
        std::cout << "rt vulkan context tests passed\n";
    }
    return ok ? 0 : 1;
}
