// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the Direct3D 12 back end (rt_backend_d3d12.cpp) reads from a DXIL container itself: the shader model its program
// was compiled for. The tracer's Shader Model 6.9 table (compile_rt_shaders.py dxil69) is run, and opacity micromaps
// turned on with it, only where every pass in it says 6.9: a table of older bytes would meet micromaps it cannot see
// through (DXR 1.2 meets them only in the ray queries of 6.9 shaders) and every cut-out card would turn opaque.
#pragma once

#include <cstddef>
#include <cstdint>

namespace galaxy::render::rt {

// The shader model of a DXIL container's program, major * 10 + minor (66, 69), or 0 where the bytes are not a whole
// container with a program part. The container: "DXBC", a 16-byte digest, its version (two 16-bit numbers), its size in
// bytes and its part count (32 bits each), then each part's offset from the container's start; a part: its four letters,
// its size, its bytes. The program part ("DXIL") begins with the program header, whose first word is
// (kind << 16) | (major << 4) | minor.
[[nodiscard]] constexpr unsigned dxil_shader_model(const unsigned char* data, std::size_t size) noexcept {
    const auto word = [data](std::size_t at) noexcept {
        return static_cast<std::uint32_t>(data[at]) | static_cast<std::uint32_t>(data[at + 1u]) << 8u |
               static_cast<std::uint32_t>(data[at + 2u]) << 16u | static_cast<std::uint32_t>(data[at + 3u]) << 24u;
    };
    constexpr std::size_t kHeader = 32u;  // "DXBC", digest, version, size, part count
    if (data == nullptr || size < kHeader || data[0] != 'D' || data[1] != 'X' || data[2] != 'B' || data[3] != 'C') {
        return 0u;
    }
    const std::uint32_t whole = word(24u);
    const std::uint32_t parts = word(28u);
    if (whole != size || parts == 0u || parts > (size - kHeader) / 4u) {
        return 0u;
    }
    for (std::uint32_t p = 0; p < parts; ++p) {
        const std::uint32_t at = word(kHeader + 4u * p);
        if (at < kHeader + 4u * parts || at > size || size - at < 8u) {
            return 0u;
        }
        const std::uint32_t bytes = word(at + 4u);
        if (bytes > size - at - 8u) {
            return 0u;
        }
        if (data[at] == 'D' && data[at + 1u] == 'X' && data[at + 2u] == 'I' && data[at + 3u] == 'L') {
            if (bytes < 4u) {
                return 0u;
            }
            const std::uint32_t version = word(at + 8u);
            return ((version >> 4u) & 0xFu) * 10u + (version & 0xFu);
        }
    }
    return 0u;
}

}  // namespace galaxy::render::rt
