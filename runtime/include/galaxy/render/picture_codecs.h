// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The pictures of texture packs and mods as texels (texture_pack_codecs.cpp): PNG, DDS, and for a mod's own pictures JPEG
// and WebP. One build of the decoder is linked into the programs of every renderer (galaxy_picture_codecs), so nothing
// here depends on a GPU API: what the renderer adds to a picture is TexturePackPixels' (texture_pack.h).

#include "galaxy/render/texel_format.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <nebula_cooked_texture.h>
#include <span>
#include <string>
#include <vector>

namespace galaxy::render {

// A DDS file's layout: levels are contiguous after the header(s).
enum class DdsFormat : std::uint8_t { Unknown, BC1, BC2, BC3, BC4, BC5, BC7, RGBA8, BGRA8 };
struct DdsLayout {
    DdsFormat format = DdsFormat::Unknown;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t levels = 0;
    std::array<std::size_t, NEBULA_TEXTURE_MAX_LEVELS> level_offset{};
    std::array<std::uint32_t, NEBULA_TEXTURE_MAX_LEVELS> row_bytes{};  // bytes of one row of blocks (or pixels)
    std::array<std::uint32_t, NEBULA_TEXTURE_MAX_LEVELS> rows{};       // rows of blocks (or pixels)
};
// BC1-BC5 and BC7 (DXT1/DXT3/DXT5/ATI1/ATI2/BC4U/BC5U or a DX10 header; sRGB forms as UNORM), DX10 R8G8B8A8 and
// B8G8R8A8, DX9 A8R8G8B8 and A8B8G8R8. False for anything else or a truncated file.
[[nodiscard]] bool parse_dds(std::span<const std::uint8_t> file, DdsLayout& out) noexcept;

// An image as levels, the largest first, all of one format: each level's rows (of texels, or of 4x4 blocks) from the top,
// tightly packed.
struct DecodedTexturePixels {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    TexelFormat format = TexelFormat::Rgba8;
    std::vector<std::vector<std::uint8_t>> levels;

    [[nodiscard]] std::uint32_t level_width(std::size_t level) const noexcept { return side(width, level); }
    [[nodiscard]] std::uint32_t level_height(std::size_t level) const noexcept { return side(height, level); }
    // A level's rows as a copy takes them, and the bytes of each.
    [[nodiscard]] std::uint32_t rows(std::size_t level) const { return texel_rows(format, level_height(level)); }
    [[nodiscard]] std::uint32_t row_bytes(std::size_t level) const { return texel_row_bytes(format, level_width(level)); }

private:
    [[nodiscard]] static std::uint32_t side(std::uint32_t first, std::size_t level) noexcept {
        return level < 32u ? std::max<std::uint32_t>(1u, first >> level) : 1u;
    }
};

// The block formats a GPU samples itself.
struct BlockForms {
    bool bc1 = false;
    bool bc7 = false;
};

// A PNG (stb_image) or a DDS (its levels decoded) as RGBA8 levels, the ones it lacks made from the one above. A BC7 or BC1
// DDS whose format `keep` has stays as its blocks are, byte for byte; the levels a BC7 one lacks are made from its last and
// written as BC7. RGBA8 all the same: a side that is no multiple of 4 (Direct3D makes no block texture of it), and a BC1 one
// without all its levels. False when the file is unreadable or not a supported image.
[[nodiscard]] bool load_texture_pack_image(const std::filesystem::path& file, bool dds, DecodedTexturePixels& out,
                                           std::string* error, BlockForms keep = {});
// A mod's picture (its icon, banner or screenshots, as luma.json names them): a PNG, a JPEG or a WebP, as RGBA8 levels.
// Refused, before it is decoded, when its header gives a side over `side_most`.
[[nodiscard]] bool load_mod_picture(const std::filesystem::path& file, std::uint32_t side_most, DecodedTexturePixels& out,
                                    std::string* error);
// RGBA8 rows (tightly packed) as a PNG file (stb_image_write); false when it could not be written.
bool write_png(const std::filesystem::path& file, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba);

}  // namespace galaxy::render
