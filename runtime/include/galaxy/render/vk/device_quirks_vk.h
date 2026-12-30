// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Which GPU and driver the Vulkan backend runs on, and what that driver is known to get wrong. The known-bug table is the part of known driver tables, ANGLE's vk_renderer features and
// Dawn's Vulkan toggles that touches what Nebula uses; each entry in device_quirks_vk.cpp names its source.
// PipelineCacheVk's self-test adds what this device's driver refuses (PipelineCompat), kept per driver.
#pragma once

#include <volk.h>

#include <array>
#include <cstdint>
#include <string>

namespace galaxy::render::vk {

enum class DriverKind : std::uint8_t {
    Unknown,
    QualcommProprietary,
    ArmProprietary,      // Mali, and Huawei's Maleoon (which reports ARM's driver)
    ImaginationProprietary,
    SamsungProprietary,  // Xclipse
    MesaTurnip,
    MesaPanVK,
    MesaOther,
    SwiftShader,
    NvidiaProprietary,
    AmdProprietary,
    IntelProprietary,
    MoltenVK,
    Other,
};

struct DriverVersion {
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    std::uint32_t patch = 0;
    [[nodiscard]] bool at_least(std::uint32_t a, std::uint32_t b, std::uint32_t c) const noexcept {
        return major != a ? major > a : minor != b ? minor > b : patch >= c;
    }
};

struct DeviceIdentity {
    std::uint32_t vendor_id = 0;
    std::uint32_t device_id = 0;
    std::uint32_t api_version = 0;
    std::uint32_t raw_driver_version = 0;
    DriverKind driver = DriverKind::Unknown;
    DriverVersion driver_version;
    std::string device_name;
    std::string driver_name;  // VK_KHR_driver_properties, where the driver has it
    std::string driver_info;
    std::array<std::uint8_t, VK_UUID_SIZE> pipeline_cache_uuid{};
};

// Workarounds the table turns on. Everything Nebula needs from the device beyond these is a capability the device
// reports (features, extensions, formats): the context enables only what the device has.
struct DeviceQuirks {
    // scene target clears drawn instead of vkCmdClearAttachments (which races with draws on older Qualcomm drivers).
    bool clear_with_draw = false;
    // Readback buffers in host-coherent memory (cached memory reads back slower on Mali and Adreno).
    bool coherent_readback = false;
    // Render passes clear by command, not by load op (PowerVR's load-op clears are broken).
    bool clear_by_command = false;
    // Scene depth D24S8, not D32F with stencil (Adreno's 32-bit depth clears have no effect).
    bool depth_d24 = false;
    // The same where the device cannot ray trace (ARM's driver): a tile-based GPU keeps half as many bytes of depth and
    // stencil on chip and writes half as many. A device that can trace keeps D32F: the setting changes in play.
    bool depth_d24_untraced = false;
    // No pipeline cache file is read or written (MoltenVK compiles every shader of a cache it is given as it reads it,
    // on the thread that made the cache; Metal keeps what it compiled itself).
    bool no_cache_file = false;
    // The device is not asked for VK_KHR_present_id and VK_KHR_present_wait (frames are bounded by their fences): NVIDIA's own
    // driver outside Windows, every version. Users reported programs frozen inside vkQueuePresentKHR on its Linux versions 570
    // to 590 (NVIDIA's developer forum; NVIDIA named no cause) and a spin of one core inside vkWaitForPresentKHR on Wayland in
    // 595. 620.85.02 was run both ways (P-344: an RTX 4070 Laptop GPU, KDE Plasma 6.8.4, VSync on, 200 s and 600 s with the
    // window resized, minimised and refocused): no freeze and no spin. But under X11 (Xwayland) its present wait returns a
    // fixed 3.3 ms (sd 0.3) after each present, whatever the refresh (Intel's, on the same panel, 1.3 to 17 ms with the
    // refresh's phase): Linux's display clock, fitted to those returns (platform/sdl/display_clock.cpp), ran the game at
    // 60.24 steps a second at 240 Hz, against 60.00 with the frame fences. On Wayland the swap chain's present ids come from
    // present timing, and its wait is unchanged by this. So it stays, for X11's sake.
    bool no_present_wait = false;
    // No graphics pipeline libraries, whatever the driver says of them: Intel's own driver on Windows. An Arc B580 with
    // 101.9261.0 crashed inside igvk64.dll (0xC0000005) on a pipeline worker at every first start, about 2 s in, with no mods.
    // Each pipeline is then built whole, as on a driver without fast linking.
    bool no_pipeline_libraries = false;
    // Each draw's own image tables, never the image array (descriptor indexing left unused): SwiftShader walks every
    // bound set's image binding to the layout's bound at each draw (DescriptorSet::ParseDescriptors, its
    // prepareForSampling pass), not to the length the set was allocated with, so a variable-length array is read far past
    // its memory (its image descriptors are about 2 KB each: 248968 slots in the layout, 4096 allocated); and an array
    // allocated whole would be walked whole at every draw. On the Android emulator, whose SwiftShader runs in the
    // emulator's own process, the first draw froze the whole emulator (N-1075).
    bool bound_tables = false;
    // ARM's driver: no secondary command buffers in the scene's passes (no held pass, no parallel recording). A precaution
    // against the black 3D scene some Mali phones showed (r49p1); not shown to be its cause. A scene pass's depth, and with
    // MSAA its samples, are then stored where a later pass of the list would have let them be dropped.
    bool no_secondary_passes = false;
    // ARM's driver: robustBufferAccess. A buffer read past its end there stops the GPU with a memory fault, and the picture
    // with it; with the feature the read gives a value instead. A net only: no read of ours is known to need it. It does
    // not cover a texture's place in the image array (texture_lists.h kLeastPairs does).
    bool robust_buffers = false;
    // ARM's driver: robustImageAccess, for the same reason. A program that reads a picture's small level by hand
    // (particle.hlsl particle_mist) on a picture without that level is past its end.
    bool robust_images = false;
};

[[nodiscard]] DeviceIdentity identify(VkPhysicalDevice physical, bool has_driver_properties);
[[nodiscard]] DeviceQuirks quirks_for(const DeviceIdentity& identity);
// The same for a system given (the tests run both): `windows` is whether the program runs on Windows.
[[nodiscard]] DeviceQuirks quirks_for(const DeviceIdentity& identity, bool windows);
// Whether a scene pass is held in secondary command buffers where the list `wants` it.
[[nodiscard]] inline bool scene_pass_held(const DeviceQuirks& quirks, bool wants) noexcept {
    return wants && !quirks.no_secondary_passes;
}
// Whether the scene depth is D24S8, by the quirks and whether the device can ray trace.
[[nodiscard]] inline bool scene_depth_d24(const DeviceQuirks& quirks, bool can_trace) noexcept {
    return quirks.depth_d24 || (quirks.depth_d24_untraced && !can_trace);
}
[[nodiscard]] const char* driver_kind_name(DriverKind kind) noexcept;
// "Adreno (TM) 840, Qualcomm proprietary 512.842.19 (Driver Build: ...), Vulkan 1.4"
[[nodiscard]] std::string describe(const DeviceIdentity& identity);
[[nodiscard]] std::string describe(const DeviceQuirks& quirks);
// What a pipeline-cache file is valid for: the device, its driver build and the driver's cache UUID.
[[nodiscard]] std::string driver_key(const DeviceIdentity& identity);
// The Vulkan version the memory allocator (VMA) is told: the lower of the instance's and the device's, major and minor
// only, from 1.0 to 1.3 (the newest Nebula asks an instance for). VMA takes newer core paths by it (1.3's
// vkGetDeviceBufferMemoryRequirements, 1.2's core buffer addresses), so it is never higher than both have.
[[nodiscard]] std::uint32_t allocator_api_version(std::uint32_t instance_version, std::uint32_t device_version) noexcept;

}  // namespace galaxy::render::vk
