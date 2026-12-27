// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A mod's Mii head (svc.mii: Game/Mii/MiiHead.cpp Head, placed in the world) as the tracer takes it: each part a standing
// mesh (NEBULA_MESH_STANDING) placed by its draw's row, its surface by the numbers its draw gives its program
// (materials/mii_face.hlsl). Before this a head was drawn over the traced picture alone: it cast no shadow, and water, a
// mirror and glass showed the body it stands on without it.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "galaxy/render/pbr/surface_record.h"

namespace galaxy::render::core {

// A standing mesh's vertex as the game gives it (VertexPNT): a place, a normal, a coordinate.
inline constexpr std::uint32_t kStandingStride = 32u;
// Its streams as a ray's hit reads every mesh (rt_common.hlsli): the places alone, then normal, colour and coordinate.
inline constexpr std::uint32_t kStandingPlaceBytes = 12u, kStandingAttributeBytes = 24u;

// `count` vertices at `from` as the tracer's two streams, the places first; no colour of their own: white.
inline void standing_streams(const std::byte* from, std::uint32_t count, std::byte* out) noexcept {
    constexpr std::uint32_t kWhite = 0xFFFFFFFFu;
    std::byte* attributes = out + std::size_t{count} * kStandingPlaceBytes;
    for (std::uint32_t v = 0u; v < count; ++v, from += kStandingStride, out += kStandingPlaceBytes, attributes += kStandingAttributeBytes) {
        std::memcpy(out, from, 12u);
        std::memcpy(attributes, from + 12u, 12u);
        std::memcpy(attributes + 12u, &kWhite, 4u);
        std::memcpy(attributes + 16u, from + 24u, 8u);
    }
}

// What a draw's constants say of its part (mii_face.hlsl MaterialConstants: kcolor, params x the form, w the substance).
struct RtMiiPart {
    enum Form : std::uint32_t { Colour, Cap, Face, Mask, NoseLine, Glasses, Forms };
    enum Substance : std::uint32_t { Skin, Hair, Cloth, Drawn, Lens, Substances };
    bool known = false;
    std::uint32_t form = Colour, substance = Skin;
    std::array<float, 3> colour{};
    // Drawn by its picture's alpha: a cutout to every ray (kRtMiiCut).
    [[nodiscard]] bool cut() const noexcept { return form >= Mask; }
    // Painted on the skin under it: the drawn face and the nose's line.
    [[nodiscard]] bool painted() const noexcept { return form == Mask || form == NoseLine; }
    // Its colour is a picture the head made of the part (MiiHead.cpp Head::build, the draw's second map): over two whole
    // coordinates each way, so its map's repeating and mirroring are in it.
    [[nodiscard]] bool finished() const noexcept { return form == Face || form == NoseLine || form == Glasses; }
};
// The alpha a part drawn by its picture is there from: the raster's form for the tracer cuts at the same (mii_face.hlsl).
inline constexpr float kRtMiiCut = 0.5f;

[[nodiscard]] inline RtMiiPart rt_mii_part(const float (*rows)[4], std::uint32_t row_count) noexcept {
    RtMiiPart part;
    if (rows == nullptr || row_count < 5u) {
        return part;
    }
    for (unsigned c = 0u; c < 3u; ++c) {
        if (!std::isfinite(rows[0][c])) {
            return part;
        }
        part.colour[c] = std::clamp(rows[0][c], 0.0f, 1.0f);
    }
    const float form = rows[1][0], substance = rows[1][3];
    if (!(form >= 0.0f && form < static_cast<float>(RtMiiPart::Forms)) || !(substance >= 0.0f && substance < static_cast<float>(RtMiiPart::Substances))) {
        return part;
    }
    part.form = static_cast<std::uint32_t>(form);
    part.substance = static_cast<std::uint32_t>(substance);
    part.known = true;
    return part;
}

// The part's surface: its colour in the game's encoded values (`map` times the gain, and the base) and what it is made
// of, by the numbers of the same matter in the cook's table (crates/nebula-import/data/substances.tsv: skin, hair, felt).
// `map`: its colour picture's heap slot (pbr::kNoTexture none), its wraps at bits 23 and 25 as the record holds them.
[[nodiscard]] inline pbr::SurfaceRecord rt_mii_record(const RtMiiPart& part, std::uint32_t map) noexcept {
    pbr::SurfaceNumbers s;
    const pbr::float3 colour{part.colour[0], part.colour[1], part.colour[2]};
    if ((map & pbr::kNoTexture) == pbr::kNoTexture) {
        s.gain = {0.0f, 0.0f, 0.0f};
        s.base = part.form == RtMiiPart::NoseLine ? pbr::float3{0.0f, 0.0f, 0.0f} : colour;
    } else {
        // The cap: half its colour, and half times its picture.
        s.gain = part.form == RtMiiPart::Cap ? colour * 0.5f : pbr::float3{1.0f, 1.0f, 1.0f};
        s.base = part.form == RtMiiPart::Cap ? colour * 0.5f : pbr::float3{0.0f, 0.0f, 0.0f};
        s.texture[0] = map;
    }
    switch (part.substance) {
        case RtMiiPart::Hair:  // no way of its strands is known (its mesh has no coordinate): both highlights round
            s.roughness = 0.5f;
            s.ior = 1.55f;
            s.fibre = true;
            s.sheen = {0.04f, 0.04f, 0.04f};
            s.sheen_roughness = 0.4f;
            break;
        case RtMiiPart::Cloth:
            s.roughness = 0.95f;
            s.ior = 1.46f;
            s.sheen = {0.12f, 0.12f, 0.12f};
            s.sheen_roughness = 0.6f;
            break;
        case RtMiiPart::Drawn:
            s.roughness = 0.35f;
            s.ior = 1.4f;
            break;
        case RtMiiPart::Lens:
            s.roughness = 0.12f;
            s.ior = 1.576f;
            s.two_sided = true;
            break;
        default:
            s.roughness = 0.45f;
            s.ior = 1.4f;
            break;
    }
    return pbr::pack_surface(s);
}

// The rows by which a mesh's coordinate finds its place in a picture (an item's coordinate block, words 16-23).
using RtMiiRows = std::array<std::array<float, 4>, 2>;

// A finished picture's: it holds two whole coordinates each way.
inline constexpr RtMiiRows kRtMiiFinishedRows{{{0.5f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.5f, 0.0f, 0.0f}}};

// The drawn face's picture holds its smaller levels under it (materials/mii_levels.hlsli, Game/Mii/MiiFaceLevels.hpp), and
// a ray reads one: that whose texels are nearest a pixel. `side` the face's texels, `pixels` a pixel's units on the head
// (its own units, at its distance), `bias` the frame's (negative under an upscaler).
inline constexpr float kRtMiiFaceUnits = 114.0f;  // of the head, a whole coordinate of its mask (MiiParts.npt: 113.7 to 114.3)
inline constexpr std::uint32_t kRtMiiFaceLeast = 8u;
[[nodiscard]] inline std::uint32_t rt_mii_face_level(std::uint32_t side, float pixel, float bias) noexcept {
    const float texels = static_cast<float>(side) * pixel / kRtMiiFaceUnits;
    if (side < 2u * kRtMiiFaceLeast || !(texels > 0.0f) || !std::isfinite(texels)) {
        return 0u;
    }
    std::uint32_t most = 0u;
    for (std::uint32_t s = side; s / 2u >= kRtMiiFaceLeast; s /= 2u) {
        ++most;
    }
    return static_cast<std::uint32_t>(std::clamp(std::log2(texels) + bias + 0.5f, 0.0f, static_cast<float>(most)));
}
[[nodiscard]] inline RtMiiRows rt_mii_face_rows(std::uint32_t side, std::uint32_t level) noexcept {
    const float across = static_cast<float>(side), down = static_cast<float>(side + side / 2u);
    const float own = static_cast<float>(side >> level);
    const float x = level == 0u ? 0.0f : across - 2.0f * own, y = level == 0u ? 0.0f : across;
    return {{{own / across, 0.0f, x / across, 0.0f}, {0.0f, own / down, y / down, 0.0f}}};
}

}  // namespace galaxy::render::core
