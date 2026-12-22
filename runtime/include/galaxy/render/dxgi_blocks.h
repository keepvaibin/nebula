// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The block formats of Direct3D's textures: four by four texels in one block. Direct3D counts a level's copy in whole
// blocks, also where the level is smaller than one (ID3D12Device::GetCopyableFootprints).
#pragma once

#include <dxgiformat.h>

#include <cstdint>

namespace galaxy::render {

// The bytes of one block; 0: no block format.
[[nodiscard]] constexpr std::uint32_t dxgi_block_bytes(DXGI_FORMAT format) noexcept {
    return format == DXGI_FORMAT_BC1_UNORM ? 8u : format == DXGI_FORMAT_BC7_UNORM ? 16u : 0u;
}

// A level's width or height as its copy counts it.
[[nodiscard]] constexpr std::uint32_t dxgi_copy_texels(DXGI_FORMAT format, std::uint32_t texels) noexcept {
    return dxgi_block_bytes(format) != 0u ? (texels + 3u) & ~3u : texels;
}

// The rows of `height` texels in memory: texel rows, or rows of blocks.
[[nodiscard]] constexpr std::uint32_t dxgi_copy_rows(DXGI_FORMAT format, std::uint32_t height) noexcept {
    return dxgi_block_bytes(format) != 0u ? (height + 3u) / 4u : height;
}

}  // namespace galaxy::render
