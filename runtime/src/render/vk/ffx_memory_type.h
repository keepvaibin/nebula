// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The memory type FSR 3's Vulkan backend allocates from (FidelityFX SDK 1.1.4 ffx_vk.cpp findMemoryTypeIndex, which
// cmake/fidelityfx_android.cmake points here). The SDK's rule, kept: of the types a resource may use, one with any of the
// asked properties; for memory asked as device-local alone, never one the CPU sees (that heap is kept for uploads); for
// host-visible memory, a coherent one first. A device whose device-local memory is all host-visible had no type at all:
// the context failed with FFX_ERROR_BACKEND_API_ERROR (0x8000000d) before any Vulkan call was refused, on Mesa's lavapipe
// (one memory type, flags 0xf: P-366, seen on the Linux job and on a CachyOS laptop with Mesa 26.3.1), and so on any GPU of
// that kind (a Mali's image memory is host-visible too). Such a type is now taken when there is no other.
//
// `Properties` is VkPhysicalDeviceMemoryProperties (memoryTypeCount, memoryTypes[i].propertyFlags); the property bits are
// the Vulkan specification's own values, so the rule is tested without the Vulkan headers.

#include <cstdint>

namespace galaxy::render::vk {

inline constexpr std::uint32_t kFfxDeviceLocal = 0x1u;   // VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
inline constexpr std::uint32_t kFfxHostVisible = 0x2u;   // VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
inline constexpr std::uint32_t kFfxHostCoherent = 0x4u;  // VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
inline constexpr std::uint32_t kFfxNoMemoryType = 0xFFFFFFFFu;

template <class Properties, class Flags>
[[nodiscard]] std::uint32_t ffx_memory_type(const Properties& properties, std::uint32_t type_bits, Flags requested,
                                            Flags& chosen_flags) noexcept {
    const auto asked = static_cast<std::uint32_t>(requested);
    std::uint32_t best = kFfxNoMemoryType, visible_fallback = kFfxNoMemoryType;
    for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
        const auto flags = static_cast<std::uint32_t>(properties.memoryTypes[i].propertyFlags);
        if ((type_bits & (1u << i)) == 0u || (flags & asked) == 0u) continue;
        if (asked == kFfxDeviceLocal && (flags & kFfxHostVisible) != 0u) {
            if (visible_fallback == kFfxNoMemoryType) visible_fallback = i;  // only where no other is
            continue;
        }
        best = i;
        chosen_flags = properties.memoryTypes[i].propertyFlags;
        if ((asked & kFfxHostVisible) != 0u && (flags & kFfxHostCoherent) != 0u) return best;
    }
    if (best == kFfxNoMemoryType && visible_fallback != kFfxNoMemoryType) {
        best = visible_fallback;
        chosen_flags = properties.memoryTypes[best].propertyFlags;
    }
    return best;
}

}  // namespace galaxy::render::vk
