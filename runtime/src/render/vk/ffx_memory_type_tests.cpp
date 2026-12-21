// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// FSR 3's memory type on Vulkan (render/vk/ffx_memory_type.h): device-local memory the CPU cannot see first, as the SDK
// chose it, and a host-visible one where a device has no other (lavapipe, Intel's Arc on Mesa: P-366); host-visible memory
// coherent first.
#include "ffx_memory_type.h"

#include <cstdio>
#include <initializer_list>

namespace {

struct Type {
    std::uint32_t propertyFlags;
    std::uint32_t heapIndex;
};
struct Properties {
    std::uint32_t memoryTypeCount = 0;
    Type memoryTypes[32]{};
};

Properties device(std::initializer_list<std::uint32_t> flags) {
    Properties p;
    for (const std::uint32_t f : flags) p.memoryTypes[p.memoryTypeCount++] = {f, 0u};
    return p;
}

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAILED: %s\n", message);
    return condition;
}

}  // namespace

int main() {
    using namespace galaxy::render::vk;
    constexpr std::uint32_t kCached = 0x8u, kLazy = 0x10u;
    bool ok = true;
    std::uint32_t chosen = 0u;

    // lavapipe: one memory type, device-local, host-visible, coherent and cached.
    const Properties lavapipe = device({kFfxDeviceLocal | kFfxHostVisible | kFfxHostCoherent | kCached});
    ok &= expect(ffx_memory_type(lavapipe, 0x1u, kFfxDeviceLocal, chosen) == 0u, "lavapipe: its one type for device-local memory");
    ok &= expect(chosen == (kFfxDeviceLocal | kFfxHostVisible | kFfxHostCoherent | kCached), "lavapipe: the chosen type's flags");
    ok &= expect(ffx_memory_type(lavapipe, 0x1u, kFfxHostVisible | kFfxDeviceLocal, chosen) == 0u, "lavapipe: its one type for uploads");

    // A discrete GPU: the visible device-local type listed first is still passed over for the hidden one (the SDK's rule).
    const Properties discrete = device({kFfxDeviceLocal | kFfxHostVisible | kFfxHostCoherent, kFfxDeviceLocal,
                                        kFfxHostVisible | kFfxHostCoherent, kFfxHostVisible | kCached});
    ok &= expect(ffx_memory_type(discrete, 0xFu, kFfxDeviceLocal, chosen) == 1u && chosen == kFfxDeviceLocal,
                 "a discrete GPU: device-local memory the CPU cannot see");
    ok &= expect(ffx_memory_type(discrete, 0xFu, kFfxHostVisible, chosen) == 0u, "uploads: the first coherent host-visible type");
    ok &= expect(ffx_memory_type(discrete, 0x8u, kFfxHostVisible, chosen) == 3u, "uploads: a non-coherent one where it is the only one allowed");

    // A Mali: device-local memory is host-visible, and the lazily allocated type is not for this image.
    const Properties mali = device({kFfxDeviceLocal | kFfxHostVisible | kFfxHostCoherent,
                                    kFfxDeviceLocal | kFfxHostVisible | kFfxHostCoherent | kCached, kFfxDeviceLocal | kLazy});
    ok &= expect(ffx_memory_type(mali, 0x3u, kFfxDeviceLocal, chosen) == 0u, "a Mali's image: its first host-visible device-local type");

    // Intel's Arc (Meteor Lake) on Mesa 26.3.1 (vulkaninfo): device-local memory is host-visible, coherent or cached, and the
    // one hidden type is protected, which an ordinary image cannot use (its memory type bits leave it out).
    constexpr std::uint32_t kProtected = 0x20u;
    const Properties arc = device({kFfxDeviceLocal | kFfxHostVisible | kFfxHostCoherent, kFfxDeviceLocal | kFfxHostVisible | kCached,
                                   kFfxDeviceLocal | kProtected, kFfxDeviceLocal | kFfxHostVisible | kFfxHostCoherent});
    ok &= expect(ffx_memory_type(arc, 0xBu, kFfxDeviceLocal, chosen) == 0u, "Intel's Arc: its first host-visible device-local type, never the protected one");

    // None allowed at all: none.
    ok &= expect(ffx_memory_type(discrete, 0x0u, kFfxDeviceLocal, chosen) == kFfxNoMemoryType, "no type allowed: none");
    if (!ok) return 1;
    std::puts("ffx memory type tests passed");
    return 0;
}
