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

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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

// Packs added, put in another order, switched off, on again and removed while the game runs, with the pictures of the state
// before still being read and handed over: what is handed over is always whole, and each texture ends with the picture of the
// last pack that has it.
void test_changed_in_play(const std::filesystem::path& root) {
    constexpr std::uint32_t kNames = 18u;
    const std::filesystem::path home = root / "live";
    std::vector<galaxy::textures::TextureName> names;
    for (std::uint32_t i = 0; i < kNames; ++i) {
        galaxy::textures::TextureName row;
        row.name = "Live" + std::to_string(i);
        row.hash = galaxy::textures::name_hash(row.name);
        names.push_back(row);
    }
    galaxy::textures::set_index_for_tests(std::move(names));
    // Pack 0 has the first twelve, pack 1 the last twelve, pack 2 the middle six; each its own texels.
    struct Pack {
        std::uint32_t from, to;
    };
    constexpr Pack kPacks[] = {{0u, 12u}, {6u, 18u}, {6u, 12u}};
    const auto texels = [](std::uint32_t pack, std::uint32_t i) { return picture(16u + i * 4u, 64u, pack * 40u + i); };
    const auto folder = [&home](std::uint32_t pack) { return home / ("pack" + std::to_string(pack)); };
    const auto write_pack = [&](std::uint32_t pack) {
        std::filesystem::create_directories(folder(pack));
        for (std::uint32_t i = kPacks[pack].from; i < kPacks[pack].to; ++i) {
            const std::filesystem::path file = folder(pack) / ("Live" + std::to_string(i));
            const std::vector<std::uint8_t> rgba = texels(pack, i);
            if ((i + pack) % 2u == 0u) {
                expect(write_png(file.string() + ".png", 16u + i * 4u, 64u, rgba.data()), "a live pack's picture is written");
            } else {
                write_dds(file.string() + ".dds", 16u + i * 4u, 64u, rgba);
            }
        }
    };
    struct Change {
        const char* what;
        std::vector<std::uint32_t> packs;  // the last wins
        int gone = -1;                     // this pack's folder is deleted first
        int kind_off = -1;                 // this pack's textures of no kind are switched off: all it has
    };
    const std::vector<Change> changes = {
        {"added", {0u}},          {"a second added", {0u, 1u}},      {"put in another order", {1u, 0u}}, {"a third added", {1u, 0u, 2u}},
        {"one off", {1u, 2u}},    {"on again", {1u, 0u, 2u}},        {"all off", {}},                    {"all on again", {0u, 1u, 2u}},
        {"a kind of texture off", {0u, 1u, 2u}, -1, 2}, {"one removed", {0u, 2u}, 1}, {"the last ones removed", {}}, {"added again", {1u, 0u}},
    };
    // What happens between two changes: nothing, a picture of the state before still being read when the next one's are asked
    // for, or everything handed over.
    enum class Between { Nothing, OneHeld, Settled };
    for (const Between between : {Between::Nothing, Between::OneHeld, Between::Settled}) {
        for (std::uint32_t pack = 0; pack < 3u; ++pack) write_pack(pack);
        std::mutex mutex;
        std::condition_variable woken;
        std::size_t state = 0u;     // the change that is on, counted from 1
        std::size_t held = 0u;      // the last change whose first picture is held back
        std::size_t released = 0u;  // pictures of the changes up to this one go on
        std::vector<std::unique_ptr<std::uint8_t[]>> buffers;
        TexturePacks packs;
        packs.set_stager([&](std::uint64_t size) {
            std::unique_lock<std::mutex> lock(mutex);
            if (between == Between::OneHeld && held < state) {
                const std::size_t mine = held = state;  // the first picture asked for since the change
                woken.notify_all();
                woken.wait(lock, [&released, mine] { return released >= mine; });
            }
            buffers.push_back(std::make_unique<std::uint8_t[]>(size));
            TextureBackend::UploadChunk chunk;
            chunk.cpu_base = buffers.back().get();
            chunk.size = size;
            return chunk;
        });
        TexturePackSettings settings;
        settings.preload = true;
        std::vector<int> has(kNames, -1);  // the pack whose picture came last
        std::uint32_t handed = 0u;
        const auto frame = [&] {
            packs.begin_frame();
            std::vector<std::pair<std::uint32_t, TexturePackPixels>> uploads;
            (void)packs.pump(uploads);
            for (auto& [slot, pixels] : uploads) {
                const std::filesystem::path file = packs.file(slot);
                const std::uint32_t i = static_cast<std::uint32_t>(std::stoul(file.stem().string().substr(4u)));
                const std::uint32_t pack = static_cast<std::uint32_t>(file.parent_path().filename().string().back() - '0');
                const std::uint32_t width = 16u + i * 4u;
                const std::vector<std::uint8_t> want = texels(pack, i);
                bool whole = pixels.staging && pixels.width == width && pixels.height == 64u && pixels.level_count == 7u &&
                             pixels.pitches.size() == 7u && pixels.offsets.size() == 7u;
                for (std::uint32_t y = 0; whole && y < 64u; ++y) {
                    whole = std::memcmp(pixels.staging->cpu_base + pixels.offsets[0] + std::uint64_t{y} * pixels.pitches[0],
                                        want.data() + std::size_t{y} * width * 4u, width * 4u) == 0;
                }
                expect(whole, "changed in play: " + file.filename().string() + " of pack " + std::to_string(pack) + " comes whole");
                has[i] = static_cast<int>(pack);
                ++handed;
                if (i % 2u == 0u) packs.make_resident(slot, TextureReplacement{});  // the others stay on their way
            }
        };
        for (std::size_t at = 0; at < changes.size(); ++at) {
            const Change& change = changes[at];
            // Windows refuses a file a loader has open at that moment: asked again until the whole folder is gone.
            if (change.gone >= 0) {
                const std::filesystem::path gone = folder(static_cast<std::uint32_t>(change.gone));
                expect(galaxy::test_wait([&gone] {
                           std::error_code error;
                           std::filesystem::remove_all(gone, error);
                           return !std::filesystem::exists(gone, error) && !error;
                       }),
                       "changed in play: a pack's folder is deleted");
            }
            if (at + 1u == changes.size()) write_pack(1u);
            settings.packs.clear();
            std::vector<int> want(kNames, -1);
            for (const std::uint32_t pack : change.packs) {
                settings.packs.push_back(folder(pack));
                if (change.kind_off >= 0 && change.packs[static_cast<std::size_t>(change.kind_off)] == pack) continue;
                for (std::uint32_t i = kPacks[pack].from; i < kPacks[pack].to; ++i) want[i] = static_cast<int>(pack);
            }
            settings.pack_categories_off.assign(change.packs.size(), 0u);
            if (change.kind_off >= 0) {
                settings.pack_categories_off[static_cast<std::size_t>(change.kind_off)] =
                    1u << static_cast<unsigned>(galaxy::textures::Category::Other);
            }
            {
                const std::lock_guard<std::mutex> lock(mutex);
                state = at + 1u;
            }
            packs.configure(settings);
            const bool last = at + 1u == changes.size();
            if (between == Between::Nothing && !last) continue;
            if (between == Between::OneHeld) {
                // Until this change's first picture is held, or it has none; then the one held before it is let go, and arrives
                // while this change's textures wait for theirs.
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(change.packs.empty() ? 5 : 2000);
                for (bool waits = true; waits && std::chrono::steady_clock::now() < until;) {
                    frame();
                    std::unique_lock<std::mutex> lock(mutex);
                    waits = !woken.wait_for(lock, std::chrono::milliseconds(1), [&held, &state] { return held == state; });
                }
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    released = last ? state : state - 1u;
                }
                woken.notify_all();
                for (int i = 0; i < 20; ++i) {
                    frame();
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                if (!last) continue;
            }
            std::size_t textures = 0u;
            for (const int pack : want) textures += pack >= 0 ? 1u : 0u;
            const bool settled = galaxy::test_wait([&] {
                frame();
                bool all = packs.stats().names == textures;
                for (std::uint32_t i = 0; i < kNames; ++i) all = all && (want[i] < 0 || has[i] == want[i]);
                return all;
            });
            std::string shown;
            for (std::uint32_t i = 0; i < kNames; ++i) shown += " " + std::to_string(has[i]);
            expect(settled, "changed in play (" + std::to_string(static_cast<int>(between)) + "), " + std::string(change.what) +
                                ": each texture has the last pack's picture (" + std::to_string(packs.stats().names) + " textures," +
                                shown + ")");
        }
        expect(handed >= kNames, "changed in play: pictures were handed over");
        packs.shutdown();
    }
}

// Two changes before the next frame, the first a pack of many files: two loaders read them side by side, and the first is
// done last. The pack chosen last is in use all the same.
void test_last_choice_wins(const std::filesystem::path& root) {
    const std::filesystem::path large = root / "last-choice" / "large";
    const std::filesystem::path little = root / "last-choice" / "little";
    std::filesystem::create_directories(large);
    std::filesystem::create_directories(little);
    for (int i = 0; i < 3000; ++i) std::ofstream(large / ("large" + std::to_string(i) + ".png"), std::ios::binary) << 'x';
    const std::vector<std::uint8_t> texels(16u * 16u * 4u, 90u);
    expect(write_png(little / "Live0.png", 16u, 16u, texels.data()), "the little pack's picture is written");
    TexturePacks packs;
    TexturePackSettings settings;
    const auto in_use = [&packs](std::size_t textures) {
        return galaxy::test_wait([&] {
            packs.begin_frame();
            std::vector<std::pair<std::uint32_t, TexturePackPixels>> uploads;
            (void)packs.pump(uploads);
            return packs.stats().names == textures;
        });
    };
    for (int round = 0; round < 3; ++round) {
        settings.packs = {little};
        packs.configure(settings);
        expect(in_use(1u), "the little pack alone is in use");
        settings.packs = {large};
        packs.configure(settings);
        expect(in_use(0u), "the large pack has none of the game's textures");
        settings.packs = {large, large};
        packs.configure(settings);
        settings.packs = {little};
        packs.configure(settings);
        std::this_thread::sleep_for(std::chrono::milliseconds(400));  // both are read by the next frame
        expect(in_use(1u), "two changes before a frame: the last one's pack is in use");
    }
    packs.shutdown();
}

}  // namespace

int main() {
    const std::filesystem::path root = galaxy::test_temp_path("nebula-pack-pictures");
    std::filesystem::create_directories(root);
    test_mod_picture(root);
    test_preload(root);
    test_changed_in_play(root);
    test_last_choice_wins(root);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    if (failures != 0) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "a pack's pictures in this renderer's library: passed\n";
    return 0;
}
