// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "retro_achievements_memory.h"

#include <algorithm>
#include <array>
#include <cstring>

// Where each value comes from (docs/engine/retro-memory.md): the static root's address from RMGE01's main.dol
// (main at 0x803994D0 keeps the GameSystem it makes at -0x3A78(r13), r13 = 0x806A4CA0), the offsets from the
// decompilation's headers for the console's program.

namespace galaxy::retro {
namespace {

enum Object : unsigned {
    kSystem, kDirector, kScene, kSaveSequence, kUserFile, kHolder, kStatus, kTemporary, kAllGalaxies, kGalaxyList,
    kFlagChecker, kFlagStorage, kBitArray, kFlagBytes, kValueChecker, kValues, kGalaxy, kName, kObjects
};

struct Shape {
    const char* name;
    std::uint32_t address;  // made up, in MEM2 (0x90000000), where the console keeps its heap
    std::uint32_t size;
};
// kGalaxy and kName: one of each a galaxy, kStride apart.
constexpr std::uint32_t kStride = 0x40u;
constexpr std::array<Shape, kObjects> kShapes{{
    {"GameSystem", 0x10100000u, 0x3Cu},
    {"GameSequenceDirector", 0x10100100u, 0x10u},
    {"GameSystemSceneController", 0x10100200u, 0x4Cu},
    {"SaveDataHandleSequence", 0x10100300u, 0x48u},
    {"UserFile", 0x10100400u, 0x10u},
    {"GameDataHolder", 0x10100500u, 0x38u},
    {"GameDataPlayerStatus", 0x10100600u, 0x10u},
    {"GameDataTemporaryInGalaxy", 0x10100700u, 0x58u},
    {"GameDataAllGalaxyStorage", 0x10100800u, 0x18u},
    {"galaxy list", 0x10100900u, 4u * NEBULA_RETRO_GALAXIES},
    {"GameEventFlagChecker", 0x10100B00u, 0x08u},
    {"GameEventFlagStorage", 0x10100B10u, 0x08u},
    {"BitArray", 0x10100B20u, 0x08u},
    {"event flag bytes", 0x10100C00u, NEBULA_RETRO_FLAG_BYTES},
    {"GameEventValueChecker", 0x10100D00u, 0x0Cu},
    {"event values", 0x10100E00u, 2u * NEBULA_RETRO_VALUES},
    {"GameDataSomeGalaxyStorage", 0x10101000u, 0x1Cu},
    {"galaxy name", 0x10102000u, sizeof(NebulaRetroGalaxy::name)},
}};

// A pointer as the console holds it, to `object` (the i-th for the galaxies').
constexpr std::uint32_t pointer_to(Object object, std::uint32_t index = 0u) {
    return 0x80000000u + kShapes[object].address + index * kStride;  // 0x1... + 0x8... = 0x9... (MEM2)
}
static_assert(pointer_to(kSystem) == 0x90100000u);

using Value = std::uint32_t (*)(const NebulaRetroState&, std::uint32_t index);
using Text = const char* (*)(const NebulaRetroState&, std::uint32_t index);
using Count = std::uint32_t (*)(const NebulaRetroState&);

struct Row {
    Object object;
    std::uint32_t offset;
    std::uint32_t size;  // of one element
    const char* what;
    Value value = nullptr;
    Text text = nullptr;
    Count elements = nullptr;  // an array: element i at offset + i * size
};

std::uint32_t galaxies(const NebulaRetroState& s) { return std::min(s.galaxy_count, NEBULA_RETRO_GALAXIES); }
std::uint32_t flag_bits(const NebulaRetroState& s) { return std::min(s.flag_bits, NEBULA_RETRO_FLAG_BYTES * 8u); }
std::uint32_t values(const NebulaRetroState& s) { return std::min(s.value_count, NEBULA_RETRO_VALUES); }

#define NUMBER(expression) [](const NebulaRetroState& s, std::uint32_t i) -> std::uint32_t { (void)s; (void)i; return static_cast<std::uint32_t>(expression); }
#define TEXT(expression) [](const NebulaRetroState& s, std::uint32_t i) -> const char* { (void)i; return expression; }

const Row kRows[] = {
    {kSystem, 0x0Cu, 4u, "sequence director", NUMBER(pointer_to(kDirector))},
    {kSystem, 0x24u, 4u, "scene controller", NUMBER(pointer_to(kScene))},
    {kDirector, 0x00u, 4u, "data of the stage in play", NUMBER(pointer_to(kTemporary))},
    {kDirector, 0x08u, 4u, "save sequence", NUMBER(pointer_to(kSaveSequence))},
    {kScene, 0x00u, 32u, "scene name", nullptr, TEXT(s.scene)},
    {kScene, 0x20u, 32u, "stage name", nullptr, TEXT(s.stage)},
    {kScene, 0x40u, 4u, "scenario", NUMBER(s.scenario)},
    {kScene, 0x44u, 4u, "selected scenario", NUMBER(s.selected_scenario)},
    {kSaveSequence, 0x0Cu, 4u, "file in play", NUMBER(pointer_to(kUserFile))},
    {kUserFile, 0x00u, 4u, "game data", NUMBER(pointer_to(kHolder))},
    {kUserFile, 0x08u, 1u, "Mario (1) or Luigi (0)", NUMBER(s.mario)},
    {kHolder, 0x00u, 4u, "event flags", NUMBER(pointer_to(kFlagChecker))},
    {kHolder, 0x04u, 4u, "event values", NUMBER(pointer_to(kValueChecker))},
    {kHolder, 0x08u, 4u, "player status", NUMBER(pointer_to(kStatus))},
    {kHolder, 0x0Cu, 4u, "galaxy records", NUMBER(pointer_to(kAllGalaxies))},
    {kStatus, 0x04u, 2u, "lives", NUMBER(s.lives)},
    {kStatus, 0x08u, 4u, "stored Star Bits", NUMBER(s.star_bits)},
    {kStatus, 0x0Cu, 1u, "story progress", NUMBER(s.story_progress)},
    {kTemporary, 0x40u, 4u, "Star Bits of the stage", NUMBER(s.stage_star_bits)},
    {kTemporary, 0x48u, 4u, "coins of the stage", NUMBER(s.stage_coins)},
    {kAllGalaxies, 0x08u, 4u, "galaxy list", NUMBER(pointer_to(kGalaxyList))},
    {kAllGalaxies, 0x0Cu, 4u, "galaxy list's room", NUMBER(galaxies(s))},
    {kAllGalaxies, 0x10u, 4u, "galaxy count", NUMBER(galaxies(s))},
    {kGalaxyList, 0x00u, 4u, "galaxy record", NUMBER(pointer_to(kGalaxy, i)), nullptr, galaxies},
    {kGalaxy, 0x00u, 4u, "galaxy name", NUMBER(pointer_to(kName, i))},
    {kGalaxy, 0x04u, 4u, "Power Stars of the galaxy", NUMBER(s.galaxies[i].star_num)},
    {kGalaxy, 0x08u, 1u, "Power Stars collected (a bit for each)", NUMBER(s.galaxies[i].stars_owned)},
    {kGalaxy, 0x09u, 1u, "scenarios visited (a bit for each)", NUMBER(s.galaxies[i].visited)},
    {kGalaxy, 0x0Cu, 2u, "most coins of scenario 0 to 7", nullptr, nullptr, [](const NebulaRetroState&) { return 8u; }},
    {kName, 0x00u, sizeof(NebulaRetroGalaxy::name), "galaxy name's letters", nullptr, TEXT(s.galaxies[i].name)},
    {kFlagChecker, 0x04u, 4u, "flag storage", NUMBER(pointer_to(kFlagStorage))},
    {kFlagStorage, 0x04u, 4u, "flag bits", NUMBER(pointer_to(kBitArray))},
    {kBitArray, 0x00u, 4u, "flag bytes", NUMBER(pointer_to(kFlagBytes))},
    {kBitArray, 0x04u, 4u, "flag count", NUMBER(flag_bits(s))},
    {kFlagBytes, 0x00u, 1u, "eight event flags", NUMBER(s.flags[i]), nullptr,
     [](const NebulaRetroState& s) { return (flag_bits(s) + 7u) / 8u; }},
    {kValueChecker, 0x04u, 4u, "value list", NUMBER(pointer_to(kValues))},
    {kValueChecker, 0x08u, 4u, "value count", NUMBER(values(s))},
    {kValues, 0x00u, 2u, "event value", NUMBER(s.values[i]), nullptr, values},
};

#undef NUMBER
#undef TEXT

}  // namespace

std::span<const MemoryField> MemoryImage::table() {
    static const std::vector<MemoryField> fields = [] {
        std::vector<MemoryField> out{{"static", kRootAddress, 4u, "GameSystem (RMGE01)"}, {"static", 0u, 8u, "disc id"}};
        for (const Row& row : kRows) out.push_back({kShapes[row.object].name, row.offset, row.size, row.what});
        return out;
    }();
    return fields;
}

MemoryImage::Block& MemoryImage::block(std::uint32_t address, std::size_t size) {
    auto at = std::lower_bound(blocks_.begin(), blocks_.end(), address,
                               [](const Block& b, std::uint32_t a) { return b.address < a; });
    if (at == blocks_.end() || at->address != address) {
        at = blocks_.insert(at, Block{address, std::vector<std::uint8_t>(size), std::vector<std::uint8_t>(size)});
    }
    return *at;
}

void MemoryImage::put(Block& into, std::uint32_t offset, std::uint32_t value, std::uint32_t size) {
    for (std::uint32_t i = 0u; i < size; ++i) {
        into.bytes[offset + i] = static_cast<std::uint8_t>(value >> (8u * (size - 1u - i)));  // big endian
        into.mapped[offset + i] = 1u;
    }
}

void MemoryImage::put_text(Block& into, std::uint32_t offset, const char* text, std::uint32_t size) {
    std::uint32_t i = 0u;
    for (; i + 1u < size && text[i] != '\0'; ++i) into.bytes[offset + i] = static_cast<std::uint8_t>(text[i]);
    for (; i < size; ++i) into.bytes[offset + i] = 0u;
    std::fill_n(into.mapped.begin() + offset, size, std::uint8_t{1});
}

void MemoryImage::build() {
    for (Block& b : blocks_) {
        std::fill(b.mapped.begin(), b.mapped.end(), std::uint8_t{0});
        std::fill(b.bytes.begin(), b.bytes.end(), std::uint8_t{0});
    }
    if (disc_[0] != '\0') {
        Block& low = block(0u, 8u);
        for (std::uint32_t i = 0u; i < 8u; ++i) put(low, i, static_cast<std::uint8_t>(disc_[i]), 1u);
    }
    if (!present_ || std::string_view(disc_) != "RMGE01") return;
    put(block(kRootAddress, 4u), 0u, pointer_to(kSystem), 4u);
    for (const Row& row : kRows) {
        const Shape& shape = kShapes[row.object];
        const bool each = row.object == kGalaxy || row.object == kName;
        const std::uint32_t objects = each ? galaxies(state_) : 1u;
        for (std::uint32_t n = 0u; n < objects; ++n) {
            Block& into = block(shape.address + n * kStride, shape.size);
            const std::uint32_t elements = row.elements != nullptr ? row.elements(state_) : 1u;
            for (std::uint32_t e = 0u; e < elements; ++e) {
                const std::uint32_t index = each ? n : e;
                const std::uint32_t offset = row.offset + e * row.size;
                if (row.text != nullptr) {
                    put_text(into, offset, row.text(state_, index), row.size);
                } else if (row.value != nullptr) {
                    put(into, offset, row.value(state_, index), row.size);
                } else {
                    put(into, offset, state_.galaxies[n].max_coins[e], row.size);
                }
            }
        }
    }
}

void MemoryImage::set_disc(std::string_view disc) {
    std::memset(disc_, 0, sizeof(disc_));
    std::memcpy(disc_, disc.data(), std::min<std::size_t>(disc.size(), 6u));
    build();
}

void MemoryImage::update(const NebulaRetroState& state) {
    state_ = state;
    state_.scene[sizeof(state_.scene) - 1u] = '\0';
    state_.stage[sizeof(state_.stage) - 1u] = '\0';
    for (NebulaRetroGalaxy& galaxy : state_.galaxies) galaxy.name[sizeof(galaxy.name) - 1u] = '\0';
    present_ = true;
    build();
}

void MemoryImage::clear() {
    present_ = false;
    build();
}

std::uint32_t MemoryImage::read(std::uint32_t address, std::uint8_t* out, std::uint32_t bytes) const {
    auto at = std::upper_bound(blocks_.begin(), blocks_.end(), address,
                               [](std::uint32_t a, const Block& b) { return a < b.address; });
    if (at != blocks_.begin() && bytes != 0u) {
        const Block& b = *--at;
        const std::uint64_t offset = address - b.address;
        if (offset + bytes <= b.bytes.size() &&
            std::all_of(b.mapped.begin() + offset, b.mapped.begin() + offset + bytes, [](std::uint8_t m) { return m != 0u; })) {
            std::memcpy(out, b.bytes.data() + offset, bytes);
            return bytes;
        }
    }
    std::memset(out, 0, bytes);
    return 0u;
}

MemoryImage MemoryImage::probe(std::string_view disc) {
    NebulaRetroState full{};
    full.galaxy_count = NEBULA_RETRO_GALAXIES;
    full.flag_bits = NEBULA_RETRO_FLAG_BYTES * 8u;
    full.value_count = NEBULA_RETRO_VALUES;
    MemoryImage image;
    image.set_disc(disc);
    image.update(full);
    return image;
}

}  // namespace galaxy::retro
