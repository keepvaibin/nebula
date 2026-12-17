// SPDX-License-Identifier: GPL-3.0-only
// The pak's surfaces and suns as the tracer takes them (NebulaData/Surfaces.npbr, pbr/pbr_pak.h): which cooked 64-byte
// record a model's material is, which of the draw's maps it reads, its colour as the game has it at this draw, and the
// one sun of a stage. The records a frame's draws use follow its items, each written once (RtRecordList).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "galaxy/render/pbr/pbr_pak.h"
#include "render/core/rt_record.h"

namespace galaxy::render::core {

class RtSurfaces {
public:
    // Takes a copy of the section's bytes. False, with why, and nothing held: the pak has none, or it is damaged.
    bool open(std::string_view bytes, std::string& why);

    [[nodiscard]] std::size_t record_count() const noexcept { return pak_ ? pak_->records().size() : 0u; }
    [[nodiscard]] const pbr::SurfaceRecord& record(std::uint32_t n) const noexcept { return pak_->records()[n]; }
    // A material's record and its maps by the material's own map numbers; `images`: what each of those shows
    // (NebulaTexture.image_id, 0 none). No record: the pak has none for it, or its colour's map is not one of them.
    [[nodiscard]] RtRecordUse use_of(std::uint64_t model, std::uint32_t material, std::span<const std::uint64_t> images) const noexcept;
    // The stage's key light by rt_stage_hash, in the stage's world (StageLight::key): its sun, else its brightest wide
    // body (Battlerock's planet, Melty Molten's sun of lava); one with no body (pbr::kNoSun) is a room, lit through its
    // portals alone. Nothing: the pak does not know the stage.
    [[nodiscard]] std::optional<pbr::StageLight::Sun> key(std::uint32_t stage) const noexcept;

private:
    std::vector<pbr::SurfaceRecord> bytes_;  // the section, on sixteen bytes
    std::optional<pbr::PbrPak> pak_;
    std::unordered_map<std::uint32_t, pbr::StageLight::Sun> keys_;
};

// The pak's (rt/rt_stage.h set_rt_surfaces): written once before the renderer starts, read only after.
[[nodiscard]] const RtSurfaces& rt_surfaces() noexcept;

// The record in the colours the game has at this draw: `cooked` and `live` are what its program gives for the file's own
// values and for the draw's, in the art's encoding. A channel is times what it became, and where the file's is too dark
// to say how many times, it is what was added. The same colours: the same record, bit for bit.
[[nodiscard]] pbr::SurfaceRecord rt_record_live(const pbr::SurfaceRecord& cooked_record, const float cooked[3], const float live[3]) noexcept;

// Item word 11 (RtLook::look) of a draw that has a record: its class and flags the look's own, its roughness and metal the
// record's. The primary surface and every whole hit shade from the record; the reference's mirror lobe, the walks that read
// a hit by its words alone and the raster's passes read this word. Left to the look's own numbers the picture and the path
// traced truth it is judged by were two materials (the Observatory's silver ring: a mirror and matt paint). A clear class
// keeps its own: there the metal is a pane's silvering and the roughness names a kind of water (rt_common.hlsli).
std::uint32_t rt_look_of_record(std::uint32_t look, const pbr::SurfaceRecord& record) noexcept;

// The records of a frame, each once.
class RtRecordList {
public:
    void clear() noexcept {
        records_.clear();
        first_.clear();
        next_.clear();
    }
    [[nodiscard]] std::size_t size() const noexcept { return records_.size(); }
    // Its number, from 0.
    std::uint32_t add(const pbr::SurfaceRecord& record);
    // Writes them after `items` on 64 bytes: the number of the first as a shader loads it (its first byte over 64).
    std::uint32_t append_to(std::vector<std::uint32_t>& items) const;

private:
    std::vector<pbr::SurfaceRecord> records_;
    std::unordered_map<std::uint64_t, std::uint32_t> first_;  // by their words' sum: the last added, from 1
    std::vector<std::uint32_t> next_;                         // another of the same sum, from 1
};

}  // namespace galaxy::render::core
