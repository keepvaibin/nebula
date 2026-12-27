// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The codecs of texture packs' and mods' pictures (picture_codecs.h): PNG through stb_image and stb_image_write, DDS block formats through
// bcdec (third_party/stb, third_party/bcdec; MIT or public domain), mods' WebP pictures through libwebp's decoder
// (third_party/libwebp, BSD-3-Clause), all to RGBA8 levels, or a DDS file's own blocks where the GPU samples them.

// One build of this file serves every renderer's program on Windows (galaxy_picture_codecs): a header that depends on the
// GPU API is refused in it on every system (gpu_api.h).
#if !defined(NEBULA_GPU_NONE)
#define NEBULA_GPU_NONE 1
#endif

#include "galaxy/render/picture_codecs.h"

#include "bc7_encode.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <new>
#include <stdexcept>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 16384
#include "../../../third_party/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "../../../third_party/stb/stb_image_write.h"
#define BCDEC_IMPLEMENTATION
#include "../../../third_party/bcdec/bcdec.h"
#include "src/webp/decode.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace galaxy::render {

namespace {

std::uint32_t read32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8u |
           static_cast<std::uint32_t>(p[2]) << 16u | static_cast<std::uint32_t>(p[3]) << 24u;
}

constexpr std::uint32_t fourcc(char a, char b, char c, char d) noexcept {
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(a)) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b)) << 8u) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(c)) << 16u) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(d)) << 24u);
}

// DXGI_FORMAT values of a DX10 header.
DdsFormat dds_dxgi(std::uint32_t dxgi) noexcept {
    switch (dxgi) {
    case 70: case 71: case 72: return DdsFormat::BC1;
    case 73: case 74: case 75: return DdsFormat::BC2;
    case 76: case 77: case 78: return DdsFormat::BC3;
    case 79: case 80: return DdsFormat::BC4;
    case 82: case 83: return DdsFormat::BC5;
    case 97: case 98: case 99: return DdsFormat::BC7;
    case 27: case 28: case 29: return DdsFormat::RGBA8;
    case 87: case 90: case 91: return DdsFormat::BGRA8;
    default: return DdsFormat::Unknown;
    }
}

// Bytes of one 4x4 block, 0 for uncompressed formats (4 bytes a pixel).
std::uint32_t dds_block_bytes(DdsFormat format) noexcept {
    switch (format) {
    case DdsFormat::BC1:
    case DdsFormat::BC4: return 8u;
    case DdsFormat::BC2:
    case DdsFormat::BC3:
    case DdsFormat::BC5:
    case DdsFormat::BC7: return 16u;
    default: return 0u;
    }
}

}  // namespace

bool parse_dds(std::span<const std::uint8_t> file, DdsLayout& out) noexcept {
    // "DDS " magic, DDS_HEADER (124 bytes): size, flags, height, width, pitch, depth, mip count, reserved[11], pixel
    // format (size, flags, fourCC, bit count, R/G/B/A masks), caps[4], reserved.
    if (file.size() < 128u || read32(file.data()) != fourcc('D', 'D', 'S', ' ') || read32(file.data() + 4u) != 124u) {
        return false;
    }
    const std::uint8_t* h = file.data() + 4u;
    const std::uint32_t height = read32(h + 8u);
    const std::uint32_t width = read32(h + 12u);
    const std::uint32_t depth = read32(h + 20u);
    std::uint32_t levels = read32(h + 24u);
    const std::uint8_t* pf = h + 72u;
    const std::uint32_t pf_flags = read32(pf + 4u);
    const std::uint32_t code = read32(pf + 8u);
    const std::uint32_t bits = read32(pf + 12u);
    const std::uint32_t r_mask = read32(pf + 16u);
    const std::uint32_t a_mask = read32(pf + 28u);
    constexpr std::uint32_t kFourCC = 0x4u;
    constexpr std::uint32_t kRgb = 0x40u;
    std::size_t offset = 128u;
    DdsFormat format = DdsFormat::Unknown;
    if ((pf_flags & kFourCC) != 0u) {
        if (code == fourcc('D', 'X', '1', '0')) {
            // DDS_HEADER_DXT10: dxgi format, dimension (3 = 2D), misc, array size, misc2.
            if (file.size() < 148u || read32(file.data() + 132u) != 3u || read32(file.data() + 140u) > 1u) return false;
            format = dds_dxgi(read32(file.data() + 128u));
            offset = 148u;
        } else if (code == fourcc('D', 'X', 'T', '1')) {
            format = DdsFormat::BC1;
        } else if (code == fourcc('D', 'X', 'T', '2') || code == fourcc('D', 'X', 'T', '3')) {
            format = DdsFormat::BC2;
        } else if (code == fourcc('D', 'X', 'T', '4') || code == fourcc('D', 'X', 'T', '5')) {
            format = DdsFormat::BC3;
        } else if (code == fourcc('A', 'T', 'I', '1') || code == fourcc('B', 'C', '4', 'U')) {
            format = DdsFormat::BC4;
        } else if (code == fourcc('A', 'T', 'I', '2') || code == fourcc('B', 'C', '5', 'U')) {
            format = DdsFormat::BC5;
        }
    } else if ((pf_flags & kRgb) != 0u && bits == 32u && a_mask == 0xFF000000u) {
        format = r_mask == 0x00FF0000u ? DdsFormat::BGRA8 : r_mask == 0x000000FFu ? DdsFormat::RGBA8 : DdsFormat::Unknown;
    }
    const std::uint32_t block = dds_block_bytes(format);
    if (format == DdsFormat::Unknown || width == 0u || height == 0u || width > 16384u || height > 16384u || depth > 1u) {
        return false;
    }
    levels = std::clamp<std::uint32_t>(levels, 1u, NEBULA_TEXTURE_MAX_LEVELS);
    levels = std::min(levels, static_cast<std::uint32_t>(std::bit_width(std::max(width, height))));
    out = DdsLayout{};
    out.format = format;
    out.width = width;
    out.height = height;
    std::size_t at = offset;
    std::uint32_t kept = 0;
    for (std::uint32_t level = 0; level < levels; ++level) {
        const std::uint32_t lw = std::max(1u, width >> level);
        const std::uint32_t lh = std::max(1u, height >> level);
        const std::uint32_t row_bytes = block != 0u ? ((lw + 3u) / 4u) * block : lw * 4u;
        const std::uint32_t rows = block != 0u ? (lh + 3u) / 4u : lh;
        const std::size_t bytes = static_cast<std::size_t>(row_bytes) * rows;
        if (at + bytes > file.size()) break;
        out.level_offset[level] = at;
        out.row_bytes[level] = row_bytes;
        out.rows[level] = rows;
        at += bytes;
        ++kept;
    }
    out.levels = kept;
    return kept != 0u;
}

namespace {

struct Rgba {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
};

bool read_file(const std::filesystem::path& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamoff size = in.tellg();
    // Below 2 GiB: the PNG decoder takes the length as an int.
    if (size <= 0 || size >= (std::streamoff{1} << 31)) return false;
    bytes.resize(static_cast<std::size_t>(size));
    in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(bytes.data()), size));
}

// A premultiplied-alpha 2x2 box of the level above, with fixed rounding. Both levels are RGBA8 bytes, read and written in
// place (no copy of either level).
void box_level(
    const std::uint8_t* source_bytes,
    std::uint32_t source_width,
    std::uint32_t source_height,
    std::uint8_t* dest_bytes,
    std::uint32_t dest_width,
    std::uint32_t dest_height) {
    const auto read = [source_bytes](std::size_t i) {
        const std::uint8_t* const p = source_bytes + i * 4u;
        return Rgba{p[0], p[1], p[2], p[3]};
    };
    const auto write = [dest_bytes](std::size_t i, const Rgba& pixel) {
        std::uint8_t* const p = dest_bytes + i * 4u;
        p[0] = pixel.r;
        p[1] = pixel.g;
        p[2] = pixel.b;
        p[3] = pixel.a;
    };
    for (std::uint32_t y = 0; y < dest_height; ++y) {
        for (std::uint32_t x = 0; x < dest_width; ++x) {
            const std::uint32_t src_x = x * 2u;
            const std::uint32_t src_y = y * 2u;
            if (src_x + 1u < source_width && src_y + 1u < source_height) {
                const std::size_t top = static_cast<std::size_t>(src_y) * source_width + src_x;
                const Rgba p0 = read(top);
                const Rgba p1 = read(top + 1u);
                const Rgba p2 = read(top + source_width);
                const Rgba p3 = read(top + source_width + 1u);
                if (((p0.a ^ p1.a) | (p0.a ^ p2.a) | (p0.a ^ p3.a)) == 0u) {
                    // Equal nonzero alpha cancels from (alpha * sum + 2 * alpha) / (4 * alpha).
                    // Fully transparent input keeps zero RGB.
                    Rgba pixel{};
                    if (p0.a != 0u) {
                        pixel = {
                            static_cast<std::uint8_t>((p0.r + p1.r + p2.r + p3.r + 2u) >> 2u),
                            static_cast<std::uint8_t>((p0.g + p1.g + p2.g + p3.g + 2u) >> 2u),
                            static_cast<std::uint8_t>((p0.b + p1.b + p2.b + p3.b + 2u) >> 2u),
                            p0.a};
                    }
                    write(static_cast<std::size_t>(y) * dest_width + x, pixel);
                    continue;
                }
            }
            std::uint32_t premul_r = 0;
            std::uint32_t premul_g = 0;
            std::uint32_t premul_b = 0;
            std::uint32_t a = 0;
            std::uint32_t count = 0;
            for (std::uint32_t dy = 0; dy < 2u; ++dy) {
                const std::uint32_t sample_y = src_y + dy;
                if (sample_y >= source_height) {
                    continue;
                }
                for (std::uint32_t dx = 0; dx < 2u; ++dx) {
                    const std::uint32_t sample_x = src_x + dx;
                    if (sample_x >= source_width) {
                        continue;
                    }
                    const Rgba px = read(static_cast<std::size_t>(sample_y) * source_width + sample_x);
                    premul_r += static_cast<std::uint32_t>(px.r) * px.a;
                    premul_g += static_cast<std::uint32_t>(px.g) * px.a;
                    premul_b += static_cast<std::uint32_t>(px.b) * px.a;
                    a += px.a;
                    ++count;
                }
            }
            if (count == 0u) {
                count = 1u;
            }
            const std::uint32_t avg_a = (a + count / 2u) / count;
            const std::uint32_t color_divisor = a == 0u ? count : a;
            write(static_cast<std::size_t>(y) * dest_width + x, Rgba{
                static_cast<std::uint8_t>(
                    (premul_r + color_divisor / 2u) / color_divisor),
                static_cast<std::uint8_t>(
                    (premul_g + color_divisor / 2u) / color_divisor),
                static_cast<std::uint8_t>(
                    (premul_b + color_divisor / 2u) / color_divisor),
                static_cast<std::uint8_t>(avg_a),
            });
        }
    }
}

// Levels below the given ones, each a box of the one above.
void generate_levels(DecodedTexturePixels& image) {
    const auto count = static_cast<std::uint32_t>(std::bit_width(std::max(image.width, image.height)));
    if (image.levels.empty()) {
        return;
    }
    for (std::uint32_t level = static_cast<std::uint32_t>(image.levels.size()); level < count; ++level) {
        const std::uint32_t aw = std::max(1u, image.width >> (level - 1u));
        const std::uint32_t ah = std::max(1u, image.height >> (level - 1u));
        const std::uint32_t lw = std::max(1u, image.width >> level);
        const std::uint32_t lh = std::max(1u, image.height >> level);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(lw) * lh * 4u);
        box_level(image.levels[level - 1u].data(), aw, ah, bytes.data(), lw, lh);
        image.levels.push_back(std::move(bytes));
    }
}

// The levels of a DDS file as the blocks they are, those a BC7 file lacks made below its last (bc7_encode.h): the same boxes
// as generate_levels'. False, and `out` as it was, for a file that has to be decoded.
bool decode_dds_level(DdsFormat format, const std::uint8_t* src, std::uint32_t width, std::uint32_t height,
                      std::vector<std::uint8_t>& out);
// A BC7 block's RGBA8 texels, rows `pitch` bytes apart. Nearly all of a picture's blocks are mode 6 (one line of colours, 16
// steps), which are made here, a channel in each 16 bits of a word; the others by bcdec.
void decode_bc7(const std::uint8_t* in, std::uint8_t* out, std::size_t pitch) {
    std::uint64_t word[2];
    std::memcpy(word, in, sizeof(word));
    if ((word[0] & 0x7Fu) != 0x40u) {
        bcdec_bc7(in, out, static_cast<int>(pitch));
        return;
    }
    static constexpr std::uint8_t kWeights[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    // Each end's channels are seven bits and one low bit for all four; the first texel's step is written without its top bit.
    const std::uint64_t low[2] = {word[0] >> 63u, word[1] & 1u};
    std::uint64_t ends[2] = {};
    for (unsigned c = 0; c < 4u; ++c) {
        for (unsigned e = 0; e < 2u; ++e) {
            ends[e] |= (((word[0] >> (7u + c * 14u + e * 7u)) & 0x7Fu) << 1u | low[e]) << (c * 16u);
        }
    }
    std::uint64_t steps = (word[1] & ~std::uint64_t{15u}) | ((word[1] >> 1u) & 7u);
    for (std::size_t y = 0; y < 4u; ++y) {
        for (std::size_t x = 0; x < 4u; ++x, steps >>= 4u) {
            const std::uint64_t weight = kWeights[steps & 15u];
            std::uint64_t v = ((ends[0] * (64u - weight) + ends[1] * weight + 0x0020002000200020ull) >> 6u) & 0x00FF00FF00FF00FFull;
            v |= v >> 8u;
            const auto texel = static_cast<std::uint32_t>((v & 0xFFFFu) | ((v >> 16u) & 0xFFFF0000u));
            std::memcpy(out + y * pitch + x * 4u, &texel, sizeof(texel));
        }
    }
}
bool keep_dds_blocks(const DdsLayout& layout, const std::uint8_t* file, BlockForms keep, DecodedTexturePixels& out) {
    const auto count = static_cast<std::uint32_t>(std::bit_width(std::max(layout.width, layout.height)));
    const bool bc7 = layout.format == DdsFormat::BC7 && keep.bc7;
    const bool bc1 = layout.format == DdsFormat::BC1 && keep.bc1 && layout.levels == count;
    if ((!bc7 && !bc1) || layout.width % 4u != 0u || layout.height % 4u != 0u) return false;
    out.format = bc7 ? TexelFormat::Bc7 : TexelFormat::Bc1;
    for (std::uint32_t level = 0; level < layout.levels; ++level) {
        const std::uint8_t* const blocks = file + layout.level_offset[level];
        out.levels.emplace_back(blocks, blocks + static_cast<std::size_t>(layout.row_bytes[level]) * layout.rows[level]);
    }
    if (layout.levels == count) return true;
    std::vector<std::uint8_t> above;
    (void)decode_dds_level(layout.format, out.levels.back().data(), out.level_width(layout.levels - 1u),
                           out.level_height(layout.levels - 1u), above);
    std::vector<std::uint8_t> texels;
    for (std::uint32_t level = layout.levels; level < count; ++level) {
        const std::uint32_t width = out.level_width(level), height = out.level_height(level);
        texels.resize(static_cast<std::size_t>(width) * height * 4u);
        box_level(above.data(), out.level_width(level - 1u), out.level_height(level - 1u), texels.data(), width, height);
        std::vector<std::uint8_t> blocks(static_cast<std::size_t>(out.row_bytes(level)) * out.rows(level));
        bc7::encode_level(texels.data(), width, height, blocks.data());
        out.levels.push_back(std::move(blocks));
        std::swap(above, texels);
    }
    return true;
}

// One DDS level as RGBA8.
bool decode_dds_level(DdsFormat format, const std::uint8_t* src, std::uint32_t width, std::uint32_t height,
                      std::vector<std::uint8_t>& out) {
    out.assign(static_cast<std::size_t>(width) * height * 4u, 0);
    if (format == DdsFormat::RGBA8 || format == DdsFormat::BGRA8) {
        for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
            const std::uint8_t* p = src + i * 4u;
            std::uint8_t* q = out.data() + i * 4u;
            q[0] = format == DdsFormat::BGRA8 ? p[2] : p[0];
            q[1] = p[1];
            q[2] = format == DdsFormat::BGRA8 ? p[0] : p[2];
            q[3] = p[3];
        }
        return true;
    }
    const std::uint32_t block_bytes =
        (format == DdsFormat::BC1 || format == DdsFormat::BC4) ? 8u : 16u;
    const std::uint32_t blocks_x = (width + 3u) / 4u;
    const std::uint32_t blocks_y = (height + 3u) / 4u;
    if (format == DdsFormat::BC7 && width % 4u == 0u && height % 4u == 0u) {
        const std::size_t pitch = static_cast<std::size_t>(width) * 4u;
        for (std::uint32_t by = 0; by < blocks_y; ++by) {
            for (std::uint32_t bx = 0; bx < blocks_x; ++bx, src += block_bytes) decode_bc7(src, out.data() + by * pitch * 4u + bx * 16u, pitch);
        }
        return true;
    }
    std::uint8_t block[4 * 4 * 4];
    std::uint8_t narrow[4 * 4 * 2];
    for (std::uint32_t by = 0; by < blocks_y; ++by) {
        for (std::uint32_t bx = 0; bx < blocks_x; ++bx) {
            const std::uint8_t* in = src + (static_cast<std::size_t>(by) * blocks_x + bx) * block_bytes;
            switch (format) {
            case DdsFormat::BC1: bcdec_bc1(in, block, 16); break;
            case DdsFormat::BC2: bcdec_bc2(in, block, 16); break;
            case DdsFormat::BC3: bcdec_bc3(in, block, 16); break;
            case DdsFormat::BC7: decode_bc7(in, block, 16u); break;
            case DdsFormat::BC4:
                // One channel: grey, opaque.
                bcdec_bc4(in, narrow, 4);
                for (int i = 0; i < 16; ++i) {
                    block[i * 4] = block[i * 4 + 1] = block[i * 4 + 2] = narrow[i];
                    block[i * 4 + 3] = 255;
                }
                break;
            case DdsFormat::BC5:
                // Two channels: red and green, opaque.
                bcdec_bc5(in, narrow, 8);
                for (int i = 0; i < 16; ++i) {
                    block[i * 4] = narrow[i * 2];
                    block[i * 4 + 1] = narrow[i * 2 + 1];
                    block[i * 4 + 2] = 0;
                    block[i * 4 + 3] = 255;
                }
                break;
            default:
                return false;
            }
            for (std::uint32_t y = 0; y < 4u && by * 4u + y < height; ++y) {
                const std::uint32_t columns = std::min(4u, width - bx * 4u);
                std::memcpy(out.data() + ((static_cast<std::size_t>(by) * 4u + y) * width + bx * 4u) * 4u,
                            block + y * 16u, columns * 4u);
            }
        }
    }
    return true;
}

}  // namespace

namespace {

// `picture_side`: 0 for a texture pack's file (a PNG or a DDS); else a mod's picture, a PNG, a JPEG or a still WebP at
// most that many texels a side, its size read from its header before anything is decoded.
bool load_image(const std::filesystem::path& file, bool dds, std::uint32_t picture_side, BlockForms keep,
                DecodedTexturePixels& out, std::string* error) {
    out = DecodedTexturePixels{};
    std::vector<std::uint8_t> bytes;
    if (!read_file(file, bytes)) {
        if (error != nullptr) *error = "cannot read the file";
        return false;
    }
    static constexpr std::uint8_t kPng[8] = {0x89u, 'P', 'N', 'G', '\r', '\n', 0x1Au, '\n'};
    const bool png = bytes.size() >= sizeof(kPng) && std::memcmp(bytes.data(), kPng, sizeof(kPng)) == 0;
    const bool jpeg = bytes.size() >= 3u && bytes[0] == 0xFFu && bytes[1] == 0xD8u && bytes[2] == 0xFFu;
    const bool webp = bytes.size() >= 12u && std::memcmp(bytes.data(), "RIFF", 4u) == 0 &&
                      std::memcmp(bytes.data() + 8u, "WEBP", 4u) == 0;
    if (!dds && !png && !((jpeg || webp) && picture_side != 0u)) {
        if (error != nullptr) *error = picture_side != 0u ? "not a PNG, JPEG or WebP" : "not a PNG";
        return false;
    }
    if (picture_side != 0u) {
        int width = 0;
        int height = 0;
        int channels = 0;
        const bool sized = webp ? WebPGetInfo(bytes.data(), bytes.size(), &width, &height) != 0
                                : stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height,
                                                        &channels) != 0;
        if (!sized || width <= 0 || height <= 0) {
            if (error != nullptr) *error = "cannot read the picture's size";
            return false;
        }
        if (static_cast<std::uint32_t>(width) > picture_side || static_cast<std::uint32_t>(height) > picture_side) {
            if (error != nullptr) *error = "larger than " + std::to_string(picture_side) + " a side";
            return false;
        }
    }
    if (dds) {
        DdsLayout layout{};
        if (!parse_dds(bytes, layout)) {
            if (error != nullptr) *error = "not a supported DDS";
            return false;
        }
        out.width = layout.width;
        out.height = layout.height;
        if (keep_dds_blocks(layout, bytes.data(), keep, out)) return true;
        for (std::uint32_t level = 0; level < layout.levels; ++level) {
            std::vector<std::uint8_t> pixels;
            if (!decode_dds_level(layout.format, bytes.data() + layout.level_offset[level],
                                  std::max(1u, layout.width >> level), std::max(1u, layout.height >> level), pixels)) {
                if (error != nullptr) *error = "cannot decode the DDS";
                return false;
            }
            out.levels.push_back(std::move(pixels));
        }
    } else if (webp) {
        // A still picture, lossy or lossless, with or without alpha; an animated one is refused (WebPDecode reads no
        // animation).
        int width = 0;
        int height = 0;
        std::uint8_t* const pixels = WebPDecodeRGBA(bytes.data(), bytes.size(), &width, &height);
        if (pixels == nullptr || width <= 0 || height <= 0) {
            if (error != nullptr) *error = "cannot decode the WebP";
            WebPFree(pixels);
            return false;
        }
        out.width = static_cast<std::uint32_t>(width);
        out.height = static_cast<std::uint32_t>(height);
        out.levels.emplace_back(pixels, pixels + static_cast<std::size_t>(width) * height * 4u);
        WebPFree(pixels);
    } else {
        int width = 0;
        int height = 0;
        int channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height,
                                                &channels, 4);
        if (pixels == nullptr || width <= 0 || height <= 0) {
            if (error != nullptr) *error = stbi_failure_reason() != nullptr ? stbi_failure_reason() : "not a PNG";
            stbi_image_free(pixels);
            return false;
        }
        out.width = static_cast<std::uint32_t>(width);
        out.height = static_cast<std::uint32_t>(height);
        out.levels.emplace_back(pixels, pixels + static_cast<std::size_t>(width) * height * 4u);
        stbi_image_free(pixels);
    }
    // The file's bytes go before the levels are made: a large DDS no longer sits beside its decoded chain.
    bytes = {};
    generate_levels(out);
    return true;
}

}  // namespace

// A file too large for the memory left (a 16384 x 16384 picture and its levels are over a gigabyte) is skipped like a bad
// one: the loader threads must not die of it.
bool load_texture_pack_image(const std::filesystem::path& file, bool dds, DecodedTexturePixels& out, std::string* error,
                             BlockForms keep) {
    try {
        return load_image(file, dds, 0u, keep, out, error);
    } catch (const std::bad_alloc&) {
    } catch (const std::length_error&) {
    }
    out = DecodedTexturePixels{};
    if (error != nullptr) *error = "not enough memory for the picture";
    return false;
}

bool load_mod_picture(const std::filesystem::path& file, std::uint32_t side_most, DecodedTexturePixels& out, std::string* error) {
    try {
        return load_image(file, false, side_most == 0u ? 1u : side_most, {}, out, error);
    } catch (const std::bad_alloc&) {
    } catch (const std::length_error&) {
    }
    out = DecodedTexturePixels{};
    if (error != nullptr) *error = "not enough memory for the picture";
    return false;
}

bool write_png(const std::filesystem::path& file, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const auto sink = [](void* context, void* data, int size) {
        static_cast<std::ofstream*>(context)->write(static_cast<const char*>(data), size);
    };
    const int written = stbi_write_png_to_func(sink, &out, static_cast<int>(width), static_cast<int>(height), 4, rgba,
                                               static_cast<int>(width * 4u));
    out.close();
    return written != 0 && static_cast<bool>(out);
}

}  // namespace galaxy::render
