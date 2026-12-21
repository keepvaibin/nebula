// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Set 0's three constant buffers on Vulkan (encoder_vk.cpp flush_constants): the view's, the vertex rows' and the pixel
// rows'. A draw that names none of them right after the encoder's bindings were reset (the fade pattern's full-screen
// draws, after a held screen probe read broke the scene pass) left the view's buffer VK_NULL_HANDLE, and the set was
// written with three null uniform buffers (VUID-VkDescriptorBufferInfo-buffer-02998: no null descriptors without the
// nullDescriptor feature) at a stale dynamic offset. A buffer none was named for is the renderer's stand-in (zeros, at
// least a binding's range) at offset 0. Seen on an RTX 4070 Laptop GPU (driver 620.85.02) and Linux, in Beach Bowl.

#include <array>
#include <cstddef>
#include <cstdint>

namespace galaxy::render::core {

template <class Handle>
constexpr void stand_in_unnamed(std::array<Handle, 3>& buffers, std::array<std::uint32_t, 3>& offsets, Handle standin) noexcept {
    for (std::size_t i = 0; i < buffers.size(); ++i) {
        if (buffers[i] == Handle{}) {
            buffers[i] = standin;
            offsets[i] = 0u;
        }
    }
}

}  // namespace galaxy::render::core
