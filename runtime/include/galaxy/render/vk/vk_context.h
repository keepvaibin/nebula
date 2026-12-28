// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Vulkan device every Vulkan object shares: instance and device through volk, one graphics
// queue, VMA for memory. Every submission gets the next fence value (as D3D12's fence): one timeline semaphore the
// submissions signal in turn where the device has timeline semaphores (core 1.2 or VK_KHR_timeline_semaphore), else a
// VkFence of its own each, which works on any Vulkan 1.0 device (many Android drivers lack timeline semaphores).
// Objects released while the GPU may still use them are destroyed once it passes the last submitted value.
#pragma once

#include <algorithm>
#include <volk.h>

#include "galaxy/render/present_in_flight.h"
#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/video_memory_reading.h"
#include "galaxy/render/vk/device_quirks_vk.h"
#include "galaxy/render/vk/shader_compile_vk.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

struct VmaAllocator_T;
struct VmaAllocation_T;

namespace galaxy::render::vk {

// The scene: the art's own blending, in gamma, at 10 bits a channel. No shader reads its alpha.
inline constexpr VkFormat kSceneColorFormat = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
// A texture target's colour: the game keeps masks in its alpha.
inline constexpr VkFormat kTargetColorFormat = VK_FORMAT_R8G8B8A8_UNORM;
// The effects layer's colour and transmittance (RendererD3D12's kLayerFormat): in the scene target's own encoding.
inline constexpr VkFormat kLayerFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
// The upscalers' reactive mask (one channel, 0 to 1): a 16-bit float, not R8_UNORM, because Streamline's Vulkan table of
// formats (sl.chi vulkan.cpp getFormat) has no R8_UNORM. DLSS Ray Reconstruction's bias tagged in R8_UNORM went to it as
// an undefined format, four refusals a frame ("Cannot have undefined format"). FSR and XeSS read it as they read R8.
// rt_reactive.hlsl writes it as r16f.
inline constexpr VkFormat kReactiveFormat = VK_FORMAT_R16_SFLOAT;
// The visibility buffer's word, the frame list item from 1 and the triangle (galaxy/render/rt/vis_buffer.h kVisFormat,
// kWaterVisFormat), and the clear layer's first interface's own depth (32-bit, reversed, no stencil).
inline constexpr VkFormat kVisFormatVk = VK_FORMAT_R32G32_UINT;
inline constexpr VkFormat kWaterDepthFormatVk = VK_FORMAT_D32_SFLOAT;

// The swap chain's present mode from those the surface offers. VSync on: FIFO. Off: IMMEDIATE, which presents at once and
// may tear, as Direct3D 12's ALLOW_TEARING does (the lowest latency, and a variable refresh display shows it whole);
// else MAILBOX (the newest picture replaces a waiting one: no tearing, but the picture waits for the next refresh and the
// GPU draws pictures that are never shown); else FIFO (the surface presents only at its refresh).
[[nodiscard]] inline VkPresentModeKHR choose_present_mode(std::span<const VkPresentModeKHR> offered, bool vsync) noexcept {
    const auto has = [&](VkPresentModeKHR mode) { return std::find(offered.begin(), offered.end(), mode) != offered.end(); };
    if (vsync) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    return has(VK_PRESENT_MODE_IMMEDIATE_KHR) ? VK_PRESENT_MODE_IMMEDIATE_KHR
           : has(VK_PRESENT_MODE_MAILBOX_KHR) ? VK_PRESENT_MODE_MAILBOX_KHR
                                              : VK_PRESENT_MODE_FIFO_KHR;
}

// The images of a FIFO swap chain, from the surface's minimum: one more, so a picture can wait behind the one showing
// without the next acquire waiting for an image the display has not released. Where the presents wait for a picture shown
// (`paced`: present wait or present timing's reports) that wait bounds the queue, not the images, and there are enough
// for the most presents in flight and the one on the screen: a compositor that holds each picture two refreshes keeps
// three of them, and with three images in all the next picture had none to be drawn into (110 pictures a second at
// 165 Hz, 160 at 240 Hz). Without such a wait an image more would be a refresh more of delay.
// A surface whose minimum is four or more has that spare image in it already (Android's counts the images its compositor
// holds: a minimum of 6 asked as 7 was made as 11, a queue of 50 to 130 ms): it is asked for its minimum.
[[nodiscard]] constexpr std::uint32_t fifo_images(std::uint32_t surface_least, bool paced) noexcept {
    const std::uint32_t images = surface_least >= 4u ? surface_least : surface_least + 1u;
    return paced ? std::max(images, PresentsInFlight::kMost + 1u) : images;
}

// A display's turn that changed alone (the size the same) is followed once it has held this long. A phone's display
// settling after it is unlocked reports its turn back and forth for a moment (identity, a quarter turn, identity, a quarter
// turn: game (10).log), and each report made a new swap chain. Meanwhile the compositor turns the picture itself.
inline constexpr std::int64_t kSurfaceTransformSettleNs = 250'000'000;
struct SurfaceTransformWatch {
    bool armed = false;  // the surface's turn differs from the swap chain's
    VkSurfaceTransformFlagBitsKHR seen = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    std::int64_t since_ns = 0;
};
// Whether the swap chain, made for `made`, follows the surface's `current` turn now: once `current` differs and has stayed
// one turn for kSurfaceTransformSettleNs. A turn back to `made` drops the wait.
[[nodiscard]] inline bool surface_transform_settled(SurfaceTransformWatch& watch, VkSurfaceTransformFlagBitsKHR current,
                                                    VkSurfaceTransformFlagBitsKHR made, std::int64_t now_ns) noexcept {
    if (current == made) {
        watch.armed = false;
        return false;
    }
    if (!watch.armed || watch.seen != current) {
        watch.armed = true;
        watch.seen = current;
        watch.since_ns = now_ns;
        return false;
    }
    return now_ns - watch.since_ns >= kSurfaceTransformSettleNs;
}

// A material's constants as a draw's binding sees them: 4096 rows, what Direct3D 12's constant buffer view holds, cut to
// the device's maxUniformBufferRange where that is less. A dynamic binding's whole range must lie in its buffer at any
// offset, so every upload buffer has this much room past its end (create_upload_memory).
inline constexpr std::uint64_t kMaterialConstantRange = 65536u;

class Context;

// An image with its views. The render thread tracks `layout`; the last reference hands the Vulkan objects to the
// context, which destroys them after the GPU is done.
struct Texture : std::enable_shared_from_this<Texture> {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation_T* allocation = nullptr;
    VkImageView view = VK_NULL_HANDLE;         // every level, sampled
    VkImageView target_view = VK_NULL_HANDLE;  // level 0, render target (render textures only)
    VkFramebuffer framebuffer = VK_NULL_HANDLE;  // made by the renderer for its render pass, on first use
    // The scene target pass's framebuffer with this image as the scene target's colour (a display copy's hand-over, E-10) and the scene target
    // depth target whose serial is scene_depth_serial.
    VkFramebuffer scene_framebuffer = VK_NULL_HANDLE;
    std::uint64_t scene_depth_serial = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageUsageFlags usage = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t levels = 1;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    std::uint64_t allocation_bytes = 0;

    Texture() = default;
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;
    ~Texture();
};

// An owned host-visible, persistently mapped buffer with a GPU address (gpu::Address, Context::resolve); the last
// reference defers its destruction as Texture's.
struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation_T* allocation = nullptr;
    std::byte* mapped = nullptr;
    std::uint64_t size = 0;
    std::uint64_t address = 0;

    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer();
};

// Where a buffer's memory lies. Host: host memory the GPU reads across the bus (D3D12's upload heap), for data
// written each frame; write-combined where the device has it, so the CPU must not read it. HostRead: host memory the
// CPU reads as well (cached where the device has such a type): staging that host image copies read on the CPU.
// DeviceMapped: device memory the CPU writes where the device maps it (unified memory, resizable BAR), else host
// memory, for data the GPU reads every frame. Device: device memory only, for what the GPU writes.
enum class BufferPlace : std::uint8_t { Host, HostRead, DeviceMapped, Device };

// A persistently mapped buffer (unmapped in BufferPlace::Device) without a GPU address (create_buffer wraps one in a
// Buffer).
struct MappedBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation_T* allocation = nullptr;
    std::byte* mapped = nullptr;
    std::uint64_t size = 0;
};

class Context {
public:
    static Context& get() noexcept;
    // --diagnostics gpu-passes: the draws and attachment clears recorded since the device was made, on any thread (volk's
    // command pointers counted); 0 always otherwise. A scene pass that ends with this unchanged recorded nothing (P-053).
    [[nodiscard]] static std::uint64_t pass_commands() noexcept;

    // `chosen_gpu`: the GPU chosen in Nebula Settings (RenderConfig::gpu, gpu_identity), taken first when present.
    // A discrete GPU comes first otherwise. `validation` (--gpu-validation) loads the
    // Khronos validation layer when present. `create_surface`, when given, makes the window's surface once the
    // instance exists (returned in `surface`); the device chosen then presents to it.
    bool initialize(const std::string& chosen_gpu, bool validation,
                    std::vector<const char*> instance_extensions,
                    const std::function<VkSurfaceKHR(VkInstance)>& create_surface = {},
                    VkSurfaceKHR* surface = nullptr);
    // On Linux a lost device and its instance end before the next are made, and shutdown() waits for a compile still in the
    // driver: NVIDIA's driver there calls address 0 in the new device's vkCreateSwapchainKHR once the old instance, alive when
    // the new one was made, has gone (driver 620.85.02).
#if defined(__linux__) && !defined(__ANDROID__)
    static constexpr bool kLostDeviceFirst = true;
#else
    static constexpr bool kLostDeviceFirst = false;
#endif
    // On Windows a lost device ends so long after the next is made. Its end waits in the kernel for threads of the system's,
    // which starve beside busy processors (0.2 s, once 4.6 s), and the calls that fill the new device waited behind it. With
    // the first pictures out, the end is half as long and costs one frame of 40 to 90 ms.
#if defined(_WIN32)
    static constexpr std::chrono::milliseconds kLostDeviceRest{1500};
#else
    static constexpr std::chrono::milliseconds kLostDeviceRest{0};
#endif
    // `lost`: a new device is wanted at once. The old one is kept until the next initialize() has made that one, then ends on
    // a thread of its own (after kLostDeviceRest), as a retired one does (kLostDeviceFirst: at once).
    void shutdown(bool lost = false) noexcept;
    // A lost device whose driver still compiles (the tracer's passes: a compile cannot be cut short, 23 s on a cold driver, F-027):
    // `finish` waits for that and frees what it used, on a thread of its own. The next shutdown() leaves the device, its
    // pipeline cache and its instance to that thread, which frees them after `finish`, and returns at once (kLostDeviceFirst:
    // once that is done): the new device is made beside the old one. `finish` calls nothing but functions it holds (volk's
    // pointers are the new device's by then).
    void retire_with(std::function<void()> finish);
    [[nodiscard]] bool retiring() const noexcept { return !finish_retired_.empty(); }
    void retire_cache(VkPipelineCache cache) { retired_caches_.push_back(cache); }  // while retiring()
    // Ends every device retired so now, and waits for it (the end: nothing may run in the driver when the process goes).
    void join_retired() noexcept;
    // The devices ended so, since the start.
    [[nodiscard]] std::uint32_t retired_ended() const noexcept { return retired_ended_.load(std::memory_order_acquire); }
    [[nodiscard]] bool bc_textures() const noexcept { return bc_textures_; }
    [[nodiscard]] bool astc_textures() const noexcept { return astc_textures_; }
    [[nodiscard]] bool ready() const noexcept { return device_ != VK_NULL_HANDLE; }
    // Why the last initialize failed (for the player's error message).
    [[nodiscard]] const std::string& failure() const noexcept { return failure_; }

    [[nodiscard]] VkInstance instance() const noexcept { return instance_; }
    [[nodiscard]] VkPhysicalDevice physical_device() const noexcept { return physical_; }
    [[nodiscard]] VkDevice device() const noexcept { return device_; }
    [[nodiscard]] VkQueue queue() const noexcept { return queue_; }
    [[nodiscard]] VkQueue generation_present_queue() const noexcept { return generation_present_queue_; }
    [[nodiscard]] VkQueue generation_acquire_queue() const noexcept { return generation_acquire_queue_; }
    [[nodiscard]] std::uint32_t queue_family() const noexcept { return queue_family_; }
    // The graphics family's timestamp bits (timestampValidBits): what a timestamp's interval is masked to.
    [[nodiscard]] std::uint32_t timestamp_valid_bits() const noexcept { return timestamp_valid_bits_; }
    // The tracer's async compute queue (rt_backend.h use_async_queue): a second queue of the graphics family where it has
    // one to spare (null otherwise: the tracer's async steps run on the graphics queue). The next graphics submission
    // waits for `timeline` to reach `value` (before the compute and ray tracing stages that read the async work) when
    // wait_next_submit names one.
    [[nodiscard]] VkQueue async_queue() const noexcept { return async_queue_; }
    void wait_next_submit(VkSemaphore timeline, std::uint64_t value) noexcept;
    // Frame sync on one timeline semaphore (completed_value reads it, wait waits on it) rather than a fence per submission.
    [[nodiscard]] bool timeline_semaphores() const noexcept { return timeline_ != VK_NULL_HANDLE; }
    // That semaphore, and the value of the last submission: another queue's work waits for all the graphics queue was given.
    [[nodiscard]] VkSemaphore timeline(std::uint64_t& last) const noexcept {
        last = submitted_.load(std::memory_order_acquire);
        return timeline_;
    }
    // A queue of a family that only transfers (no graphics or compute), when the device has one and timeline semaphores:
    // textures are copied there beside the frame (texture_backend_vk.cpp). Null otherwise.
    [[nodiscard]] VkQueue transfer_queue() const noexcept { return transfer_queue_; }
    [[nodiscard]] std::uint32_t transfer_family() const noexcept { return transfer_family_; }
    // Submits one command buffer to the transfer queue; it signals the transfer timeline semaphore, whose value is returned.
    std::uint64_t submit_transfer(VkCommandBuffer commands);
    // The highest transfer value submitted, and the highest it has passed.
    [[nodiscard]] std::uint64_t transfer_submitted() const noexcept { return transfer_submitted_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t transfer_completed();
    // Waits until the transfer queue has passed `value`; false on a timeout or a lost device.
    bool wait_transfer(std::uint64_t value, std::uint64_t timeout_ns = UINT64_MAX);
    [[nodiscard]] VmaAllocator_T* allocator() const noexcept { return allocator_; }
    [[nodiscard]] const VkPhysicalDeviceProperties& properties() const noexcept { return properties_; }
    [[nodiscard]] const std::string& device_name() const noexcept { return device_name_; }
    // The device as config.ini's gpu key names it (gpu_identity); its PCI subsystem id (Windows: the DXGI adapter's
    // with the same LUID; 0 elsewhere) and LUID (0 when the driver gives none).
    [[nodiscard]] const std::string& gpu_id() const noexcept { return gpu_id_; }
    [[nodiscard]] std::uint32_t subsys_id() const noexcept { return subsys_id_; }
    [[nodiscard]] std::uint64_t luid() const noexcept { return luid_; }
    [[nodiscard]] const DeviceIdentity& identity() const noexcept { return identity_; }
    [[nodiscard]] const DeviceQuirks& quirks() const noexcept { return quirks_; }
    [[nodiscard]] bool sample_rate_shading() const noexcept { return sample_rate_shading_; }
    // Blend states that differ between a pipeline's colour attachments (the motion and reactive passes, the effects layer).
    [[nodiscard]] bool independent_blend() const noexcept { return independent_blend_; }
    // VK_EXT_debug_utils is on (the validation layer or RenderDoc's): objects are named and passes labelled.
    [[nodiscard]] bool debug_labels() const noexcept { return debug_names_; }
    [[nodiscard]] bool sampler_anisotropy() const noexcept { return sampler_anisotropy_; }
    // shaderStorageImageExtendedFormats, enabled where offered: storage images of R16G16 float, R8 and the like.
    [[nodiscard]] bool storage_extended_formats() const noexcept { return storage_extended_formats_; }
    // pipelineStatisticsQuery: --diagnostics gpu-passes' shader invocation counts.
    [[nodiscard]] bool pipeline_statistics() const noexcept { return pipeline_statistics_; }
    [[nodiscard]] bool inherited_queries() const noexcept { return inherited_queries_; }
    [[nodiscard]] bool depth_clamp() const noexcept { return depth_clamp_; }
    // VK_EXT_depth_clip_enable: clamping without giving up clipping (D3D's rasterizer).
    [[nodiscard]] bool depth_clip_enable() const noexcept { return depth_clip_enable_; }
    // What FSR 3's compute passes need, enabled (temporal_upscaler_vk.cpp).
    [[nodiscard]] bool temporal_upscaling() const noexcept { return temporal_upscaling_; }
    // Descriptor indexing, decided in initialize: true when every texture sits in one update-after-bind array and every
    // sampler in another (runtime-sized, partially bound, update after bind and while pending, variable count, dynamic
    // indexing of sampled images, and update-after-bind limits that hold kBindlessTextureSlotsMin images and
    // kBindlessSamplerSlots samplers), enabled here. False: draws bind
    // their own tables of kBoundTableSlots maps (program.hlsli NEBULA_BOUND_TABLES).
    [[nodiscard]] bool bindless() const noexcept { return bindless_; }
    // With bindless(): the most image slots one array can hold on this device (its update-after-bind limits, room for the old
    // array beside a larger one while the frames that read it finish); the renderer allocates what the views need.
    [[nodiscard]] std::uint32_t texture_array_max() const noexcept { return texture_array_max_; }
    // The most maps one bound table can hold on this device: its per-stage image, sampler and resource limits.
    [[nodiscard]] std::uint32_t table_slots() const noexcept { return table_slots_; }
    [[nodiscard]] bool device_extension_enabled(const char* name) const noexcept {
        return std::find(enabled_device_extensions_.begin(), enabled_device_extensions_.end(), name) != enabled_device_extensions_.end();
    }
    // What XeSS asked for, enabled (Context::create).
    [[nodiscard]] bool xess_upscaling() const noexcept { return xess_upscaling_; }
    [[nodiscard]] bool display_timing() const noexcept { return display_timing_; }
    // VK_KHR_present_wait with VK_KHR_present_id, enabled: vkWaitForPresentKHR waits until a presented frame is on the screen.
    [[nodiscard]] bool present_wait() const noexcept { return present_wait_; }
    // VK_EXT_present_timing with present id 2 and present wait 2 (and surface capabilities 2 on the instance), enabled:
    // a swap chain made for it reports when each present reached the display (renderer_vk.cpp report_present_times).
    [[nodiscard]] bool present_timing() const noexcept { return present_timing_; }
    // Calibrated timestamps enabled (0 none, 1 VK_KHR_calibrated_timestamps, 2 VK_EXT_calibrated_timestamps): with present
    // timing, or for --diagnostics present-records (the GPU's start and end of each frame in the presents' clock).
    [[nodiscard]] int gpu_calibration() const noexcept { return gpu_calibration_; }
    // --diagnostics gpu-passes on a device with VK_QCOM_tile_properties (G10.11's bin count): a framebuffer's tiles, logged
    // once for each name and size as [vk-tiles]. Without the extension or the diagnostic, nothing.
    void note_tiles(VkFramebuffer framebuffer, const char* what, std::uint32_t width, std::uint32_t height) const;
    // Present timing's presentAtAbsoluteTime, enabled: a present may ask the refresh it is shown at, where its surface
    // takes it (renderer_vk.cpp create_swapchain, present_swapchain_image).
    [[nodiscard]] bool present_at_time() const noexcept { return present_at_time_; }
    // VK_EXT_swapchain_colorspace on the instance (the surface can list HDR10 formats) and VK_EXT_hdr_metadata on the device
    // (vkSetHdrMetadataEXT), each where it is here.
    [[nodiscard]] bool swapchain_colorspace() const noexcept { return swapchain_colorspace_; }
    [[nodiscard]] bool hdr_metadata() const noexcept { return hdr_metadata_; }
    // Swapchain maintenance 1, enabled with its surface extension on the instance: a swap chain made with a list of present
    // modes takes any of them per present (VkSwapchainPresentModeInfoEXT).
    [[nodiscard]] bool present_mode_switching() const noexcept { return present_mode_switching_; }
    // VK_AMD_anti_lag with its feature, enabled (render/vendor_latency.h: AMD Anti-Lag 2).
    [[nodiscard]] bool anti_lag() const noexcept { return anti_lag_; }
    // The surface extension of swapchain maintenance 1 was enabled on the instance (the capability query of a mode's compatible
    // modes needs it).
    [[nodiscard]] bool surface_maintenance() const noexcept { return surface_maintenance_; }
    // VK_EXT_graphics_pipeline_library enabled on a driver that links fast: pipelines are linked from parts (pipelines_vk.cpp).
    [[nodiscard]] bool pipeline_libraries() const noexcept { return pipeline_libraries_; }
    // VK_EXT_host_image_copy was enabled (the device has it and its feature, and copies into SHADER_READ_ONLY_OPTIMAL): a
    // texture made with VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT is written from host memory with no command (texture_backend_vk.cpp).
    [[nodiscard]] bool host_image_copy() const noexcept { return host_image_copy_; }
    // The device maps video memory for the CPU in bulk (resizable BAR): a device-local host-visible coherent type in a heap
    // larger than the 256 MB window, on a device that also has video memory the CPU cannot map. BufferPlace::DeviceMapped
    // buffers lie there; elsewhere they are Host.
    [[nodiscard]] bool device_mapped_memory() const noexcept { return device_mapped_memory_; }
    // Test only (GALAXY_TEST_DEVICE_LOST): the next submission reports VK_ERROR_DEVICE_LOST without reaching the driver, as a
    // lost device would; no API removes a Vulkan device. The fault report is skipped (the device is not lost).
    void simulate_device_loss() noexcept { simulated_loss_.store(true, std::memory_order_release); }
    // What the device reports for ray tracing (acceleration structures, ray queries, device addresses on Vulkan 1.2) and
    // whether it was made with them: `enabled` is set when the device has it all, `shaders` when the build holds the
    // tracer's SPIR-V. Each extension and feature is asked for only where the device offers it, so a device without
    // ray tracing is made as before; enabling them allocates nothing (the tracer's back end allocates, and only when
    // rt_start_allowed() says so). initialize also stores this record as galaxy::render::rt_caps() (rt/rt_caps.h),
    // which rt_vk_backend.cpp and the gate rt_active() read.
    [[nodiscard]] const RtCaps& rt_caps() const noexcept { return rt_caps_; }
    // VK_EXT_device_fault was enabled (the device has the extension and its feature).
    [[nodiscard]] bool device_fault() const noexcept { return device_fault_; }
    // After VK_ERROR_DEVICE_LOST (`where` names the call): what vkGetDeviceFaultInfoEXT knows, to the log, once per device.
    // Test builds also write the vendor binary beside the run log (logs/device_fault_<vendor>_<device>.bin in the settings folder). Nothing without the
    // extension; never throws.
    void report_device_fault(const char* where) noexcept;
    // vkCmdPipelineBarrier2: the core function on a Vulkan 1.3 device with the feature, the KHR one on a 1.2 device with
    // VK_KHR_synchronization2, else null (barriers_vk.h falls back to version-1 barriers).
    [[nodiscard]] PFN_vkCmdPipelineBarrier2 pipeline_barrier2() const noexcept { return pipeline_barrier2_; }
    // The largest device-local heap's use and budget (the driver's with VK_EXT_memory_budget, else VMA's estimate).
    bool device_memory_budget(std::uint64_t& usage, std::uint64_t& budget) const noexcept;
    // The allocator's own count of memory it holds for one group of heaps: blocks taken from the driver and the bytes the
    // images and buffers occupy in them (the `[vram] breakdown` line).
    struct HeapStats {
        std::uint64_t block_bytes = 0u, allocation_bytes = 0u;
        std::uint32_t blocks = 0u, allocations = 0u;
    };
    // `device_local`: the largest device-local heap (device_memory_budget's); `other`: every other heap, summed. False: no allocator.
    bool heap_stats(HeapStats& device_local, HeapStats& other) const noexcept;
    // The allocation's name for allocator_map, under --diagnostics memory only.
    void name_allocation(VmaAllocation_T* allocation, const char* name) const noexcept;
    // --diagnostics memory (2A): each memory type the allocator holds blocks in, as "t<type>/h<heap> blocks=<n> <MB>
    // used=<MB> allocations=<n> free-ranges=<n> largest-free=<MB>" joined by " | ": where the blocks' unused bytes lie (a
    // largest free range a whole block long is the empty block the allocator keeps). Empty with no allocator.
    [[nodiscard]] std::string memory_type_stats() const;
    // --diagnostics memory (2A): the allocator's detailed map (vmaBuildStatsString: every block and allocation with its
    // name, type and size) as one line of JSON. Empty with no allocator.
    [[nodiscard]] std::string allocator_map() const;
    // --diagnostics memory (P-343): every heap's use and budget as the driver counts them (VK_EXT_memory_budget: the
    // process's whole use, the driver's own memory too, which the allocator's figures leave out), as
    // "h<heap> <local|host> <used MB>/<budget MB>" joined by " | ". Empty without the extension.
    [[nodiscard]] std::string driver_heaps() const;
    // The driver's usage figure of the largest device-local heap, asked now (no ten reads a second): 0 where it gives none.
    [[nodiscard]] std::uint64_t driver_usage_now() const;

    // Submits command buffers in order (waiting on `wait_semaphore` at `wait_stage` and signalling `signal_semaphore`
    // when given; `transfer_wait`, when not 0, also waits for the transfer queue to pass that value before the fragment
    // and transfer stages) and returns their fence value.
    std::uint64_t submit(std::span<const VkCommandBuffer> commands, VkSemaphore wait_semaphore = VK_NULL_HANDLE,
                         VkPipelineStageFlags wait_stage = 0, VkSemaphore signal_semaphore = VK_NULL_HANDLE,
                         std::uint64_t transfer_wait = 0);
    std::uint64_t submit(VkCommandBuffer commands) { return submit(std::span<const VkCommandBuffer>(&commands, 1u)); }
    // A frame's submission (the renderer's end_frame): objects released since the previous one (defer) are destroyed
    // once it completes.
    std::uint64_t submit_frame(std::span<const VkCommandBuffer> commands, VkSemaphore wait_semaphore = VK_NULL_HANDLE,
                               VkPipelineStageFlags wait_stage = 0, VkSemaphore signal_semaphore = VK_NULL_HANDLE,
                               std::uint64_t transfer_wait = 0);
    // The highest fence value the GPU has passed.
    [[nodiscard]] std::uint64_t completed_value();
    // Waits until the GPU has passed `value`; false on a timeout or a lost device.
    bool wait(std::uint64_t value, std::uint64_t timeout_ns = UINT64_MAX);
    // Runs `destroy` once the GPU has passed the next frame submission (submit_frame), which carries any commands
    // being recorded now; other submissions in between carry none of them (one submitting thread: the
    // render thread). `on_worker`: it only destroys objects of its own (an image or a buffer with its memory and views)
    // and runs on the release worker (release_worker.h), off the render thread; others (a descriptor set freed to a pool
    // the render thread allocates from) run in collect().
    void defer(std::function<void()> destroy, bool on_worker = false);
    // Runs the deferred destructions the GPU has passed.
    void collect();

    // RGBA8 (or `format`) image with a sampled view of `levels` levels; `render_target` adds a level-0 target view.
    // `samples` per pixel above one: a multisampled target (one level).
    // Replaces an R8 texture's sampled view with one reading R in every channel. False if it fails.
    bool grey_view(Texture& texture) const;
    // Null when the device refuses it; `no_memory`, when given, says whether it refused it for want of memory
    // (VK_ERROR_OUT_OF_DEVICE_MEMORY or VK_ERROR_OUT_OF_HOST_MEMORY).
    [[nodiscard]] std::shared_ptr<Texture> create_texture(std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                                                          VkFormat format, VkImageUsageFlags usage,
                                                          bool render_target, const char* name,
                                                          VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT,
                                                          bool* no_memory = nullptr);
    // `own_memory`: memory of its own, not a place in a shared block, given back whole when the buffer goes (an upload
    // ring's buffer: made again at each grow and shrink, so a block it shared would be held by its neighbours).
    [[nodiscard]] MappedBuffer create_mapped_buffer(std::uint64_t size, VkBufferUsageFlags usage, const char* name,
                                                    BufferPlace place = BufferPlace::Host, bool own_memory = false);
    // A buffer with a GPU address.
    [[nodiscard]] std::shared_ptr<Buffer> create_buffer(std::uint64_t size, VkBufferUsageFlags usage, const char* name,
                                                        BufferPlace place = BufferPlace::Host, bool own_memory = false);
    // A mapped transfer-destination buffer the CPU reads (readbacks), in cached host memory (coherent where the driver
    // reads that back faster: DeviceQuirks::coherent_readback); no GPU address. `usage` adds to transfer destination
    // (a storage buffer a compute shader writes).
    [[nodiscard]] std::shared_ptr<Buffer> create_readback_buffer(std::uint64_t size, const char* name,
                                                                 VkBufferUsageFlags usage = 0u);
    // Makes the GPU's writes to a readback buffer visible to the CPU (after its fence).
    void invalidate(const Buffer& buffer) const noexcept;
    void set_name(VkObjectType type, std::uint64_t handle, const char* name) const noexcept;

    // The GPU address space (gpu::Address): an address's top bits name a buffer and its low kAddressShift bits a byte
    // in it, so the shared code's address arithmetic works; draws turn addresses back into (buffer, offset).
    static constexpr unsigned kAddressShift = 40;
    struct BufferOffset {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;
    };
    [[nodiscard]] BufferOffset resolve(std::uint64_t address) const noexcept {
        const std::uint64_t id = address >> kAddressShift;
        if (id == 0u) {
            return {};
        }
        const AddressPage* page = address_pages_[id >> kAddressPageBits].load(std::memory_order_acquire);
        return {page ? page->slots[id & (kAddressPageSize - 1u)].load(std::memory_order_acquire) : VK_NULL_HANDLE,
                address & ((std::uint64_t{1} << kAddressShift) - 1u)};
    }
    // Frees a buffer's address once nothing recorded can name it (the buffer's deferred destruction).
    void release_address(std::uint64_t address) noexcept;

private:
    // Sparse pages cover every buffer ID in the 24/40-bit address partition.
    static constexpr unsigned kAddressPageBits = 12;
    static constexpr std::size_t kAddressPageSize = std::size_t{1} << kAddressPageBits;
    static constexpr std::uint32_t kAddressIds = std::uint32_t{1} << (64u - kAddressShift);
    struct AddressPage { std::array<std::atomic<VkBuffer>, kAddressPageSize> slots{}; };
    [[nodiscard]] std::uint64_t register_address(VkBuffer buffer);
    struct Deferred {
        std::uint64_t value;
        std::function<void()> destroy;
        std::uint64_t transfer = 0;  // the transfer queue's value at the call: it may still copy into what is released
        bool on_worker = false;
    };
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    std::vector<std::function<void()>> finish_retired_;  // retire_with's, until shutdown()
    std::vector<VkPipelineCache> retired_caches_;
    std::vector<std::thread> retired_;  // the render thread's
    std::vector<std::promise<void>> held_;  // one for each of retired_ that still waits for the new device
    std::vector<std::promise<void>> resting_;  // one for each of retired_: no rest (kLostDeviceRest) any more
    std::atomic<std::uint32_t> retired_ended_{0u};
    void let_retired_go() noexcept;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkQueue generation_present_queue_ = VK_NULL_HANDLE;
    VkQueue generation_acquire_queue_ = VK_NULL_HANDLE;
    VkQueue transfer_queue_ = VK_NULL_HANDLE;
    VkQueue async_queue_ = VK_NULL_HANDLE;
    VkSemaphore async_wait_ = VK_NULL_HANDLE;  // wait_next_submit's, taken by the next submit (under submit_mutex_)
    std::uint64_t async_wait_value_ = 0u;
    std::uint32_t transfer_family_ = 0;
    VkSemaphore timeline_ = VK_NULL_HANDLE;           // the graphics queue's submissions, in turn
    VkSemaphore transfer_timeline_ = VK_NULL_HANDLE;  // the transfer queue's
    PFN_vkGetSemaphoreCounterValue timeline_value_ = nullptr;
    PFN_vkWaitSemaphores timeline_wait_ = nullptr;
    std::atomic<std::uint64_t> transfer_submitted_{0};
    std::uint32_t queue_family_ = 0;
    std::uint32_t timestamp_valid_bits_ = 64;
    VmaAllocator_T* allocator_ = nullptr;
    VkPhysicalDeviceProperties properties_{};
    std::string device_name_;
    std::string gpu_id_;
    std::uint32_t subsys_id_ = 0;
    std::uint64_t luid_ = 0;
    std::string failure_;
    DeviceIdentity identity_;
    DeviceQuirks quirks_;
    bool sample_rate_shading_ = false;
    bool independent_blend_ = false;
    bool sampler_anisotropy_ = false;
    bool storage_extended_formats_ = false;
    bool pipeline_statistics_ = false;
    bool inherited_queries_ = false;
    bool bc_textures_ = false;
    bool astc_textures_ = false;
    bool memory_budget_ = false;
    // device_memory_budget's read of the driver's figures (VK_EXT_memory_budget; video_memory_reading.h); render thread.
    mutable galaxy::render::VideoMemoryReading memory_reading_;
    bool display_timing_ = false;  // VK_GOOGLE_display_timing
    bool present_wait_ = false;             // VK_KHR_present_wait and present_id, enabled
    bool present_timing_ = false;           // VK_EXT_present_timing, present_id2 and present_wait2, enabled
    int gpu_calibration_ = 0;               // calibrated timestamps enabled: 1 the KHR name, 2 the EXT name
    bool tile_properties_ = false;          // VK_QCOM_tile_properties, enabled for --diagnostics gpu-passes
    bool present_at_time_ = false;          // present timing's presentAtAbsoluteTime feature, enabled
    bool surface_capabilities2_ = false;    // VK_KHR_get_surface_capabilities2 on the instance
    bool pipeline_libraries_ = false;       // VK_EXT_graphics_pipeline_library, enabled, fast linking
    bool present_mode_switching_ = false;   // swapchain maintenance 1, enabled
    bool anti_lag_ = false;                 // VK_AMD_anti_lag, enabled
    bool surface_maintenance_ = false;      // the instance has the surface extension of that kind (decided in initialize)
    bool surface_maintenance_khr_ = false;  // ... in its KHR form (else EXT)
    bool swapchain_colorspace_ = false;     // VK_EXT_swapchain_colorspace, enabled on the instance
    bool hdr_metadata_ = false;             // VK_EXT_hdr_metadata, enabled on the device
    bool host_image_copy_ = false;      // VK_EXT_host_image_copy, enabled, with the layout the textures rest in
    bool device_mapped_memory_ = false; // see device_mapped_memory()
    RtCaps rt_caps_{};
    bool device_fault_ = false;         // VK_EXT_device_fault, enabled
    bool device_fault_binary_ = false;  // and its vendor binary feature (--diagnostics device-faults)
    std::atomic<bool> fault_reported_{false};
    std::atomic<bool> simulated_loss_{false};  // simulate_device_loss: asked, not yet submitted
    bool loss_was_simulated_ = false;          // the last loss was a simulated one: no fault to ask the driver for
    PFN_vkCmdPipelineBarrier2 pipeline_barrier2_ = nullptr;
    bool depth_clamp_ = false;
    bool depth_clip_enable_ = false;
    bool temporal_upscaling_ = false;
    bool bindless_ = false;
    std::uint32_t texture_array_max_ = 0;
    std::uint32_t table_slots_ = 0;
    std::vector<std::string> enabled_device_extensions_;
    bool xess_upscaling_ = false;
    bool xess_instance_ready_ = false;
    bool debug_names_ = false;
    struct Pending {
        std::uint64_t value;
        VkFence fence;
    };
    std::mutex submit_mutex_;
    std::vector<Pending> pending_;   // in submission order
    std::vector<VkFence> free_fences_;
    std::atomic<std::uint64_t> submitted_{0};
    std::uint64_t completed_ = 0;
    std::uint32_t waiters_ = 0;  // wait() calls between reading a fence and waiting on it
    std::mutex deferred_mutex_;
    std::vector<Deferred> deferred_;
    std::array<std::atomic<AddressPage*>, kAddressIds / kAddressPageSize> address_pages_{};
    std::mutex address_mutex_;
    std::vector<std::uint32_t> free_address_ids_;
    std::uint32_t next_address_id_ = 1;  // 0 is the null address
};

// Throws std::runtime_error naming `what` when `result` is an error.
void check(VkResult result, const char* what);

// The game runs on the graphics driver the player imported (launch_args gpu_driver), opened in load_vulkan. False with
// none asked for, and when it did not open (the system's runs).
[[nodiscard]] bool imported_driver_loaded() noexcept;

// The driver's pipeline cache the program pipelines are made with (core/pipelines_vk.cpp): read from the cache file the first
// time and written back with it. A pipeline made outside the program table passes it too, so a later start loads that pipeline
// from the file instead of compiling it. Internally synchronised (no VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT).
[[nodiscard]] VkPipelineCache shared_pipeline_cache();
// Writes the shared cache to its file and destroys it (Context::shutdown, before the device goes): a device made later, as
// after a failed start or a lost device, gets a cache of its own.
void release_shared_pipeline_cache() noexcept;

// The calling thread's CPU time (nanoseconds; 0 where the platform has no per-thread clock).
[[nodiscard]] std::int64_t thread_cpu_ns() noexcept;
// CPU time spent inside driver calls since the last take (a driver that spins where it should sleep shows here):
// RendererVk logs it with the render thread's own every 10 seconds.
enum class DriverCall : unsigned { Acquire, Present, Submit, Wait, Poll, Count };
void note_driver_cpu(DriverCall call, std::int64_t ns) noexcept;
[[nodiscard]] std::array<std::int64_t, static_cast<unsigned>(DriverCall::Count)> take_driver_cpu() noexcept;

}  // namespace galaxy::render::vk
