// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A mod's window (svc.display) of the Vulkan renderer on Windows, shown through DXGI. A window with a Vulkan surface holds
// up the main screen each time its size changes: NVIDIA's driver kept the game's picture back for up to 100 ms, with
// nothing drawn in the window and none of its swap chain's calls made. DXGI's windows do not (measured on the same steps).
// So its pictures are Direct3D 11 textures that Vulkan draws into, and a thread of the displays' own copies each to the
// window once the card has drawn it.
#pragma once

#include <volk.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

namespace galaxy::render::vk {

inline constexpr std::uint32_t kWindowPictures = 3u;
inline constexpr VkFormat kWindowFormat = VK_FORMAT_R8G8B8A8_UNORM;

// The pictures of one window at one size.
struct WindowPictures {
    std::array<VkImage, kWindowPictures> images{};
    std::array<std::atomic<bool>, kWindowPictures> busy{};  // drawn, and not yet copied to the window
    virtual ~WindowPictures() = default;
};

// The Direct3D device the windows share, made with the first and let go with the last.
struct WindowDevice;
std::shared_ptr<WindowDevice> window_device();
// What the renderer's device must have (vk::Context): shared textures, a timeline semaphore, a card Windows can name.
[[nodiscard]] bool windows_through_dxgi();

// One window. All but `failed` is called on the displays' thread, and the last reference goes there too.
class WindowPresenter {
public:
    virtual ~WindowPresenter() = default;
    // Null: the window has gone, or the drivers do not share such a texture (the reason is in the log).
    static std::shared_ptr<WindowPresenter> open(const std::shared_ptr<WindowDevice>& device, void* window);
    // The window's swap chain at this size and new pictures for it.
    [[nodiscard]] virtual std::shared_ptr<WindowPictures> pictures(std::uint32_t width, std::uint32_t height) = 0;
    // Waits until the card has drawn picture `index` (`drawn` reaches `value`), shows it and lets go of it.
    virtual void show(WindowPictures& pictures, std::uint32_t index, VkSemaphore drawn, std::uint64_t value) = 0;
    [[nodiscard]] bool failed() const noexcept { return failed_.load(std::memory_order_acquire); }

protected:
    std::atomic<bool> failed_{false};  // its device or window is lost: made again
};

}  // namespace galaxy::render::vk
