// SPDX-License-Identifier: GPL-3.0-only
// The Vulkan device's ray tracing (vk_context.h rt_caps, rt/rt_caps.h): on a device with ray queries and acceleration
// structures the context makes the device with them and stores the capability record; on any other device it makes the
// device as before; the upload ring's buffers carry the address and build-input usage and the memory allocator the
// address flag; the tracer's start() makes nothing while the setting is off; and with the setting on it gets as far as
// the build's shader bytes allow. This needs a Vulkan device (a machine without one prints SKIPPED and passes).
#include "galaxy/render/gpu_types.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/vk/vk_context.h"

#include <vk_mem_alloc.h>

#include <cstdint>
#include <cstring>
#include <iostream>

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
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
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
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = 1u;
    info.pBindings = &binding;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    return vkCreateDescriptorSetLayout(device, &info, nullptr, &layout) == VK_SUCCESS ? layout : VK_NULL_HANDLE;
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
    } else if (real.shaders) {
        // A build with the tracer's SPIR-V: start succeeds on this device and the gate opens.
        rt::Backend backend;
        ok &= expect(backend.start(context.device(), images), "the Vulkan back end starts on a device with ray queries");
        ok &= expect(backend.started() && !rt::rt_active(), "the gate stays shut while its passes' pipelines are made");
        backend.wait();
        ok &= expect(backend.poll() && !backend.failed() && rt::rt_active(), "and opens once they are all made");
        backend.stop();
        ok &= expect(!rt::rt_active(), "stopping closes it");
    } else {
        // No shader bytes in this build: start refuses at the gate, naming the missing shaders.
        {
            rt::Backend backend;
            ok &= expect(!backend.start(context.device(), images) && !rt::rt_active(), "no shaders, no tracer");
            ok &= expect(std::strstr(rt_refusal(rt_caps()), "shaders") != nullptr, "and the refusal names the shaders");
        }
        // The same record with the shaders taken as present: every check in start() before the pipelines passes on this
        // device (limits, formats, wave features, query pools, the passes' set layout), and the pipelines (made on threads
        // of their own after it) are what fail.
        RtCaps with_shaders = real;
        with_shaders.shaders = true;
        set_rt_caps(with_shaders);
        {
            rt::Backend backend;
            const bool began = backend.start(context.device(), images);
            backend.wait();
            ok &= expect(began && !backend.poll() && backend.failed() && !rt::rt_active(),
                         "without shader bytes the passes' pipelines are refused: the tracer fails and never runs");
        }
        set_rt_caps(real);
    }
    rt::set_rt_wanted(false);
    if (images != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(context.device(), images, nullptr);
    }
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
    ok &= expect(vk::choose_present_mode(fifo_only, false) == VK_PRESENT_MODE_FIFO_KHR, "FIFO where the surface has neither");
    ok &= expect(vk::choose_present_mode(all, true) == VK_PRESENT_MODE_FIFO_KHR, "VSync on: FIFO");
    return ok;
}

}  // namespace

int main() {
    if (!vsync_off_presents_at_once()) {
        return 1;
    }
    vk::Context& context = vk::Context::get();
    if (!context.initialize("", false, {VK_KHR_SURFACE_EXTENSION_NAME})) {
        std::cout << "SKIPPED: no Vulkan device here (" << context.failure() << ")\n";
        return 0;
    }
    const RtCaps& caps = context.rt_caps();
    std::cout << "device \"" << context.device_name() << "\": ray-queries=" << caps.ray_queries
              << " acceleration-structures=" << caps.acceleration_structures << " bindless=" << caps.bindless
              << " micromaps=" << caps.micromaps << " triangle-ids=" << caps.triangle_ids << " shaders=" << caps.shaders
              << " enabled=" << caps.enabled << '\n';
    bool ok = the_record_follows_the_device(context);
    ok &= the_ring_buffers_have_the_address(context);
    ok &= start_makes_nothing_while_the_setting_is_off(context);
    ok &= start_with_the_setting_on(context);
    context.shutdown();
    ok &= expect(!galaxy::render::rt_caps().enabled, "shutting the device down clears the record");
    if (ok) {
        std::cout << "rt vulkan context tests passed\n";
    }
    return ok ? 0 : 1;
}
