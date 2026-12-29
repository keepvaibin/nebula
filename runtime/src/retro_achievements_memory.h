// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Wii's memory as RetroAchievements' rules read it, made from the native game's state (docs/engine/retro-memory.md).
// Only what the declared table names is there; every other address reads as nothing.
#pragma once

#include <nebula_game_api.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace galaxy::retro {

// One row of the declared table: a field of one kind of object, at the offset the Wii's program has it.
struct MemoryField {
    const char* object;
    std::uint32_t offset;
    std::uint32_t size;
    const char* what;
};

class MemoryImage {
public:
    // `disc`: the release in play ("RMGE01"). The static root is known for RMGE01 alone; another release maps the
    // disc's id only.
    void set_disc(std::string_view disc);
    void update(const NebulaRetroState& state);
    // No object holds a value (the title, a load).
    void clear();

    // `address` as rcheevos numbers the Wii's memory: 0 is 0x80000000 (MEM1), 0x10000000 is 0x90000000 (MEM2).
    // `bytes` when every byte asked for is declared, else 0 with `out` zeroed.
    std::uint32_t read(std::uint32_t address, std::uint8_t* out, std::uint32_t bytes) const;

    // Every object present, every list full and every pointer set: for asking whether a rule's chain can be followed.
    static MemoryImage probe(std::string_view disc);

    [[nodiscard]] static std::span<const MemoryField> table();

    // Where the static root is (RMGE01), as rcheevos numbers it.
    static constexpr std::uint32_t kRootAddress = 0x006A1228u;

private:
    struct Block {
        std::uint32_t address = 0u;
        std::vector<std::uint8_t> bytes;
        std::vector<std::uint8_t> mapped;
    };
    Block& block(std::uint32_t address, std::size_t size);
    void build();
    void put(Block& into, std::uint32_t offset, std::uint32_t value, std::uint32_t size);
    void put_text(Block& into, std::uint32_t offset, const char* text, std::uint32_t size);

    std::vector<Block> blocks_;  // in address order
    NebulaRetroState state_{};
    char disc_[8]{};
    bool present_ = false;
};

}  // namespace galaxy::retro
