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
    };

    // Whether a runtime is there to start: its manifest and library (loads nothing).
    [[nodiscard]] bool present();
    // Loads the runtime and makes its instance and system; 0: started (already started: 0), else no runtime to use.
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
