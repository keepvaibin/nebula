// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Set 0's constant buffers (core/constants_standin.h): one no draw named since a reset is the renderer's stand-in at offset 0,
// never a null buffer at a stale offset; a named one is kept as it is.
#include "constants_standin.h"

#include <cstdio>

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAILED: %s\n", message);
    return condition;
}

struct Handle_T;
using Handle = Handle_T*;  // as VkBuffer on 64-bit builds

}  // namespace

int main() {
    using galaxy::render::core::stand_in_unnamed;
    bool ok = true;
    Handle_T* const view = reinterpret_cast<Handle>(0x1000);
    Handle_T* const standin = reinterpret_cast<Handle>(0x9000);

    std::array<Handle, 3> none{nullptr, nullptr, nullptr};
    std::array<std::uint32_t, 3> stale{4096u, 65280u, 256u};
    stand_in_unnamed(none, stale, standin);
    ok &= expect(none[0] == standin && none[1] == standin && none[2] == standin, "after a reset, no buffer named: the stand-in, never null");
    ok &= expect(stale[0] == 0u && stale[1] == 0u && stale[2] == 0u, "the stand-in is read at offset 0, not at the last draw's");

    std::array<Handle, 3> named{view, view, view};
    std::array<std::uint32_t, 3> offsets{256u, 512u, 768u};
    stand_in_unnamed(named, offsets, standin);
    ok &= expect(named[0] == view && named[1] == view && named[2] == view, "named buffers are kept");
    ok &= expect(offsets[0] == 256u && offsets[1] == 512u && offsets[2] == 768u, "named buffers keep their offsets");
    if (!ok) return 1;
    std::puts("constants stand-in tests passed");
    return 0;
}
