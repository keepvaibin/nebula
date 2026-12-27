#pragma once

// svc.xr's host side: the player's OpenXR runtime, its session and frames (runtime/src/render/xr/xr_bridge.cpp).
//
// No loader library: the runtime is found by its registered manifest and spoken to through
// xrNegotiateLoaderRuntimeInterface, only when a mod asks. Nothing of it is loaded before that, and nothing is linked.
// Which runtime: GALAXY_TEST_XR_RUNTIME (a manifest's path, or "harness" for the test extension's stand-in beside the
// program); else, in a test run (LUMA_HARNESS_PLAN), none ever; else XR_RUNTIME_JSON, else the system's active one.
//
// Threads: present, start, stop, sample and haptic are the game thread's; eye_image, frame_done and release_graphics the
// render thread's, which alone creates the session and runs its frames (xrWaitFrame, xrBeginFrame, the eyes' copies,
// xrEndFrame), so a runtime's use of the graphics queue never meets the renderer's.

#include <cstdint>
#include <string>
#include <vector>

struct NebulaXrSample;

namespace galaxy::xr {
    enum class Api { D3D12, D3D11, Vulkan };

    // The renderer's device, as the runtime's session takes it. Direct3D: `device` and, for Direct3D 12, `queue`.
    // Vulkan: the handles below and the functions' door.
    struct Graphics {
        Api api = Api::D3D12;
        void* device = nullptr;
        void* queue = nullptr;
        void* vk_instance = nullptr;
        void* vk_physical_device = nullptr;
        void* vk_device = nullptr;
        std::uint32_t vk_queue_family = 0;
        std::uint32_t vk_queue_index = 0;
        // Waits until the graphics card has done all that `renderer` gave it: the runtime's images may go only then
        // (xrDestroySwapchain). Null where the API keeps an image while the card uses it (Direct3D 11).
        void (*finish)(void* renderer) = nullptr;
        void* renderer = nullptr;
    };

    // A mod that imports svc.xr is on as the program starts, said before the renderer makes its device: only then may
    // vulkan_extensions load a runtime.
    void expect();
    // A test run's runtime in place of the computer's: a manifest's path, or "harness" (the test extension beside the
    // program). Set before the first call of anything below.
    void set_test_runtime(const std::string& manifest);
    // The Vulkan extensions the runtime wants on the instance and on the device (xrGetVulkanInstanceExtensionsKHR,
    // xrGetVulkanDeviceExtensionsKHR); false: none asked for (no mod expects it, or no runtime or headset answers).
    // Asked of the runtime once, and it is let go again.
    [[nodiscard]] bool vulkan_extensions(std::vector<std::string>& instance, std::vector<std::string>& device);
    // The renderer's device as it was made, with the Vulkan extensions enabled on its instance and device: start checks
    // the runtime against it. release_graphics forgets it.
    void set_device(const Graphics& graphics, std::vector<std::string> vk_extensions = {});
    // Why the last start could not use this device, as a row of NebulaText for the player, for some seconds after it;
    // else empty.
    [[nodiscard]] std::string notice();

    // Whether a runtime is there to start: its manifest and library (loads nothing).
    [[nodiscard]] bool present();
    // Loads the runtime, makes its instance and system and holds it against the renderer's device (its graphics card,
    // feature level and Vulkan extensions); 0: started (already started: 0), else no runtime to use here.
    [[nodiscard]] std::int32_t start();
    // The session's end: the render thread destroys it at its next frame.
    void stop();
    // The newest located frame; false: the runtime ended or failed the session. Zeroed head and eyes (ready 0) until
    // the session's first frame.
    [[nodiscard]] bool sample(NebulaXrSample& out);
    void haptic(std::uint32_t hand, float amplitude, float seconds);

    // The image (ID3D12Resource*, ID3D11Texture2D* or VkImage) eye `eye` of sample `serial`'s picture is copied into
    // now, `width` x `height` RGBA8 pixels; null: nothing to copy (no session, not running, nothing to show). The
    // Direct3D 12 image is in the render-target state, the Vulkan one in the color-attachment layout, and each is left so.
    [[nodiscard]] void* eye_image(const Graphics& graphics, std::uint32_t eye, std::uint32_t serial, std::uint32_t width,
                                  std::uint32_t height);
    // Once a frame, after the frame's commands are on the queue: the eyes copied are handed to the runtime; a stopped
    // session is destroyed. One load with no runtime.
    void frame_done();
    // Before the renderer's device goes.
    void release_graphics();
}  // namespace galaxy::xr
