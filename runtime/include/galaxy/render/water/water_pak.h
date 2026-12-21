// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A stage's fluid pak, NFLD v1 (audit 03 §4, §5.1; the cook's crates/nebula-import/src/cook/fluid_pack.rs): every fluid
// body of the stage (kind, frame, analytic size, medium optics, wave spectrum, IceStep hosting, rail, waterfall ribbon)
// and the bed depth fields under the planar bodies, read in place. load_water_pak validates a blob once, by the same
// rules the cook's reader applies (canonical layout, zero padding, CRC-32, ranges, cross references, budgets), and
// WaterStageData then views it with no copy: its spans point into the caller's blob, which must outlive it.
//
// The records below are the file's own bytes (little-endian, the host's order on every platform the engine runs on):
// a blob 16-byte aligned holds them at their natural alignment. They are implicit-lifetime types (trivial, standard
// layout), so viewing the blob's bytes as them is defined (C++20 implicit object creation, P0593R6).

#include "galaxy/render/water/water_types.h"
#include "galaxy/render/water/water_waves.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace galaxy::render::water {

static_assert(std::endian::native == std::endian::little, "NFLD is little-endian and read in place");

// 2: each body names its scenario key, its zone's hash and its layer (fluid_pack.rs VERSION, agreed with Agent 1 12-17).
inline constexpr std::uint32_t kNfldVersion = 2;
// The last layer a body may name: LayerAE (fluid_pack.rs LAYER_MOST).
inline constexpr std::uint32_t kNfldLayerMost = 31u;
inline constexpr std::size_t kNfldAlign = 16;
inline constexpr std::uint32_t kNfldFlagMobile = 1u;
inline constexpr std::uint32_t kNfldNoField = 0xFFFFFFFFu;
inline constexpr float kNfldDepthQuantum = 0.25f;
inline constexpr std::size_t kNfldDesktopDepthBytes = std::size_t{8} << 20;
inline constexpr std::size_t kNfldMobileDepthBytes = std::size_t{2} << 20;

// Body flags.
inline constexpr std::uint32_t kNfldBodyIceStep = 1u << 0;
inline constexpr std::uint32_t kNfldBodyPhysicsOwner = 1u << 1;
inline constexpr std::uint32_t kNfldBodyFall = 1u << 2;
inline constexpr std::uint32_t kNfldBodyRail = 1u << 3;
inline constexpr std::uint32_t kNfldBodyRailClosed = 1u << 4;

// The most the swell lifts a code-drawn bowl.
inline constexpr float kBowlBaseAmplitude = kSwellMost;

struct NfldHeader {
    char magic[4];
    std::uint32_t version;
    std::uint32_t flags;
    std::uint32_t header_bytes;
    std::uint32_t file_bytes;
    std::uint32_t body_count;
    std::uint32_t rail_count;
    std::uint32_t field_count;
    float clarity;
    std::uint32_t depth_bytes;
    std::uint32_t bodies_offset;
    std::uint32_t rails_offset;
    std::uint32_t fields_offset;
    std::uint32_t data_offset;
    std::uint32_t crc32;
    std::uint32_t reserved;
    char stage[32];
};

struct NfldBody {
    std::uint32_t kind;          // FluidBodyKind
    std::uint32_t fluid_class;   // FluidClass
    std::uint32_t flags;
    std::uint32_t field;         // kNfldNoField: none
    float origin[3];
    float waves;
    float side[3];
    float ior;
    float up[3];
    float g;
    float front[3];
    float area;
    float size[3];
    std::uint32_t triangles;
    float sigma_a[3];            // per unit
    std::uint32_t rail_first;
    float sigma_s[3];            // per unit
    std::uint32_t rail_count;
    float wind_speed;
    float fetch;
    float direction;
    float peak_enhancement;
    float spread;
    float choppiness;
    float icestep_radius;
    std::uint32_t physics_count;
    float tiles[3];
    std::int32_t l_id;
    float lip0[3];
    float drop;
    float lip1[3];
    float width;
    float v0;
    float scroll[2];
    float aeration_length;
    float down[3];
    // The scenario key (fluid_pack.rs zone_hash, layer_index): FNV-1a 32 of the zone's lower-cased StageObjInfo name,
    // and the layer folder the body came from (0 Common, 1 LayerA ... 26 LayerZ, 27 LayerAA ... 31 LayerAE).
    std::uint32_t zone_hash;
    std::uint8_t layer;
    std::uint8_t zero[15];
};

struct NfldRailPoint {
    float point[3];
    float control_in[3];
    float control_out[3];
    std::int32_t args[8];
    std::uint32_t zero[3];
};

struct NfldField {
    std::uint32_t body;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t coarse_width;
    std::uint32_t coarse_height;
    std::uint32_t coarse_factor;
    float texel;
    float quantum;
    float origin[3];
    float axis_u[3];
    float axis_v[3];
    float up[3];
    std::uint32_t fine_offset;
    std::uint32_t coarse_offset;
    std::uint32_t zero[2];
};

// The file's layout (fluid_pack.rs's header, put_body, put_rail and field record).
static_assert(sizeof(NfldHeader) == 96 && offsetof(NfldHeader, crc32) == 56 && offsetof(NfldHeader, stage) == 64);
static_assert(sizeof(NfldBody) == 256 && offsetof(NfldBody, zone_hash) == 236 && offsetof(NfldBody, layer) == 240);
static_assert(offsetof(NfldBody, rail_first) == 108 && offsetof(NfldBody, rail_count) == 124);
static_assert(offsetof(NfldBody, wind_speed) == 128 && offsetof(NfldBody, physics_count) == 156);
static_assert(offsetof(NfldBody, tiles) == 160 && offsetof(NfldBody, l_id) == 172);
static_assert(offsetof(NfldBody, lip0) == 176 && offsetof(NfldBody, drop) == 188 && offsetof(NfldBody, width) == 204);
static_assert(offsetof(NfldBody, v0) == 208 && offsetof(NfldBody, aeration_length) == 220 && offsetof(NfldBody, down) == 224);
static_assert(sizeof(NfldRailPoint) == 80 && offsetof(NfldRailPoint, args) == 36);
static_assert(sizeof(NfldField) == 96 && offsetof(NfldField, fine_offset) == 80);
static_assert(std::is_trivially_copyable_v<NfldBody> && std::is_standard_layout_v<NfldBody>);
static_assert(std::is_trivially_copyable_v<NfldRailPoint> && std::is_standard_layout_v<NfldRailPoint>);
static_assert(std::is_trivially_copyable_v<NfldField> && std::is_standard_layout_v<NfldField>);

enum class PakError : std::uint8_t {
    None,
    TooSmall,
    Misaligned,     // the blob is not 16-byte aligned: its records cannot be viewed in place
    BadMagic,
    BadVersion,
    BadHeaderSize,
    SizeMismatch,
    BadChecksum,
    BadFlags,
    BadName,
    BadLayout,
    BadPadding,
    NonFinite,
    BadBody,
    BadRail,
    BadField,
    OverBudget,
};
[[nodiscard]] const char* pak_error_name(PakError e) noexcept;

// CRC-32 (IEEE 802.3) of a blob, the header's checksum field taken as zero (fluid_pack.rs pack_crc).
[[nodiscard]] std::uint32_t nfld_crc(std::span<const std::byte> blob) noexcept;
// Plain CRC-32 (the check value of "123456789" is 0xCBF43926).
[[nodiscard]] std::uint32_t crc32(std::span<const std::byte> bytes) noexcept;

// A depth field, in place: the fine texels (quarter units; 0 no water, 0xFFFF no bed within reach) and the coarse
// level (each the deepest of its coarse_factor^2 block).
struct DepthFieldView {
    const NfldField* header = nullptr;
    std::span<const std::uint16_t> fine;
    std::span<const std::uint16_t> coarse;

    // The bed's depth under the surface at frame-plane coordinates (u, v) from the field's origin (units), nearest
    // texel; kNoBed where no bed lies within reach, 0 outside the field or where no water is.
    static constexpr float kNoBed = 1.0e6f;
    [[nodiscard]] float depth_at(float u, float v) const noexcept;
};

class WaterStageData {
public:
    [[nodiscard]] std::string_view stage() const noexcept { return stage_; }
    [[nodiscard]] bool mobile() const noexcept { return mobile_; }
    [[nodiscard]] float clarity() const noexcept { return clarity_; }
    [[nodiscard]] std::uint32_t crc() const noexcept { return crc_; }
    [[nodiscard]] std::span<const NfldBody> bodies() const noexcept { return bodies_; }
    [[nodiscard]] std::span<const NfldRailPoint> rails() const noexcept { return rails_; }
    [[nodiscard]] std::span<const NfldField> fields() const noexcept { return fields_; }
    [[nodiscard]] std::size_t depth_bytes() const noexcept { return depth_bytes_; }

    // A body's rail points (empty where it has no rail) and its depth field (header null where none).
    [[nodiscard]] std::span<const NfldRailPoint> rail_of(const NfldBody& body) const noexcept;
    [[nodiscard]] DepthFieldView field(std::uint32_t index) const noexcept;
    [[nodiscard]] DepthFieldView field_of(const NfldBody& body) const noexcept;

    // The engine's descriptions of a body (water_types.h): its frame, size and medium (the depth pointer left null:
    // the field is field_of's view), its wave spectrum, and a fall's ribbon.
    [[nodiscard]] FluidBodyDesc body_desc(std::uint32_t index) const noexcept;
    [[nodiscard]] WaveSpectrum spectrum(std::uint32_t index) const noexcept;
    [[nodiscard]] WaterfallRibbonDesc fall_desc(std::uint32_t index) const;

private:
    friend PakError load_water_pak(std::span<const std::byte> blob, WaterStageData& out) noexcept;
    const std::byte* base_ = nullptr;
    std::string_view stage_{};
    bool mobile_ = false;
    float clarity_ = 0.0f;
    std::uint32_t crc_ = 0;
    std::size_t depth_bytes_ = 0;
    std::span<const NfldBody> bodies_{};
    std::span<const NfldRailPoint> rails_{};
    std::span<const NfldField> fields_{};
};

// Validates `blob` (NFLD v1) and views it in `out`. On any error `out` is left empty and the error says why: a short or
// misaligned blob, another magic or version, a size or checksum that does not match, an unknown flag, a stage name
// that is not 1 to 31 ASCII bytes, a section not where the canonical layout puts it, a non-zero padding byte, a number
// that is not finite, a body, rail point or field out of range or naming what does not name it back, a coarse texel
// that is not its block's deepest, or depth texels past the tier's budget.
[[nodiscard]] PakError load_water_pak(std::span<const std::byte> blob, WaterStageData& out) noexcept;

// What the tracer's clear layer takes from a stage's pak (core/rt_walk.h RtFrameInput water_medium and falls; the
// patch w2-02 binds them): the water's medium (rt_transmit.hlsl water_medium: g_pass_value[1] sigma_a and g, [2]
// sigma_s and the index, per unit, the pak's own numbers: the pass holds them to the stage's clear way), from the
// stage's largest body of the water class by its surface's area, zero where it has none (the pass then takes the
// calibrated water); and the falls' texels (rt_waves.hlsli g_falls at t8: four RGBA32F texels a fall, (lip0, drop),
// (lip1, aeration length), (down, bow), (v0, breakup length, thickness at the lip, 0), at most kRtFallsMost rows). The bow is how far the
// sheet's bounds stand out from its lip's plane: 0 for a flat sheet, a radius for a curtain round a planet's rim.
inline constexpr std::size_t kRtFallsMost = 32;     // rt_waves.hlsli kFallsMost
inline constexpr std::size_t kRtFallTexels = 4;
// A torn strand's thickness and a fall's thinnest sheet, units (rt_common.hlsli kFoamVeil).
inline constexpr float kRtFallSheet = 18.0f;
// A fall's sheet at its lip, units: the water crosses its brink at the critical depth, v0^2 / g (a free overfall's
// brink, Rouse 1936), never thinner than a strand, and no deeper than a stream of its width runs (kRtFallWidthPerDepth:
// Rosgen 1994, a channel's width over its depth 12 or more for all but entrenched streams). Beach Bowl's cliff fall
// (v0 208, 1990 wide) is 44 units at its lip; Honeyhive's (846, 842 wide) 70, where its scroll's speed alone gave 730; the
// Astro Dome's well (154, 168 wide) 18, a stream. Every fall had one 18-unit sheet, and every curtain tore into the
// same few strands as a trickle (owner 12-17: falls substantial, large ones apart from narrow streams).
inline constexpr float kRtFallGravity = 981.0f, kRtFallWidthPerDepth = 12.0f;
[[nodiscard]] inline float rt_fall_thickness(float v0, float width) noexcept {
    const float critical = v0 * v0 / kRtFallGravity;
    return std::clamp(critical, kRtFallSheet, std::max(width / kRtFallWidthPerDepth, kRtFallSheet));
}
// How far a fall's sheet falls whole before it is broken into strands, units: Horeni's free nappe, L_b = 6 q^0.32 m for a
// unit discharge q in m^2/s (Horeni 1956, as Ervine and Falvey 1987 give it), q = v0 x the sheet's thickness at its lip.
// Beach Bowl's cliff fall breaks at some 580 units, Honeyhive's at some 1100.
[[nodiscard]] inline float rt_fall_breakup(float v0, float thickness) noexcept {
    const float q = std::max(v0, 1.0f) / 100.0f * (std::max(thickness, kRtFallSheet) / 100.0f);
    return 600.0f * std::pow(q, 0.32f);
}
struct RtWaterMedium {
    float values[2][4]{};
};
[[nodiscard]] RtWaterMedium rt_water_medium(const WaterStageData& stage) noexcept;
// A zone of the stage and the layers of it the chosen scenario placed (nebula_frame_list.h NebulaZoneLayers): bit i set
// for its layer i, as NfldBody layer counts them.
struct NfldZonePlaced {
    std::uint32_t zone_hash = 0u;
    std::uint32_t layers = 0u;
};
// Whether the chosen scenario places a body: its zone is among `zones` with its layer's bit set. With no zones given (the
// game has named none: outside a stage, before the scenario is chosen) every body is, as before the scenario key.
[[nodiscard]] bool nfld_body_placed(const NfldBody& body, std::span<const NfldZonePlaced> zones) noexcept;
// A fall's drop to the water it falls into: the authored drop (its mesh's top to its bottom, which a pool's surface
// commonly covers, the sheet run on under it) shortened to the level of the highest water surface standing above its
// foot within kFallMeetsReach of its drop: a level body's (a pool's or a bowl's at its origin, an area's at its top) whose
// footprint holds the fall's middle, or the lip of another fall within the fall's width of its middle (the pool that
// spills into it). By the mesh's bottom the sheet came down whole through the pool's surface and the pool's faces cut it
// along their edges (Honeyhive, owner 12-18). A fall over no water keeps its drop.
inline constexpr float kFallMeetsReach = 0.25f;
[[nodiscard]] float rt_fall_drop(const WaterStageData& stage, const NfldBody& fall, std::span<const NfldZonePlaced> zones = {}) noexcept;
// The falls' texels of the bodies the scenario places (nfld_body_placed): a fall of another scenario's layer (a
// galaxy's later star that brings its water) is no fall of this one's.
[[nodiscard]] std::vector<std::array<float, 4>> rt_fall_texels(const WaterStageData& stage, std::span<const NfldZonePlaced> zones = {});

}  // namespace galaxy::render::water
