// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A material's RTMT record (written by the cook, crates/nebula-import/src/cook/rt_measure.rs record; the raster never
// reads it) as the item table's words hold it (rt_common.hlsli, rt_shade.hlsli rt_hit_read). Header-only: the
// registries read every model's records with it, and the tracer's unit tests read hand-made records with it.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace galaxy::render::core {

// The record's bytes (rt_measure.rs RTMT_BYTES) and the fields this reader takes.
constexpr std::uint32_t kRtmtBytes = 120u;
constexpr std::uint32_t kRtmtGlowSourceAt = 3u;   // glow_source: low 5 bits its row (1 + NEBULA_ROW_*, 16 vertex), bits 5-7 GLOW_*
constexpr std::uint32_t kRtmtTransmissionAt = 16u;  // f32 transmission: the share of a clear face's light that passes (0 to 1)
constexpr std::uint32_t kRtmtEmissionAt = 32u;    // f32 emission[3]: what it shows with no light, in the base's convention
constexpr std::uint32_t kRtmtGlowAt = 72u;        // f32 glow[4]: colour, then candela (below 0 a luminance; 0 no light)
constexpr std::uint32_t kRtmtEnvTintAt = 88u;     // f32 env_tint[3]: its painted reflection's colour, largest channel 1
constexpr std::uint32_t kRtmtEnvMapAt = 100u;     // env_map (255 none)
constexpr std::uint32_t kRtmtFlags2At = 101u;     // flags 2 (rt_measure.rs HIT2_*)
constexpr std::uint8_t kRtmtPaintedLit2 = 1u << 0u;  // HIT2_PAINTED_LIT: a painted material de-baked, lit as any surface
constexpr std::uint8_t kRtmtTwin2 = 1u << 1u;     // HIT2_TWIN_BACKFACE: the back sheet of a coplanar water or fall pair
constexpr std::uint8_t kRtmtLens2 = 1u << 2u;     // HIT2_LENS: a black hole's core
constexpr std::uint8_t kRtmtHidden2 = 1u << 3u;   // HIT2_HIDDEN: a stand-in the tracer replaces
constexpr std::uint8_t kRtmtRaster2 = 1u << 5u;  // HIT2_RASTER: a blended overlay left to the game
constexpr std::uint8_t kRtmtColourUnlit2 = 1u << 4u;  // HIT2_COLOUR_UNLIT: lit, but its colour does not rise with light
constexpr std::uint8_t kRtmtEnvByVertex2 = 1u << 6u;  // HIT2_ENV_BY_VERTEX: its painted reflection times the vertex colour
constexpr std::uint8_t kRtmtHotHue2 = 1u << 7u;  // HIT2_HOT_HUE: it glows only where its art is hot (rt_frame.hlsli rt_hot_hue)
// Item word 24's bit 25: the painted reflection takes the art's hue at the pixel (kRtmtEnvByVertex2; rt_env_tint_art).
constexpr std::uint32_t kRtEnvTintArt = 1u << 25u;
constexpr std::uint32_t kRtmtWaveScaleAt = 102u;  // HIT_WAVE_SCALE_AT: a water row's wave_scale x 255
constexpr std::uint32_t kRtmtThroughAt = 103u;    // the sun's share on its far side x 255
constexpr std::uint32_t kRtmtBodyAt = 104u;       // f32 body: a clear thing's painted body over what passes (0 to 1); below 0 the class's own
constexpr std::uint32_t kRtmtShineAt = 108u;      // f32 shine: its highlight's gain (0 to 16); below 0 the class's own
constexpr std::uint32_t kRtmtTintKeepAt = 112u;   // f32 tint_keep: below 0 the class's own
constexpr std::uint32_t kRtmtEnvCoordAt = 116u;   // env_coord (from 1, 0 none), then env_space
// Their low bits (the high bits a lamp's spot: rt_measure.rs spot_bits) and the spot's step in degrees (RTMT_SPOT_STEP).
constexpr std::uint8_t kRtmtEnvCoordBits = 15u, kRtmtEnvSpaceBits = 7u;
constexpr float kRtmtSpotStep = 3.0f;
constexpr std::uint32_t kRtmtBaseCoordAt = 118u;  // base_coord (bits 0-3, from 1; 0 no first coordinate of the mesh), place_coord (bits 4-7)
constexpr std::uint32_t kRtmtWarpAt = 119u;       // warp: its warp map's coordinate (from 1, bits 0-3), its matrix (1-3, bits 4-5)
constexpr std::uint8_t kRtmtDrawnShadow = 1u << 5u;  // HIT_DRAWN_SHADOW
constexpr std::uint8_t kRtmtEnvironment = 1u << 4u;  // HIT_ENVIRONMENT
constexpr std::uint8_t kRtmtMetal = 2u, kRtmtGlass = 3u, kRtmtEmissive = 6u, kRtmtPainted = 7u, kRtmtTranslucent = 8u, kRtmtWater = 9u, kRtmtWaterFoam = 10u;  // hit_record.rs Class
// Item word 15 bit 28 (rt_frame.hlsli kLookShowsItself): a painted material whose light is painted into its art and not
// taken out (no HIT2_PAINTED_LIT): it shows its colour as its light, never lit again by the tracer.
constexpr std::uint32_t kRtLookShowsItself = 1u << 28u;
// Item word 15 bit 29 (rt_frame.hlsli kLookHotHue): one material for rock and the lava in it (Bonefin's column): lit as a
// surface, and where its art is hot (rt_hot_hue) it also shows itself, its emission by that share.
constexpr std::uint32_t kRtLookHotHue = 1u << 29u;
// The record's byte 119 bit 6 (hit_record.rs, the cook's "added" mark): its painted reflection's stage adds over the
// whole colour before it (d the previous colour, a later stage), as a coat over the base, not a mix that takes the
// base's place. Item word 15 bit 30 (rt_frame.hlsli kLookEnvAdded): the colour reads that stage with no light and its
// map's mean (rt_common.hlsli rt_env_added_out), the reflection weighs the map by the surface's own mirror
// (rt_painted_light).
constexpr std::uint8_t kRtmtEnvAdded = 1u << 6u;
constexpr std::uint32_t kRtLookEnvAdded = 1u << 30u;
// What made a material a light (hit_record.rs GLOW_*, glow_source bits 5-7): a hot body by its name (lava, a sun).
constexpr std::uint8_t kRtmtGlowName = 2u;
// The emission's bytes (item word 14 bits 0-23): a channel's square root over kRtEmissionMost, so a dim glow keeps its
// steps (rt_shade.hlsli rt_hit_read squares it back). 1 is the stage's white; 16 leaves room for
// a hot body's luminance (lava's 500 cd/m2 is 10.5 at a bright stage's 150 lux), which 4 clipped.
constexpr float kRtEmissionMost = 16.0f;
// Item word 23 (rt_frame.hlsli kOptics*): bits 0-7 the transmission x 255; bits 8-15 the body, 0 the class's own, else
// 1 + body x 254; bits 16-23 the shine, 0 the class's own, else 1 + shine / 16 x 254. Item word 24: its painted
// reflection's colour (env_tint) a byte a channel, bit 24 set where the record gives one.
constexpr float kRtShineMost = 16.0f;
constexpr std::uint32_t kRtEnvTintKnown = 1u << 24u;

// A mesh's cooked record in the pak's surfaces (rt_records.h), and which of its material's maps its textures are: albedo,
// mask, normal, emission, height.
struct RtRecordUse {
    static constexpr std::uint32_t kNoRecord = 0xFFFFFFFFu;
    static constexpr std::uint8_t kNoMap = 0xFFu;
    std::uint32_t record = kNoRecord;
    std::uint8_t maps[5] = {kNoMap, kNoMap, kNoMap, kNoMap, kNoMap};
};

// Item words 11 to 15 and 17 of a mesh (rt_glue.cpp): word 11 its class, flags, roughness and metal, a byte each; word 12
// its colour under full light, a byte a channel, and the share of its look a painted reflection carries; word 14 its
// emission (bits 0-23, kRtEmissionMost) and the sun's share on its far side x 63 (bits 26-31); word 15 a clear thing's
// share of its art's colour the light through it keeps at its own thickness (bits 0-7 x 255, 0 the class's own), its index ((n - 1) x 100,
// bits 12-19), a water row's wave scale (bits 20-27) and whether it shows itself (bit 28, kRtLookShowsItself); word 17
// its thickness in units. `known` false: a model cooked
// without RTMT, or a mesh of no material: the table's defaults.
struct RtLook {
    std::uint32_t look = 128u << 16u;      // class 0 (a dielectric), no flags, roughness 0.5, no metal
    std::uint32_t colour = 0x00FFFFFFu;    // white, no painted reflection
    std::uint32_t through = 0u;
    std::uint32_t index = 0u;
    float thickness = 0.0f;
    std::uint32_t optics = 255u;           // item word 23: all passes, the class's own body and shine
    std::uint32_t env_tint = 0u;           // item word 24: none given (the reflection untinted)
    std::uint32_t program_at = 0u;        // its colour program's first byte in the model's file (RTMT, rt_measure.rs program); 0 none
    bool record_only = false;             // that program is only for the colours the game changes in its record; no hit runs it
    bool known = false;
    bool drawn_shadow = false;  // a shadow drawn by hand (the record's HIT_DRAWN_SHADOW): never traced, never casts
    // A stand-in the tracer replaces (HIT2_HIDDEN: a screen-warp layer, the back-face twin of a fall's sheet): a blended
    // draw of it is left out of the tracer's scene and of the raster while it traces. `lens` (HIT2_LENS): a black hole's
    // core, whose bound bends the rays that pass near it (rt_glue.cpp, rt_apply.hlsl rt_lens).
    // `twin` (HIT2_TWIN_BACKFACE, rt_water.tsv twin_backface): the back sheet of a coplanar front and back pair of water
    // or falling water; hidden as well, so the pair is one surface, its front's, which the tracer meets from both sides.
    bool hidden = false;
    bool twin = false;
    bool lens = false;
    // `raster` (HIT2_RASTER, rt_materials.tsv traced raster): a blended overlay the tracer leaves out of its scene and
    // the game draws over the traced picture (a crystal cage's painted highlight).
    bool raster = false;
    // The material's slot of the map it reads through the normal (the record's env_map, byte 100: its painted
    // reflection), 0xFF none; the coordinate it reads it through (byte 116, from 1) and what that coordinate reads
    // (byte 117: rt_measure.rs ENV_*, bit 2 three rows). A record without the coordinate names no map.
    std::uint8_t environment = 0xFFu;
    std::uint8_t env_coord = 0u;
    std::uint8_t env_space = 0u;
    // A lamp's spot (rt_glow.tsv's spot cell; rt_measure.rs spot_bits, in the high bits of bytes 116 and 117): its outer
    // half angle in degrees (byte 117 bits 3-7, 3-degree steps; 0 not a spot) and its inner (byte 116 bits 4-7,
    // fifteenths of the outer), about the lamp's axis: its mesh's thinnest side, model +z (rt_glue.cpp).
    float spot_outer = 0.0f;
    float spot_inner = 0.0f;
    // The coordinate its colour map is read through where it is the mesh's first (byte 118, from 1), moved by the rows
    // the draw has for it (a scrolling fall's, an animation's); 0 where it is another.
    std::uint8_t base_coord = 0u;
    // The coordinate that lays a map by the place in the world (byte 118's high bits, from 1; 0 none): a light's, where the material's
    // surface record has one (rt_map_places.h rt_record_lit_by_place).
    std::uint8_t place_coord = 0u;
    // Its colour map's warp (byte 119, rt_measure.rs warp: a fall's streaks moved by its warp map): the coordinate its
    // warp map is read through, from 1 (0 none), and the warp's matrix, 1 to 3. The warp's block follows its program's
    // stages (registries.cpp rt_looks_of checks it is there).
    std::uint8_t warp_coord = 0u;
    std::uint8_t warp_matrix = 0u;
    // Its warp map (0-7, the warp block's first word; registries.cpp rt_looks_of), 0xFF none.
    std::uint8_t warp_map = 0xFFu;
    // Its program's other coordinate (head word 0 bits 20-23, rt_measure.rs RTMT_PROGRAM_OTHER_SHIFT; registries.cpp
    // rt_looks_of): the mesh's first coordinate by another matrix than the colour map's, through which its stages marked
    // RTMT_STAGE_OTHER_COORD read their maps; from 1, 0 none. `other_own`: that coordinate is the mesh's first as it is.
    std::uint8_t other_coord = 0u;
    bool other_own = false;
    // The light it gives (glow, bytes 72-87): colour (largest channel 1), then candela, below 0 a luminance the
    // renderer makes an intensity by the part's size; 0 no light. Its row (glow_source's low 5 bits: 1 + the
    // program head's value, registers 1-3, constants 4-7, material colours 8-9; 16 the vertex colour; 0 none) and why
    // it glows (bits 5-7, GLOW_*). `glow_cooked`: that row's colour as cooked (rt_glow_cooked), so the game's change
    // to it scales the light (a lamp it dims, tints or turns off); `glow_cooked_known` false: none to scale by.
    float glow[4]{};
    std::uint8_t glow_source = 0u;
    // Lit, but its colour does not rise with light (HIT2_COLOUR_UNLIT): the raster shows its colour whole on every side
    // (Ghostly's tower and the Galaxy Reactor's stone: their light only adds a glow through the alpha on the faces
    // turned from it). rt_glue.cpp lights it by the frame's light, as the scene around it (the owner's Good Egg
    // reference), never by the ambient the game names at the draw, which it does not light it by.
    bool colour_unlit = false;
    // A painted material the cook de-baked (HIT2_PAINTED_LIT): its colour channel takes no light, so the raster shows
    // it whole on every side, its shade painted in; the tracer lights it again, as it lights a colour_unlit one.
    bool painted_lit = false;
    bool glow_cooked_known = false;
    bool pipe = false;  // an Observatory pipe of a pak cooked with its old row (rt_mends.h)
    float glow_cooked[3]{};
};

// A record's little-endian float, 0 where it is not finite.
inline float rt_record_number(const std::uint8_t* record, std::uint32_t offset) noexcept {
    float v = 0.0f;
    std::memcpy(&v, record + offset, sizeof(float));
    return std::isfinite(v) ? v : 0.0f;
}

// An emission (0 to kRtEmissionMost a channel) as word 14's low three bytes.
inline std::uint32_t rt_emission_bytes(const float emission[3]) noexcept {
    std::uint32_t out = 0u;
    for (unsigned c = 0; c < 3u; ++c) {
        const float share = std::clamp(std::isfinite(emission[c]) ? emission[c] : 0.0f, 0.0f, kRtEmissionMost) / kRtEmissionMost;
        out |= static_cast<std::uint32_t>(std::lround(std::sqrt(share) * 255.0f)) << (8u * c);
    }
    return out;
}

// A colour of the tables or the art (display encoded, 0 to 1), linear.
inline float rt_srgb_linear(float x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
}

// A light's hue from its colour: linear, at a luminance of 1. The colour names the hue and the light's own number its
// strength, so a deep orange sends as much light as white does. Black: none. Every lamp's and every hot surface's colour
// is converted here, once.
inline void rt_linear_hue(const float in[3], float out[3]) noexcept {
    static constexpr float kLuma[3] = {0.2126f, 0.7152f, 0.0722f};
    float luminance = 0.0f;
    for (unsigned c = 0; c < 3u; ++c) {
        out[c] = rt_srgb_linear(in[c]);
        luminance += kLuma[c] * out[c];
    }
    for (unsigned c = 0; c < 3u; ++c) {
        out[c] = luminance > 1e-6f ? out[c] / luminance : 0.0f;
    }
}

// A hot body's emission (word 14's low three bytes, linear) from its glow (colour; then minus its luminance, cd/m2) at
// the stage's white (cd/m2, rt_records.h RtStageLight::white): its luminance over white, as every source's is. Past what a
// channel holds, all three come down together: its hue stays.
inline std::uint32_t rt_hot_emission_bytes(const float glow[4], float white_nits) noexcept {
    const float level = std::max(-glow[3], 0.0f) / std::max(white_nits, 1.0f);
    float emission[3];
    rt_linear_hue(glow, emission);
    const float peak = std::max({emission[0], emission[1], emission[2]}) * level;
    const float held = peak > kRtEmissionMost ? level * (kRtEmissionMost / peak) : level;
    for (float& c : emission) {
        c *= held;
    }
    return rt_emission_bytes(emission);
}

// A clear thing's tint keep (0 to 1) as word 15's low byte: 0 the class's own (a record of 0 or below: the cook's clear
// default, its surface untinted and its colour in what passes; or the review gave none), else at least 1.
inline std::uint32_t rt_tint_keep_byte(float tint_keep) noexcept {
    if (!(tint_keep > 0.0f)) {
        return 0u;
    }
    return static_cast<std::uint32_t>(std::clamp(std::lround(std::min(tint_keep, 1.0f) * 255.0f), 1L, 255L));
}

// One record's fields as the item's words (every field but the colour program's place, which needs the file).
inline void rt_look_of_record(const std::uint8_t* record, RtLook& look) noexcept {
    const auto byte = [](float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    const auto number = [&](std::uint32_t offset) { return rt_record_number(record, offset); };
    const std::uint8_t klass = record[0], flags = record[2];
    look.look = klass | std::uint32_t{flags} << 8u | byte(number(4u)) << 16u | byte(number(8u)) << 24u;
    look.colour = byte(number(20u)) | byte(number(24u)) << 8u | byte(number(28u)) << 16u | byte(number(44u)) << 24u;
    const float emission[3] = {number(kRtmtEmissionAt), number(kRtmtEmissionAt + 4u), number(kRtmtEmissionAt + 8u)};
    look.through = static_cast<std::uint32_t>(std::lround(record[kRtmtThroughAt] * 63.0f / 255.0f)) << 26u | rt_emission_bytes(emission);
    const float ior = number(12u);
    const bool clear = klass == kRtmtGlass || klass == kRtmtWater || klass == kRtmtWaterFoam;
    // Its index's hundredths over 1 in bits 12-19; 0 is the class's own (glass 1.5), so a row of air (ior 1.0, the cooker's
    // least: an air bubble in water, a body of no index) is 1 (1.01, under the shaders' kRtAirMost 1.05: the shaders read air),
    // never the 0 that made it 1.5 glass in every pass (RTAAA-020).
    look.index = clear && ior >= 1.0f ? std::clamp(static_cast<std::uint32_t>(std::lround((ior - 1.0f) * 100.0f)), 1u, 255u) << 12u : 0u;
    // A metal's kind in the same bits (hit_record.rs metal_finish: ior 1 + kind / 100, gold 1 to platinum 7; 1.5 none,
    // its colour the art's): shade_metal_colour's F0. Left to the clear classes alone, every metal's kind read 0 and its
    // conductor F0 was never taken (Battlerock's chrome saucers, Megaleg's brass).
    if (klass == kRtmtMetal) {
        const long kind = std::lround((ior - 1.0f) * 100.0f);
        look.index = kind >= 1 && kind <= 7 ? static_cast<std::uint32_t>(kind) << 12u : 0u;
    }
    // Water's waves (rt_waves.hlsli sea_calm): its row's wave_scale in bits 20-27 (0: the stage's; a wall's,
    // rt_look_body_water).
    look.index |= klass == kRtmtWater ? std::uint32_t{record[kRtmtWaveScaleAt]} << 20u : 0u;
    look.index |= clear ? rt_tint_keep_byte(number(kRtmtTintKeepAt)) : 0u;
    look.index |= klass == kRtmtPainted && (record[kRtmtFlags2At] & kRtmtPaintedLit2) == 0u ? kRtLookShowsItself : 0u;
    look.index |= (record[kRtmtFlags2At] & kRtmtHotHue2) != 0u && klass != kRtmtEmissive ? kRtLookHotHue : 0u;
    look.thickness = std::max(number(68u), 0.0f);
    // A review's number below 0 is the class's own (0 in the word); every other is held to its range.
    const auto own_or = [&](std::uint32_t offset, float most) -> std::uint32_t {
        float v = 0.0f;
        std::memcpy(&v, record + offset, sizeof(float));
        if (!std::isfinite(v) || v < 0.0f) {
            return 0u;
        }
        return 1u + static_cast<std::uint32_t>(std::lround(std::min(v, most) / most * 254.0f));
    };
    // A clear class that the record says passes nothing (a review row that made it glass but gave no transmission) passes
    // all: the class is what makes it clear.
    const float passes = number(kRtmtTransmissionAt);
    look.optics = byte(clear && !(passes > 0.0f) ? 1.0f : passes) | own_or(kRtmtBodyAt, 1.0f) << 8u | own_or(kRtmtShineAt, kRtShineMost) << 16u;
    const float tint[3] = {number(kRtmtEnvTintAt), number(kRtmtEnvTintAt + 4u), number(kRtmtEnvTintAt + 8u)};
    const float tint_top = std::max({tint[0], tint[1], tint[2]});
    look.env_tint = tint_top > 0.0f ? byte(tint[0] / tint_top) | byte(tint[1] / tint_top) << 8u | byte(tint[2] / tint_top) << 16u |
                                          kRtEnvTintKnown
                                    : 0u;
    look.known = true;
    look.drawn_shadow = (flags & kRtmtDrawnShadow) != 0u;
    look.twin = (record[kRtmtFlags2At] & kRtmtTwin2) != 0u;
    look.hidden = (record[kRtmtFlags2At] & kRtmtHidden2) != 0u || look.twin;
    look.lens = (record[kRtmtFlags2At] & kRtmtLens2) != 0u;
    look.raster = (record[kRtmtFlags2At] & kRtmtRaster2) != 0u;
    look.colour_unlit = (record[kRtmtFlags2At] & kRtmtColourUnlit2) != 0u;
    look.env_tint |= (record[kRtmtFlags2At] & kRtmtEnvByVertex2) != 0u ? kRtEnvTintArt : 0u;
    look.painted_lit = klass == kRtmtPainted && (record[kRtmtFlags2At] & kRtmtPaintedLit2) != 0u;
    const std::uint8_t env_coord = static_cast<std::uint8_t>(record[kRtmtEnvCoordAt] & kRtmtEnvCoordBits);
    const bool environment = (flags & kRtmtEnvironment) != 0u && env_coord != 0u;
    look.environment = environment ? record[kRtmtEnvMapAt] : std::uint8_t{0xFFu};
    look.env_coord = environment ? env_coord : std::uint8_t{0u};
    look.env_space = environment ? static_cast<std::uint8_t>(record[kRtmtEnvCoordAt + 1u] & kRtmtEnvSpaceBits) : std::uint8_t{0u};
    look.spot_outer = static_cast<float>(record[kRtmtEnvCoordAt + 1u] >> 3u) * kRtmtSpotStep;
    look.spot_inner = look.spot_outer * static_cast<float>(record[kRtmtEnvCoordAt] >> 4u) / 15.0f;
    look.base_coord = static_cast<std::uint8_t>(record[kRtmtBaseCoordAt] & 15u);
    look.place_coord = static_cast<std::uint8_t>(record[kRtmtBaseCoordAt] >> 4u);
    look.warp_coord = static_cast<std::uint8_t>(record[kRtmtWarpAt] & 15u);
    look.warp_matrix = static_cast<std::uint8_t>(record[kRtmtWarpAt] >> 4u & 3u);
    look.index |= environment && (record[kRtmtWarpAt] & kRtmtEnvAdded) != 0u ? kRtLookEnvAdded : 0u;
    for (unsigned c = 0; c < 4u; ++c) {
        look.glow[c] = number(kRtmtGlowAt + 4u * c);
    }
    look.glow_source = record[kRtmtGlowSourceAt];
}

// Whether a material is a water body's surface, whose place the stage's traced water takes (rt_walk.h
// kRtWaterBodyModel): a water, and not a wall of its model (rt_water.tsv wave_scale 0: Beach Bowl's cup).
[[nodiscard]] inline bool rt_look_body_water(const RtLook& look) noexcept {
    return (look.look & 255u) == kRtmtWater && (look.index >> 20u & 255u) != 0u;
}

// A row's colour from its value words in the program head's encoding (rt_measure.rs program head words 5-18; the
// live block's words 1-14, rt_glue.cpp rt_program_live): `code` glow_source's 1 to 9 (registers C0-C2 signed 16
// bits a channel in 1/255, two words each; constants, material colours a byte a channel). False for any other code.
inline bool rt_row_colour(const std::uint32_t* values, std::uint8_t code, float out[3]) noexcept {
    if (code < 1u || code > 9u) {
        return false;
    }
    const std::uint32_t n = code - 1u;
    if (n < 3u) {
        const auto half = [](std::uint32_t w) { return static_cast<float>(static_cast<std::int16_t>(w & 0xFFFFu)) / 255.0f; };
        out[0] = half(values[n * 2u]);
        out[1] = half(values[n * 2u] >> 16u);
        out[2] = half(values[n * 2u + 1u]);
    } else {
        const std::uint32_t w = values[6u + (n - 3u)];
        for (unsigned c = 0; c < 3u; ++c) {
            out[c] = static_cast<float>(w >> (8u * c) & 255u) / 255.0f;
        }
    }
    return true;
}

// The glow a draw gives now: the cooked glow, its colour scaled channel by channel by how the game has changed its row
// since cooking (`live`, that row's colour at the draw, or null: none given), the largest channel's change moved into
// the strength. A channel the file's row has none of (under 8 of 255) is no share of anything: what the game puts there
// is added, at the strength the row's own channels shine with (Rainbow Mario's red register turned green or blue: by a
// share of a byte's step every such hue was the most there is, green and blue alike, and he lit the floor cyan). A row
// cooked black takes the live value against that step. Returns the strength (0: the game turned it off, or no glow).
inline float rt_live_glow(const RtLook& look, const float* live, float colour[3]) noexcept {
    for (unsigned c = 0; c < 3u; ++c) {
        colour[c] = look.glow[c];
    }
    if (live == nullptr || !look.glow_cooked_known || look.glow[3] == 0.0f) {
        return look.glow[3];
    }
    constexpr float kDark = 8.0f / 255.0f;
    float shine = 0.0f;  // the light a unit of the row gives, by its brightest channel; 0: a row cooked black
    for (unsigned c = 0; c < 3u; ++c) {
        if (look.glow_cooked[c] >= kDark) {
            shine = std::max(shine, look.glow[c] / look.glow_cooked[c]);
        }
    }
    float scaled[3], largest = 0.0f;
    for (unsigned c = 0; c < 3u; ++c) {
        const float now = std::clamp(std::isfinite(live[c]) ? live[c] : 0.0f, 0.0f, 8.0f);
        if (shine > 0.0f && look.glow_cooked[c] < kDark) {
            scaled[c] = std::max(look.glow[c] + shine * (now - look.glow_cooked[c]), 0.0f);
        } else {
            scaled[c] = look.glow[c] * std::min(now / std::max(look.glow_cooked[c], 1.0f / 255.0f), 8.0f);
        }
        largest = std::max(largest, scaled[c]);
    }
    if (!(largest > 1.0e-4f)) {
        return 0.0f;
    }
    for (unsigned c = 0; c < 3u; ++c) {
        colour[c] = scaled[c] / largest;
    }
    return look.glow[3] * largest;
}

}  // namespace galaxy::render::core
