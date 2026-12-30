// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Pre-rotated swap chain images (Android's turned displays): where a picture's rectangle lies in one, and the quarter
// turns its last write takes. The main window's (renderer_vk.cpp) and svc.display's outputs' (display_vk.cpp).

#include <volk.h>

#include <cstdint>

namespace galaxy::render::vk {

// The picture's rectangle (in the window as displayed, `width` x `height`) in an image turned by `transform`.
inline VkRect2D turned_rect(VkSurfaceTransformFlagBitsKHR transform, int width, int height, int left, int top, int w, int h) {
    switch (transform) {
    case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:
        return {{height - top - h, left}, {static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(w)}};
    case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR:
        return {{width - left - w, height - top - h}, {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)}};
    case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR:
        return {{top, width - left - w}, {static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(w)}};
    default:
        return {{left, top}, {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)}};
    }
}

// Clockwise quarter turns of `transform` (turned_rect's three; any other is drawn upright, as there).
inline unsigned quarter_turns(VkSurfaceTransformFlagBitsKHR transform) {
    switch (transform) {
    case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:
        return 1u;
    case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR:
        return 2u;
    case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR:
        return 3u;
    default:
        return 0u;
    }
}

}  // namespace galaxy::render::vk
