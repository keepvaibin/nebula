// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Which images need no memory outside their render passes.
#pragma once

#include <volk.h>

namespace galaxy::render::vk {

// `usage`, transient where the image is an attachment and nothing else: never sampled, stored to or copied. Its contents
// still last from pass to pass as the load and store operations say; a tile-based GPU backs it only when one stores it.
[[nodiscard]] constexpr VkImageUsageFlags attachment_usage(VkImageUsageFlags usage) noexcept {
    constexpr VkImageUsageFlags kAttachment = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                              VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                              VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    return (usage & ~kAttachment) == 0u ? usage | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT : usage;
}

}  // namespace galaxy::render::vk
