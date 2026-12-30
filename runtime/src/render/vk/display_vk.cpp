// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// svc.display on Vulkan (render_core.h has the contract): each output's surface and swap chain, the targets its picture
// is drawn into, and the second submission in the frame slot the main screen's last frame used. Nothing here exists until
// the first begin_display, and no call waits for the GPU or for an image. The driver's own calls that can take longer than a
// picture of the main screen (a surface's formats, a swap chain made or destroyed: 17 and 30 ms measured on Windows) run on
// a thread of their own, there from the first output on. On Windows an output is a window shown through DXGI
// (display_window_win32.h), and through its Vulkan surface only where the drivers cannot share its pictures.

#include "renderer_vk_internal.h"
#if defined(_WIN32)
#include "display_window_win32.h"
#endif
#include "galaxy/platform_time.h"
#include "galaxy/render/display_outputs.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render/idle_clock.h"
#include "galaxy/render/post_process_settings.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/render/vk/renderer_vk.h"
#include "galaxy/render/vk/turned_rect_vk.h"
#include "galaxy/content_viewport.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace galaxy::render {

using vk_detail::image_barrier;

namespace {

// Surfaces, swap chains and presents go to the driver itself: with Streamline on the device the renderer's own calls run
// through its proxies, which count each present as a frame of the main screen's.
struct DisplayCalls {
    PFN_vkCreateSwapchainKHR create = nullptr;
    PFN_vkDestroySwapchainKHR destroy = nullptr;
    PFN_vkGetSwapchainImagesKHR images = nullptr;
    PFN_vkAcquireNextImageKHR acquire = nullptr;
    PFN_vkQueuePresentKHR present = nullptr;
    PFN_vkDestroySurfaceKHR destroy_surface = nullptr;
};

DisplayCalls display_calls() {
    const vk::Context& context = vk::Context::get();
    const VkDevice device = context.device();
    DisplayCalls calls;
    calls.create = reinterpret_cast<PFN_vkCreateSwapchainKHR>(vkGetDeviceProcAddr(device, "vkCreateSwapchainKHR"));
    calls.destroy = reinterpret_cast<PFN_vkDestroySwapchainKHR>(vkGetDeviceProcAddr(device, "vkDestroySwapchainKHR"));
    calls.images = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(vkGetDeviceProcAddr(device, "vkGetSwapchainImagesKHR"));
    calls.acquire = reinterpret_cast<PFN_vkAcquireNextImageKHR>(vkGetDeviceProcAddr(device, "vkAcquireNextImageKHR"));
    calls.present = reinterpret_cast<PFN_vkQueuePresentKHR>(vkGetDeviceProcAddr(device, "vkQueuePresentKHR"));
    calls.destroy_surface =
        reinterpret_cast<PFN_vkDestroySurfaceKHR>(vkGetInstanceProcAddr(context.instance(), "vkDestroySurfaceKHR"));
    return calls;
}

VkSurfaceKHR create_output_surface(VkInstance instance, void* native) {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
#if defined(_WIN32)
    const auto create =
        reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(vkGetInstanceProcAddr(instance, "vkCreateWin32SurfaceKHR"));
    VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    info.hinstance = GetModuleHandleW(nullptr);
    info.hwnd = static_cast<HWND>(native);
    if (create == nullptr || IsWindow(info.hwnd) == FALSE || create(instance, &info, nullptr, &surface) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
#elif defined(__ANDROID__)
    // An output's surface is the ANativeWindow of its Presentation, not an SDL window.
    VkAndroidSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    info.window = static_cast<ANativeWindow*>(native);
    if (vkCreateAndroidSurfaceKHR == nullptr ||
        vkCreateAndroidSurfaceKHR(instance, &info, nullptr, &surface) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
#else
    surface = host_window::create_vulkan_surface(instance, static_cast<host_window::NativeWindow>(native));
#endif
    return surface;
}

constexpr std::uint64_t kNeverDrawn = ~std::uint64_t{0};
constexpr std::uint32_t kNoImage = ~std::uint32_t{0};
// RenderCore::kDisplayPicture: the key bit of output 0's own copies of the game's targets and pictures.
constexpr std::uint64_t kOutputKeyBit = std::uint64_t{1} << 41u;

// The thread the driver's slow calls run on, in the order they were given, so a window's surface is only ever used by one.
class CallThread {
public:
    CallThread() = default;
    CallThread(const CallThread&) = delete;
    CallThread& operator=(const CallThread&) = delete;
    ~CallThread() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            ending_ = true;
        }
        changed_.notify_all();
        if (thread_.joinable()) {
            thread_.join();  // what was given is done first
        }
    }
    // `done` (may be null) becomes true after `work`.
    void run(std::atomic<bool>* done, std::function<void()> work) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            work_.emplace_back(done, std::move(work));
        }
        if (!thread_.joinable()) {
            thread_ = std::thread([this] { loop(); });
        }
        changed_.notify_all();
    }
    void wait(const std::atomic<bool>& done) {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [&] { return done.load(std::memory_order_acquire); });
    }

private:
    void loop() {
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            changed_.wait(lock, [&] { return ending_ || !work_.empty(); });
            if (work_.empty()) {
                return;
            }
            {
                std::atomic<bool>* const done = work_.front().first;
                std::function<void()> work = std::move(work_.front().second);
                work_.pop_front();
                lock.unlock();
                work();
                lock.lock();
                if (done != nullptr) {
                    done->store(true, std::memory_order_release);
                }
            }
            changed_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::pair<std::atomic<bool>*, std::function<void()>>> work_;
    bool ending_ = false;
    std::thread thread_;
};

// A swap chain (on Windows a window's pictures, display_window_win32.h) asked of that thread, and what it was made as.
struct ChainMade {
    std::atomic<bool> done{false};
    VkResult result = VK_NOT_READY;  // VK_NOT_READY: the window has no area now
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    std::uint32_t serial = 0;
    VkExtent2D asked{};
    VkExtent2D extent{};
    VkExtent2D image{};
    VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    VkSurfaceFormatKHR format{};
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    bool copyable = false;
#if defined(_WIN32)
    std::shared_ptr<vk::WindowPresenter> window;
    std::shared_ptr<vk::WindowPictures> pictures;
#endif
};

VkResult make_chain(const DisplayCalls& calls, VkPhysicalDevice physical, VkDevice device, VkSurfaceKHR surface,
                    VkFormat main_format, VkSwapchainKHR old, ChainMade& made) {
    VkSurfaceCapabilitiesKHR caps{};
    VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps);
    if (result == VK_ERROR_SURFACE_LOST_KHR) {
        return result;
    }
    if (result != VK_SUCCESS) {
        return VK_NOT_READY;
    }
    VkExtent2D extent = caps.currentExtent;
#if defined(__ANDROID__)
    // As the main swap chain's: the system's size where it gives one, which the surface's own answer may be a step behind.
    if (made.asked.width != 0u && made.asked.height != 0u) {
        extent = made.asked;
    }
#endif
    if (extent.width == UINT32_MAX) {
        extent = made.asked;
    }
    if (extent.width == 0u || extent.height == 0u || caps.maxImageExtent.width == 0u || caps.maxImageExtent.height == 0u) {
        return VK_NOT_READY;  // minimised
    }
    extent.width = std::clamp(extent.width, std::max(1u, caps.minImageExtent.width), caps.maxImageExtent.width);
    extent.height = std::clamp(extent.height, std::max(1u, caps.minImageExtent.height), caps.maxImageExtent.height);

    std::uint32_t count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data());
    // The main swap chain's format where the surface offers it as SDR, else 8 bits.
    VkSurfaceFormatKHR format = formats.empty() ? VkSurfaceFormatKHR{} : formats[0];
    if (format.format == VK_FORMAT_UNDEFINED) {
        format = {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    }
    bool chosen = false;
    for (const VkFormat wanted : {main_format, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM}) {
        if (wanted != VK_FORMAT_R8G8B8A8_UNORM && wanted != VK_FORMAT_B8G8R8A8_UNORM) {
            continue;
        }
        for (const VkSurfaceFormatKHR& candidate : formats) {
            if (!chosen && candidate.format == wanted && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                format = candidate;
                chosen = true;
            }
        }
    }
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, modes.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    for (const VkPresentModeKHR wanted : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}) {
        if (mode == VK_PRESENT_MODE_FIFO_KHR && std::find(modes.begin(), modes.end(), wanted) != modes.end()) {
            mode = wanted;
        }
    }

    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface;
    info.minImageCount = std::max(caps.minImageCount + 1u, 3u);
    if (caps.maxImageCount != 0u) {
        info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
    }
    info.imageFormat = format.format;
    info.imageColorSpace = format.colorSpace;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    switch (caps.currentTransform) {
    case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:
    case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR:
    case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR:
        transform = caps.currentTransform;
        break;
    default:
        if ((caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) == 0u) {
            transform = caps.currentTransform;
        }
        break;
    }
    const bool quarter_turn = (vk::quarter_turns(transform) & 1u) != 0u;
    const VkExtent2D image_extent = quarter_turn ? VkExtent2D{extent.height, extent.width} : extent;
    info.imageExtent = image_extent;
    info.preTransform = transform;
    const VkCompositeAlphaFlagsKHR alphas = caps.supportedCompositeAlpha;
    info.compositeAlpha = (alphas & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) != 0u ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
        : (alphas & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) != 0u || alphas == 0u ? VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR
        : static_cast<VkCompositeAlphaFlagBitsKHR>(alphas & (~alphas + 1u));
    info.presentMode = mode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = old;
    made.extent = extent;
    made.image = image_extent;
    made.transform = transform;
    made.format = format;
    made.mode = mode;
    made.copyable = (info.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0u;
    return calls.create(device, &info, nullptr, &made.swapchain);
}

}  // namespace

struct RendererVk::DisplayOutput {
    // The surface and its swap chain.
    void* native = nullptr;
    std::uint32_t serial = 0;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkSurfaceFormatKHR format{};
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    VkExtent2D asked{};  // the manager's surface size it was made for
    VkExtent2D extent{};  // the window as displayed
    VkExtent2D image{};   // the images (turned by `transform`)
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> framebuffers;
    std::vector<VkSemaphore> rendered;
    // The pass into its images: the main swap chain's own (the post chain's present pipelines draw in it) where the
    // formats are the same, else one of this output's.
    VkRenderPass pass = VK_NULL_HANDLE;
    VkFormat main_format = VK_FORMAT_UNDEFINED;  // present_pass_format_ when the chain was made
    VkRenderPass own_pass = VK_NULL_HANDLE;
    VkImageLayout shown_in = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;  // what the pass leaves an image in
    VkPipeline own_blit = VK_NULL_HANDLE;
    bool copyable = false;
    bool dirty = false;
    bool lost = false;
    std::shared_ptr<ChainMade> making;  // asked of the calls' thread and not yet taken
#if defined(_WIN32)
    // In place of the surface and its swap chain; `rendered` stays empty.
    std::shared_ptr<vk::WindowPresenter> window;
    std::shared_ptr<vk::WindowPictures> pictures;
#endif
    std::uint32_t held = kNoImage;  // acquired and not yet presented
    double queued = 0.0;            // FIFO: pictures the display has yet to take, by its refresh rate
    std::int64_t presented_qpc = 0;

    struct Slot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkCommandBuffer uploads = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        bool timed = false;
    };
    std::array<Slot, kFramesInFlight> slots{};
    VkQueryPool queries = VK_NULL_HANDLE;
    double gpu_ms = 0.0;
    std::uint64_t drawn_frame = kNeverDrawn;

    // Its own scene, in place of the main screen's while its picture is drawn (swap_display_scene).
    SceneSet scene_set, wide_scene, alt_scene, layer2d_set;
    gpu::TextureRef layer2d_base;
    FrameMap scene_set_map{}, scene_set_extent{}, scene_extent{}, scene_rectangle{}, alt_scene_map{}, alt_scene_extent{},
        content_output{}, upscale_output{};
    std::uint64_t output_scene_used_step = 0u, wide_scene_used_step = 0u, layer2d_used_step = 0u;
    camera::MeterClock camera_clock;
    vk::PostProcessorVk::Targets post;
    vk::GameBloomVk::Targets bloom;
    vk::AmbientOcclusionVk::Targets ao;
    vk::SceneCameraVk::Targets camera;
    bool float_scene = false;  // the scene targets' format when they were made
    gpu::TextureRef part;          // the frame shown, cut out of a larger target
    gpu::TextureRef intermediate;  // the SDR picture, where the images' format is not the main swap chain's

    // While its picture is drawn.
    galaxy::ContentViewport content{};  // the fitted picture in the window
    std::uint32_t clear = 0u;
    bool waited = false;  // `held`'s semaphore was waited by a submission
    bool shown = false;
    std::string capture;
    PostProcessSettings post_settings{};  // the main screen's, put back at the end
    VkCommandBuffer main_commands = VK_NULL_HANDLE;
    VkCommandBuffer main_uploads = VK_NULL_HANDLE;
    bool main_scene_drawn = false;
    FrameShape main_frame_shape{};
    std::size_t vertex_cursor = 0u, matrix_cursor = 0u;
};

struct RendererVk::DisplayState {
    CallThread thread;
#if defined(_WIN32)
    std::shared_ptr<vk::WindowDevice> windows;  // the windows go through DXGI (null: through Vulkan's own surfaces)
#endif
    DisplayCalls calls;
    std::array<std::unique_ptr<DisplayOutput>, display::kOutputs> outputs;
    // A swap chain or surface given up, destroyed on the calls' thread once the frames that used it are done. Kept here
    // until it is: the window goes, and a surface is made on it again, after that.
    struct Retired {
        std::uint32_t output = 0;
        std::uint64_t value = 0;
        std::int64_t since = 0;
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        void* native = nullptr;
        VkSwapchainKHR swapchain = VK_NULL_HANDLE;
        std::vector<VkImageView> views;
        std::vector<VkFramebuffer> framebuffers;
        std::vector<VkSemaphore> semaphores;
        VkRenderPass pass = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        std::shared_ptr<ChainMade> making;  // a chain asked for and never taken
#if defined(_WIN32)
        std::shared_ptr<vk::WindowPresenter> window;
        std::shared_ptr<vk::WindowPictures> pictures;
#endif
        std::shared_ptr<std::atomic<bool>> gone;  // its destruction is given to the thread
    };
    std::vector<Retired> retired;
};

void RendererVk::retire_display_chain(DisplayOutput& out, bool surface) {
    DisplayState& state = *displays_;
    std::uint32_t index = 0u;
    while (index + 1u < state.outputs.size() && state.outputs[index].get() != &out) {
        ++index;
    }
    const auto entry = [&] {
        DisplayState::Retired retired;
        retired.output = index;
        retired.value = last_submitted_;
        retired.since = galaxy::qpc_now();
        return retired;
    };
    if (!out.images.empty()) {
        DisplayState::Retired retired = entry();
        retired.native = out.native;
        retired.swapchain = std::exchange(out.swapchain, VK_NULL_HANDLE);
#if defined(_WIN32)
        retired.pictures = std::move(out.pictures);
#endif
        retired.views = std::move(out.views);
        retired.framebuffers = std::move(out.framebuffers);
        retired.semaphores = std::move(out.rendered);
        retired.pass = std::exchange(out.own_pass, VK_NULL_HANDLE);
        retired.pipeline = std::exchange(out.own_blit, VK_NULL_HANDLE);
        state.retired.push_back(std::move(retired));
        out.views.clear();
        out.framebuffers.clear();
        out.rendered.clear();
        out.images.clear();
        out.held = kNoImage;
        out.queued = 0.0;
    }
    if (surface && out.making) {
        DisplayState::Retired retired = entry();
        retired.native = out.native;
        retired.making = std::exchange(out.making, nullptr);
        state.retired.push_back(std::move(retired));
    }
#if defined(_WIN32)
    if (surface && out.window) {
        DisplayState::Retired retired = entry();
        retired.native = out.native;
        retired.window = std::move(out.window);
        state.retired.push_back(std::move(retired));
    }
#endif
    if (surface && out.surface != VK_NULL_HANDLE) {
        DisplayState::Retired retired = entry();
        retired.native = out.native;
        retired.surface = std::exchange(out.surface, VK_NULL_HANDLE);
        state.retired.push_back(std::move(retired));
    }
}

void RendererVk::collect_retired_displays(bool all) noexcept {
    if (!displays_ || displays_->retired.empty()) {
        return;
    }
    const VkDevice device = vk::Context::get().device();
    const std::uint64_t completed = completed_fence_value();
    const std::int64_t now = galaxy::qpc_now();
    auto& retired = displays_->retired;
    // In order: a surface's swap chains were retired before it, and the thread destroys them before it.
    for (DisplayState::Retired& r : retired) {
        if (r.gone) {
            continue;
        }
        // The GPU is past every submission that used it, and the presentation engine has had two submissions or 50 ms
        // since (no present fence without VK_EXT_swapchain_maintenance1).
        if (!all && (completed < r.value ||
                     (last_submitted_ < r.value + 2u && now - r.since < galaxy::qpc_frequency() / 20))) {
            break;
        }
        for (const VkFramebuffer framebuffer : r.framebuffers) vkDestroyFramebuffer(device, framebuffer, nullptr);
        for (const VkImageView view : r.views) vkDestroyImageView(device, view, nullptr);
        for (const VkSemaphore semaphore : r.semaphores) vkDestroySemaphore(device, semaphore, nullptr);
        if (r.pipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, r.pipeline, nullptr);
        if (r.pass != VK_NULL_HANDLE) vkDestroyRenderPass(device, r.pass, nullptr);
        r.gone = std::make_shared<std::atomic<bool>>(false);
        displays_->thread.run(r.gone.get(), [device, instance = vk::Context::get().instance(), calls = displays_->calls,
                                             swapchain = r.swapchain, making = std::move(r.making),
#if defined(_WIN32)
                                             pictures = std::move(r.pictures), window = std::move(r.window),
#endif
                                             surface = r.surface]() mutable {
            // One never taken was made before this ran: the thread takes its work in order.
            for (const VkSwapchainKHR chain : {swapchain, making ? making->swapchain : VkSwapchainKHR{VK_NULL_HANDLE}}) {
                if (chain != VK_NULL_HANDLE) calls.destroy(device, chain, nullptr);
            }
            making.reset();
#if defined(_WIN32)
            pictures.reset();
            window.reset();
#endif
            if (surface != VK_NULL_HANDLE) calls.destroy_surface(instance, surface, nullptr);
        });
    }
    std::erase_if(retired, [&](const DisplayState::Retired& r) {
        if (all && r.gone) {
            displays_->thread.wait(*r.gone);
        }
        return r.gone && r.gone->load(std::memory_order_acquire);
    });
}

// The output's surface and swap chain as `target` has them. False: none to draw into now.
bool RendererVk::make_display_chain(DisplayOutput& out, const display::Target& target) {
    const vk::Context& context = vk::Context::get();
    const VkDevice device = context.device();
    const VkPhysicalDevice physical = context.physical_device();
    if (out.native != target.surface.native || out.lost) {
        retire_display_chain(out, true);
        out.native = target.surface.native;
        out.lost = false;
    }
    bool shown_by_window = false;
#if defined(_WIN32)
    shown_by_window = displays_->windows != nullptr;
    if (out.window && out.window->failed()) {
        out.lost = true;
        return false;
    }
#endif
    if (out.surface == VK_NULL_HANDLE && out.images.empty() && !out.making) {
        for (const DisplayState::Retired& r : displays_->retired) {
            if (r.native == out.native && (r.surface != VK_NULL_HANDLE || !shown_by_window)) {
                return false;  // the window still holds the surface given up
            }
        }
    }
    if (!shown_by_window && out.surface == VK_NULL_HANDLE) {
        out.surface = create_output_surface(context.instance(), out.native);
        if (out.surface == VK_NULL_HANDLE) {
            return false;
        }
        VkBool32 supported = VK_FALSE;
        if (vkGetPhysicalDeviceSurfaceSupportKHR(physical, context.queue_family(), out.surface, &supported) != VK_SUCCESS ||
            supported != VK_TRUE) {
            std::cerr << "[display] the graphics queue cannot present on this output's surface\n";
            displays_->calls.destroy_surface(context.instance(), std::exchange(out.surface, VK_NULL_HANDLE), nullptr);
            return false;
        }
        out.dirty = true;
    }
    if (out.making && !take_display_chain(out)) {
        return false;
    }
    const VkExtent2D asked{target.surface.width, target.surface.height};
    if (!out.images.empty() && !out.dirty && out.serial == target.serial && asked.width == out.asked.width &&
        asked.height == out.asked.height && out.main_format == present_pass_format_) {
        return true;
    }
    // Made on the calls' thread; the window keeps its last picture meanwhile. The old one can give no more images.
    auto making = std::make_shared<ChainMade>();
    making->serial = target.serial;
    making->asked = asked;
    out.dirty = false;
    out.making = making;
    const VkSwapchainKHR old = out.swapchain;
    retire_display_chain(out, false);
#if defined(_WIN32)
    if (shown_by_window) {
        if (asked.width == 0u || asked.height == 0u) {
            out.making.reset();
            out.dirty = true;
            return false;  // minimised
        }
        displays_->thread.run(&making->done, [making, windows = displays_->windows, window = out.window, native = out.native] {
            making->window = window ? window : vk::WindowPresenter::open(windows, native);
            making->pictures = making->window ? making->window->pictures(making->asked.width, making->asked.height) : nullptr;
            making->result = making->pictures ? VK_SUCCESS : VK_ERROR_FEATURE_NOT_PRESENT;
            making->extent = making->image = making->asked;
            making->format = {vk::kWindowFormat, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
            making->mode = VK_PRESENT_MODE_MAILBOX_KHR;
            making->copyable = true;
        });
    } else
#endif
    displays_->thread.run(&making->done, [making, old, physical, device, calls = displays_->calls, surface = out.surface,
                                         main_format = present_pass_format_] {
        making->result = make_chain(calls, physical, device, surface, main_format, old, *making);
    });
    if (!host_window::hidden_window_mode_enabled()) {
        return false;
    }
    displays_->thread.wait(making->done);  // a test's picture of a display is of its step
    return take_display_chain(out);
}

// The chain the calls' thread made, once it has. False: not yet, or none was made.
bool RendererVk::take_display_chain(DisplayOutput& out) {
    if (!out.making->done.load(std::memory_order_acquire)) {
        return false;
    }
    const VkDevice device = vk::Context::get().device();
    const std::shared_ptr<ChainMade> made = std::exchange(out.making, nullptr);
    const VkResult result = made->result;
#if defined(_WIN32)
    if (made->window) {
        out.window = made->window;
    }
    if (result == VK_ERROR_FEATURE_NOT_PRESENT) {
        // The window has gone, or this driver shares no such picture: Vulkan's own surfaces from now on.
        if (IsWindow(static_cast<HWND>(out.native)) != FALSE) {
            displays_->windows.reset();
        }
        out.lost = true;
        return false;
    }
    out.pictures = made->pictures;
    out.shown_in = out.pictures ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
#endif
    if (result == VK_ERROR_SURFACE_LOST_KHR || result == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR) {
        out.lost = true;
        return false;
    }
    if (result == VK_NOT_READY || result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_INITIALIZATION_FAILED) {
        out.dirty = true;  // minimised, or its size has moved on: asked again
        return false;
    }
    vk::check(result, "vkCreateSwapchainKHR (output)");
    const VkSwapchainKHR swapchain = made->swapchain;
    const VkExtent2D extent = made->extent, image_extent = made->image;
    const VkSurfaceFormatKHR format = made->format;
    const VkPresentModeKHR mode = made->mode;
    out.swapchain = swapchain;
    out.serial = made->serial;
    out.asked = made->asked;
    out.extent = extent;
    out.image = image_extent;
    out.transform = made->transform;
    out.format = format;
    out.mode = mode;
    out.copyable = made->copyable;
    out.main_format = present_pass_format_;
    out.pass = present_pass_;
    if (format.format != present_pass_format_ || out.shown_in != VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) {
        VkAttachmentDescription attachment{};
        attachment.format = format.format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = out.shown_in;
        const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        pass_info.attachmentCount = 1;
        pass_info.pAttachments = &attachment;
        pass_info.subpassCount = 1;
        pass_info.pSubpasses = &subpass;
        pass_info.dependencyCount = 1;
        pass_info.pDependencies = &dependency;
        vk::check(vkCreateRenderPass(device, &pass_info, nullptr, &out.own_pass), "output render pass");
        out.pass = out.own_pass;
    }
    if (format.format != present_pass_format_) {
        out.own_blit = create_utility_pipeline(out.own_pass, utility_layout_, vk::UtilitySpirv::PresentVs,
                                               vk::UtilitySpirv::BlitPs,
                                               VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                   VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
                                               false, false, false);
    }
    std::uint32_t count = 0;
#if defined(_WIN32)
    if (out.pictures) {
        out.images.assign(out.pictures->images.begin(), out.pictures->images.end());
        count = static_cast<std::uint32_t>(out.images.size());
    }
#endif
    if (swapchain != VK_NULL_HANDLE) {
        displays_->calls.images(device, swapchain, &count, nullptr);
        out.images.resize(count);
        displays_->calls.images(device, swapchain, &count, out.images.data());
    }
    for (const VkImage image : out.images) {
        VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view_info.image = image;
        view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_info.format = format.format;
        view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView view = VK_NULL_HANDLE;
        vk::check(vkCreateImageView(device, &view_info, nullptr, &view), "output image view");
        out.views.push_back(view);
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = out.pass;
        fb.attachmentCount = 1;
        fb.pAttachments = &view;
        fb.width = image_extent.width;
        fb.height = image_extent.height;
        fb.layers = 1;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        vk::check(vkCreateFramebuffer(device, &fb, nullptr, &framebuffer), "output framebuffer");
        out.framebuffers.push_back(framebuffer);
        if (swapchain == VK_NULL_HANDLE) {
            continue;
        }
        const VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore semaphore = VK_NULL_HANDLE;
        vk::check(vkCreateSemaphore(device, &semaphore_info, nullptr, &semaphore), "output semaphore");
        out.rendered.push_back(semaphore);
    }
    std::cerr << "[display] swap chain " << extent.width << 'x' << extent.height << ", " << count << " images, "
              << (mode == VK_PRESENT_MODE_MAILBOX_KHR     ? "mailbox"
                  : mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate"
                                                          : "vsync")
              << '\n';
    return true;
}

// The output's scene and post targets trade places with the main screen's (and back).
void RendererVk::swap_display_scene(DisplayOutput& out) {
    std::swap(scene_set_, out.scene_set);
    std::swap(wide_scene_, out.wide_scene);
    std::swap(alt_scene_, out.alt_scene);
    std::swap(layer2d_set_, out.layer2d_set);
    std::swap(layer2d_base_, out.layer2d_base);
    std::swap(scene_set_map_, out.scene_set_map);
    std::swap(scene_set_extent_, out.scene_set_extent);
    std::swap(scene_extent_, out.scene_extent);
    std::swap(scene_rectangle_, out.scene_rectangle);
    std::swap(alt_scene_map_, out.alt_scene_map);
    std::swap(alt_scene_extent_, out.alt_scene_extent);
    std::swap(content_output_, out.content_output);
    std::swap(upscale_output_, out.upscale_output);
    std::swap(output_scene_used_step_, out.output_scene_used_step);
    std::swap(wide_scene_used_step_, out.wide_scene_used_step);
    std::swap(layer2d_used_step_, out.layer2d_used_step);
    std::swap(camera_clock_, out.camera_clock);
    post_.swap_targets(out.post);
    bloom_.swap_targets(out.bloom);
    ao_.swap_targets(out.ao);
    scene_camera_.swap_targets(out.camera);
    turn_source_frame_ = kNeverDrawn;  // a set in this slot's descriptors, of a picture that is not live
}

// The output's scene targets at the list's size, in the upload list being recorded.
bool RendererVk::make_display_scene(DisplayOutput& out, const NebulaOutputPicture& picture) {
    const auto& limits = vk::Context::get().properties().limits;
    const std::uint32_t most = std::min({limits.maxImageDimension2D, limits.maxFramebufferWidth, limits.maxFramebufferHeight});
    const float scale = std::clamp(picture.resolution_scale > 0.0f ? picture.resolution_scale : 1.0f, 0.25f, 2.0f);
    const float width = static_cast<float>(out.content.width) * scale;
    const float height = static_cast<float>(out.content.height) * scale;
    const float fit = std::min(1.0f, static_cast<float>(most) / std::max(width, height));
    const FrameMap wanted(std::max(1u, static_cast<unsigned>(std::lround(width * fit))),
                          std::max(1u, static_cast<unsigned>(std::lround(height * fit))));
    const FrameMap content(static_cast<unsigned>(out.content.width), static_cast<unsigned>(out.content.height));
    content_output_ = upscale_output_ = content;
    // The main scene's sample count: its pipelines are the ones made. (swap_display_scene put that set in out's.)
    const unsigned samples = std::max(out.scene_set.samples, 1u);
    if (live_->color && wanted == scene_extent_ && samples == live_->samples && out.float_scene == float_scene_) {
        scene_set_map_ = scene_set_extent_ = scene_rectangle_ = scene_extent_;
        return true;
    }
    if (!scene_fits_memory(wanted, content, samples) || !create_scene_targets(wanted, samples)) {
        return false;
    }
    out.float_scene = float_scene_;
    clear_scene(0x000000FFu, true, true);  // a list that draws no scene keeps what the targets hold
    end_scene_pass();
    return true;
}

bool RendererVk::begin_display(const display::Target& target, const NebulaOutputPicture& picture) {
    // After a frame's end_frame and before the next begin_frame.
    if (frame_index_ == 0u || uploads_open_ || frame_setup_ || display_ != nullptr || target.output >= display::kOutputs ||
        target.surface.native == nullptr || !post_.ready()) {
        return false;
    }
    vk::Context& context = vk::Context::get();
    const VkDevice device = context.device();
    if (!displays_) {
        displays_ = std::make_shared<DisplayState>();
        displays_->calls = display_calls();
#if defined(_WIN32)
        if (vk::windows_through_dxgi()) {
            displays_->windows = vk::window_device();
        }
#endif
    }
    collect_retired_displays(false);
    std::unique_ptr<DisplayOutput>& entry = displays_->outputs[target.output];
    if (!entry) {
        entry = std::make_unique<DisplayOutput>();
    }
    DisplayOutput& out = *entry;
    if (out.drawn_frame == frame_index_ || !make_display_chain(out, target)) {
        return false;
    }
    const std::int64_t now = galaxy::qpc_now();
    if (out.mode == VK_PRESENT_MODE_FIFO_KHR) {
        // At most one picture waits for the display: counted by its refresh rate, never waited for.
        NebulaOutputState state{};
        const double hz = display::outputs().state(target.output, state) && state.hz > 1.0f ? state.hz : 60.0;
        out.queued = std::max(0.0, out.queued - static_cast<double>(now - out.presented_qpc) * hz /
                                                    static_cast<double>(galaxy::qpc_frequency()));
        out.presented_qpc = now;
        if (out.queued >= 1.0) {
            return false;
        }
    }
    const float aspect = picture.width != 0u && picture.height != 0u
                             ? static_cast<float>(picture.width) / static_cast<float>(picture.height)
                             : static_cast<float>(out.extent.width) / static_cast<float>(out.extent.height);
    out.content = galaxy::fit_content_viewport(static_cast<int>(out.extent.width), static_cast<int>(out.extent.height), aspect);
    if (out.content.width <= 0 || out.content.height <= 0) {
        return false;
    }

    DisplayOutput::Slot& slot = out.slots[frame_slot_];
    if (slot.pool == VK_NULL_HANDLE) {
        VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool_info.queueFamilyIndex = context.queue_family();
        vk::check(vkCreateCommandPool(device, &pool_info, nullptr, &slot.pool), "vkCreateCommandPool (output)");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = slot.pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        vk::check(vkAllocateCommandBuffers(device, &allocate, &slot.commands), "vkAllocateCommandBuffers (output)");
        vk::check(vkAllocateCommandBuffers(device, &allocate, &slot.uploads), "vkAllocateCommandBuffers (output)");
        const VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vk::check(vkCreateSemaphore(device, &semaphore_info, nullptr, &slot.acquired), "output semaphore");
    }
    if (out.queries == VK_NULL_HANDLE && timestamps_ != VK_NULL_HANDLE) {
        VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queries.queryCount = kFramesInFlight * 2u;
        vk::check(vkCreateQueryPool(device, &queries, nullptr, &out.queries), "vkCreateQueryPool (output)");
    }
    // The last picture this output drew in this slot is done: the main screen's frame waited for the slot.
    if (std::exchange(slot.timed, false)) {
        std::uint64_t ticks[2]{};
        if (vkGetQueryPoolResults(device, out.queries, frame_slot_ * 2u, 2u, sizeof(ticks), ticks, sizeof(std::uint64_t),
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            if (const auto interval = timestamp_ticks(ticks[0], ticks[1], context.timestamp_valid_bits())) {
                const double ms = static_cast<double>(*interval) * timestamp_period_ns_ / 1'000'000.0;
                out.gpu_ms = out.gpu_ms == 0.0 ? ms : out.gpu_ms + (ms - out.gpu_ms) * 0.1;
            }
        }
    }

    out.waited = out.held != kNoImage;
#if defined(_WIN32)
    if (out.pictures) {
        for (std::uint32_t i = 0u; i < vk::kWindowPictures && out.held == kNoImage; ++i) {
            if (!out.pictures->busy[i].load(std::memory_order_acquire)) out.held = i;
        }
        if (out.held == kNoImage) {
            return false;  // the window has yet to take the ones before
        }
        out.waited = true;  // no semaphore: nothing reads it now
    }
#endif
    if (out.held == kNoImage) {
        std::uint32_t image = 0;
        const VkResult result =
            displays_->calls.acquire(device, out.swapchain, 0u, slot.acquired, VK_NULL_HANDLE, &image);
        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            out.dirty = true;
            return false;
        }
        if (result == VK_ERROR_SURFACE_LOST_KHR) {
            out.lost = true;
            return false;
        }
        if (result == VK_NOT_READY || result == VK_TIMEOUT) {
            return false;
        }
        if (result == VK_SUBOPTIMAL_KHR) {
            out.dirty = true;  // presented now, remade before the next
        } else {
            vk::check(result, "vkAcquireNextImageKHR (output)");
        }
        out.held = image;
    }

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk::check(vkResetCommandPool(device, slot.pool, 0), "vkResetCommandPool (output)");
    vk::check(vkBeginCommandBuffer(slot.uploads, &begin), "vkBeginCommandBuffer (output)");
    vk::check(vkBeginCommandBuffer(slot.commands, &begin), "vkBeginCommandBuffer (output)");

    Frame& frame = frames_[frame_slot_];
    out.main_commands = std::exchange(frame.commands, slot.commands);
    out.main_uploads = std::exchange(frame.uploads, slot.uploads);
    out.main_scene_drawn = scene_drawn_;
    out.main_frame_shape = frame_shape_;
    out.vertex_cursor = vertex_ring_.cursor();
    out.matrix_cursor = matrix_ring_.cursor();
    commands_ = frame.commands;
    uploads_open_ = frame_setup_ = true;
    out.shown = false;
    out.clear = picture.clear;
    out.capture.clear();
    out.drawn_frame = frame_index_;

    // Before display_ is set: the settings' temporal upscaler, which an output's picture does not have.
    out.post_settings = post_.settings();
    if (temporal_mode()) {
        PostProcessSettings settings = out.post_settings;
        settings.aa = PostProcessSettings::Aa::kSmaa;
        post_.apply_settings(settings);
    }
    display_ = &out;
    swap_display_scene(out);
    scene_temporal_ = scene_motion_ = motion_cleared_ = reactive_scene_ = layer_window_ = vis_scene_ = false;
    water_vis_drawn_ = false;
    scene_drawn_ = false;
    scene_pass_open_ = false;
    held_pass_ = HeldPass{};
    pass_depth_unstored_ = false;
    encoder_.attach(commands_);
    reset_draw_bindings();
    if (out.queries != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(commands_, out.queries, frame_slot_ * 2u, 2u);
        vkCmdWriteTimestamp(commands_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, out.queries, frame_slot_ * 2u);
    }
    if (!make_display_scene(out, picture)) {
        (void)end_display();  // the image stays acquired for a later picture
        return false;
    }
    return true;
}

void RendererVk::record_display_capture(DisplayOutput& out, const VkRect2D& area) {
    if (out.capture.empty() || !out.copyable) {
        return;
    }
    std::shared_ptr<vk::Buffer> readback =
        capture_buffer(static_cast<std::uint64_t>(area.extent.width) * area.extent.height * 4u, "output capture");
    if (!readback) {
        return;
    }
    const VkImage image = out.images[out.held];
    image_barrier(commands_, image, VK_IMAGE_ASPECT_COLOR_BIT, out.shown_in,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, 1u);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageOffset = {area.offset.x, area.offset.y, 0};
    region.imageExtent = {area.extent.width, area.extent.height, 1};
    vkCmdCopyImageToBuffer(commands_, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback->buffer, 1, &region);
    image_barrier(commands_, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out.shown_in,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, VK_ACCESS_2_NONE, 1u);
    captures_.recorded({std::move(readback), 0u, out.capture, area.extent.width, area.extent.height, area.extent.width * 4u,
                        out.format.format == VK_FORMAT_B8G8R8A8_UNORM ? Captures::Form::Bgra8 : Captures::Form::Rgba8});
}

void RendererVk::display_capture(std::string path) {
    display_->capture = std::move(path);
}

void RendererVk::show_display() {
    DisplayOutput* const out = display_;
    if (out == nullptr || out->held == kNoImage) {
        return;
    }
    end_wide_scene();
    end_layer_2d();
    end_scene_pass();
    if (!live_->color) {
        return;
    }
    vk::Context& context = vk::Context::get();
    const std::uint32_t width = std::min(live_map_->width, live_->color->width);
    const std::uint32_t height = std::min(live_map_->height, live_->color->height);
    const auto allocate = [this](VkDescriptorSetLayout layout) { return allocate_frame_set(layout); };
    transition_scene_for_sampling(commands_, false);
    const vk::Texture* source = live_->color.get();
    if (width != source->width || height != source->height) {
        // The picture is the drawn part of a larger target: the post chain reads a picture whole.
        if (!out->part || out->part->width != width || out->part->height != height || out->part->format != source->format) {
            retire(std::move(out->part));
            out->part = context.create_texture(width, height, 1u, source->format,
                                               VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, false,
                                               "output frame part");
        }
        if (!out->part) {
            transition_scene_to_attachment(commands_, false);
            return;
        }
        image_barrier(commands_, source->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, 1u);
        image_barrier(commands_, out->part->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, 1u);
        VkImageCopy copy{};
        copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {width, height, 1};
        vkCmdCopyImage(commands_, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out->part->image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        image_barrier(commands_, out->part->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, 1u);
        image_barrier(commands_, source->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE, 1u);
        source = out->part.get();
    }

    const bool direct = out->format.format == present_pass_format_;  // a pass of another layout takes the same pipelines
    const auto fitted_width = static_cast<std::uint32_t>(out->content.width);
    const auto fitted_height = static_cast<std::uint32_t>(out->content.height);
    // As the main window shows its picture in SDR: light past white brought into range, the player's colour filter on.
    PostOutput shown{};
    if (float_scene_) {
        shown = capture_output(hdr_output_);
        shown.capture = false;
    }
    vk::PostProcessorVk::PresentStep step{};
    const vk::Texture* picture = source;
    if (direct) {
        step = post_.prepare_present(commands_, *source, width, height, fitted_width, fitted_height, true, allocate);
    } else {
        // Another format than the post chain's last pipelines draw: an 8-bit picture of the fitted size, then a blit.
        if (!out->intermediate || out->intermediate->width != fitted_width || out->intermediate->height != fitted_height) {
            retire(std::move(out->intermediate));
            out->intermediate = context.create_texture(fitted_width, fitted_height, 1u, VK_FORMAT_R8G8B8A8_UNORM,
                                                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                                       true, "output picture");
        }
        const vk::PostProcessorVk::PresentStep first =
            post_.prepare_present(commands_, *source, width, height, fitted_width, fitted_height, false, allocate);
        if (out->intermediate && first.pipeline != VK_NULL_HANDLE) {
            VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderPass = rgba8_pass_;
            begin.framebuffer = framebuffer_for(*out->intermediate, rgba8_pass_);
            begin.renderArea = {{0, 0}, {fitted_width, fitted_height}};
            vkCmdBeginRenderPass(commands_, &begin, VK_SUBPASS_CONTENTS_INLINE);
            post_.finish_present(commands_, first, begin.renderArea, allocate, shown, 0u);
            vkCmdEndRenderPass(commands_);
            out->intermediate->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            picture = out->intermediate.get();
        }
    }

    const VkRect2D area = vk::turned_rect(out->transform, static_cast<int>(out->extent.width),
                                          static_cast<int>(out->extent.height), out->content.left, out->content.top,
                                          out->content.width, out->content.height);
    const std::uint32_t rgba = out->clear;
    VkClearValue clear{};
    clear.color = {{static_cast<float>(rgba >> 24u) / 255.0f, static_cast<float>((rgba >> 16u) & 0xFFu) / 255.0f,
                    static_cast<float>((rgba >> 8u) & 0xFFu) / 255.0f, static_cast<float>(rgba & 0xFFu) / 255.0f}};
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = out->pass;
    begin.framebuffer = out->framebuffers[out->held];
    begin.renderArea = {{0, 0}, out->image};
    begin.clearValueCount = 1;
    begin.pClearValues = &clear;
    vkCmdBeginRenderPass(commands_, &begin, VK_SUBPASS_CONTENTS_INLINE);
    if (context.quirks().clear_by_command) {
        const VkClearAttachment attachment{VK_IMAGE_ASPECT_COLOR_BIT, 0, clear};
        const VkClearRect rect{{{0, 0}, out->image}, 0, 1};
        vkCmdClearAttachments(commands_, 1, &attachment, 1, &rect);
    }
    if (direct && step.pipeline != VK_NULL_HANDLE) {
        post_.finish_present(commands_, step, area, allocate, shown, vk::quarter_turns(out->transform));
    } else {
        blit_picture(commands_, direct ? blit_pipeline_ : out->own_blit, *picture, area, out->transform);
    }
    vkCmdEndRenderPass(commands_);
    record_display_capture(*out, area);
#if defined(_WIN32)
    if (out->pictures) {
        // Direct3D reads it next.
        VkImageMemoryBarrier hand{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        hand.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        hand.oldLayout = hand.newLayout = out->shown_in;
        hand.srcQueueFamilyIndex = vk::Context::get().queue_family();
        hand.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        hand.image = out->images[out->held];
        hand.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
        vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0u,
                             0u, nullptr, 0u, nullptr, 1u, &hand);
    }
#endif
    transition_scene_to_attachment(commands_, false);
    out->shown = true;
    reset_draw_bindings();
    bind_scene();
}

void RendererVk::submit_display() {
    DisplayOutput& out = *display_;
    Frame& frame = frames_[frame_slot_];
    DisplayOutput::Slot& slot = out.slots[frame_slot_];
    if (out.queries != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(commands_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, out.queries, frame_slot_ * 2u + 1u);
        slot.timed = true;
    }
    const std::uint64_t transfer_wait = uploads_store_ != nullptr ? uploads_store_->backend().submit_uploads() : 0u;
    uploads_open_ = frame_setup_ = false;
    vk::check(vkEndCommandBuffer(frame.uploads), "vkEndCommandBuffer (output)");
    vk::check(vkEndCommandBuffer(frame.commands), "vkEndCommandBuffer (output)");
    const VkCommandBuffer buffers[] = {frame.uploads, frame.commands};
    const bool acquire_waits = out.held != kNoImage && !out.waited;
    const bool present = out.shown && out.held != kNoImage;
    vk::Context& context = vk::Context::get();
    const std::uint64_t fence = context.submit_frame(
        buffers, acquire_waits ? slot.acquired : VK_NULL_HANDLE,
        acquire_waits ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : 0,
        present && !out.rendered.empty() ? out.rendered[out.held] : VK_NULL_HANDLE, transfer_wait);
    // The slot's next use waits for this too: its rings, descriptors and retired objects are read until then.
    frame.fence = fence;
    last_submitted_ = fence;
    history_segment_fence_[history_segment_] = fence;
    history_used_ = history_used_ || vertex_ring_.cursor() != out.vertex_cursor || matrix_ring_.cursor() != out.matrix_cursor;
    captures_.submitted(fence);
}

bool RendererVk::end_display() {
    if (display_ == nullptr) {
        return false;
    }
    DisplayOutput& out = *display_;
    end_layer_2d();
    end_wide_scene();
    end_output_scene();
    end_scene_pass();
    submit_display();
    const bool present = out.shown && out.held != kNoImage;

    // The main screen's targets and state back.
    Frame& frame = frames_[frame_slot_];
    frame.commands = out.main_commands;
    frame.uploads = out.main_uploads;
    commands_ = frame.commands;
    scene_drawn_ = out.main_scene_drawn;
    frame_shape_ = out.main_frame_shape;
    scene_temporal_ = scene_motion_ = false;
    swap_display_scene(out);
    display_ = nullptr;
    post_.apply_settings(out.post_settings);
    reset_draw_bindings();

    if (!present) {
        return false;
    }
#if defined(_WIN32)
    if (out.pictures) {
        const std::uint32_t index = std::exchange(out.held, kNoImage);
        out.pictures->busy[index].store(true, std::memory_order_relaxed);
        std::uint64_t last = 0u;
        displays_->thread.run(nullptr, [window = out.window, pictures = out.pictures, index,
                                        drawn = vk::Context::get().timeline(last), value = frame.fence] {
            window->show(*pictures, index, drawn, value);
        });
        return true;
    }
#endif
    VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &out.rendered[out.held];
    info.swapchainCount = 1;
    info.pSwapchains = &out.swapchain;
    info.pImageIndices = &out.held;
    const VkResult result = displays_->calls.present(vk::Context::get().queue(), &info);
    out.held = kNoImage;
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
        out.queued += 1.0;
        out.dirty = out.dirty || result == VK_SUBOPTIMAL_KHR;
        return true;
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        out.dirty = true;
    } else if (result == VK_ERROR_SURFACE_LOST_KHR) {
        out.lost = true;
    } else if (result == VK_ERROR_DEVICE_LOST) {
        vk::check(result, "vkQueuePresentKHR (output)");
    } else {
        std::cerr << "[display] a present failed: " << static_cast<int>(result) << '\n';
        out.dirty = true;
    }
    return false;
}

bool RendererVk::drop_display(std::uint32_t output) {
    if (!displays_ || output >= display::kOutputs || display_ != nullptr) {
        return true;
    }
    vk::Context& context = vk::Context::get();
    const VkDevice device = context.device();
    if (std::unique_ptr<DisplayOutput>& entry = displays_->outputs[output]; entry) {
        DisplayOutput& out = *entry;
        retire_display_chain(out, true);
        for (SceneSet* set : {&out.scene_set, &out.wide_scene, &out.alt_scene, &out.layer2d_set}) {
            destroy_scene_set(*set);
        }
        retire(std::move(out.layer2d_base));
        retire(std::move(out.part));
        retire(std::move(out.intermediate));
        for (DisplayOutput::Slot& slot : out.slots) {
            if (slot.pool != VK_NULL_HANDLE) {
                context.defer([device, pool = slot.pool, semaphore = slot.acquired] {
                    vkDestroyCommandPool(device, pool, nullptr);
                    vkDestroySemaphore(device, semaphore, nullptr);
                });
            }
        }
        if (out.queries != VK_NULL_HANDLE) {
            context.defer([device, queries = out.queries] { vkDestroyQueryPool(device, queries, nullptr); });
        }
        entry.reset();  // the post chain's targets go with it (Texture defers their destruction)

        // Its own copies of the game's targets and pictures.
        const std::uint64_t bit = kOutputKeyBit << output;
        for (auto it = pictures_.begin(); it != pictures_.end();) {
            if ((it->first & bit) == 0u || (it->first & kSpareTargetSlot) != 0u) {
                ++it;
                continue;
            }
            if (uploads_store_ != nullptr) {
                uploads_store_->retire_view(it->second.view, std::move(it->second.viewed));
            }
            if (it->second.sampled != VK_NULL_HANDLE) {
                context.defer([device, view = it->second.sampled] { vkDestroyImageView(device, view, nullptr); });
            }
            it = pictures_.erase(it);
        }
        for (auto it = frame_pass_targets_.begin(); it != frame_pass_targets_.end();) {
            if ((it->first & bit) == 0u) {
                ++it;
                continue;
            }
            retire(std::move(it->second.texture));
            it = frame_pass_targets_.erase(it);
        }
        spare_target_slots(target_slots_, [&](std::uint64_t key) {
            return (key & bit) != 0u && (key & kSpareTargetSlot) == 0u;
        }, spare_target_serial_);
    }
    collect_retired_displays(false);
    return std::none_of(displays_->retired.begin(), displays_->retired.end(),
                        [output](const DisplayState::Retired& r) { return r.output == output; });
}

double RendererVk::display_gpu_ms(std::uint32_t output) const noexcept {
    return displays_ && output < display::kOutputs && displays_->outputs[output] ? displays_->outputs[output]->gpu_ms : 0.0;
}

void RendererVk::release_displays() noexcept {
    if (!displays_) {
        return;
    }
    // The device is idle (shutdown) or lost.
    display_ = nullptr;
    for (std::uint32_t output = 0; output < display::kOutputs; ++output) {
        (void)drop_display(output);
    }
    collect_retired_displays(true);
    displays_.reset();
}

}  // namespace galaxy::render
