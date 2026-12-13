// SPDX-License-Identifier: GPL-3.0-only
// A surface's numbers as the importer cooks them and a shader loads them: sixteen words, four loads of four
// (ByteAddressBuffer::Load4, vk::RawBufferLoad<uint4>), one buffer, nothing to switch on. The importer makes the same
// words (crates/nebula-import/src/cook/materials_table.rs SurfaceRecord); surface_record_golden.txt holds both to them,
// and runtime/shaders/pbr/surface_record.hlsli reads them in a shader.
//
//   word  bits
//   0     0-29 albedo tint (three of ten bits, square root), 30-31 transport (opaque, thin, solid, medium)
//   1     0-29 a metal's reflectance, 30 it is the art's colour, 31 fibre (two highlights along the strand)
//   2     0-29 a metal's edge tint, 30-31 cover (opaque, cutout, blend, add)
//   3     0-7 roughness, 8-15 metalness, 16-23 index - 1, 24-31 how much of the cooked cavity counts
//   4     0-7 anisotropy (signed), 8-15 brush direction (turns), 16-23 coat, 24-31 coat roughness
//   5     0-7 coat index - 1, 8-15 sheen roughness, 16-23 thin spread, 24-31 phase g (signed)
//   6     0-29 sheen, 30 two-sided, 31 the mask map's green is wetness
//   7     0-29 colour left after a sheet or after `depth`, 30 the emission follows an animated colour
//   8     0-15 depth in sixteenths of a unit, 16-31 film in sixteenths of a nanometre
//   9     how far light wanders inside, units (three of nine bits and one exponent of five)
//   10    emission, cd/m2 (the same form)
//   11-14 textures: albedo, mask, normal, emission: 0-19 the heap's slot (0xFFFFF none), 20-22 the mesh's coordinate,
//         23-24 and 25-26 the wraps
//   15    0-15 height map's slot (0xFFFF none), 16-23 its scale (64 (v / 255)^2 units), 24-29 the level
//         that lies on the mesh, 30-31 its mode (auto, geometry, parallax)
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "galaxy/render/pbr/shader_words.h"

namespace galaxy::pbr {

enum class Transport : std::uint32_t { Opaque, Thin, Solid, Medium };
enum class Cover : std::uint32_t { Opaque, Cutout, Blend, Add };
enum class HeightMode : std::uint32_t { Auto, Geometry, Parallax };

inline constexpr std::uint32_t kNoTexture = 0x000FFFFFu;
inline constexpr std::uint32_t kNoHeight = 0xFFFFu;

struct alignas(16) SurfaceRecord {
    std::uint32_t words[16];
    friend bool operator==(const SurfaceRecord&, const SurfaceRecord&) = default;
};
static_assert(sizeof(SurfaceRecord) <= 64 && alignof(SurfaceRecord) == 16);

// The record's numbers, opened.
struct SurfaceNumbers {
    float3 albedo{1.0f, 1.0f, 1.0f};
    float roughness = 0.8f;
    float metalness = 0.0f;
    float ior = 1.5f;
    float3 f0;
    float3 edge_tint{1.0f, 1.0f, 1.0f};
    bool f0_from_art = false;
    float anisotropy = 0.0f;
    float brush = 0.0f;
    float coat = 0.0f;
    float coat_roughness = 0.0f;
    float coat_ior = 1.5f;
    float3 sheen;
    float sheen_roughness = 0.0f;
    Transport transport = Transport::Opaque;
    float3 through;
    float thin_spread = 0.0f;
    float depth = 0.0f;
    float3 scatter;
    float g = 0.0f;
    float film_nm = 0.0f;
    float3 emission;
    float cavity = 1.0f;
    Cover cover = Cover::Opaque;
    bool two_sided = false;
    bool wet_mask = false;
    bool fibre = false;
    bool pulse = false;
    std::uint32_t texture[4] = {kNoTexture, kNoTexture, kNoTexture, kNoTexture};
    std::uint32_t height_slot = kNoHeight;
    float height_scale = 0.0f;
    float height_mid = 0.5f;
    HeightMode height_mode = HeightMode::Auto;
};

namespace record_detail {

inline std::uint32_t unorm(float v, std::uint32_t bits) {
    const float most = static_cast<float>((1u << bits) - 1u);
    return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * most + 0.5f);
}
inline float from_unorm(std::uint32_t v, std::uint32_t bits) {
    const std::uint32_t most = (1u << bits) - 1u;
    return static_cast<float>(v & most) / static_cast<float>(most);
}
inline std::uint32_t colour10(float3 c) {
    const auto part = [](float v) { return unorm(std::sqrt(std::max(v, 0.0f)), 10); };
    return part(c.x) | part(c.y) << 10 | part(c.z) << 20;
}
inline float3 from_colour10(std::uint32_t w) {
    const auto part = [w](std::uint32_t at) {
        const float v = from_unorm(w >> at, 10);
        return v * v;
    };
    return {part(0), part(10), part(20)};
}
inline std::uint32_t snorm8(float v) {
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(std::round(std::clamp(v, -1.0f, 1.0f) * 127.0f))) & 255u;
}
inline float from_snorm8(std::uint32_t v) {
    const auto wide = static_cast<std::int32_t>(v & 255u);
    return static_cast<float>(std::max(wide >= 128 ? wide - 256 : wide, -127)) / 127.0f;
}
inline std::uint32_t shared_exponent(float3 c) {
    const auto held = [](float v) { return v > 0.0f ? std::min(v, 65408.0f) : 0.0f; };
    const float r = held(c.x), g = held(c.y), b = held(c.z);
    const float most = std::max({r, g, b});
    int e = std::max(static_cast<int>(std::floor(std::log2(std::max(most, 1.0f / 65536.0f)))), -16) + 1 + 15;
    if (static_cast<std::uint32_t>(most / std::ldexp(1.0f, e - 24) + 0.5f) == 512u) {
        ++e;
    }
    const float step = std::ldexp(1.0f, e - 24);
    const auto part = [step](float v) { return static_cast<std::uint32_t>(v / step + 0.5f); };
    return part(r) | part(g) << 9 | part(b) << 18 | static_cast<std::uint32_t>(e) << 27;
}
inline float3 from_shared_exponent(std::uint32_t w) {
    const float step = std::ldexp(1.0f, static_cast<int>(w >> 27) - 24);
    const auto part = [w, step](std::uint32_t at) { return static_cast<float>(w >> at & 511u) * step; };
    return {part(0), part(9), part(18)};
}

}  // namespace record_detail

inline SurfaceRecord pack_surface(const SurfaceNumbers& s) {
    using namespace record_detail;
    const auto bit = [](bool b, std::uint32_t at) { return static_cast<std::uint32_t>(b) << at; };
    const auto sixteenths = [](float v) { return static_cast<std::uint32_t>(std::clamp(v * 16.0f + 0.5f, 0.0f, 65535.0f)); };
    SurfaceRecord r{};
    r.words[0] = colour10(s.albedo) | static_cast<std::uint32_t>(s.transport) << 30;
    r.words[1] = colour10(s.f0) | bit(s.f0_from_art, 30) | bit(s.fibre, 31);
    r.words[2] = colour10(s.edge_tint) | static_cast<std::uint32_t>(s.cover) << 30;
    r.words[3] = unorm(s.roughness, 8) | unorm(s.metalness, 8) << 8 | unorm(s.ior - 1.0f, 8) << 16 | unorm(s.cavity, 8) << 24;
    r.words[4] = snorm8(s.anisotropy) | unorm(s.brush, 8) << 8 | unorm(s.coat, 8) << 16 | unorm(s.coat_roughness, 8) << 24;
    r.words[5] = unorm(s.coat_ior - 1.0f, 8) | unorm(s.sheen_roughness, 8) << 8 | unorm(s.thin_spread, 8) << 16 | snorm8(s.g) << 24;
    r.words[6] = colour10(s.sheen) | bit(s.two_sided, 30) | bit(s.wet_mask, 31);
    r.words[7] = colour10(s.through) | bit(s.pulse, 30);
    r.words[8] = sixteenths(s.depth) | sixteenths(s.film_nm) << 16;
    r.words[9] = shared_exponent(s.scatter);
    r.words[10] = shared_exponent(s.emission);
    std::copy(s.texture, s.texture + 4, r.words + 11);
    r.words[15] = (s.height_slot & 0xFFFFu) | unorm(std::sqrt(std::max(s.height_scale, 0.0f) / 64.0f), 8) << 16 |
                  unorm(s.height_mid, 6) << 24 | static_cast<std::uint32_t>(s.height_mode) << 30;
    return r;
}

inline SurfaceNumbers unpack_surface(const SurfaceRecord& r) {
    using namespace record_detail;
    const std::uint32_t* w = r.words;
    const auto bit = [w](int k, std::uint32_t at) { return (w[k] >> at & 1u) != 0; };
    SurfaceNumbers s;
    s.albedo = from_colour10(w[0]);
    s.transport = static_cast<Transport>(w[0] >> 30);
    s.f0 = from_colour10(w[1]);
    s.f0_from_art = bit(1, 30);
    s.fibre = bit(1, 31);
    s.edge_tint = from_colour10(w[2]);
    s.cover = static_cast<Cover>(w[2] >> 30);
    s.roughness = from_unorm(w[3], 8);
    s.metalness = from_unorm(w[3] >> 8, 8);
    s.ior = 1.0f + from_unorm(w[3] >> 16, 8);
    s.cavity = from_unorm(w[3] >> 24, 8);
    s.anisotropy = from_snorm8(w[4]);
    s.brush = from_unorm(w[4] >> 8, 8);
    s.coat = from_unorm(w[4] >> 16, 8);
    s.coat_roughness = from_unorm(w[4] >> 24, 8);
    s.coat_ior = 1.0f + from_unorm(w[5], 8);
    s.sheen_roughness = from_unorm(w[5] >> 8, 8);
    s.thin_spread = from_unorm(w[5] >> 16, 8);
    s.g = from_snorm8(w[5] >> 24);
    s.sheen = from_colour10(w[6]);
    s.two_sided = bit(6, 30);
    s.wet_mask = bit(6, 31);
    s.through = from_colour10(w[7]);
    s.pulse = bit(7, 30);
    s.depth = static_cast<float>(w[8] & 0xFFFFu) / 16.0f;
    s.film_nm = static_cast<float>(w[8] >> 16) / 16.0f;
    s.scatter = from_shared_exponent(w[9]);
    s.emission = from_shared_exponent(w[10]);
    std::copy(w + 11, w + 15, s.texture);
    s.height_slot = w[15] & 0xFFFFu;
    const float scale = from_unorm(w[15] >> 16, 8);
    s.height_scale = scale * scale * 64.0f;
    s.height_mid = from_unorm(w[15] >> 24, 6);
    s.height_mode = (w[15] >> 30) == 3u ? HeightMode::Auto : static_cast<HeightMode>(w[15] >> 30);
    return s;
}

}  // namespace galaxy::pbr
