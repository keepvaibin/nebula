// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <cstdint>

namespace galaxy::render {

// How a texture's texels sit in memory, on the GPU as in its record (nebula_cooked_texture.h).
// R8: the value in every channel. Rg8: r = g = b = the first byte, a = the second. Bc1: 4x4 blocks of 8 bytes (a BC1
// record's). Astc4x4: 4x4 blocks of 16 bytes (an ASTC4 record's). Rgb565: 16 bits, red in the top 5 (a BC1 or ASTC record's
// texels on a GPU that does not sample its form, each colour the nearest 5/6/5-bit one: texture_blocks.h). R16: 16-bit
// unsigned single channel (10-bit HDR10 movie planes). Bc7: 4x4 blocks of 16 bytes (a BC7 record's; a GPU without BC7
// takes its texels as Rgba8, never 565).
enum class TexelFormat : std::uint8_t { Rgba8, R8, Rg8, Bc1, Astc4x4, Rgb565, R16, Bc7 };

// Whether a format is 4x4 blocks.
[[nodiscard]] constexpr bool texel_blocks(TexelFormat format) noexcept {
    return format == TexelFormat::Bc1 || format == TexelFormat::Astc4x4 || format == TexelFormat::Bc7;
}

// A level's rows as a copy takes them: how many, and the bytes of each.
[[nodiscard]] inline std::uint32_t texel_rows(TexelFormat format, std::uint32_t height) {
    return texel_blocks(format) ? (height + 3u) / 4u : height;
}
[[nodiscard]] inline std::uint32_t texel_row_bytes(TexelFormat format, std::uint32_t width) {
    switch (format) {
    case TexelFormat::R8: return width;
    case TexelFormat::Rg8:
    case TexelFormat::R16:
    case TexelFormat::Rgb565: return width * 2u;
    case TexelFormat::Bc1: return (width + 3u) / 4u * 8u;
    case TexelFormat::Astc4x4:
    case TexelFormat::Bc7: return (width + 3u) / 4u * 16u;
    default: return width * 4u;
    }
}

}  // namespace galaxy::render
