// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pictures without their dither in what the raster draws (clean_pictures.h): the Ray Traced look's lists name them, the
// Original and Enhanced looks' lists stay the disc's, slot for slot; a texture pack's picture is never replaced.

#include "render/core/clean_pictures.h"
#include "render/core/texture_lists.h"

#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace {

using galaxy::render::core::CleanPictures;
using galaxy::render::core::TextureLists;
using galaxy::render::core::drawn_picture;
using galaxy::render::core::only_the_picture_differs;
using galaxy::render::core::pictures_revision;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

struct Entry {
    std::uint32_t texture = 0u;
};
struct Table {
    std::vector<Entry> list;
    std::uint32_t count = 0u;
    std::vector<std::uint32_t> sampler_slots;
    std::uint64_t textures_revision = ~0ull;
    std::uint32_t samplers_generation = 0u;
    TextureLists::Place list_place{};
    std::vector<std::uint32_t> list_pairs;
    bool has_target = false;
    std::uint64_t walk_stamp = 0u;
    std::uint64_t lists = 0u;
    std::uint32_t list_first = 0u;
    galaxy::render::core::BoundMarks bound{};
};

struct Picture {
    std::uint32_t slot = 0u;
    bool resource = false;
};

// The renderer as the walk asks it (RenderCore::walk_tables, RenderCore::drawn_picture): a texture's slot is its id and 100,
// and its sampler's too, so a sampler made for another picture shows.
struct Core {
    using Handle = Picture;
    CleanPictures clean;
    bool is_traced = false;
    std::set<std::uint64_t> packs;              // names the texture packs replace
    std::uint64_t pack_key = 0u;                // and their number
    std::map<std::uint64_t, std::uint32_t> up;  // the copies the store holds: hash, texture
    std::uint64_t store_revision = 3u, serial = 1u;
    std::vector<std::unique_ptr<std::uint32_t[]>> memory;

    [[nodiscard]] bool traced() const { return is_traced; }
    [[nodiscard]] bool replaced(std::uint64_t name) const { return packs.contains(name); }
    [[nodiscard]] std::uint32_t loaded(std::uint64_t picture) const { return up.contains(picture) ? up.at(picture) : 0u; }

    [[nodiscard]] std::uint64_t walk() const { return serial; }
    [[nodiscard]] static std::uint64_t state() { return 1u; }
    [[nodiscard]] static std::uint32_t generation() { return 1u; }
    [[nodiscard]] std::uint64_t revision() {
        clean.packs(pack_key);
        return pictures_revision(store_revision, clean.changes(), is_traced);
    }
    [[nodiscard]] static bool is_target(std::uint32_t texture) { return (texture & 0x80000000u) != 0u; }
    Picture handle(std::uint32_t texture) { return Picture{drawn_picture(clean, *this, texture) + 100u, true}; }
    [[nodiscard]] static std::uint32_t texture_slot(const Picture& picture) { return picture.resource ? picture.slot : 0u; }
    [[nodiscard]] static std::uint32_t sampler_slot(const Entry&, const Picture& picture) { return picture.slot; }
    [[nodiscard]] static std::uint32_t target_slot(std::uint32_t) { return 0u; }
    [[nodiscard]] static std::uint64_t completed() { return 0u; }
    [[nodiscard]] static std::uint64_t submitted() { return 0u; }
    TextureLists::Chunk make(std::uint32_t count) {
        memory.push_back(std::make_unique<std::uint32_t[]>(std::size_t{count} * 2u));
        return TextureLists::Chunk{memory.back().get(), std::uint64_t{memory.size()} << 32, count};
    }

    TextureLists lists;
    galaxy::render::core::TargetSlots targets;
    std::vector<Picture> handles;
    std::vector<std::uint32_t> pairs;
    // The next walk's list of `table`: {texture slot, sampler} pairs as a program reads them.
    std::vector<std::uint32_t> drawn(Table& table) {
        ++serial;
        std::uint32_t first = 0u;
        check(galaxy::render::core::walk_list(table, *this, lists, targets, handles, pairs, first), "the list walks");
        const std::uint32_t* const at = memory[table.list_place.chunk].get() + std::size_t{table.list_place.first} * 2u;
        return {at, at + std::size_t{table.count} * 2u};
    }
};

constexpr std::uint64_t kSky = 0x1111u, kFloor = 0x2222u, kSkyCopy = 0xAAAAu, kFloorCopy = 0xBBBBu;
constexpr std::uint64_t kSkyName = 0x51u, kFloorName = 0x52u;

// Texture 1 the sky's picture, 2 the floor's, 3 one the game made, 4 the sky's under another model.
Table a_room(Core& core) {
    core.clean.note(1u, kSky, kSkyName);
    core.clean.note(2u, kFloor, kFloorName);
    core.clean.note(3u, 0u, 0u);
    core.clean.note(4u, kSky, kSkyName);
    Table table;
    table.list = {Entry{1u}, Entry{2u}, Entry{3u}, Entry{4u}};
    table.count = 4u;
    return table;
}
using List = std::vector<std::uint32_t>;
const List kDisc{101u, 101u, 102u, 102u, 103u, 103u, 104u, 104u};

void test_the_look_decides() {
    Core core;
    Table table = a_room(core);
    core.clean.add(kSky, kSkyCopy);
    core.up[kSkyCopy] = 40u;
    check(core.drawn(table) == kDisc, "Original and Enhanced draw the disc's pictures, a copy loaded or not");
    const std::uint64_t written = core.lists.writes();
    check(core.drawn(table) == kDisc && core.lists.writes() == written, "and write nothing for it");
    core.is_traced = true;
    check(core.drawn(table) == List{140u, 140u, 102u, 102u, 103u, 103u, 140u, 140u}, "Ray Traced draws the copy wherever the picture is drawn");
    core.is_traced = false;
    check(core.drawn(table) == kDisc, "the look changed in play: the disc's pictures and their samplers again");
}

void test_only_what_is_there() {
    Core core;
    core.is_traced = true;
    Table table = a_room(core);
    check(core.drawn(table) == kDisc, "no copy known");
    core.clean.add(kSky, kSkyCopy);
    check(core.drawn(table) == kDisc, "a copy that has no image yet is not drawn");
    core.up[kSkyCopy] = 40u;
    ++core.store_revision;
    check(core.drawn(table)[0] == 140u, "it is from the walk it is there");
    core.clean.add(kSky, kSkyCopy);  // a second model with it
    core.clean.remove(kSky, kSkyCopy);
    check(core.drawn(table)[0] == 140u, "one of its two models went");
    core.clean.remove(kSky, kSkyCopy);
    check(core.drawn(table) == kDisc, "the last one went");
    core.clean.remove(kSky, kSkyCopy);
    core.clean.add(kFloor, kFloorCopy);
    core.up[kFloorCopy] = 41u;
    check(core.drawn(table)[2] == 141u, "the floor's came");
    core.clean.clear();
    check(core.drawn(table) == kDisc, "a new device knows none until the models are told again");
}

// A list's second draw of a walk names its textures again: a target among them (a mirror drawn twice), a movie's planes.
void test_a_target_is_no_picture() {
    Core core;
    (void)a_room(core);
    core.clean.add(kSky, kSkyCopy);
    core.up[kSkyCopy] = 40u;
    core.is_traced = true;
    check(drawn_picture(core.clean, core, 0x80000000u) == 0x80000000u && drawn_picture(core.clean, core, 0xFFFFFFFEu) == 0xFFFFFFFEu,
          "a target stays itself, and no list grows to its number");
    check(drawn_picture(core.clean, core, 0x7FFFFF00u) == 0x7FFFFF00u && drawn_picture(core.clean, core, 0x7FFFFF02u) == 0x7FFFFF02u,
          "nor to a movie's");
    check(drawn_picture(core.clean, core, 1u) == 40u, "and the disc's picture beside it still takes its copy");
}

void test_a_texture_pack_wins() {
    Core core;
    core.is_traced = true;
    Table table = a_room(core);
    core.clean.add(kSky, kSkyCopy);
    core.clean.add(kFloor, kFloorCopy);
    core.up = {{kSkyCopy, 40u}, {kFloorCopy, 41u}};
    core.packs = {kSkyName};
    check(core.drawn(table) == List{101u, 101u, 141u, 141u, 103u, 103u, 104u, 104u}, "a pack's picture stays, the others are clean");
    core.packs = {kSkyName, kFloorName};
    core.pack_key = 2u;
    check(core.drawn(table) == kDisc, "a pack for both, known while the scene stands: no sampler of the copy stays");
}

// The tables a draw binds on a device without the array of every texture are made again when the look or a copy changes.
void test_bound_tables_follow() {
    Core core;
    Table table = a_room(core);
    const auto now = [&] {
        galaxy::render::core::BoundNow at;
        at.textures_revision = core.revision();
        at.samplers_generation = 1u;
        return at;
    };
    note_bound_textures(table, false, now());
    note_bound_samplers(table, now());
    check(!bound_need(table, true, true, now()).any(), "nothing changed");
    core.is_traced = true;
    check(bound_need(table, true, true, now()).textures, "the look changed");
    note_bound_textures(table, false, now());
    core.clean.add(kSky, kSkyCopy);
    check(bound_need(table, true, true, now()).textures, "a copy came");
    note_bound_textures(table, false, now());
    core.clean.remove(kSky, kSkyCopy);
    check(bound_need(table, true, true, now()).textures, "it went");
    note_bound_textures(table, false, now());
    core.pack_key = 1u;
    check(bound_need(table, true, true, now()).textures, "a pack may replace one of them");
    note_bound_textures(table, false, now());
    check(!bound_need(table, true, true, now()).any(), "once each");
}

// Of the file's two kinds of made pictures only the clean copy may be drawn in the place of the disc's.
void test_a_finished_picture_is_none() {
    using galaxy::pbr::kNoTexture;
    galaxy::pbr::SurfaceRecord plain{};
    for (std::uint32_t k = 0u; k < 16u; ++k) {
        plain.words[k] = 0x01010101u * k;
    }
    plain.words[11] = 0x00100000u | 7u;
    plain.words[14] = kNoTexture;
    galaxy::pbr::SurfaceRecord made = plain;
    made.words[11] = 0x00100000u | 9u;
    check(only_the_picture_differs(made, plain), "the picture alone");
    made.words[14] = 9u;
    check(!only_the_picture_differs(made, plain), "a light that the plain one has not");
    plain.words[14] = 7u;
    check(only_the_picture_differs(made, plain), "a light laid by the same picture");
    made.words[0] ^= 1u;
    check(!only_the_picture_differs(made, plain), "another gain: a finished picture, its painted light out");
    made = plain;
    made.words[11] = 0x01800000u | 9u;
    check(!only_the_picture_differs(made, plain), "a picture over several tiles");
    made.words[11] = plain.words[11] = kNoTexture;
    check(!only_the_picture_differs(made, plain), "no picture at all");
}

}  // namespace

int main() {
    test_the_look_decides();
    test_only_what_is_there();
    test_a_target_is_no_picture();
    test_a_texture_pack_wins();
    test_bound_tables_follow();
    test_a_finished_picture_is_none();
    if (failures == 0) {
        std::printf("clean pictures: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
