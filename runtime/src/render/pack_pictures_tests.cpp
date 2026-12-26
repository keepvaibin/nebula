// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A texture pack's and a mod's pictures through one renderer's library, the way its program loads them: built once for each
// renderer of the program folder, because the decoder they share is built once for all of them (galaxy_picture_codecs). No
// device: the upload buffers are plain memory.

#include "galaxy/render/picture_codecs.h"
#include "galaxy/render/texture_pack.h"
#include "galaxy/test_temp.h"
#include "galaxy/test_wait.h"
#include "galaxy/texture_categories.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

using namespace galaxy::render;

namespace {

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

std::vector<std::uint8_t> picture(std::uint32_t width, std::uint32_t height, std::uint32_t seed) {
    std::vector<std::uint8_t> rgba(std::size_t{width} * height * 4u);
    for (std::size_t i = 0; i < rgba.size(); ++i) rgba[i] = static_cast<std::uint8_t>(i * 7u + seed);
    return rgba;
}

// A 32-bit BGRA DDS of one level: decoded, not copied whole.
void write_dds(const std::filesystem::path& file, std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& rgba) {
    std::vector<std::uint8_t> bytes(128u, 0u);
    const auto word = [&bytes](std::size_t at, std::uint32_t value) { std::memcpy(bytes.data() + at, &value, 4u); };
    std::memcpy(bytes.data(), "DDS ", 4u);
    word(4u, 124u);
    word(12u, height);
    word(16u, width);
    word(28u, 1u);
    word(76u, 32u);
    word(80u, 0x41u);
    word(88u, 32u);
    word(92u, 0x00FF0000u);
    word(96u, 0x0000FF00u);
    word(100u, 0x000000FFu);
    word(104u, 0xFF000000u);
    for (std::size_t i = 0; i < rgba.size(); i += 4u) bytes.insert(bytes.end(), {rgba[i + 2u], rgba[i + 1u], rgba[i], rgba[i + 3u]});
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// An icon or banner of the Mods page, with no pack on. The object lies between guards: a decoder that writes it by another
// layout than this library's reaches past it.
void test_mod_picture(const std::filesystem::path& root) {
    const std::vector<std::uint8_t> icon = picture(64u, 48u, 3u);
    expect(write_png(root / "icon.png", 64u, 48u, icon.data()), "the icon is written");
    struct {
        std::uint64_t before = 0x1122334455667788ull;
        DecodedTexturePixels pixels;
        std::uint64_t after = 0x8877665544332211ull;
    } held;
    for (int round = 0; round < 3; ++round) {
        std::string error;
        expect(load_mod_picture(root / "icon.png", 4096u, held.pixels, &error), "the icon is read: " + error);
        expect(held.pixels.width == 64u && held.pixels.height == 48u && held.pixels.levels.size() == 7u &&
                   held.pixels.levels[0] == icon,
               "the icon's texels and levels");
        expect(held.pixels.format == TexelFormat::Rgba8 && held.pixels.rows(1u) == 24u && held.pixels.row_bytes(1u) == 128u,
               "the rows of its second level");
    }
    expect(held.before == 0x1122334455667788ull && held.after == 0x8877665544332211ull, "nothing beside the picture is written");
}

// Every picture of a pack preloaded through the loader threads into upload buffers: each level at the offset and pitch this
// renderer copies it from.
void test_preload(const std::filesystem::path& root) {
    constexpr std::uint32_t kPictures = 24u;
    const std::filesystem::path pack = root / "pack" / "textures";
    std::filesystem::create_directories(pack);
    std::vector<galaxy::textures::TextureName> names;
    std::vector<std::vector<std::uint8_t>> firsts;
    for (std::uint32_t i = 0; i < kPictures; ++i) {
        const std::string name = "Picture" + std::to_string(i);
        galaxy::textures::TextureName row;
        row.name = name;
        row.hash = galaxy::textures::name_hash(name);
        names.push_back(row);
        const std::uint32_t width = 20u + i * 4u;
        const std::uint32_t height = 64u + i;
        firsts.push_back(picture(width, height, i));
        if (i % 2u == 0u) {
            expect(write_png(pack / (name + ".png"), width, height, firsts.back().data()), "a picture is written");
        } else {
            write_dds(pack / (name + ".dds"), width, height, firsts.back());
        }
    }
    galaxy::textures::set_index_for_tests(std::move(names));

    std::mutex mutex;
    std::vector<std::unique_ptr<std::uint8_t[]>> buffers;
    TexturePacks packs;
    packs.set_stager([&](std::uint64_t size) {
        const std::lock_guard<std::mutex> lock(mutex);
        buffers.push_back(std::make_unique<std::uint8_t[]>(size));
        TextureBackend::UploadChunk chunk;
        chunk.cpu_base = buffers.back().get();
        chunk.size = size;
        return chunk;
    });
    TexturePackSettings settings;
    settings.preload = true;
    settings.packs = {pack};
    packs.configure(settings);
    std::uint32_t seen = 0;
    const bool all = galaxy::test_wait([&] {
        packs.begin_frame();
        std::vector<std::pair<std::uint32_t, TexturePackPixels>> uploads;
        (void)packs.pump(uploads);
        for (auto& [slot, pixels] : uploads) {
            const std::string name = packs.file(slot).stem().string();
            const std::uint32_t i = static_cast<std::uint32_t>(std::stoul(name.substr(7u)));
            const std::uint32_t width = 20u + i * 4u;
            const std::uint32_t height = 64u + i;
            ++seen;
            expect(pixels.width == width && pixels.height == height && pixels.staging && pixels.level_count == 7u &&
                       pixels.offsets.size() == 7u && pixels.pitches.size() == 7u && pixels.levels.empty(),
                   name + " comes staged, with its size and levels");
            if (!pixels.staging || pixels.pitches.size() != 7u || pixels.offsets.size() != 7u) continue;
            expect(pixels.pitches[0] % TextureBackend::kPitchAlignment == 0u && pixels.pitches[0] >= width * 4u &&
                       pixels.offsets[1] % TextureBackend::kPlacementAlignment == 0u &&
                       pixels.offsets[1] >= std::uint64_t{pixels.pitches[0]} * height,
                   name + " lies as this renderer copies it");
            bool same = true;
            for (std::uint32_t y = 0; y < height; ++y) {
                same = same && std::memcmp(pixels.staging->cpu_base + pixels.offsets[0] + std::uint64_t{y} * pixels.pitches[0],
                                           firsts[i].data() + std::size_t{y} * width * 4u, width * 4u) == 0;
            }
            expect(same, name + " has its own texels");
        }
        return seen >= kPictures;
    });
    expect(all && seen == kPictures, "every picture is handed out once: " + std::to_string(seen));
    expect(packs.stats().load_failures == 0u, "no load fails");
    packs.shutdown();
}

}  // namespace

int main() {
    const std::filesystem::path root = galaxy::test_temp_path("nebula-pack-pictures");
    std::filesystem::create_directories(root);
    test_mod_picture(root);
    test_preload(root);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    if (failures != 0) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "a pack's pictures in this renderer's library: passed\n";
    return 0;
}
