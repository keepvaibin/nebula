// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The paint a surface wears: which of the game's blended draws are a marking on the surface under them, how each lies there and how much
// of it that covers. rt_glue.cpp puts it in the item table; rt_shade.hlsli rt_paint_layers lays it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

#include <nebula_game_api.h>
#include <nebula_model.h>
#include "render/core/rt_program_tint.h"
#include "render/core/rt_walk.h"

namespace galaxy::render::core {

// Paint a surface wears: a marking the game lays over a finished surface as a mesh of its own, blended, a few units off it (the white
// landing rings and blue stripes of Dreadnought's flight deck, the grass over a planet's stone, the cracks in Freezeflame's ice).
// Drawn before the tracer's point, in its own light, it lay under the traced picture and was seen nowhere. The tracer lays it on the
// surface itself, before any light (rt_shade.hlsli rt_paint_layers): over it, times it or added to it, as its own blend does, by
// its cover. A rule by what the draw is: blended so, depth tested and in colour, before the point, of a class that takes light, no
// site's shader; and a stain (times) of the translucent class too, which gives nothing of its own.
enum class RtPaintBlend : std::uint32_t { None, Over, Times, Plus };
[[nodiscard]] constexpr RtPaintBlend rt_paint_blend(std::uint32_t state, std::uint32_t look_class, bool before_point, bool site) noexcept {
    const std::uint32_t from = state >> 2u & 15u, to = state >> 6u & 15u;
    constexpr std::uint32_t kSeen = 1u << 10u | static_cast<std::uint32_t>(NEBULA_STATE_COLOR_WRITE);
    if (!before_point || site || (state & 3u) != NEBULA_BLEND_ADD || (state & kSeen) != kSeen) {
        return RtPaintBlend::None;
    }
    const bool lit = look_class <= 2u || look_class == 7u;  // dielectric, gloss, metal, painted (rt_frame.hlsli kClass*)
    if ((from == NEBULA_FACTOR_DST_COLOR && to == NEBULA_FACTOR_ZERO) || (from == NEBULA_FACTOR_ZERO && to == NEBULA_FACTOR_SRC_COLOR)) {
        return lit || look_class == 8u ? RtPaintBlend::Times : RtPaintBlend::None;
    }
    if (!lit) {
        return RtPaintBlend::None;
    }
    if (from == NEBULA_FACTOR_SRC_ALPHA && to == NEBULA_FACTOR_INV_SRC_ALPHA) {
        return RtPaintBlend::Over;
    }
    return to == NEBULA_FACTOR_ONE && (from == NEBULA_FACTOR_SRC_ALPHA || from == NEBULA_FACTOR_ONE) ? RtPaintBlend::Plus : RtPaintBlend::None;
}
// Whether that blend weighs the paint by its alpha; if not, its cover is whole.
[[nodiscard]] constexpr bool rt_paint_weighed(std::uint32_t state) noexcept { return (state >> 2u & 15u) == NEBULA_FACTOR_SRC_ALPHA; }
// How much a draw of the colour program `words` (rt_measure.rs program: its head and stages, `count` words) covers of what is under it: the
// alpha it ends with x 255, a byte each where its picture's alpha and its corners' are 0 0, 1 0, 0 1 and 1 1, the lowest byte first, the
// draw's values from `live` (rt_glue.cpp rt_program_live, or null) over the file's. The stages take it from the picture, the corners, a
// register and a constant in any mix: a landing ring from picture times corners, a crack from its material's alone. They multiply and
// mix, so between the four it runs straight in each. No program: its picture's alpha.
[[nodiscard]] inline std::uint32_t rt_paint_cover(const std::uint32_t* words, std::size_t count, std::uint32_t env, const std::uint32_t* live) {
    constexpr std::uint32_t kPicture = 4u, kCorners = 5u, kZero = 7u;  // a stage's alpha inputs (rt_program_evaluate alpha_input)
    const std::uint32_t stages = words != nullptr && count >= kRtProgramHeadWords ? std::min(words[0] & 255u, kRtProgramStagesMost) : 0u;
    const std::size_t size = kRtProgramHeadWords + std::size_t{stages} * kRtProgramStageWords;
    if (stages == 0u || count < size) {
        return 0xFF00FF00u;
    }
    std::uint32_t cover = 0u;
    for (std::uint32_t k = 0; k < 4u; ++k) {
        // The program with that input at 0; rt_program_evaluate holds each at 1.
        std::uint32_t with[kRtProgramHeadWords + kRtProgramStagesMost * kRtProgramStageWords];
        std::copy_n(words, size, with);
        for (std::uint32_t i = 0; i < stages; ++i) {
            std::uint32_t* const s = with + kRtProgramHeadWords + std::size_t{i} * kRtProgramStageWords;
            const std::uint32_t channel = s[0] >> 8u & 255u, n = channel == 1u || channel == 5u ? 1u : 0u;
            const bool of_corners = (words[19] >> (8u * n + 4u) & 2u) != 0u;  // that channel's alpha is the corners', not the material's
            for (std::uint32_t shift = 0; shift < 32u; shift += 8u) {
                const std::uint32_t input = s[3] >> shift & 7u;
                if ((input == kPicture && (k & 1u) == 0u) || (input == kCorners && (k & 2u) == 0u && of_corners)) {
                    s[3] = (s[3] & ~(255u << shift)) | kZero << shift;
                }
            }
        }
        float out[4];
        if (!rt_program_evaluate(with, size, env, 0.0f, live, out)) {
            return 0xFF00FF00u;
        }
        cover |= static_cast<std::uint32_t>(std::lround(std::clamp(out[3], 0.0f, 1.0f) * 255.0f)) << (8u * k);
    }
    return cover;
}
// Item words 30 and 31 of such a draw (rt_common.hlsli kItemPaintCover, kItemPaint): its cover, four bytes x 255, where its picture's
// alpha and its corners' are 0 0, 1 0, 0 1 and 1 1 (rt_paint_cover; between them it runs straight); its blend (bits
// 0-1; 0: no paint), how that picture repeats, across (bits 2-3) and down (4-5), and the picture's place among the maps (bits 8-27, all
// set: none), which need not be its colour's (a landing ring is one colour, its shape its picture's alpha).
inline constexpr std::size_t kRtItemPaintCoverWord = 30u, kRtItemPaintWord = 31u;
[[nodiscard]] constexpr std::uint32_t rt_paint_word(RtPaintBlend blend, std::uint32_t map, std::uint32_t wrap_s, std::uint32_t wrap_t) noexcept {
    return blend == RtPaintBlend::None ? 0u : static_cast<std::uint32_t>(blend) | (wrap_s & 3u) << 2u | (wrap_t & 3u) << 4u | (map & 0xFFFFFu) << 8u;
}
// A surface the game blends only so that it can fade it (material_marks.rs mark_fades, GpuMesh::fades: opaque in every texel and
// corner while the value that fades it is whole): a solid of the world until it fades. The rooms of the Observatory's six domes are
// drawn so, wall, floor and furniture, for their Appear and Disappear. Taken as see-through layers, nothing of them was named to the
// tracer, and the game's own picture of the room stood round a traced Mario. Drawn over what is there, its depth tested and written:
// `state` the draw's, `fades` its material's.
[[nodiscard]] constexpr bool rt_fade_drawn(std::uint32_t state, std::uint32_t fades) noexcept {
    constexpr std::uint32_t kStands = 1u << 10u | 1u << 14u | static_cast<std::uint32_t>(NEBULA_STATE_COLOR_WRITE);
    return fades != 0u && (state & 3u) == NEBULA_BLEND_ADD && (state >> 2u & 15u) == NEBULA_FACTOR_SRC_ALPHA &&
           (state >> 6u & 15u) == NEBULA_FACTOR_INV_SRC_ALPHA && (state & kStands) == kStands;
}
// Whether it is whole at this draw: the alpha of the value that fades it as the game has it now (`live`: rt_glue.cpp rt_program_live's
// block, null where the draw gives none: the file's, which is whole), against mark_fades' own bar of 0.9.
[[nodiscard]] constexpr bool rt_fade_whole(std::uint32_t fades, const std::uint32_t* live) noexcept {
    constexpr std::int32_t kWhole = 230;  // 0.9 x 255
    if (live == nullptr || fades == 0u || fades > 9u || (live[0] >> (fades - 1u) & 1u) == 0u) {
        return true;
    }
    // Registers C0 to C2 (1 to 3): two words each, signed 16 bits a channel; the constants and the material's colours: a byte each.
    return fades <= 3u ? static_cast<std::int16_t>(live[2u + (fades - 1u) * 2u] >> 16u) >= kWhole
                       : static_cast<std::int32_t>(live[7u + (fades - 4u)] >> 24u) >= kWhole;
}
// Where such a draw is drawn while tracing. The game draws some of them with its solids and some with its see-through things (the star
// floor and the walls of the Observatory's first dome, most of its kitchen), by no more than a flag of the model. The tracer reads the
// depth and the names at its point in the frame, so what comes after it stood over the traced picture as the game painted it, flat and
// with no shadow. Whole: a solid at its own place, or Early where that place is after the point: drawn as a solid just before it and not
// again. Fading: at its own place, blended, as the game draws it. `reached`: its pass is the scene's the tracer shows (rt_scene_reach).
enum class RtFadeDraw : std::uint32_t { Blended, Solid, Early };
[[nodiscard]] constexpr RtFadeDraw rt_fade_draw(bool whole, bool before_point, bool reached) noexcept {
    if (!whole || (!before_point && !reached)) {
        return RtFadeDraw::Blended;
    }
    return before_point ? RtFadeDraw::Solid : RtFadeDraw::Early;
}
// A solid the game draws after the tracer's point for its kind alone: the kinds that may read a copy of the frame are drawn once it is
// taken (NEBULA_CATEGORY_INDIRECT_*: a power-up in its crystal box, the gold ring of a glass ball, Rosalina). One that reads no copy (the
// caller asks its colour map) is a solid as any other and is drawn Early. Left at its place it was in no depth the
// tracer reads: the crystal's traced colour lay over Matter Splatter's Spring Mushroom, of which only the shadow was seen.
[[nodiscard]] constexpr bool rt_solid_ahead(std::uint32_t state, std::uint32_t category, bool before_point, bool reached) noexcept {
    constexpr std::uint32_t kStands = 1u << 10u | 1u << 14u | static_cast<std::uint32_t>(NEBULA_STATE_COLOR_WRITE);
    return !before_point && reached && (state & 0x3FFu) == 0u && (state & kStands) == kStands &&
           category >= NEBULA_CATEGORY_INDIRECT_MAP_OBJ && category <= NEBULA_CATEGORY_INDIRECT_PLANET;
}
// Whether the frame's copy a solid's program lays on it is a painted reflection, which the traced one stands for: nothing is seen through a
// metal (`word3`: its record's word 3, metalness in bits 8-15). The Grand Star's gold reads that copy, and drawn at its place the game's
// brown picture of it lay over the traced star. A solid that is no metal and shows the copy keeps its place.
[[nodiscard]] constexpr bool rt_copy_is_shine(std::uint32_t word3) noexcept {
    return (word3 >> 8u & 255u) >= 128u;
}
// The widest bound, units, that is still one lamp (rt_emitters.h kRtGlowMostRadius), and a metal's whose row gives it candela: the Grand
// Star's is 480.
[[nodiscard]] constexpr float rt_glow_lamp_most(float candela, std::uint32_t word3) noexcept {
    return candela > 0.0f && rt_copy_is_shine(word3) ? 600.0f : kRtGlowMostRadius;
}
// The first pass after the tracer's point (`tracer_at`, the first NEBULA_PASS_OPAQUE_END) that is no more the scene the tracer shows: the
// scene's end, another scene's beginning, the frame shown, or its depth cleared for what is drawn over it.
[[nodiscard]] inline std::uint32_t rt_scene_reach(std::span<const NebulaFramePass> passes, std::uint32_t tracer_at) noexcept {
    std::uint32_t p = tracer_at;
    for (; p < passes.size(); ++p) {
        const NebulaFramePass& pass = passes[p];
        if (pass.kind == NEBULA_PASS_SCENE_END || pass.kind == NEBULA_PASS_SCENE_BEGIN || pass.kind == NEBULA_PASS_SHOW ||
            (pass.kind == NEBULA_PASS_CLEAR && pass.layer == NEBULA_LAYER_SCENE && (pass.clear_channels & NEBULA_CLEAR_DEPTH) != 0u)) {
            break;
        }
    }
    return p;
}
// Whether an item of the table is paint: only then is it looked for (kRtHasPaint).
[[nodiscard]] inline bool rt_items_hold_paint(std::span<const std::uint32_t> items) noexcept {
    for (std::size_t at = kRtItemPaintWord; at < items.size(); at += kRtItemWords) {
        if (items[at] != 0u) {
            return true;
        }
    }
    return false;
}

}  // namespace galaxy::render::core
