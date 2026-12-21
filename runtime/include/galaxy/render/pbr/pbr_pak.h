// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pak's section of surfaces, stages and skies (`NPBR`, version 1), read where it lies: open() holds every count,
// place and number to what the importer writes (crates/nebula-import/src/cook/pbr_pack.rs, which lists the sections), and
// after it every accessor is a span of the bytes given. pbr_pak_golden.txt holds both sides to the same bytes.
//
// The records are one buffer for a shader: pbr_load_record(records, number) is four loads of four words
// (runtime/shaders/pbr/surface_record.hlsli). A record names its maps by their number in maps(); resolved() gives the
// copy that names the heap's slots.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "galaxy/render/pbr/celestial.h"
#include "galaxy/render/pbr/surface_record.h"

namespace galaxy::pbr {

struct PakKey {
    std::uint64_t signature;
    std::uint32_t first, count;       // its records
};
struct PakUse {
    std::uint64_t model;              // pbr_pack.rs model_key: the model's file and its name
    std::uint32_t material, record;
};
struct PakMap {
    std::uint64_t image, palette;     // the texture record's hashes (nebula_cooked_texture.h)
};
struct PakStage {
    char name[32];
    Celestial celestial;
    StageSky sky;
};
// A sky's texels, cells and stars: what the importer cooked for the enhanced picture that v2.0 left out. A pak that holds
// them is still held to its own numbers and read.
inline constexpr std::uint32_t kPakSkySideMost = 4096;
inline constexpr std::uint32_t kPakStarCells = 64;  // a face's cells a side (sky_core.hlsli kSkyStarCells)
struct PakSky {
    char name[32];
    std::uint32_t side, form;         // 1: texels of one shared exponent
    std::uint32_t mip_first, mip_count;
    std::uint32_t cell_first, cell_count;
    std::uint32_t star_first, star_count;
    float3 fill;                      // its mean light with its bodies left out, the art's white as 1
    std::uint32_t spare;
    std::uint64_t bytes, sum;         // its texels' stream
};
struct PakMip {
    std::uint64_t at;                 // in the stream
    std::uint32_t side, bytes;
};
struct PakCell {
    std::uint32_t first, count;       // of the sky's stars
};
struct PakStar {
    float3 toward;                    // in the sky's own space
    std::uint32_t light;              // three of nine bits and an exponent of five; the art's white over a steradian is 1
};
static_assert(sizeof(PakKey) == 16 && sizeof(PakUse) == 16 && sizeof(PakMap) == 16 && sizeof(PakStage) == 768 && sizeof(PakSky) == 96 &&
              sizeof(PakMip) == 16 && sizeof(PakCell) == 8 && sizeof(PakStar) == 16);
static_assert(offsetof(PakStage, sky) == 688 && offsetof(PakSky, fill) == 64 && offsetof(PakSky, bytes) == 80);

// The sum the section and a sky's texels are held to: FNV-1a's 64 bits over their words.
std::uint64_t pak_sum(std::span<const std::byte> bytes);

class PbrPak {
public:
    // `bytes` starts at a multiple of sixteen and stays for as long as this does. Nothing, with why: the section is
    // damaged, cut short, of another version or made by hand.
    static std::optional<PbrPak> open(std::span<const std::byte> bytes, std::string& why);

    std::span<const PakKey> keys() const { return keys_; }
    std::span<const SurfaceRecord> records() const { return records_; }
    std::span<const PakUse> uses() const { return uses_; }
    std::span<const PakMap> maps() const { return maps_; }
    std::span<const PakStage> stages() const { return stages_; }
    std::span<const PakSky> skies() const { return skies_; }

    // The record of a material of a model, by the model's key and the material's number; nothing: no row is its.
    std::optional<std::uint32_t> record_of(std::uint64_t model, std::uint32_t material) const;
    // Every record of a signature.
    std::span<const SurfaceRecord> records_of(std::uint64_t signature) const;
    // A map's number; nothing: no record reads it.
    std::optional<std::uint32_t> map_of(std::uint64_t image, std::uint64_t palette) const;
    // A record whose maps are heap slots: `slots` by map number, kNoTexture where a map is not loaded.
    SurfaceRecord resolved(std::uint32_t record, std::span<const std::uint32_t> slots) const;

    // A stage by the game's own name for it; null: the pak has none, and the caller must not go on without.
    const PakStage* stage(std::string_view name) const;
    // A sky's levels, cells and stars.
    std::span<const PakMip> mips(const PakSky& sky) const { return mips_.subspan(sky.mip_first, sky.mip_count); }
    std::span<const PakCell> cells(const PakSky& sky) const { return cells_.subspan(sky.cell_first, sky.cell_count); }
    std::span<const PakStar> stars(const PakSky& sky) const { return stars_.subspan(sky.star_first, sky.star_count); }

private:
    const char* fault() const;

    std::span<const PakKey> keys_;
    std::span<const SurfaceRecord> records_;
    std::span<const PakUse> uses_;
    std::span<const PakMap> maps_;
    std::span<const PakStage> stages_;
    std::span<const PakSky> skies_;
    std::span<const PakMip> mips_;
    std::span<const PakCell> cells_;
    std::span<const PakStar> stars_;
};

}  // namespace galaxy::pbr
