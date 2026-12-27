#include "galaxy/texture_categories.h"
#include "galaxy/test_wait.h"
#include "galaxy/test_temp.h"
// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Texture packs: hashes, names, DDS layouts and decodes, PNG round trips, the index, loads, the budget and dumps, and
// the texture cache swapping a replacement in on a WARP device.

#include "galaxy/windows_api.h"

#include "galaxy/render/texture_blocks.h"
#include "galaxy/render/render_core.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/render/texture_pack.h"
#include "nebula_cooked_texture.h"
#include "../pack_layouts_test.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace galaxy::render;

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

using galaxy::textures::Category;
using galaxy::textures::name_hash;

// The game's names these tests use (the store's names table).
void set_names() {
    const auto row = [](const char* name, Category category) {
        galaxy::textures::TextureName out;
        out.name = name;
        out.hash = name_hash(name);
        out.category = category;
        return out;
    };
    galaxy::textures::set_index_for_tests({row("Model/Body", Category::Planets), row("IconCmpr", Category::Icons),
                                           row("ModTex", Category::Objects), row("Coin", Category::Items),
                                           row("Shared", Category::Hud), row("OnlyA", Category::Hud),
                                           row("CacheTex", Category::Objects), row("Mario/Body", Category::MarioLuigi),
                                           row("Misc/Thing", Category::Other), row("LoadTex0", Category::Objects),
                                           row("LoadTex1", Category::Objects), row("LoadTex2", Category::Objects),
                                           row("LoadTex3", Category::Objects), row("LoadTex4", Category::Objects),
                                           row("LoadTex5", Category::Objects), row("LoadTex6", Category::Objects),
                                           row("Model/Grass_mip3", Category::Planets), row("Beside", Category::Hud)});
}

void put32(std::vector<std::uint8_t>& v, std::size_t at, std::uint32_t value) { std::memcpy(v.data() + at, &value, 4u); }

std::vector<std::uint8_t> dds_header(std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                                     std::uint32_t fourcc, std::uint32_t dxgi, std::uint32_t r_mask = 0u) {
    std::vector<std::uint8_t> file(dxgi != 0u ? 148u : 128u, 0u);
    std::memcpy(file.data(), "DDS ", 4u);
    put32(file, 4u, 124u);
    put32(file, 12u, height);
    put32(file, 16u, width);
    put32(file, 28u, levels);
    put32(file, 76u, 32u);
    if (fourcc != 0u) {
        put32(file, 80u, 0x4u);
        put32(file, 84u, fourcc);
    } else {
        put32(file, 80u, 0x41u);
        put32(file, 88u, 32u);
        put32(file, 92u, r_mask);
        put32(file, 104u, 0xFF000000u);
    }
    if (dxgi != 0u) {
        put32(file, 128u, dxgi);
        put32(file, 132u, 3u);
        put32(file, 140u, 1u);
    }
    return file;
}

constexpr std::uint32_t fourcc(const char* code) {
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(code[0])) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(code[1])) << 8u) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(code[2])) << 16u) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(code[3])) << 24u);
}

void write_file(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void test_dds(const std::filesystem::path& root) {
    // BC7 64x64, 7 levels: 64*64 + 32*32 + 16*16 + 8*8 + 4*4 + 4*4 + 4*4 bytes (16 per 4x4 block).
    std::vector<std::uint8_t> bc7 = dds_header(64u, 64u, 7u, fourcc("DX10"), DXGI_FORMAT_BC7_UNORM_SRGB);
    bc7.resize(bc7.size() + 4096u + 1024u + 256u + 64u + 16u + 16u + 16u);
    DdsLayout layout{};
    expect(parse_dds(bc7, layout), "BC7 DX10 header parses");
    expect(layout.format == DdsFormat::BC7 && layout.levels == 7u && layout.width == 64u,
           "BC7 sRGB loads as BC7 with 7 levels");
    expect(layout.level_offset[0] == 148u && layout.level_offset[1] == 148u + 4096u && layout.rows[0] == 16u &&
               layout.row_bytes[0] == 256u && layout.row_bytes[6] == 16u,
           "BC7 level layout");
    // DXT1 truncated after its first level: one level kept.
    std::vector<std::uint8_t> dxt1 = dds_header(32u, 32u, 6u, fourcc("DXT1"), 0u);
    dxt1.resize(dxt1.size() + 512u + 10u);
    expect(parse_dds(dxt1, layout) && layout.format == DdsFormat::BC1 && layout.levels == 1u,
           "DXT1 keeps the levels the file holds");
    // DX9 A8R8G8B8 is BGRA in memory.
    std::vector<std::uint8_t> argb = dds_header(4u, 4u, 1u, 0u, 0u, 0x00FF0000u);
    argb.resize(argb.size() + 64u);
    expect(parse_dds(argb, layout) && layout.format == DdsFormat::BGRA8 && layout.row_bytes[0] == 16u,
           "A8R8G8B8 loads as BGRA8");
    std::vector<std::uint8_t> r5g6b5 = dds_header(4u, 4u, 1u, 0u, 0u, 0xF800u);
    r5g6b5.resize(r5g6b5.size() + 64u);
    expect(!parse_dds(r5g6b5, layout), "16-bit DDS is not supported");
    expect(!parse_dds(std::vector<std::uint8_t>(100u, 0u), layout), "short file rejected");

    // A BC1 block: colour0 white, colour1 black, every texel index 1 (black) -> opaque black.
    std::vector<std::uint8_t> bc1 = dds_header(8u, 8u, 1u, fourcc("DXT1"), 0u);
    for (int block = 0; block < 4; ++block) {
        const std::uint8_t bytes[8] = {0xFF, 0xFF, 0x00, 0x00, 0x55, 0x55, 0x55, 0x55};
        bc1.insert(bc1.end(), bytes, bytes + 8);
    }
    write_file(root / "bc1.dds", bc1);
    TexturePackPixels pixels;
    expect(load_texture_pack_image(root / "bc1.dds", true, pixels, nullptr) && pixels.width == 8u &&
               pixels.levels.size() == 4u && pixels.levels[0].size() == 256u && pixels.levels[0][0] == 0u &&
               pixels.levels[0][3] == 255u && pixels.levels[3].size() == 4u,
           "BC1 decodes to RGBA8 and its missing levels are generated");
    // BGRA8: blue and red swap to RGBA.
    std::vector<std::uint8_t> bgra = dds_header(2u, 1u, 1u, 0u, 0u, 0x00FF0000u);
    const std::uint8_t texels[8] = {10, 20, 30, 40, 50, 60, 70, 80};
    bgra.insert(bgra.end(), texels, texels + 8);
    write_file(root / "bgra.dds", bgra);
    expect(load_texture_pack_image(root / "bgra.dds", true, pixels, nullptr) && pixels.levels.size() == 2u &&
               pixels.levels[0][0] == 30u && pixels.levels[0][2] == 10u && pixels.levels[0][3] == 40u,
           "BGRA8 DDS loads as RGBA8");
}

void test_png(const std::filesystem::path& root) {
    std::vector<std::uint8_t> rgba(6u * 5u * 4u);
    for (std::size_t i = 0; i < rgba.size(); ++i) rgba[i] = static_cast<std::uint8_t>(i * 13u + 1u);
    expect(write_png(root / "round.png", 6u, 5u, rgba.data()), "PNG written");
    TexturePackPixels pixels;
    std::string error;
    expect(load_texture_pack_image(root / "round.png", false, pixels, &error) && pixels.width == 6u &&
               pixels.height == 5u && pixels.levels.size() == 3u && pixels.levels[0] == rgba &&
               pixels.levels[1].size() == 3u * 2u * 4u && pixels.levels[2].size() == 4u,
           "PNG round trip, levels down to 1x1");
    // Generated levels, exact: an opaque box (rounded mean), a mixed-alpha box (alpha-weighted colour), then a 2x1 to 1x1 edge.
    const std::vector<std::uint8_t> boxes{10, 20, 30, 255, 14, 24, 34, 255, 255, 0, 0, 128, 0, 255, 0, 0,
                                          12, 22, 32, 255, 16, 26, 36, 255, 0, 0, 255, 64, 0, 0, 0, 0};
    expect(write_png(root / "boxes.png", 4u, 2u, boxes.data()), "PNG written");
    expect(load_texture_pack_image(root / "boxes.png", false, pixels, &error) && pixels.levels.size() == 3u &&
               pixels.levels[1] == std::vector<std::uint8_t>{13, 23, 33, 255, 170, 0, 85, 48} &&
               pixels.levels[2] == std::vector<std::uint8_t>{38, 19, 41, 152},
           "generated levels box the level above exactly");
    { std::ofstream out(root / "bad.png"); out << "not a png"; }
    expect(!load_texture_pack_image(root / "bad.png", false, pixels, &error) && !error.empty(),
           "a broken PNG is refused with a reason");

    // A mod's pictures: PNG or JPEG (16 x 8, all (200, 100, 50), quality 95), each side checked before decoding. A
    // texture pack's file stays a PNG or a DDS: the same JPEG is refused there.
    static constexpr std::uint8_t kJpeg[] = {
        0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
        0x00, 0x01, 0x00, 0x00, 0xFF, 0xDB, 0x00, 0x43, 0x00, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x02,
        0x01, 0x01, 0x01, 0x02, 0x02, 0x02, 0x02, 0x02, 0x04, 0x03, 0x02, 0x02, 0x02, 0x02, 0x05, 0x04,
        0x04, 0x03, 0x04, 0x06, 0x05, 0x06, 0x06, 0x06, 0x05, 0x06, 0x06, 0x06, 0x07, 0x09, 0x08, 0x06,
        0x07, 0x09, 0x07, 0x06, 0x06, 0x08, 0x0B, 0x08, 0x09, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x06, 0x08,
        0x0B, 0x0C, 0x0B, 0x0A, 0x0C, 0x09, 0x0A, 0x0A, 0x0A, 0xFF, 0xDB, 0x00, 0x43, 0x01, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x05, 0x03, 0x03, 0x05, 0x0A, 0x07, 0x06, 0x07, 0x0A, 0x0A, 0x0A, 0x0A,
        0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A,
        0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A,
        0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0xFF, 0xC0,
        0x00, 0x11, 0x08, 0x00, 0x08, 0x00, 0x10, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11,
        0x01, 0xFF, 0xC4, 0x00, 0x1F, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
        0x0A, 0x0B, 0xFF, 0xC4, 0x00, 0xB5, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05,
        0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7D, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
        0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23,
        0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17,
        0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A,
        0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A,
        0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A,
        0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
        0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7,
        0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5,
        0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1,
        0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFF, 0xC4, 0x00, 0x1F, 0x01, 0x00, 0x03,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
        0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0xFF, 0xC4, 0x00, 0xB5, 0x11, 0x00,
        0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00,
        0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13,
        0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0, 0x15,
        0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26, 0x27,
        0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
        0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
        0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88,
        0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6,
        0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4,
        0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2,
        0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9,
        0xFA, 0xFF, 0xDA, 0x00, 0x0C, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3F, 0x00, 0xCF,
        0xA2, 0x8A, 0x2B, 0xF9, 0x5C, 0xFE, 0xD8, 0x3F, 0xFF, 0xD9,
    };
    {
        std::ofstream out(root / "shot.jpg", std::ios::binary);
        out.write(reinterpret_cast<const char*>(kJpeg), sizeof(kJpeg));
    }
    const auto close_to = [](std::uint8_t a, int b) { return a >= b - 3 && a <= b + 3; };
    expect(load_mod_picture(root / "shot.jpg", 1024u, pixels, &error) && pixels.width == 16u && pixels.height == 8u &&
               close_to(pixels.levels[0][(3u * 16u + 5u) * 4u], 200) && close_to(pixels.levels[0][(3u * 16u + 5u) * 4u + 1u], 100) &&
               close_to(pixels.levels[0][(3u * 16u + 5u) * 4u + 2u], 50) && pixels.levels[0][(3u * 16u + 5u) * 4u + 3u] == 255u,
           "a JPEG picture is read, its colours as made");
    expect(!load_texture_pack_image(root / "shot.jpg", false, pixels, &error) && error == "not a PNG",
           "a texture pack's file is no JPEG");
    expect(!load_mod_picture(root / "shot.jpg", 15u, pixels, &error) && error == "larger than 15 a side",
           "a picture over the side is refused from its header");
    expect(load_mod_picture(root / "round.png", 6u, pixels, &error) && pixels.width == 6u && pixels.levels.size() == 3u,
           "a PNG picture at the side is read");
    expect(!load_mod_picture(root / "bad.png", 1024u, pixels, &error) && error == "not a PNG, JPEG or WebP",
           "a picture that is none of them is refused");

    // WebP pictures (made with libwebp through Pillow 12.2): a lossless 16 x 8 (RGBA, its texel 5,3 = 200,100,50,255,
    // texel 0,0 clear, texel 1,0 = 40,80,120,128), a lossy 24 x 12 of 200,100,50, a lossy 16 x 16 of 200,100,50 at
    // alpha 128 with the left half of its last row clear (its alpha kept lossless), and an animated 8 x 8 of two frames.
    static constexpr std::uint8_t kWebpLossless[] = {
        0x52, 0x49, 0x46, 0x46, 0x42, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4C,
        0x36, 0x00, 0x00, 0x00, 0x2F, 0x0F, 0xC0, 0x01, 0x10, 0x1F, 0x20, 0x10, 0x20, 0x44, 0x08, 0xF3,
        0xDF, 0x20, 0x48, 0x48, 0x40, 0xC8, 0x56, 0x5A, 0x6A, 0x9B, 0x90, 0x80, 0x4C, 0x19, 0x21, 0x9B,
        0x43, 0x40, 0x50, 0x74, 0xDD, 0x72, 0x01, 0xD0, 0x6E, 0xDD, 0x41, 0x41, 0xDB, 0x36, 0x2C, 0x46,
        0xE9, 0xEE, 0x46, 0xF4, 0x3F, 0x1E, 0x00, 0x06, 0x00, 0x00,
    };
    static constexpr std::uint8_t kWebpLossy[] = {
        0x52, 0x49, 0x46, 0x46, 0x42, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x20,
        0x36, 0x00, 0x00, 0x00, 0x30, 0x02, 0x00, 0x9D, 0x01, 0x2A, 0x18, 0x00, 0x0C, 0x00, 0x00, 0x00,
        0x00, 0x25, 0x00, 0x3B, 0x00, 0x7E, 0x00, 0x7E, 0x80, 0x7F, 0x00, 0x02, 0x11, 0x80, 0x00, 0xFE,
        0xED, 0xCE, 0xDF, 0xFF, 0xFE, 0x48, 0x3D, 0x79, 0x3C, 0xFC, 0xFF, 0xC9, 0x08, 0xFF, 0xFF, 0xF6,
        0xA4, 0xFD, 0x79, 0x83, 0x95, 0xFF, 0xDA, 0x64, 0x00, 0x00,
    };
    static constexpr std::uint8_t kWebpLossyAlpha[] = {
        0x52, 0x49, 0x46, 0x46, 0x6E, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x58,
        0x0A, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x0F, 0x00, 0x00, 0x0F, 0x00, 0x00, 0x41, 0x4C,
        0x50, 0x48, 0x12, 0x00, 0x00, 0x00, 0x01, 0x0F, 0x30, 0x80, 0x11, 0x11, 0x42, 0x2C, 0x98, 0xE4,
        0x2F, 0xBD, 0x3B, 0x83, 0x88, 0xFE, 0xA7, 0x19, 0x56, 0x50, 0x38, 0x20, 0x36, 0x00, 0x00, 0x00,
        0x50, 0x02, 0x00, 0x9D, 0x01, 0x2A, 0x10, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x25, 0xA0, 0x02,
        0x74, 0xBA, 0x01, 0xF8, 0x01, 0xFA, 0x01, 0xFC, 0x00, 0x07, 0x90, 0x00, 0xFE, 0xED, 0xCE, 0xDF,
        0xFF, 0x92, 0x0F, 0x5E, 0x4F, 0x3F, 0x3F, 0xF2, 0x42, 0x3F, 0xFE, 0xD4, 0x9F, 0xAF, 0x30, 0x72,
        0xBF, 0xFB, 0x4C, 0x80, 0x00, 0x00,
    };
    static constexpr std::uint8_t kWebpAnimated[] = {
        0x52, 0x49, 0x46, 0x46, 0x84, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x58,
        0x0A, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x07, 0x00, 0x00, 0x41, 0x4E,
        0x49, 0x4D, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x4E, 0x4D, 0x46,
        0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x07, 0x00, 0x00,
        0x64, 0x00, 0x00, 0x02, 0x56, 0x50, 0x38, 0x4C, 0x0F, 0x00, 0x00, 0x00, 0x2F, 0x07, 0xC0, 0x01,
        0x00, 0x07, 0x10, 0xFD, 0x8F, 0xFE, 0x07, 0x22, 0xA2, 0xFF, 0x01, 0x00, 0x41, 0x4E, 0x4D, 0x46,
        0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x07, 0x00, 0x00,
        0x64, 0x00, 0x00, 0x00, 0x56, 0x50, 0x38, 0x4C, 0x0F, 0x00, 0x00, 0x00, 0x2F, 0x07, 0xC0, 0x01,
        0x00, 0x07, 0x10, 0xD1, 0xFF, 0xFE, 0x07, 0x22, 0xA2, 0xFF, 0x01, 0x00,
    };
    write_file(root / "lossless.webp", {std::begin(kWebpLossless), std::end(kWebpLossless)});
    write_file(root / "lossy.webp", {std::begin(kWebpLossy), std::end(kWebpLossy)});
    write_file(root / "alpha.webp", {std::begin(kWebpLossyAlpha), std::end(kWebpLossyAlpha)});
    write_file(root / "moving.webp", {std::begin(kWebpAnimated), std::end(kWebpAnimated)});
    const auto texel = [&pixels](std::uint32_t x, std::uint32_t y, std::uint32_t c) {
        return pixels.levels[0][(std::size_t{y} * pixels.width + x) * 4u + c];
    };
    expect(load_mod_picture(root / "lossless.webp", 1024u, pixels, &error) && pixels.width == 16u &&
               pixels.height == 8u && pixels.levels.size() == 5u && texel(5u, 3u, 0u) == 200u &&
               texel(5u, 3u, 1u) == 100u && texel(5u, 3u, 2u) == 50u && texel(5u, 3u, 3u) == 255u &&
               texel(0u, 0u, 3u) == 0u && texel(1u, 0u, 0u) == 40u && texel(1u, 0u, 1u) == 80u &&
               texel(1u, 0u, 2u) == 120u && texel(1u, 0u, 3u) == 128u && texel(9u, 6u, 2u) == 30u,
           "a lossless WebP picture is read texel for texel, its alpha kept");
    const auto roughly = [](std::uint8_t a, int b) { return a >= b - 6 && a <= b + 6; };
    expect(load_mod_picture(root / "lossy.webp", 1024u, pixels, &error) && pixels.width == 24u &&
               pixels.height == 12u && roughly(texel(11u, 5u, 0u), 200) && roughly(texel(11u, 5u, 1u), 100) &&
               roughly(texel(11u, 5u, 2u), 50) && texel(11u, 5u, 3u) == 255u,
           "a lossy WebP picture is read, its colours as made");
    expect(load_mod_picture(root / "alpha.webp", 1024u, pixels, &error) && pixels.width == 16u &&
               pixels.height == 16u && roughly(texel(4u, 4u, 0u), 200) && texel(4u, 4u, 3u) == 128u &&
               texel(3u, 15u, 3u) == 0u && texel(12u, 15u, 3u) == 128u,
           "a lossy WebP picture with alpha is read, its alpha kept");
    expect(!load_mod_picture(root / "lossless.webp", 15u, pixels, &error) && error == "larger than 15 a side",
           "a WebP over the side is refused from its header");
    expect(!load_mod_picture(root / "moving.webp", 1024u, pixels, &error) && error == "cannot decode the WebP",
           "an animated WebP is refused");
    std::vector<std::uint8_t> cut(std::begin(kWebpLossy), std::end(kWebpLossy) - 20);
    write_file(root / "cut.webp", cut);
    expect(!load_mod_picture(root / "cut.webp", 1024u, pixels, &error) && !error.empty(),
           "a cut WebP is refused");
    expect(!load_texture_pack_image(root / "lossless.webp", false, pixels, &error) && error == "not a PNG",
           "a texture pack's file is no WebP");
}

// The pictures the mod check reads (crates/nebula-import cook/pack_texture.rs), each taken or refused by the pack
// reader as answers.tsv says, so the check says what this reader does.
void test_pack_pictures() {
    const std::filesystem::path folder = NEBULA_PACK_PICTURES;
    std::ifstream answers(folder / "answers.tsv");
    std::string line;
    std::getline(answers, line);
    int count = 0;
    while (std::getline(answers, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const std::string file = line.substr(0, tab);
        const bool taken = line.substr(tab + 1u) == "1";
        const bool dds = file.size() > 4u && file.substr(file.size() - 4u) == ".dds";
        TexturePackPixels pixels;
        std::string error;
        const bool loaded = load_texture_pack_image(folder / file, dds, pixels, &error);
        if (loaded != taken) std::cerr << "pack picture " << file << ": " << (loaded ? "taken" : error) << '\n';
        expect(loaded == taken, "a pack picture is taken or refused as the mod check says");
        ++count;
    }
    expect(count == 23, "every pack picture is read");
}

void test_sampler_shift() {
    TextureSampler mode{};
    mode.mag_linear = mode.min_linear = true;
    auto key = make_sampler_key(mode, 9u, 2.0f);
    expect(key.max_lod == 2.0f && key.min_lod == 0.0f && ((key.filter >> 5u) & 7u) == 6u,
           "mip-less texture replacement samples down to its source size");
    mode.mip = 2; mode.min_lod = 0.5f; mode.max_lod = 3.0f;
    key = make_sampler_key(mode, 9u, 2.0f);
    expect(key.min_lod == 2.5f && key.max_lod == 5.0f, "authored LOD range follows the replacement scale");
    mode.min_lod = 0.0f;
    key = make_sampler_key(mode, 9u, 2.0f);
    expect(key.min_lod == 0.0f, "close-up replacement base level remains visible");
    // The frame's lines over the authored lines are the programs' (sampler_frame_bias lines), not the key's: the key
    // holds the replacement's own shift only.
    key = make_sampler_key(mode, 11u, 3.0f, true);
    expect(key.lod_bias == -3.0f && key.max_lod == 10.0f && ((key.filter >> 5u) & 7u) == 7u,
           "arbitrary replacement levels pair by authored index across the full chain");
    expect((key.filter & kSamplerAuthoredLevels) != 0u && sampler_frame_bias(mode, true, false) == SamplerFrameBias::lines,
           "arbitrary replacement levels take the lines' bias, not the scene's, and are marked drawn by hand");
}

// Levels drawn by hand: found by their mean colour and coverage, and sampled as the game sampled them.
void test_authored_levels() {
    // A 16x16 RGBA8 chain of three levels (16, 8, 4) from a fill per level.
    const auto chain = [](const std::vector<RGBA8>& fills) {
        std::vector<std::uint8_t> texels;
        for (std::uint32_t l = 0; l < fills.size(); ++l) {
            const std::uint32_t side = 16u >> l;
            for (std::uint32_t i = 0; i < side * side; ++i) {
                // A checker in the first level whose smaller copies are its mean.
                RGBA8 c = fills[l];
                if (l == 0u && ((i % side) + i / side) % 2u == 1u) {
                    c = RGBA8{static_cast<std::uint8_t>(c.r + 20u), static_cast<std::uint8_t>(c.g + 20u),
                              static_cast<std::uint8_t>(c.b + 20u), c.a};
                } else if (l == 0u) {
                    c = RGBA8{static_cast<std::uint8_t>(c.r - 20u), static_cast<std::uint8_t>(c.g - 20u),
                              static_cast<std::uint8_t>(c.b - 20u), c.a};
                }
                texels.insert(texels.end(), {c.r, c.g, c.b, c.a});
            }
        }
        return texels;
    };
    const RGBA8 sand{200, 180, 120, 255};
    auto texels = chain({sand, sand, sand});
    expect(!detail::authored_levels(NEBULA_TEXTURE_RGBA8, texels.data(), 16u, 16u, 3u),
           "smaller copies of the first level are not drawn by hand");
    texels = chain({sand, sand, RGBA8{60, 140, 200, 255}});
    expect(detail::authored_levels(NEBULA_TEXTURE_RGBA8, texels.data(), 16u, 16u, 3u),
           "a level tinted for the distance is drawn by hand");
    texels = chain({sand, RGBA8{200, 180, 120, 120}, RGBA8{200, 180, 120, 40}});
    expect(detail::authored_levels(NEBULA_TEXTURE_RGBA8, texels.data(), 16u, 16u, 3u),
           "levels fading out for the distance are drawn by hand");
    // An 8x8 first level of 2x2 tiles from `tile` and a 4x4 second level of `second`.
    const auto tiles = [](const RGBA8 (&tile)[4], RGBA8 second) {
        std::vector<std::uint8_t> out;
        for (std::uint32_t i = 0; i < 64u; ++i) {
            const RGBA8 c = tile[(i / 8u % 2u) * 2u + i % 2u];
            out.insert(out.end(), {c.r, c.g, c.b, c.a});
        }
        for (std::uint32_t i = 0; i < 16u; ++i) {
            out.insert(out.end(), {second.r, second.g, second.b, second.a});
        }
        return out;
    };
    const RGBA8 black{0, 0, 0, 255}, white{255, 255, 255, 255}, red{255, 0, 0, 255}, clear{255, 255, 255, 0};
    texels = tiles({black, white, white, black}, RGBA8{188, 188, 188, 255});
    expect(!detail::authored_levels(NEBULA_TEXTURE_RGBA8, texels.data(), 8u, 8u, 2u),
           "a copy made in linear light (half black, half white: 188) is not drawn by hand");
    texels = tiles({black, white, white, black}, RGBA8{40, 40, 40, 255});
    expect(detail::authored_levels(NEBULA_TEXTURE_RGBA8, texels.data(), 8u, 8u, 2u),
           "a level darker than any copy is drawn by hand");
    texels = tiles({red, clear, clear, red}, red);
    expect(!detail::authored_levels(NEBULA_TEXTURE_RGBA8, texels.data(), 8u, 8u, 2u),
           "a premultiplied copy whose one-bit alpha is cut at half again is not drawn by hand");
    texels = chain({sand, sand, RGBA8{0, 0, 0, 0}});
    expect(detail::authored_levels(NEBULA_TEXTURE_RGBA8, texels.data(), 16u, 16u, 2u) == false,
           "a level past the record's count is not read");
    // L8 whose second level is darker (its alpha too).
    std::vector<std::uint8_t> l8(16u * 16u + 8u * 8u, 200u);
    std::fill(l8.begin() + 16 * 16, l8.end(), 120u);
    expect(detail::authored_levels(NEBULA_TEXTURE_L8, l8.data(), 16u, 16u, 2u), "an L8 level drawn darker is found");
    expect(!detail::authored_levels(NEBULA_TEXTURE_L8, l8.data(), 16u, 16u, 1u), "one level is never drawn by hand");

    TextureSampler mode{};
    mode.mag_linear = mode.min_linear = true;
    mode.mip = 1;
    mode.max_lod = 4.0f;
    mode.lod_bias = 0.25f;
    // The key holds the game's own bias; the frame's part is the programs' (sampler_frame_bias): the lines' for levels
    // drawn by hand, the scene's for smaller copies, none for a sampler with no levels.
    const SamplerKey key = make_sampler_key(mode, 5u, 0.0f, false, true);
    expect(key.lod_bias == 0.25f && key.max_lod == 4.0f && ((key.filter >> 5u) & 7u) == 5u &&
               (key.filter & kSamplerAuthoredLevels) != 0u && sampler_frame_bias(mode, false, true) == SamplerFrameBias::lines,
           "the game's levels drawn by hand keep its range and level filter, and take the lines' bias, not the scene's");
    const SamplerKey plain = make_sampler_key(mode, 5u, 0.0f, false, false);
    expect(plain.lod_bias == 0.25f && (plain.filter & kSamplerAuthoredLevels) == 0u &&
               sampler_frame_bias(mode, false, false) == SamplerFrameBias::scene,
           "smaller copies take the scene's bias and no authored lines");
    mode.mip = 0;
    expect((make_sampler_key(mode, 5u, 0.0f, false, true).filter & kSamplerAuthoredLevels) == 0u &&
               sampler_frame_bias(mode, false, true) == SamplerFrameBias::none,
           "a sampler reading the first level only has no levels to choose and no frame bias");
}

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    std::uint64_t value = 0;

    bool create() {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> adapter;
        D3D12_COMMAND_QUEUE_DESC qd{};
        return SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
               SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) &&
               SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
               SUCCEEDED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) &&
               SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
               SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                                   IID_PPV_ARGS(&list))) &&
               SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    }

    void run() {
        list->Close();
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), ++value);
        while (fence->GetCompletedValue() < value) std::this_thread::yield();
        allocator->Reset();
        list->Reset(allocator.Get(), nullptr);
    }

    gpu::TextureRef texture(std::uint32_t width, std::uint32_t height) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = width;
        rd.Height = height;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        rd.SampleDesc.Count = 1;
        gpu::TextureRef out;
        device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                        IID_PPV_ARGS(&out));
        return out;
    }
};

// Pumps until `done`: the index and the loads come from threads below the normal priority, which a busy machine runs
// seconds late, so the wait is for the event, up to galaxy::kTestWaitDeadline (N-1073).
template <typename Done>
bool pump_until(TexturePacks& packs, std::vector<std::pair<std::uint32_t, TexturePackPixels>>& uploads, Done done,
                bool* changed = nullptr) {
    return galaxy::test_wait([&] {
        packs.begin_frame();
        const bool now = packs.pump(uploads);
        if (changed != nullptr) *changed = *changed || now;
        return done();
    });
}

// Dev Mode's textures reload: the same folders with another reload number build the index again from the files as they
// are now (a picture added since is found); the same number builds nothing.
void test_reload(const std::filesystem::path& root) {
    const std::filesystem::path folder = root / "reload-mod" / "textures";
    std::filesystem::create_directories(folder);
    std::vector<std::uint8_t> pixels(8u * 8u * 4u, 0x33u);
    expect(write_png(folder / "ModTex.png", 8u, 8u, pixels.data()), "reload: first picture written");
    TexturePacks packs;
    TexturePackSettings settings{};
    settings.packs = {folder};
    settings.budget_bytes = 64ull << 20;
    expect(packs.replacing() == TexturePacks::Replacing::Off, "replacing: nothing before the packs are configured");
    packs.configure(settings);
    expect(packs.replacing() == TexturePacks::Replacing::Pending && packs.live_generation() == 0u,
           "replacing: pending while the first index is built (any map may be replaced)");
    std::vector<std::pair<std::uint32_t, TexturePackPixels>> uploads;
    expect(pump_until(packs, uploads, [&] { return packs.stats().names == 1u; }), "reload: first index, one texture");
    const std::uint64_t first_generation = packs.live_generation();
    expect(packs.replacing() == TexturePacks::Replacing::Live && first_generation != 0u, "replacing: live once the index is");
    expect(packs.live_reload() == 0u, "reload: the first index answers reload 0");
    expect(write_png(folder / "IconCmpr.png", 8u, 8u, pixels.data()), "reload: second picture written");
    packs.configure(settings);
    for (int i = 0; i < 8; ++i) {
        packs.begin_frame();
        (void)packs.pump(uploads);
    }
    expect(packs.stats().names == 1u, "reload: the same settings build nothing");
    settings.reload = 1u;
    packs.configure(settings);
    expect(packs.replacing() == TexturePacks::Replacing::Pending, "replacing: pending again while the new index is built");
    bool changed = false;
    expect(pump_until(packs, uploads, [&] { return packs.live_reload() == 1u; }, &changed) && changed,
           "reload: a new number builds the index again and the cache looks its textures up again");
    expect(packs.stats().names == 2u && packs.find(name_hash("IconCmpr")) != TexturePacks::kNone,
           "reload: the picture added since is found");
    expect(packs.replacing() == TexturePacks::Replacing::Live && packs.live_generation() != first_generation,
           "replacing: live with another generation once the new index is");
    settings.enabled = false;
    packs.configure(settings);
    expect(packs.replacing() == TexturePacks::Replacing::Off, "replacing: nothing once the packs are off");
    packs.shutdown();
}

void test_packs(Gpu& gpu, const std::filesystem::path& root) {
    // Files by the game's names: <model>/<texture> under any folders of the pack's own, <texture> for a texture file's.
    const std::filesystem::path game = root / "My Pack" / TexturePacks::kGameId;
    std::filesystem::create_directories(game / "Planets" / "Model");
    // A 32x32 game texture replaced by a 128x128 PNG, with its custom level 1 (64x64, all 7s) beside it.
    std::vector<std::uint8_t> big(128u * 128u * 4u);
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<std::uint8_t>(i * 13u);
    expect(write_png(game / "Planets" / "Model" / "Body.png", 128u, 128u, big.data()), "pack PNG written");
    std::vector<std::uint8_t> sevens(64u * 64u * 4u, 7u);
    expect(write_png(game / "Planets" / "Model" / "Body_mip1.png", 64u, 64u, sevens.data()), "custom level written");
    // A texture file's replacement as a 64x64 BC1 DDS with its 7 levels; a PNG of its name loses to it.
    std::vector<std::uint8_t> bc1 = dds_header(64u, 64u, 7u, fourcc("DXT1"), 0u);
    bc1.resize(bc1.size() + 2048u + 512u + 128u + 32u + 8u + 8u + 8u, 0x11u);
    write_file(game / "IconCmpr.dds", bc1);
    write_png(game / "IconCmpr.png", 64u, 64u, sevens.data());
    // A name the game has no texture of, and a Dolphin name: counted and listed, not indexed.
    { std::ofstream out(game / "readme.png"); out << "x"; }
    { std::ofstream out(game / "tex1_8x8_0123456789abcdef_14.png"); out << "x"; }
    // A converted pack's originals are never read.
    std::filesystem::create_directories(game / ".dolphin");
    { std::ofstream out(game / ".dolphin" / "Coin.png"); out << "x"; }
    // A mod's textures/ folder without a game folder: indexed itself, after (winning over) the pack.
    const std::filesystem::path mod = root / "mod" / "textures";
    std::filesystem::create_directories(mod);
    std::vector<std::uint8_t> mod_pixels(16u * 16u * 4u, 0x22u);
    expect(write_png(mod / "ModTex.png", 16u, 16u, mod_pixels.data()), "mod PNG written");

    TexturePacks packs;
    TexturePackSettings settings{};
    settings.packs = {root / "My Pack", mod};
    settings.dumps = root / "dumps";
    settings.budget_bytes = 64ull << 20;
    packs.configure(settings);
    std::vector<std::pair<std::uint32_t, TexturePackPixels>> uploads;
    bool changed = false;
    expect(pump_until(packs, uploads, [&] { return packs.stats().names != 0u; }, &changed) && changed,
           "index published");
    const TexturePacks::Stats stats = packs.stats();
    expect(stats.names == 3u && stats.files == 7u && stats.folders == 2u && stats.levels == 1u && stats.dolphin == 1u &&
               stats.unknown == 1u,
           "three textures (one custom level) among seven files in two folders; one Dolphin name, one unknown");
    const TexturePacks::Summary summary = TexturePacks::summary();
    expect(summary.dolphin == std::vector<std::string>{"tex1_8x8_0123456789abcdef_14.png"} &&
               summary.unknown == std::vector<std::string>{"readme.png"},
           "the summary names the files left out");
    const std::uint32_t png_slot = packs.find(name_hash("Model/Body"));
    const std::uint32_t dds_slot = packs.find(name_hash("IconCmpr"));
    const std::uint32_t mod_slot = packs.find(name_hash("ModTex"));
    expect(png_slot != TexturePacks::kNone && dds_slot != TexturePacks::kNone && mod_slot != TexturePacks::kNone,
           "every name found");
    expect(packs.find(name_hash("model/BODY")) == png_slot, "names without case");
    expect(packs.file(dds_slot).extension() == ".dds", "a DDS wins over a PNG of the same name");
    expect(packs.find(name_hash("Coin")) == TexturePacks::kNone && packs.find(0u) == TexturePacks::kNone,
           "a texture no pack names misses");
    packs.add_user(png_slot);
    packs.add_user(dds_slot);
    std::vector<std::pair<std::uint32_t, TexturePackPixels>> loaded;
    expect(pump_until(packs, uploads,
                      [&] {
                          for (auto& upload : uploads) loaded.push_back(std::move(upload));
                          uploads.clear();
                          return loaded.size() >= 2u;
                      }),
           "both replacements handed out to upload");
    for (auto& [slot, pixels] : loaded) {
        if (slot == png_slot) {
            expect(pixels.width == 128u && pixels.levels.size() == 8u && pixels.levels[1].size() == 64u * 64u * 4u &&
                       pixels.levels[1][0] == 7u && pixels.levels[0] == big,
                   "PNG: 128x128, full chain, custom level 1");
        } else {
            expect(slot == dds_slot && pixels.width == 64u && pixels.levels.size() == 7u, "DDS: 64x64, its 7 levels");
        }
        TextureReplacement replacement{};
        replacement.texture = gpu.texture(pixels.width, pixels.height);
        replacement.width = pixels.width;
        replacement.height = pixels.height;
        replacement.levels = static_cast<std::uint32_t>(pixels.levels.size());
        replacement.bytes = 1u << 20;
        packs.make_resident(slot, std::move(replacement));
    }
    const TextureReplacement* a = packs.resident(png_slot);
    const TextureReplacement* b = packs.resident(dds_slot);
    expect(a != nullptr && a->lod_shift == 0.0f && b != nullptr && b->lod_shift == 0.0f,
           "resident (the texture store sets the LOD shift as it binds them)");
    expect(packs.stats().resident == 2u && packs.stats().resident_bytes == 2u << 20, "two resident");

    // Budget: both unbound, then a budget below their sum evicts the least recently used one.
    packs.remove_user(png_slot);
    packs.begin_frame();
    packs.begin_frame();
    packs.remove_user(dds_slot);
    settings.budget_bytes = (2u << 20) - 1u;
    packs.configure(settings);
    expect(packs.stats().evictions == 1u && packs.resident(png_slot) == nullptr && packs.resident(dds_slot) != nullptr,
           "budget evicts the least recently used unbound replacement");

    // Dump: a 4x4 texture written once as a PNG under its category and name; a hash the game does not name is counted.
    settings.dump = true;
    packs.configure(settings);
    expect(packs.dumping(), "dump mode on");
    std::vector<std::uint8_t> pixels(64u);
    for (std::size_t i = 0; i < pixels.size(); ++i) pixels[i] = static_cast<std::uint8_t>(i * 4u);
    packs.dump(name_hash("Coin"), 4u, 4u, pixels.data());
    packs.dump(name_hash("Coin"), 4u, 4u, pixels.data());
    packs.dump(name_hash("NotAName"), 4u, 4u, pixels.data());
    const std::filesystem::path file = settings.dumps / TexturePacks::kGameId / "Items" / "Coin.png";
    // Both counted, and the file read back whole (it can exist while the writer is still at it).
    TexturePackPixels back;
    (void)galaxy::test_wait([&] {
        return packs.stats().dumped != 0u && packs.stats().unnamed_dumps != 0u &&
               load_texture_pack_image(file, false, back, nullptr);
    });
    expect(packs.stats().dumped == 1u && packs.stats().unnamed_dumps == 1u &&
               load_texture_pack_image(file, false, back, nullptr) && back.width == 4u && back.levels[0] == pixels,
           "dumped PNG holds the texture once, under its category");
    packs.begin_frame();
    expect(packs.pump(uploads) && !packs.pump(uploads), "toggling the dump asks for one look-up");

    // The game folder itself as the pack folder.
    settings.packs = {root / "My Pack" / TexturePacks::kGameId};
    packs.configure(settings);
    changed = false;
    expect(pump_until(packs, uploads, [&] { return changed && packs.stats().names == 2u; }, &changed),
           "a game folder given directly is indexed");

    // Off: the index goes and lookups stop.
    settings.enabled = false;
    packs.configure(settings);
    packs.begin_frame();
    expect(packs.pump(uploads) && !packs.enabled() &&
               packs.find(name_hash("Model/Body")) == TexturePacks::kNone,
           "turning packs off drops the index");
    packs.shutdown();
}

// Priority: packs side by side in the TexturePacks folder by name (a later one wins a texture), then each mod's
// textures/ folder in load order (later wins); textures only one pack names come from it whatever its place.
void test_priority(const std::filesystem::path& root) {
    std::vector<std::uint8_t> pixels(32u * 32u * 4u, 9u);
    const std::filesystem::path packs = root / "priority" / "TexturePacks";
    for (const char* pack : {"A HD pack", "B buttons"}) {
        std::filesystem::create_directories(packs / pack / "RMGE01");
        write_png(packs / pack / "RMGE01" / "Shared.png", 32u, 32u, pixels.data());
    }
    write_png(packs / "A HD pack" / "RMGE01" / "OnlyA.png", 32u, 32u, pixels.data());
    const std::vector<std::filesystem::path> folders{packs};
    const auto index = TexturePacks::build_index(folders, {}, 1u);
    const auto file_of = [](const std::shared_ptr<TexturePacks::Index>& in, const char* name) {
        const auto it = in->names.find(name_hash(name));
        return it != in->names.end() ? in->records[it->second].file : std::filesystem::path{};
    };
    expect(file_of(index, "Shared").parent_path().parent_path().filename() == "B buttons",
           "packs side by side: the later by name wins a texture");
    expect(file_of(index, "OnlyA").parent_path().parent_path().filename() == "A HD pack",
           "a texture one pack names comes from it");
    const std::filesystem::path mod = root / "priority" / "mods" / "Switch prompts" / "textures";
    std::filesystem::create_directories(mod);
    write_png(mod / "Shared.png", 32u, 32u, pixels.data());
    const std::vector<std::filesystem::path> with_mod{packs, mod};
    expect(file_of(TexturePacks::build_index(with_mod, {}, 2u), "Shared").parent_path() == mod,
           "a mod's textures win over the TexturePacks folder");
}

// Converted files at a pack's top and a game folder beside them, left over or added later: both are the pack's.
void test_beside_game_folder(const std::filesystem::path& root) {
    const std::vector<std::uint8_t> pixels(8u * 8u * 4u, 9u);
    const std::filesystem::path pack = root / "beside";
    const auto put = [&](const std::filesystem::path& file) {
        std::filesystem::create_directories((pack / file).parent_path());
        expect(write_png(pack / file, 8u, 8u, pixels.data()), "beside: a picture is written");
    };
    const auto index_of = [&pack] { return TexturePacks::build_index(std::vector<std::filesystem::path>{pack}, {}, 1u); };
    const auto file_of = [&pack](const std::shared_ptr<TexturePacks::Index>& in, const char* name) {
        const auto it = in->names.find(name_hash(name));
        return it != in->names.end() ? in->records[it->second].file.lexically_relative(pack).generic_string() : std::string{};
    };
    // Unconverted, in its game folder alone: found there, and waiting for the conversion, as ever.
    put("RMG/Planets/tex1_32x32_0000000000001111_14.png");
    put("preview.png");
    auto index = index_of();
    expect(index->names.empty() && index->dolphin.size() == 1u && index->files == 1u && index->unknown.empty(),
           "beside: an unconverted pack, and its preview picture is none of it");
    // Converted files at the top, the game folder left with a file.
    put("Model/Body.png");
    put("Model/Body_mip1.png");
    put("IconCmpr.png");
    index = index_of();
    expect(file_of(index, "Model/Body") == "Model/Body.png" && file_of(index, "IconCmpr") == "IconCmpr.png" && index->names.size() == 2u,
           "beside: a game folder left over hides none of the converted files");
    expect(index->files == 4u && index->levels == 1u && index->shadowed == 0u && index->dolphin.size() == 1u && index->unknown.empty(),
           "beside: every file is counted once");
    // The game folder's own file wins; its other textures and the top's others are both used. Another release's folder is not.
    put("RMGE01/Planets/Model/Body.png");
    put("RMGE01/Coin.png");
    put("RMGP01/Shared.png");
    put("Beside.png");
    index = index_of();
    expect(file_of(index, "Model/Body") == "RMGE01/Planets/Model/Body.png" && file_of(index, "Coin") == "RMGE01/Coin.png" &&
               file_of(index, "Beside") == "Beside.png" && file_of(index, "Shared").empty() && index->shadowed == 1u,
           "beside: a game folder's file wins over one beside it, another release's folder is left out");
    // Only another release's folder: its files are used by their names, as ever.
    std::filesystem::remove_all(pack / "RMGE01");
    std::filesystem::remove_all(pack / "RMG");
    expect(file_of(index_of(), "Shared") == "RMGP01/Shared.png", "beside: no folder for this release, every file by its name");
}

// The packs players have (pack-layouts.tsv), converted as an import converts them: every texture the pack has a picture of is in
// the index, from the pack's folder as it is and without its own top folder.
void test_pack_layouts(const std::filesystem::path& root) {
    const std::vector<galaxy::tests::PackLayout> layouts = galaxy::tests::read_pack_layouts(std::filesystem::path(MODS_FIXTURES_DIR) / "pack-layouts.tsv");
    const std::vector<galaxy::textures::TextureName> before(galaxy::textures::names().begin(), galaxy::textures::names().end());
    galaxy::textures::set_index_for_tests(galaxy::tests::pack_layout_names(layouts));
    unsigned packs = 0u;
    for (const galaxy::tests::PackLayout& layout : layouts) {
        if (layout.textures.empty()) continue;
        ++packs;
        for (const std::size_t strip : {std::size_t{0}, layout.top().size()}) {
            const std::filesystem::path pack = root / "layouts" / std::to_string(strip != 0u) / layout.mod;
            layout.put(pack, strip);
            (void)galaxy::textures::convert_dolphin_pack(pack, galaxy::textures::names());
            const auto index = TexturePacks::build_index(std::vector<std::filesystem::path>{pack}, {}, 1u);
            const bool all = std::all_of(layout.textures.begin(), layout.textures.end(), [&index](const std::string& name) {
                return index->names.contains(name_hash(name));
            });
            const std::string what = "layouts: " + layout.mod + (strip != 0u ? ", without its top folder" : "") + ": " + std::to_string(index->names.size()) +
                                     " of " + std::to_string(layout.textures.size()) + " textures in the index, " + std::to_string(index->dolphin.size()) + " Dolphin names left";
            expect(all && index->names.size() == layout.textures.size() && index->dolphin.empty(), what.c_str());
        }
    }
    expect(packs >= 7u, "layouts: the list is read whole");
    galaxy::textures::set_index_for_tests(before);
}

// Some of the game's own names end like a level's (foresthomeplanet/gras02_mip3): the texture, not a level of another.
void test_names_like_levels(const std::filesystem::path& root) {
    const std::vector<std::uint8_t> pixels(16u * 16u * 4u, 9u);
    const std::filesystem::path pack = root / "like-levels";
    std::filesystem::create_directories(pack / "Model");
    for (const char* name : {"Grass_mip3.png", "Grass_mip3_mip1.png"}) {
        const std::uint32_t side = std::string_view(name) == "Grass_mip3.png" ? 16u : 8u;
        expect(write_png(pack / "Model" / name, side, side, pixels.data()), "like a level: a picture is written");
    }
    const auto index = TexturePacks::build_index(std::vector<std::filesystem::path>{pack}, {}, 1u);
    const auto it = index->names.find(name_hash("Model/Grass_mip3"));
    expect(it != index->names.end() && index->names.size() == 1u && index->levels == 1u && index->unknown.empty(),
           "like a level: a game's texture whose own name ends in _mip3 is replaced, with its custom level 1");
}

#if defined(_WIN32)
// A file whose name is no text (half a surrogate pair, which Windows allows): it is named in the log and left out, and every
// other file of every pack stays in use. A folder of such a name is read like any other.
void test_names_no_text(const std::filesystem::path& root) {
    const std::vector<std::uint8_t> pixels(8u * 8u * 4u, 9u);
    const std::filesystem::path first = root / "no-text-1";
    const std::filesystem::path second = root / "no-text-2";
    const std::wstring half = L"half\xDC00";
    for (const std::filesystem::path& file : {first / "Coin.png", first / half / "Model" / "Body.png", second / "IconCmpr.png"}) {
        std::filesystem::create_directories(file.parent_path());
        expect(write_png(file, 8u, 8u, pixels.data()), "no text: a picture is written");
    }
    std::filesystem::copy_file(first / "Coin.png", first / (half + L".png"));
    std::filesystem::copy_file(first / "Coin.png", first / half / (half + L".dds"));
    try {
        const auto index = TexturePacks::build_index(std::vector<std::filesystem::path>{first, second}, {}, 1u);
        expect(index->names.contains(name_hash("Coin")) && index->names.contains(name_hash("Model/Body")) &&
                   index->names.contains(name_hash("IconCmpr")) && index->names.size() == 3u,
               "no text: the good files of every pack are in use");
        expect(index->files == 5u && index->unknown.size() == 2u, "no text: the bad ones are counted and named in the log");
    } catch (const std::exception& error) {
        expect(false, error.what());
    }
}
#endif

// The texture store with a pack: the original shows first, the replacement takes its place at a frame begin, and
// turning packs off brings the original back. Dump mode writes the original under the name the pack uses.
void test_cache(Gpu& gpu, const std::filesystem::path& root) {
    std::filesystem::create_directories(root / "cache" / TexturePacks::kGameId);
    // A cooked texture record (nebula_cooked_texture.h): 32x32 RGBA8 texels, named for packs by the disc's level 0.
    std::vector<std::byte> texels(NEBULA_TEXTURE_HEADER + nebula_texture_level_bytes(32u, 32u, 1u, NEBULA_TEXTURE_RGBA8));
    nebula_texture_init(texels.data(), 32u, 32u, 1u, NEBULA_TEXTURE_RGBA8, 0u);
    for (std::size_t i = NEBULA_TEXTURE_HEADER; i < texels.size(); ++i) texels[i] = static_cast<std::byte>(i * 31u + 7u);
    {
        auto* const record = reinterpret_cast<NebulaTexture*>(texels.data());
        record->source_format = 6u;  // RGBA8 on the disc
        record->name_hash = name_hash("CacheTex");
    }
    std::vector<std::uint8_t> big(96u * 96u * 4u, 0x80u);
    expect(write_png(root / "cache" / TexturePacks::kGameId / "CacheTex.png", 96u, 96u, big.data()), "cache test PNG written");

    const auto owner = std::make_unique<TextureStore>();
    TextureStore& cache = *owner;
    DeviceGate gate;
    gate.set_device(gpu.device.Get());
    expect(cache.initialize(gpu.device.Get(), gate), "cache initializes");
    NebulaTextureImage made{};
    made.bytes = texels.data();
    made.size = static_cast<std::uint32_t>(texels.size());
    made.width = 32u;
    made.height = 32u;
    made.format = NEBULA_TEXTURE_IMAGE;
    made.levels = 1u;
    const std::uint32_t id = cache.register_image(made);
    unsigned frame = 0;
    std::vector<std::uint32_t> freed;
    const auto start_frame = [&] {
        cache.begin_frame(frame++ % 2u, 2u);
        cache.backend().set_upload_list(gpu.list.Get());
        if (const auto ops = cache.take_ops()) {
            cache.apply_ops(*ops, freed);
        }
    };
    const auto next_frame = [&] {
        gpu.run();
        start_frame();
        cache.apply_texture_packs();
    };
    start_frame();
    TexturePackSettings settings{};
    settings.packs = {root / "cache"};
    settings.dumps = root / "cache-dumps";
    settings.budget_bytes = 64ull << 20;
    cache.configure_texture_packs(settings);
    (void)galaxy::test_wait([&] {
        next_frame();
        return cache.texture_pack_stats().names != 0u;
    });
    expect(cache.texture_pack_stats().names == 1u, "cache publishes the pack index");
    const TextureHandle original = cache.handle(id);
    expect(original.resource != nullptr && original.resource->GetDesc().Width == 32u && original.lod_shift == 0u,
           "the original shows while its replacement loads");
    TextureHandle replaced{};
    (void)galaxy::test_wait([&] {
        next_frame();
        replaced = cache.handle(id);
        return replaced.resource != nullptr && replaced.resource->GetDesc().Width == 96u;
    });
    expect(replaced.resource != nullptr && replaced.resource->GetDesc().Width == 96u && replaced.width == 32u &&
               replaced.height == 32u && replaced.mip_levels == 7u && std::fabs(replaced.lod_shift - std::log2(3.0f)) < 1e-6f,
           "the replacement takes the original's place (source size kept, 3x shift)");
    next_frame();
    expect(cache.handle(id).resource == replaced.resource, "a resident replacement stays bound");
    next_frame();
    expect(gpu.device->GetDeviceRemovedReason() == S_OK, "device alive with the replacement");

    // Packs off: the original again; dump mode writes it under its pack name.
    settings.enabled = false;
    settings.dump = true;
    cache.configure_texture_packs(settings);
    next_frame();
    const TextureHandle back = cache.handle(id);
    expect(back.resource != nullptr && back.resource->GetDesc().Width == 32u, "packs off: the original again");
    // Images are dumped as they load; the store keeps no copy of those already on the GPU.
    (void)cache.register_image(made);
    next_frame();
    const std::filesystem::path dumped = settings.dumps / TexturePacks::kGameId / "Objects" / "CacheTex.png";
    // The file is waited for until it reads back whole: it can exist while the writer is still at it.
    TexturePackPixels pixels;
    (void)galaxy::test_wait([&] { return load_texture_pack_image(dumped, false, pixels, nullptr); });
    expect(load_texture_pack_image(dumped, false, pixels, nullptr) && pixels.width == 32u && pixels.height == 32u,
           "dump writes the texture under its name");
    next_frame();
    gpu.run();
    cache.backend().set_upload_list(nullptr);
    cache.shutdown();
}

// P-059: a cooked record's levels drawn by hand are its cook's bit, read; a record the game made is judged once when it is
// registered; a restage for the video-memory budget judges nothing and keeps the answer.
void test_judged_once(Gpu& gpu) {
    // 64x64 RGBA8 records of three levels whose levels are no smaller copies of the first.
    const auto record = [](std::uint8_t source_format, std::uint8_t flags) {
        std::vector<std::byte> bytes(NEBULA_TEXTURE_HEADER + nebula_texture_level_bytes(64u, 64u, 3u, NEBULA_TEXTURE_RGBA8));
        nebula_texture_init(bytes.data(), 64u, 64u, 3u, NEBULA_TEXTURE_RGBA8, flags);
        reinterpret_cast<NebulaTexture*>(bytes.data())->source_format = source_format;
        for (std::size_t i = NEBULA_TEXTURE_HEADER; i < bytes.size(); ++i) {
            bytes[i] = static_cast<std::byte>(i * 13u + 5u);
        }
        return bytes;
    };
    std::vector<std::byte> cooked = record(6u, NEBULA_TEXTURE_AUTHORED_LEVELS);  // RGBA8 on the disc
    std::vector<std::byte> made = record(NEBULA_TEXTURE_MADE, 0u);
    reinterpret_cast<NebulaTexture*>(cooked.data())->image_id = 0xefb7885b915ac15aull;  // the game's LavaSun
    reinterpret_cast<NebulaTexture*>(made.data())->image_id = 0xefb7885b915ac15bull;
    const auto image_of = [](std::vector<std::byte>& bytes) {
        NebulaTextureImage image{};
        image.bytes = bytes.data();
        image.size = static_cast<std::uint32_t>(bytes.size());
        image.width = 64u;
        image.height = 64u;
        image.format = NEBULA_TEXTURE_IMAGE;
        image.levels = 3u;
        return image;
    };
    const auto owner = std::make_unique<TextureStore>();
    TextureStore& store = *owner;
    DeviceGate gate;
    gate.set_device(gpu.device.Get());
    expect(store.initialize(gpu.device.Get(), gate), "store initializes");
    unsigned frame = 0;
    std::vector<std::uint32_t> freed;
    const auto next_frame = [&] {
        if (frame != 0u) {
            gpu.run();
        }
        store.begin_frame(frame++ % 2u, 2u);
        store.backend().set_upload_list(gpu.list.Get());
        if (const auto ops = store.take_ops()) {
            store.apply_ops(*ops, freed);
        }
    };
    const std::uint64_t before = detail::authored_judgements();
    const std::uint32_t cooked_id = store.register_image(image_of(cooked));
    expect(detail::authored_judgements() == before, "a cooked record is not judged: its cook's bit is read");
    const std::uint32_t made_id = store.register_image(image_of(made));
    expect(detail::authored_judgements() == before + 1u, "a record the game made is judged once when it is registered");
    next_frame();
    const TextureHandle cooked_whole = store.handle(cooked_id);
    const TextureHandle made_whole = store.handle(made_id);
    expect(cooked_whole.authored_levels && cooked_whole.mip_levels == 3u, "the cook's bit reaches the handle");
    expect(cooked_whole.lava && !made_whole.lava, "a picture of lava reaches the handle as one, and no other image does");
    // Named by no walk for a few frames, then far over the budget: both are staged again with top levels left out.
    for (unsigned i = 0; i < 8u; ++i) {
        next_frame();
    }
    store.enforce_budget(std::uint64_t{1} << 30u, std::uint64_t{1} << 20u);
    next_frame();
    next_frame();
    expect(store.budget_stats().reductions >= 2u, "the budget staged both again, smaller");
    expect(detail::authored_judgements() == before + 1u, "a restage judges nothing");
    const TextureHandle cooked_reduced = store.handle(cooked_id);
    const TextureHandle made_reduced = store.handle(made_id);
    expect(cooked_reduced.mip_levels < 3u && cooked_reduced.authored_levels &&
               made_reduced.mip_levels < 3u && made_reduced.authored_levels == made_whole.authored_levels &&
               cooked_reduced.lava && !made_reduced.lava,
           "a reduced texture keeps the answer it was registered with");
    gpu.run();
    store.backend().set_upload_list(nullptr);
    store.shutdown();
}

}  // namespace

// A block record's blocks decoded as the cook decodes them (crates/nebula-import/src/cook/block_forms.rs bc1_texels,
// astc_texels): blocks the cook wrote, one ASTC block at each of its weight ranges and BC1 blocks, with the texels the
// cook's decoder gives them; and a block of another ASTC mode refused.
void test_texture_blocks() {
    namespace blocks = galaxy::render::texture_blocks;
    struct Vector {
        bool astc;
        std::uint8_t block[16];
        std::uint8_t texels[64];
    };
    static const Vector kVectors[] = {
        {true, {67, 0, 133, 132, 130, 146, 98, 98, 0, 0, 0, 128, 60, 244, 0, 4}, {66, 65, 49, 255, 66, 68, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255, 66, 70, 49, 255, 66, 70, 49, 255, 66, 73, 49, 255, 66, 65, 49, 255, 66, 73, 49, 255, 66, 73, 49, 255, 66, 70, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255}},
        {false, {70, 66, 6, 66, 93, 165, 4, 86, 0, 0, 0, 0, 0, 0, 0, 0}, {66, 65, 49, 255, 66, 68, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255, 66, 70, 49, 255, 66, 70, 49, 255, 66, 73, 49, 255, 66, 65, 49, 255, 66, 73, 49, 255, 66, 73, 49, 255, 66, 70, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255, 66, 65, 49, 255}},
        {true, {81, 2, 165, 104, 165, 210, 131, 66, 128, 193, 238, 126, 60, 24, 17, 6}, {82, 82, 65, 255, 117, 136, 54, 255, 82, 82, 65, 255, 180, 233, 33, 255, 180, 233, 33, 255, 117, 136, 54, 255, 82, 82, 65, 255, 145, 179, 45, 255, 180, 233, 33, 255, 145, 179, 45, 255, 145, 179, 45, 255, 145, 179, 45, 255, 145, 179, 45, 255, 117, 136, 54, 255, 82, 82, 65, 255, 117, 136, 54, 255}},
        {true, {66, 0, 165, 106, 163, 214, 133, 66, 0, 0, 0, 0, 98, 213, 225, 35}, {82, 81, 66, 255, 114, 132, 55, 255, 82, 81, 66, 255, 181, 235, 33, 255, 181, 235, 33, 255, 114, 132, 55, 255, 82, 81, 66, 255, 149, 184, 44, 255, 181, 235, 33, 255, 149, 184, 44, 255, 149, 184, 44, 255, 149, 184, 44, 255, 149, 184, 44, 255, 114, 132, 55, 255, 82, 81, 66, 255, 114, 132, 55, 255}},
        {false, {36, 183, 168, 82, 29, 156, 168, 222, 0, 0, 0, 0, 0, 0, 0, 0}, {82, 85, 66, 255, 115, 134, 55, 255, 82, 85, 66, 255, 181, 231, 33, 255, 181, 231, 33, 255, 115, 134, 55, 255, 82, 85, 66, 255, 148, 182, 44, 255, 181, 231, 33, 255, 148, 182, 44, 255, 148, 182, 44, 255, 148, 182, 44, 255, 148, 182, 44, 255, 115, 134, 55, 255, 82, 85, 66, 255, 115, 134, 55, 255}},
        {false, {209, 241, 111, 241, 67, 192, 88, 162, 0, 0, 0, 0, 0, 0, 0, 0}, {247, 48, 129, 255, 247, 56, 140, 255, 247, 56, 140, 255, 247, 44, 123, 255, 247, 56, 140, 255, 247, 56, 140, 255, 247, 56, 140, 255, 247, 48, 129, 255, 247, 56, 140, 255, 247, 52, 134, 255, 247, 44, 123, 255, 247, 44, 123, 255, 247, 52, 134, 255, 247, 56, 140, 255, 247, 52, 134, 255, 247, 52, 134, 255}},
        {true, {81, 0, 165, 74, 65, 32, 16, 214, 0, 0, 0, 0, 128, 181, 74, 168}, {124, 24, 58, 255, 124, 24, 58, 255, 124, 24, 58, 255, 82, 32, 8, 255, 82, 32, 8, 255, 165, 16, 107, 255, 82, 32, 8, 255, 124, 24, 58, 255, 165, 16, 107, 255, 82, 32, 8, 255, 124, 24, 58, 255, 165, 16, 107, 255, 165, 16, 107, 255, 124, 24, 58, 255, 124, 24, 58, 255, 124, 24, 58, 255}},
        {true, {83, 0, 165, 164, 20, 29, 133, 132, 0, 0, 145, 114, 28, 138, 158, 235}, {82, 142, 66, 255, 82, 139, 66, 255, 82, 142, 66, 255, 82, 140, 66, 255, 82, 142, 66, 255, 82, 139, 66, 255, 82, 140, 66, 255, 82, 139, 66, 255, 82, 138, 66, 255, 82, 142, 66, 255, 82, 138, 66, 255, 82, 142, 66, 255, 82, 140, 66, 255, 82, 139, 66, 255, 82, 139, 66, 255, 82, 140, 66, 255}},
    };
    bool same = true;
    for (const Vector& v : kVectors) {
        blocks::Texel texels[16];
        if (v.astc) {
            same = same && blocks::astc_texels(v.block, texels);
        } else {
            blocks::bc1_texels(v.block, texels);
        }
        same = same && std::memcmp(texels, v.texels, sizeof(v.texels)) == 0;
    }
    expect(same, "every block decodes as the cook decodes it");
    // A block of two partitions (bits 11-12 not 0): not one the cook writes.
    std::uint8_t other[16];
    std::memcpy(other, kVectors[0].block, 16);
    other[1] = static_cast<std::uint8_t>(other[1] | 0x08u);
    blocks::Texel texels[16];
    expect(!blocks::astc_texels(other, texels) && texels[0] == blocks::Texel{0, 0, 0, 0xFFu}, "another mode is refused");
}

// A category off leaves its textures out of a pack's index; the others stay.
void test_categories_off() {
    const std::filesystem::path root = galaxy::test_temp_path("nebula_pack_categories");
    std::error_code error;
    std::filesystem::remove_all(root, error);
    for (const char* folder : {"Mario", "Misc", "Other"}) std::filesystem::create_directories(root / folder, error);
    for (const char* name : {"Mario/Body.png", "Coin.png", "Misc/Thing.png", "Other/Unknown.png"}) {
        std::ofstream(root / name, std::ios::binary) << "x";
    }
    const std::vector<std::filesystem::path> packs{root};
    const auto count = [&packs](std::uint32_t off) {
        const std::vector<std::uint32_t> categories_off{off};
        return TexturePacks::build_index(packs, categories_off, 1u)->records.size();
    };
    expect(count(0u) == 3u, "every texture the game names with nothing off");
    expect(count(galaxy::textures::category_bit(Category::MarioLuigi)) == 2u, "a category off leaves its texture out");
    expect(count(galaxy::textures::category_bit(Category::MarioLuigi) | galaxy::textures::category_bit(Category::Items)) == 1u,
           "two categories off");
    expect(count(galaxy::textures::category_bit(Category::Other)) == 2u, "the game's Other textures off");
    std::filesystem::remove_all(root, error);
}

// nebula_texture_level_bytes counts in 64 bits (M-168): an image of more than 4 GB of texels does not wrap to a small
// size that a record's size check would pass.
// A computer's store holds BC7 blocks (nebula_cooked_texture.h NEBULA_TEXTURE_BC7): 16 bytes a block at every level, decoded
// on a GPU without BC7 by bcdec (texture_blocks.h bc7_texels) to the texels the cook's own decoder gives (block_forms.rs
// bc7_texels, held to the same blocks: modes 1, 5, 6 and 7 here).
void test_bc7_records() {
    namespace blocks = galaxy::render::texture_blocks;
    expect(nebula_texture_level_bytes(8u, 8u, 4u, NEBULA_TEXTURE_BC7) == 16u * (4u + 1u + 1u + 1u), "BC7 levels: 16 bytes a block");
    struct Vector {
        std::uint8_t block[16];
        std::uint8_t texels[64];
    };
    static const Vector kVectors[] = {
        {{0x76, 0xB9, 0x54, 0xB6, 0x93, 0xC2, 0x71, 0x34, 0x74, 0xAB, 0x85, 0xDF, 0x64, 0xEC, 0xBE, 0x24}, {209, 73, 191, 255, 231, 78, 211, 255, 74, 42, 66, 255, 74, 42, 66, 255, 177, 112, 176, 255, 168, 112, 191, 255, 168, 112, 191, 255, 154, 112, 214, 255, 158, 112, 206, 255, 172, 112, 184, 255, 163, 112, 199, 255, 181, 112, 169, 255, 165, 63, 150, 255, 209, 73, 191, 255, 209, 73, 191, 255, 209, 73, 191, 255}},
        {{0xE0, 0x2E, 0x98, 0xC1, 0xE6, 0x25, 0x2E, 0x90, 0x77, 0x55, 0x99, 0x83, 0xB1, 0x93, 0x49, 0x58}, {93, 44, 11, 172, 95, 77, 11, 154, 96, 108, 228, 137, 95, 77, 157, 154, 95, 77, 228, 154, 95, 77, 11, 154, 95, 77, 82, 154, 95, 77, 157, 154, 92, 12, 82, 189, 96, 108, 157, 137, 92, 12, 11, 189, 96, 108, 82, 137, 93, 44, 11, 172, 92, 12, 157, 189, 92, 12, 82, 189, 96, 108, 82, 137}},
        {{0x40, 0x0E, 0x75, 0x5A, 0x58, 0x33, 0xC6, 0xDA, 0x2D, 0x78, 0x56, 0xB4, 0x2D, 0xE3, 0xC0, 0x10}, {103, 104, 138, 192, 73, 145, 188, 196, 117, 84, 114, 189, 110, 94, 126, 191, 103, 104, 138, 192, 94, 116, 153, 193, 87, 126, 165, 194, 139, 52, 75, 186, 153, 33, 52, 184, 73, 145, 188, 196, 80, 135, 176, 195, 162, 21, 37, 182, 57, 167, 215, 199, 146, 43, 64, 185, 57, 167, 215, 199, 64, 157, 203, 198}},
        {{0x80, 0x6B, 0x7E, 0x73, 0xDB, 0xC8, 0xA5, 0x9D, 0x7B, 0x94, 0xA7, 0xDA, 0x06, 0x8C, 0x81, 0x09}, {180, 169, 174, 71, 207, 182, 182, 44, 154, 227, 219, 81, 154, 227, 219, 81, 154, 227, 219, 81, 125, 142, 158, 125, 154, 227, 219, 81, 200, 175, 91, 100, 177, 202, 156, 90, 154, 227, 219, 81, 207, 182, 182, 44, 200, 175, 91, 100, 177, 202, 156, 90, 200, 175, 91, 100, 207, 182, 182, 44, 207, 182, 182, 44}},
    };
    bool same = true;
    for (const Vector& v : kVectors) {
        blocks::Texel texels[16];
        blocks::bc7_texels(v.block, texels);
        same = same && std::memcmp(texels, v.texels, sizeof(v.texels)) == 0;
        std::vector<RGBA8> expanded(16u);
        detail::expand_record_level(NEBULA_TEXTURE_BC7, v.block, 4u, 4u, expanded.data());
        same = same && std::memcmp(expanded.data(), v.texels, sizeof(v.texels)) == 0;
    }
    expect(same, "every BC7 block decodes as the cook decodes it, and a record level expands to the same texels");
    expect(galaxy::render::texel_blocks(galaxy::render::TexelFormat::Bc7) &&
               galaxy::render::texel_row_bytes(galaxy::render::TexelFormat::Bc7, 9u) == 48u &&
               galaxy::render::texel_rows(galaxy::render::TexelFormat::Bc7, 9u) == 3u,
           "BC7 copies by rows of 16-byte blocks");
    expect(galaxy::render::TextureBackend::supports_bc7(), "Direct3D 12 samples BC7");
}

void test_level_bytes() {
    expect(nebula_texture_level_bytes(65536u, 65536u, 1u, NEBULA_TEXTURE_RGBA8) == (std::uint64_t{1} << 34u),
           "65536 x 65536 RGBA8 is 2^34 bytes, not 0");
    expect(nebula_texture_level_bytes(32u, 32u, 6u, NEBULA_TEXTURE_RGBA8) == 4u * (1024u + 256u + 64u + 16u + 4u + 1u),
           "the levels of 32 x 32 RGBA8");
}

// A device restart queues every live image again under its id: each shows its own texture on the new device.
void test_restart(Gpu& gpu) {
    const auto record = [](std::uint32_t side) {
        std::vector<std::byte> bytes(NEBULA_TEXTURE_HEADER + nebula_texture_level_bytes(side, side, 1u, NEBULA_TEXTURE_RGBA8));
        nebula_texture_init(bytes.data(), side, side, 1u, NEBULA_TEXTURE_RGBA8, 0u);
        return bytes;
    };
    std::vector<std::byte> first = record(16u);
    std::vector<std::byte> second = record(32u);
    const auto image_of = [](std::vector<std::byte>& bytes, std::uint32_t side) {
        NebulaTextureImage image{};
        image.bytes = bytes.data();
        image.size = static_cast<std::uint32_t>(bytes.size());
        image.width = side;
        image.height = side;
        image.format = NEBULA_TEXTURE_IMAGE;
        image.levels = 1u;
        return image;
    };
    const auto owner = std::make_unique<TextureStore>();
    TextureStore& store = *owner;
    DeviceGate gate;
    gate.set_device(gpu.device.Get());
    expect(store.initialize(gpu.device.Get(), gate), "store initializes");
    unsigned frame = 0;
    std::vector<std::uint32_t> freed;
    const auto next_frame = [&] {
        if (frame != 0u) {
            gpu.run();
        }
        store.begin_frame(frame++ % 2u, 2u);
        store.backend().set_upload_list(gpu.list.Get());
        if (const auto ops = store.take_ops()) {
            store.apply_ops(*ops, freed);
        }
    };
    const auto shown_width = [&](std::uint32_t id) {
        const TextureHandle handle = store.handle(id);
        return handle.resource != nullptr ? static_cast<std::uint32_t>(handle.resource->GetDesc().Width) : 0u;
    };
    const std::uint32_t first_id = store.register_image(image_of(first, 16u));
    const std::uint32_t second_id = store.register_image(image_of(second, 32u));
    next_frame();
    expect(shown_width(first_id) == 16u && shown_width(second_id) == 32u, "each image shows its own texture");
    gpu.run();
    store.backend().set_upload_list(nullptr);
    store.shutdown();
    store.restart(gpu.device.Get());
    frame = 0u;
    next_frame();
    expect(shown_width(first_id) == 16u && shown_width(second_id) == 32u, "after a device restart each image shows its own texture");
    gpu.run();
    store.backend().set_upload_list(nullptr);
    store.shutdown();
}

// G3.7 (N-1083): cooked images the GPU cannot sample in their block form (ASTC 4x4 on Direct3D 12; widened to RGBA8 while
// dumping) are converted on the load workers, not in register_image. Each texture applied shows its own texels (the
// dumps read the staged level back), several at once; one freed before it was ever applied, its bytes then scribbled
// over, harms nothing; and a store shut down with conversions left waits for them.
void test_load_workers(Gpu& gpu, const std::filesystem::path& root) {
    constexpr std::uint32_t kSide = 64u;
    constexpr std::uint32_t kImages = 6u;
    const std::size_t level = nebula_texture_level_bytes(kSide, kSide, 1u, NEBULA_TEXTURE_ASTC4);
    std::vector<std::vector<std::byte>> records(kImages + 1u);
    for (std::uint32_t i = 0; i <= kImages; ++i) {
        std::vector<std::byte>& bytes = records[i];
        bytes.resize(NEBULA_TEXTURE_HEADER + level);
        nebula_texture_init(bytes.data(), kSide, kSide, 1u, NEBULA_TEXTURE_ASTC4, 0u);
        auto* const record = reinterpret_cast<NebulaTexture*>(bytes.data());
        record->source_format = 14u;  // cooked from the disc
        const std::string name = "LoadTex" + std::to_string(i);
        record->name_hash = name_hash(name.c_str());
        // Blocks of the form the cook writes (texture_blocks.h astc_texels): mode 0x042 (four weight levels), one
        // partition, LDR RGB direct endpoints, the second endpoint the brighter; endpoints and weights from the block's
        // place and the image's number, so each image's texels are its own.
        for (std::size_t k = 0; k < level / 16u; ++k) {
            std::uint64_t half[2] = {0u, 0u};
            const auto put = [&half](std::uint32_t at, std::uint32_t count, std::uint64_t value) {
                for (std::uint32_t n = 0; n < count; ++n) {
                    const std::uint32_t bit = at + n;
                    half[bit / 64u] |= ((value >> n) & 1u) << (bit % 64u);
                }
            };
            put(0u, 11u, 0x042u);
            put(13u, 4u, 8u);
            for (std::uint32_t e = 0; e < 3u; ++e) {
                const std::uint64_t low = (k * 7u + i * 29u + e * 53u) & 0x7Fu;
                put(17u + 16u * e, 8u, low);
                put(25u + 16u * e, 8u, low + 0x80u);
            }
            put(96u, 32u, (k * 2654435761u) ^ (i * 0x9E3779B9u));
            std::byte* const block = bytes.data() + NEBULA_TEXTURE_HEADER + k * 16u;
            for (std::uint32_t b = 0; b < 16u; ++b) {
                block[b] = static_cast<std::byte>(half[b / 8u] >> (8u * (b % 8u)));
            }
        }
    }
    const auto image_of = [&](std::vector<std::byte>& bytes) {
        NebulaTextureImage image{};
        image.bytes = bytes.data();
        image.size = static_cast<std::uint32_t>(bytes.size());
        image.width = kSide;
        image.height = kSide;
        image.format = NEBULA_TEXTURE_IMAGE;
        image.levels = 1u;
        return image;
    };
    const auto owner = std::make_unique<TextureStore>();
    TextureStore& store = *owner;
    DeviceGate gate;
    gate.set_device(gpu.device.Get());
    expect(store.initialize(gpu.device.Get(), gate), "store initializes");
    TexturePackSettings settings{};
    settings.dump = true;
    settings.dumps = root / "load-worker-dumps";
    store.configure_texture_packs(settings);
    unsigned frame = 0;
    std::vector<std::uint32_t> freed;
    const auto next_frame = [&] {
        if (frame != 0u) {
            gpu.run();
        }
        store.begin_frame(frame++ % 2u, 2u);
        store.backend().set_upload_list(gpu.list.Get());
        if (const auto ops = store.take_ops()) {
            store.apply_ops(*ops, freed);
        }
    };
    next_frame();
    std::vector<std::uint32_t> ids;
    for (std::uint32_t i = 0; i < kImages; ++i) {
        ids.push_back(store.register_image(image_of(records[i])));
    }
    // Freed before any frame applied it: its conversion is done or waited for when free_image returns.
    const std::uint32_t gone = store.register_image(image_of(records[kImages]));
    store.free_image(gone);
    for (std::size_t b = NEBULA_TEXTURE_HEADER; b < records[kImages].size(); ++b) {
        records[kImages][b] = std::byte{0xEE};
    }
    next_frame();
    next_frame();
    for (std::uint32_t i = 0; i < kImages; ++i) {
        const TextureHandle handle = store.handle(ids[i]);
        expect(handle.resource != nullptr && handle.resource->GetDesc().Width == kSide, "a converted texture is made");
        galaxy::render::texture_blocks::Texel probe[16];
        expect(galaxy::render::texture_blocks::astc_texels(
                   reinterpret_cast<const std::uint8_t*>(records[i].data()) + NEBULA_TEXTURE_HEADER, probe),
               "the test's blocks are of the cook's form");
        std::vector<RGBA8> expected(std::size_t{kSide} * kSide);
        detail::expand_record_level(NEBULA_TEXTURE_ASTC4,
                                    reinterpret_cast<const std::uint8_t*>(records[i].data()) + NEBULA_TEXTURE_HEADER, kSide,
                                    kSide, expected.data());
        const std::filesystem::path dumped =
            settings.dumps / TexturePacks::kGameId / "Objects" / ("LoadTex" + std::to_string(i) + ".png");
        TexturePackPixels pixels;
        (void)galaxy::test_wait([&] { return load_texture_pack_image(dumped, false, pixels, nullptr); });
        const bool read = load_texture_pack_image(dumped, false, pixels, nullptr) && pixels.width == kSide &&
                          pixels.height == kSide && !pixels.levels.empty() &&
                          pixels.levels[0].size() == expected.size() * 4u;
        expect(read, "a converted texture's dump reads back");
        if (read) {
            expect(std::memcmp(pixels.levels[0].data(), expected.data(), pixels.levels[0].size()) == 0,
                   "a texture converted on the load workers holds its own texels");
        }
    }
    // Conversions waiting at the end: the store's end finishes them before its device goes.
    for (std::uint32_t i = 0; i < kImages; ++i) {
        (void)store.register_image(image_of(records[i]));
    }
    gpu.run();
    store.backend().set_upload_list(nullptr);
    store.shutdown();
    expect(gpu.device->GetDeviceRemovedReason() == S_OK, "device alive after the load workers' textures");
}

// The levels the cook made follow the look: on the card in Enhanced and Ray Traced, not in Original (which reads the
// first alone), and a change of look in play remakes the pictures a few each frame while each draws as it is.
void test_made_levels(Gpu& gpu) {
    const auto record = [](std::uint32_t side, std::uint32_t levels) {
        std::vector<std::byte> bytes(NEBULA_TEXTURE_HEADER + nebula_texture_level_bytes(side, side, levels, NEBULA_TEXTURE_RGBA8));
        nebula_texture_init(bytes.data(), side, side, levels, NEBULA_TEXTURE_RGBA8, NEBULA_TEXTURE_GENERATED_LEVELS);
        reinterpret_cast<NebulaTexture*>(bytes.data())->source_format = 6u;  // cooked from the disc
        return bytes;
    };
    const auto image_of = [](std::vector<std::byte>& bytes, std::uint32_t side) {
        NebulaTextureImage image{};
        image.bytes = bytes.data();
        image.size = static_cast<std::uint32_t>(bytes.size());
        image.width = side;
        image.height = side;
        image.format = NEBULA_TEXTURE_IMAGE;
        image.levels = 1u;
        return image;
    };
    constexpr std::uint32_t kMany = 80u;  // more than one frame remakes
    static_assert(kMany > TextureStore::kFollowPerFrame * 2u);
    std::vector<std::byte> ground = record(64u, 7u);
    std::vector<std::byte> later = record(64u, 7u);
    std::vector<std::vector<std::byte>> many(kMany, record(16u, 5u));
    const auto owner = std::make_unique<TextureStore>();
    TextureStore& store = *owner;
    DeviceGate gate;
    gate.set_device(gpu.device.Get());
    expect(store.initialize(gpu.device.Get(), gate), "made levels: the store initializes");
    store.follow_made_levels(false);
    bool wanted = false;
    unsigned frame = 0;
    std::vector<std::uint32_t> freed;
    const auto next_frame = [&] {
        if (frame != 0u) {
            gpu.run();
        }
        store.begin_frame(frame++ % 2u, 2u);
        store.backend().set_upload_list(gpu.list.Get());
        store.follow_made_levels(wanted);
        if (const auto ops = store.take_ops()) {
            store.apply_ops(*ops, freed);
        }
    };
    const auto frames = [&](unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            next_frame();
        }
    };
    const auto levels = [&](std::uint32_t id) {
        const TextureHandle handle = store.handle(id);
        return handle.resource != nullptr ? static_cast<std::uint32_t>(handle.resource->GetDesc().MipLevels) : 0u;
    };
    const std::uint32_t ground_id = store.register_image(image_of(ground, 64u));
    std::vector<std::uint32_t> ids;
    for (std::vector<std::byte>& bytes : many) {
        ids.push_back(store.register_image(image_of(bytes, 16u)));
    }
    const auto upgraded = [&] {
        std::uint32_t count = 0u;
        for (const std::uint32_t id : ids) {
            count += levels(id) == 5u ? 1u : 0u;
        }
        return count;
    };
    frames(1u);
    expect(levels(ground_id) == 1u && store.handle(ground_id).generated_mips, "Original: the first level alone is on the card");
    expect(upgraded() == 0u && store.budget_stats().made == kMany + 1u && store.budget_stats().made_held == 0u,
           "Original: no picture holds the levels the cook made");

    // The player turns Enhanced or ray tracing on: nothing is ever blank, and no frame remakes everything.
    wanted = true;
    frames(1u);
    expect(levels(ground_id) != 0u && upgraded() <= TextureStore::kFollowPerFrame,
           "the first frame of the change remakes a few, and each draws");
    frames(1u);
    expect(upgraded() < kMany, "the change takes more than a frame or two");
    frames(8u);
    expect(levels(ground_id) == 7u && upgraded() == kMany && store.budget_stats().made_held == kMany + 1u,
           "Enhanced and Ray Traced: every made level is on the card");
    const std::uint32_t later_id = store.register_image(image_of(later, 64u));
    frames(1u);
    expect(levels(later_id) == 7u, "a picture that arrives in Enhanced has its levels at once");

    // And back: the first level alone again.
    wanted = false;
    frames(12u);
    expect(levels(ground_id) == 1u && levels(later_id) == 1u && upgraded() == 0u && store.budget_stats().made_held == 0u,
           "back in Original the made levels leave the card");

    // A picture staged while Original stood and applied after the change is made again too; so is a change undone
    // before its remakes landed.
    std::vector<std::byte> queued = record(64u, 7u);
    const std::uint32_t queued_id = store.register_image(image_of(queued, 64u));
    wanted = true;
    frames(12u);
    expect(levels(queued_id) == 7u && levels(ground_id) == 7u, "a picture staged before the change follows it");
    wanted = false;
    frames(1u);
    wanted = true;
    frames(12u);
    expect(levels(ground_id) == 7u && upgraded() == kMany, "a change undone in flight ends with the levels on the card");
    gpu.run();
    store.backend().set_upload_list(nullptr);
    store.shutdown();
    expect(gpu.device->GetDeviceRemovedReason() == S_OK, "made levels: the device is alive after the remakes");
}

// A sprite's mean colour (TextureStore::mean_colour, the tracer's particle lamps): each texel by its alpha, so a clear
// half adds nothing; worked out again when the image's bytes change; nothing for an id with no image.
void test_mean_colour(Gpu& gpu) {
    const auto owner = std::make_unique<TextureStore>();
    TextureStore& store = *owner;
    DeviceGate gate;
    gate.set_device(gpu.device.Get());
    expect(store.initialize(gpu.device.Get(), gate), "mean colour: the store initializes");
    std::vector<std::uint8_t> texels(8u * 8u * 4u);
    for (std::size_t i = 0; i < 64u; ++i) {
        const bool red = i < 32u;  // the top half opaque red, the bottom clear blue
        texels[i * 4u + 0u] = red ? 240u : 0u;
        texels[i * 4u + 1u] = red ? 120u : 0u;
        texels[i * 4u + 2u] = red ? 0u : 255u;
        texels[i * 4u + 3u] = red ? 255u : 0u;
    }
    NebulaTextureImage image{};
    image.bytes = texels.data();
    image.size = static_cast<std::uint32_t>(texels.size());
    image.width = 8u;
    image.height = 8u;
    image.format = NEBULA_TEXTURE_LINEAR_RGBA8;
    image.levels = 1u;
    const std::uint32_t id = store.register_image(image);
    const std::uint32_t mean = store.mean_colour(id);
    expect(mean >> 24u == 240u && (mean >> 16u & 255u) == 120u && (mean >> 8u & 255u) == 0u,
           "mean colour: the opaque half's colour, the clear half's blue left out");
    expect((mean & 255u) == 128u, "mean colour: alpha the mean coverage");
    std::vector<std::uint8_t> green(texels.size());
    for (std::size_t i = 0; i < 64u; ++i) {
        green[i * 4u + 1u] = 200u;
        green[i * 4u + 3u] = 255u;
    }
    store.update_image(id, green.data(), static_cast<std::uint32_t>(green.size()));
    const std::uint32_t after = store.mean_colour(id);
    expect(after >> 24u == 0u && (after >> 16u & 255u) == 200u && (after & 255u) == 255u, "mean colour: worked out again after an update");
    expect(store.mean_colour(id + 1000u) == 0u, "mean colour: none for an id with no image");
    store.free_image(id);
    expect(store.mean_colour(id) == 0u, "mean colour: none once freed");
}

int main() {
    set_names();
    test_level_bytes();
    test_bc7_records();
    test_categories_off();
    const std::filesystem::path root = galaxy::test_temp_path("nebula-texture-pack-test");
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    test_dds(root);
    test_png(root);
    test_pack_pictures();
    test_sampler_shift();
    test_authored_levels();
    test_texture_blocks();
    test_priority(root);
    test_beside_game_folder(root);
    test_pack_layouts(root);
    test_names_like_levels(root);
#if defined(_WIN32)
    test_names_no_text(root);
#endif
    test_reload(root);
    Gpu gpu;
    if (!gpu.create()) {
        std::cerr << "FAILED: WARP device\n";
        ++failures;
    } else {
        try {
            test_packs(gpu, root);
            test_cache(gpu, root);
            test_judged_once(gpu);
            test_restart(gpu);
            test_load_workers(gpu, root);
            test_mean_colour(gpu);
            test_made_levels(gpu);
        } catch (const std::exception& error) {
            std::cerr << "FAILED: threw: " << error.what() << std::endl;
            ++failures;
        }
    }
    std::error_code error;
    std::filesystem::remove_all(root, error);
    if (failures == 0) {
        std::cout << "texture pack tests passed\n";
    }
    return failures == 0 ? 0 : 1;
}
