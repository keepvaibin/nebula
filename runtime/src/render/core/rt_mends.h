// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Surfaces whose colour is the game's at each draw, made as the pak is read, for a pak cooked at any time.
//
// The Comet Observatory's pipes (astrostarplate*, silver_v(3)), one from each dome's star plate to its door: the game
// draws them dark while the dome is shut and bright in its colour once a Grand Star opens it. They are metal: bare steel while
// shut, and once open steel in the dome's colour that glows softly by its own light and throws it on the floor beside it.
// (Cooked as plain silver they were one grey chrome with no light; as neon paint, a flat strip of one colour.)
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

#include "galaxy/render/pbr/surface_record.h"
#include "render/core/rt_program_tint.h"
#include "render/core/rt_record.h"

namespace galaxy::render::core {

inline constexpr std::string_view kRtPipeMaterial = "silver_v(3)";
// The tube: polished as the star plate's silver; its own light, cd/m2 at the brightest of its colour, a third of white paper's so
// its mirror reads over it; and what it throws on the floor beside it, candela a metre of its length (rt_glow.tsv).
inline constexpr float kRtPipeRoughness = 0.14f, kRtPipeLight = 35.0f, kRtPipeCandela = 60.0f;
// Bare steel, on the display's encoding (0.34 of the light): what of it shows by how far the draw's colour is from full.
inline constexpr float kRtPipeSteel = 0.62f;
inline constexpr std::uint8_t kRtPipeGlowSource = 2u | 1u << 5u;  // its bright colour's register, C1; by a row (GLOW_ROW)
inline constexpr std::size_t kRtProgramValuesWord = 5u;           // the head's first value: C0, two words, then C1

// The row the pak was cooked with: a gloss of metal 1 at 0.14 and one stage of a program, with the pipe's light or with none.
inline bool rt_is_pipe(std::string_view material, const std::uint8_t* record) noexcept {
    const float light = rt_record_number(record, kRtmtGlowAt + 12u);
    return material == kRtPipeMaterial && record[0] == 1u && record[1] == 1u && std::fabs(rt_record_number(record, 4u) - 0.14f) < 0.005f &&
           rt_record_number(record, 8u) == 1.0f && (light == 0.0f || light == kRtPipeCandela);
}

// Its record with its light; `values`: its program head's values as cooked (its bright colour names the light's hue).
inline void rt_pipe_mend(std::uint8_t (&record)[kRtmtBytes], const std::uint32_t* values) noexcept {
    const auto number = [&](std::uint32_t at, float v) { std::memcpy(record + at, &v, sizeof(v)); };
    float bright[3] = {1.0f, 1.0f, 1.0f};
    rt_row_colour(values, kRtPipeGlowSource & 31u, bright);
    const float most = std::max({bright[0], bright[1], bright[2], 1.0f / 255.0f});
    for (std::uint32_t c = 0; c < 3u; ++c) {
        number(kRtmtGlowAt + 4u * c, std::max(bright[c], 0.0f) / most);
    }
    number(kRtmtGlowAt + 12u, kRtPipeCandela);
    record[kRtmtGlowSourceAt] = kRtPipeGlowSource;
}

// Its surface as the game has it at this draw: twice a blend from C0 to C1 by its vertices' grey, each end within the
// screen's white, over bare steel, and its own light by how bright its colour is. `words`: its program (head and stage); `live`: the draw's values
// (rt_glue.cpp rt_program_live) or null.
inline pbr::SurfaceRecord rt_pipe_record(const pbr::SurfaceRecord& cooked, const std::uint32_t* words, std::size_t count, const std::uint32_t* live) noexcept {
    if (words == nullptr || count < kRtProgramHeadWords) {
        return cooked;
    }
    float end[2][3], bright = 0.0f;
    for (std::uint32_t n = 0; n < 2u; ++n) {
        const bool given = live != nullptr && (live[0] >> n & 1u) != 0u;
        rt_row_colour(given ? live + 1u : words + kRtProgramValuesWord, static_cast<std::uint8_t>(n + 1u), end[n]);
        float most = 0.0f;
        for (float& v : end[n]) {
            v = std::clamp(2.0f * v, 0.0f, 1.0f);
            most = std::max(most, v);
        }
        for (float& v : end[n]) {
            v += (1.0f - most) * kRtPipeSteel;
        }
        bright = std::max(bright, std::pow(most, 2.2f));
    }
    pbr::SurfaceNumbers s = pbr::unpack_surface(cooked);
    s.base = {end[0][0], end[0][1], end[0][2]};
    s.gain = {end[1][0] - end[0][0], end[1][1] - end[0][1], end[1][2] - end[0][2]};
    s.vertex_on_map = true;
    s.vertex_on_base = false;
    s.detail = 1.0f;
    s.metalness = 1.0f;
    s.f0_from_art = true;
    s.f0 = {};
    s.edge_tint = {1.0f, 1.0f, 1.0f};
    s.ior = 1.5f;
    s.roughness = kRtPipeRoughness;
    s.coat = 0.0f;
    s.emission = {kRtPipeLight * bright, kRtPipeLight * bright, kRtPipeLight * bright};
    s.pulse = false;
    std::fill(s.texture, s.texture + 4, pbr::kNoTexture);
    return pbr::pack_surface(s);
}

}  // namespace galaxy::render::core
