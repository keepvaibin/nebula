// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The texture packs' disk cache (texture_pack_cache.h), and a pack loaded through it (texture_pack.h).
// --survey <folder> [<table.tsv>]: what becomes of every PNG of a pack, with its quality and times (no test).

#include "galaxy/render/texture_pack.h"
#include "galaxy/test_temp.h"
#include "galaxy/test_wait.h"
#include "galaxy/texture_categories.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace galaxy::render;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

std::size_t files_in(const fs::path& folder) {
    std::error_code error;
    std::size_t n = 0;
    for (auto it = fs::directory_iterator(folder, error); !error && it != fs::directory_iterator(); it.increment(error)) ++n;
    return n;
}

void write_bytes(const fs::path& file, const std::string& bytes) {
    std::ofstream(file, std::ios::binary | std::ios::trunc) << bytes;
}

std::string read_bytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

DecodedTexturePixels cooked_image() {
    DecodedTexturePixels image;
    image.width = 8u;
    image.height = 4u;
    image.format = TexelFormat::Bc7;
    image.levels = {std::vector<std::uint8_t>(32u, 3u), std::vector<std::uint8_t>(16u, 4u), std::vector<std::uint8_t>(16u, 5u),
                    std::vector<std::uint8_t>(16u, 6u)};
    return image;
}

void test_entries(const fs::path& root) {
    const fs::path source = root / "a.png", folder = root / "cache";
    write_bytes(source, "picture");
    TexturePackCache cache;
    const fs::path sources[] = {source};
    constexpr BlockForms kForms{true, true, false};
    expect(cache.key(sources, kForms).file.empty(), "without a folder there is no entry");
    cache.set_folder(folder);
    const TexturePackCache::Key key = cache.key(sources, kForms);
    DecodedTexturePixels out;
    expect(!key.file.empty() && cache.read(key, out) == TexturePackCache::Found::None, "nothing yet");
    const DecodedTexturePixels image = cooked_image();
    cache.write(key, &image);
    expect(files_in(folder) == 1u, "one file, the temporary one renamed");
    expect(cache.read(key, out) == TexturePackCache::Found::Cooked && out.width == 8u && out.height == 4u &&
               out.format == TexelFormat::Bc7 && out.levels == image.levels,
           "what was written is read");
    expect(cache.key(sources, BlockForms{false, false, true}).stamp != key.stamp, "another GPU's forms: another stamp");

    // Cut, damaged and foreign files are refused.
    const std::string whole = read_bytes(key.file);
    const auto refused = [&](const std::string& bytes, const char* message) {
        write_bytes(key.file, bytes);
        DecodedTexturePixels none;
        expect(cache.read(key, none) == TexturePackCache::Found::None && none.levels.empty(), message);
    };
    refused(whole.substr(0, whole.size() - 1u), "a cut entry");
    refused(whole.substr(0, 20u), "a cut header");
    std::string bad = whole;
    bad.back() = static_cast<char>(bad.back() ^ 1);
    refused(bad, "a damaged level");
    bad = whole;
    bad[17] = static_cast<char>(bad[17] ^ 8);  // the width
    refused(bad, "a damaged header");
    refused("not an entry at all, but long enough to hold a header of one, and more than that", "a foreign file");

    cache.write(key, nullptr);
    expect(cache.read(key, out) == TexturePackCache::Found::Kept, "a picture that stays RGBA8 is remembered");

    // A changed file is another stamp under the same name: the entry is made again.
    write_bytes(source, "another picture");
    const TexturePackCache::Key changed = cache.key(sources, kForms);
    expect(changed.file == key.file && changed.stamp != key.stamp && cache.read(changed, out) == TexturePackCache::Found::None,
           "a changed source");
    write_bytes(source, "picture");
    fs::last_write_time(source, fs::file_time_type::clock::now() + std::chrono::hours(2));
    expect(cache.key(sources, kForms).stamp != key.stamp, "a source written again, as long as before");

    // Several writers of the same entry leave one whole file.
    std::vector<std::thread> writers;
    for (int i = 0; i < 4; ++i) {
        writers.emplace_back([&] {
            for (int k = 0; k < 25; ++k) cache.write(key, &image);
        });
    }
    for (auto& writer : writers) writer.join();
    expect(cache.read(key, out) == TexturePackCache::Found::Cooked && out.levels == image.levels && files_in(folder) == 1u,
           "writers side by side");
}

void test_prune(const fs::path& root) {
    const fs::path folder = root / "pruned";
    fs::create_directories(folder / "kept-folder");
    TexturePackCache cache;
    cache.set_folder(folder);
    const auto now = fs::file_time_type::clock::now();
    const auto file = [&](const char* name, int hours) {
        write_bytes(folder / name, std::string(1000, 'x'));
        fs::last_write_time(folder / name, now - std::chrono::hours(hours));
    };
    file("old.ntp", 30);
    file("middle.ntp", 20);
    file("new.ntp", 10);
    file("notes.txt", 90);
    file("left.ntp-part", 5);
    file("writing.ntp-part", 0);
    cache.prune_to(2000u);
    expect(!fs::exists(folder / "old.ntp") && fs::exists(folder / "middle.ntp") && fs::exists(folder / "new.ntp"),
           "the longest unused entry leaves first");
    expect(!fs::exists(folder / "left.ntp-part") && fs::exists(folder / "writing.ntp-part"), "a temporary file left behind leaves");
    expect(fs::exists(folder / "notes.txt") && fs::exists(folder / "kept-folder"), "what is not the cache's stays");
}

// The pack's PNGs as the renderer gets them, from the files and then from the cache.
void test_pack(const fs::path& root) {
    using galaxy::textures::Category;
    const auto row = [](const char* name, Category category) {
        galaxy::textures::TextureName out;
        out.name = name;
        out.hash = galaxy::textures::name_hash(name);
        out.category = category;
        return out;
    };
    galaxy::textures::set_index_for_tests(
        {row("Wall", Category::Objects), row("Count", Category::Hud), row("Short", Category::Objects)});
    const fs::path pack = root / "pack" / TexturePacks::kGameId;
    fs::create_directories(pack);
    const std::vector<std::uint8_t> grey(64u * 64u * 4u, 0x90u);
    for (const char* name : {"Wall.png", "Count.png", "Short.png"}) expect(write_png(pack / name, 64u, 64u, grey.data()), "PNG written");
    // A lower level of a wrong size.
    expect(write_png(pack / "Short_mip1.png", 16u, 16u, grey.data()), "odd mip written");

    // `cooked`: the files the cache holds before the packs are let go of.
    const auto load = [&](const char* name, std::size_t cooked = 0u) {
        TexturePacks packs;
        packs.set_block_forms({true, true, false});
        packs.set_cache_folder(root / "cooked");
        TexturePackSettings settings;
        settings.packs = {root / "pack"};
        settings.budget_bytes = 64ull << 20;
        packs.configure(settings);
        std::vector<std::pair<std::uint32_t, TexturePackPixels>> uploads;
        std::uint32_t slot = TexturePacks::kNone;
        (void)galaxy::test_wait([&] {
            packs.begin_frame();
            (void)packs.pump(uploads);
            if (slot == TexturePacks::kNone) {
                slot = packs.find(galaxy::textures::name_hash(name));
                if (slot != TexturePacks::kNone) packs.add_user(slot);
            }
            return !uploads.empty();
        });
        (void)galaxy::test_wait([&] { return cooked == 0u || files_in(root / "cooked") >= cooked; });
        return uploads.empty() ? TexturePackPixels{} : std::move(uploads.front().second);
    };
    const TexturePackPixels first = load("Wall", 1u);
    expect(first.format == TexelFormat::Rgba8 && first.levels.size() == 7u, "a pack's PNG arrives as it is the first time");
    expect(files_in(root / "cooked") == 1u, "and is cooked into the cache afterwards");
    const TexturePackPixels again = load("Wall");
    expect(again.format == TexelFormat::Bc7 && again.levels.size() == 7u, "the next load has it as BC7");
    // The HUD's and one with a lower level of a wrong size are not cooked. A cooked one is loaded beside each and waited
    // for; an encoder's time later the cache still holds that one alone.
    for (const char* name : {"Count", "Short"}) {
        const fs::path one = root / name, cooked = root / (std::string(name) + "-cooked");
        fs::create_directories(one / TexturePacks::kGameId);
        for (const fs::directory_entry& entry : fs::directory_iterator(pack)) {
            const std::string stem = entry.path().stem().string();
            if (stem == "Wall" || stem == name || stem == std::string(name) + "_mip1") {
                fs::copy_file(entry.path(), one / TexturePacks::kGameId / entry.path().filename());
            }
        }
        TexturePacks packs;
        packs.set_block_forms({true, true, false});
        packs.set_cache_folder(cooked);
        TexturePackSettings settings;
        settings.packs = {one};
        settings.preload = true;
        settings.budget_bytes = 64ull << 20;
        packs.configure(settings);
        std::vector<std::pair<std::uint32_t, TexturePackPixels>> uploads;
        std::size_t arrived = 0;
        (void)galaxy::test_wait([&] {
            packs.begin_frame();
            (void)packs.pump(uploads);
            arrived += uploads.size();
            uploads.clear();
            return arrived == 2u && files_in(cooked) >= 1u;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        expect(arrived == 2u && files_in(cooked) == 1u,
               name == std::string("Count") ? "the HUD's is not cooked" : "one with a lower level of a wrong size is not cooked");
    }
}

int survey(const fs::path& folder, const fs::path& table) {
    std::ofstream out;
    if (!table.empty()) out.open(table);
    out << "file\twidth\theight\tform\tpsnr\talpha_psnr\tcoverage\tgradient\tdecode_ms\tencode_ms\twrite_ms\tread_ms\n";
    TexturePackCache cache;
    const fs::path cooked = galaxy::test_temp_path("nebula-texture-pack-survey");
    for (const BlockForms forms : {BlockForms{true, true, false}, BlockForms{false, false, true}}) {
        std::map<std::string, std::pair<std::uint64_t, std::uint64_t>> counts;  // files, bytes
        double decode = 0.0, encode = 0.0, write = 0.0, again = 0.0;
        std::uint64_t cooked_bytes = 0;
        fs::remove_all(cooked);
        cache.set_folder(cooked);
        std::uint64_t before = 0, after = 0;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder)) {
            const fs::path& file = entry.path();
            const std::string stem = file.stem().string();
            if (file.extension() != ".png" || stem.find("_mip") != std::string::npos) continue;
            const auto start = std::chrono::steady_clock::now();
            DecodedTexturePixels image;
            if (!load_texture_pack_image(file, false, image, nullptr)) continue;
            const auto read = std::chrono::steady_clock::now();
            std::uint64_t rgba = 0;
            for (const auto& level : image.levels) rgba += level.size();
            PackQuality quality;
            const std::uint32_t width = image.width, height = image.height;
            const bool smaller = compress_texture_pack_pixels(image, forms, &quality);
            const auto done = std::chrono::steady_clock::now();
            const fs::path sources[] = {file};
            const TexturePackCache::Key key = cache.key(sources, forms);
            cache.write(key, smaller ? &image : nullptr);
            const auto wrote = std::chrono::steady_clock::now();
            DecodedTexturePixels back;
            const bool hit = cache.read(cache.key(sources, forms), back) == TexturePackCache::Found::Cooked;
            const auto reread = std::chrono::steady_clock::now();
            if (hit != smaller) std::cout << "  not read back: " << file.string() << '\n';
            const double w = std::chrono::duration<double, std::milli>(wrote - done).count();
            // What is kept as RGBA8 is decoded again.
            const double r = std::chrono::duration<double, std::milli>(reread - wrote).count() +
                             (smaller ? 0.0 : std::chrono::duration<double, std::milli>(read - start).count());
            write += w;
            again += r;
            if (smaller) {
                for (const auto& level : image.levels) cooked_bytes += level.size();
            }
            const double d = std::chrono::duration<double, std::milli>(read - start).count();
            const double e = std::chrono::duration<double, std::milli>(done - read).count();
            std::uint64_t bytes = 0;
            for (const auto& level : image.levels) bytes += level.size();
            const char* form = smaller ? (forms.bc7 ? "bc7" : "565") : width % 4u != 0u || height % 4u != 0u ? "rgba8-size" : "rgba8-kept";
            auto& count = counts[form];
            ++count.first;
            count.second += rgba;
            decode += d;
            encode += e;
            before += rgba;
            after += bytes;
            out << file.lexically_relative(folder).string() << '\t' << width << '\t' << height << '\t' << form << '\t' << quality.psnr
                << '\t' << quality.alpha_psnr << '\t' << quality.coverage << '\t' << quality.gradient << '\t' << d << '\t' << e << '\t' << w << '\t' << r << '\n';
        }
        std::cout << (forms.bc7 ? "BC7" : "565") << ": rgba8 " << (before >> 20u) << " MB, after " << (after >> 20u)
                  << " MB, decode " << decode / 1000.0 << " s, encode " << encode / 1000.0 << " s, cache write " << write / 1000.0 << " s, second load "
                  << again / 1000.0 << " s, cache " << (cooked_bytes >> 20u) << " MB\n";
        for (const auto& [form, count] : counts) {
            std::cout << "  " << form << ": " << count.first << " textures, " << (count.second >> 20u) << " MB as rgba8\n";
        }
    }
    std::error_code error;
    fs::remove_all(cooked, error);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 2 && std::string(argv[1]) == "--survey") return survey(argv[2], argc > 3 ? argv[3] : "");
    const fs::path root = galaxy::test_temp_path("nebula-texture-pack-cache-test");
    fs::remove_all(root);
    fs::create_directories(root);
    try {
        test_entries(root);
        test_prune(root);
        test_pack(root);
    } catch (const std::exception& error) {
        std::cerr << "FAILED: threw: " << error.what() << std::endl;
        ++failures;
    }
    std::error_code error;
    fs::remove_all(root, error);
    if (failures == 0) std::cout << "texture pack cache tests passed\n";
    return failures == 0 ? 0 : 1;
}
