// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RenderCore's side of ray tracing (core/rt_walk.h): starting and stopping the tracer with the config.ini flag and the device,
// handing it the meshes the registries place, and giving it the frame at the scene's opaque end. Built only into the
// Direct3D 12 and Vulkan renderers (NEBULA_RT_HOST). Everything here asks `rt_` first, which exists only while the tracer
// runs, so with ray tracing off nothing below does more than that test.
#include "galaxy/render/render_core.h"

#if defined(NEBULA_RT_HOST)

#include "galaxy/benchmark.h"
#include "galaxy/host_extension.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/affine.h"
#include "galaxy/render/ambient_occlusion_shape.h"
#include "galaxy/render/program_table.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_stage.h"
#include "render/core/compose.h"
#include "render/core/fade_stencil.h"
#include "render/core/material_block.h"
#include "render/core/pipeline_workers.h"
#include "render/core/present_gate.h"
#include "render/core/rt_draw_maps.h"
#include "render/core/rt_paint.h"
#include "render/core/rt_particles.h"
#include "render/core/rt_program_tint.h"
#include "render/core/rt_mends.h"
#include "render/core/rt_mii.h"
#include "render/core/rt_records.h"
#include "render/core/rt_room.h"
#include "render/core/rt_stages.h"
#include "render/core/rt_sphere.h"
#include "render/core/rt_walk.h"
#include "render/core/traced_shapes.h"
#include "rt_game_bridge.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <type_traits>

namespace galaxy::render {

namespace {

// Classes (rt_frame.hlsli kClassGlass, kClassTranslucent, kClassWater, kClassWaterFoam). Glass, water and falls are the clear classes: what the clear
// layer traces (rt_transmit.hlsl, rt_clear.hlsl) in place of their draws.
constexpr std::uint32_t kRtClassGlass = 3u, kRtClassTranslucent = 8u, kRtClassWater = 9u, kRtClassWaterFoam = 10u;

// A mesh's form as the draw shows it (draw_walker.cpp): with curved surfaces on, the curved form (its refined
// vertices and indices) unless the item asks the plain one (NEBULA_ITEM_PLAIN_MESH). The tracer builds what is drawn:
// the plain form's flat facets lie inside the curved surface the depth shows, and a pixel there would name nothing.
rt::TriangleInput rt_form(const core::GpuMesh& mesh, bool curved) noexcept {
    rt::TriangleInput input;
    input.positions = mesh.standing_positions != 0u ? mesh.standing_positions : mesh.positions;
    input.position_stride = 12u;
    input.vertex_count = curved ? mesh.refined_vertex_count : mesh.vertex_count;
    input.indices = curved ? mesh.refined_indices : mesh.indices;
    input.index_count = curved ? mesh.refined_index_count : mesh.index_count;
    input.index_bytes = mesh.index_bytes;
    // A ray that weighs every blended face it crosses (let_through_from, the shells of a look) must meet each once: a
    // structure may otherwise offer a triangle twice, and its colour was taken twice (audit D5).
    const std::uint32_t class_ = mesh.look.look & 255u;
    input.once = class_ == kRtClassGlass || class_ == kRtClassTranslucent || class_ == kRtClassWater || class_ == kRtClassWaterFoam;
    return input;
}

// Whether a mesh has a curved form to draw.
bool rt_has_curved(const core::GpuMesh& mesh) noexcept {
    return mesh.refined_index_count != 0u && mesh.refined_indices != 0u && mesh.refined_vertex_count != 0u;
}

// The geometry's key of a mesh's plain form where its curved form is the one its key names (an item that asks the
// plain form, with curved surfaces on).
constexpr std::uint64_t kRtPlainForm = std::uint64_t{1} << 40u;

// The cook's micromap of mesh `id`'s structure under `key`, built from `form` (its refined triangles when `refined`):
// decided by the cook's record of that triangle count, the device, and the packs (rt_omm_upload.h). The cook's micromaps
// (RTOM) were made from the model's own maps, and a replaced map's alpha cuts elsewhere: `pack_key` is the texture
// store's (texture_pack_replace_key): with no pack on no map is replaced; while the packs' index is being built any may
// be; once it is live, a map is replaced exactly where a pack names it.
void rt_want_micromap(core::RtWalk& rt, std::uint64_t key, std::uint32_t id, bool refined, const rt::TriangleInput& form,
                      const TextureStore& textures, std::uint64_t pack_key) {
    rt::CookedMicromapSource source;
    const bool found = rt::cooked_micromaps().find(id, source);
    const rt::CookedMicromapChoice choice =
        rt::choose_cooked_micromap(found ? &source : nullptr, refined, form.triangles(), rt.backend().micromaps(),
                                   [&textures, pack_key](std::uint64_t name) {
                                       return pack_key != 0u && (pack_key == TextureStore::kPackPending || textures.texture_pack_replaces(name));
                                   });
    if (choice.plan == rt::CookedMicromapPlan::Bad) {
        std::fprintf(stderr, "[rt] mesh %u: its cooked micromap does not fit its %u triangles; traced without it\n", id,
                     form.triangles());
    }
    rt.want_micromap(key, choice);
}

// Whether mesh `id`'s cooked cutout states (GpuMesh::cutout_states) stand for its maps as drawn: always with no pack on,
// never while the packs' index is being built, else unless a pack replaces a map of its model (rt_want_micromap's rule:
// the states were made from the model's own maps, and a replaced map's alpha cuts elsewhere).
bool rt_states_stand(std::uint32_t id, const TextureStore& textures, std::uint64_t pack_key) {
    if (pack_key == 0u) {
        return true;
    }
    rt::CookedMicromapSource source;
    if (pack_key == TextureStore::kPackPending || !rt::cooked_micromaps().find(id, source) || source.maps == nullptr) {
        return false;
    }
    return std::none_of(source.maps->begin(), source.maps->end(), [&textures](std::uint64_t map) { return textures.texture_pack_replaces(map); });
}

// A developer's view of the composite (core::RtFrameInput::view): --diagnostics rt-view-* (launch_args.h).
std::uint32_t rt_view() {
    return static_cast<std::uint32_t>((::galaxy::launch_args().rt_diagnostics & ::galaxy::kRtDiagnoseView) >> ::galaxy::kRtDiagnoseViewShift);
}

// The census of items (--diagnostics rt-items, launch_args.h).
bool rt_count_items() {
    return (::galaxy::launch_args().rt_diagnostics & ::galaxy::kRtDiagnoseItems) != 0u;
}

// The census's bins (rt_apply.hlsl): three words a row, from the occluder bins' first, its pixels and the sums of their
// x and y over 8; row 0 the traced pixels the item map names no item, row r item r (from 1); the rows the bins hold.
constexpr std::uint32_t kRtItemCensusWords = 3u, kRtItemCensusRows = 2u * rt::kOccluderBins / kRtItemCensusWords;
constexpr std::uint64_t kRtCensusEvery = 32u;  // frames between censuses, and between the signals' measures
constexpr std::uint64_t kRtPathsTellEvery = 30u;  // frames between the path-traced reference's counts (--diagnostics rt-paths)

// Each item the census counted on screen, most pixels first: its row, pixels, the middle of them (render pixels) and
// its material's name.
void rt_print_items(std::uint64_t frame, const std::uint32_t* bins, const std::vector<std::string>& names, std::uint32_t width,
                    std::uint32_t height) {
    struct Seen {
        std::uint32_t row, pixels;
        double x, y;
    };
    std::vector<Seen> seen;
    for (std::uint32_t row = 0u; row < kRtItemCensusRows; ++row) {
        const std::uint32_t* b = bins + row * kRtItemCensusWords;
        if (b[0] != 0u) {
            seen.push_back({row, b[0], 8.0 * static_cast<double>(b[1]) / b[0], 8.0 * static_cast<double>(b[2]) / b[0]});
        }
    }
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) { return a.pixels > b.pixels; });
    std::fprintf(stderr, "[rt] frame %llu: items on screen (%ux%u render pixels): %zu\n", static_cast<unsigned long long>(frame),
                 width, height, seen.size());
    for (const Seen& s : seen) {
        std::fprintf(stderr, "[rt]   item %u: %u pixels about %.0f %.0f: %s\n", s.row, s.pixels, s.x, s.y,
                     s.row == 0u ? "(no item: a traced pixel the item map names none)" : s.row - 1u < names.size() ? names[s.row - 1u].c_str() : "?");
    }
}

// The signals' measure (--diagnostics rt-signals): kRtSignalWords words a signal from the occluder bins' first
// (rt_signals.hlsl, its words' numbers), a line each with a pixel counted: means a pixel, and shares of the pixels in a
// thousand.
constexpr std::uint32_t kRtSignalWords = 64u;
void rt_print_signals(std::uint64_t frame, const std::uint32_t* bins) {
    static constexpr const char* kSignals[] = {"sun", "lamps", "highlights", "reflections", "bounce", "near", "clear"};
    static constexpr struct { unsigned word; bool sum; const char* name; } kWords[] = {
        {1u, false, "left_out"}, {2u, true, "raw"}, {3u, true, "time"}, {5u, true, "raw_off_time"},
        {6u, true, "grain"}, {7u, false, "bright_specks"}, {8u, false, "dark_specks"}, {9u, false, "spikes"},
        {10u, true, "spike_light"}, {11u, false, "age1"}, {12u, false, "age4"}, {13u, false, "age8"},
        {14u, false, "age16"}, {15u, false, "age32"}, {16u, false, "older"}, {18u, false, "kept"}, {19u, false, "no_frame_before"},
        {20u, false, "unknown_before"}, {21u, false, "off_picture"}, {22u, false, "other_item"}, {23u, false, "other_distance"},
        {24u, false, "other_facing"}, {25u, true, "change"}, {26u, false, "moves_itself"}, 
        {27u, false, "alone"}, {28u, false, "taps_to_5"}, {29u, false, "taps_to_15"}, {30u, false, "taps_to_24"},
        {32u, false, "lamp_kept"}, {33u, false, "lamp_changed"}, {34u, false, "no_lamp"}, {35u, false, "lamp_gone"}};
    for (std::size_t s = 0; s < std::size(kSignals); ++s) {
        const std::uint32_t* const b = bins + s * kRtSignalWords;
        if (b[0] == 0u) {
            continue;
        }
        std::string line;
        char text[64];
        for (const auto& word : kWords) {
            std::snprintf(text, sizeof(text), word.sum ? " %s %.5f" : " %s %.2f", word.name,
                          word.sum ? static_cast<double>(b[word.word]) / 64.0 / b[0] : 1000.0 * static_cast<double>(b[word.word]) / b[0]);
            line += text;
        }
        std::fprintf(stderr, "[rt] signal %s frame %llu: pixels %u%s\n", kSignals[s], static_cast<unsigned long long>(frame), b[0], line.c_str());
    }
}

// Triangles of structures the tracer builds in one frame (rt::Geometry::frame): the builds spread over frames rather than
// spike one. Measured builds will replace this (the old tracer timed them per GPU).
constexpr std::uint64_t kRtBuildBudget = 32000u;

// Draws whose vertices are the frame's own (the ring, instances, widened lines and points, bands, patterns): no
// registered mesh for a structure.
constexpr std::uint32_t kRtItemNotPlaced = NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES | NEBULA_ITEM_WIDE | NEBULA_ITEM_SPREAD_LINES |
                                           NEBULA_ITEM_SPREAD_POINTS | NEBULA_ITEM_BAND | NEBULA_ITEM_PATTERN;
// A pipeline state's blend (NEBULA_STATE_BLEND: op, source, destination) and depth write (NEBULA_STATE_DEPTH) bits.
constexpr std::uint32_t kRtBlendBits = 0x3FFu, kRtDepthWrite = 1u << 14u;
// Its depth test (NEBULA_STATE_DEPTH) and colour write (NEBULA_STATE_COLOR_WRITE).
constexpr std::uint32_t kRtDepthTest = 1u << 10u, kRtColourWrite = 1u << 17u;
// rt_common.hlsli kItemAdds: a draw that only adds light to the frame (blend add, destination factor one: a drawn light
// cone, a beam) takes nothing from a ray that passes it. Never a clear class (glass, water): what those let through is
// their class's.
constexpr std::uint32_t kRtItemAdds = 1u << 27u;
// rt::faces_of_cull reads the material's cull mode by these numbers.
static_assert(NEBULA_CULL_NONE == 0u && NEBULA_CULL_BACK == 1u && NEBULA_CULL_FRONT == 2u, "rt_scene.h faces_of_cull");
constexpr bool rt_class_clear(std::uint32_t look_class) noexcept {
    return look_class == kRtClassGlass || look_class == kRtClassWater || look_class == kRtClassWaterFoam;
}
// Water and falling water: the clear layer's however the game draws them (opaque too).
constexpr bool rt_class_water(std::uint32_t look_class) noexcept {
    return look_class == kRtClassWater || look_class == kRtClassWaterFoam;
}
// Code-drawn water: a site's own shader for a body of water, not a model's material (OceanBowl, OceanSphere, OceanRing:
// Sea Slide's sea, WaterRoad). Its vertices are the game's each frame (a ring's near parts are sent again as the waves
// move them), so it has no standing structure: each draw's corners are copied as a mesh in the tracer's layout
// (positions, attributes, a list corner by corner) into the frame's water arena (one upload, a mesh slot of its own) and
// posed by the skin pass through the draw's row (core/rt_walk.h RtSkinIn, no indices: the corners in threes).
constexpr std::uint64_t kRtSiteWaterKey = std::uint64_t{3} << 62u;
// Its record: water (item word 11's class), roughness 0.03 (bits 16-23: 8 of 255, as falling water's; its index bits
// stay 0, water's 1.333 by its class, so rt_common.hlsli rt_clear_fall never takes it for a fall).
constexpr std::uint32_t kRtSiteWaterLook = kRtClassWater | 8u << 16u;
// The corners one draw of it may give: OceanRing's near part is 2 x 9 points across x 16 along, 6 corners a quad.
constexpr std::uint32_t kRtSiteWaterCorners = 1u << 18u;
// The tracer's mesh layout a corner takes: its place (12 bytes), its attributes (24: normal, colour, first coordinate)
// and its list entry (4).
constexpr std::uint32_t kRtSiteCornerBytes = 12u + 24u + 4u;
// All of a frame's code-drawn water (Sea Slide's ring: about half a megabyte); more stays the raster's.
constexpr std::size_t kRtSiteWaterBytes = std::size_t{8} << 20u;
// A bubble effect's particles (rt_effects.tsv shape bubble) are traced spheres of the clear layer, each at its place and half
// side, cut by its size on the screen (rt_sphere.h), in the water arena (rt_scene_items).
// Their structures' names: a code-drawn part's (kRtSiteWaterKey, so the arena's failure path takes them too) with this bit.
constexpr std::uint64_t kRtSiteBubblesKey = kRtSiteWaterKey | std::uint64_t{1} << 61u;

// A code-drawn sea's own paint, as its shader (materials/ocean_bowl.hlsl, ocean_ring.hlsl, water_road.hlsl,
// ocean_sphere.hlsl) gives it: rt_surface.hlsl sea_paint reads it at the pixel, rt_transmit.hlsl lays it over what the
// way under the surface lets through as the game blends it. A block of kRtSeaWords after the items, word 17 of the
// item naming it (a byte in the item buffer: water has no thickness), word 23's kRtOpticsSea set. Row 0: its kind
// (kRtSeaPattern: the water map at two coordinates multiplied and halved; kRtSeaSphere: from the deep colour toward
// the shallow by the map tinted, at two coordinates multiplied and doubled), its map, its alpha, kRtSeaVertexAlpha
// where the vertex's alpha multiplies it; 1 the highlight (rgb added where the pattern's red is at a); 2 the tint of
// what shows through it (the game's frame behind, its tint: 0 where the shader adds none); 3 a sphere's tint of its
// map; 4, 5 a sphere's deep and shallow colours; 6 to 9 its two coordinates' rows (s, t over u, v, 1, 1); where
// kRtSeaEnvironment, its painted environment added as the shader adds it (WaterRoad's texture 3): 10, 11 the rows that
// take the model's normal to its coordinate, 12 its map; where kRtSeaMask, its shore mask's alpha multiplies its own
// (OceanBowl's texture 3): 10, 11 the mask's coordinate's rows, 12 its map.
constexpr std::uint32_t kRtSeaWords = 52u;
constexpr std::uint32_t kRtSeaPattern = 1u, kRtSeaSphere = 2u, kRtSeaVertexAlpha = 1u, kRtSeaEnvironment = 2u, kRtSeaMask = 4u;
// OceanBowl's mask coordinate over its first (Game/Map/OceanBowl.cpp: the grid's index at mTexStep, 5/120, where the
// first is at sTexRate0, 0.05).
constexpr float kRtOceanBowlMaskPerCoord = (5.0f / 120.0f) / 0.05f;
constexpr std::uint32_t kRtSeaNoMap = 0xFFFFFFFFu;
constexpr std::uint32_t kRtOpticsSea = 1u << 31u;  // rt_common.hlsli kRtOpticsSea (word 23's bits 0-23 are its optics)
// Word 23: a clear layer's draw the game draws opaque (no blend: its alpha covers nothing; rt_common.hlsli).
constexpr std::uint32_t kRtOpticsDrawnOpaque = 1u << 30u;
// Word 23 of a solid: not in the frame a code-drawn sea shows through itself (rt_common.hlsli kRtOpticsPastCopy).
constexpr std::uint32_t kRtOpticsPastCopy = 1u << 29u;

std::uint32_t rt_site_shader(std::uint64_t vertex_program) noexcept {
    return static_cast<std::uint32_t>((vertex_program & ~NEBULA_PROGRAM_SITE) >> 1u);
}

// The block of a code-drawn sea drawn by `shader` from its draw's constant rows (`count` of them, the shader's
// MaterialConstants in order: SiteMaterial lists them as the pixel rows) and its first map; false where it has fewer
// rows than its shader declares. `environment`: its fourth map (WaterRoad's painted environment, OceanBowl's shore
// mask), kRtSeaNoMap for none.
bool rt_sea_block(std::uint32_t shader, const float (*rows)[4], std::uint32_t count, std::uint32_t map, std::uint32_t environment,
                  std::vector<std::uint32_t>& out) {
    float block[kRtSeaWords]{};
    std::uint32_t head[4]{0u, map, 0u, 0u};
    float alpha = 1.0f;
    const auto row = [&](std::uint32_t at, const float* from) { std::memcpy(block + at * 4u, from, 16u); };
    const auto shift = [&](std::uint32_t at, float u, float v) {
        const float s[4]{1.0f, 0.0f, u, 0.0f}, t[4]{0.0f, 1.0f, v, 0.0f};
        row(at, s);
        row(at + 1u, t);
    };
    if (shader == NEBULA_SHADER_OCEAN_SPHERE) {
        if (count < 4u) {
            return false;
        }
        head[0] = kRtSeaSphere;
        alpha = rows[1][3];  // the deep colour's
        row(1u, rows[0]);
        row(3u, rows[3]);
        row(4u, rows[1]);
        row(5u, rows[2]);
        // Its two scrolls: a fifth row where its material has one, else they are in the vertices' own coordinates.
        const float still[4]{};
        const float* const scroll = count >= 5u ? rows[4] : still;
        shift(6u, scroll[0], scroll[1]);
        shift(8u, scroll[2], scroll[3]);
    } else if (shader == NEBULA_SHADER_OCEAN_BOWL) {
        if (count < 8u) {
            return false;
        }
        head[0] = kRtSeaPattern;
        head[3] = kRtSeaVertexAlpha;
        row(1u, rows[0]);  // the band
        row(2u, rows[1]);
        shift(6u, rows[2][0], rows[2][1]);  // its two scrolls, both on the first coordinate (the copied one)
        shift(8u, rows[2][2], rows[2][3]);
        // Its shore mask: alpha 0 over the islands and their shallows, where the game draws no bowl at all (the
        // shader discards there) and its lagoon and waves show alone. By the vertex alpha alone the bowl's pale paint
        // and its mint tint lay over Beach Bowl's shallows, mint where the game's are turquoise.
        if (environment != kRtSeaNoMap) {
            head[3] |= kRtSeaMask;
            const float s[4]{kRtOceanBowlMaskPerCoord, 0.0f, rows[3][2], 0.0f}, t[4]{0.0f, kRtOceanBowlMaskPerCoord, rows[3][3], 0.0f};
            row(10u, s);
            row(11u, t);
            std::memcpy(block + 48u, &environment, 4u);
        }
    } else if (shader == NEBULA_SHADER_OCEAN_RING) {
        if (count < 8u) {
            return false;
        }
        head[0] = kRtSeaPattern;
        head[3] = kRtSeaVertexAlpha;
        row(1u, rows[0]);
        row(2u, rows[1]);
        row(6u, rows[3]);  // coord[0], coord[1]
        row(7u, rows[4]);
        row(8u, rows[6]);  // coord[3], coord[4]
        row(9u, rows[7]);
    } else if (shader == NEBULA_SHADER_WATER_ROAD) {
        if (count < 9u) {
            return false;
        }
        head[0] = kRtSeaPattern;
        alpha = rows[2][2];
        if (rows[2][0] != 0.0f) {
            row(1u, rows[0]);  // the highlight at high detail only
        }
        row(2u, rows[1]);
        row(6u, rows[4]);
        row(7u, rows[5]);
        row(8u, rows[7]);
        row(9u, rows[8]);
        // The environment by the model's normal: coord[12], coord[13] at high detail, coord[9], coord[10] at low.
        const std::uint32_t env = 4u + (rows[2][0] != 0.0f ? 12u : 9u);
        if (environment != kRtSeaNoMap && count >= env + 2u) {
            head[3] |= kRtSeaEnvironment;
            row(10u, rows[env]);
            row(11u, rows[env + 1u]);
            std::memcpy(block + 48u, &environment, 4u);
        }
    } else {
        return false;
    }
    std::memcpy(&head[2], &alpha, 4u);
    std::memcpy(block, head, 16u);
    const std::size_t at = out.size();
    out.resize(at + kRtSeaWords);
    std::memcpy(out.data() + at, block, sizeof(block));
    return true;
}

// A renderer that can send its frame's commands so far in the middle of a frame (Direct3D 12's rt_commands_submit:
// RtFrameInput::submit_so_far), and that send.
template <typename R>
constexpr bool kRtSubmitsSoFar = requires(R& r) { r.rt_commands_submit(); };
template <typename R>
void* rt_submit_so_far(R& renderer) {
    if constexpr (kRtSubmitsSoFar<R>) {
        return renderer.rt_commands_submit();
    } else {
        return nullptr;
    }
}

bool rt_site_water(std::uint64_t vertex_program) noexcept {
    if (!program_written(vertex_program)) {
        return false;
    }
    const std::uint32_t shader = rt_site_shader(vertex_program);
    return shader == NEBULA_SHADER_OCEAN_BOWL || shader == NEBULA_SHADER_OCEAN_SPHERE || shader == NEBULA_SHADER_OCEAN_RING ||
           shader == NEBULA_SHADER_WATER_ROAD || shader == NEBULA_SHADER_WHIRLPOOL || shader == NEBULA_SHADER_OCEAN_RING_PIPE_INSIDE;
}
// The stage's water body a code-drawn sea is the water of (core/rt_walk.h RtSkinIn::water_body): 1 + its kind, by its
// shader; none for the rest (a whirlpool, a pipe's inside: no body of the water's rings).
std::uint8_t rt_site_water_body(std::uint32_t site_shader) noexcept {
    const auto body = [](water::FluidBodyKind kind) { return static_cast<std::uint8_t>(1u + static_cast<unsigned>(kind)); };
    switch (site_shader) {
    case NEBULA_SHADER_OCEAN_BOWL: return body(water::FluidBodyKind::Bowl);
    case NEBULA_SHADER_OCEAN_RING: return body(water::FluidBodyKind::Ring);
    case NEBULA_SHADER_OCEAN_SPHERE: return body(water::FluidBodyKind::Sphere);
    case NEBULA_SHADER_WATER_ROAD: return body(water::FluidBodyKind::Road);
    default: return core::kRtWaterBodyNone;
    }
}
// A big bubble (BigBubbleDrawer, NEBULA_SHADER_BIG_BUBBLE): the clear layer's as code-drawn water is, a thin film of
// water's index (rt_clear.hlsl kOpticFilm: glass of index 1.33, thickness 0): word 11 glass, roughness 0.015 (4 of
// 255); word 15 its index (rt_particles.h rt_bubble_index: water's in air, air's with the eye under water). Its warning tint (sStageColor1, its constants' second
// row: a colour toward which its alpha turns it as it is about to burst) is its colour word (white: no tint); its tint
// keep stays 0, a film's (rt_clear.hlsl).
constexpr std::uint32_t kRtSiteBubbleLook = kRtClassGlass | 4u << 16u;
// A code-drawn prop the game blends (a flag, a vine, a stalk, a swing's rope, a trapeze, a spider's thread, kelp:
// core::rt_site_prop): alpha-tested by its first map at kRtSitePropCutoff. One written into the depth before the
// tracer's point is a lit surface of the traced scene to every ray (RtSiteProp::Lit); a thread in no depth or a prop
// after the point keeps its raster pixels and is met by the tracer's other rays (rt::kMaskSolid). Luma's own blended
// sheets write no depth and stay out.
constexpr float kRtSitePropCutoff = 0.5f;  // tex_modulate.hlsl's visibility form cuts there too
// A code-drawn glow with no material record (no rt_glow.tsv row to light it): its chain's colour and its candela a
// metre of its length (as a long thin model's row gives it), from its draw's constant rows. A launch star's flight path
// (its normal orange: the texture names its colour and the draw names no texture's colour), a warp pod's tube (its glow
// colour, the first row).
constexpr float kRtSpinPathCandela = 120.0f, kRtWarpTubeCandela = 250.0f;
bool rt_site_glow_of(std::uint32_t shader, const NebulaFrameConstants* constants, float colour[3], float& candela) noexcept {
    const auto row = [&](std::uint32_t r) -> const float* {
        return constants != nullptr && constants->rows != nullptr && constants->vertex_rows + constants->pixel_rows > r ? constants->rows[r]
                                                                                                                       : nullptr;
    };
    const float* from = nullptr;
    static constexpr float kSpinPathOrange[3] = {1.0f, 0.55f, 0.2f};
    if (shader == NEBULA_SHADER_WARP_TUBE) {
        from = row(0u);
        candela = kRtWarpTubeCandela;
    } else if (shader == NEBULA_SHADER_SPIN_DRIVER_PATH) {
        from = kSpinPathOrange;
        candela = kRtSpinPathCandela;
    } else {
        return false;
    }
    if (from == nullptr) {
        return false;
    }
    float most = 0.0f;
    for (unsigned c = 0; c < 3u; ++c) {
        colour[c] = std::isfinite(from[c]) ? std::max(from[c], 0.0f) : 0.0f;
        most = std::max(most, colour[c]);
    }
    if (!(most > 1e-3f)) {
        return false;
    }
    for (unsigned c = 0; c < 3u; ++c) {
        colour[c] /= most;
    }
    return true;
}
// rt_frame.hlsli / rt_common.hlsli: an item of the scene's surfaces; no mesh bound.
constexpr std::uint32_t kRtItemSurface = 4u, kRtMeshNone = 9u;
// What a whirlpool stream shows (whirlpool_accelerator.hlsl): one colour toward another by its map, in the picture's encoded values as the
// game mixes them, which is a record's art (its map times the gain, and the base). Water, turned to foam: rough, and nothing seen through it.
pbr::SurfaceRecord rt_stream_record(std::uint32_t map, const float (&low)[4], const float (&high)[4]) noexcept {
    pbr::SurfaceNumbers stream;
    stream.base = {low[0], low[1], low[2]};
    stream.gain = {high[0] - low[0], high[1] - low[1], high[2] - low[2]};
    stream.roughness = 0.5f;
    stream.ior = 1.33f;
    stream.f0_from_art = true;
    constexpr std::uint32_t kRepeated = 1u << 23u | 1u << 25u;
    stream.texture[0] = stream.texture[3] = (map & pbr::kNoTexture) | kRepeated;
    return pbr::pack_surface(stream);
}
// The values a draw gives its colour program (rt_program_live), a block of words.
constexpr std::uint32_t kRtLiveWords = 16u;
// Item word 18: its surface record's number, its first byte over 64 (rt_shade.hlsli kRtRecordFlag).
constexpr std::uint32_t kRtRecordFlag = 1u << 31u;
// A draw's coordinate block (rt_coordinates; rt_reflect.hlsl environment_seen, rt_common.hlsli rt_base_coordinate and
// rt_warp_coordinate): its words, and word 3's flags: the painted reflection's rows are there, the colour map's are; its
// colour map is warped, its warp map's coordinate's rows are there, its warp matrix's are, its program's other
// coordinate's are (words 40-47), the rows of a light laid by the place are (words 48-55, rt_shade.hlsli rt_place_light).
constexpr std::uint32_t kRtEnvironmentWords = 56u;
constexpr std::uint32_t kRtMovedRowsAt = 16u;  // the first of the rows by which its pictures move over it (core::RtItemLook rows)
constexpr std::uint32_t kRtCoordEnvironment = 1u, kRtCoordBase = 2u, kRtCoordWarp = 4u, kRtCoordWarpRows = 8u, kRtCoordWarpMatrix = 16u,
                        kRtCoordOtherRows = 32u, kRtCoordPlace = 64u;
constexpr std::uint32_t kRtItemLit = 1u, kRtItemGround = 2u, kRtItemThin = 8u, kRtItemSky = 16u,
                        kRtItemAlphaTested = 128u;  // rt_frame.hlsli kItem*
constexpr std::uint32_t kRtItemSetCharacter = 1u << 28u, kRtItemSetPlanet = 1u << 29u;
// A map part its clip areas show (rt_frame.hlsli kItemClipped): a ray meets it only where clip_shows says.
constexpr std::uint32_t kRtItemClipped = 64u;
// The game's draws of its clip areas and of the fill over what they clip (MR::DrawType_ClipArea and
// DrawType_FallOutFieldDraw, the category NEBULA_CATEGORY_DRAW + the draw type), the most volumes a frame, and the
// words of one (rt_common.hlsli clip_shows: three rows, the shape, three spare).
constexpr std::uint32_t kRtCategoryClipArea = NEBULA_CATEGORY_DRAW + 37u, kRtCategoryClipFill = NEBULA_CATEGORY_DRAW + 38u;
// in.clip[2]'s bit for the clip areas' edge glow: its colour follows the volumes (rt_frame.hlsli kClipEdge).
constexpr std::uint32_t kRtClipEdge = 16u;
// The game's screen texture pass in its edge mode (image_effect.hlsl mode 5: the edge colour at its alpha times the
// texture's), its third constant row's x.
constexpr float kRtImageEffectEdge = 5.0f;
constexpr std::size_t kRtClipsMost = 64u, kRtClipWords = 16u;
// A clip volume's model past this many vertices is the game's sphere (ClipVolumeSphere), else its box (ClipVolumeBox).
constexpr std::uint32_t kRtClipBoxVertices = 36u;
// The glowing parts the emitter list takes, at most, and the widest (an emitter's largest radius, rt_emitters.cpp
// add_lamp); the share of its bound's disc a part fills; a particle point's radius, units. Room for those kept out of
// the view (rt_hold_unseen_glows) besides the drawn: the Observatory drew 124 at its lit corner, and at 128 a lamp held
// behind the camera and one drawn took each other's place as the eye moved, by which lit the view more. Battlerock's fences need more
// than 256 with what else shines there: past that number links in the middle of a fence went dark.
constexpr std::size_t kRtGlowLampsMost = 384u;
// A landmark lamp's score past the list's cap (RtLamp::macro): above any lamp's, under rt_keep_strongest's bar for no room.
constexpr float kRtLandmarkScore = 1e30f;
constexpr float kRtGlowShare = 0.25f, kRtParticlePointRadius = 5.0f;  // the share of a chain's or a cone's size that shows
// The star core's lamp at scale 1: its body's radius (units) and its intensity (candela): at a day's exposure it adds
// a fiftieth of a lit surface some 11,500 units off, across the Observatory's plaza and terraces.
constexpr float kRtStarCoreRadius = 400.0f, kRtStarCoreCandela = 40000.0f;
// A particle's quad (the game's jpa_pos table, particle_quads.hlsli): 50 units a side, half of it from the particle's
// place to its edge, before the particle's own scale (a billboard's size x and y, a world quad's matrix columns).
constexpr float kRtParticleQuadHalf = 25.0f;
// A glowing part this much longer than it is wide (its mesh box's longest side over the next) is a chain of lamps
// along it though one lamp would hold it: a rail's one lamp at its middle lit the ground by its ends at a fraction.
constexpr float kRtGlowLongShape = 3.0f;
// A glowing part whose surface is under this share of its box's longest side squared is thin (a wire, a rail bent
// about a cube's corners: its box square, its surface a strip), and a chain as a long one is; a panel's is 1 or more.
// Its triangles are summed up to kRtGlowThinMostCorners corners; past them it is not taken for thin.
constexpr float kRtGlowThinShare = 0.25f;
constexpr std::uint32_t kRtGlowThinMostCorners = 1u << 16u;
// rt_shade.hlsli: item word 1's glowing kinds. An area light (a glowing part no emitter stands for: wider than one, or
// with no bound): the rays that light something take its light where they meet it. A being's glowing body (a
// character's, or skinned: a Luma, a Tico): lit as its material, its glow over that. A hot body (lava, a sun: the
// record's glow rule GLOW_NAME): it shows its own colour whatever light reaches it.
constexpr std::uint32_t kRtItemArea = 32u, kRtItemBeing = 1u << 30u, kRtItemHot = 1u << 31u;

// A glowing part's surface over `longest` squared: its triangles (`list` of `list_count` corners, or each three of its
// `count` places where it has none), places of three floats `stride` bytes apart, in the units of `longest`. Infinite
// where it cannot be told (too few or too many corners, a corner past its places, not a number).
float rt_glow_thinness(const std::byte* vertices, std::uint32_t count, std::uint32_t stride, const std::uint32_t* list,
                       std::uint32_t list_count, float longest) {
    const std::uint32_t corners = list != nullptr && list_count != 0u ? list_count : count;
    if (corners < 3u || corners > kRtGlowThinMostCorners || !(longest > 0.0f) || !std::isfinite(longest)) {
        return INFINITY;
    }
    const auto place = [&](std::uint32_t c, double p[3]) {
        const std::uint32_t v = list != nullptr && list_count != 0u ? list[c] : c;
        if (v >= count) {
            return false;
        }
        float f[3];
        std::memcpy(f, vertices + std::size_t{v} * stride, sizeof(f));
        for (unsigned r = 0; r < 3u; ++r) {
            p[r] = f[r];
        }
        return true;
    };
    double area = 0.0;
    for (std::uint32_t c = 0; c + 2u < corners; c += 3u) {
        double a[3], b[3], d[3];
        if (!place(c, a) || !place(c + 1u, b) || !place(c + 2u, d)) {
            return INFINITY;
        }
        const double u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {d[0] - a[0], d[1] - a[1], d[2] - a[2]};
        const double x = u[1] * w[2] - u[2] * w[1], y = u[2] * w[0] - u[0] * w[2], z = u[0] * w[1] - u[1] * w[0];
        area += 0.5 * std::sqrt(x * x + y * y + z * z);
    }
    const double share = area / (double{longest} * double{longest});
    return std::isfinite(share) ? static_cast<float>(share) : INFINITY;
}

using core::RtGlowLink;

// A glow whose program takes several colours from the game at this draw, seen with all of them (rt_program_tint.h rt_program_glow); any
// other stays as rt_live_glow gave it.
void rt_glow_by_program(const core::GpuModel& model, const core::RtLook& look, const std::uint32_t* live, float colour[3], float& strength) {
    if (look.program_at < model.programs_from || look.program_at == 0u || look.record_only) {
        return;
    }
    const std::size_t first = (look.program_at - model.programs_from) / 4u;
    float now[3], candela = 0.0f;
    if (first < model.programs.size() &&
        core::rt_program_glow(model.programs.data() + first, model.programs.size() - first, look.environment, live, look.glow, now, candela)) {
        std::copy_n(now, 3u, colour);
        strength = candela;
    }
}
// A glow candidate's item where no traced body stands for it (a code-drawn glow the raster draws: an electric rail,
// a warp pod's tube): a lamp if it is among the strongest, never an area light.
constexpr std::uint32_t kRtGlowNoItem = 0xFFFFFFFFu;

// The glowing parts' lamps the game stopped drawing as they left the view, as candidates where they were last drawn
// (rt_emitters.h rt_hold_unseen_lamps). A new stage, or the stage begun again (its world's steps back), drops them all.
void rt_hold_unseen_glows(core::RtWalk& rt, const core::RtFrameInput& in) {
    // A thing of several parts gives its row's candela once.
    std::vector<core::RtLamp*> parts;
    std::vector<float> row;
    for (core::RtWalk::GlowCandidate& c : rt.frame_glow_candidates) {
        if (c.row_candela > 0.0f) {
            parts.push_back(&c.lamp);
            row.push_back(c.row_candela);
        }
    }
    core::rt_share_candela(parts, row);
    for (core::RtWalk::GlowCandidate& c : rt.frame_glow_candidates) {
        c.score = c.row_candela > 0.0f ? core::rt_lamp_score(c.lamp, in.world_from_eye) : c.score;
    }
    const std::uint32_t stage = core::rt_stage_now(), now = rt.frame_world_steps;
    if (stage != rt.held_glow_stage || now < rt.held_glow_steps) {
        rt.held_glow_stage = stage;
        rt.held_glows.clear();
        rt.held_spots.clear();
    }
    rt.held_glow_steps = now;
    std::vector<core::RtLamp> drawn, unseen;
    drawn.reserve(rt.frame_glow_candidates.size());
    for (const core::RtWalk::GlowCandidate& c : rt.frame_glow_candidates) {
        drawn.push_back(c.lamp);
    }
    rt.frame_glow_held = core::rt_hold_unseen_lamps(drawn, rt.held_glows, now, in.eye_from_world, in.ray, unseen);
    for (const core::RtLamp& lamp : unseen) {
        rt.frame_glow_candidates.push_back({lamp, kRtGlowNoItem, core::rt_lamp_score(lamp, in.world_from_eye)});
    }
    // The glowing parts that are spots (a headlamp's, a boss's eye): what they light can be in the view while they are not.
    drawn.clear();
    std::copy_if(rt.frame_beam_lamps.begin(), rt.frame_beam_lamps.end(), std::back_inserter(drawn),
                 [](const core::RtLamp& lamp) { return lamp.kind == core::kRtEmitterSpot; });
    unseen.clear();
    rt.frame_glow_held += core::rt_hold_unseen_lamps(drawn, rt.held_spots, now, in.eye_from_world, in.ray, unseen);
    rt.frame_beam_lamps.insert(rt.frame_beam_lamps.end(), unseen.begin(), unseen.end());
}

// The particle effects' lamps, their light over time (rt_emitters.h rt_steady_lamps). A world held still (the pause menu)
// holds it; a new stage, or the stage begun again, starts it afresh.
void rt_steady_effect_lamps(core::RtWalk& rt) {
    const std::uint32_t stage = core::rt_stage_now(), now = rt.frame_world_steps;
    if (stage != rt.steady_effect_stage || now < rt.steady_effect_steps) {
        rt.steady_effect_stage = stage;
        rt.steady_effects.clear();
        rt.steady_effect_steps = now;
    }
    rt.frame_effects_fading = core::rt_steady_lamps(rt.frame_effect_lamps, rt.steady_effects, now - rt.steady_effect_steps);
    rt.steady_effect_steps = now;
}

// The glowing parts that are lamps this frame: the kRtGlowLampsMost candidates that light the view most, each listed
// on its item (word 14 bits 24-25); every other candidate an area light (kRtItemArea), lit by the rays that meet it.
void rt_keep_glow_lamps(core::RtWalk& rt, std::vector<std::uint32_t>& items) {
    std::vector<core::RtWalk::GlowCandidate>& candidates = rt.frame_glow_candidates;
    const std::size_t all = candidates.size();
    std::vector<std::uint32_t> every;
    every.reserve(all);
    for (const core::RtWalk::GlowCandidate& c : candidates) {
        every.push_back(c.item);
    }
    core::rt_keep_strongest(candidates, kRtGlowLampsMost, [](const core::RtWalk::GlowCandidate& c) { return c.score; });
    std::vector<bool> lamp(items.size() / core::kRtItemWords, false);
    for (const core::RtWalk::GlowCandidate& c : candidates) {
        if (c.item == kRtGlowNoItem) {
            rt.frame_glow_lamps.push_back(c.lamp);
            continue;
        }
        if (c.item < lamp.size()) {
            lamp[c.item] = true;
            items[std::size_t{c.item} * core::kRtItemWords + 14u] |= 3u << 24u;
            items[std::size_t{c.item} * core::kRtItemWords + core::kRtItemChangesWord] |= c.lamp.kind == core::kRtEmitterStrand ? core::kRtItemLine : 0u;
            rt.frame_glow_lamps.push_back(c.lamp);
        }
    }
    for (const std::uint32_t item : every) {
        if (item < lamp.size() && !lamp[item]) {
            items[std::size_t{item} * core::kRtItemWords + 1u] |= kRtItemArea;
        }
    }
    rt.frame_glow_left = static_cast<std::uint32_t>(all - candidates.size());
}
// rt_sharc.hlsli kItemDynamic: a thing that moves on its own (a skinned body, a character) reads the radiance cache and
// never writes it, so it leaves no light behind it in the air. The light set's number keeps bits 8 to 25.
constexpr std::uint32_t kRtItemDynamic = 1u << 26u, kRtLightSetsMost = (1u << 9u) - 1u;
// Item word 1 bits 17-24 (rt_material.hlsli kItemDarkShift): how much of the part the game holds switched off, of 255.
constexpr std::uint32_t kRtItemDarkShift = 17u;
// That of the model drawn in `slot` (RtSignals.h NebulaRtDarkPart), 0 for every other.
std::uint32_t rt_dark_level(const std::vector<std::pair<std::uint32_t, std::uint32_t>>& parts, std::uint32_t slot) {
    const auto at = std::lower_bound(parts.begin(), parts.end(), std::pair<std::uint32_t, std::uint32_t>(slot, 0u));
    return at != parts.end() && at->first == slot ? at->second : 0u;
}
// A draw's bits for it, by its item class: the game's own water runs on in a part that is off.
std::uint32_t rt_dark_bits(const std::vector<std::pair<std::uint32_t, std::uint32_t>>& parts, std::uint32_t slot, std::uint32_t look_class) {
    return look_class == core::kRtmtWater || look_class == core::kRtmtWaterFoam ? 0u : rt_dark_level(parts, slot) << kRtItemDarkShift;
}
// The set table's floats a set (t2, rt_common.hlsli g_sets, kSetBytes): a fill slot of 8 floats, zero (rt_set_fills);
// the count of the set's lights (a word, then three
// unused); then its first kRtSetLightsMost lights in the raster's four rows (program.hlsli one_light_term: the colour
// 0-255; the angle terms and distance x; distance y and z, place x and y; place z and the direction), in the eye's
// space, for a lit alpha channel (rt_common.hlsli rt_set_alpha).
constexpr std::size_t kRtSetFillFloats = 8u, kRtSetLightsMost = 16u, kRtSetFloats = kRtSetFillFloats + 4u + kRtSetLightsMost * 16u;
// The radiance cache's anchor (rt_frame.hlsli g_sharc_anchor): the camera snapped to this many units (the near cells'
// 15 by 2^10), moved only when the camera goes past it; the near cells' size.
constexpr double kRtSharcAnchorStep = 15360.0;
constexpr float kRtSharcNearCell = 15.0f;
// The dome's running mean as the bounce rays count it: a twentieth a frame at 60 a second.
constexpr float kRtDomeStep = 0.05f;
// The black holes' cores kept a frame (the frame constants bend rays about all four, the nearest first: rt_frame.hlsli g_lens).
constexpr std::size_t kRtLensesMost = 4u;
// A black hole core mesh's radius over its horizon's: the warp sphere ends where the whole bend does, 3R.
constexpr float kRtLensWarpReach = 3.0f;
// The game's draw3D phase after the shadow volumes (NebulaFramePass.phase, MotionSignal::ScenePhase_OpaBeforeSilhouette):
// what is drawn in it takes no drop shadow.
constexpr std::uint8_t kRtPhaseNoShadow = 1u;
// Its phase of the fill (MotionSignal::ScenePhase_SilhouetteAndFillShadow): half black where the stencil is set, by the
// drop shadows' volumes the tracer leaves to the game and by the player's mark where a surface hides him.
constexpr std::uint8_t kRtPhaseFill = 6u;
static_assert(kRtPhaseFill == core::kRtFillPhase, "core::rt_stands_for keeps the fill by this phase");
// The player's mark where a surface hides him: NEBULA_CATEGORY_DRAW + MR::DrawType_PlayerSilhouette (35).
constexpr std::uint32_t kRtCategoryPlayerSilhouette = NEBULA_CATEGORY_DRAW + 35u;
constexpr std::uint32_t kRtNoMap = 0xFFFFFFFFu;
// Frames between the tracer's summary lines in the log.
constexpr std::uint64_t kRtSummaryFrames = 300u;
// The landing cue (rt_apply.hlsl landing_cue): the player's body across his drop, in game units (the game holds him in a
// ball of 60, MarioActor's binder: his body inside it), and how far above his feet the cue starts (the ground on a slope
// under one foot, the tops of his shoes).
constexpr float kRtCueRadius = 50.0f, kRtCueAbove = 30.0f;
// How far below his feet the cue reaches where it is his own (no drop volume of his): past any fall the camera frames;
// rt_apply.hlsl lays it on the first ground below him alone.
constexpr float kRtCueReach = 3000.0f;

// A character's draws (the player, an enemy, a friend, what one rides): a skinned body its own rays pass over at their
// start (rt_common.hlsli g_ray_own_slot); a planet's, lit by the planet set.
constexpr std::uint32_t item_set_kind(const NebulaFrameItem& item) noexcept {
    switch ((item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT) {
    case NEBULA_CATEGORY_NPC:
    case NEBULA_CATEGORY_RIDE:
    case NEBULA_CATEGORY_ENEMY:
    case NEBULA_CATEGORY_ENEMY_DECORATION:
    case NEBULA_CATEGORY_PLAYER:
    case NEBULA_CATEGORY_PLAYER_DECORATION:
    case NEBULA_CATEGORY_PLAYER_PARTS:
    case NEBULA_CATEGORY_INDIRECT_NPC:
    case NEBULA_CATEGORY_INDIRECT_ENEMY:
    case NEBULA_CATEGORY_DRAW_PLAYER:
        return kRtItemSetCharacter;
    case NEBULA_CATEGORY_PLANET:
    case NEBULA_CATEGORY_PLANET_LOW:
    case NEBULA_CATEGORY_INDIRECT_PLANET:
        return kRtItemSetPlanet;
    default:
        return 0u;
    }
}

// The player's body and what he wears (the landing cue's caster; the summary's count of his draws).
constexpr bool item_is_player(const NebulaFrameItem& item) noexcept {
    const std::uint32_t category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
    return category == NEBULA_CATEGORY_DRAW_PLAYER || category == NEBULA_CATEGORY_PLAYER || category == NEBULA_CATEGORY_PLAYER_PARTS ||
           category == NEBULA_CATEGORY_PLAYER_DECORATION;
}

// What a ray reads of a draw's maps where it meets it: the slot among the renderer's textures of the map its first
// stage shows as its colour (kRtNoMap: none known), and for an alpha-tested draw that it is a cutout and the least
// alpha that is there; the slot of its painted reflection's map (what a reflection that meets nothing shows,
// rt_reflect.hlsl).
struct DrawMap {
    std::uint32_t map = kRtNoMap;
    float from = 0.5f;
    bool cutout = false;
    bool holed = false;  // its program leaves pixels out by their alpha (core::FormMap::holed)
    std::uint32_t environment = kRtNoMap;
    std::uint32_t environment_wrap = 0u;  // its map's addressing as the draw samples it: s | t << 2 (TexWrap: 0 clamp, 1 repeat, 2 mirror)
    bool map_target = false;  // its colour map is a target's picture (the frame's copy a crystal's IndTex warps)
    std::uint32_t target_texture = 0u;  // that target's texture id
    // The draw's table entry of each of the material's maps 0-7 (core::FormMap::entries), where its form is known.
    std::uint8_t entries[8]{0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu};
    bool entries_known = false;
};

// Whether one of the mesh's forms (its material's, core::FormMap) is drawn by these programs.
bool rt_mesh_names(const core::Registries& registries, const core::GpuMesh& mesh, const NebulaPipelineDesc& desc) {
    if (mesh.form_maps_count == 0u) {
        return false;
    }
    const core::GpuModel& model = registries.model(mesh.model);
    for (std::uint32_t f = mesh.form_maps_first; f < mesh.form_maps_first + mesh.form_maps_count && f < model.form_maps.size(); ++f) {
        if (model.form_maps[f].vertex == desc.vertex && model.form_maps[f].pixel == desc.pixel) {
            return true;
        }
    }
    return false;
}

// A form's programs as one key of RtWalk::material_forms.
constexpr std::uint64_t rt_form_key(std::uint64_t vertex, std::uint64_t pixel) noexcept {
    return vertex ^ (pixel * 0x9E3779B97F4A7C15ull + (vertex << 6u) + (vertex >> 2u));
}

// A model's resource hash from a draw of its own material (the draw's programs name its mesh's forms): the draw's
// source hash with the material's name undone. A model the game loaded with no resource name draws its materials'
// own name hashes and has none. Sure when a second material gives the same hash: one draw showing another material
// of its model by the same programs gives a different one.
std::uint32_t rt_model_check(const core::GpuModel& model) noexcept {
    return static_cast<std::uint32_t>(model.material_hashes.size()) * 2654435761u ^ (model.material_hashes.empty() ? 0u : model.material_hashes[0]);
}

void rt_learn_resource(const core::Registries& registries, core::RtWalk& rt, const NebulaFrameItem& item, const core::GpuMesh& mesh) {
    if (item.source_hash == 0u || mesh.material == NEBULA_MODEL_NONE) {
        return;
    }
    const core::GpuModel& model = registries.model(mesh.model);
    if (mesh.material >= model.material_hashes.size() || model.material_names[mesh.material].empty() ||
        model.material_hashes[mesh.material] == item.source_hash) {
        return;
    }
    if (rt.model_resource.size() <= mesh.model) {
        rt.model_resource.resize(std::size_t{mesh.model} + 1u);
    }
    core::RtWalk::ModelResource& known = rt.model_resource[mesh.model];
    const std::uint32_t check = rt_model_check(model);
    if (known.model_check != check) {
        known = {};
        known.model_check = check;
    }
    const std::uint32_t hash = core::rt_name_hash_before(item.source_hash, model.material_names[mesh.material]);
    if (known.sure) {
        return;
    }
    if (known.hash == hash && known.from_material != mesh.material) {
        known.sure = true;
    } else if (known.hash != hash) {
        known.hash = hash;
        known.from_material = mesh.material;
    }
}

// The draw names `mesh`'s material by its source hash: the material file's own name hash, or its model's resource hash
// carried on over its name.
bool rt_names_material(const core::Registries& registries, const core::RtWalk& rt, const NebulaFrameItem& item, const core::GpuMesh& mesh) {
    if (item.source_hash == 0u || mesh.material == NEBULA_MODEL_NONE) {
        return false;
    }
    const core::GpuModel& model = registries.model(mesh.model);
    if (mesh.material >= model.material_hashes.size()) {
        return false;
    }
    if (model.material_hashes[mesh.material] == item.source_hash) {
        return true;
    }
    if (mesh.model >= rt.model_resource.size() || model.material_names[mesh.material].empty()) {
        return false;
    }
    const core::RtWalk::ModelResource& known = rt.model_resource[mesh.model];
    return known.sure && known.model_check == rt_model_check(model) &&
           core::rt_name_hash_on(known.hash, model.material_names[mesh.material]) == item.source_hash;
}

// The mesh whose material a draw shows: its own, unless the game drew it with another model's material (the model
// library's copyMaterial and useTexturesOf: Mario's face and hands draw MarioFace.bdl's, LuigiFace.bdl's and MarioHand*.bdl's
// geometry with Mario.bdl's Face0, HandL0 and HandR0 and their maps, the files' own material a flat grey stand-in, and
// Mario.bdl's own Face0 joint hidden). Then the draw's programs name none of its own forms, and the placed mesh whose
// form they name is the material's: its record (class, colour, roughness) and its colour map's entry in the draw's
// table. Programs are known by their hashes, so two materials may share them: each swap is told once with the count of
// placed meshes the programs name and of those whose records differ from the one taken. The one taken is the mesh whose
// material the draw names (item.source_hash: Material.cpp mSourceHash, which copyMaterial keeps; rt_names_material),
// the first by id where none is named.
const core::GpuMesh& rt_material_mesh(const core::Registries& registries, core::RtWalk& rt, const NebulaFrameItem& item,
                                      std::uint32_t mesh_id, const core::GpuMesh& mesh) {
    const NebulaPipelineDesc& desc = registries.pipeline(item.pipeline).desc;
    if (rt_mesh_names(registries, mesh, desc)) {
        rt_learn_resource(registries, rt, item, mesh);
        return mesh;
    }
    if (rt.material_forms_stale || rt.material_forms_meshes != registries.mesh_count()) {
        rt.material_forms.clear();
        registries.for_each_placed_mesh([&](std::uint32_t id, const core::GpuMesh& other) {
            if (!other.look.known || other.form_maps_count == 0u) {
                return;
            }
            const core::GpuModel& model = registries.model(other.model);
            for (std::uint32_t f = other.form_maps_first; f < other.form_maps_first + other.form_maps_count && f < model.form_maps.size(); ++f) {
                rt.material_forms.emplace(rt_form_key(model.form_maps[f].vertex, model.form_maps[f].pixel), id);
            }
        });
        rt.material_forms_meshes = registries.mesh_count();
        rt.material_forms_stale = false;
    }
    const auto [first, last] = rt.material_forms.equal_range(rt_form_key(desc.vertex, desc.pixel));
    std::uint32_t source = NEBULA_NONE32, lowest = NEBULA_NONE32, named = 0u, differing = 0u;
    const auto holds = [&](std::uint32_t id) {
        return id < registries.mesh_count() && registries.mesh(id).positions != 0u && registries.mesh(id).look.known &&
               rt_mesh_names(registries, registries.mesh(id), desc);
    };
    for (auto at = first; at != last; ++at) {
        if (!holds(at->second)) {
            rt.material_forms_stale = true;  // a mesh retired or its id given again: built afresh at the next swap
        } else if (at->second != mesh_id) {
            ++named;
            lowest = std::min(lowest, at->second);
            if (rt_names_material(registries, rt, item, registries.mesh(at->second))) {
                source = std::min(source, at->second);
            }
        }
    }
    const bool by_name = source != NEBULA_NONE32;
    source = by_name ? source : lowest;
    for (auto at = first; at != last && source != NEBULA_NONE32; ++at) {
        if (at->second != source && at->second != mesh_id && holds(at->second)) {
            const core::RtLook& was = registries.mesh(source).look;
            const core::RtLook& now = registries.mesh(at->second).look;
            differing += now.look != was.look || now.colour != was.colour || now.through != was.through ? 1u : 0u;
        }
    }
    if (source == NEBULA_NONE32) {
        return mesh;
    }
    // Once for each pipeline and mesh, however often it is drawn and whatever other mesh drew the pipeline between.
    if (rt.material_told.insert(core::rt_material_told_key(item.pipeline, mesh_id)).second) {
        std::fprintf(stderr,
                     "[rt] a draw shows another model's material: mesh %u (model %u) takes mesh %u's (model %u; %u meshes named, %u "
                     "differing; %s)\n",
                     mesh_id, mesh.model, source, registries.mesh(source).model, named, differing,
                     by_name ? "the material its draw names" : "the first: the draw names none of them");
    }
    return registries.mesh(source);
}

// Whether its record is a metal's (word 3 bits 8-15). Nothing is seen through one: the frame's copy its program lays on it (the Grand
// Star's gold) is a painted reflection, which the traced one stands for.
bool rt_metal(const core::GpuMesh& mesh) {
    return mesh.surface.record != core::RtRecordUse::kNoRecord && (core::rt_surfaces().record(mesh.surface.record).words[3] >> 8u & 255u) >= 128u;
}

// The draw's form (core::FormMap, by its pipeline's programs) and the texture slot its table holds for the form's
// colour map, as the walk wrote the table for this draw (texture_lists.h walk_list). A target's picture or a table
// without slots (Vulkan without descriptor indexing) gives no map: the draw is met whole and coloured by its record.
// A compare the hit test cannot make (alpha below the cutoff) leaves the draw whole; a greater-than compare takes the
// next float up, as the hit test is >=. `mesh`: the mesh whose material the draw shows (rt_material_mesh).
DrawMap draw_map_of(core::Registries& registries, const NebulaFrameItem& item, const core::GpuMesh& mesh) {
    DrawMap out;
    if (mesh.form_maps_count == 0u) {
        return out;
    }
    const core::GpuModel& model = registries.model(mesh.model);
    const NebulaPipelineDesc& desc = registries.pipeline(item.pipeline).desc;
    for (std::uint32_t f = mesh.form_maps_first; f < mesh.form_maps_first + mesh.form_maps_count && f < model.form_maps.size(); ++f) {
        const core::FormMap& form = model.form_maps[f];
        if (form.vertex != desc.vertex || form.pixel != desc.pixel) {
            continue;
        }
        const core::TextureTable& table = registries.table(item.textures);
        const auto slot = [&](std::uint8_t entry) {
            const std::size_t at = std::size_t{entry} * 2u;
            return entry == 0xFFu || entry >= table.count || at + 1u >= table.list_pairs.size() || (table.list_pairs[at] & core::kTargetMap) != 0u
                       ? kRtNoMap
                       : table.list_pairs[at];
        };
        out.environment = slot(form.environment);
        if (out.environment != kRtNoMap && form.environment < table.list.size()) {
            const NebulaFrameTexture& t = table.list[form.environment];
            out.environment_wrap = (static_cast<std::uint32_t>(t.wrap_s) & 3u) | (static_cast<std::uint32_t>(t.wrap_t) & 3u) << 2u;
        }
        out.map = slot(form.map);
        out.holed = form.holed;
        std::copy(std::begin(form.entries), std::end(form.entries), std::begin(out.entries));
        out.entries_known = true;
        const std::size_t map_at = std::size_t{form.map} * 2u;
        out.map_target = form.map != 0xFFu && form.map < table.count && map_at + 1u < table.list_pairs.size() &&
                         (table.list_pairs[map_at] & core::kTargetMap) != 0u;
        out.target_texture = out.map_target && form.map < table.list.size() ? table.list[form.map].texture : 0u;
        if (out.map != kRtNoMap && (form.alpha == NEBULA_FORM_ALPHA_GREATER || form.alpha == NEBULA_FORM_ALPHA_GEQUAL)) {
            out.cutout = true;
            out.from = form.alpha == NEBULA_FORM_ALPHA_GREATER ? std::nextafter(form.cutoff, 2.0f) : form.cutoff;
        }
        return out;
    }
    return out;
}

// Item words 30 and 31 of a draw that is paint (core::rt_paint_blend): its cover by its colour program as the draw has it (`live`:
// rt_program_live's block, or null), and the picture that program takes its alpha from, the one its head names (rt_measure.rs program:
// the map of its colour, else of its alpha: a landing ring's).
void rt_paint_words(core::Registries& registries, const NebulaFrameItem& item, const core::GpuMesh& material, const DrawMap& draw,
                    const std::uint32_t* live, core::RtPaintBlend blend, bool weighed, std::uint32_t (&words)[core::kRtItemWords]) {
    std::uint32_t cover = 0xFFFFFFFFu, map = pbr::kNoTexture, wrap_s = 0u, wrap_t = 0u;
    const core::RtLook& look = material.look;
    if (weighed && look.program_at != 0u && material.material != NEBULA_MODEL_NONE) {
        const core::GpuModel& model = registries.model(material.model);
        const std::size_t first = look.program_at >= model.programs_from ? (look.program_at - model.programs_from) / 4u : model.programs.size();
        if (first < model.programs.size()) {
            const std::uint32_t* const stages = model.programs.data() + first;
            cover = core::rt_paint_cover(stages, model.programs.size() - first, look.environment, live);
            const std::uint32_t slot = stages[0] >> 8u & 255u;
            const std::uint32_t entry = draw.entries_known && slot < 8u ? draw.entries[slot] : 0xFFu;
            const core::TextureTable& table = registries.table(item.textures);
            const std::size_t at = std::size_t{entry} * 2u;
            if (entry < table.count && entry < table.list.size() && at + 1u < table.list_pairs.size() && (table.list_pairs[at] & core::kTargetMap) == 0u) {
                map = table.list_pairs[at];
                wrap_s = table.list[entry].wrap_s;
                wrap_t = table.list[entry].wrap_t;
            }
        }
    }
    words[core::kRtItemPaintCoverWord] = cover;
    words[core::kRtItemPaintWord] = core::rt_paint_word(blend, map, wrap_s, wrap_t);
}

// Why draw_map_of found no painted reflection's map for a draw whose look names one (`environment`, the material's
// slot), for the census: not placed, no form of the mesh names a map, none is the draw's programs, or the entry the
// form gives and how the draw's table holds it.
std::string rt_environment_missing_why(core::Registries& registries, const NebulaFrameItem& item, const core::GpuMesh& mesh,
                                       bool placed) {
    if (!placed) {
        return "not placed";
    }
    if (mesh.form_maps_count == 0u) {
        return "no form names a map";
    }
    const core::GpuModel& model = registries.model(mesh.model);
    const NebulaPipelineDesc& desc = registries.pipeline(item.pipeline).desc;
    for (std::uint32_t f = mesh.form_maps_first; f < mesh.form_maps_first + mesh.form_maps_count && f < model.form_maps.size(); ++f) {
        const core::FormMap& form = model.form_maps[f];
        if (form.vertex != desc.vertex || form.pixel != desc.pixel) {
            continue;
        }
        const core::TextureTable& table = registries.table(item.textures);
        const std::string entry = std::to_string(form.environment);
        if (form.environment == 0xFFu) {
            return "its form reads it at no entry (its colour at " + std::to_string(form.map) + ")";
        }
        if (form.environment >= table.count || std::size_t{form.environment} * 2u + 1u >= table.list_pairs.size()) {
            return "entry " + entry + " past the draw's " + std::to_string(table.count);
        }
        return "entry " + entry + ((table.list_pairs[std::size_t{form.environment} * 2u] & core::kTargetMap) != 0u ? " a target" : "");
    }
    return "none of " + std::to_string(mesh.form_maps_count) + " forms is the draw's programs";
}

// A draw's fog block (rt_fog; rt_common.hlsli rt_fog_of): its start, end, near and far (floats), its colour a byte a
// channel with its type in bits 24-31, three spare.
constexpr std::uint32_t kRtFogWords = 8u;
constexpr std::uint32_t kRtMapIndex = (1u << 20u) - 1u;
// The bias of a warped draw's map whose sampler reads its first level only (its level filter 0, or its levels' most
// 0): any footprint's level less 15, which the tracer's reads floor at the first (rt_common.hlsli rt_map_bias).
// Reverse's and Honeyhive's falls read their warp map and their Fall map so: at the footprint's level the warp map's
// noise was filtered flat, its offsets one, and the fall's streaks ran straight and fine where the game's are scattered
// into broad blotches. A warped coordinate has no footprint of the mesh's to read a level by.
constexpr float kRtFirstLevelBias = -15.0f;
// The level bias the tracer reads map `texture` of the draw's table at, on the footprint of its ray cone over the
// cook's levels (texture.rs add_generated_levels: an image of one level has its lower ones made in linear light, a
// Kaiser filter): the material's own LOD bias, none under 0 (material_block.h game_lod_bias: the console's sharpening for
// its 480 lines), and for levels drawn by hand `lines` (the frame's lines over the game's), as the raster's sampler adds
// them (make_sampler_key). A bias under 0 picks a finer level than the footprint holds, and a sampler that reads the first
// level only kept every distance at the first: both alias as the camera moves (Good Egg's rock and grass shimmered, E2E
// P1-7). kRtFirstLevelBias for a `warped` draw's map that reads its first level only; 0 where the table does not list it
// (rt_common.hlsli rt_map_bias, item word 27).
float rt_map_bias(core::Registries& registries, const NebulaFrameItem& item, std::uint32_t texture, float lines, bool warped) {
    if (texture == kRtNoMap) {
        return 0.0f;
    }
    const core::TextureTable& table = registries.table(item.textures);
    for (std::uint32_t n = 0; n < table.count && n < table.list.size() && std::size_t{n} * 2u + 1u < table.list_pairs.size(); ++n) {
        if (table.list_pairs[std::size_t{n} * 2u] != texture) {
            continue;
        }
        const bool first_only = table.list[n].mip_filter == 0u || (std::isfinite(table.list[n].max_lod) && table.list[n].max_lod <= 0.0f);
        if (first_only) {
            return warped ? kRtFirstLevelBias : 0.0f;
        }
        float bias = core::game_lod_bias(std::isfinite(table.list[n].lod_bias) ? table.list[n].lod_bias : 0.0f, true, false);
        if (table.list_pairs[std::size_t{n} * 2u + 1u] >> gpu::kTableBiasShift == static_cast<std::uint32_t>(SamplerFrameBias::lines)) {
            bias += std::isfinite(lines) ? lines : 0.0f;
        }
        return std::clamp(bias, 0.0f, 15.0f);
    }
    return 0.0f;
}

// A draw's surface record (rt_records.h): its material's, with its maps where the draw's table has them (its form's
// entry for each of the material's maps) and its colour as the game has it at this draw. Nothing: the pak has none for
// it, or the draw does not bind the map of its colour or of its light (a material table's, drawn by other programs).
// `made`: the heap slot of the record's finished picture (rt_pictures.h), kNoTexture where it is not to be read: the
// draw then takes the record as it was before the picture.
std::optional<pbr::SurfaceRecord> rt_record_of(core::Registries& registries, const NebulaFrameItem& item, const core::GpuMesh& material,
                                               const DrawMap& draw, const std::uint32_t* live, std::uint32_t made) {
    const core::RtRecordUse& use = material.made.picture != 0u && made == pbr::kNoTexture ? material.made.plain : material.surface;
    if (use.record == core::RtRecordUse::kNoRecord) {
        return std::nullopt;
    }
    const core::TextureTable& table = registries.table(item.textures);
    std::uint32_t maps[5];
    for (int k = 0; k < 5; ++k) {
        maps[k] = pbr::kNoTexture;
        if (use.maps[k] == core::RtRecordUse::kNoMap) {
            continue;
        }
        if (use.maps[k] == core::kRtMadeMap) {
            maps[k] = made;
            continue;
        }
        const std::uint32_t entry = draw.entries_known && use.maps[k] < 8u ? draw.entries[use.maps[k]] : 0xFFu;
        const std::size_t at = std::size_t{entry} * 2u;
        if (entry != 0xFFu && entry < table.count && at + 1u < table.list_pairs.size() && (table.list_pairs[at] & core::kTargetMap) == 0u) {
            maps[k] = table.list_pairs[at] & pbr::kNoTexture;
        }
        if (maps[k] == pbr::kNoTexture && (k == 0 || k == 3)) {
            return std::nullopt;
        }
    }
    pbr::SurfaceRecord record = core::rt_surfaces().record(use.record);
    const core::RtLook& look = material.look;
    if ((live != nullptr || look.pipe) && look.program_at != 0u && material.material != NEBULA_MODEL_NONE) {
        const core::GpuModel& model = registries.model(material.model);
        const std::size_t first = look.program_at >= model.programs_from ? (look.program_at - model.programs_from) / 4u : model.programs.size();
        if (first < model.programs.size() && look.pipe) {
            return core::rt_pipe_record(record, model.programs.data() + first, model.programs.size() - first, live);
        }
        if (first < model.programs.size()) {
            record = core::rt_record_program(record, model.programs.data() + first, model.programs.size() - first, look.environment, live);
        }
    }
    return pbr::with_maps(record, maps);
}


}  // namespace

// What the picture takes from the frame list (rt_game_set_picture_takes): with the tracer drawing, the footprints' decals
// (rt_surface.hlsl) and the occlusion (its sky and bounce light); without it, the occlusion where the enhanced look's
// screen pass runs (begin_walk_frame's ambient_occlusion_, the same test).
std::uint32_t RenderCore::picture_takes(bool tracing) const {
    if (tracing) {
        return NEBULA_PICTURE_TAKES_DECALS | galaxy::kPictureTakesOcclusion;
    }
    const RenderConfig render = get_render_config();
    return render.ambient_occlusion && !rt::rt_active() && renderer_.ambient_occlusion_ready() ? galaxy::kPictureTakesOcclusion : 0u;
}

// The flag is read at the start of every render chunk: a change in config.ini, or the device gone and come back, starts or
// stops the tracer here, between frames.
void RenderCore::rt_follow_setting() {
    const auto chunk_from = std::chrono::steady_clock::now();
    rt_chunk_interval_ms_ = std::chrono::duration<double, std::milli>(chunk_from - rt_chunk_from_).count();
    rt_chunk_from_ = chunk_from;
    // The game told, as each chunk starts, whether the tracer draws (rt_game_bridge.h): its draw code leaves out what the
    // tracer shows itself (the ocean sphere's inner wall, Mario's drawn shadow). Untold, the game drew the water ball's
    // inner wall under the trace, and the traced surface met it just under the water: Bonefin's ball a milky shell with
    // Kingfin and the sunken ship gone, where the game shows them through the water.
    // And what the picture takes from the list (P0-5, picture_takes): the tracer puts the footprints' decals on its
    // surfaces (rt_surface.hlsl); a picture without it gets the game's own quads. The occlusion too (P0-4). The screen effects' record no picture takes:
    // the game draws its own effects.
    const auto tell_game = [this] {
        const bool tracing = rt_ != nullptr && rt_ready_ && rt::rt_active();
        galaxy::rt_game_set_tracing(tracing);
        galaxy::rt_game_set_picture_takes(picture_takes(tracing));
    };
    struct TellAtEnd {
        const decltype(tell_game)& tell;
        ~TellAtEnd() { tell(); }
    } tell_at_end{tell_game};
    // rt-toggle: off and on again every kRtToggleFrames frames while the setting is on. rt-from-zero: off until the test
    // harness's frame 0.
    const bool asked = get_render_config().ray_tracing_enabled &&
                        !(::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseFromZero) && ::galaxy::extensions::holds_menus()) &&
                        !(::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseToggle) && frame_index_ / ::galaxy::kRtToggleFrames % 2u == 1u);
    rt::set_rt_wanted(asked);
    // Off, on a first start: its pipelines are made behind the preparing screen all the same, for the driver's cache alone, and let
    // go with the screen. A run of fixed steps has no such screen.
    // Where no denoiser is there (the built-in one's plug-in not downloaded, and no outside one chosen that runs), nothing is traced: no picture is shown as its rays
    // leave it, and the raster's is whole.
    const bool cleaned = asked && (renderer_.rt_denoiser_ahead() || rt::nrd_library() != nullptr);
    if (asked && !cleaned && !std::exchange(rt_no_denoiser_told_, true)) {
        std::fprintf(stderr, "[rt] ray tracing waits for a denoiser: the built-in one is not installed, and no other is chosen that runs here\n");
    }
    rt_no_denoiser_told_ = rt_no_denoiser_told_ && asked && !cleaned;
    const bool ahead = !asked && !start_prepared_.load(std::memory_order_acquire) && pipelines_.cold() &&
                       (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) == 0u;
    rt::set_rt_ahead(ahead);
    const bool wanted = cleaned || ahead;
    if (rt_ != nullptr) {
        if (ahead && !rt_->gave_up()) {
            return;
        }
        if (asked) {
            rt_ready_told();
        }
        if (!wanted || rt_->gave_up()) {
            // A start still waiting is let go here as well: the pass the driver compiles is not waited for (in play it held
            // the picture for the rest of the compile, 28 s measured), and a later start takes the passes up where they are
            // (RtMaking::let_go, Backend::stop).
            std::fprintf(stderr, "[rt] ray tracing is off%s%s\n", asked && !cleaned ? ": no denoiser" : wanted ? " until the setting is turned on again (the tracer gave up)" : "",
                         rt_ready_ ? "" : " (it had not drawn yet)");
            renderer_.rt_wait_idle();  // nothing the GPU still reads goes before it has finished
            rt_stop();
            rt_gave_up_ = wanted;
            rt_waiting_told_ = 0u;
            rt::note_rt_readiness({});
            return;
        }
        rt::note_rt_readiness({true, rt_ready_, rt_ready_ ? 0u : rt_waiting_told_,
                               rt_ready_ ? 0u : g_rt_pipelines_making.load(std::memory_order_acquire) + pipelines_.vis_needed()});
        return;
    }
    if (!wanted) {
        rt_gave_up_ = false;
        rt_refusal_told_ = false;
        rt::note_rt_readiness({});
        return;
    }
    if (rt_gave_up_) {
        return;
    }
    if (!rt_capable(rt_caps())) {
        if (asked && !rt_refusal_told_) {
            rt_refusal_told_ = true;
            (void)rt::rt_start_allowed("renderer");  // logs why, once
        }
        return;
    }
    rt_start();
}

void RenderCore::rt_start() {
    rt_ = new core::RtWalk;
    if (!rt_->start(renderer_.device(), renderer_.rt_texture_layout())) {
        delete rt_;
        rt_ = nullptr;
        rt_gave_up_ = true;
        std::fprintf(stderr, "[rt] the device did not start the tracer: ray tracing is off\n");
        return;
    }
    // The renderer's async compute queue where the back end takes one (Vulkan: a second queue of the graphics family).
    std::uint32_t async_family = 0u;
    if (void* const async_queue = renderer_.rt_async_queue(async_family); async_queue != nullptr) {
        rt_->backend().use_async_queue(async_queue, async_family);
    }
    // Meshes placed before it started want their structures too, in the form the config draws: the first frame starts the
    // tracer (rt_follow_setting) before it reads the setting into curved_refine_ (begin_walk_frame), so by the member every
    // mesh placed at boot was wanted plain and wanted again curved a frame later (RTAAA-044; rt_geometry.cpp keeps the last).
    curved_refine_ = get_render_config().curved_surfaces;
    rt_curved_ = curved_refine_;
    rt_->micromap_pack_key = texture_store_.texture_pack_replace_key();
    // A tracer started anew holds no history: its first picture is a shot's first to it (F5, core/temporal_continuity.h).
    continuity_.forget_rt();
    registries_.for_each_placed_mesh([this](std::uint32_t id, const core::GpuMesh& mesh) { rt_want(id, mesh); });
    // Its pipelines are made on threads of their own while the raster draws (a cold driver cache held the game 19 to 21 s
    // here); a test's start waits for them, so its pictures are traced from the scene's first frame. It waits in this
    // chunk's walk once the raster's pipelines are queued (rt_hold_for_start), not here: the two sets are then made side by
    // side. Waiting here left the raster's 30 workers idle while the tracer's passes compiled; on a cold driver cache that
    // was 57 s of passes and then the start's whole raster set, and an FSR 3 test's boot passed the harness's 120 s hang
    // limit at frame 9 (RTQA-046).
    // A run of fixed steps alone holds (its frames are its clock: a picture at a frame must be the same every run). A run
    // in real time does not: the scene's load waits for the tracer's passes (RenderCore::pipeline_progress counts them
    // with the forms left for a load), so its play's first frame is traced, and the frames go on meanwhile. Held in real
    // time, a cold Vulkan cache held rt-arrival's start 14.1 s at frame 9, read as NEB-N05 (TO-PEER 33).
    rt_ready_ = false;
    rt_hold_start_ = ::galaxy::launch_args().started_hidden && (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u;
    if (!rt::rt_wanted()) {
        std::fprintf(stderr, "[rt] a first start with ray tracing off: its pipelines are made too, for the driver's cache\n");
        return;
    }
    rt_ready_told();
    if (!rt_ready_) {
        std::fprintf(stderr, "[rt] the tracer's pipelines are being made: the raster draws until they are\n");
    }
}

// A hidden start's wait (rt_start), in the chunk the tracer started in, after its walk queued the raster's pipelines: the
// game is told as soon as the tracer runs, as rt_follow_setting tells it, before any list of this chunk is walked. Until
// then it was told the tracer does not draw, as a start that waited in rt_follow_setting told it until its wait ended.
void RenderCore::rt_hold_for_start() {
    if (!rt_hold_start_) {
        return;
    }
    rt_hold_start_ = false;
    if (rt_ == nullptr) {
        return;
    }
    // Published while it lasts (rt_stage.h rt_start_hold_active), so the host's watchdog takes the gap for this wait, and
    // its length logged: a cold Vulkan cache held vk-warm-q1's start 12.5 s, past the watchdog's 10, and read as a hang.
    // Bounded: it moves while passes are made (rt_pipelines_made, the watchdog's evidence) and ends once none has been
    // for kRtStartStillMost, a compile that froze; the game then goes on and the tracer starts when its passes are.
    const auto held_from = std::chrono::steady_clock::now();
    rt::note_rt_start_hold(true);
    const bool made = rt_->wait_ready();
    rt::note_rt_start_hold(false);
    const double held = std::chrono::duration<double>(std::chrono::steady_clock::now() - held_from).count();
    if (made) {
        std::fprintf(stderr, "[rt] the hidden start waited %.1f s for the tracer's pipelines (%u made)\n", held,
                     static_cast<unsigned>(rt::rt_pipelines_made()));
    } else {
        std::fprintf(stderr, "[rt] the hidden start gave up its wait after %.1f s: no pipeline made for %lld s (%u made); the game goes "
                     "on, the tracer once its passes are\n",
                     held, static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(kRtStartStillMost).count()),
                     static_cast<unsigned>(rt::rt_pipelines_made()));
    }
    rt_ready_told();
    galaxy::rt_game_set_tracing(rt_ready_ && rt::rt_active());
    galaxy::rt_game_set_picture_takes(picture_takes(rt_ready_ && rt::rt_active()));
}

// The tracer's start told once its pipelines are all made (RtWalk::ready): it runs from this frame.
// The readiness of a start: ray tracing asked for, the raster's complete look shown until the tracer's passes are made
// and the raster's visibility forms queued for it are too; then the tracer draws from one frame's start, never a frame
// with some of it. The log and rt_readiness say what is waited for.
void RenderCore::rt_ready_told() {
    if (rt_ready_ || rt_ == nullptr) {
        return;
    }
    // The raster's visibility forms first: not yet on (a start comes before the chunk's follow_vis_forms), or not all made. The
    // back end is not polled meanwhile: its poll marks it started (rt_active), and from then the renderer draws the visibility
    // pass, whose draws would miss them (rtp-fix-plain, 12-18). In a run of fixed steps each draw waits for its own.
    const bool fixed_steps = (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u;
    const bool forms = !renderer_.draws_vis() || (pipelines_.vis_forms() && (fixed_steps || pipelines_.vis_needed() == 0u));
    // Begun in play, it warms before it draws (rt_warming.h): said before the back end is first polled. A run of fixed steps
    // does not (its pictures are by the frame), nor a start out of play, whose first traced frame is a load's.
    if (rt_->warming().state() == core::RtWarming::State::Off) {
        rt::set_rt_warming(!fixed_steps && core::gPresentGate.in_play());
    }
    if (forms && rt_->ready()) {
        if (rt::rt_warming()) {
            const core::RtWarming& warming = rt_->warming();
            if (warming.state() == core::RtWarming::State::Off) {
                rt_->begin_warming();
                rt_waiting_told_ = 0u;
                std::fprintf(stderr, "[rt] the tracer's passes are made: its structures, images and water are made ahead, the raster drawing\n");
                return;
            }
            if (warming.running()) {
                return;
            }
            rt::set_rt_warming(false);
            using Step = core::RtWarmStep;
            static constexpr const char* kSteps[] = {"programs", "images", "denoiser", "water", "structures"};
            std::fprintf(stderr, "[rt] warmed over %u frames: %.1f ms, the longest %.1f, most of it %s (programs %.1f, images %.1f, denoiser %.1f, water %.1f, structures %.1f); "
                         "begun again %u times%s\n",
                         warming.frames(), warming.total_ms(), warming.longest_ms(),
                         kSteps[static_cast<std::size_t>(warming.longest_step())], warming.step_ms(Step::Programs), warming.step_ms(Step::Images),
                         warming.step_ms(Step::Denoiser), warming.step_ms(Step::Water), warming.step_ms(Step::Structures), warming.restarts(),
                         warming.gave_up() ? "; some is left for the first traced frame" : "");
        }
        rt_ready_ = true;
        rt_waiting_told_ = 0u;
        std::fprintf(stderr, "[rt] ray tracing started\n");
        return;
    }
    if (const std::uint32_t waiting = forms ? rt::kRtWaitPasses : rt::kRtWaitForms; waiting != rt_waiting_told_) {
        rt_waiting_told_ = waiting;
        std::fprintf(stderr, "[rt] ray tracing asked for; the raster is shown until %s are made (%u forms, %u passes left)\n",
                     forms ? "the tracer's passes" : "the raster's visibility forms", pipelines_.vis_needed(),
                     g_rt_pipelines_making.load(std::memory_order_acquire));
    }
}

// The parts the player's settings ask for (rt_walk.h rt_parts_of_request), one word for both of the walk's entry
// points. A request no menu can make (a preset past Ultra, a level past 4: a hand-edited file) traces nothing and says
// so once, rather than taking a preset in silence.
std::uint32_t RenderCore::rt_requested_parts() {
    const RenderConfig& config = get_render_config();
    const core::RtPartsRequest request =
        core::rt_parts_of_request(config.ray_tracing_custom, config.ray_tracing_quality, config.ray_tracing_levels);
    if (!request.valid && !rt_request_refusal_told_) {
        rt_request_refusal_told_ = true;
        std::fprintf(stderr, "[rt] the settings ask for %s %u, which no menu offers: no part is traced until they change\n",
                     config.ray_tracing_custom ? "a part's level past ultra, level" : "preset", config.ray_tracing_custom
                         ? *std::max_element(std::begin(config.ray_tracing_levels), std::end(config.ray_tracing_levels))
                         : config.ray_tracing_quality);
    }
    rt_request_refusal_told_ = rt_request_refusal_told_ && !request.valid;
    return request.parts;
}

void RenderCore::rt_stop(bool device_lost) noexcept {
    rt::set_rt_warming(false);
    rt_hold_start_ = false;
    if (rt_ != nullptr) {
        rt_->stop();
        delete rt_;
        rt_ = nullptr;
    }
    if (device_lost) {
        rt::rt_release_left();
    }
}

// A mesh is traced through a structure built once from its vertices as they lie. A mesh whose vertices carry matrices of
// their own (skinned) is posed each frame it is drawn instead (rt_scene_items, core/rt_walk.h RtSkinIn); a site's
// vertices (one stream with its own stride) need a step of their own and are not traced yet.
// The pose pass's inputs of a skinned draw (core::RtSkinIn mesh, attributes, joints_at): its block's joints in the eye's
// space, as the compose pass makes its rows from them (calc mode 0: the camera's view by each joint; 1: each joint as it
// is; 2: the camera's view by the base by each joint), each at the walk's moment (in-between pictures included, A1.1) and
// kept at float joints_at of RtWalk::frame_pose_tables. A block
// centred on each picture's camera (a sky), one of no joints, or one whose camera the walk did not see keeps its draw
// matrices (rt_skin.hlsl).
namespace {

// Whether draw `item` is a part of a mod's Mii head the tracer takes as a mesh of its scene (`shader` its program's): a
// standing mesh placed in the world by its draw's one row. A part drawn by its picture needs that picture: the face's, or
// the finished one its head made (the second map).
bool rt_mii_draw(core::Registries& registries, const NebulaFrameList& list, const NebulaFrameItem& item, std::uint32_t shader) {
    if (shader != NEBULA_SHADER_MII_FACE || item.part < NEBULA_PART_MOD_MII || (item.flags & (NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES)) != 0u ||
        item.mesh >= registries.mesh_count() || registries.mesh(item.mesh).standing_positions == 0u || item.block >= list.block_count ||
        list.blocks == nullptr || list.blocks[item.block].calc_mode != 0u || item.constants >= list.constants_count || list.constants == nullptr) {
        return false;
    }
    const NebulaFrameConstants& constants = list.constants[item.constants];
    const core::RtMiiPart part = core::rt_mii_part(constants.rows, constants.vertex_rows + constants.pixel_rows);
    const std::uint32_t maps = item.textures != 0u ? registries.table(item.textures).count : 0u;
    return part.known && (!part.cut() || maps > (part.finished() ? 1u : 0u));
}

// The visibility buffer's name of frame list item `list_item`: the tracer's item `id` from 1 (what its draw writes as its
// item, vis_buffer.hlsl g_vis_item), and, for a water or glass draw of the clear layer, its slot (g_vis_water_slot). A
// frame with more such items than the slots hold leaves the rest unnamed in the first interface (counted).
void rt_vis_name(core::RtWalk& rt, std::uint32_t list_item, std::uint32_t id, bool clear) {
    if (list_item < rt.frame_vis_items.size()) {
        rt.frame_vis_items[list_item] = id + 1u;
    }
    std::uint32_t slot = 0u;
    if (clear) {
        (void)rt.frame_water_slots.add(id, slot);
    }
}

void rt_pose_joints(const NebulaFrameList& list, const NebulaFrameItem& item, std::uint32_t mesh_id, const core::GpuMesh& mesh,
                    const std::vector<Affine34>& cameras, const core::ListData& now, const core::ListData* before, bool moving,
                    float t, core::RtWalk& rt, core::RtSkinIn& skin) {
    if (item.block >= list.block_count || list.blocks == nullptr) {
        return;
    }
    const NebulaFrameBlock& block = list.blocks[item.block];
    // The joints at the walk's moment (A1.1, core::rt_pose_joints_at): the compose pass's for the raster draw.
    std::vector<float>& tables = rt.frame_pose_tables;
    const auto joints_at = static_cast<std::uint32_t>(tables.size());
    if (!core::rt_pose_joints_at(block, item.block, now, before, moving, cameras, t, tables)) {
        return;
    }
    skin.joints_at = joints_at;
    skin.joint_count = block.joint_count;
    skin.mesh = mesh_id;
    skin.attributes = mesh.attributes;
}

}  // namespace

void RenderCore::rt_want(std::uint32_t id, const core::GpuMesh& mesh) {
    if (rt_ == nullptr || (mesh.site_stride != 0u && mesh.standing_positions == 0u) || mesh.matrices != 0u || mesh.positions == 0u || mesh.indices == 0u ||
        mesh.vertex_count == 0u) {
        return;
    }
    const bool curved = rt_curved_ && rt_has_curved(mesh);
    const rt::TriangleInput form = rt_form(mesh, curved);
    rt_->want(id, form);
    rt_want_micromap(*rt_, id, id, curved, form, texture_store_, rt_->micromap_pack_key);
}

void RenderCore::rt_meshes(const core::RegistryOps& ops) {
    if (rt_ == nullptr) {
        return;
    }
    // A freed mesh goes with its model, too: kept, a build still waiting read memory given back and filled with another
    // mesh's data, and after a stage change during the tracer's start the graphics card hung in it (0x887a0006, 12-20).
    registries_.follow_meshes(
        ops,
        [this](std::uint32_t id) {
            rt_->forget(id);
            rt_->forget(kRtPlainForm | id);
        },
        [this](std::uint32_t id, const core::GpuMesh& mesh) { rt_want(id, mesh); });
}

// A frame of the warming, in the raster's: what the first traced frame would be asked for with the settings as they are.
void RenderCore::rt_warm_frame(const Renderer::RtCommands& commands, unsigned width, unsigned height, const std::array<float, 12>& camera) {
    core::RtWarmInput in;
    Affine34 world_from_eye{};
    (void)affine_inverse(camera, world_from_eye);
    in.eye = {world_from_eye[3], world_from_eye[7], world_from_eye[11]};
    in.commands = commands.commands;
    in.descriptors = commands.descriptors;
    in.graphics_queue = commands.queue;
    in.frame_slot = renderer_.frame_slot();
    in.frame_index = frame_index_;
    in.device = device_losses_;
    in.width = width;
    in.height = height;
    in.parts = rt_requested_parts();
    in.guides = renderer_.rt_denoiser_ahead();
#if defined(__APPLE__)
    in.guide_form.roughness_apart = in.guides;  // MetalFX's
#endif
    // The images of the parts this picture needs, as the first traced frame finds them: another set would be laid out anew.
    const NebulaFrameList& list = *walk_.now->list;
    in.air = core::rt_stage_row(core::rt_stage_now()).air > 0.0f || walk_.eye_in_water || walk_.eye_water.known();
    for (std::uint32_t i = 0; i < list.item_count && !in.clear; ++i) {
        const NebulaFrameItem& item = list.items[i];
        in.clear = (item.flags & (kRtItemNotPlaced | NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES)) == 0u && item.mesh < registries_.mesh_count() &&
                   rt_class_clear(registries_.mesh(item.mesh).look.look & 255u);
    }
    in.water = true;
    in.budget_triangles = kRtBuildBudget;
    in.allocate = [this](std::size_t bytes, std::size_t alignment) {
        const UploadRing::Allocation at = renderer_.constant_ring().allocate(bytes, alignment);
        return core::RtUpload{at.cpu, at.gpu};
    };
    const double work_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - rt_chunk_from_).count();
    in.share_ms = core::rt_warm_share(rt_chunk_interval_ms_, work_ms);
    (void)rt_->warm(in);
}

// A frame's first draw, for the queues' spans while a benchmark times the tracer (RtWalk::mark_first_draw).
void RenderCore::rt_mark_first_draw() {
    if constexpr (kRtSubmitsSoFar<Renderer>) {
        if (rt_ != nullptr && rt_ready_ && rt::rt_active() && ::galaxy::bench::tracer_timed()) {
            const Renderer::RtCommands commands = renderer_.rt_commands_begin();
            rt_->mark_first_draw(commands.commands, renderer_.frame_slot(), commands.descriptors, frame_index_);
            renderer_.rt_commands_end();
        }
    }
}

// The frame at the scene's opaque end, where its depth is final: the structures' builds, the scene, the passes, then the
// factor the passes made over the scene's colour. With the tracer started but without what the passes read (see
// RtFrameReport::why) it still builds structures ahead and records no pass.
void RenderCore::rt_scene_end(const NebulaFramePass& pass) {
    const bool warms = rt_ != nullptr && rt::rt_warming() && rt_->warming().running();
    if (rt_ == nullptr || (!rt::rt_active() && !warms) || !scene_phase_ || pass.scene_view == NEBULA_NONE32 || pass.scene_camera == NEBULA_NONE32 ||
        (walk_.now->list->flags & NEBULA_FRAME_SPLIT_VIEWS) != 0u) {
        return;
    }
    const NebulaFrameList& list = *walk_.now->list;
    const NebulaFrameView& view = list.views[pass.scene_view];
    const ScaledViewport viewport = viewport_pixels(view.viewport, renderer_.frame_map());
    if (view.orthographic != 0u || !viewport.valid()) {
        return;
    }
    const SceneView camera = scene_depth_view(walk_view_projections_[pass.scene_view], viewport);
    if (const std::uint64_t packs = texture_store_.texture_pack_replace_key(); packs != rt_->micromap_pack_key) {
        // The packs changed (turned on or off, or their index built again): every cooked micromap goes (their structures
        // built again without them), and each mesh's is decided again, none whose maps a pack replaces.
        rt_->micromap_pack_key = packs;
        rt_->drop_micromaps();
        registries_.for_each_placed_mesh([this](std::uint32_t id, const core::GpuMesh& mesh) { rt_want(id, mesh); });
    }
    if (rt_curved_ != curved_refine_) {
        // Curved surfaces turned on or off: each mesh's structure of the form now drawn.
        rt_curved_ = curved_refine_;
        registries_.for_each_placed_mesh([this](std::uint32_t id, const core::GpuMesh& mesh) { rt_want(id, mesh); });
    }
    if (!warms) {
        rt_sky_capture(pass);
    }
    const Renderer::RtCommands commands = renderer_.rt_commands_begin();
    rt::TextureView depth{};
    unsigned width = 0u, height = 0u;
    if (!renderer_.rt_depth_begin(depth, width, height)) {
        renderer_.rt_commands_end();
        return;
    }
    if (warms) {
        renderer_.rt_depth_end();
        rt_warm_frame(commands, std::max(width, renderer_.frame_extent().width), std::max(height, renderer_.frame_extent().height),
                      walk_cameras_[pass.scene_camera]);
        renderer_.rt_commands_end();
        return;
    }
    rt::TextureView sky{};
    const bool sky_read = rt_sky_drawn_ && renderer_.rt_target_read_begin(kRtSkyPicture, sky);
    bool edge_read = false;  // the clip areas' edge picture read (rt_scene_items)
    std::uint64_t edge_key = 0u;
    core::RtFrameInput in;
    core::RtFrameReport report;
    ao::Constants eye{};
    if (ao::make_constants(camera, width, height, 1u, false, eye)) {
        in.commands = commands.commands;
        in.descriptors = commands.descriptors;
        in.frame_slot = renderer_.frame_slot();
        in.frame_index = frame_index_;
        in.width = width;
        in.height = height;
        in.image_width = renderer_.frame_extent().width;
        in.image_height = renderer_.frame_extent().height;
        in.texture_level = scene_mip_bias_;
        in.depth = depth;
        in.sky = sky_read ? sky : rt::TextureView{};
        in.allocate = [this](std::size_t bytes, std::size_t alignment) {
            const UploadRing::Allocation at = renderer_.constant_ring().allocate(bytes, alignment);
            return core::RtUpload{at.cpu, at.gpu};
        };
        std::memcpy(in.ray, eye.ray, sizeof(in.ray));
        std::memcpy(in.depth_terms, eye.depth, sizeof(in.depth_terms));
        std::memcpy(in.viewport, eye.viewport, sizeof(in.viewport));
        std::memcpy(in.ray_before, rt_->view_before_known ? rt_->ray_before : eye.ray, sizeof(in.ray_before));
        std::memcpy(rt_->ray_before, eye.ray, sizeof(rt_->ray_before));
        const Affine34& view_now = walk_cameras_[pass.scene_camera];
        Affine34 world_from_eye{};
        const bool invertible = affine_inverse(view_now, world_from_eye);
        std::memcpy(in.world_from_eye, world_from_eye.data(), sizeof(in.world_from_eye));
        std::memcpy(in.eye_from_world, view_now.data(), sizeof(in.eye_from_world));
        // The histories hold as many seconds at any frame rate (rt_walk.h rt_history_scale_of): the real time since the
        // tracer's frame before. A run of fixed steps counts its steps: by the clock, a run's pictures changed with the
        // machine's load.
        const bool fixed_steps = (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u;
        const auto clock_now = std::chrono::steady_clock::now();
        // A pause or a hitch: what the histories show may be long gone (rt_frame.hlsli rt_revalidated).
        in.long_gap = !fixed_steps && rt_->frame_clock_known &&
                      std::chrono::duration<float>(clock_now - rt_->frame_clock).count() > core::kRtIntervalLongest;
        if (in.long_gap && ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseLamps)) {
            std::fprintf(stderr, "[rt] lamps frame %llu: a gap of %.1f ms since the tracer's frame before: histories count as revalidated\n",
                         static_cast<unsigned long long>(frame_index_),
                         1000.0f * std::chrono::duration<float>(clock_now - rt_->frame_clock).count());
        }
        if (fixed_steps) {
            rt_->frame_interval = static_cast<float>(1.0 / ::galaxy::kGameStepRate);
        } else if (rt_->frame_clock_known) {
            rt_->frame_interval = core::rt_frame_interval_mean(rt_->frame_interval, std::chrono::duration<float>(clock_now - rt_->frame_clock).count());
        }
        rt_->frame_clock = clock_now;
        rt_->frame_clock_known = true;
        in.history_scale = core::rt_history_scale_of(rt_->frame_interval);
        const core::RtEyeMotion motion = core::rt_eye_motion(view_now, rt_->view_before, rt_->view_before_known);
        std::memcpy(in.eye_from_before, motion.eye_from_before.data(), sizeof(in.eye_from_before));
        std::memcpy(in.before_from_eye, motion.before_from_eye.data(), sizeof(in.before_from_eye));
        rt_->view_before = view_now;
        rt_->view_before_known = invertible;
        // A cut list is drawn once a picture: in real time many pictures of one game frame, all the new shot. The history
        // drops at its first picture only, as the shot starts (F5: core/temporal_continuity.h, walk_scene_begin).
        const bool shot_starts = walk_resets_.rt;
        in.cut = shot_starts || !invertible;
        if (shot_starts && walk_.now->cut) {
            // Where the game's camera cut (the cut stops' frames, tools/rt_verify/capture.py).
            std::fprintf(stderr, "[rt] camera cut at game frame %u\n", static_cast<unsigned>(list.game_frame));
        }
        in.reference = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseReference);
        in.paths = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnosePaths);
        in.paths_held = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnosePathsHeld);
        const rt::Denoiser* const outside = renderer_.rt_denoiser();
        in.guides = outside != nullptr && outside->raw_signals() != 0u;
        in.guide_form = in.guides ? outside->guide_form() : rt::GuideForm{};
        // The denoiser that draws the traced light, named in the log when it changes (a capture says which drew it).
        // A Ray Reconstruction asked for that does not run is named with its reason (never a silent fallback).
        const char* const refusal = in.guides ? nullptr : renderer_.rt_denoiser_refusal();
        const int denoiser_now = in.guides ? 1 : refusal != nullptr ? 2 : 0;
        if (denoiser_now != rt_->denoiser_told) {
            rt_->denoiser_told = denoiser_now;
#if defined(__APPLE__)
            constexpr bool metalfx = true;  // Metal's one outside denoiser (rt_denoiser.h)
#else
            constexpr bool metalfx = false;
#endif
            std::fprintf(stderr, "[rt] denoiser: %s%s%s%s\n",
                         !in.guides ? "the built-in denoiser (NVIDIA NRD)"
                         : metalfx  ? "MetalFX's denoised scaler (the signals raw, five guides, the reactive mask)"
                                    : "DLSS Ray Reconstruction (the signals raw, six guides, the reactive mask as its bias)",
                         refusal == nullptr ? "" : metalfx ? "; MetalFX's denoised scaler was asked for" : "; DLSS Ray Reconstruction was asked for",
                         refusal != nullptr ? ": " : "", refusal != nullptr ? refusal : "");
        }
        in.no_history = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseNoHistory);
        in.budget_triangles = kRtBuildBudget;
        if (list.sky_up_known != 0u) {
            std::memcpy(in.up, list.sky_up, sizeof(list.sky_up));
        }
        in.stage_seconds = core::rt_stage_seconds(walk_.before != nullptr ? walk_.before->list->world_steps : list.world_steps,
                                                  list.world_steps, walk_.time.t);
        // A run of fixed steps: the game's own frames, standing while the world is held.
        const bool water_moved = core::rt_water_moves(fixed_steps, in.reference || in.paths, in.stage_seconds, rt_->water_stage_seconds);
        rt_->water_stage_seconds = in.stage_seconds;
        if (water_moved) {
            rt_->water_seconds = fixed_steps ? static_cast<double>(list.game_frame) / ::galaxy::kGameStepRate
                                             : std::chrono::duration<double>(clock_now.time_since_epoch()).count();
        }
        // Whether the eye is in the water as it is drawn at that time, its swell with it.
        const float raised = walk_.eye_water.known() ? rt_->water().raised({world_from_eye[3], world_from_eye[7], world_from_eye[11]}, rt_->water_seconds) : 0.0f;
        walk_.eye_in_water = core::eye_in_water(walk_.eye_water, walk_.time.t, raised);
        in.under_water = walk_.eye_in_water;
        if (const core::EyeWater& by = walk_.eye_water; by.known()) {
            for (unsigned r = 0; r < 3u; ++r) {
                in.eye_sea[r] = view_now[r * 4u] * by.up[0] + view_now[r * 4u + 1u] * by.up[1] + view_now[r * 4u + 2u] * by.up[2];
            }
            in.eye_sea[3] = by.over - raised;
        }
        rt_->frame_world_steps = list.world_steps;
        const auto items_from = std::chrono::steady_clock::now();
        rt_scene_items(pass, in);
        const auto items_to = std::chrono::steady_clock::now();
        std::erase_if(rt_->frame_target_reads, [this](std::uint64_t key) {
            rt::TextureView view{};
            return !renderer_.rt_target_read_begin(key, view);
        });
        // The clear layer's first interface, now that the frame's clear draws are named (frame_clear_draws).
        rt_water_vis();
        // Matter Splatter's blurred edge picture, as the game drew it this frame, for the glow rt_apply lays.
        if ((in.clip[2] & kRtClipEdge) != 0u) {
            rt::TextureView edge{};
            edge_key = rt_->frame_clip_edge_key;
            edge_read = renderer_.rt_target_read_begin(edge_key, edge);
            if (edge_read) {
                in.edge = edge;
            } else {
                in.clip[2] &= ~kRtClipEdge;
            }
        }
        rt_sun(list, view_now, in);
        rt_->sun_traced = in.sun[0] != 0.0f || in.sun[1] != 0.0f || in.sun[2] != 0.0f;
        if (rt_->frame_cue_on) {
            // The landing cue's line (rt_drops) in the eye's space.
            float feet[3], way[3];
            affine_transform_point(view_now, rt_->frame_cue[0], feet);
            for (unsigned r = 0; r < 3u; ++r) {
                way[r] = view_now[r * 4u] * rt_->frame_cue[1][0] + view_now[r * 4u + 1u] * rt_->frame_cue[1][1] +
                         view_now[r * 4u + 2u] * rt_->frame_cue[1][2];
            }
            const float size = vector_length(way);
            if (size > 1e-6f && std::isfinite(size + feet[0] + feet[1] + feet[2])) {
                for (unsigned r = 0; r < 3u; ++r) {
                    in.cue[0][r] = feet[r];
                    in.cue[1][r] = way[r] / size;
                }
                in.cue[0][3] = rt_->frame_cue[0][3];
                in.cue[1][3] = rt_->frame_cue[1][3];
                in.cue[2][0] = -kRtCueAbove;
                // The menu's PLATFORMING LANDING SHADOW (rt_apply.hlsl landing_cue: off, airborne, classic).
                const unsigned cue_mode = std::min(get_render_config().ray_tracing_landing_shadow, RenderConfig::kRtLandingShadowClassic);
                in.cue[2][1] = static_cast<float>(cue_mode);
                // Airborne: none while the game has him on ground, whatever the ground's shape. By his height over each
                // pixel alone, a small planet's face curving away beside his boots read as a drop: a grey disc under
                // grounded Mario on Boo's Boneyard (RTAAA-039). Classic keeps its disc, as its name says.
                // His own shadow where the traced sun does not reach his ground (a plate's far side from the sun, a
                // room with no key): without it he stood there with none, a figure laid over the picture. By the sun's
                // height over HIS ground, the drop's way being his gravity.
                const float rise = rt_->sun_traced
                                       ? -(in.sun[0] * in.cue[1][0] + in.sun[1] * in.cue[1][1] + in.sun[2] * in.cue[1][2])
                                       : -1.0f;
                in.cue[2][2] = core::rt_player_shadow(rise);
                in.cue[2][3] = rt_->sun_traced ? core::kRtPlayerShadow : 0.0f;  // in a shade not his own
                in.landing_cue = in.cue[2][2] > 0.0f || rt_->sun_traced ||
                                 (cue_mode != RenderConfig::kRtLandingShadowOff &&
                                  !(cue_mode == RenderConfig::kRtLandingShadowAirborne && rt_->frame_on_ground));
            }
        }
        // The stage's water (rt_walk.h RtFrameInput::water, rt_water_scene.h): the world's view, Mario's feet (the ripple
        // grids' centre, the caustics' focus), the traced sun turned into the world, the display's clock, the game's step.
        // In the references too, held while their frame is (rt_water_moves).
        in.water = true;
        in.graphics_queue = commands.queue;
        // The renderers that can send the frame's commands so far in the middle of a frame (Direct3D 12's
        // rt_commands_submit) do so at the water's async wait: the frame's graphics work before the wait then runs beside
        // the async work. One without it sends the frame whole at its end, behind the wait.
        if constexpr (kRtSubmitsSoFar<Renderer>) {
            if (in.water) {
                in.submit_so_far = [this]() -> void* { return rt_submit_so_far(renderer_); };
            }
        }
        if (in.water) {
            rt::RtWaterView& w = in.water_view;
            const core::ViewProjection& projection = walk_view_projections_[pass.scene_view];
            w.world_to_clip = rt::rt_water_clip(projection.matrix, std::span<const float, 12>(view_now));
            w.eye = {world_from_eye[3], world_from_eye[7], world_from_eye[11]};
            w.viewport_height = static_cast<float>(height);
            w.fov_y = projection.fov_y > 0.0f ? projection.fov_y : 1.0f;
            w.near_plane = projection.near_z > 0.0f ? projection.near_z : 10.0f;
            w.water_drawn = rt_->frame_water_drawn;
            w.focus = rt_->frame_cue_on ? water::Vec3{rt_->frame_cue[0][0], rt_->frame_cue[0][1], rt_->frame_cue[0][2]} : w.eye;
            w.time = rt_->water_seconds;
            // Held, no wave comes due: one whose turn fell in a frame of the same time would change the water under a reference.
            w.frame_dt = !water_moved ? 0.0 : rt_->frame_interval > 0.0f ? rt_->frame_interval : 1.0 / 60.0;
            w.game_step = list.game_frame != rt_->water_game_frame && water_moved;
            w.game_step_index = list.game_frame;
            rt_->water_game_frame = list.game_frame;
            // What else moves through the water this step (the game's list: API 184), and the zones the scenario placed
            // (API 185): the falls' table holds only the placed bodies' falls (rt_water_scene.h).
            static_assert(sizeof(NebulaWaterContact) == 8u * sizeof(float) && offsetof(NebulaWaterContact, radius) == 24u);
            w.contacts = rt::rt_take_water_contacts(reinterpret_cast<const float(*)[8]>(list.water_contacts),
                                                    list.water_contacts != nullptr ? list.water_contact_count : 0u, w.game_step);
            w.zones.clear();
            for (std::uint32_t z = 0; list.zones != nullptr && z < std::min(list.zone_count, NEBULA_ZONES_MOST); ++z) {
                w.zones.push_back(water::NfldZonePlaced{list.zones[z].zone_hash, list.zones[z].layers});
            }
            w.zones_stamp = list.zones_stamp;
            w.frame = frame_index_;
            w.fence_value = frame_index_ + 1u;
            // The game's own waves (rt_take_sea_waves): an OceanRing's draw lists its phases, which its surface follows (still
            // water where its draw lists none).
            w.waves = rt::RtSeaWaves{};
            for (std::uint32_t p = 0; p < list.pass_count && list.constants != nullptr; ++p) {
                const NebulaFramePass& draws = list.passes[p];
                if (draws.kind != NEBULA_PASS_DRAW) {
                    continue;
                }
                for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
                    const NebulaFrameItem& item = list.items[i];
                    const std::uint64_t vertex = registries_.pipeline(item.pipeline).desc.vertex;
                    if (!rt_site_water(vertex) || item.constants >= list.constants_count) {
                        continue;
                    }
                    if (rt_site_shader(vertex) != NEBULA_SHADER_OCEAN_RING) {
                        continue;
                    }
                    const NebulaFrameConstants& constants = list.constants[item.constants];
                    (void)rt::rt_take_sea_waves(water::FluidBodyKind::Ring, constants.rows, constants.vertex_rows + constants.pixel_rows, w.waves);
                }
            }
        }
        // The game's lamps this walk read (rt_takes_lamps), as emitters in the eye's space, finished at the stage's
        // white, binned to the picture's tiles and linked to the frame before's.
        // The glowing parts first (each listed in its item's word 14, so each must be in the list: at most
        // kRtGlowLampsMost of them), then the lamp beams' spots (a few, the stage's hero lights), then the game's lamps,
        // a landmark lamp (RtLamp::macro: the Observatory's star core) ahead of every other, then the particle effects'
        // while the list has room. Each kind's room is counted before it is cut, so none is dropped by the order drawn.
        // The stage's white (rt_sun put it with the sky's light): what every lamp and glow is measured against.
        const float white = in.sky_light[3];
        rt_->hot_white = white;
        rt_->frame_lamps.begin();
        rt_->frame_lamps_game = rt_->frame_lamps_glows = rt_->frame_lamps_effects = rt_->frame_lamps_beams = 0u;
        // Past the list's room the game's lamps and the effects' that light the view most are kept, never the first
        // drawn: a heavy stage (a reactor's hundreds of glows and sparks) keeps the lamps beside the player.
        // The star core's landmark lamp by its own glow draw (rt_scene_items): one source, its colour the art's live
        // one and its light rising with the core's size (dim and small with no Grand Star, full with six).
        core::RtLandmarkLight core_drawn;
        core_drawn.stage = core::rt_stage_now();
        core_drawn.step = rt_->frame_world_steps;
        if (rt_->frame_core_found) {
            std::copy_n(rt_->frame_core_colour, 3u, core_drawn.colour);
            std::copy_n(rt_->frame_core_body, 4u, core_drawn.body);
            core_drawn.candela = rt_->frame_core_candela;
            core_drawn.known = true;
        }
        const bool core_lit = core::rt_landmark_light(rt_->frame_lamp_input, core_drawn, rt_->core_light);
        if (core_lit && rt_->core_out == rt_->frame_core_found) {
            rt_->core_out = !rt_->frame_core_found;
            std::fprintf(stderr, "[rt] star core: %s\n", rt_->core_out ? "not drawn, its last light stands" : "drawn");
        }
        if (rt_->frame_core_found) {
            const float told[4] = {rt_->frame_core_colour[0], rt_->frame_core_colour[1], rt_->frame_core_colour[2],
                                   rt_->frame_core_candela};
            bool moved = false;
            for (int c = 0; c < 4; ++c) {
                moved |= std::fabs(told[c] - rt_->core_told[c]) > 0.02f * std::max(std::fabs(rt_->core_told[c]), c < 3 ? 1.0f : 100.0f);
            }
            if (moved) {
                std::copy_n(told, 4u, rt_->core_told);
                std::fprintf(stderr, "[rt] star core: colour %.2f %.2f %.2f, body %.0f units, %.0f cd\n", static_cast<double>(told[0]),
                             static_cast<double>(told[1]), static_cast<double>(told[2]), static_cast<double>(rt_->frame_core_body[3]),
                             static_cast<double>(told[3]));
            }
        }
        const auto score = [&](const core::RtLamp& lamp) {
            return lamp.macro ? kRtLandmarkScore : core::rt_lamp_score(lamp, in.world_from_eye);
        };
        const std::size_t after_glows = core::kRtMostEmitters - std::min(core::kRtMostEmitters, rt_->frame_glow_lamps.size());
        core::rt_keep_strongest(rt_->frame_beam_lamps, after_glows, score);
        const std::size_t after_beams = after_glows - std::min(after_glows, rt_->frame_beam_lamps.size());
        core::rt_keep_strongest(rt_->frame_lamp_input, after_beams, score);
        core::rt_keep_strongest(rt_->frame_effect_lamps, after_beams - std::min(after_beams, rt_->frame_lamp_input.size()), score);
        // rt-no-glow: no glowing part or effect is a lamp (the game's own lamps and beams stay; rt_walk.h kRtNoGlowLight).
        const bool no_glow = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseNoGlow);
        if (no_glow) {
            rt_->frame_glow_lamps.clear();
            rt_->frame_effect_lamps.clear();
        }
        for (core::RtLamp lamp : rt_->frame_glow_lamps) {
            // A glowing part that is switched off lights nothing (its block is the lamp's body, RtLamp::slot).
            const std::vector<std::uint32_t>& numbers = rt_->block_numbers.of;
            const auto body = rt_->frame_dark_parts.empty() ? numbers.end() : std::find(numbers.begin(), numbers.end(), lamp.slot);
            if (body != numbers.end()) {
                lamp.candela *= 1.0f - static_cast<float>(rt_dark_level(rt_->frame_dark_parts, list.blocks[body - numbers.begin()].slot)) / 255.0f;
            }
            rt_->frame_lamps_glows += rt_->frame_lamps.add_lamp(lamp, view_now.data()) ? 1u : 0u;
        }
        for (const core::RtLamp& lamp : rt_->frame_beam_lamps) {
            rt_->frame_lamps_beams += rt_->frame_lamps.add_lamp(lamp, view_now.data()) ? 1u : 0u;
        }
        for (const core::RtLamp& lamp : rt_->frame_lamp_input) {
            rt_->frame_lamps_game += rt_->frame_lamps.add_lamp(lamp, view_now.data()) ? 1u : 0u;
        }
        for (const core::RtLamp& lamp : rt_->frame_effect_lamps) {
            rt_->frame_lamps_effects += rt_->frame_lamps.add_lamp(lamp, view_now.data()) ? 1u : 0u;
        }
        rt_->frame_lamps.finish(white);
        rt_->frame_lamps.bin(width, height, in.ray);
        rt_->frame_lamps.link(!in.cut && !in.no_history);
        rt_->frame_lamps.grid(in.up);
        in.emitters = &rt_->frame_lamps;
        in.items = rt_->frame_items;
        // The signals' measure takes the bins the census of items counts in: one of the two a run.
        in.signals = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseSignals);
        in.signal = (::galaxy::launch_args().rt_diagnostics & ::galaxy::kRtDiagnoseSignal) >> ::galaxy::kRtDiagnoseSignalShift;
        in.signal_stage = (::galaxy::launch_args().rt_diagnostics & ::galaxy::kRtDiagnoseSignalStage) >> ::galaxy::kRtDiagnoseSignalStageShift;
        in.count_items = rt_count_items() && !in.signals;
        in.pass_counts = in.count_items || ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseFrameCounts);
        in.no_glow = no_glow;
        in.far_glow = rt_->frame_far_glow;
        rt_->backend().count_occluders(in.count_items || in.signals);
        in.instances = rt_->frame_instances;
        in.skins = rt_->frame_skins;
        // What the GPU counted the last time this frame slot ran (its commands have finished: the renderer waited for them).
        std::uint32_t counted[rt::kCounters]{};
        const bool counts = rt_->started() && frame_index_ >= kFramesInFlight;
        if (counts) {
            rt_->backend().read_counters(in.frame_slot, counted);
        }
        if (in.signals && counts && frame_index_ % kRtCensusEvery == 0u) {
            std::vector<std::uint32_t> bins(std::size_t{2u} * rt::kOccluderBins);
            rt_->backend().read_occluders(in.frame_slot, bins.data());
            rt_print_signals(frame_index_ - kFramesInFlight, bins.data());  // the slot's last frame's
        }
        // The census of items (--diagnostics rt-items): with the summary and every kRtCensusEvery frames, what the slot's
        // last frame counted, by the names of that frame's items; then this frame's names for the slot. The harness's
        // picture is the census printed before its [snapshot] line (the summaries alone came at frames 21 and 321, the
        // stage's opening flight, where the picture is near frame 2200).
        if (in.count_items) {
            std::vector<std::string>& slot_names = rt_->slot_item_names[in.frame_slot % rt_->slot_item_names.size()];
            if (counts && (frame_index_ >= rt_->next_summary || frame_index_ % kRtCensusEvery == 0u)) {
                std::vector<std::uint32_t> bins(std::size_t{2u} * rt::kOccluderBins);
                rt_->backend().read_occluders(in.frame_slot, bins.data());
                rt_print_items(frame_index_, bins.data(), slot_names, width, height);
                // The last frame's lamps from glowing parts and particle effects, the nearest first: kind, candela, radius,
                // distance from the eye and colour, so a picture's local light reads against the lights the frame had.
                {
                    std::vector<const core::RtLamp*> lamps;
                    for (const core::RtLamp& lamp : rt_->frame_glow_lamps) {
                        lamps.push_back(&lamp);
                    }
                    for (const core::RtLamp& lamp : rt_->frame_effect_lamps) {
                        lamps.push_back(&lamp);
                    }
                    const auto away = [&](const core::RtLamp* lamp) {
                        double d2 = 0.0;
                        for (unsigned r = 0; r < 3u; ++r) {
                            const double d = double{lamp->position[r]} - in.world_from_eye[r][3];
                            d2 += d * d;
                        }
                        return std::sqrt(d2);
                    };
                    std::sort(lamps.begin(), lamps.end(), [&](const core::RtLamp* a, const core::RtLamp* b) { return away(a) < away(b); });
                    std::fprintf(stderr, "[rt]   lamps: %zu glowing parts, %zu particle effects\n", rt_->frame_glow_lamps.size(),
                                 rt_->frame_effect_lamps.size());
                    for (std::size_t k = 0; k < std::min<std::size_t>(lamps.size(), 12u); ++k) {
                        const core::RtLamp& lamp = *lamps[k];
                        // A particle effect's lamp names its effect by rt_effect_hash (its row in rt_effects.tsv).
                        std::fprintf(stderr, "[rt]     lamp kind %u (source %08x): %.0f cd, radius %.0f, %.0f from the eye, colour %.2f %.2f %.2f\n", lamp.kind,
                                     static_cast<unsigned>(lamp.id >> 32u), static_cast<double>(lamp.candela), static_cast<double>(lamp.radius), away(&lamp),
                                     static_cast<double>(lamp.colour[0]), static_cast<double>(lamp.colour[1]),
                                     static_cast<double>(lamp.colour[2]));
                    }
                }
                std::fprintf(stderr, "[rt]   frame light: sun %.3f %.3f %.3f, sky %.3f %.3f %.3f\n",
                             static_cast<double>(in.sun_light[0]), static_cast<double>(in.sun_light[1]),
                             static_cast<double>(in.sun_light[2]), static_cast<double>(in.sky_light[0]),
                             static_cast<double>(in.sky_light[1]), static_cast<double>(in.sky_light[2]));
                std::fprintf(stderr, "[rt]   lens: %zu cores last frame, the nearest at %.0f %.0f %.0f radius %.1f, %u pixels bent or swallowed\n",
                             rt_->frame_lenses.size(), static_cast<double>(rt_->frame_lens_told[0]),
                             static_cast<double>(rt_->frame_lens_told[1]), static_cast<double>(rt_->frame_lens_told[2]),
                             static_cast<double>(rt_->frame_lens_told[3]), counted[39]);
                std::fprintf(stderr, "[rt]   glass shells: %u pixels of clear glass with a program, %u with a coordinate block, %u its map the colour map, %u sampled\n",
                             counted[40], counted[41], counted[42], counted[43]);
                // Every light of each set the raster can sum (a material's channel names them by number): its place (the
                // eye's space where it follows the camera, f; else the world's) and colour, those with any colour.
                for (std::uint32_t s = 0; s < std::min<std::uint32_t>(list.light_set_count, kRtLightSetsMost); ++s) {
                    const NebulaFrameLightSet& set = list.light_sets[s];
                    for (std::uint32_t n = 0; n < set.count && set.first + n < list.light_count; ++n) {
                        const NebulaFrameLight& light = list.lights[set.first + n];
                        // A light of no colour that has an alpha is listed too: a lit alpha channel reads its alpha alone
                        // (the Observatory's floor: light 2, black, by its alpha).
                        if (std::max({light.color[0], light.color[1], light.color[2], light.color[3]}) < 1.0f) {
                            continue;
                        }
                        const std::uint32_t word = set.follow_first + n / 32u;
                        const bool follows = word < list.light_follow_count && (list.light_follow[word] >> (n % 32u) & 1u) != 0u;
                        std::fprintf(stderr, "[rt]   set %u light %u%s: at %.0f %.0f %.0f colour %.0f %.0f %.0f alpha %.0f, toward %.3f %.3f %.3f, angle %.3f %.3f %.3f, distance %.3f %.3f %.3f\n",
                                     s + 1u, n, follows ? " f" : "", static_cast<double>(light.position[0]),
                                     static_cast<double>(light.position[1]), static_cast<double>(light.position[2]),
                                     static_cast<double>(light.color[0]), static_cast<double>(light.color[1]),
                                     static_cast<double>(light.color[2]), static_cast<double>(light.color[3]),
                                     static_cast<double>(light.direction[0]), static_cast<double>(light.direction[1]),
                                     static_cast<double>(light.direction[2]), static_cast<double>(light.angle[0]),
                                     static_cast<double>(light.angle[1]), static_cast<double>(light.angle[2]),
                                     static_cast<double>(light.distance[0]), static_cast<double>(light.distance[1]),
                                     static_cast<double>(light.distance[2]));
                    }
                }
                const std::vector<float>& fills = rt_->frame_set_fills;
                for (std::size_t s = 0; s + kRtSetFloats <= fills.size(); s += kRtSetFloats) {
                    const float* f = fills.data() + s;
                    if (f[3] == 0.0f) {
                        continue;
                    }
                    std::fprintf(stderr, "[rt]   set %zu: fill at %.0f %.0f %.0f colour %.2f %.2f %.2f\n", s / kRtSetFloats + 1u,
                                 static_cast<double>(f[0]), static_cast<double>(f[1]), static_cast<double>(f[2]),
                                 static_cast<double>(f[4]), static_cast<double>(f[5]), static_cast<double>(f[6]));
                }
            }
            slot_names = rt_->frame_item_names;
        }
        // The dome as the bounce rays saw it (rt_shade.hlsli rt_count_dome: counters 44, 45 and 48 to 50), a running
        // mean, started again on a new stage.
        const std::uint32_t stage_now = core::rt_stage_now();
        if (stage_now != rt_->moved_stage) {
            rt_->moved_stage = stage_now;
            rt_->part_rows.clear();
            rt_->moved_parts.clear();
            rt_->item_changes.clear();
        }
        if (stage_now != rt_->dome_stage) {
            rt_->dome_stage = stage_now;
            rt_->dome_mean = 0.0f;
            std::fill_n(rt_->dome_colour, 3u, 0.0f);
        }
        if (counts && counted[45] != 0u) {
            constexpr float kDomeUnit = 65536.0f;  // rt_shade.hlsli kDomeUnit
            const float samples = static_cast<float>(counted[45]);
            const float mean = static_cast<float>(counted[44]) / kDomeUnit / samples;
            rt_->dome_mean = rt_->dome_mean > 0.0f ? rt_->dome_mean + (mean - rt_->dome_mean) * kRtDomeStep : mean;
            for (unsigned c = 0; c < 3u; ++c) {
                const float channel = static_cast<float>(counted[48u + c]) / kDomeUnit / samples;
                rt_->dome_colour[c] = rt_->dome_colour[c] > 0.0f ? rt_->dome_colour[c] + (channel - rt_->dome_colour[c]) * kRtDomeStep : channel;
            }
        }
        // The dome's brightest part (counters 53 to 56, signed, kSunUnit 256 a unit): a running mean of its way in the
        // world, started again on a new stage; held where the dome shows none this frame.
        // The counts read back are kFramesInFlight frames old, and the first frames of a stage still show the last
        // one's sky as it fades: on the first counts after it, Freezeflame and Space Junk took the stage before's
        // brightest part (0.86 0.52 0.00) as their sun. kRtSkySunSettle frames pass before they count.
        constexpr std::uint32_t kRtSkySunSettle = kFramesInFlight + 30u;
        if (stage_now != rt_->sky_sun_stage) {
            rt_->sky_sun_stage = stage_now;
            rt_->sky_sun_weight = 0.0f;
            rt_->sky_sun_wait = kRtSkySunSettle;
            std::fill_n(rt_->sky_sun, 3u, 0.0f);
        }
        const bool sky_sun_settled = rt_->sky_sun_wait == 0u;
        rt_->sky_sun_wait -= rt_->sky_sun_wait != 0u ? 1u : 0u;
        if (counts && sky_sun_settled && counted[56] > 4u * 256u) {
            float way[3]{};
            for (unsigned c = 0; c < 3u; ++c) {
                way[c] = static_cast<float>(static_cast<std::int32_t>(counted[53u + c]));
            }
            const float size = vector_length(way);
            if (size > 1e-3f && std::isfinite(size)) {
                const float step = rt_->sky_sun_weight > 0.0f ? kRtDomeStep : 1.0f;
                for (unsigned c = 0; c < 3u; ++c) {
                    rt_->sky_sun[c] += (way[c] / size - rt_->sky_sun[c]) * step;
                }
                rt_->sky_sun_weight += (static_cast<float>(counted[56]) / 256.0f - rt_->sky_sun_weight) * step;
            }
        }
        in.dome_mean = rt_->dome_mean;
        std::copy_n(rt_->dome_colour, 3u, in.dome_colour);
        // The sun's light and the sky's are the stage's own (rt_sun): the air is its row's, for the light in it
        // (rt_volume.hlsl, rt_scatter.hlsl).
        {
            const core::RtStage& stage_row = core::rt_stage_row(stage_now);
            in.air = stage_row.air;
            std::memcpy(in.air_colour, stage_row.air_colour, sizeof(in.air_colour));
        }
        // Black holes' cores in the eye's space (world_from_eye is a turn and a move: its turn's transpose takes a
        // world offset to the eye), the nearest first.
        {
            std::sort(rt_->frame_lenses.begin(), rt_->frame_lenses.end(), [&](const auto& a, const auto& b) {
                float da = 0.0f, db = 0.0f;
                for (unsigned c = 0; c < 3u; ++c) {
                    da += (a[c] - in.world_from_eye[c][3]) * (a[c] - in.world_from_eye[c][3]);
                    db += (b[c] - in.world_from_eye[c][3]) * (b[c] - in.world_from_eye[c][3]);
                }
                return da < db;
            });
            static_assert(kRtLensesMost == std::extent_v<decltype(in.lens)>);
            for (std::size_t n = 0; n < rt_->frame_lenses.size() && n < kRtLensesMost; ++n) {
                const std::array<float, 4>& hole = rt_->frame_lenses[n];
                for (unsigned r = 0; r < 3u; ++r) {
                    float in_eye = 0.0f;
                    for (unsigned c = 0; c < 3u; ++c) {
                        in_eye += in.world_from_eye[c][r] * (hole[c] - in.world_from_eye[c][3]);
                    }
                    in.lens[n][r] = in_eye;
                }
                in.lens[n][3] = hole[3];
            }
            std::copy_n(in.lens[0], 4u, rt_->frame_lens_told);
        }
        // The radiance cache's world: from an anchor near the camera, so its floats stay small; the cache is keyed by
        // the stage and the anchor (a new key clears it).
        {
            const double eye_world[3] = {in.world_from_eye[0][3], in.world_from_eye[1][3], in.world_from_eye[2][3]};
            bool far_ = !rt_->sharc_anchored;
            for (unsigned c = 0; c < 3u; ++c) {
                far_ = far_ || std::abs(eye_world[c] - rt_->sharc_anchor[c]) > kRtSharcAnchorStep;
            }
            if (far_ && std::isfinite(eye_world[0] + eye_world[1] + eye_world[2])) {
                for (unsigned c = 0; c < 3u; ++c) {
                    rt_->sharc_anchor[c] = std::round(eye_world[c] / kRtSharcAnchorStep) * kRtSharcAnchorStep;
                }
                rt_->sharc_anchored = true;
            }
            std::uint32_t key = stage_now * 0x9E3779B1u;
            for (unsigned c = 0; c < 3u; ++c) {
                in.world_from_eye[c][3] = static_cast<float>(eye_world[c] - rt_->sharc_anchor[c]);
                in.sharc_anchor[c] = in.world_from_eye[c][3];
                const auto cell = static_cast<std::int32_t>(std::lround(rt_->sharc_anchor[c] / kRtSharcAnchorStep));
                key = (key ^ static_cast<std::uint32_t>(cell)) * 0x85EBCA77u + 0xC2B2AE3Du;
            }
            in.sharc_anchor[3] = kRtSharcNearCell;
            for (unsigned c = 0; c < 3u; ++c) {
                in.wave_origin[c] = static_cast<float>(rt_->sharc_anchor[c]);  // the waves' world (rt_wave_world)
            }
            in.sharc_key = key;
            // The eye from that same world, the inverse of the anchored world_from_eye: a skinned draw is posed into
            // the anchored world (the skin pass's root) and placed back by this, so the two must name one world (with
            // the absolute view the body stood off by the anchor, where no camera ray met it).
            for (unsigned r = 0; r < 3u; ++r) {
                in.eye_from_world[r][3] = -(in.eye_from_world[r][0] * in.world_from_eye[0][3] +
                                            in.eye_from_world[r][1] * in.world_from_eye[1][3] +
                                            in.eye_from_world[r][2] * in.world_from_eye[2][3]);
            }
        }
        in.view = rt_view();
        {
            in.parts = rt_requested_parts();
            // rt-toggle: each spell the tracer is on takes the next of the presets and the parts set apart (sun, lamps,
            // GI, reflections, water and glass, the air: off 0 to Ultra 4), so a run starts, stops and resizes every
            // part's images and caches as a player's menu would, under the validation layers.
            if (::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseToggle)) {
                static constexpr unsigned kMixes[][core::kRtPartCount] = {
                    {3u, 3u, 3u, 3u, 3u, 3u}, {3u, 3u, 0u, 3u, 3u, 3u}, {3u, 0u, 0u, 0u, 0u, 0u}, {0u, 3u, 0u, 0u, 0u, 0u},
                    {3u, 3u, 3u, 0u, 3u, 3u}, {3u, 3u, 3u, 3u, 3u, 0u}, {0u, 0u, 0u, 0u, 0u, 3u}, {4u, 4u, 4u, 4u, 4u, 4u},
                    {1u, 1u, 1u, 1u, 1u, 1u}, {2u, 2u, 2u, 2u, 2u, 2u}, {0u, 0u, 4u, 4u, 0u, 0u}, {4u, 0u, 0u, 0u, 4u, 0u},
                };
                const std::uint64_t spell = frame_index_ / ::galaxy::kRtToggleFrames / 2u;
                const unsigned(&mix)[core::kRtPartCount] = kMixes[spell % std::size(kMixes)];
                in.parts = core::rt_parts_of_levels(mix);
                if (spell != rt_->toggle_spell_told) {
                    rt_->toggle_spell_told = spell;
                    std::fprintf(stderr, "[rt] rt-toggle: spell %llu, parts sun %u lamps %u GI %u reflections %u clear %u air %u\n",
                                 static_cast<unsigned long long>(spell), mix[0], mix[1], mix[2], mix[3], mix[4], mix[5]);
                }
            }
        }
        if (in.parts != rt_->parts_told) {
            // The preset and every part's level, named at the start and when they change (a capture says what drew it).
            rt_->parts_told = in.parts;
            static constexpr const char* kLevels[] = {"off", "low", "medium", "high", "ultra"};
            static constexpr const char* kPresets[] = {"low", "medium", "high", "ultra"};
            const RenderConfig& config = get_render_config();
            const char* const preset = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseToggle) ? "rt-toggle"
                                       : config.ray_tracing_custom                      ? "custom"
                                       : config.ray_tracing_quality < core::kRtPresetCount ? kPresets[config.ray_tracing_quality]
                                                                                           : "refused";  // one word: wave7_perf_matrix.py reads the name
            std::fprintf(stderr, "[rt] parts: preset %s sun %s lights %s gi %s reflections %s clear %s volume %s (word 0x%05x)\n",
                         preset, kLevels[core::rt_part_level(in.parts, 0u)], kLevels[core::rt_part_level(in.parts, 1u)],
                         kLevels[core::rt_part_level(in.parts, 2u)], kLevels[core::rt_part_level(in.parts, 3u)],
                         kLevels[core::rt_part_level(in.parts, 4u)], kLevels[core::rt_part_level(in.parts, 5u)],
                         static_cast<unsigned>(in.parts));
        }
        {
            // What runs, as one JSON object on each change (wave7_perf_matrix.py reads it per measured stage): the
            // preset, the parts word, the traced size and the picture's, who denoises, and the frame generation running.
            const unsigned out_w = renderer_.temporal_output_width() != 0u ? renderer_.temporal_output_width() : width;
            const unsigned out_h = renderer_.temporal_output_height() != 0u ? renderer_.temporal_output_height() : height;
            const RenderConfig& config = get_render_config();
            const unsigned generation = frame_generation_running() ? (config.frame_generation == 2u ? 2u : 1u) : 0u;
            const std::array<unsigned, 9> plan{static_cast<unsigned>(in.parts), width, height, out_w, out_h, in.guides ? 1u : 0u,
                                               generation, config.ray_tracing_custom ? 1u : 0u, config.ray_tracing_quality};
            if (plan != rt_->plan_told) {
                rt_->plan_told = plan;
                static constexpr const char* kModes[] = {"low", "medium", "high", "ultra"};
                const char* const mode = config.ray_tracing_custom                          ? "custom"
                                         : config.ray_tracing_quality < core::kRtPresetCount ? kModes[config.ray_tracing_quality]
                                                                                             : "refused";
                std::fprintf(stderr,
                             "[rt] plan: {\"mode\": \"%s\", \"integrator\": \"real-time\", \"part_word\": \"0x%05X\", "
                             "\"internal\": [%u, %u], \"output\": [%u, %u], \"reconstruction\": \"%s\", "
                             "\"frame_generation\": \"%s\"}\n",
                             mode, static_cast<unsigned>(in.parts), width, height, out_w, out_h, in.guides ? "rr" : "built-in",
                             generation == 2u ? "fsr" : generation == 1u ? "dlss" : "off");
            }
        }
        in.beams = !rt_->frame_beam_lamps.empty();
        in.wide = wide_scene_;
        in.clear = !rt_->frame_clear_draws.empty();
        // The raster's visibility buffer and first interface, read by the tracer's passes recorded now (none: no pixel
        // is named, RtWalk::frame tells it once).
        const bool vis_read = renderer_.rt_vis_begin(in.vis, in.water_vis);
        const auto frame_from = std::chrono::steady_clock::now();
        report = rt_->frame(in);
        rt_->histories_begun += report.recorded != 0u && !report.history ? 1u : 0u;
        rt_->histories_cut += report.recorded != 0u && !report.history && report.cut ? 1u : 0u;
        if (::galaxy::rt_diagnosing(::galaxy::kRtDiagnosePassTimes)) {
            // The render thread's share of the walk beside the GPU's pass times (RB-18): its means every kFrames frames.
            rt_cpu_times_.add(items_from, items_to, frame_from, std::chrono::steady_clock::now());
        }
        if (vis_read) {
            renderer_.rt_vis_end();
        }
        if (counts && ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseFrameCounts)) {
            // rt-frame-counts: the clear layer's pixels the slot's last frame counted (counter 51: its surfaces and the
            // rings' hits, rt_surface.hlsl) and the scene's named pixels (30), with this frame's water rings.
            std::fprintf(stderr, "[rt] frame %llu: counts: clear layer %u, named %u (of frame %llu); water rings %u, placed %u, draws hidden %u\n",
                         static_cast<unsigned long long>(frame_index_), counted[51], counted[30],
                         static_cast<unsigned long long>(frame_index_ - kFramesInFlight), report.water_rings, report.water_placed,
                         report.water_hidden);
        }
        // The async queue's work this frame waited for by the frame's submission (Vulkan; Direct3D 12 waited on the queue).
        std::uint64_t async_value = 0u;
        if (void* const async = rt_->backend().async_semaphore(async_value); async != nullptr && async_value != 0u) {
            renderer_.rt_wait_async(async, async_value);
        }
        // The clear layer's draws the raster leaves out from here, those whose colour the tracer gave, where the renderer
        // can draw that colour over the scene (not into a multisampled target).
        rt_->frame_hidden_clear.clear();
        rt_->frame_clear_picture = nullptr;
        if (report.clear_texture != nullptr && renderer_.rt_over_ready()) {
            rt_->frame_clear_picture = report.clear_texture;
            rt_->frame_clear_size[0] = width;
            rt_->frame_clear_size[1] = height;
            for (const auto& [draw, key] : rt_->frame_clear_draws) {
                if (rt_->geometry().name(key) != 0u) {
                    rt_->frame_hidden_clear.push_back(draw);
                }
            }
            std::sort(rt_->frame_hidden_clear.begin(), rt_->frame_hidden_clear.end());
            rt_->frame_hidden_clear.erase(std::unique(rt_->frame_hidden_clear.begin(), rt_->frame_hidden_clear.end()),
                                          rt_->frame_hidden_clear.end());
            std::sort(rt_->frame_raster_over.begin(), rt_->frame_raster_over.end());
            rt_->frame_raster_over.erase(std::unique(rt_->frame_raster_over.begin(), rt_->frame_raster_over.end()),
                                         rt_->frame_raster_over.end());
        }
        // The draws the review hides while tracing stay left out (rt_review_hidden, the walk's start: frame_hidden_review).
        // The path-traced reference's means (--diagnostics rt-paths; rt_reference.hlsl counters 58 to 61, the slot's last
        // frame) every kRtPathsTellEvery frames: the paths each traced pixel holds, the proof of a picture's ground truth.
        if (in.paths && counts && frame_index_ % kRtPathsTellEvery == 0u) {
            const std::uint32_t traced = counted[58];
            const std::uint32_t fewest = traced != 0u ? core::kRtPathsMost - std::min(counted[61], core::kRtPathsMost) : 0u;
            const char* median = traced == 0u                     ? "none"
                                 : 2u * counted[60] >= traced     ? "the most kept"
                                 : 2u * counted[59] >= traced     ? "1024 or more"
                                                                  : "under 1024";
            // The view's move from the frame before and the eye's farthest coordinate (the means start again once the eye
            // is a tenth of a pixel from the view they began at: rt_walk.cpp rt_view_held_since).
            double turned = 0.0, moved = 0.0, eye_out = 0.0;
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    turned = std::max(turned, std::fabs(double{in.eye_from_before[r][c]} - (r == c ? 1.0 : 0.0)));
                }
                moved = std::max(moved, std::fabs(double{in.eye_from_before[r][3]}));
                eye_out = std::max(eye_out, std::fabs(double{in.world_from_eye[r][3]}));
            }
            std::fprintf(stderr, "[rt] frame %llu: paths a pixel: %u pixels traced, the fewest %u, the median %s; %u at 1024 or more, %u at the most kept (%u); the view's move %.2g turned, %.2g units, the eye's farthest coordinate %.0f\n",
                         static_cast<unsigned long long>(frame_index_), traced, fewest, median, counted[59], counted[60], core::kRtPathsMost,
                         turned, moved, eye_out);
        }
        // Once each time every traced pixel's means are whole: the proof a capture's picture after it needs
        // (tools/rt_verify/visual_loop.py), with the world's time it is of.
        const bool paths_full = in.paths && counts && counted[58] != 0u && counted[60] == counted[58];
        if (paths_full && !rt_->paths_full_told) {
            std::fprintf(stderr, "[rt] frame %llu: paths whole: %u pixels at %u paths, game frame %u, stage time %.4f\n",
                         static_cast<unsigned long long>(frame_index_), counted[58], core::kRtPathsMost,
                         static_cast<unsigned>(list.game_frame), static_cast<double>(in.stage_seconds));
        }
        rt_->paths_full_told = paths_full;
        if (frame_index_ >= rt_->next_summary) {
            // Once every few seconds: what the tracer placed, recorded and changed in the picture.
            rt_->next_summary = frame_index_ + kRtSummaryFrames;
            // Only where the passes count (--diagnostics rt-frame-counts, rt-items): without them it said 0 named pixels.
            if (in.pass_counts) {
                // The share of the drawn pixels of the scene (the sky's dome left out: counter 36) the tracer's scene holds
                // (counter 30): the audit's G1, which wants 98 in 100. The rest is drawn and named by no item (37).
                const std::uint64_t drawn = counts ? std::uint64_t{counted[30]} + counted[31] - std::min(counted[36], counted[31]) : 0u;
                std::fprintf(stderr,
                             "[rt] frame %llu: coverage %.1f%% (%u of %llu drawn scene pixels named; the sky's %u; left out %u), "
                             "de-baked %u; maps read by the footprint's steps %u, of the clear layer's %u of %u\n",
                             static_cast<unsigned long long>(frame_index_),
                             drawn != 0u ? 100.0 * static_cast<double>(counted[30]) / static_cast<double>(drawn) : 0.0,
                             counts ? counted[30] : 0u, static_cast<unsigned long long>(drawn), counts ? counted[36] : 0u,
                             counts ? counted[37] : 0u, counts ? counted[35] : 0u, counts ? counted[46] : 0u,
                             counts ? counted[47] : 0u, counts ? counted[51] : 0u);
            }
            std::fprintf(stderr, "[rt] frame %llu: light: sun %.3f %.3f %.3f, sky %.3f %.3f %.3f (dome mean %.3f, its colour %.4f %.4f %.4f, %u dome draws), white %.1f cd/m2\n",
                         static_cast<unsigned long long>(frame_index_), static_cast<double>(in.sun_light[0]),
                         static_cast<double>(in.sun_light[1]), static_cast<double>(in.sun_light[2]),
                         static_cast<double>(in.sky_light[0]), static_cast<double>(in.sky_light[1]),
                         static_cast<double>(in.sky_light[2]), static_cast<double>(rt_->dome_mean), static_cast<double>(rt_->dome_colour[0]),
                         static_cast<double>(rt_->dome_colour[1]), static_cast<double>(rt_->dome_colour[2]), rt_->frame_domes,
                         static_cast<double>(in.sky_light[3]));
            // The eye in the stage's world (its turn's columns: the eye looks along its -z), for a stage's sun chosen
            // against the view the game opens on (rt_stages.tsv).
            const float* turn = &in.world_from_eye[0][0];
            std::fprintf(stderr, "[rt] frame %llu: the eye: toward %.3f %.3f %.3f, up %.3f %.3f %.3f, at %.0f %.0f %.0f in the world\n",
                         static_cast<unsigned long long>(frame_index_), static_cast<double>(-turn[2]), static_cast<double>(-turn[6]),
                         static_cast<double>(-turn[10]), static_cast<double>(turn[1]), static_cast<double>(turn[5]), static_cast<double>(turn[9]),
                         static_cast<double>(turn[3]), static_cast<double>(turn[7]), static_cast<double>(turn[11]));
            std::fprintf(stderr,
                         "[rt] frame %llu: emitters: %u game lamps, %u glowing parts as lamps (%u of them held out of the view where last drawn; of %u glowing draws, %u of them chains, %u skinned bodies by their root; %u casting no shadow; %u past the cap made area lights), %u "
                         "particle effects as lamps (%u of them fading, their particles gone; of %u draws of a lit effect, %u particles, %u coloured by their sprite), %u lamp beams (of %zu volumes and cones; %u glowing cones; %zu whose draws give way to the traced beam); "
                         "%u area lights (the farthest side of a bound %.0f units from the eye%s)\n",
                         static_cast<unsigned long long>(frame_index_), rt_->frame_lamps_game, rt_->frame_lamps_glows, rt_->frame_glow_held,
                         rt_->frame_glow_draws, rt_->frame_glow_chains, rt_->frame_glow_skinned, rt_->frame_glow_unshadowed, rt_->frame_glow_left, rt_->frame_lamps_effects,
                         rt_->frame_effects_fading, rt_->frame_effect_draws,
                         rt_->frame_effect_particles, rt_->frame_effect_sprites, rt_->frame_lamps_beams, rt_->frame_beam_lamps.size(),
                         rt_->frame_glow_cones, rt_->frame_hidden_lights.size(), rt_->frame_area_lights, static_cast<double>(rt_->frame_area_reach),
                         rt_->frame_far_glow ? ", past the gathered rays' reach: they look on for it" : "");
            std::fprintf(stderr, "[rt] frame %llu: the lamp grid: %u entries, at most %u in one cell, %u cells over the clear layer's %u shadow rays\n",
                         static_cast<unsigned long long>(frame_index_), rt_->frame_lamps.grid_entries(), rt_->frame_lamps.grid_cell_most(),
                         rt_->frame_lamps.grid_cells_over(core::kRtGridWholeRays), core::kRtGridWholeRays);
            std::fprintf(stderr, "[rt] frame %llu: %u draws' meshes in arenas past the %u the passes bind (their surfaces the depth's facets)\n",
                         static_cast<unsigned long long>(frame_index_), rt_->frame_arena_full, rt::kPassMeshArenas);
            std::fprintf(stderr,
                         "[rt] frame %llu: %zu shapes drawn with fur, %u items lit as strands; %zu draws the review hides while tracing; %zu black hole lenses of %u cores drawn (bound bits %u; the nearest at %.0f %.0f "
                         "%.0f in the eye's space, radius %.1f; %u pixels it bends or swallows)\n",
                         static_cast<unsigned long long>(frame_index_), rt_->frame_fur_shapes.size(), rt_->frame_furred, rt_->frame_hidden_traced.size(), rt_->frame_lenses.size(), rt_->frame_lens_draws, rt_->frame_lens_why,
                         static_cast<double>(rt_->frame_lens_told[0]), static_cast<double>(rt_->frame_lens_told[1]),
                         static_cast<double>(rt_->frame_lens_told[2]), static_cast<double>(rt_->frame_lens_told[3]), counts ? counted[39] : 0u);
            std::fprintf(stderr,
                         "[rt] frame %llu: blended for a fade alone: %u draws whole, traced as solids, %u of them drawn early (after the tracer's point in the game's order); %u of the clear "
                         "layer or left to the game, %u fading, %u drawn another way\n",
                         static_cast<unsigned long long>(frame_index_), rt_->frame_fades[0], rt_->frame_fades[1], rt_->frame_fades[2],
                         rt_->frame_fades[3], rt_->frame_fades[4]);
            std::fprintf(stderr,
                         "[rt] frame %llu: draws left out: %u not the world's surfaces, %u another camera's, %u blended or "
                         "not in the depth, %u with no structure, %u drawn after the tracer's point (%u opaque draws a row leaves to the game, "
                         "traced as solids); the game's overlays over the clear layer: %u listed, %u met before its colour, "
                         "%u after it, %u before the tracer gave it, %u held from before its point; their passes %u replayed, %u recorded, %u drawn, %u for workers, %u off "
                         "the scene's picture\n",
                         static_cast<unsigned long long>(frame_index_), rt_->frame_left[0], rt_->frame_left[1],
                         rt_->frame_left[2], rt_->frame_left[3], rt_->frame_left[4], rt_->frame_raster_opaque, rt_->last_overlays_listed, rt_->last_overlays[0],
                         rt_->last_overlays[1], rt_->last_overlays[2], rt_->last_held, rt_->last_overlay_passes[0], rt_->last_overlay_passes[1],
                         rt_->last_overlay_passes[2], rt_->last_overlay_passes[3], rt_->last_overlay_passes[4]);
            // A count the passes did not make is shown as "-", never as 0.
            const auto counted_or_not = [&](unsigned at) { return in.pass_counts && counts ? std::to_string(counted[at]) : std::string("-"); };
            std::fprintf(stderr,
                         "[rt] frame %llu: %u instances (%u skinned posed, %u wait for structures), scene %s, %u passes (%u refused), "
                         "factor %s%s; pixels named %s, not named %s, darkened by the sun %s, shaded on the record's colour alone %s; the player: %u of %u draws placed; %u cutouts, %u of the second layer (%u code-drawn water, %u glass over the frame's copy), %u code-drawn solid, %u items with material records (%u name a painted reflection, %u with its map, %u its block); %u lamps traced%s; %u drop shadows traced%s, under the landing cue %s; not finite %u; uncovered %u\n",
                         static_cast<unsigned long long>(frame_index_), report.instances, report.skinned, report.waiting,
                         report.scene ? "built" : "none",
                         report.recorded, report.refused, report.factor ? "applied" : "none",
                         in.reference ? " (the reference: 1024 samples, no filter)" : "", counted_or_not(30u).c_str(),
                         counted_or_not(37u).c_str(), counted_or_not(32u).c_str(), counted_or_not(34u).c_str(),
                         rt_->frame_player_placed, rt_->frame_player_draws, rt_->frame_cutouts, rt_->frame_blended, rt_->frame_site_water, rt_->frame_framed_glass, rt_->frame_site_solid, rt_->frame_looks,
                         rt_->frame_painted[0], rt_->frame_painted[1], rt_->frame_painted[2],
                         static_cast<unsigned>(rt_->frame_lamps.emitters().size()), report.added_texture != nullptr ? ", added" : "",
                         rt_->frame_drops_taken, in.landing_cue ? " (the player's as the landing cue)" : "", counted_or_not(33u).c_str(),
                         counts ? counted[52] : 0u, counts ? counted[62] : 0u);
            // E2E P1-4: what the cook's cutout states answered (counter 63) and what still read the alpha map (21).
            std::fprintf(stderr, "[rt] frame %llu: cutouts: %u of %u items carry the cook's states; hits answered by the states %u, by the map %u\n",
                         static_cast<unsigned long long>(frame_index_), rt_->frame_cutout_states, rt_->frame_cutouts,
                         counts ? counted[63] : 0u, counts ? counted[21] : 0u);
        }
        // The renderer's outside denoiser (DLSS Ray Reconstruction, with its plug-in installed; MetalFX's denoised scaler):
        // this frame's guides where the graph made them; none, and it evaluates as the upscaler alone.
        if (rt::Denoiser* denoiser = renderer_.rt_denoiser(); denoiser != nullptr) {
            rt::DenoiseGuides guides{};
            if (report.guides) {
                guides.diffuse_albedo = report.guide_textures[0];
                guides.specular_albedo = report.guide_textures[1];
                guides.normal_roughness = report.guide_textures[2];
                guides.hit_distance = report.guide_textures[3];
                // The fifth image is the bounce ray's length, or with the roughness apart what the denoiser leaves alone.
                (report.guide_roughness != nullptr ? guides.left_alone : guides.diffuse_hit_distance) = report.guide_textures[4];
                guides.specular_motion = report.guide_textures[5];
                guides.roughness = report.guide_roughness;
                // The absolute view, as Streamline's camera is given (streamline_common.h cameraPos): in.eye_from_world
                // is the radiance cache's anchored world, and each snap of its anchor (15,360 units) moved the guides'
                // world against the camera's (C3).
                static_assert(sizeof(guides.world_to_view) == sizeof(Affine34));
                std::memcpy(guides.world_to_view, walk_cameras_[pass.scene_camera].data(), sizeof(guides.world_to_view));
                guides.valid = true;
            }
            denoiser->guides(guides);
        }
    }
    if (sky_read) {
        renderer_.rt_target_read_end(kRtSkyPicture);
    }
    if (edge_read) {
        renderer_.rt_target_read_end(edge_key);
    }
    for (const std::uint64_t key : rt_->frame_target_reads) {
        renderer_.rt_target_read_end(key);
    }
    rt_->frame_target_reads.clear();
    renderer_.rt_depth_end();
    if (report.factor) {
        renderer_.rt_apply(report.factor_texture, width, height);
        if (report.added_texture != nullptr) {
            renderer_.rt_add(report.added_texture, width, height);
        }
    }
    renderer_.rt_commands_end();
}

// The clear layer's first interface: the frame's water and glass draws the tracer named (frame_clear_draws) drawn again
// as the word alone (walk_water_vis). The tracer then starts the clear layer from the raster's nearest surface on each
// pixel (rt_primary_vis.hlsl) instead of a ray of its own.
void RenderCore::rt_water_vis() {
    rt_water_vis_items_.clear();
    if (rt_ == nullptr || rt_->frame_clear_draws.empty() || !renderer_.vis_scene()) {
        return;
    }
    for (const auto& draw : rt_->frame_clear_draws) {
        rt_water_vis_items_.push_back(draw.first);
    }
    // A solid drawn after the tracer's point stands in no depth the tracer reads. It is drawn here with them and named as nothing: the
    // glass behind it is not seen. Without it the clear layer lay over such a wall, and a caged globe showed through it (row 690).
    // Only in a frame whose clear layer holds no water, falls or drops: a picture with water in it is as it was, to the pixel.
    if (!rt_->frame_water_clear) {
        for (const std::uint32_t solid : rt_->frame_later_solids) {
            rt_water_vis_items_.push_back(solid);
            if (solid < rt_->frame_vis_items.size()) {
                rt_->frame_vis_items[solid] = 0u;
            }
        }
    }
    std::sort(rt_water_vis_items_.begin(), rt_water_vis_items_.end());
    rt_water_vis_items_.erase(std::unique(rt_water_vis_items_.begin(), rt_water_vis_items_.end()), rt_water_vis_items_.end());
    walk_water_vis();
}

// The game's lamps this walk (rt_game_bridge.h: an actor's point light, the star core, a mod's light), read before the
// walk writes its light rows. True: the tracer will light the scene by them (it runs, the frame is not the reference's,
// and one of them is a light), so the raster's own point light is put out (draw_walker.cpp).
bool RenderCore::rt_takes_lamps() {
    if (rt_ == nullptr) {
        return false;
    }
    rt_->block_numbers.take(*walk_.now->list, walk_.now->serial, core::rt_stage_now());
    std::vector<core::RtLamp>& lamps = rt_->frame_lamp_input;
    lamps.clear();
    rt_->frame_core_found = false;
    rt_->frame_hidden_volumes.clear();
    rt_->frame_dark_parts.clear();
    rt_->frame_off_draws.clear();
    rt_->frame_beam_lamps.clear();
    rt_->frame_hidden_lights.clear();
    rt_->frame_hidden_clear.clear();
    std::copy_n(rt_->frame_overlays, 3u, rt_->last_overlays);
    std::fill_n(rt_->frame_overlays, 3u, 0u);
    std::copy_n(rt_->frame_overlay_passes, 5u, rt_->last_overlay_passes);
    rt_->last_held = static_cast<std::uint32_t>(rt_->frame_held_overlays.size());
    rt_->frame_held_overlays.clear();
    rt_->frame_zero_items.clear();
    rt_->frame_fill_items.clear();
    rt_->frame_fill_parked = false;
    rt_->frame_held_drawn = false;
    rt_stencil_parked_ = false;
    std::fill_n(rt_->frame_overlay_passes, 5u, 0u);
    rt_->last_overlays_listed = static_cast<std::uint32_t>(rt_->frame_raster_over.size());
    rt_->frame_clear_laid = false;
    rt_->frame_raster_over.clear();
    rt_->frame_hidden_review.clear();
    rt_->frame_hidden_site.clear();
    rt_->frame_solid_site.clear();
    rt_->frame_early_items.clear();
    rt_early_drawn_ = false;
    std::fill(std::begin(rt_->frame_fades), std::end(rt_->frame_fades), 0u);
    rt_->frame_clear_picture = nullptr;
    rt_->frame_cue_on = false;
    rt_->frame_on_ground = false;
    rt_->frame_drops_taken = 0u;
    if (!rt::rt_active()) {
        return false;
    }
    rt_review_hidden();
    NebulaRtSignals signals{};
    int tries = 0;
    bool taken = false, held = false;
    // The record the game published with this list (rt_game_bridge.h rt_game_capture), else the live one.
    const std::uint32_t list_frame = walk_.now != nullptr && walk_.now->list != nullptr ? walk_.now->list->game_frame : 0u;
    const bool read = rt_->signals_reader.read(list_frame, core::rt_stage_now(), &signals, &taken, &tries, &held);
    const bool lamp_log = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseLamps);
    if (lamp_log) {
        rt_->lamps_held += held ? 1u : 0u;
        rt_lamps_window(read, signals.frame, taken);
    }
    if (!read) {
        if (lamp_log) {
            std::fprintf(stderr, "[rt] lamps frame %llu: the game's record not read in %d tries: no game lamp, the raster's point light\n",
                         static_cast<unsigned long long>(frame_index_), tries);
        }
        return false;
    }
    rt_drops(signals);
    for (std::uint32_t d = 0; d < signals.dark_part_count && d < NEBULA_RT_MAX_DARK_PARTS; ++d) {
        const NebulaRtDarkPart& part = signals.dark_parts[d];
        if (part.slot != 0u && part.dark > 0.0f) {
            rt_->frame_dark_parts.emplace_back(part.slot, static_cast<std::uint32_t>(std::lround(std::min(part.dark, 1.0f) * 255.0f)));
        }
    }
    std::sort(rt_->frame_dark_parts.begin(), rt_->frame_dark_parts.end());
    if (::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseReference)) {
        return false;  // the reference is the sun's and the sky's: the raster's lamps stay
    }
    rt_light_volumes();
    for (std::uint32_t l = 0; l < signals.light_count && l < NEBULA_RT_MAX_LIGHTS; ++l) {
        const NebulaRtLight& light = signals.lights[l];
        if (light.kind != NEBULA_RT_LIGHT_ACTOR && light.kind != NEBULA_RT_LIGHT_STAR_CORE && light.kind != NEBULA_RT_LIGHT_MOD &&
            light.kind != NEBULA_RT_LIGHT_PLAYER) {
            continue;
        }
        core::RtLamp lamp;
        lamp.id = light.id != 0u ? light.id : 0x100000000ull + l;
        std::copy_n(light.position, 3u, lamp.position);
        std::copy_n(light.color, 3u, lamp.colour);
        lamp.reach = light.reach;
        lamp.radius = light.radius;
        lamp.candela = light.candela;
        if (light.kind == NEBULA_RT_LIGHT_STAR_CORE) {
            // The Comet Observatory's star core (its place, `radius` its scale; the game gives it no light of its own):
            // a landmark's lamp that reaches the plaza, the terraces and the domes about it (kRtMacroMost*). Its colour,
            // body and light are its own glow draw's once that is walked (rt_scene_items: CoreMat's live colour as the
            // game's Revival0-6 animation sets it, its size as it grows with the Grand Stars); these stand until then.
            const float scale = light.radius > 0.0f && std::isfinite(light.radius) ? light.radius : 1.0f;
            lamp.macro = true;
            lamp.radius = kRtStarCoreRadius * scale;
            lamp.candela = kRtStarCoreCandela * scale * scale;
        }
        // The player's form's light, inside his body: his body is its own (RtLamp::slot), which its rays pass over
        // (rt_common.hlsli shadow_walk), so his torso does not shade the ground it lights.
        if (light.kind == NEBULA_RT_LIGHT_PLAYER && walk_.now != nullptr && walk_.now->list != nullptr) {
            const NebulaFrameList& drawn = *walk_.now->list;
            for (std::uint32_t i = 0; i < drawn.item_count; ++i) {
                if (item_is_player(drawn.items[i]) && drawn.items[i].block < drawn.block_count) {
                    lamp.slot = rt_->block_numbers.of[drawn.items[i].block];
                    break;
                }
            }
        }
        if (core::RtEmitterList::is_light(lamp)) {
            lamps.push_back(lamp);
        }
    }
    if (lamp_log) {
        rt_lamps_told(signals);
    }
    return !lamps.empty();
}

// rt-lamps: how the game's record kept up with the frame lists, every 300 walks. A record not new since the walk before
// is one the game did not publish between two of the renderer's frames (a picture with no game step, or a pause); one
// more than a record ahead skipped records the renderer never read (game steps run back to back).
void RenderCore::rt_lamps_window(bool read, std::uint32_t record_frame, bool taken) {
    const std::uint32_t list_frame = walk_.now != nullptr && walk_.now->list != nullptr ? walk_.now->list->game_frame : 0u;
    ++rt_->lamps_walks;
    rt_->lamps_taken += taken ? 1u : 0u;
    if (!read) {
        ++rt_->lamps_failed;
    } else {
        rt_->lamps_same += record_frame == rt_->lamps_record_frame ? 1u : 0u;
        rt_->lamps_ahead += record_frame > rt_->lamps_record_frame + 1u && rt_->lamps_record_frame != 0u ? 1u : 0u;
        rt_->lamps_record_frame = record_frame;
    }
    rt_->lamps_list_same += list_frame == rt_->lamps_list_frame ? 1u : 0u;
    rt_->lamps_list_frame = list_frame;
    if (rt_->lamps_walks >= 300u) {
        std::fprintf(stderr, "[rt] lamps window to frame %llu: %u walks, records not new %u, records skipped past %u, reads failed %u; "
                             "frame lists not new %u (game frame %u, record %u); the list's own record %u, the last good one held %u; "
                             "histories begun %u, %u of them at a cut\n",
                     static_cast<unsigned long long>(frame_index_), rt_->lamps_walks, rt_->lamps_same, rt_->lamps_ahead, rt_->lamps_failed,
                     rt_->lamps_list_same, list_frame, rt_->lamps_record_frame, rt_->lamps_taken, rt_->lamps_held, rt_->histories_begun, rt_->histories_cut);
        rt_->lamps_held = rt_->histories_begun = rt_->histories_cut = 0u;
        rt_->lamps_walks = rt_->lamps_same = rt_->lamps_ahead = rt_->lamps_failed = rt_->lamps_list_same = rt_->lamps_taken = 0u;
    }
}

// rt-lamps: the record's lamps by their ids, told when the set differs from the one told before (kind letters: a an
// actor's point light, c the star core, p the player's form, m a mod's; then the ids that came and went, 12 at most).
void RenderCore::rt_lamps_told(const NebulaRtSignals& signals) {
    std::vector<std::uint64_t> ids;
    std::uint32_t kinds[4] = {};
    for (std::uint32_t l = 0; l < signals.light_count && l < NEBULA_RT_MAX_LIGHTS; ++l) {
        const NebulaRtLight& light = signals.lights[l];
        const int kind = light.kind == NEBULA_RT_LIGHT_ACTOR ? 0 : light.kind == NEBULA_RT_LIGHT_STAR_CORE ? 1
                       : light.kind == NEBULA_RT_LIGHT_PLAYER ? 2 : light.kind == NEBULA_RT_LIGHT_MOD ? 3 : -1;
        if (kind < 0) {
            continue;
        }
        ++kinds[kind];
        ids.push_back(light.id != 0u ? light.id : 0x100000000ull + l);
    }
    std::sort(ids.begin(), ids.end());
    if (ids == rt_->lamps_told) {
        return;
    }
    std::string came, went;
    int came_n = 0, went_n = 0;
    std::vector<std::uint64_t> diff;
    std::set_difference(ids.begin(), ids.end(), rt_->lamps_told.begin(), rt_->lamps_told.end(), std::back_inserter(diff));
    for (const std::uint64_t id : diff) {
        if (came_n++ < 12) came += " +" + std::to_string(id);
    }
    diff.clear();
    std::set_difference(rt_->lamps_told.begin(), rt_->lamps_told.end(), ids.begin(), ids.end(), std::back_inserter(diff));
    for (const std::uint64_t id : diff) {
        if (went_n++ < 12) went += " -" + std::to_string(id);
    }
    std::fprintf(stderr, "[rt] lamps frame %llu (record %u, game frame %u): %zu game lamps (a %u c %u p %u m %u), %d came%s, %d went%s\n",
                 static_cast<unsigned long long>(frame_index_), signals.frame,
                 walk_.now != nullptr && walk_.now->list != nullptr ? walk_.now->list->game_frame : 0u, ids.size(), kinds[0], kinds[1],
                 kinds[2], kinds[3], came_n, came.c_str(), went_n, went.c_str());
    rt_->lamps_told = std::move(ids);
}

// The game's drop shadows (NebulaRtDropShadow: a stencil volume under an actor, along its drop): every one is left out
// while the tracer runs. Each caster's shadow is the traced sun's and the lamps' (a disc along gravity is no light's
// shadow: under a grounded Toad, coin or Luma it stood a black oval beside the real one). The player's drop places
// the landing cue (rt_apply.hlsl landing_cue), which marks where he will land only while he is in the air.
void RenderCore::rt_drops(const NebulaRtSignals& signals) {
    std::vector<std::uint32_t>& drawn = rt_->frame_drawn_slots;
    std::vector<std::uint32_t>& players = rt_->frame_player_slots;
    std::vector<std::uint32_t>& hidden = rt_->frame_hidden_volumes;
    drawn.clear();
    players.clear();
    const std::uint32_t count = std::min(signals.drop_shadow_count, NEBULA_RT_MAX_DROP_SHADOWS);
    if (walk_.now == nullptr || walk_.now->list == nullptr) {
        return;
    }
    const NebulaFrameList& list = *walk_.now->list;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (draws.kind != NEBULA_PASS_DRAW || draws.layer != NEBULA_LAYER_SCENE || draws.target != 0u) {
            continue;
        }
        for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            const std::uint32_t state = registries_.pipeline(item.pipeline).desc.state;
            if (item.slot == 0u || (state & kRtBlendBits) != 0u || (state & kRtDepthWrite) == 0u) {
                continue;
            }
            drawn.push_back(item.slot);
            if (item_is_player(item)) {
                players.push_back(item.slot);
            }
        }
    }
    for (std::vector<std::uint32_t>* slots : {&drawn, &players}) {
        std::sort(slots->begin(), slots->end());
        slots->erase(std::unique(slots->begin(), slots->end()), slots->end());
    }
    const auto holds = [](const std::vector<std::uint32_t>& slots, std::uint32_t slot) {
        return std::binary_search(slots.begin(), slots.end(), slot);
    };
    const NebulaRtLanding& landing = signals.landing;
    rt_->frame_on_ground = landing.valid != 0u && (landing.flags & NEBULA_RT_LANDING_ON_GROUND) != 0u;
    for (std::uint32_t d = 0; d < count; ++d) {
        const NebulaRtDropShadow& drop = signals.drop_shadows[d];
        const float size = vector_length(drop.direction);
        if (drop.volume != 0u) {
            hidden.push_back(drop.volume);
            ++rt_->frame_drops_taken;
        }
        if (drop.caster == 0u || !holds(players, drop.caster) || !(size > 1e-6f) || !(drop.length > 0.0f) ||
            !std::isfinite(size + drop.length + drop.position[0] + drop.position[1] + drop.position[2])) {
            continue;  // no drop of the player's to place the cue by
        }
        if (landing.valid != 0u && !rt_->frame_cue_on &&
            std::isfinite(landing.feet[0] + landing.feet[1] + landing.feet[2])) {
            // From the feet along the drop to where the game's ends.
            float way[3], reach = 0.0f;
            for (unsigned r = 0; r < 3u; ++r) {
                way[r] = drop.direction[r] / size;
                reach += (drop.position[r] + way[r] * drop.length - landing.feet[r]) * way[r];
            }
            if (std::isfinite(reach) && reach > 1.0f) {
                std::copy_n(landing.feet, 3u, rt_->frame_cue[0]);
                rt_->frame_cue[0][3] = kRtCueRadius;
                std::copy_n(way, 3u, rt_->frame_cue[1]);
                rt_->frame_cue[1][3] = reach;
                rt_->frame_cue_on = true;
            }
        }
    }
    // The player's own shadow is no drop volume: MarioActor's CollisionShadow lays his shape on the collision polygons
    // below him, by its stencil and a colour draw the traced picture covers, so the cue was never taken and he cast no
    // landing shadow at all (lk-sun-tower, every stop: "under the landing cue 0"). Then the cue runs from his feet
    // along his gravity, as far as kRtCueReach, onto the first ground below him (rt_apply.hlsl landing_cue).
    if (!rt_->frame_cue_on && !players.empty() && landing.valid != 0u &&
        std::isfinite(landing.feet[0] + landing.feet[1] + landing.feet[2] + landing.gravity[0] + landing.gravity[1] + landing.gravity[2])) {
        const float size = vector_length(landing.gravity);
        if (size > 1e-6f) {
            std::copy_n(landing.feet, 3u, rt_->frame_cue[0]);
            rt_->frame_cue[0][3] = kRtCueRadius;
            for (unsigned r = 0; r < 3u; ++r) {
                rt_->frame_cue[1][r] = landing.gravity[r] / size;
            }
            rt_->frame_cue[1][3] = kRtCueReach;
            rt_->frame_cue_on = true;
        }
    }
    std::sort(hidden.begin(), hidden.end());
    hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
}

void RenderCore::rt_review_hidden() {
    if (walk_.now == nullptr || walk_.now->list == nullptr) {
        return;
    }
    const NebulaFrameList& list = *walk_.now->list;
    // The code-drawn stand-ins the traced picture replaces, in every layer: a water sphere's painted inside
    // (OCEAN_SPHERE_ENV: the traced sphere gives both its sides), and where the clear layer is traced, the screen's
    // underwater warp and darkening (WATER_CAMERA: the traced water's volume and bend are that view; over it the picture was
    // fogged twice and its edges warped; the game fades it out over 13 steps once the camera has left the water, and at a cut shows it for one:
    // it flashed dark there) and a sea's bloom (OCEAN_BOWL_BLOOM,
    // OCEAN_RING_BLOOM: over the traced water it brightened it twice). Beside them, the blended surfaces traced as solids
    // (a normal-mapped object, a lit prop), which the raster draws as solids (frame_solid_site).
    const std::uint32_t parts = rt_requested_parts();
    // The reference traces no clear layer (RtPlan::clear): its stand-ins stay the game's there, as with Clear off.
    // OCEAN_SPHERE_ENV was left out whatever the setting: with Clear off, on the toggle's first frames and under
    // the reference, a water sphere showed no water at all (C5).
    const bool clear_traced = core::rt_part_level(parts, 4u) != 0u && !::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseReference);
    {
        // The tracer's point: draws before it are in the depth it reads.
        std::uint32_t tracer_at = list.pass_count;
        for (std::uint32_t p = 0; p < list.pass_count && tracer_at == list.pass_count; ++p) {
            tracer_at = list.passes[p].kind == NEBULA_PASS_OPAQUE_END ? p : tracer_at;
        }
        std::vector<std::uint32_t>& site_hidden = rt_->frame_hidden_site;
        // A surface blended only so that the game can fade it, whole at this draw, is a solid (rt_paint.h): named to the tracer by its
        // raster draw here, and met as one by every ray (rt_scene_items reads this list). Not the sky, nor what is the clear layer's,
        // the review's to hide or the game's to lay over the picture.
        std::vector<std::uint32_t> fade_live;
        const std::uint32_t reach = core::rt_scene_reach({list.passes, list.pass_count}, tracer_at);
        const auto fading_solid = [&](const NebulaFrameItem& item, std::uint32_t p) {
            const std::uint32_t category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
            if ((item.flags & kRtItemNotPlaced) != 0u || item.mesh >= registries_.mesh_count() || category == NEBULA_CATEGORY_SKY ||
                category == NEBULA_CATEGORY_ASTRO_DOME_SKY || category == NEBULA_CATEGORY_AIR) {
                return core::RtFadeDraw::Blended;
            }
            const core::GpuMesh& material = rt_material_mesh(registries_, *rt_, item, item.mesh, registries_.mesh(item.mesh));
            if (material.fades == 0u) {
                return core::RtFadeDraw::Blended;
            }
            if (!core::rt_fade_drawn(registries_.pipeline(item.pipeline).desc.state, material.fades)) {
                ++rt_->frame_fades[4];
                return core::RtFadeDraw::Blended;
            }
            if (material.look.hidden || material.look.raster || rt_class_clear(material.look.look & 255u)) {
                ++rt_->frame_fades[2];
                return core::RtFadeDraw::Blended;
            }
            fade_live.clear();
            const bool whole = core::rt_fade_whole(material.fades, rt_program_live(list, item, 0u, fade_live) ? fade_live.data() : nullptr);
            // After the point by the scene's own camera alone: what another one draws there is no part of the traced picture.
            const std::uint32_t camera = item.block < walk_.now->block_camera.size() ? walk_.now->block_camera[item.block] : NEBULA_NONE32;
            const bool reached = p > tracer_at && p < reach && camera == list.passes[tracer_at].scene_camera;
            const core::RtFadeDraw drawn = core::rt_fade_draw(whole, p < tracer_at, reached);
            ++rt_->frame_fades[drawn == core::RtFadeDraw::Blended ? 3 : 0];
            rt_->frame_fades[1] += drawn == core::RtFadeDraw::Early ? 1u : 0u;
            return drawn;
        };
        // A goo's body (a record of dark matter) drawn by its far wall: drawn by its near side (core::rt_near_side). With the flat
        // lines in front of it left out, what stands in the goo was seen bare before that far wall (Bowser's drum, row 310).
        const auto goo_hull = [&](const NebulaFrameItem& item) {
            const std::uint32_t state = registries_.pipeline(item.pipeline).desc.state;
            if (core::rt_near_side(state) == state || (state & kRtDepthWrite) == 0u || (item.flags & kRtItemNotPlaced) != 0u ||
                item.mesh >= registries_.mesh_count()) {
                return false;
            }
            const std::uint32_t record = rt_material_mesh(registries_, *rt_, item, item.mesh, registries_.mesh(item.mesh)).surface.record;
            if (record == core::RtRecordUse::kNoRecord) {
                return false;
            }
            const std::uint32_t height = core::rt_surfaces().record(record).words[15];
            return (height & 0xFFFFu) == pbr::kNoHeight && (height >> 16u & 15u) == 3u;  // rt_thick.hlsli kThickDarkMatter
        };
        const auto solid_ahead = [&](const NebulaFrameItem& item, std::uint32_t p) {
            const std::uint32_t category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
            const std::uint32_t camera = item.block < walk_.now->block_camera.size() ? walk_.now->block_camera[item.block] : NEBULA_NONE32;
            if (!core::rt_solid_ahead(registries_.pipeline(item.pipeline).desc.state, category, p < tracer_at,
                                      p > tracer_at && p < reach && camera == list.passes[tracer_at].scene_camera) ||
                (item.flags & kRtItemNotPlaced) != 0u || item.mesh >= registries_.mesh_count()) {
                return false;
            }
            const core::GpuMesh& material = rt_material_mesh(registries_, *rt_, item, item.mesh, registries_.mesh(item.mesh));
            return !material.look.hidden && !material.look.lens && !material.look.raster && !rt_class_clear(material.look.look & 255u) &&
                   (rt_metal(material) || !draw_map_of(registries_, item, material).map_target);
        };
        for (std::uint32_t p = 0; p < list.pass_count; ++p) {
            const NebulaFramePass& draws = list.passes[p];
            if (draws.kind != NEBULA_PASS_DRAW) {
                continue;
            }
            for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
                const std::uint64_t vertex = registries_.pipeline(list.items[i].pipeline).desc.vertex;
                if (!program_written(vertex)) {
                    if (draws.layer == NEBULA_LAYER_SCENE && draws.target == 0u &&
                        (registries_.pipeline(list.items[i].pipeline).desc.state & kRtBlendBits) != 0u) {
                        const core::RtFadeDraw drawn = fading_solid(list.items[i], p);
                        if (drawn != core::RtFadeDraw::Blended) {
                            rt_->frame_solid_site.push_back(i);
                        }
                        if (drawn == core::RtFadeDraw::Early) {
                            rt_->frame_early_items.push_back(i);
                        }
                    } else if (draws.layer == NEBULA_LAYER_SCENE && draws.target == 0u && solid_ahead(list.items[i], p)) {
                        rt_->frame_early_items.push_back(i);
                    }
                    if (draws.layer == NEBULA_LAYER_SCENE && draws.target == 0u && goo_hull(list.items[i])) {
                        rt_->frame_solid_site.push_back(i);
                    }
                    continue;
                }
                const std::uint32_t shader = rt_site_shader(vertex);
                // A blended normal-mapped object of the scene is traced as a solid (rt_scene_items site_normal): its raster
                // draw is a solid's where the depth the tracer reads holds it (drawn before the point, its depth written),
                // so the visibility buffer names it and the traced picture shows it. Drawn after the point, or with no
                // depth, no pixel of the traced picture is it: the game's draw stands over the picture (C5).
                const std::uint32_t state = registries_.pipeline(list.items[i].pipeline).desc.state;
                const bool normal_blended = shader == NEBULA_SHADER_NORMAL_MAP && draws.layer == NEBULA_LAYER_SCENE && draws.target == 0u &&
                                            ((state & kRtBlendBits) != 0u || (state & kRtDepthWrite) == 0u) && p < tracer_at &&
                                            (state & kRtDepthWrite) != 0u;
                // A lit prop (core::rt_site_prop Lit: blended, its depth written before the point) is the traced picture's
                // surface: its raster strip is a solid's as the normal-mapped object's is.
                const bool prop_lit = draws.layer == NEBULA_LAYER_SCENE && draws.target == 0u && (state & kRtBlendBits) != 0u &&
                                      core::rt_site_prop(shader, (state & kRtDepthWrite) != 0u, p < tracer_at) == core::RtSiteProp::Lit;
                // A mod's Mii head's drawn face, nose line and glasses: cutouts of the traced scene (rt_scene_items), so
                // their raster strips are a solid's, cut where the rays cut them (mii_face.hlsl).
                const bool mii_cut = draws.layer == NEBULA_LAYER_SCENE && draws.target == 0u && (state & kRtBlendBits) != 0u &&
                                     (state & kRtDepthWrite) != 0u && p < tracer_at && rt_mii_draw(registries_, list, list.items[i], shader);
                if (normal_blended || prop_lit || mii_cut) {
                    rt_->frame_solid_site.push_back(i);
                } else if ((clear_traced && shader == NEBULA_SHADER_OCEAN_SPHERE_ENV) ||
                    (clear_traced && (shader == NEBULA_SHADER_WATER_CAMERA || shader == NEBULA_SHADER_OCEAN_BOWL_BLOOM ||
                                      shader == NEBULA_SHADER_OCEAN_RING_BLOOM))) {
                    site_hidden.push_back(i);
                }
            }
        }
        // The game's passes the traced picture stands for, in every layer (core::rt_stands_for): its second scene from the
        // mirror camera (where the clear layer is traced: with it off the clear class's sheets read the mirror's capture
        // again), the player's shadow capture into its texture, the scene's game shadows but their fill, and the player's
        // wall shade. Drawn, the mirror's whole world was drawn a second time for no pixel, the capture fed a second shadow
        // to TrampleStar under the traced one, and the wall shade laid an 8 x 8 mask's ring on the traced wall.
        {
            std::vector<std::uint32_t>& review_hidden = rt_->frame_hidden_review;
            const bool by_sea = walk_.eye_water.known() && rt_->water_stood(frame_index_);
            for (std::uint32_t p = 0; p < list.pass_count; ++p) {
                const NebulaFramePass& draws = list.passes[p];
                if (draws.kind != NEBULA_PASS_DRAW) {
                    continue;
                }
                for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
                    const NebulaFrameItem& item = list.items[i];
                    const core::PipelineEntry& pipeline = registries_.pipeline(item.pipeline);
                    const std::uint32_t camera = item.block < walk_.now->block_camera.size() ? walk_.now->block_camera[item.block] : NEBULA_NONE32;
                    core::RtRasterDraw d;
                    d.layer = draws.layer;
                    d.target = draws.target != 0u;
                    d.phase = draws.phase;
                    d.category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
                    d.mirror_camera = camera < list.camera_count && list.cameras[camera].role == NEBULA_CAMERA_MIRROR;
                    d.site_shader = program_written(pipeline.desc.vertex) ? rt_site_shader(pipeline.desc.vertex) : 0u;
                    d.state = pipeline.desc.state;
                    d.clear_traced = clear_traced;
                    d.by_sea = by_sea;
                    switch (core::rt_stands_for(d)) {
                    case core::RtStandsFor::None: break;
                    case core::RtStandsFor::GameShadow:
                    case core::RtStandsFor::FloorCopy: review_hidden.push_back(i); break;  // the scene's: its review list
                    case core::RtStandsFor::MirrorView:
                    case core::RtStandsFor::ShadowCapture:
                    case core::RtStandsFor::WaterBall:
                    case core::RtStandsFor::WallShade: site_hidden.push_back(i); break;  // left out in whichever layer
                    }
                }
            }
        }
        std::sort(site_hidden.begin(), site_hidden.end());
        site_hidden.erase(std::unique(site_hidden.begin(), site_hidden.end()), site_hidden.end());
        std::vector<std::uint32_t>& solid = rt_->frame_solid_site;
        std::sort(solid.begin(), solid.end());
        solid.erase(std::unique(solid.begin(), solid.end()), solid.end());
        std::vector<std::uint32_t>& early = rt_->frame_early_items;
        std::sort(early.begin(), early.end());
        early.erase(std::unique(early.begin(), early.end()), early.end());
    }
    std::vector<std::uint32_t>& hidden = rt_->frame_hidden_review;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (draws.kind != NEBULA_PASS_DRAW || draws.layer != NEBULA_LAYER_SCENE || draws.target != 0u) {
            continue;
        }
        for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            // Every shadow the game draws itself (category GAME_SHADOW: a drop's volume, a shadow surface's circle, oval
            // or box, the player's alpha shadow, a rail's or a ring beam's shadow drawer) is left out while the tracer
            // runs, above (core::rt_stands_for GameShadow): each caster's shadow is the traced sun's and the lamps'. The
            // fill alone stays (kRtPhaseFill): with no volume or mark setting the stencil it darkens only where the
            // player's mark stands, his shape where a surface hides him (L-SIL). No other rule here is a shadow's.
            if ((item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT == NEBULA_CATEGORY_GAME_SHADOW) {
                continue;
            }
            if ((item.flags & kRtItemNotPlaced) != 0u || item.mesh >= registries_.mesh_count()) {
                continue;
            }
            // Drawn blended or opaque (crystalcagestick's dust layer is drawn opaque): a stand-in is the review's whatever
            // its draw's state. A black hole's core is drawn still, out of the tracer's scene: its program lays the copy
            // of the traced frame under its tint, black at the middle (BKMat: 2 lerp(K, 0, map) x copy), over the dust
            // drawn before it, as the game lays it. Left out, the dust ring stood a hard red disc about a small black dot.
            const core::GpuMesh& mesh = registries_.mesh(item.mesh);
            const core::RtLook& look = rt_material_mesh(registries_, *rt_, item, item.mesh, mesh).look;
            // A stand-in hides whatever map it reads, a mirror's view too: Freezeflame's FaceMat (iceringiceplanet,
            // hidden by its row) laid the game's own mirror view, a shifted upright Mario, over the traced reflection
            // under the ice (RTAAA-022). The lake sheet the view was once kept for (BackFaceMat) is traced glass now.
            // A stand-in of the clear class (water, falling water, glass: the cup fall's back-face twin, a water sphere's
            // inside) is hidden for the clear layer, which traces that body in its place: with the clear layer untraced
            // (Water, Glass and Crystals off, its first frames, the reference) it is the game's own again.
            if (look.hidden && !look.lens && (clear_traced || !rt_class_clear(look.look & 255u))) {
                hidden.push_back(i);
                continue;
            }
            // A shadow model drawn by hand (its record's HIT_DRAWN_SHADOW: marioshadow, spindrivershadow, a boss leg's
            // shadow), however it is drawn: the tracer casts the real one. Not the player's mark where a surface hides
            // him (MarioShadow drawn as DrawType_PlayerSilhouette): it sets only the stencil the fill darkens, his shape
            // through the wall (L-SIL, RTQA-047), no shadow.
            if (look.drawn_shadow &&
                (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT != kRtCategoryPlayerSilhouette) {
                hidden.push_back(i);
                continue;
            }
            // Water the game draws opaque (a shore's shallows, faded into the sand by an alpha test on a coarse
            // transparency map: Beach Bowl's lagoon) is the clear layer's as its blended water is, and its draw is left
            // out of the raster too where the tracer holds its structure. Drawn, its depth stood where the test let it
            // and the bed where it did not: the clear layer's shore share (rt_transmit.hlsl, the ground against the
            // sheet) read the sheet as ground, the game's art showed in those squares and the traced water in the
            // rest, a grid of teal and sand over the shallows. Left out, the depth holds the bed, the water thins
            // into the sand by the ground's own place, and the player under it is seen through it, not as a mark.
            // Falling water drawn opaque too (Beach Bowl's fall, ExFallMatSplash_v): met as ground, it was lit as rock
            // by the tracer, a dull grey sheet where the game shows its cyan art.
            // Only where the clear layer is traced (`clear_traced`): it is the one that draws this water in its place.
            // With Water, Glass and Crystals off (and under the reference) nothing did, and Beach Bowl's falls were
            // gone, bare rock and their foam in the air (gold6 playtest): there the water stays the game's own draw.
            const std::uint32_t state = registries_.pipeline(item.pipeline).desc.state;
            if (clear_traced && rt_class_water(look.look & 255u) && (state & kRtBlendBits) == 0u &&
                (state & kRtDepthWrite) != 0u && rt_->geometry().name(std::uint64_t{item.mesh}) != 0u) {
                hidden.push_back(i);
            }
        }
    }
    std::sort(hidden.begin(), hidden.end());
    hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
    // The blended overlays the review leaves to the game (RtLook::raster) that the game draws before the tracer's point
    // (the first opaque end): the clear layer's colour, drawn over the scene after them, covered them, and Melty
    // Molten's crystals lost their green sheen to read as pink stone. The walk holds them back and draws them over that
    // colour (rt_draw_held_overlays).
    // The fill's colour too (kRtPhaseFill): drawn before the opaque end, the traced picture covered it, and the player
    // hidden behind a wall or under sand was lost where the game shows his shape. At its place it parks a bit where it
    // would draw and clears the game's stencil as the game does (rt_fill_pipeline: the stencil tests after it read
    // what the game leaves); held, its colour is drawn over the traced picture where that bit stands.
    std::vector<std::uint32_t>& held = rt_->frame_held_overlays;
    for (std::uint32_t p = 0; p < list.pass_count && list.passes[p].kind != NEBULA_PASS_OPAQUE_END; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (draws.kind != NEBULA_PASS_DRAW || draws.layer != NEBULA_LAYER_SCENE || draws.target != 0u) {
            continue;
        }
        if (draws.phase == kRtPhaseFill) {
            for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
                held.push_back(i);
                rt_->frame_fill_items.push_back(i);
            }
            continue;
        }
        // The player's mark where a surface hides him (DrawType_PlayerSilhouette, in the phase after the volumes) is
        // drawn at its place, over the depth the game's fill sees. The game draws his visible surface after its fill,
        // over it wherever he is seen: so before the held colour his visible draws are drawn again, the parked bit
        // cleared where they pass the scene's depth (rt_zero_pipeline), or a drop shadow's mark on the ground behind
        // him darkened his boots.
        for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            if ((item.flags & (kRtItemNotPlaced | NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES)) != 0u || item.mesh >= registries_.mesh_count()) {
                continue;
            }
            const std::uint32_t state = registries_.pipeline(item.pipeline).desc.state;
            const std::uint64_t vertex = registries_.pipeline(item.pipeline).desc.vertex;
            const std::uint32_t site = program_written(vertex) ? rt_site_shader(vertex) : 0u;
            // A mod's Mii head (svc.mii; not the game's own characters) is of the traced scene (rt_scene_items). One the
            // tracer cannot take (rt_mii_draw) is drawn over the traced picture, at its depth, or that covered it.
            if (site == NEBULA_SHADER_MII_FACE && item.part >= NEBULA_PART_MOD_MII) {
                if (!rt_mii_draw(registries_, list, item, site)) {
                    held.push_back(i);
                }
                continue;
            }
            // The rim of light round the player where a surface hides him (PlayerModel's behind pass in the enhanced and
            // traced looks): drawn before the opaque end, the traced picture covered it and nothing showed him. It goes
            // as the fill does: at its place it parks the bit where he is behind, his visible draws clear it (it is not
            // one of them), and it is drawn over the traced picture where the bit stands.
            if (site == NEBULA_SHADER_SILHOUETTE_RIM) {
                held.push_back(i);
                rt_->frame_fill_items.push_back(i);
                continue;
            }
            // Every form of his visible surface, blended or not (Boo Mario's see-through body, a powered form's
            // sheen): drawn again it passes where it is in front of the depth (its own, or the ground behind a form
            // that writes none; rt_zero_depth_func). Opaque forms alone were taken, and the fill's mark and a drop
            // shadow's showed through a blended form wherever it stood (C5).
            const bool blended = (state & kRtBlendBits) != 0u || (state & kRtDepthWrite) == 0u;
            if (item_is_player(item) && (state & (kRtDepthTest | kRtColourWrite)) == (kRtDepthTest | kRtColourWrite)) {
                rt_->frame_zero_items.push_back(i);
                if (!blended) {
                    continue;
                }
            }
            const bool tested = (state & kRtDepthTest) != 0u, coloured = (state & kRtColourWrite) != 0u;
            if (core::rt_held_over(site, blended, tested, coloured, false)) {
                held.push_back(i);  // fur's shells: their mesh is the skin's own, whose look says nothing of them
                continue;
            }
            if (!core::rt_held_over(site, blended, tested, coloured, true)) {
                continue;
            }
            const core::GpuMesh& mesh = registries_.mesh(item.mesh);
            const core::RtLook& look = rt_material_mesh(registries_, *rt_, item, item.mesh, mesh).look;
            if (look.raster && !look.hidden) {
                held.push_back(i);
            }
        }
    }
    std::sort(held.begin(), held.end());
    std::sort(rt_->frame_zero_items.begin(), rt_->frame_zero_items.end());
    std::sort(rt_->frame_fill_items.begin(), rt_->frame_fill_items.end());
}

const std::vector<std::uint32_t>* RenderCore::rt_take_held_overlays() noexcept {
    if (rt_ == nullptr || rt_->frame_held_overlays.empty() || rt_->frame_held_drawn) {
        return nullptr;
    }
    rt_->frame_held_drawn = true;
    return &rt_->frame_held_overlays;
}

bool RenderCore::rt_zeroes_stencil(std::uint32_t draw) const noexcept {
    return rt_ != nullptr && std::binary_search(rt_->frame_zero_items.begin(), rt_->frame_zero_items.end(), draw);
}

bool RenderCore::rt_fills_in(const NebulaFramePass& pass) const noexcept {
    if (rt_ == nullptr) {
        return false;
    }
    const auto first = std::lower_bound(rt_->frame_fill_items.begin(), rt_->frame_fill_items.end(), pass.first_item);
    return first != rt_->frame_fill_items.end() && *first < pass.first_item + pass.item_count;
}

bool RenderCore::rt_zeroes_in(const NebulaFramePass& pass) const noexcept {
    if (rt_ == nullptr) {
        return false;
    }
    const auto first = std::lower_bound(rt_->frame_zero_items.begin(), rt_->frame_zero_items.end(), pass.first_item);
    return first != rt_->frame_zero_items.end() && *first < pass.first_item + pass.item_count;
}

// The player's visible draw as a stencil draw (rt_zeroes_stencil): its depth test kept, no colour, no depth written, the
// stencil of its own, set to 0 where it passes. Registered once and made as any pipeline is (null until made).
gpu::Pipeline* RenderCore::rt_zero_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant, std::uint8_t aux) {
    auto [it, added] = rt_zero_ids_.try_emplace(id, NEBULA_NONE32);
    if (added) {
        constexpr std::uint32_t kBlend = 0x3FFu, kDepthWrite = 1u << 14u, kStencil = 3u << 20u | 3u << 22u | 1u << 26u;
        NebulaPipelineDesc desc = entry.desc;
        desc.state = (desc.state & ~(core::kStateRendererBits | kBlend | kDepthWrite | kStencil | NEBULA_STATE_COLOR_WRITE |
                                     NEBULA_STATE_ALPHA_WRITE | NEBULA_STATE_ALPHA_PASS)) |
                     NEBULA_STATE_STENCIL(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_ZERO) | NEBULA_STATE_STENCIL_OWN |
                     core::kStateParkClear;  // the parked bit alone (fade_stencil.h)
        // Drawn again over its own depth: it passes where it is equal (LESS to LEQUAL, GREATER to GEQUAL). By its own
        // strict test it met its own depth and failed, and zeroed only where it was not the front (C5).
        desc.state = core::rt_zero_depth_func(desc.state);
        it->second = registries_.pipeline_register(desc, entry.inputs.data());
    }
    if (it->second >= registries_.pipeline_count()) {
        return nullptr;  // registered this list: the next takes it
    }
    return pipelines_.get(it->second, registries_.pipeline(it->second), variant, aux, true);
}

void RenderCore::RtCpuTimes::add(std::chrono::steady_clock::time_point items_from, std::chrono::steady_clock::time_point items_to,
                                 std::chrono::steady_clock::time_point frame_from, std::chrono::steady_clock::time_point frame_to) {
    const auto ms = [](auto from, auto to) { return std::chrono::duration<double, std::milli>(to - from).count(); };
    items_ms += ms(items_from, items_to);
    setup_ms += ms(items_to, frame_from);
    frame_ms += ms(frame_from, frame_to);
    if (++frames == kFrames) {
        std::fprintf(stderr, "[rt] cpu a frame over %u: scene items %.3f ms, setup %.3f ms, tracer record %.3f ms\n", kFrames,
                     items_ms / kFrames, setup_ms / kFrames, frame_ms / kFrames);
        *this = RtCpuTimes{};
    }
}

std::uint64_t RenderCore::rt_replay_state() const noexcept {
    if (rt_ == nullptr) {
        return 0u;
    }
    std::uint64_t hash = 0xcbf29ce484222325ull;  // FNV-1a over the words
    const auto add = [&hash](std::uint64_t word) {
        for (unsigned b = 0; b < 8u; ++b) {
            hash = (hash ^ (word >> (b * 8u) & 0xFFu)) * 0x100000001b3ull;
        }
    };
    add(1u | (rt_->frame_clear_picture != nullptr ? 2u : 0u) | (rt_->frame_clear_laid ? 4u : 0u));
    for (const std::vector<std::uint32_t>* each :
         {&rt_->frame_hidden_volumes, &rt_->frame_hidden_lights, &rt_->frame_hidden_site, &rt_->frame_solid_site, &rt_->frame_early_items, &rt_->frame_hidden_clear,
          &rt_->frame_hidden_review, &rt_->frame_raster_over, &rt_->frame_held_overlays, &rt_->frame_zero_items, &rt_->frame_fill_items}) {
        add(each->size());
        for (const std::uint32_t word : *each) {
            add(word);
        }
    }
    return hash;
}

bool RenderCore::rt_fills(std::uint32_t draw) const noexcept {
    return rt_ != nullptr && !rt_->frame_fill_items.empty() &&
           std::binary_search(rt_->frame_fill_items.begin(), rt_->frame_fill_items.end(), draw);
}

// The fill's forms (core::kStateFillPark at its place, no colour, no depth written; core::kStateFillHeld held, its own
// colour and blending), registered once and made as any pipeline is. At its place both must be made, or the game's
// own fill is drawn there (its first frames: the traced picture covers it, the stencil is the game's) and none held.
gpu::Pipeline* RenderCore::rt_fill_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant, std::uint8_t aux) {
    gpu::Pipeline* forms[2]{};
    for (std::uint32_t held = 0u; held < 2u; ++held) {
        auto [it, added] = rt_fill_ids_.try_emplace(id << 1u | held, NEBULA_NONE32);
        if (added) {
            constexpr std::uint32_t kBlend = 0x3FFu, kDepthWrite = 1u << 14u;
            NebulaPipelineDesc desc = entry.desc;
            desc.state &= ~core::kStateRendererBits;
            if (held == 0u) {
                desc.state &= ~(kBlend | kDepthWrite | NEBULA_STATE_COLOR_WRITE | NEBULA_STATE_ALPHA_WRITE | NEBULA_STATE_ALPHA_PASS);
            }
            desc.state |= held == 0u ? core::kStateFillPark : core::kStateFillHeld;
            it->second = registries_.pipeline_register(desc, entry.inputs.data());
        }
        if (it->second < registries_.pipeline_count()) {
            forms[held] = pipelines_.get(it->second, registries_.pipeline(it->second), variant, aux, true);
        }
    }
    if (rt_overlay_walk_) {
        return rt_->frame_fill_parked ? forms[1] : nullptr;
    }
    if (forms[0] == nullptr || forms[1] == nullptr) {
        return pipelines_.get(id, entry, variant, aux);
    }
    rt_->frame_fill_parked = true;
    rt_stencil_parked_ = true;
    return forms[0];
}

RenderCore::RtFurForm RenderCore::rt_fur_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant,
                                                  std::uint8_t aux) {
    if (!program_written(entry.desc.vertex) || rt_site_shader(entry.desc.vertex) != NEBULA_SHADER_FUR) {
        return {};
    }
    auto [it, added] = rt_fur_ids_.try_emplace(id, NEBULA_NONE32);
    if (added) {
        NebulaPipelineDesc desc = entry.desc;
        desc.state = core::rt_fur_over_state(desc.state & ~core::kStateRendererBits);
        it->second = registries_.pipeline_register(desc, entry.inputs.data());
    }
    if (it->second >= registries_.pipeline_count()) {
        return {true, nullptr};  // registered this list: the next takes it
    }
    return {true, pipelines_.get(it->second, registries_.pipeline(it->second), variant, aux, true)};
}

bool RenderCore::rt_holds_overlay(std::uint32_t draw) const noexcept {
    return rt_ != nullptr && !rt_->frame_held_overlays.empty() &&
           std::binary_search(rt_->frame_held_overlays.begin(), rt_->frame_held_overlays.end(), draw);
}

bool RenderCore::rt_hides(std::uint32_t slot) const noexcept {
    return rt_ != nullptr && slot != 0u && !rt_->frame_hidden_volumes.empty() &&
           std::binary_search(rt_->frame_hidden_volumes.begin(), rt_->frame_hidden_volumes.end(), slot);
}

bool RenderCore::rt_hides_light(std::uint32_t slot) const noexcept {
    return rt_ != nullptr && slot != 0u && !rt_->frame_hidden_lights.empty() &&
           std::binary_search(rt_->frame_hidden_lights.begin(), rt_->frame_hidden_lights.end(), slot);
}

// The game's lamp beams (VolumeModelDrawer, a LightCylinder's: the mansion's and the sand river's lamps, an eye beamer's
// sweep): a closed model inside which the game brightens every surface by its colour at its alpha squared, added (its last
// draw: stencil set, colour added at the source's alpha, NEBULA_STATE 00f20051). While tracing, its draws are left out
// (rt_hides, rt_hides_light), whichever way it points, and the beam is a light of the frame's list (kRtEmitterBeam): a disc
// as wide as the model at its end nearest the model's origin (the lamp's), its light along the model's long axis, soft at
// its edge and shadowed as any lamp's, its share kRtBeamShare times the game's alpha. A gravity light's volume
// (NEBULA_BLOCK_REACH) is no lamp's: it marks where the pull holds, on walls it comes to from behind too, where no light
// can fall; its draws stand, the game's pale discs. A beam with a glowing body of its own along it (an eye beamer's, the
// beam that goes round a planet: rt_glow.tsv names their models) is that body's light and no second one: rt_beam_has_body.
// Its painted draws stood beside both, and the beam lay on Cannon Fleet's disc as a flat yellow cut-out (row 413). With the
// tracer off the game's draws stand.
void RenderCore::rt_light_volumes() {
    constexpr float kRtBeamShare = 10.0f;
    constexpr std::uint32_t kAddedWhereMarked = NEBULA_STATE_BLEND(1, NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_ONE) | NEBULA_STATE_COLOR_WRITE |
                                                NEBULA_STATE_STENCIL(NEBULA_STENCIL_IF_SET, NEBULA_STENCIL_ZERO);
    constexpr std::uint32_t kStateRead = kRtBlendBits | NEBULA_STATE_COLOR_WRITE | 0xFu << 20u | NEBULA_STATE_STENCIL_VOLUME;
    std::vector<core::RtLamp>& beams = rt_->frame_beam_lamps;
    std::vector<std::uint32_t>& lights = rt_->frame_hidden_lights;
    beams.clear();
    lights.clear();
    std::vector<std::uint64_t> lit_beams;  // every slot and mesh made a beam this walk, its draws hidden or not
    if (walk_.now == nullptr || walk_.now->list == nullptr) {
        return;
    }
    const NebulaFrameList& list = *walk_.now->list;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (draws.kind != NEBULA_PASS_DRAW || draws.layer != NEBULA_LAYER_SCENE || draws.target != 0u) {
            continue;
        }
        for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            if (item.slot == 0u || (item.flags & (NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES)) != 0u || item.mesh >= registries_.mesh_count() ||
                item.block >= list.block_count || (registries_.pipeline(item.pipeline).desc.state & kStateRead) != kAddedWhereMarked ||
                std::find(lit_beams.begin(), lit_beams.end(), std::uint64_t{item.slot} << 32u | item.mesh) != lit_beams.end()) {
                continue;
            }
            const NebulaFrameBlock& block = list.blocks[item.block];
            const core::GpuMesh& mesh = registries_.mesh(item.mesh);
            const std::uint32_t joint = mesh.single_matrix != NEBULA_MODEL_NONE ? mesh.single_matrix : item.matrix;
            if ((block.flags & NEBULA_BLOCK_REACH) != 0u || block.calc_mode != 0u || block.joints == nullptr || joint >= block.joint_count) {
                continue;
            }
            const float (*m)[4] = block.joints + 3u * joint;
            unsigned axis = 0u;
            float extent[3];
            for (unsigned c = 0; c < 3u; ++c) {
                extent[c] = mesh.max[c] - mesh.min[c];
                axis = extent[c] > extent[axis] ? c : axis;
            }
            const unsigned across = (axis + 1u) % 3u, up = (axis + 2u) % 3u;
            // The lamp's end: the one nearer the model's origin; the beam runs from it to the other.
            const bool from_max = std::fabs(mesh.max[axis]) < std::fabs(mesh.min[axis]);
            float source[3], run[3]{};
            source[axis] = from_max ? mesh.max[axis] : mesh.min[axis];
            source[across] = 0.5f * (mesh.min[across] + mesh.max[across]);
            source[up] = 0.5f * (mesh.min[up] + mesh.max[up]);
            run[axis] = from_max ? -extent[axis] : extent[axis];
            core::RtLamp lamp;
            float way[3], wide[2]{};
            for (unsigned r = 0; r < 3u; ++r) {
                lamp.position[r] = m[r][0] * source[0] + m[r][1] * source[1] + m[r][2] * source[2] + m[r][3];
                way[r] = m[r][0] * run[0] + m[r][1] * run[1] + m[r][2] * run[2];
                wide[0] += m[r][across] * m[r][across];
                wide[1] += m[r][up] * m[r][up];
            }
            const float length = vector_length(way);
            const float radius = 0.25f * (std::sqrt(wide[0]) * extent[across] + std::sqrt(wide[1]) * extent[up]);
            if (!(length > 1.0f) || !(radius > 1.0f) || !std::isfinite(length + radius + lamp.position[0] + lamp.position[1] + lamp.position[2])) {
                continue;
            }
            // Its colour and strength: its draw's colour row (flat_color.hlsl: rgba, the alpha the game's squared one).
            float colour[4]{1.0f, 0.855f, 0.392f, 0.392f};  // LightCylinder's own (255, 218, 100) at 160
            if (item.constants < list.constants_count && list.constants != nullptr) {
                const NebulaFrameConstants& constants = list.constants[item.constants];
                if (constants.rows != nullptr && constants.vertex_rows + constants.pixel_rows >= 1u) {
                    std::copy_n(constants.rows[0], 4u, colour);
                }
            }
            if (!(colour[3] > 0.0f) || !std::isfinite(colour[0] + colour[1] + colour[2] + colour[3])) {
                continue;
            }
            for (unsigned r = 0; r < 3u; ++r) {
                lamp.direction[r] = way[r] / length;
                lamp.colour[r] = std::clamp(colour[r], 0.0f, 1.0f);
            }
            lamp.id = core::rt_lamp_id(item.slot, item.generation, item.mesh, 0x20000000u);
            lamp.kind = core::kRtEmitterBeam;
            lamp.radius = radius;
            lamp.reach = 2.0f * length;
            lamp.candela = kRtBeamShare * std::min(colour[3], 1.0f);
            beams.push_back(lamp);
            lit_beams.push_back(std::uint64_t{item.slot} << 32u | item.mesh);
            lights.push_back(item.slot);
        }
    }
    std::sort(lights.begin(), lights.end());
    lights.erase(std::unique(lights.begin(), lights.end()), lights.end());
    std::vector<std::uint32_t>& hidden = rt_->frame_hidden_volumes;
    hidden.insert(hidden.end(), lights.begin(), lights.end());
    std::sort(hidden.begin(), hidden.end());
    hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
}

bool RenderCore::rt_hides_site(std::uint32_t draw) const noexcept {
    return rt_ != nullptr && std::binary_search(rt_->frame_hidden_site.begin(), rt_->frame_hidden_site.end(), draw);
}

bool RenderCore::rt_solid_site(std::uint32_t draw) const noexcept {
    return rt_ != nullptr && !rt_->frame_solid_site.empty() &&
           std::binary_search(rt_->frame_solid_site.begin(), rt_->frame_solid_site.end(), draw);
}

// A whole solid the game draws after the tracer's point: drawn just before it (rt_draw_early).
bool RenderCore::rt_early_item(std::uint32_t draw) const noexcept {
    return rt_ != nullptr && !rt_->frame_early_items.empty() &&
           std::binary_search(rt_->frame_early_items.begin(), rt_->frame_early_items.end(), draw);
}

const std::vector<std::uint32_t>* RenderCore::rt_early_items() const noexcept {
    return rt_ == nullptr || rt_->frame_early_items.empty() ? nullptr : &rt_->frame_early_items;
}

// A blended surface the tracer shades, as a solid (core::rt_solid_state). Registered once and made as any pipeline is
// (null until made: the game's own draw stands there).
gpu::Pipeline* RenderCore::rt_solid_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant, std::uint8_t aux) {
    auto [it, added] = rt_solid_ids_.try_emplace(id, NEBULA_NONE32);
    if (added) {
        NebulaPipelineDesc desc = entry.desc;
        desc.state = core::rt_solid_state(core::rt_near_side(desc.state));
        it->second = registries_.pipeline_register(desc, entry.inputs.data());
    }
    if (it->second >= registries_.pipeline_count()) {
        return nullptr;  // registered this list: the next takes it
    }
    return pipelines_.get(it->second, registries_.pipeline(it->second), variant, aux, true);
}

bool RenderCore::rt_hides_clear(std::uint32_t draw) const noexcept {
    return rt_ != nullptr &&
           (std::binary_search(rt_->frame_hidden_clear.begin(), rt_->frame_hidden_clear.end(), draw) ||
            std::binary_search(rt_->frame_hidden_review.begin(), rt_->frame_hidden_review.end(), draw));
}

void RenderCore::rt_count_overlay_pass(const NebulaFramePass& pass, unsigned how) noexcept {
    if (rt_ == nullptr || rt_->frame_raster_over.empty()) {
        return;
    }
    std::uint32_t held = 0u;
    for (const std::uint32_t draw : rt_->frame_raster_over) {
        held += draw >= pass.first_item && draw < pass.first_item + pass.item_count ? 1u : 0u;
    }
    if (how == 9u) {
        // Walked anywhere: those not of the scene's own picture (another layer, a target, the sky's).
        if (pass.layer != NEBULA_LAYER_SCENE || pass.target != 0u || rt_sky_walk_) {
            rt_->frame_overlay_passes[4] += held;
        }
        return;
    }
    rt_->frame_overlay_passes[how] += held;
}

void RenderCore::rt_count_overlay(std::uint32_t draw) noexcept {
    if (rt_ == nullptr || !std::binary_search(rt_->frame_raster_over.begin(), rt_->frame_raster_over.end(), draw)) {
        return;
    }
    ++rt_->frame_overlays[rt_->frame_clear_picture != nullptr ? 0u : rt_->frame_clear_laid ? 1u : 2u];
}

bool RenderCore::rt_lays_clear(std::uint32_t draw) const noexcept {
    return rt_ != nullptr && rt_->frame_clear_picture != nullptr &&
           std::binary_search(rt_->frame_raster_over.begin(), rt_->frame_raster_over.end(), draw);
}

void RenderCore::rt_clear_over_at(std::uint32_t draw) {
    if (rt_ != nullptr && (std::binary_search(rt_->frame_hidden_clear.begin(), rt_->frame_hidden_clear.end(), draw) ||
                           rt_lays_clear(draw))) {
        rt_clear_over();
    }
}

void RenderCore::rt_clear_over() {
    if (rt_ == nullptr || rt_->frame_clear_picture == nullptr) {
        return;
    }
    void* const picture = rt_->frame_clear_picture;
    rt_->frame_clear_picture = nullptr;
    rt_->frame_clear_laid = true;
    renderer_.rt_over(picture, rt_->frame_clear_size[0], rt_->frame_clear_size[1]);
    rt_draw_held_overlays();
}

void RenderCore::rt_reactive() {
    if (rt_ == nullptr || !temporal_scene_) {
        return;
    }
    const Renderer::RtCommands commands = renderer_.rt_commands_begin();
    rt::TextureView mask{};
    if (renderer_.rt_reactive_begin(mask)) {
        core::RtReactiveInput in;
        in.commands = commands.commands;
        in.descriptors = commands.descriptors;
        in.frame_slot = renderer_.frame_slot();
        in.frame_index = frame_index_;
        in.mask = mask;
        in.allocate = [this](std::size_t bytes, std::size_t alignment) {
            const UploadRing::Allocation at = renderer_.constant_ring().allocate(bytes, alignment);
            return core::RtUpload{at.cpu, at.gpu};
        };
        (void)rt_->reactive(in);
        renderer_.rt_reactive_end();
    }
    renderer_.rt_commands_end();
}

// An outside denoiser takes the scene whole, as light: its target, the traced picture's and the raster's one encoding, turned
// into it here, after the last draw, and the answer shown in the output target right after the upscaler. Where that cannot
// be recorded the guides name no light and the frame goes through the upscaler alone, in the display's values.
void RenderCore::rt_light_to_denoiser() {
    rt::Denoiser* const denoiser = rt_ != nullptr ? renderer_.rt_denoiser() : nullptr;
    if (denoiser == nullptr) {
        return;
    }
    rt::DenoiseGuides guides = denoiser->pending_guides();
    if (!guides.valid) {
        return;
    }
    core::RtLightInput in;
    in.frame_slot = renderer_.frame_slot();
    in.frame_index = frame_index_;
    in.allocate = [this](std::size_t bytes, std::size_t alignment) {
        const UploadRing::Allocation at = renderer_.constant_ring().allocate(bytes, alignment);
        return core::RtUpload{at.cpu, at.gpu};
    };
    const Renderer::RtCommands commands = renderer_.rt_commands_begin();
    in.commands = commands.commands;
    in.descriptors = commands.descriptors;
    bool light = false;
    if (renderer_.rt_scene_color_begin(in.scene)) {
        light = rt_->light_to_denoiser(in, guides);
        renderer_.rt_scene_color_end();
    }
    renderer_.rt_commands_end();
    denoiser->guides(guides);
    renderer_.set_rt_light_back(!light ? rt::LightBack{} : [this, in](void* list, void* descriptors, const rt::ScenePicture& output) mutable {
        in.commands = list;
        in.descriptors = descriptors;
        in.scene = output;
        return rt_ != nullptr && rt_->light_to_scene(in);
    });
}

bool RenderCore::rt_clear_over_in(const NebulaFramePass& pass) const noexcept {
    if (rt_ == nullptr || rt_->frame_clear_picture == nullptr) {
        return false;
    }
    const auto within = [&pass](const std::vector<std::uint32_t>& draws) {
        const auto first = std::lower_bound(draws.begin(), draws.end(), pass.first_item);
        return first != draws.end() && *first < pass.first_item + pass.item_count;
    };
    return within(rt_->frame_hidden_clear) || within(rt_->frame_raster_over);
}

// The scene's opaque draws the tracer places, from the scene's begin to this opaque end: a registered mesh whose structure
// the tracer builds (rt_want), under one matrix of a block the compose pass made for the scene's camera, drawn with depth
// written and no blend. Each becomes an instance the GPU places from the draw's own rows (RtInstanceIn::rows_at) and a
// row of the item table (rt_frame.hlsli kItemBytes). The same mesh under the same rows (a material drawn in two passes)
// is one instance. Returns the light set most of them are lit by (NEBULA_NONE32: none), whose key light is the sun where
// the game names none.
// The particle effects that are lights (the pak's RtEffects.tsv, core::RtEffectTable): each draw of one in the scene
// camera's eye, before the tracer's point or after it (a fire lights the scene whenever its flames are drawn), a lamp
// (RtEmitter kind 2) at its particles' centre, as wide as they spread; its intensity the effect's luminance over the
// faces they show, I = L sum(alpha pi r^2) (cd, r in metres), its colour theirs. A particle's face: its quad's half
// side (kRtParticleQuadHalf times its scale: the shape's a and b are the scale of the game's 50-unit quad, not units),
// a line's half length, a point's kRtParticlePointRadius. Its colour the one the particle shows (particle.hlsl's colour
// modes, the texture at its middle grey: an effect's sprites are intensity maps tinted by prm and env): prm alone gave
// Bonefin's vents, whose orange is their env, white lamps that read teal through the water. Taken as units, every effect's face was a few units across
// and its lamp a fraction of a candela: Bonefin's vents, every torch and fire, lit nothing.
// The particles a mirror shows (rt_reflect.hlsl mirror_sprites): the game draws its effects over the picture, so a
// ray never met them, and a glass floor or a lake showed Rosalina without her bubble (RTQA-024), a torch without its
// flame. Each particle of the scene camera's particle draws: its place in the eye's space, its half side (as the lamps
// take it: rt_effect_lamps), its prm and env colours, its colour mode, whether it adds (the raster's blend: one
// to the destination), its map, and the light its draw gives it (rt_particles.h), all at the picture's own time between
// its two game frames. A ray sees it as a square facing the ray, and finds it through the particles' structure
// (rt_pose_pass.h ParticleQuads), so the frame holds every one the scene draws.
// Its map and alpha as particle.hlsl takes them, from its params row (MaterialConstants row 21: y the alpha mode, z the
// flags): a child particle reads map 1, not map 0 (flags 8); alpha mode 1 is prm's alpha alone, not the map's by it
// (kRtSpriteAlphaPrm); a second map (flags 2, map 3) multiplies colour and alpha, its index in word 6's bits 12-31
// (kRtSpriteHasMask). Map 0 alone, unmasked, Rosalina's bubble's sparkles mirrored as some 25 opaque rainbow squares.
constexpr std::uint32_t kRtSpriteWords = 12u, kRtSpriteAdds = 1u << 8u, kRtSpriteAlphaPrm = 1u << 9u, kRtSpriteHasMask = 1u << 10u,
                        kRtSpriteMist = 1u << 11u;
constexpr std::uint32_t kRtParticleParamsRow = 21u, kRtParticleSubstanceRow = 23u;
static_assert(sizeof(core::RtWalk::MirrorSprite) == kRtSpriteWords * 4u);
// Whether a particle draw's run is of bubbles clear of the water (rt_particles.h rt_run_in_air), its first row in range.
static bool rt_item_in_air(const NebulaFrameList& list, const NebulaFrameItem& item) noexcept {
    return list.instance_rows != nullptr && item.ring_count != 0u &&
           std::uint64_t{item.ring_at} + core::kParticleShapeRows <= list.instance_row_count && core::rt_run_in_air(list.instance_rows[item.ring_at]);
}

void RenderCore::rt_white_reset() noexcept {
    if (rt_ != nullptr) {
        rt_->frame_white.clear();
    }
}

// The frame's lamps on spray at `at` (the eye's space), added to its light from all about (`rows`: substance on). A
// lamp's colour is what a face turned to it takes at its source (rt_emitters.cpp finish), so it goes in as it is.
// Spheres, spots and lit windows; a glowing line's and a searchlight's beam are not counted.
void RenderCore::rt_white_lamps(const float* at, float* rows) const {
    for (const core::RtEmitter& e : rt_->frame_lamps.emitters()) {
        const std::uint32_t kind = e.kind & 0xFFFFu;
        if (kind == core::kRtEmitterStrand || kind == core::kRtEmitterBeam) {
            continue;
        }
        float to[3], far2 = 0.0f;
        for (unsigned c = 0; c < 3u; ++c) {
            to[c] = at[c] - e.centre[c];
            far2 += to[c] * to[c];
        }
        const float reach2 = e.reach * e.reach, near2 = e.radius * e.radius;
        if (!(far2 < reach2) || !(near2 > 0.0f)) {
            continue;
        }
        float cone = 1.0f;
        const bool disc = e.kind == 1u && (e.shape & 7u) == core::kRtShapeDisc;
        if (kind == core::kRtEmitterSpot || disc) {
            float way[3] = {static_cast<float>(e.shape >> 4u & 0x3FFFu) * (2.0f / 16383.0f) - 1.0f,
                            static_cast<float>(e.shape >> 18u) * (2.0f / 16383.0f) - 1.0f, 0.0f};
            way[2] = 1.0f - std::abs(way[0]) - std::abs(way[1]);
            const float fold = std::max(-way[2], 0.0f);
            way[0] += way[0] >= 0.0f ? -fold : fold;
            way[1] += way[1] >= 0.0f ? -fold : fold;
            const float size = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]) * std::sqrt(std::max(far2, 1.0e-4f));
            const float c = (to[0] * way[0] + to[1] * way[1] + to[2] * way[2]) / std::max(size, 1.0e-6f);
            if (disc) {
                cone = (e.shape & core::kRtShapeDiscBoth) != 0u ? std::abs(c) : std::max(c, 0.0f);
            } else {
                const float inner = std::cos(static_cast<float>(e.kind >> 16u & 255u) * core::kRtSpotAngleStep * 0.01745329f);
                const float outer = std::cos(static_cast<float>(e.kind >> 24u) * core::kRtSpotAngleStep * 0.01745329f);
                const float t = std::clamp((c - outer) / std::max(inner - outer, 1.0e-3f), 0.0f, 1.0f);
                cone = t * t * (3.0f - 2.0f * t);
            }
        }
        const float x = far2 / reach2, inside = std::max(1.0f - x * x, 0.0f);
        const float share = near2 / (far2 + near2) * inside * inside * cone * core::rt_white_lamp_share(at, e.centre) * core::kRtWhiteAlbedo;
        for (unsigned c = 0; c < 3u; ++c) {
            rows[12u + c] += std::isfinite(share * e.colour[c]) ? share * e.colour[c] : 0.0f;
        }
    }
}

void RenderCore::rt_white_rows(std::uint32_t index, const float*& rows, std::size_t count, std::vector<float>& lit) const {
    if (rt_ == nullptr || count < kRtParticleSubstanceRow + 4u) {
        return;
    }
    const auto found = std::find_if(rt_->frame_white.begin(), rt_->frame_white.end(), [index](const auto& w) { return w.constants == index; });
    if (found == rt_->frame_white.end()) {
        return;
    }
    lit.assign(rows, rows + count * 4u);
    float* const light = lit.data() + kRtParticleSubstanceRow * 4u;
    core::rt_white_water_rows(light, rt_->sun_traced_world, rt_->light_sun, rt_->light_sky, found->mist);
    rt_white_lamps(found->middle.data(), light);
    rows = lit.data();
}

float RenderCore::rt_draw_off(std::uint32_t index) const noexcept {
    if (rt_ == nullptr) {
        return 0.0f;
    }
    for (const auto& [constants, level] : rt_->frame_off_draws) {
        if (constants == index) {
            return static_cast<float>(level) / 255.0f;
        }
    }
    return 0.0f;
}

void RenderCore::rt_off_rows(std::uint32_t index, const float*& rows, std::vector<float>& own) const {
    const float off = rt_draw_off(index);
    const NebulaFrameConstants& constants = walk_.now->list->constants[index];
    if (!(off > 0.0f) || constants.slot == NEBULA_NONE32) {
        return;
    }
    const std::uint32_t count = constants.vertex_rows + constants.pixel_rows;
    own.assign(rows, rows + std::size_t{count} * 4u);
    core::slate_rows(registries_.slot(constants.slot).sources, count, off, reinterpret_cast<float (*)[4]>(own.data()));
    rows = own.data();
}

void RenderCore::rt_mirror_sprites(const NebulaFrameList& list, const NebulaFramePass& pass, std::uint32_t begin) {
    rt_->frame_sprites.clear();
    rt_->frame_bubble_sprites.clear();
    if (list.instance_rows == nullptr || pass.scene_camera >= walk_cameras_.size()) {
        return;
    }
    const Affine34& eye = walk_cameras_[pass.scene_camera];
    const auto walk_table = [this](std::uint32_t id) {
        gpu::Address lists = 0u;
        std::uint32_t list_first = 0u, list_targets = 0u;
        walk_tables(id, lists, list_first, list_targets);
    };
    for (std::uint32_t p = begin; p < list.pass_count; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (p != begin && draws.kind == NEBULA_PASS_SCENE_BEGIN) {
            break;
        }
        if (draws.kind != NEBULA_PASS_DRAW || draws.layer != NEBULA_LAYER_SCENE || draws.target != 0u) {
            continue;
        }
        for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            if ((item.flags & NEBULA_ITEM_INSTANCES) == 0u || item.mesh != core::kParticleShapeRows || item.block >= list.block_count ||
                list.blocks[item.block].camera != pass.scene_camera ||
                std::uint64_t{item.ring_at} + std::uint64_t{item.ring_count} * core::kParticleShapeRows > list.instance_row_count) {
                continue;
            }
            const std::uint32_t state = registries_.pipeline(item.pipeline).desc.state;
            const core::RtEffect* const effect = core::rt_effect_row(item.source_hash);
            if ((state & kRtColourWrite) == 0u) {
                continue;  // no colour
            }
            // Bubbles that rt_scene_items may take as spheres, which every ray meets: put aside until it has (keep_left_sprites).
            const bool spheres = effect != nullptr && effect->bubble;
            const bool adds = (state & 3u) == NEBULA_BLEND_ADD && (state >> 6u & 15u) == NEBULA_FACTOR_ONE;
            std::uint32_t alpha_mode = 0u, flags = 0u;
            core::RtSpriteLight light;
            const bool white = effect != nullptr && effect->white;
            if (item.constants < list.constants_count && list.constants != nullptr) {
                const NebulaFrameConstants& constants = list.constants[item.constants];
                if (constants.rows != nullptr && constants.vertex_rows + constants.pixel_rows > kRtParticleParamsRow) {
                    const float* const params = constants.rows[kRtParticleParamsRow];
                    alpha_mode = std::isfinite(params[1]) && params[1] > 0.0f ? static_cast<std::uint32_t>(params[1]) : 0u;
                    flags = std::isfinite(params[2]) && params[2] > 0.0f ? static_cast<std::uint32_t>(params[2]) : 0u;
                }
                if (constants.rows != nullptr && constants.vertex_rows + constants.pixel_rows >= kRtParticleSubstanceRow + 4u) {
                    float lit[16];
                    std::memcpy(lit, constants.rows[kRtParticleSubstanceRow], sizeof(lit));
                    if (white) {
                        core::rt_white_water_rows(lit, rt_->sun_traced_world, rt_->light_sun, rt_->light_sky, effect->mist);
                        // Its middle in the eye's space: the lamps about it light it, and the raster draws it by the same.
                        std::array<float, 3> middle{};
                        std::uint32_t n = 0u;
                        for (std::uint32_t k = 0; k < item.ring_count; ++k) {
                            NebulaParticleShape s;
                            std::memcpy(&s, list.instance_rows[item.ring_at + k * core::kParticleShapeRows], sizeof(s));
                            if (!std::isfinite(s.now[0] + s.now[1] + s.now[2])) {
                                continue;
                            }
                            ++n;
                            for (unsigned c = 0; c < 3u; ++c) {
                                const float at = eye[c * 4u] * s.now[0] + eye[c * 4u + 1u] * s.now[1] + eye[c * 4u + 2u] * s.now[2] + eye[c * 4u + 3u];
                                middle[c] += (at - middle[c]) / static_cast<float>(n);
                            }
                        }
                        rt_->frame_white.push_back({item.constants, middle, effect->mist});
                        rt_white_lamps(middle.data(), lit);
                    }
                    light = core::rt_sprite_light(lit, eye.data());
                }
            }
            // A map of the draw's table at `slot`, kRtNoMap where it binds none or a target. The particles' passes are walked
            // after this point: a new effect's table, or one that came back after its idle frames, has no pairs before that,
            // and its particles were mirrored as plain white squares. So it is walked here (rt_draw_maps.h).
            const core::TextureTable& maps = core::rt_walked_table(registries_, item.textures, walk_table);
            const auto map_at = [&](std::uint32_t slot) { return core::rt_table_map(maps, slot, kRtMapIndex, kRtNoMap); };
            const std::uint32_t map = map_at((flags & 8u) != 0u ? 1u : 0u);
            const std::uint32_t mask = (flags & 2u) != 0u ? map_at(3u) : kRtNoMap;
            const std::uint32_t look_bits = (adds ? kRtSpriteAdds : 0u) | (alpha_mode != 0u ? kRtSpriteAlphaPrm : 0u) | (white && effect->mist == core::kRtMistSpray ? kRtSpriteMist : 0u) |
                                            (mask != kRtNoMap ? kRtSpriteHasMask | (mask & kRtMapIndex) << 12u : 0u);
            float middle[3] = {0.0f, 0.0f, 0.0f}, reach = 0.0f;  // the spray's particles in the world
            std::uint32_t flying = 0u;
            for (std::uint32_t k = 0; k < item.ring_count; ++k) {
                NebulaParticleShape s;
                std::memcpy(&s, list.instance_rows[item.ring_at + k * core::kParticleShapeRows], sizeof(s));
                s = core::rt_particle_at(s, walk_.time.t);
                if (white && effect->falls && std::isfinite(s.now[0] + s.now[1] + s.now[2])) {
                    ++flying;
                    for (unsigned c = 0; c < 3u; ++c) {
                        middle[c] += (s.now[c] - middle[c]) / static_cast<float>(flying);
                    }
                    reach = std::max(reach, std::hypot(s.now[0] - middle[0], s.now[1] - middle[1], s.now[2] - middle[2]));
                }
                float r = 0.0f;
                switch (s.kind & 255u) {
                case NEBULA_PARTICLE_WORLD:
                    r = kRtParticleQuadHalf * std::max(std::sqrt(s.a[0] * s.a[0] + s.a[1] * s.a[1] + s.a[2] * s.a[2]),
                                                       std::sqrt(s.b[0] * s.b[0] + s.b[1] * s.b[1] + s.b[2] * s.b[2]));
                    break;
                case NEBULA_PARTICLE_BILLBOARD:
                case NEBULA_PARTICLE_Y_BILLBOARD:
                case NEBULA_PARTICLE_D_BILLBOARD: r = kRtParticleQuadHalf * std::max(std::abs(s.a[0]), std::abs(s.a[1])); break;
                default: continue;  // lines, stripes and points: thin, a mirror shows little of them
                }
                if ((s.prm & 255u) == 0u || !(r > 0.0f) || !std::isfinite(r + s.now[0] + s.now[1] + s.now[2])) {
                    continue;
                }
                float at[3];
                for (unsigned c = 0; c < 3u; ++c) {
                    at[c] = eye[c * 4u] * s.now[0] + eye[c * 4u + 1u] * s.now[1] + eye[c * 4u + 2u] * s.now[2] + eye[c * 4u + 3u];
                }
                core::RtWalk::MirrorSprite sprite{};
                std::memcpy(&sprite.words[0], at, sizeof(at));
                std::memcpy(&sprite.words[3], &r, sizeof(r));
                sprite.words[4] = s.prm;
                if (white && effect->mist == core::kRtMistVeil) {
                    const auto a = static_cast<std::uint32_t>(static_cast<float>(s.prm & 255u) * core::kRtVeilShare + 0.5f);
                    sprite.words[4] = (s.prm & ~255u) | a;
                }
                sprite.words[5] = s.env;
                sprite.words[6] = (s.colour_mode & 255u) | look_bits;
                sprite.words[7] = map;
                std::copy_n(light.words, 4u, &sprite.words[8]);
                if (spheres) {
                    rt_->frame_bubble_sprites.emplace_back(i, sprite);
                } else {
                    rt_->frame_sprites.push_back(sprite);
                }
            }
            // Water in air falls somewhere: its rings run below its middle (rt_sea.hlsli sea_falls).
            if (flying >= 8u) {
                float seen = 0.0f;
                for (unsigned c = 0; c < 3u; ++c) {
                    const float at = eye[c * 4u] * middle[0] + eye[c * 4u + 1u] * middle[1] + eye[c * 4u + 2u] * middle[2] + eye[c * 4u + 3u];
                    seen += at * at;
                }
                rt_->frame_falls.push_back({middle[0], middle[1], middle[2], std::clamp(reach, 60.0f, 600.0f), std::sqrt(seen)});
            }
        }
    }
}

void RenderCore::rt_effect_lamps(const NebulaFrameList& list, const NebulaFramePass& pass, std::uint32_t begin) {
    if (list.instance_rows == nullptr) {
        return;
    }
    for (std::uint32_t p = begin; p < list.pass_count; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (p != begin && draws.kind == NEBULA_PASS_SCENE_BEGIN) {
            break;
        }
        if (draws.kind != NEBULA_PASS_DRAW || draws.layer != NEBULA_LAYER_SCENE || draws.target != 0u) {
            continue;
        }
        for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            if ((item.flags & NEBULA_ITEM_INSTANCES) == 0u || item.mesh != core::kParticleShapeRows || item.block >= list.block_count ||
                list.blocks[item.block].camera != pass.scene_camera ||
                std::uint64_t{item.ring_at} + std::uint64_t{item.ring_count} * core::kParticleShapeRows > list.instance_row_count) {
                continue;
            }
            const core::RtEffect* effect = core::rt_effect_row(item.source_hash);
            if (effect == nullptr || !(effect->luminance > 0.0f)) {
                continue;
            }
            ++rt_->frame_effect_draws;
            double faces = 0.0, centre[3]{}, colour[3]{}, size = 0.0;
            // The sprite's own colour where a particle's colour takes it (colour modes 1-5): its first map's mean
            // (TextureStore::mean_colour), held to the brightness the table's luminance was set by (its brightest
            // channel 0.5, the grey the rows were measured with), so a fire's orange sprite lights orange and a grey
            // sprite as before; 0.5 grey where the map is unknown.
            // A child particle reads map 1 (its params row's flags 8, as particle.hlsl and rt_mirror_sprites read it): by
            // map 0 a child's sparks lit in its parent's colour (C6).
            double sprite[3] = {0.5, 0.5, 0.5};
            if (item.textures != 0u) {
                std::uint32_t particle_flags = 0u;
                if (item.constants < list.constants_count && list.constants != nullptr) {
                    const NebulaFrameConstants& constants = list.constants[item.constants];
                    if (constants.rows != nullptr && constants.vertex_rows + constants.pixel_rows > kRtParticleParamsRow) {
                        const float given = constants.rows[kRtParticleParamsRow][2];
                        particle_flags = std::isfinite(given) && given > 0.0f ? static_cast<std::uint32_t>(given) : 0u;
                    }
                }
                const core::TextureTable& maps = registries_.table(item.textures);
                const std::size_t map = (particle_flags & 8u) != 0u ? 1u : 0u;
                const std::uint32_t mean = maps.list.size() > map ? texture_store_.mean_colour(maps.list[map].texture) : 0u;
                double rgb[3], brightest = 0.0;
                for (unsigned c = 0; c < 3u; ++c) {
                    rgb[c] = static_cast<double>(mean >> (24u - 8u * c) & 255u) / 255.0;
                    brightest = std::max(brightest, rgb[c]);
                }
                if ((mean & 255u) != 0u && brightest > 1.0 / 255.0) {
                    for (unsigned c = 0; c < 3u; ++c) {
                        sprite[c] = 0.5 * rgb[c] / brightest;
                    }
                    ++rt_->frame_effect_sprites;
                }
            }
            const auto shape_of = [&](std::uint32_t k) {
                NebulaParticleShape shape;
                std::memcpy(&shape, list.instance_rows[item.ring_at + k * core::kParticleShapeRows], sizeof(shape));
                return core::rt_particle_at(shape, walk_.time.t);  // where the picture shows it
            };
            const auto face_of = [](const NebulaParticleShape& s, float& r) {
                const auto length3 = [](const float* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
                switch (s.kind & 255u) {
                case NEBULA_PARTICLE_WORLD: r = kRtParticleQuadHalf * std::max(length3(s.a), length3(s.b)); break;
                case NEBULA_PARTICLE_BILLBOARD:
                case NEBULA_PARTICLE_Y_BILLBOARD:
                case NEBULA_PARTICLE_D_BILLBOARD: r = kRtParticleQuadHalf * std::max(std::abs(s.a[0]), std::abs(s.a[1])); break;
                case NEBULA_PARTICLE_LINE:
                case NEBULA_PARTICLE_STRIPE: {
                    const float d[3] = {s.a[0] - s.now[0], s.a[1] - s.now[1], s.a[2] - s.now[2]};
                    r = 0.5f * length3(d);
                    break;
                }
                default: r = kRtParticlePointRadius; break;
                }
                const float alpha = static_cast<float>(s.prm & 255u) / 255.0f;
                const float metres = r / core::kRtUnitsPerMetre;
                const float face = alpha * 3.14159265f * metres * metres;
                return std::isfinite(face + s.now[0] + s.now[1] + s.now[2]) && face > 0.0f ? face : 0.0f;
            };
            std::uint32_t shown = 0u;
            double bright_core[3] = {0.0, 0.0, 0.0};
            const double sprite_top = std::max({sprite[0], sprite[1], sprite[2], 1.0 / 255.0});
            for (std::uint32_t k = 0; k < item.ring_count; ++k) {
                const NebulaParticleShape s = shape_of(k);
                float r = 0.0f;
                const float face = face_of(s, r);
                if (face <= 0.0f) {
                    continue;
                }
                ++shown;
                faces += face;
                size += face * r;
                for (unsigned c = 0; c < 3u; ++c) {
                    centre[c] += face * s.now[c];
                    const double prm = static_cast<double>(s.prm >> (24u - 8u * c) & 255u) / 255.0;
                    const double env = static_cast<double>(s.env >> (24u - 8u * c) & 255u) / 255.0;
                    const double t = sprite[c];
                    // How bright by the map's mean, which hue by its bright core (rt_particle_seen).
                    colour[c] += face * core::rt_particle_seen(s.colour_mode, prm, env, t);
                    bright_core[c] += face * core::rt_lamp_hue(s.colour_mode, prm, env, t, sprite_top);
                }
            }
            rt_->frame_effect_particles += shown;
            // Every draw's lamp: the strongest are kept after the walk (rt_keep_strongest by rt_lamp_score). Stopped
            // here at the list's cap, the first 512 draws in the list's order were kept, the brightest after them lost (C6).
            if (!(faces > 0.0)) {
                continue;
            }
            for (double& c : centre) {
                c /= faces;
            }
            double spread = 0.0;
            for (std::uint32_t k = 0; k < item.ring_count; ++k) {
                const NebulaParticleShape s = shape_of(k);
                float r = 0.0f;
                const float face = face_of(s, r);
                const double d[3] = {s.now[0] - centre[0], s.now[1] - centre[1], s.now[2] - centre[2]};
                spread += face * (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            }
            core::RtLamp lamp;
            // (slot * 31 + part named two draws of one effect alike: slot 1 part 31 and slot 2 part 0)
            lamp.id = core::rt_lamp_id(item.slot, item.generation, item.source_hash, 0x10000000u + item.part);
            double most = 0.0;
            for (unsigned c = 0; c < 3u; ++c) {
                lamp.position[c] = static_cast<float>(centre[c]);
                most = std::max(most, colour[c] / faces);
            }
            if (!(most > 0.0)) {
                continue;
            }
            const double core_most = std::max({bright_core[0], bright_core[1], bright_core[2]});
            double hue[3];
            for (unsigned c = 0; c < 3u; ++c) {
                hue[c] = core_most > 0.0 ? bright_core[c] / core_most : colour[c] / faces / most;
            }
            if (effect->flame) {
                core::rt_pale_cool_flame(hue);
            }
            for (unsigned c = 0; c < 3u; ++c) {
                lamp.colour[c] = static_cast<float>(hue[c]);
            }
            lamp.radius = static_cast<float>(std::max(std::sqrt(spread / faces), size / faces));
            lamp.candela = static_cast<float>(effect->luminance * faces * most);
            lamp.kind = 2u;
            lamp.owned = effect->owned;
            rt_->frame_effect_lamps.push_back(lamp);
        }
    }
}

// The values a material form's draw gives its colour program over the cooked ones (rt_measure.rs program head words
// 5-18): registers C0-C2, constants 0-3, material colours 0-1, the ambient pair, each as the raster's rows take it
// (material_block.h block_value: the draw's own, the instance's, the ambient pair in effect). A block of kRtLiveWords:
// a mask (bit n: value n given), then the values in the head's encoding (a register's channels signed 16 bits in
// 1/255, the others a byte a channel). False, and nothing added, where the draw gives none (its cooked values stand).
// A value nothing in the draw gives is its registered block's (material_form_register: the material's value as the game
// had set it when the form was first drawn, a row the cook only names), as the raster's block takes it (build_block): a
// Star Bit whose colour the game wrote before its form was registered (StarPiece initMaterialColor0) drew that colour in
// the raster and the pak's dark grey in the tracer.
bool RenderCore::rt_program_live(const NebulaFrameList& list, const NebulaFrameItem& item, std::uint32_t light_masks,
                                 std::vector<std::uint32_t>& out) const {
    if (item.constants >= list.constants_count) {
        return false;
    }
    const NebulaFrameConstants& constants = list.constants[item.constants];
    if (constants.rows != nullptr || constants.slot == NEBULA_NONE32) {
        return false;
    }
    const core::StaticSlot& base = registries_.slot(constants.slot);
    const std::uint32_t base_rows = constants.vertex_rows + constants.pixel_rows;
    const bool registered = base.cpu != nullptr && base.sources != nullptr && base_rows != 0u;
    if (!registered && constants.instance == NEBULA_NONE32 && constants.ambient == NEBULA_NONE32 && constants.source_count == 0u) {
        return false;
    }
    // The registered row of a named value the game set (not one the cook fixed at load: that is the cooked value). Not
    // the ambient pair: its registered rows are zeros (the list's pair goes over them, nebula_model.h CROW).
    const auto registered_value = [&](std::uint8_t source, std::uint32_t index) -> const float* {
        if (source == NEBULA_SOURCE_AMBIENT) {
            return nullptr;
        }
        for (std::uint32_t r = 0; registered && r < base_rows; ++r) {
            const NebulaModelRowSource& s = base.sources[r];
            if (s.source == source && s.index == index && s.part == 0u && (s.flags & NEBULA_SOURCE_AT_LOAD) == 0u) {
                return base.cpu + std::size_t{r} * 4u;
            }
        }
        return nullptr;
    };
    core::BlockValues values;
    values.instance = constants.instance != NEBULA_NONE32 ? material_instances_.at(constants.instance, walk_.now->serial) : nullptr;
    values.ambient = constants.ambient != NEBULA_NONE32 && constants.ambient < list.ambient_count
                         ? list.ambients + std::size_t{constants.ambient} * 2u
                         : nullptr;
    values.sources = constants.sources;
    values.source_count = constants.source_count;
    values.source_values = list.source_values;
    values.source_value_count = list.source_value_count;
    struct Named {
        std::uint8_t source;
        std::uint32_t index;
    };
    static constexpr Named kNamed[11] = {{NEBULA_SOURCE_REGISTER, 0u},       {NEBULA_SOURCE_REGISTER, 1u},
                                         {NEBULA_SOURCE_REGISTER, 2u},       {NEBULA_SOURCE_CONSTANT, 0u},
                                         {NEBULA_SOURCE_CONSTANT, 1u},       {NEBULA_SOURCE_CONSTANT, 2u},
                                         {NEBULA_SOURCE_CONSTANT, 3u},       {NEBULA_SOURCE_MATERIAL_COLOR, 0u},
                                         {NEBULA_SOURCE_MATERIAL_COLOR, 1u}, {NEBULA_SOURCE_AMBIENT, 0u},
                                         {NEBULA_SOURCE_AMBIENT, 1u}};
    std::uint32_t block[kRtLiveWords]{};
    const auto byte = [](float v) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(std::isfinite(v) ? v : 0.0f, 0.0f, 1.0f) * 255.0f));
    };
    const auto half = [](float v) {
        const long n = std::lround(std::clamp(std::isfinite(v) ? v : 0.0f, -1024.0f / 255.0f, 1023.0f / 255.0f) * 255.0f);
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(static_cast<std::int16_t>(n)));
    };
    for (std::uint32_t n = 0; n < 11u; ++n) {
        NebulaModelRowSource named{};
        named.source = kNamed[n].source;
        named.rows = 1u;
        named.index = kNamed[n].index;
        const float* v = core::block_value(named, values);
        if (v == nullptr) {
            v = registered_value(kNamed[n].source, kNamed[n].index);
        }
        if (v == nullptr) {
            continue;
        }
        block[0] |= 1u << n;
        if (n < 3u) {
            block[1u + n * 2u] = half(v[0]) | half(v[1]) << 16u;
            block[2u + n * 2u] = half(v[2]) | half(v[3]) << 16u;
        } else {
            block[7u + (n - 3u)] = byte(v[0]) | byte(v[1]) << 8u | byte(v[2]) << 16u | byte(v[3]) << 24u;
        }
    }
    // Word 15 (mask bit 11): the lights of its lit alpha channels, ALPHA0's mask (MATL light_masks[1]) in bits 0-7 and
    // ALPHA1's ([3]) in 8-15, bit 16 set: given. The tracer lights each channel as GX does, by each of those lights of
    // the draw's set at the hit (rt_common.hlsli rt_set_alpha: its facing and attenuation; the set's lights in t2). Summed
    // over the whole set under full light, the Observatory's floor at 0 Grand Stars (StoneWallMat_v: 1.4 (1 - RASA), its
    // ALPHA0 lit by light 2 alone, a light at the eye) read 1 and went black, where the game greys the faces the eye sees
    // at a slant (RTQA-021).
    if (item.light_set < list.light_set_count && item.light_set < kRtLightSetsMost) {
        block[0] |= 1u << 11u;
        block[15] = (light_masks >> 8u & 255u) | (light_masks >> 24u & 255u) << 8u | 1u << 16u;
    }
    if (block[0] == 0u) {
        return false;
    }
    out.insert(out.end(), std::begin(block), std::end(block));
    return true;
}

namespace {

// A coordinate's matrix rows (program.hlsli: a coordinate's rows at ROW_COORD + 3c, CROW's NEBULA_SOURCE_COORD) as the
// draw's rows hold them, `parts` of them (2 or 3) into `matrix`; false where the draw names fewer or one is not finite.
bool coordinate_rows(const NebulaModelRowSource* sources, std::uint32_t count, const float* rows, std::uint32_t coord,
                     std::uint32_t parts, float (&matrix)[3][4]) {
    std::uint32_t found = 0u;
    for (std::uint32_t k = 0; k < count; ++k) {
        const NebulaModelRowSource& s = sources[k];
        if (s.source != NEBULA_SOURCE_COORD || s.index != coord || s.rows != 3u || s.part >= parts) {
            continue;
        }
        std::memcpy(matrix[s.part], rows + std::size_t{k} * 4u, sizeof(matrix[0]));
        found |= 1u << s.part;
    }
    if (found != (1u << parts) - 1u) {
        return false;
    }
    for (std::uint32_t p = 0; p < parts; ++p) {
        for (const float v : matrix[p]) {
            if (!std::isfinite(v)) {
                return false;
            }
        }
    }
    return true;
}

// The scale a map read through coordinate `coord` takes where the coordinate is shared by maps of other sizes, as the
// raster's program reads it (programs.rs sample_coord): the coordinate is scaled for one map (its scale row's xy, that
// map's size) and read in another's (its own row's zw): (uv x xy) / zw. NEBULA_SOURCE_MAP_SIZE rows, index the
// coordinate or the map; 1 1 where the draw names neither (a coordinate one map reads is read as it is). Honeyhive's
// and Reverse's falls read their Fall map and their warp map through one coordinate: by the coordinate alone the warp
// map was read at the Fall map's scale, its offsets changing several times as fast, and the broad bands the game draws
// came apart in fine streaks.
void map_scale(const NebulaModelRowSource* sources, std::uint32_t count, const float* rows, std::uint32_t coord, std::uint32_t map,
               float (&out)[2]) {
    out[0] = out[1] = 1.0f;
    const float* scaled = nullptr;
    const float* own = nullptr;
    for (std::uint32_t k = 0; k < count; ++k) {
        const NebulaModelRowSource& s = sources[k];
        if (s.source != NEBULA_SOURCE_MAP_SIZE) {
            continue;
        }
        if (s.index == coord) {
            scaled = rows + std::size_t{k} * 4u;
        }
        if (s.index == map) {
            own = rows + std::size_t{k} * 4u;
        }
    }
    if (scaled == nullptr || own == nullptr) {
        return;
    }
    for (unsigned c = 0; c < 2u; ++c) {
        const float r = scaled[c] / own[2u + c];
        out[c] = std::isfinite(r) && r > 1.0f / 1024.0f && r < 1024.0f ? r : 1.0f;
    }
}

// A map's place in the draw's texture table (its material's map n), 0xFF where the table does not list it.
std::uint32_t table_slot(core::Registries& registries, const NebulaFrameItem& item, std::uint32_t texture) {
    const core::TextureTable& table = registries.table(item.textures);
    for (std::uint32_t n = 0; n < table.count && std::size_t{n} * 2u + 1u < table.list_pairs.size(); ++n) {
        if (table.list_pairs[std::size_t{n} * 2u] == texture) {
            return n;
        }
    }
    return 0xFFu;
}

// A warp matrix's two rows (NEBULA_SOURCE_WARP: index the matrix, part its row) as the draw's rows hold them, into
// `matrix`; false where the draw names fewer or one is not finite.
bool warp_matrix_rows(const NebulaModelRowSource* sources, std::uint32_t count, const float* rows, std::uint32_t matrix,
                      float (&out)[2][4]) {
    std::uint32_t found = 0u;
    for (std::uint32_t k = 0; k < count; ++k) {
        const NebulaModelRowSource& s = sources[k];
        if (s.source != NEBULA_SOURCE_WARP || s.index != matrix || s.part >= 2u) {
            continue;
        }
        std::memcpy(out[s.part], rows + std::size_t{k} * 4u, sizeof(out[0]));
        found |= 1u << s.part;
    }
    if (found != 3u) {
        return false;
    }
    for (const auto& row : out) {
        for (const float v : row) {
            if (!std::isfinite(v)) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

// A draw's fog as its pixel program lays it over its colour (programs.rs fog_lines; program.hlsli fog_amount, its
// curves, program_fog_curve): the rows its form names NEBULA_SOURCE_FOG (start, end, near, far) and
// NEBULA_SOURCE_FOG_COLOR (its colour, w its type: 2-7 by the eye's depth, 10-15 orthographic; Material.cpp setFog
// gives 2), as this walk's t has them (an anchored fog's range resolved, R5.6), a block of kRtFogWords. Traced in place
// of the draw, what the game shows of it lost the fog: Hell Prominence's orange haze over its ground (olive under it)
// went, the ground grey-brown. False where its form has no fog (no such rows, type 0).
bool RenderCore::rt_fog(const NebulaFrameList& list, const NebulaFrameItem& item, std::vector<std::uint32_t>& out) {
    if (item.constants >= list.constants_count) {
        return false;
    }
    const NebulaFrameConstants& constants = list.constants[item.constants];
    if (constants.rows != nullptr || constants.slot == NEBULA_NONE32) {
        return false;
    }
    const NebulaModelRowSource* sources = registries_.slot(constants.slot).sources;
    if (sources == nullptr) {
        return false;
    }
    const std::uint32_t count = constants.vertex_rows + constants.pixel_rows;
    std::uint32_t range_row = NEBULA_NONE32, colour_row = NEBULA_NONE32;
    for (std::uint32_t k = 0; k < count; ++k) {
        if (sources[k].source == NEBULA_SOURCE_FOG && range_row == NEBULA_NONE32) {
            range_row = k;
        } else if (sources[k].source == NEBULA_SOURCE_FOG_COLOR && colour_row == NEBULA_NONE32) {
            colour_row = k;
        }
    }
    if (range_row == NEBULA_NONE32 || colour_row == NEBULA_NONE32) {
        return false;
    }
    walk_material_settle(item.constants);
    const float* rows = walk_material_rows(item.constants);
    if (rows == nullptr) {
        return false;
    }
    const float* range = rows + std::size_t{range_row} * 4u;
    const float* colour = rows + std::size_t{colour_row} * 4u;
    if (!std::isfinite(colour[3]) || colour[3] < 1.5f || colour[3] > 15.5f) {
        return false;
    }
    const auto type = static_cast<std::uint32_t>(std::lround(colour[3]));
    if ((type & 7u) < 2u) {
        return false;
    }
    std::uint32_t block[kRtFogWords]{};
    for (unsigned i = 0; i < 4u; ++i) {
        if (!std::isfinite(range[i])) {
            return false;
        }
        std::memcpy(&block[i], &range[i], sizeof(float));
    }
    const auto byte = [](float v) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(std::isfinite(v) ? v : 0.0f, 0.0f, 1.0f) * 255.0f));
    };
    block[4] = byte(colour[0]) | byte(colour[1]) << 8u | byte(colour[2]) << 16u | type << 24u;
    // Word 5: a fog anchored at the model is the draw's own colour (the player's blinks, PlayerModel.cpp), no scene's: the
    // traced picture takes it too (rt_common.hlsli rt_fog_own).
    block[5] = core::fog_anchor(constants.sources, constants.source_count, list.source_values, list.source_value_count) != nullptr
                   ? 1u
                   : 0u;
    out.insert(out.end(), std::begin(block), std::end(block));
    return true;
}

// A draw's coordinates as its vertex program makes them, for the tracer, a block of kRtEnvironmentWords: the painted
// reflection's map's slot among the renderer's textures, what its coordinate reads (RtLook::env_space), the map's
// addressing (DrawMap::environment_wrap), which rows follow (kRtCoord*), the painted reflection's coordinate's three
// matrix rows (rt_reflect.hlsl environment_seen; the third (0, 0, 0, 1) for a two-row coordinate), then the colour map's
// coordinate's two (rt_common.hlsli rt_base_coordinate: the mesh's first coordinate through them, as program.hlsli makes
// it: a scrolling fall's streaks, a lava's flow). The rows are the draw's at this walk's t (walk_material_rows: the
// game's matrix, a turned billboard's, one moving between two steps). GX's environment modes make the matrix from the
// game's SRT and effect matrix (MaterialSources.cpp CoordMatrix::make): Battlerock's swirl turns in it. False where the
// draw's block names neither's rows.
bool RenderCore::rt_coordinates(const NebulaFrameList& list, const NebulaFrameItem& item, std::uint32_t colour, std::uint32_t base, std::uint32_t map,
                                std::uint32_t wrap, const core::RtLook& look, bool lit_by_place, std::vector<std::uint32_t>& out) {
    const bool environment = map != kRtNoMap && look.env_coord != 0u;
    if (item.constants >= list.constants_count ||
        (!environment && base == 0u && look.warp_coord == 0u && look.other_coord == 0u && !lit_by_place)) {
        return false;
    }
    const NebulaFrameConstants& constants = list.constants[item.constants];
    if (constants.rows != nullptr || constants.slot == NEBULA_NONE32) {
        return false;
    }
    const NebulaModelRowSource* sources = registries_.slot(constants.slot).sources;
    if (sources == nullptr) {
        return false;
    }
    walk_material_settle(item.constants);
    const float* rows = walk_material_rows(item.constants);
    std::uint32_t block[kRtEnvironmentWords]{};
    float env_rows[3][4] = {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
    if (environment && coordinate_rows(sources, constants.vertex_rows, rows, look.env_coord - 1u, (look.env_space & 4u) != 0u ? 3u : 2u, env_rows)) {
        block[0] = map;
        block[1] = look.env_space;
        block[2] = wrap;
        block[3] |= kRtCoordEnvironment;
        std::memcpy(&block[4], env_rows, sizeof(env_rows));
    }
    // Each read's scale where its coordinate is shared by maps of other sizes (map_scale), folded into its rows.
    const std::uint32_t all_rows = constants.vertex_rows + constants.pixel_rows;
    float base_rows[3][4]{};
    if (base != 0u && coordinate_rows(sources, constants.vertex_rows, rows, base - 1u, 2u, base_rows)) {
        float scale[2];
        map_scale(sources, all_rows, rows, base - 1u, table_slot(registries_, item, colour), scale);
        for (unsigned r = 0; r < 2u; ++r) {
            for (float& v : base_rows[r]) {
                v *= scale[r];
            }
        }
        // The mesh's own coordinate as it is (most draws' whose file has no matrix for it) needs no rows.
        constexpr float kOwn[2][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}};
        if (!std::equal(&base_rows[0][0], &base_rows[0][0] + 8, &kOwn[0][0])) {
            block[3] |= kRtCoordBase;
            std::memcpy(&block[16], base_rows, 2u * sizeof(base_rows[0]));
        }
    }
    // Its colour map's warp (RtLook::warp_coord; rt_common.hlsli rt_warp_coordinate): its warp map's coordinate's two
    // rows as the draw moves them (words 24-31), and its warp matrix's as the draw gives it (words 32-39; the cooked
    // block's where it names none). A warp map read through the mesh's own coordinate needs no rows.
    if (look.warp_coord != 0u) {
        block[3] |= kRtCoordWarp;
        float warp_rows[3][4]{};
        float scale[2];
        map_scale(sources, all_rows, rows, look.warp_coord - 1u, look.warp_map, scale);
        const bool moved = coordinate_rows(sources, constants.vertex_rows, rows, look.warp_coord - 1u, 2u, warp_rows);
        if (!moved) {  // the mesh's own coordinate (rt_measure.rs RTMT_WARP_OWN_COORD): rows only where it is scaled
            warp_rows[0][0] = warp_rows[1][1] = 1.0f;
        }
        if (moved || scale[0] != 1.0f || scale[1] != 1.0f) {
            for (unsigned r = 0; r < 2u; ++r) {
                for (float& v : warp_rows[r]) {
                    v *= scale[r];
                }
            }
            block[3] |= kRtCoordWarpRows;
            std::memcpy(&block[24], warp_rows, 2u * sizeof(warp_rows[0]));
        }
        float matrix[2][4]{};
        if (look.warp_matrix != 0u && warp_matrix_rows(sources, constants.vertex_rows + constants.pixel_rows, rows, look.warp_matrix - 1u, matrix)) {
            block[3] |= kRtCoordWarpMatrix;
            std::memcpy(&block[32], matrix, sizeof(matrix));
        }
    }
    // Its program's other coordinate (RtLook::other_coord; rt_common.hlsli rt_other_coordinate): its two rows as the draw
    // moves them (words 40-47), the identity where it is the mesh's own; none where the draw gives none (its maps their
    // means, as before).
    if (look.other_coord != 0u) {
        float other_rows[3][4]{};
        // One with no matrix in the file has rows too: an animation may give it one.
        const bool moved = coordinate_rows(sources, constants.vertex_rows, rows, look.other_coord - 1u, 2u, other_rows);
        if (!moved && look.other_own) {
            std::memset(other_rows, 0, sizeof(other_rows));
            other_rows[0][0] = other_rows[1][1] = 1.0f;
        }
        if (moved || look.other_own) {
            block[3] |= kRtCoordOtherRows;
            std::memcpy(&block[40], other_rows, 2u * sizeof(other_rows[0]));
        }
    }
    // A light laid by the place in the world (`lit_by_place`: its record's emission map; rt_map_places.h): that coordinate's rows, which
    // take the world's place as the vertex program gives it (program.hlsli world_position). They follow the thing: the game makes them
    // from its own matrix, so the heat on a stone stays at the lava's height over the stone as it sinks.
    if (lit_by_place && look.place_coord != 0u) {
        float rows_of[3][4]{};
        float place[2][4];
        if (coordinate_rows(sources, constants.vertex_rows, rows, look.place_coord - 1u, 3u, rows_of) && core::rt_place_rows(rows_of, place)) {
            block[3] |= kRtCoordPlace;
            std::memcpy(&block[48], place, sizeof(place));
        }
    }
    if (block[3] == 0u) {
        return false;
    }
    out.insert(out.end(), std::begin(block), std::end(block));
    return true;
}

void RenderCore::rt_scene_items(const NebulaFramePass& pass, core::RtFrameInput& in) {
    const NebulaFrameList& list = *walk_.now->list;
    const std::vector<std::uint32_t>& numbers = rt_->block_numbers.of;
    std::vector<std::uint32_t>& items = rt_->frame_items;
    std::vector<core::RtInstanceIn>& instances = rt_->frame_instances;
    std::vector<std::uint32_t>& live = rt_->frame_program_live;
    std::vector<std::uint32_t> record_live;
    std::vector<std::uint32_t>& environments = rt_->frame_environments;
    std::vector<std::uint32_t>& seas = rt_->frame_seas;
    seas.clear();
    std::vector<std::uint32_t>& fogs = rt_->frame_fogs;
    fogs.clear();
    rt_->frame_sea_items.clear();
    items.clear();
    live.clear();
    rt_->frame_item_names.clear();
    const bool census = rt_count_items();
    environments.clear();
    rt_->frame_records.clear();
    instances.clear();
    rt_->frame_skins.clear();
    rt_->frame_skin_draws.clear();
    rt_->frame_pose_tables.clear();
    rt_->frame_player_draws = 0u;
    rt_->frame_player_placed = 0u;
    rt_->frame_cutouts = 0u;
    rt_->frame_blended = 0u;
    rt_->frame_site_water = 0u;
    rt_->frame_site_solid = 0u;
    rt_->frame_bubble_draws = rt_->frame_bubbles = rt_->frame_bubbles_left = 0u;
    rt_->frame_framed_glass = 0u;
    rt_->frame_water_words.clear();
    rt_->frame_water_parts.clear();
    rt_->frame_clear_draws.clear();
    rt_->frame_later_solids.clear();
    rt_->frame_water_drawn = false;
    rt_->frame_water_clear = false;
    rt_->frame_falls.clear();
    rt_->frame_hidden_traced.clear();
    rt_->frame_fur_shapes.clear();
    rt_->frame_furred = 0u;
    rt_->frame_lenses.clear();
    rt_->frame_lens_draws = 0u;
    std::fill(std::begin(rt_->frame_left), std::end(rt_->frame_left), 0u);
    rt_->frame_arena_full = 0u;
    rt_->frame_raster_opaque = 0u;
    rt_->frame_domes = 0u;
    rt_->frame_glow_lamps.clear();
    rt_->frame_glow_candidates.clear();
    rt_->frame_glow_bodies.clear();
    rt_->frame_effect_lamps.clear();
    rt_->frame_glow_unshadowed = rt_->frame_effect_sprites = rt_->frame_glow_cones = 0u;
    rt_->frame_glow_draws = rt_->frame_glow_chains = rt_->frame_glow_skinned = rt_->frame_effect_draws = rt_->frame_effect_particles = 0u;
    rt_->frame_looks = 0u;
    std::fill_n(rt_->frame_painted, 3u, 0u);
    rt_->frame_seen.clear();
    rt_->frame_seen_items.clear();
    rt_->item_changes.begin(walk_.now->serial);
    rt_->frame_vis_items.assign(list.item_count, 0u);
    rt_->frame_water_slots.clear();
    rt_->frame_cutout_states = 0u;
    rt_->frame_far_glow = false;
    // Matter Splatter's clip areas (ClipArea, ClipAreaDrop: the paint that shows the hidden platforms): the game draws
    // each volume as its unit model (a sphere 100 units across, a box) under its world matrix into the stencil, and
    // FallOutFieldDraw fills black over the clipped map parts outside them. Where the fill is drawn this frame, each
    // volume is listed for the rays in the eye's space, its model's box made the unit shape, and the clipped map parts
    // are met only inside one (rt_common.hlsli clip_shows); a part met everywhere cast shadows and showed in
    // reflections where the game shows nothing.
    rt_->frame_clip_active = false;
    rt_->frame_clip_words.clear();
    rt_->frame_clip_edge_key = 0u;
    rt_->frame_target_reads.clear();
    {
        Affine34 world_from_eye{};
        for (unsigned r = 0; r < 3u; ++r) {
            for (unsigned c = 0; c < 4u; ++c) {
                world_from_eye[r * 4u + c] = in.world_from_eye[r][c];
            }
        }
        for (std::uint32_t p = 0; p < list.pass_count; ++p) {
            const NebulaFramePass& draws = list.passes[p];
            if (draws.kind != NEBULA_PASS_DRAW) {
                continue;
            }
            for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
                const NebulaFrameItem& item = list.items[i];
                const std::uint32_t category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
                if (category == kRtCategoryClipFill) {
                    rt_->frame_clip_active = true;
                    // The glow along the paint's edge: FallOutFieldDraw draws its blurred edge picture over the frame in
                    // the edge mode, by its alpha, then fills over the map parts outside the paint and pushes their
                    // depth behind everything, so the glow stays on the parts the paint shows, along its border and
                    // their outline. The picture's target and the edge colour (its second constant row) for rt_apply,
                    // which lays it on the parts the clip areas show; replayed over the frame it tinted the whole of it.
                    const std::uint32_t state = registries_.pipeline(item.pipeline).desc.state;
                    if (draws.target == 0u && (state & kRtBlendBits) != 0u && item.textures != 0u && item.constants < list.constants_count) {
                        const NebulaFrameConstants& constants = list.constants[item.constants];
                        const core::TextureTable& table = registries_.table(item.textures);
                        if (constants.rows != nullptr && constants.vertex_rows + constants.pixel_rows >= 3u &&
                            constants.rows[2][0] == kRtImageEffectEdge && !table.list.empty() && table.list[0].texture != 0u &&
                            std::isfinite(constants.rows[1][0] + constants.rows[1][1] + constants.rows[1][2] + constants.rows[1][3])) {
                            rt_->frame_clip_edge_key = table.list[0].texture;
                            std::copy_n(constants.rows[1], 4u, rt_->frame_clip_edge);
                        }
                    }
                    continue;
                }
                if (category != kRtCategoryClipArea || rt_->frame_clip_words.size() >= kRtClipsMost * kRtClipWords ||
                    item.mesh >= registries_.mesh_count()) {
                    continue;
                }
                const NebulaFrameBlock& block = list.blocks[item.block];
                if (block.calc_mode != 0u || block.joints == nullptr || item.matrix >= block.joint_count) {
                    continue;
                }
                const core::GpuMesh& mesh = registries_.mesh(item.mesh);
                Affine34 world_from_local{};
                std::copy_n(&block.joints[3u * item.matrix][0], 12u, world_from_local.begin());
                Affine34 local_from_world{};
                if (!affine_inverse(world_from_local, local_from_world)) {
                    continue;
                }
                Affine34 unit_from_eye = affine_multiply(local_from_world, world_from_eye);
                bool flat = false;
                for (unsigned r = 0; r < 3u; ++r) {
                    const float half = 0.5f * (mesh.max[r] - mesh.min[r]);
                    const float middle = 0.5f * (mesh.max[r] + mesh.min[r]);
                    flat |= !(half > 1e-3f);
                    for (unsigned c = 0; c < 4u; ++c) {
                        unit_from_eye[r * 4u + c] = (unit_from_eye[r * 4u + c] - (c == 3u ? middle : 0.0f)) / std::max(half, 1e-3f);
                    }
                }
                if (flat) {
                    continue;
                }
                std::uint32_t words[kRtClipWords]{};
                std::memcpy(words, unit_from_eye.data(), sizeof(float) * 12u);
                words[12] = mesh.vertex_count > kRtClipBoxVertices ? 0u : 1u;  // clip_shows: 0 a sphere, 1 a box
                rt_->frame_clip_words.insert(rt_->frame_clip_words.end(), std::begin(words), std::end(words));
            }
        }
    }
    std::fill_n(in.clip, 4u, 0u);
    rt_->frame_area_lights = 0u;
    rt_->frame_area_reach = -1.0f;
    if (!walk_.compose_gpu || walk_.rows_address == 0u) {
        return;  // the frame's rows are zeros (no compose pass): nothing to place
    }
    // The frame's rows: the matrix ring from its base (rows are counted from there).
    UploadRing& ring = renderer_.matrix_ring();
    std::uint32_t rows_offset = 0u;
    in.mesh[rt::kPassMeshArenas] = rt_->backend().view_of(walk_.rows_address, ring.total_bytes(), rows_offset);
    in.mesh_at[rt::kPassMeshArenas] = rows_offset;
    // The arenas the items' meshes lie in, up to the eight the passes bind; a mesh of another is placed, but its surface
    // is the depth's (kMeshNone).
    std::uint32_t arena_of_slot[rt::kPassMeshArenas];
    gpu::Address arena_base[rt::kPassMeshArenas]{};
    std::uint32_t arenas = 0u;
    const auto slot_of = [&](std::uint32_t arena, gpu::Address& base) -> std::uint32_t {
        for (std::uint32_t s = 0; s < arenas; ++s) {
            if (arena_of_slot[s] == arena) {
                base = arena_base[s];
                return s;
            }
        }
        std::size_t bytes = 0u;
        if (arenas == rt::kPassMeshArenas) {
            ++rt_->frame_arena_full;
            return kRtMeshNone;
        }
        if (!registries_.arena_memory(arena, base, bytes) || bytes == 0u) {
            return kRtMeshNone;
        }
        std::uint32_t offset = 0u;
        in.mesh[arenas] = rt_->backend().view_of(base, bytes, offset);
        in.mesh_at[arenas] = offset;
        arena_of_slot[arenas] = arena;
        arena_base[arenas] = base;
        return arenas++;
    };

    std::uint32_t begin = static_cast<std::uint32_t>(&pass - list.passes);
    while (begin > 0u && list.passes[begin].kind != NEBULA_PASS_SCENE_BEGIN) {
        --begin;
    }
    const auto player = item_is_player;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (draws.kind == NEBULA_PASS_DRAW && draws.layer == NEBULA_LAYER_SCENE && draws.target == 0u) {
            for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
                rt_->frame_player_draws += player(list.items[i]) ? 1u : 0u;
            }
        }
    }
    // The opaque scene draws after the tracer's point: drawn by the game over the traced picture, in the traced scene as
    // solids (below; counted for the audit; under rt-items named, their material and category, when the list changes).
    std::string later_names;
    for (std::uint32_t p = static_cast<std::uint32_t>(&pass - list.passes) + 1u; p < list.pass_count; ++p) {
        const NebulaFramePass& later = list.passes[p];
        if (later.kind == NEBULA_PASS_SCENE_BEGIN) {
            break;
        }
        if (later.kind == NEBULA_PASS_DRAW && later.layer == NEBULA_LAYER_SCENE && later.target == 0u) {
            for (std::uint32_t i = later.first_item; i < later.first_item + later.item_count; ++i) {
                const std::uint32_t state = registries_.pipeline(list.items[i].pipeline).desc.state;
                const bool opaque = (state & kRtBlendBits) == 0u && (state & kRtDepthWrite) != 0u && !rt_early_item(i);
                rt_->frame_left[4] += opaque ? 1u : 0u;
                if (opaque && rt_count_items()) {
                    const NebulaFrameItem& item = list.items[i];
                    std::string name = "(the frame's own vertices)";
                    if ((item.flags & kRtItemNotPlaced) == 0u) {
                        const core::GpuMesh& mesh = registries_.mesh(item.mesh);
                        const core::GpuModel* const model = mesh.material != NEBULA_MODEL_NONE ? &registries_.model(mesh.model) : nullptr;
                        name = model != nullptr && mesh.material < model->material_names.size() && !model->material_names[mesh.material].empty()
                                   ? model->material_names[mesh.material]
                                   : std::string("(no name)");
                        name += " (model " + std::to_string(mesh.model) + ")";
                    }
                    name += " category " + std::to_string((item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT);
                    later_names += later_names.empty() ? name : "; " + name;
                }
            }
        }
    }
    if (later_names != rt_->later_told) {
        rt_->later_told = later_names;
        if (!later_names.empty()) {
            std::fprintf(stderr, "[rt] frame %llu: opaque draws after the tracer's point: %s\n",
                         static_cast<unsigned long long>(frame_index_), later_names.c_str());
        }
    }
    rt_effect_lamps(list, pass, begin);
    rt_mirror_sprites(list, pass, begin);
    // The particles' structure (RtWalk::pose_particles: the mirror sprites as quads facing the eye) in the scene as one
    // item of its own: no mesh the tracer reads, no map, untinted; its instance takes kMaskParticles alone.
    rt_->frame_particles_item = core::RtWalk::kNoParticlesItem;
    if (!(rt_->frame_sprites.empty() && rt_->frame_bubble_sprites.empty()) && items.size() / core::kRtItemWords < rt::kItemsMost) {
        rt_->frame_particles_item = static_cast<std::uint32_t>(items.size() / core::kRtItemWords);
        std::uint32_t words[core::kRtItemWords]{};
        words[1] = kRtItemSurface | kRtItemDynamic;
        words[2] = kRtMeshNone;
        words[8] = kRtNoMap;
        words[12] = 0x00FFFFFFu;
        words[20] = kRtNoMap;
        words[23] = 255u;
        items.insert(items.end(), std::begin(words), std::end(words));
        if (census) {
            rt_->frame_item_names.emplace_back("particle quads (" + std::to_string(rt_->frame_sprites.size()) + " mirror sprites)");
        }
    }
    const std::uint32_t base = walk_.rows_base;
    // The scene's draws to its end: the opaque ones (up to the tracer's point what the depth holds; after it solids the
    // rays meet), and the blended ones (glass, water, a translucent sheet) wherever they are drawn, the second layer a ray
    // passes through (kMaskBlended: rt_common.hlsli let_through_from, rt_shade.hlsli, rt_transmit.hlsl).
    const auto tracer_at = static_cast<std::uint32_t>(&pass - list.passes);
    std::string later_reads;  // rt-items: what a ray reads on the opaque draws after the point (below)
    std::uint32_t glow_shapes_told = 0u;  // rt-items: the glowing draws' shape lines told this frame
    if (rt_->bubble_spheres[0].empty()) {
        for (unsigned cuts = 0; cuts < rt_->bubble_spheres.size(); ++cuts) {
            rt_->bubble_spheres[cuts] = core::rt_sphere_corners(cuts);
        }
    }
    // rt-items: the scene's draws the tracer leaves out, by name and why (a draw of another target or layer, a glow, a
    // shadow drawn by hand, another camera's, a mesh with no structure): what a picture misses that the game draws.
    std::string left_names;
    std::uint32_t left_told = 0u;
    const auto tell_left = [&](const NebulaFrameItem& left, const char* why) {
        if (!census || left_told >= 64u || left.mesh == 0u) {
            return;
        }
        const core::GpuMesh& m = registries_.mesh(left.mesh);
        const core::GpuModel* const model = m.material != NEBULA_MODEL_NONE ? &registries_.model(m.model) : nullptr;
        std::string name = model != nullptr && m.material < model->material_names.size() ? model->material_names[m.material] : "(no name)";
        name += " (";
        name += why;
        name += ", category " + std::to_string((left.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT) + ")";
        if (left_names.find(name) == std::string::npos) {
            left_names += left_names.empty() ? name : "; " + name;
            ++left_told;
        }
    };
    // The shapes the game draws fur over (FurCtrl::drawFur's shells: NEBULA_SHADER_FUR, the shape in their part): the
    // shells stay the raster's, drawn over the traced picture (core::rt_held_over); the skin between them is lit as the
    // strands about it are (rt_fur.hlsli).
    for (std::uint32_t p = begin; p < list.pass_count; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (draws.kind != NEBULA_PASS_DRAW || draws.layer != NEBULA_LAYER_SCENE) {
            continue;
        }
        for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            const std::uint64_t vertex = registries_.pipeline(item.pipeline).desc.vertex;
            std::uint32_t shape = 0u;
            if (item.slot != 0u && program_written(vertex) && rt_site_shader(vertex) == NEBULA_SHADER_FUR &&
                core::rt_fur_shape(item.part, shape)) {
                rt_->frame_fur_shapes.push_back(core::rt_fur_key(item.slot, shape));
            }
        }
    }
    std::sort(rt_->frame_fur_shapes.begin(), rt_->frame_fur_shapes.end());
    rt_->frame_fur_shapes.erase(std::unique(rt_->frame_fur_shapes.begin(), rt_->frame_fur_shapes.end()), rt_->frame_fur_shapes.end());
    for (std::uint32_t p = begin; p < list.pass_count; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        const bool after = p > tracer_at;
        if (after && draws.kind == NEBULA_PASS_SCENE_BEGIN) {
            break;
        }
        if (draws.kind != NEBULA_PASS_DRAW || draws.layer != NEBULA_LAYER_SCENE || draws.target != 0u) {
            if (census && draws.kind == NEBULA_PASS_DRAW && draws.layer == NEBULA_LAYER_SCENE) {
                for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
                    tell_left(list.items[i], "drawn to another target");
                }
            }
            continue;
        }
        for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            const bool later = after && !rt_early_item(i);  // (drawn before the point: in the depth it reads)
            // A band of the programs the tracer takes stands on its record's corners (core::rt_band_corner).
            const bool band = (item.flags & kRtItemNotPlaced) == NEBULA_ITEM_BAND && item.mesh < registries_.mesh_count() &&
                              core::rt_site_band(rt_site_shader(registries_.pipeline(item.pipeline).desc.vertex));
            const core::RtEffect* const effect = (item.flags & NEBULA_ITEM_INSTANCES) != 0u ? core::rt_effect_row(item.source_hash) : nullptr;
            const bool of_bubbles = core::rt_item_bubbles(item.flags, item.mesh, effect != nullptr && effect->bubble);
            const bool bubbles = of_bubbles;
            if (core::rt_item_unplaced(item.flags & kRtItemNotPlaced, band, bubbles) || item.block >= list.block_count) {
                tell_left(item, "not placed");
                continue;
            }
            // A surface blended only for a fade the game is not making now is a solid here as it is in the raster (rt_review_hidden).
            const core::PipelineEntry& drawn_by = registries_.pipeline(item.pipeline);
            const std::uint32_t drawn_state = !program_written(drawn_by.desc.vertex) && rt_solid_site(i)
                                                  ? core::rt_solid_state(core::rt_near_side(drawn_by.desc.state))
                                                  : drawn_by.desc.state;
            const bool blended = (drawn_state & kRtBlendBits) != 0u || (drawn_state & kRtDepthWrite) == 0u;
            // An opaque draw after the tracer's point is drawn by the game over the traced picture, but it is a solid of
            // the world all the same, so it is in the traced scene: what the clear layer's view through glass and water
            // meets, what a mirror shows and what casts a shadow. The game draws its indirect bucket there (category
            // INDIRECT_NPC, _ENEMY, _PLANET: Rosalina at the Observatory, the Snow Cap globe's painted inside, whose
            // glass showed the sky straight through: RTQA-003). Left out, as before, where it is the clear layer's
            // (glass over the frame's copy, water drawn opaque) and the sky's dome drawn again (below).
            const std::uint32_t category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
            // The sky's dome is the lighting sky and what a mirror shows where nothing stands: placed for the rays
            // that look for it alone (rt::kMaskSky, item flag kItemSky: the dome's mean, the gather's sky leg, a
            // reflection's miss), never in the depth or a shadow's way. Its rays start at the eye, so its rows place
            // it about the eye as it is drawn, whichever camera draws it, and it need not be in the depth.
            // A stage's air (the game's Air: a backdrop it places about the stage, clipped past 100 m, drawn unlit in
            // the sky's pass) is the dome too: traced as ground it was lit, hazed by the air and drawn from its first
            // map alone (Bubble Breeze's fire sky a grey-violet haze, its flames lost: RTQA-014); as the dome the
            // game's own picture of it stands.
            const bool dome = category == NEBULA_CATEGORY_SKY || category == NEBULA_CATEGORY_ASTRO_DOME_SKY || category == NEBULA_CATEGORY_AIR;
            if (category == NEBULA_CATEGORY_GLARING_LIGHT && item.mesh < registries_.mesh_count() && i < walk_.now->item_bound.size()) {
                // A glaring light (the game's lamp glare, SimpleMapObj's GlaringLight: a street lamp's halo, a searchlight's
                // flare) is no surface, but its record's glow lights what is about it as any glowing part's does, a lamp
                // at its bound. Left out before its glow was read, no lamp under a glare lit the ground (C6).
                const core::GpuMesh& glare_mesh = registries_.mesh(item.mesh);
                const core::RtLook& glare = rt_material_mesh(registries_, *rt_, item, item.mesh, glare_mesh).look;
                const std::array<float, 4>& glare_bound = walk_.now->item_bound[i];
                if (glare.glow[3] != 0.0f && !glare.hidden && glare_bound[3] > 0.0f &&
                    std::isfinite(glare_bound[0] + glare_bound[1] + glare_bound[2] + glare_bound[3])) {
                    float glare_colour[3];
                    const float glare_strength = core::rt_live_glow(glare, nullptr, glare_colour);
                    core::RtLamp lamp;
                    lamp.id = core::rt_lamp_id(list.blocks[item.block].slot, list.blocks[item.block].generation, item.mesh, 0x200u);
                    std::copy_n(glare_bound.data(), 3u, lamp.position);
                    lamp.radius = std::min(glare_bound[3] / 3.0f, core::kRtGlowMostRadius);  // a ball's radius from its bound
                    std::copy_n(glare_colour, 3u, lamp.colour);
                    lamp.candela = glare_strength > 0.0f ? glare_strength : core::rt_round_candela(-glare_strength, lamp.radius);
                    lamp.kind = 1u;
                    lamp.slot = numbers[item.block];
                    if (lamp.candela > 0.0f && std::isfinite(lamp.candela)) {
                        ++rt_->frame_glow_draws;
                        rt_->frame_glow_candidates.push_back({lamp, kRtGlowNoItem, core::rt_lamp_score(lamp, in.world_from_eye)});
                    }
                }
            }
            if (category == NEBULA_CATEGORY_SUN || category == NEBULA_CATEGORY_GAME_SHADOW || category == NEBULA_CATEGORY_GLARING_LIGHT ||
                category == NEBULA_CATEGORY_BLOOM_MODEL) {
                ++rt_->frame_left[0];
                tell_left(item, "a glow or the game's shadow by category");
                continue;  // not a surface of the world: a glow, a shadow the game draws itself
            }
            const NebulaFrameBlock& block = list.blocks[item.block];
            if ((block.camera != pass.scene_camera && !dome) || block.calc_mode == 1u || walk_.now->gpu_block[item.block] == 0u) {
                ++rt_->frame_left[1];
                if (census) {
                    // Which of the three: its camera (and that camera's role) against the scene's, rows in the eye's space
                    // (calc mode 1), or no rows made.
                    const std::uint32_t role = block.camera < list.camera_count ? list.cameras[block.camera].role : NEBULA_NONE32;
                    char why[160];
                    std::snprintf(why, sizeof(why), "another camera's: camera %d role %d, the scene's %d; calc mode %u; rows %s",
                                  static_cast<int>(block.camera), static_cast<int>(role), static_cast<int>(pass.scene_camera),
                                  block.calc_mode, walk_.now->gpu_block[item.block] != 0u ? "made" : "none");
                    tell_left(item, why);
                }
                continue;  // rows not in the scene camera's eye, or none made
            }
            // A bubble effect's particles (rt_effects.tsv shape bubble: an air vent's, a swimmer's, Bonefin's): each a
            // sphere of the clear layer at its place, of its sprite's half side (kRtParticleQuadHalf by its scale), so a
            // vent's bubbles bend and mirror what is about them as the hero bubble does, where the game lays a flat
            // painted disc. Their corners are written as a code-drawn part's (the water arena, posed by the skin pass
            // through the draw's own row: the camera's, its particles' places in the world) and take the hero bubble's
            // record (kRtSiteBubbleLook): rt_clear.hlsl reads an air bubble with the eye under water, a film in air.
            // The raster draws no sphere, so no visibility word of the clear layer names one: the eye's ray finds them
            // (kRtItemRinged, rt_water_vis.hlsli), and a look through water or glass finds them too (rt_shade.hlsli
            // rt_nearest_bubble). The draw is left out once their structure is built (frame_clear_draws). Every one is a
            // sphere, cut by its size on the screen (rt_sphere.h); only an arena with no room leaves a draw the game's.
            if (bubbles) {
                if (blended && std::uint64_t{item.ring_at} + std::uint64_t{item.ring_count} * core::kParticleShapeRows <= list.instance_row_count) {
                    const Affine34& eye = walk_cameras_[pass.scene_camera];
                    const auto way_of = [&](const float* at) {
                        float seen[3];
                        for (unsigned c = 0; c < 3u; ++c) {
                            seen[c] = eye[c * 4u] * at[0] + eye[c * 4u + 1u] * at[1] + eye[c * 4u + 2u] * at[2] + eye[c * 4u + 3u];
                        }
                        return std::sqrt(seen[0] * seen[0] + seen[1] * seen[1] + seen[2] * seen[2]);
                    };
                    // A particle's sphere: its place in the world, its radius, its way from the eye; false for none.
                    // A drop sprite's particle gives `drops` spheres (rt_sphere.h rt_spray_drop), a bubble's one.
                    const unsigned drops = effect->drops;
                    const unsigned each = drops > 1u ? drops : 1u;
                    const auto sphere_of = [&](const NebulaFrameItem& drawn, std::uint32_t n, float (&at)[3], float& r, float& way) {
                        const std::uint32_t k = n / each;
                        NebulaParticleShape s;
                        std::memcpy(&s, list.instance_rows[drawn.ring_at + k * core::kParticleShapeRows], sizeof(s));
                        const auto length3 = [](const float* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
                        switch (s.kind & 255u) {
                        case NEBULA_PARTICLE_WORLD: r = kRtParticleQuadHalf * std::max(length3(s.a), length3(s.b)); break;
                        case NEBULA_PARTICLE_BILLBOARD:
                        case NEBULA_PARTICLE_Y_BILLBOARD:
                        case NEBULA_PARTICLE_D_BILLBOARD: r = kRtParticleQuadHalf * std::max(std::abs(s.a[0]), std::abs(s.a[1])); break;
                        default: return false;  // a line, a stripe or a point is no bubble's shape
                        }
                        const NebulaParticleShape shown = core::rt_particle_at(s, walk_.time.t);  // where the picture shows it
                        std::copy_n(shown.now, 3u, at);
                        r *= core::rt_bubble_size(shown.prm);  // it grows in and shrinks away as its sprite fades
                        if (drops != 0u) {
                            const float flying[3] = {s.now[0] - s.before[0], s.now[1] - s.before[1], s.now[2] - s.before[2]};
                            float off[3];
                            core::rt_spray_drop(drops, n % each, r, flying, off, r);
                            for (unsigned a = 0; a < 3u; ++a) {
                                at[a] += off[a];
                            }
                        }
                        way = way_of(at);
                        r = r > 0.0f ? std::max(r, way * core::kRtBubbleLeastAngle) : r;  // a far one never under a pixel or so
                        return r > 0.0f && std::isfinite(r + way + at[0] + at[1] + at[2]);
                    };
                    const auto id = static_cast<std::uint32_t>(items.size() / core::kRtItemWords);
                    std::vector<std::uint32_t>& water_words = rt_->frame_water_words;
                    std::uint32_t spheres = 0u, corners = 0u;
                    for (std::uint32_t k = 0; k < item.ring_count * each; ++k) {
                        float at[3], r = 0.0f, way = 0.0f;
                        if (sphere_of(item, k, at, r, way)) {
                            ++spheres;
                            corners += static_cast<std::uint32_t>(rt_->bubble_spheres[core::rt_bubble_cuts(r / way)].size());
                        }
                    }
                    if (spheres != 0u && id < rt::kItemsMost &&
                        water_words.size() * 4u + std::size_t{corners} * kRtSiteCornerBytes <= kRtSiteWaterBytes) {
                        const auto water_at = static_cast<std::uint32_t>(water_words.size() * 4u);
                        water_words.resize(water_words.size() + std::size_t{corners} * (kRtSiteCornerBytes / 4u));
                        std::uint32_t* const places = water_words.data() + water_at / 4u;
                        std::uint32_t* const attributes = places + std::size_t{corners} * 3u;
                        std::uint32_t* const order = attributes + std::size_t{corners} * 6u;
                        std::uint32_t c = 0u;
                        for (std::uint32_t k = 0; k < item.ring_count * each; ++k) {
                            float at[3], r = 0.0f, way = 0.0f;
                            if (!sphere_of(item, k, at, r, way)) {
                                continue;
                            }
                            for (const std::array<float, 3>& unit : rt_->bubble_spheres[core::rt_bubble_cuts(r / way)]) {
                                const float place[3] = {at[0] + r * unit[0], at[1] + r * unit[1], at[2] + r * unit[2]};
                                std::memcpy(places + std::size_t{c} * 3u, place, sizeof(place));
                                std::uint32_t corner[6] = {0u, 0u, 0u, 0xFFFFFFFFu, 0u, 0u};  // its normal, white, no coordinate
                                std::memcpy(corner, unit.data(), 12u);
                                std::memcpy(attributes + std::size_t{c} * 6u, corner, sizeof(corner));
                                order[c] = c;
                                ++c;
                            }
                        }
                        const std::uint32_t add = item.matrix * core::kRowsPerMatrix;
                        const std::uint32_t row = base + walk_block_rows_[item.block] + add;
                        std::uint32_t words[core::kRtItemWords]{};
                        words[0] = numbers[item.block];
                        words[1] = kRtItemSurface | core::rt_piece_flags(true) | (draws.phase != kRtPhaseNoShadow ? kRtItemGround : 0u) |
                                   (item.light_set != NEBULA_NONE32 && item.light_set < kRtLightSetsMost ? (item.light_set + 1u) << 8u : 0u) |
                                   item_set_kind(item) | kRtItemDynamic;
                        words[2] = kRtMeshNone;  // the water arena's slot, once it is bound after the loop
                        words[3] = water_at + corners * 12u;
                        words[4] = water_at + corners * 36u;
                        words[5] = 4u;
                        words[6] = water_at;
                        words[7] = row;
                        words[8] = kRtNoMap;
                        words[11] = kRtSiteBubbleLook;
                        words[12] = 0x00FFFFFFu;  // untinted: an air bubble or a film, as the hero bubble
                        words[13] = walk_previous_[item.block] + add;
                        // A film, and a bubble clear of the water, is water's index in air; one in water is air's.
                        words[15] = core::rt_bubble_index(!rt_item_in_air(list, item) && !effect->film && (walk_.eye_in_water || rt_->frame_water_drawn));
                        words[20] = kRtNoMap;
                        words[23] = 255u;
                        words[core::kRtItemChangesWord] = core::kRtItemChanges;  // its film runs
                        items.insert(items.end(), std::begin(words), std::end(words));
                        if (census) {
                            rt_->frame_item_names.emplace_back("traced bubbles (" + std::to_string(spheres) + " of an effect's particles)");
                        }
                        core::RtSkinIn skin;
                        skin.key = kRtSiteBubblesKey | std::uint64_t{item.slot} << 24u | (item.part & 0xFFFFFFu);
                        skin.positions = 0u;  // in the water arena, once it is sent after the loop
                        skin.vertex_count = corners;
                        skin.rows_byte = row * 16u;
                        skin.one_matrix = true;
                        skin.id = id;
                        skin.mask = rt::kMaskBlended;
                        rt_->frame_water_parts.push_back({id, static_cast<std::uint32_t>(rt_->frame_skins.size()), water_at});
                        rt_->frame_skins.push_back(skin);
                        rt_->frame_clear_draws.emplace_back(i, skin.key);  // its sprites left out once its structure is built
                        rt_->frame_water_clear = true;
                        ++rt_->frame_blended;
                        ++rt_->frame_site_water;
                        ++rt_->frame_bubble_draws;
                        rt_->frame_bubbles += spheres;
                        continue;
                    }
                    rt_->frame_bubbles_left += spheres;
                } else {
                    rt_->frame_bubbles_left += item.ring_count;
                }
                continue;
            }
            const std::uint32_t state = drawn_state;
            // The second layer's: a blended draw, and water however it is drawn (a shore's shallows drawn opaque before
            // the tracer's point, Beach Bowl's): a ray passes through water, never stops on it as on ground. Where the
            // depth holds such a sheet the visibility pass names it as the second layer's (rt_primary_vis.hlsl
            // second_on_depth) and the clear layer covers it.
            // Read from its material (rt_material_mesh: the mesh whose forms the game drew it with), as every later rule
            // reads it: by the drawn mesh's own record, a draw under another's material (Mario's face, a shared sheet of
            // water) was water, glass or neither by the wrong record (C5).
            const core::GpuMesh& drawn_mesh = registries_.mesh(item.mesh);
            const core::GpuMesh& drawn_material = rt_material_mesh(registries_, *rt_, item, item.mesh, drawn_mesh);
            const bool water_body = rt_class_water(drawn_material.look.look & 255u);
            // Its texture list is walked here, as the raster's walk walks a drawn one (rt_draw_maps.h), whatever its class. A
            // draw of the clear layer is left out of the raster once its structure is built (frame_clear_draws): Space
            // Junk's crystals and bubbles read no colour map and no painted reflection (the census: entry 0 past the draw's
            // list), its crystal a black-striped cylinder. And a solid, a cutout or a code-drawn part the raster culls, fades
            // out or draws after the tracer's point lost its map and its surface record in the same way.
            (void)core::rt_walked_table(registries_, item.textures, [this](std::uint32_t table) {
                gpu::Address lists = 0u;
                std::uint32_t list_first = 0u, list_targets = 0u;
                walk_tables(table, lists, list_first, list_targets);
            });
            // Glass the game draws opaque over a copy of the frame (its colour map a target's picture: a crystal cage's
            // IndTex lays the warped frame copy under its constant by the vertex's colour) shows what is behind it, so it
            // is the second layer's as water drawn opaque is: met as a solid, Freezeflame's crystals read as mauve stone.
            // Its program takes the copy as white (rt_program_colour: no map), so its colour is the glass's tint.
            const bool framed_glass = !blended && !dome && (drawn_material.look.look & 255u) == kRtClassGlass &&
                                      draw_map_of(registries_, item, drawn_material).map_target;
            // Glass the game draws opaque after the point (rt_later_glass): bare glass is its own see-through art over the
            // traced picture, not a solid of the world (Good Egg's capsule, RTQA-005); a silvered sheet or glass over a
            // frame copy is a body of the clear layer, its raster draw left out (Freezeflame's lake, RTAAA-022).
            const core::RtLaterGlass later_kind = core::rt_later_glass(later, blended, dome, (drawn_material.look.look & 255u) == kRtClassGlass,
                                                                       drawn_material.look.look >> 24u, framed_glass,
                                                                       drawn_material.opaque_material);
            const bool later_clear = later_kind == core::RtLaterGlass::Clear;
            const bool later_glass = later_kind == core::RtLaterGlass::LeftOut;
            const bool second = (blended || water_body || framed_glass || later_clear) && !dome;
            // What the game draws over the traced picture on a part it holds switched off (the scrollwork of the Observatory's gates)
            // kept the game's dim gold there.
            if ((second || later) && !rt_->frame_dark_parts.empty() && item.constants < list.constants_count) {
                if (const std::uint32_t level = rt_dark_level(rt_->frame_dark_parts, item.slot); level != 0u) {
                    rt_->frame_off_draws.emplace_back(item.constants, level);
                }
            }
            if (later && (dome || (second && !blended && !later_clear) || later_glass)) {
                if (later_glass) {
                    tell_left(item, "glass drawn opaque after the tracer's point");
                }
                continue;  // the sky's dome drawn again after the point (it stands once, from before it), water drawn
                           // opaque after it, or bare glass drawn opaque after it
            }
            if (later && !blended && !second) {
                rt_->frame_later_solids.push_back(i);
            }
            if (second && ((state & kRtDepthTest) == 0u || (state & kRtColourWrite) == 0u || (state >> 15u & 3u) == NEBULA_CULL_ALL)) {
                ++rt_->frame_left[2];
                tell_left(item, "blended, drawn flat or without colour");
                continue;  // drawn flat over the frame (no depth test) or without colour: nothing a ray meets
            }
            const core::GpuMesh& mesh = drawn_mesh;
            // Its material: its mesh's, or the one the game drew it with (rt_material_mesh: Mario's face and hands).
            const core::GpuMesh& material = drawn_material;
            const core::RtLook& look = material.look;
            // A blended overlay the review leaves to the game (RtLook::raster): not of the tracer's scene, so not of the
            // clear layer either; the game draws it over the traced picture (a crystal cage's painted highlight).
            if (second && look.raster && !look.hidden) {
                ++rt_->frame_left[2];
                rt_->frame_raster_over.push_back(i);
                tell_left(item, "blended, the game's overlay");
                continue;
            }
            // The same row on an opaque draw does nothing (the draw is traced as a solid): told, never silent (RTAAA-005).
            if (!second && look.raster && !look.hidden) {
                ++rt_->frame_raster_opaque;
                tell_left(item, "opaque, its row leaves it to the game: traced as a solid, the row does nothing");
            }
            // A code-drawn mesh (a site's own shader: no model, no material record): water of the second layer
            // (rt_site_water), or any drawn into the depth (a flag, a rail, a moving platform) as a plain surface under
            // its draw's first map. A blended one that is not water (a beam, a glow sheet) stays the raster's.
            const std::uint64_t site_vertex = registries_.pipeline(item.pipeline).desc.vertex;
            const std::uint32_t site_shader =
                mesh.site_stride != 0u && program_written(site_vertex) ? rt_site_shader(site_vertex) : NEBULA_SHADER_NONE;
            // A water sphere's inside seen from without (OceanSphere's environment shell, drawn opaque with its front faces
            // culled): no solid of the world. Met as one, every water sphere held a textured rock wall inside it (Bonefin's
            // speckled wall under water, Snow Cap's globe); the traced sphere (OCEAN_SPHERE) gives both its sides. Its
            // raster draw is left out too (rt_review_hidden).
            if (site_shader == NEBULA_SHADER_OCEAN_SPHERE_ENV) {
                ++rt_->frame_left[3];
                tell_left(item, "a water sphere's painted inside: the traced sphere's");
                continue;
            }
            const bool site_water = second && mesh.site_stride != 0u && rt_site_water(site_vertex);
            const bool site_bubble = second && site_shader == NEBULA_SHADER_BIG_BUBBLE;
            const bool site_clear = site_water || site_bubble;
            const core::RtSiteProp prop =
                second && !site_clear ? core::rt_site_prop(site_shader, (state & kRtDepthWrite) != 0u, !later) : core::RtSiteProp::None;
            const bool site_prop = prop != core::RtSiteProp::None;
            const bool prop_lit = prop == core::RtSiteProp::Lit;
            // A normal-mapped object (NormalMapBase: Snow Cap's island, a shape the game lights through a gradient of
            // its own) is a solid of the world whatever its blend: traced as one, its raster draw a solid's (rt_solid_site).
            const bool site_normal = second && site_shader == NEBULA_SHADER_NORMAL_MAP;
            if (rt_mii_draw(registries_, list, item, site_shader)) {
                const auto id = static_cast<std::uint32_t>(items.size() / core::kRtItemWords);
                if (id >= rt::kItemsMost) {
                    break;
                }
                const NebulaFrameConstants& values = list.constants[item.constants];
                walk_material_settle(item.constants);
                const core::RtMiiPart part = core::rt_mii_part(reinterpret_cast<const float(*)[4]>(walk_material_rows(item.constants)), values.vertex_rows + values.pixel_rows);
                // Its picture and how its coordinate finds a place in it: the drawn face's at the level that fits its size
                // here, a finished part's, or the parts file's own (the cap's, whose colour its record mixes).
                const core::TextureTable* const maps = item.textures != 0u ? &registries_.table(item.textures) : nullptr;
                const std::uint32_t entry = part.finished() ? 1u : 0u;
                std::uint32_t picture = kRtNoMap, wraps = 0u;
                core::RtMiiRows rows{};
                bool moved = false;
                if (maps != nullptr && entry < maps->count && entry < maps->list.size() && part.form != core::RtMiiPart::Colour) {
                    const NebulaFrameTexture& read = maps->list[entry];
                    wraps = std::uint32_t{read.wrap_s & 3u} << 23u | std::uint32_t{read.wrap_t & 3u} << 25u;
                    if (TextureStore::is_target(read.texture)) {
                        const std::uint64_t key = walk_.between && generated_written(read.texture) ? (kGeneratedPicture | read.texture) : read.texture;
                        if (TextureHandle handle; renderer_.target_picture(key, handle)) {
                            picture = renderer_.texture_slot(handle);
                            if (std::find(rt_->frame_target_reads.begin(), rt_->frame_target_reads.end(), key) == rt_->frame_target_reads.end()) {
                                rt_->frame_target_reads.push_back(key);
                            }
                            moved = true;
                            rows = core::kRtMiiFinishedRows;
                            if (part.form == core::RtMiiPart::Mask) {
                                // A pixel's size on the head: its angle by the head's way, over the head's scale.
                                const Affine34& eye = walk_cameras_[pass.scene_camera];
                                const float(*place)[4] = block.joints + std::size_t{3u} * item.matrix;
                                const float away = -(eye[8] * place[0][3] + eye[9] * place[1][3] + eye[10] * place[2][3] + eye[11]);
                                const float scale = std::sqrt(place[0][0] * place[0][0] + place[1][0] * place[1][0] + place[2][0] * place[2][0]);
                                const float pixel = scale > 0.0f ? std::max(away, 0.0f) * std::fabs(in.ray[0]) / scale : 0.0f;
                                rows = core::rt_mii_face_rows(handle.width, core::rt_mii_face_level(handle.width, pixel, in.texture_level));
                            }
                        }
                    } else if (const std::size_t at = std::size_t{entry} * 2u; at < maps->list_pairs.size()) {
                        picture = maps->list_pairs[at];
                    }
                }
                gpu::Address arena = 0u;
                const std::uint32_t slot = slot_of(mesh.arena, arena);
                if (slot == kRtMeshNone || (part.cut() && picture == kRtNoMap)) {
                    ++rt_->frame_left[3];
                    tell_left(item, slot == kRtMeshNone ? "no structure: a mod's Mii head, every mesh arena taken" : "a mod's Mii head's part without its picture");
                    continue;
                }
                const NebulaPipelineDesc& program = registries_.pipeline(item.pipeline).desc;
                const std::uint32_t row = base + walk_block_rows_[item.block];
                std::uint32_t words[core::kRtItemWords]{};
                words[0] = numbers[item.block];
                words[1] = kRtItemSurface | kRtItemLit | kRtItemDynamic | (draws.phase != kRtPhaseNoShadow ? kRtItemGround : 0u) |
                           ((program.state >> 15u & 3u) == NEBULA_CULL_NONE ? kRtItemThin : 0u) |
                           (item.light_set != NEBULA_NONE32 && item.light_set < kRtLightSetsMost ? (item.light_set + 1u) << 8u : 0u) |
                           item_set_kind(item) | (part.cut() ? kRtItemAlphaTested : 0u);
                words[2] = slot;
                words[3] = static_cast<std::uint32_t>(mesh.standing_attributes - arena);
                words[4] = static_cast<std::uint32_t>(mesh.indices - arena) + item.first * 4u;
                words[5] = 4u;
                words[6] = static_cast<std::uint32_t>(mesh.standing_positions - arena);
                words[7] = row;
                words[8] = words[20] = picture;
                std::memcpy(&words[9], &core::kRtMiiCut, sizeof(float));
                words[12] = 0x00FFFFFFu;  // white, no painted reflection
                words[13] = walk_previous_[item.block];
                const pbr::SurfaceRecord surface = core::rt_mii_record(part, (picture & pbr::kNoTexture) | wraps);
                words[11] = core::rt_look_of_record(core::RtLook{}.look, surface);
                words[18] = kRtRecordFlag | rt_->frame_records.add(surface);
                if (moved) {
                    std::uint32_t coordinates[kRtEnvironmentWords]{};
                    coordinates[3] = kRtCoordBase;
                    std::memcpy(&coordinates[kRtMovedRowsAt], rows.data(), sizeof(rows));
                    environments.insert(environments.end(), std::begin(coordinates), std::end(coordinates));
                    words[21] = static_cast<std::uint32_t>(environments.size() / kRtEnvironmentWords);
                }
                words[23] = 255u;  // all passes, the class's own body and shine; no painted reflection
                items.insert(items.end(), std::begin(words), std::end(words));
                rt_vis_name(*rt_, i, id, false);
                if (census) {
                    rt_->frame_item_names.emplace_back("a mod's Mii head, part " + std::to_string(item.part - NEBULA_PART_MOD_MII) + " (form " +
                                                       std::to_string(part.form) + (moved ? ", a drawn picture)" : ")"));
                }
                core::RtInstanceIn instance;
                instance.rows_at = row * 16u;
                instance.key = item.mesh;
                instance.id = id;
                instance.faces = rt::faces_of_cull(program.state >> 15u & 3u, false);
                // What is painted on the skin is seen and stands in no light's way: it lies a little off the skin (the
                // depth's sake), and its shadow stood beside each eye and brow.
                instance.mask = rt::kMaskOpaque | (part.painted() ? 0u : part.cut() ? rt::kMaskCutout : rt::kMaskSolid);
                instance.kind = part.cut() ? rt::kKindCutout : 0u;
                rt_->frame_cutouts += part.cut() ? 1u : 0u;
                instances.push_back(instance);
                continue;
            }
            if (mesh.site_stride != 0u && (site_clear || site_prop || site_normal || !second)) {
                // Its corners as the tracer's mesh (the frame's site arena, sent after the loop), posed by the skin pass.
                const core::PipelineEntry& site = registries_.pipeline(item.pipeline);
                const bool site_snow = site_prop && site_shader == NEBULA_SHADER_SNOW_SURFACE;
                // A whirlpool stream's three rows at this picture's time, as its draw has them: its two colours and its spiral.
                const bool site_stream = site_prop && site_shader == NEBULA_SHADER_WHIRLPOOL_ACCELERATOR;
                float stream_rows[3][4]{};
                if (site_stream) {
                    const NebulaFrameConstants* const stream =
                        item.constants < list.constants_count && list.constants != nullptr ? &list.constants[item.constants] : nullptr;
                    if (!band || stream == nullptr || stream->rows == nullptr || stream->vertex_rows < 3u) {
                        ++rt_->frame_left[3];
                        tell_left(item, "a whirlpool stream without its rows");
                        continue;
                    }
                    walk_material_settle(item.constants);
                    std::memcpy(stream_rows, walk_material_rows(item.constants), sizeof(stream_rows));
                }
                const auto id = static_cast<std::uint32_t>(items.size() / core::kRtItemWords);
                if (id >= rt::kItemsMost) {
                    break;
                }
                // Where its vertices keep the normal, colour and first coordinate (the pipeline's layout: stream 0, the place
                // first); without one, a normal of 0 (the facet's serves: rt_surface.hlsl shading_normal) and white.
                std::uint32_t normal_at = NEBULA_NONE32, colour_at = NEBULA_NONE32, coordinate_at = NEBULA_NONE32;
                for (const NebulaLayoutInput& input : site.inputs) {
                    if (input.stream != 0u) {
                        continue;
                    }
                    if (input.semantic == NEBULA_INPUT_NORMAL && input.format == 0u && input.offset + 12u <= mesh.site_stride) {
                        normal_at = input.offset;
                    } else if (input.semantic == NEBULA_INPUT_COLOR0 && input.format == 2u && input.offset + 4u <= mesh.site_stride) {
                        colour_at = input.offset;
                    } else if (input.semantic == NEBULA_INPUT_COORD0 && input.format == 1u && input.offset + 8u <= mesh.site_stride) {
                        coordinate_at = input.offset;
                    }
                }
                // A band's record: its side, front and numbers stand where a mesh has its normal, tangent and binormal.
                if (band) {
                    normal_at = NEBULA_NONE32;
                }
                float eye_from_draw[3][3]{};
                if (band && pass.scene_camera < walk_cameras_.size() && block.joints != nullptr && item.matrix < block.joint_count) {
                    const Affine34& eye = walk_cameras_[pass.scene_camera];
                    const float(*place)[4] = block.joints + std::size_t{3u} * item.matrix;
                    for (unsigned r = 0; r < 3u; ++r) {
                        for (unsigned c = 0; c < 3u; ++c) {
                            eye_from_draw[r][c] = eye[r * 4u] * place[0][c] + eye[r * 4u + 1u] * place[1][c] + eye[r * 4u + 2u] * place[2][c];
                        }
                    }
                }
                std::vector<std::uint32_t>& water_words = rt_->frame_water_words;
                std::uint32_t water_at = 0u, corners = 0u;
                bool over_budget = false;  // left out for the site arena's room, not for its mesh
                const auto copy_water = [&](const std::byte* vertices, std::uint32_t vertex_bytes, std::uint32_t stride, const std::uint32_t* list_of,
                                      std::uint32_t index_count) {
                    if (stride != mesh.site_stride || stride < (band ? 48u : 12u)) {
                        return;  // the id names another mesh now (the game let the drawn one go and took its number again)
                    }
                    const std::uint32_t vertex_total = vertex_bytes / stride;
                    // As the raster draws it (draw_walker.cpp): the item's run of the list where the mesh has one, else
                    // every vertex.
                    const bool listed = list_of != nullptr && index_count != 0u;
                    const std::uint32_t first_index = listed ? std::min(item.first, index_count) : 0u;
                    const std::uint32_t drawn = listed ? std::min(item.count, index_count - first_index) : vertex_total;
                    corners = std::min(drawn - drawn % 3u, kRtSiteWaterCorners - kRtSiteWaterCorners % 3u);
                    if (corners == 0u) {
                        return;
                    }
                    // The water's whole budget; a solid one half of it, so the sea is never left out for a platform.
                    if (water_words.size() * 4u + std::size_t{corners} * kRtSiteCornerBytes > (site_clear ? kRtSiteWaterBytes : kRtSiteWaterBytes / 2u)) {
                        over_budget = true;
                        corners = 0u;
                        return;
                    }
                    water_at = static_cast<std::uint32_t>(water_words.size() * 4u);
                    water_words.resize(water_words.size() + std::size_t{corners} * (kRtSiteCornerBytes / 4u));
                    // A vertex past the mesh's own reads zeros.
                    const auto vertex_of = [&](std::uint32_t c) -> const std::byte* {
                        const std::uint32_t v = listed ? list_of[first_index + c] : c;
                        return v < vertex_total ? vertices + std::size_t{v} * stride : nullptr;
                    };
                    std::uint32_t* water_out = water_words.data() + water_at / 4u;
                    const std::uint32_t* const places = water_out;
                    std::uint32_t band_colour = 0u;
                    for (std::uint32_t c = 0; c < corners; ++c, water_out += 3) {
                        const std::byte* const from = vertex_of(c);
                        std::uint32_t place[3]{};
                        if (from != nullptr && band) {
                            float record[12], corner[3];
                            std::memcpy(record, from, sizeof(record));
                            if (site_stream) {
                                core::rt_spiral_corner(record, stream_rows[2], corner);
                            } else {
                                core::rt_band_corner(record, eye_from_draw, corner);
                            }
                            std::memcpy(place, corner, sizeof(place));
                            std::uint32_t colour = 0u;
                            if (colour_at != NEBULA_NONE32) {
                                std::memcpy(&colour, from + colour_at, 4u);
                                core::rt_band_colour(colour, band_colour);
                            }
                        } else if (from != nullptr) {
                            std::memcpy(place, from, sizeof(place));
                        }
                        std::memcpy(water_out, place, sizeof(place));
                    }
                    // A clear mesh drawn with no normal (the code-drawn seas and pipes), or a lit prop's (a flag's cloth, a
                    // vine): smooth normals from its places.
                    std::vector<float>& smooth = rt_->frame_smooth_normals;
                    const bool smoothed = (site_clear || prop_lit || band) && normal_at == NEBULA_NONE32;
                    if (smoothed) {
                        smooth.assign(std::size_t{corners} * 3u, 0.0f);
                        core::rt_smooth_corner_normals(places, corners, smooth.data());
                    }
                    for (std::uint32_t c = 0; c < corners; ++c, water_out += 6) {
                        const std::byte* const from = vertex_of(c);
                        std::uint32_t attributes[6] = {0u, 0u, 0u, 0xFFFFFFFFu, 0u, 0u};
                        if (smoothed) {
                            std::memcpy(attributes, smooth.data() + std::size_t{c} * 3u, 12u);
                        }
                        if (from != nullptr) {
                            if (normal_at != NEBULA_NONE32) {
                                std::memcpy(attributes, from + normal_at, 12u);
                            }
                            if (colour_at != NEBULA_NONE32) {
                                std::uint32_t colour = band_colour;
                                if (!band) {
                                    std::memcpy(&colour, from + colour_at, 4u);
                                }
                                if (site_prop && !site_snow) {
                                    colour = core::rt_prop_colour(colour);
                                }
                                std::memcpy(attributes + 3, &colour, 4u);
                            }
                            if (coordinate_at != NEBULA_NONE32) {
                                std::memcpy(attributes + 4, from + coordinate_at, 8u);
                                if (site_stream) {  // its map runs down it
                                    float scrolled[2];
                                    std::memcpy(scrolled, attributes + 4, 8u);
                                    scrolled[0] += stream_rows[2][0];
                                    scrolled[1] += stream_rows[2][1];
                                    std::memcpy(attributes + 4, scrolled, 8u);
                                }
                            }
                        }
                        std::memcpy(water_out, attributes, sizeof(attributes));
                    }
                    for (std::uint32_t c = 0; c < corners; ++c) {
                        *water_out++ = c;  // a list, corner by corner
                    }
                };
                // As the raster draws it: a kept shape's corners moved at this picture's time (walk_kept_shapes).
                if (!with_walk_mesh(item.mesh, copy_water) || corners == 0u) {
                    ++rt_->frame_left[3];
                    if (over_budget) {
                        tell_left(item, site_clear ? "no structure: the site arena's room, water" : "no structure: the site arena's room, a solid");
                    }
                    continue;
                }
                // The big soap bubble's own surface has 24 sides around: cut once more and bent out, a circle.
                const bool round = site_bubble && normal_at != NEBULA_NONE32 &&
                                   water_words.size() * 4u + std::size_t{corners} * 3u * kRtSiteCornerBytes <= kRtSiteWaterBytes;
                const bool renumbered = core::rt_make_piece(water_words, water_at / 4u, corners, round);
                const std::uint32_t water_mesh = water_at;
                const std::uint32_t row = base + walk_block_rows_[item.block];
                std::uint32_t words[core::kRtItemWords]{};
                words[0] = numbers[item.block];
                // A mod's shape is lit as the world is: its program, which only the raster reads, sums no lights.
                words[1] = kRtItemSurface | (program_lit(site.desc.pixel) || core::traced_shape(item) ? kRtItemLit : 0u) |
                           (draws.phase != kRtPhaseNoShadow ? kRtItemGround : 0u) |
                           ((site.desc.state >> 15u & 3u) == NEBULA_CULL_NONE ? kRtItemThin : 0u) |
                           (item.light_set != NEBULA_NONE32 && item.light_set < kRtLightSetsMost ? (item.light_set + 1u) << 8u : 0u) |
                           item_set_kind(item) | kRtItemDynamic | core::rt_piece_flags(renumbered);
                words[2] = kRtMeshNone;  // the water arena's slot, once it is bound after the loop
                words[3] = water_mesh + corners * 12u;
                words[4] = water_mesh + corners * 36u;
                words[5] = 4u;
                words[6] = water_mesh;
                words[7] = row;
                // A solid one's map: its draw's first texture (a code-drawn mesh's colour map), read through the first
                // coordinate copied with its corners.
                const core::TextureTable& site_maps = registries_.table(item.textures);
                // A normal-mapped object's first map is its normals (normal_map.hlsl TEX(0)), its colour map the third
                // (core::rt_normal_map_maps, below).
                const bool site_map = !site_clear && site_shader != NEBULA_SHADER_NORMAL_MAP && site_maps.count != 0u && site_maps.list_pairs.size() >= 2u &&
                                      (site_maps.list_pairs[0] & core::kTargetMap) == 0u && coordinate_at != NEBULA_NONE32;
                words[8] = site_map ? site_maps.list_pairs[0] : kRtNoMap;
                // A normal-mapped object (NormalMapBase) keeps both its maps: its colour map through its coordinate
                // matrix 2 (a coordinate block's base rows, rt_shade.hlsli rt_moved) and its object-space normal map at the
                // mesh's own coordinate (word 16, rt_object_relief). Read as neither, Snow Cap's island traced as a flat
                // shell in its vertices' colour.
                if (site_shader == NEBULA_SHADER_NORMAL_MAP) {
                    const NebulaFrameConstants* const shape =
                        item.constants < list.constants_count && list.constants != nullptr ? &list.constants[item.constants] : nullptr;
                    const core::RtNormalMapMaps maps = core::rt_normal_map_maps(
                        site_maps.list_pairs, site_maps.count, shape != nullptr ? shape->rows : nullptr,
                        shape != nullptr && shape->rows != nullptr ? shape->vertex_rows + shape->pixel_rows : 0u, coordinate_at != NEBULA_NONE32,
                        core::kTargetMap);
                    words[8] = maps.colour;
                    words[16] = maps.relief;
                    if (maps.moved) {
                        std::uint32_t coordinates[kRtEnvironmentWords]{};
                        coordinates[3] = kRtCoordBase;
                        std::memcpy(&coordinates[16], maps.rows, sizeof(maps.rows));
                        environments.insert(environments.end(), std::begin(coordinates), std::end(coordinates));
                        words[21] = static_cast<std::uint32_t>(environments.size() / kRtEnvironmentWords);
                    }
                }
                words[11] = site_water ? kRtSiteWaterLook : core::RtLook{}.look;
                words[12] = 0x00FFFFFFu;  // white, no painted reflection
                words[13] = walk_previous_[item.block];
                words[20] = words[8];
                words[23] = 255u;  // all passes, the class's own body and shine; no painted reflection
                if (site_bubble) {
                    words[11] = kRtSiteBubbleLook;
                    words[15] = core::rt_bubble_index(walk_.eye_in_water);
                    words[8] = kRtNoMap;  // its film's colours are the film's (rt_film_swing), not its painted rainbow
                    words[20] = kRtNoMap;
                    const NebulaFrameConstants* const bubble =
                        item.constants < list.constants_count && list.constants != nullptr ? &list.constants[item.constants] : nullptr;
                    if (bubble != nullptr && bubble->rows != nullptr && bubble->vertex_rows + bubble->pixel_rows >= 2u) {
                        const float* const warning = bubble->rows[1];
                        const float share = std::isfinite(warning[3]) ? std::clamp(warning[3], 0.0f, 1.0f) : 0.0f;
                        const auto byte_of = [&](float v) {
                            const float tinted = 1.0f + ((std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 1.0f) - 1.0f) * share;
                            return static_cast<std::uint32_t>(std::lround(tinted * 255.0f));
                        };
                        words[12] = byte_of(warning[0]) | byte_of(warning[1]) << 8u | byte_of(warning[2]) << 16u;
                    }
                } else if (site_snow) {
                    const NebulaFrameConstants* const layer =
                        item.constants < list.constants_count && list.constants != nullptr ? &list.constants[item.constants] : nullptr;
                    const core::RtSnowLayer snow = core::rt_snow_layer(site_maps.list_pairs, site_maps.count, layer != nullptr ? layer->rows : nullptr,
                                                                       layer != nullptr && layer->rows != nullptr ? layer->vertex_rows + layer->pixel_rows : 0u,
                                                                       coordinate_at != NEBULA_NONE32, core::kTargetMap);
                    if (!snow.there) {
                        ++rt_->frame_left[3];
                        tell_left(item, "a snow floor's layer without its heights");
                        continue;
                    }
                    words[1] |= kRtItemAlphaTested | (prop_lit ? kRtItemLit : 0u);
                    words[8] = words[20] = snow.map;
                    std::memcpy(&words[9], &snow.cutoff, sizeof(float));
                    words[11] = core::kRtSnowLook;
                    words[12] = snow.colour;
                } else if (site_stream) {
                    const pbr::SurfaceRecord stream = rt_stream_record(words[8], stream_rows[0], stream_rows[1]);
                    words[1] |= prop_lit ? kRtItemLit : 0u;
                    words[11] = core::rt_look_of_record(words[11], stream);
                    words[18] = kRtRecordFlag | rt_->frame_records.add(stream);
                } else if (site_prop) {
                    words[11] |= colour_at != NEBULA_NONE32 ? core::kRtLookVertexColour : 0u;
                    // A lit prop takes the traced lights as a lit program's surface does (its raster program, unlit, laid
                    // the game's vertex light on it).
                    words[1] |= (words[8] != kRtNoMap ? kRtItemAlphaTested : 0u) | (prop_lit ? kRtItemLit : 0u);
                    std::memcpy(&words[9], &kRtSitePropCutoff, sizeof(float));
                }
                // An ocean ring's pipe (OceanRingPipeOutside: the tube under Loopdeeswoop's and Sea Slide's water): the game
                // paints it opaque in the stage's colour (its constants' first row) with a highlight by the normal, by no
                // light of the scene. Its first map is the indirect warp, no colour: read as one, and lit by the sun and
                // the sky, the tube traced grey, the water over it a dark teal and the far loops grey where the game's
                // are light blue. Its colour shows itself, as a painted material's whose light is painted into its art.
                if (!site_clear && rt_site_shader(site.desc.vertex) == NEBULA_SHADER_OCEAN_RING_PIPE_OUTSIDE &&
                    item.constants < list.constants_count && list.constants != nullptr &&
                    list.constants[item.constants].rows != nullptr &&
                    list.constants[item.constants].vertex_rows + list.constants[item.constants].pixel_rows >= 1u) {
                    const float* const stage_colour = list.constants[item.constants].rows[0];
                    const auto byte_of = [](float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
                    words[8] = kRtNoMap;
                    words[20] = kRtNoMap;
                    words[11] = (words[11] & ~255u) | core::kRtmtPainted;
                    words[12] = byte_of(stage_colour[0]) | byte_of(stage_colour[1]) << 8u | byte_of(stage_colour[2]) << 16u;
                    words[15] |= core::kRtLookShowsItself;
                    // The sea over it shows the frame the game copied before it drew the pipe (its shader's target map
                    // tinted): the sky, never the pipe (rt_transmit.hlsl transmit_look). Seen through the water, the
                    // pipe's blue under Surfing 2's slide and Sea Slide's ring read royal blue where the game shows a
                    // light cyan.
                    words[23] |= kRtOpticsPastCopy;
                }
                // A sea's own paint (rt_sea_block), by its shader's constants and its water map (the first).
                if (site_water && site_maps.count != 0u && site_maps.list_pairs.size() >= 2u && (site_maps.list_pairs[0] & core::kTargetMap) == 0u &&
                    item.constants < list.constants_count && list.constants != nullptr) {
                    const NebulaFrameConstants& constants = list.constants[item.constants];
                    // Its fourth map (WaterRoad's painted environment, OceanBowl's shore mask), where it has one that is
                    // not a target.
                    const std::uint32_t environment = site_maps.count > 3u && site_maps.list_pairs.size() >= 8u &&
                                                              (site_maps.list_pairs[6] & core::kTargetMap) == 0u
                                                          ? site_maps.list_pairs[6]
                                                          : kRtSeaNoMap;
                    if (constants.rows != nullptr && rt_sea_block(rt_site_shader(site.desc.vertex), constants.rows,
                                                                  constants.vertex_rows + constants.pixel_rows, site_maps.list_pairs[0],
                                                                  environment, seas)) {
                        words[17] = static_cast<std::uint32_t>(seas.size() / kRtSeaWords);  // its block from 1
                        words[23] |= kRtOpticsSea;
                        rt_->frame_sea_items.push_back(id);
                    }
                }
                words[1] |= rt_dark_bits(rt_->frame_dark_parts, item.slot, words[core::kRtItemClassWord] & 255u);
                words[core::kRtItemChangesWord] = site_water || site_bubble ? core::kRtItemChanges : 0u;  // its waves, its film
                items.insert(items.end(), std::begin(words), std::end(words));
                rt_vis_name(*rt_, i, id, site_clear);
                if (census) {
                    // Its sea's paint as its block holds it: kind, alpha, the tint of what shows through, the highlight,
                    // its painted environment; lit where its program sums the lights.
                    std::string name = site_water ? "code-drawn water" : site_bubble ? "code-drawn bubble" : site_snow ? "a snow floor's layer" : site_stream ? "a whirlpool's stream" : prop_lit ? "code-drawn prop, lit"
                                       : site_prop ? "code-drawn prop" : core::traced_shape(item) ? "a mod's shape" : "code-drawn solid";
                    if (words[17] != 0u) {
                        const std::uint32_t* const sea = seas.data() + std::size_t{words[17] - 1u} * kRtSeaWords;
                        float value[12];
                        std::memcpy(value, sea, sizeof(value));
                        char text[220];
                        std::snprintf(text, sizeof(text), " [sea kind %u alpha %.3g tint %.3g %.3g %.3g highlight %.3g %.3g %.3g at %.3g%s%s]",
                                      sea[0], value[2], value[8], value[9], value[10], value[4], value[5], value[6], value[7],
                                      (sea[3] & kRtSeaEnvironment) != 0u ? ", its environment"
                                      : (sea[3] & kRtSeaMask) != 0u      ? ", its shore mask"
                                                                         : ", no environment",
                                      (words[1] & kRtItemLit) != 0u ? ", lit" : ", unlit");
                        name += text;
                    } else if (site_water) {
                        name += site_maps.list_pairs.size() >= 2u ? " [no sea block]" : " [no sea block: no maps]";
                    }
                    // Its shader, its maps (a target's marked) and its constant rows.
                    name += " [shader " + std::to_string(rt_site_shader(site.desc.vertex)) + ", " + std::to_string(site_maps.count) + " maps:";
                    for (std::size_t m = 0; m + 1u < site_maps.list_pairs.size() && m < 16u; m += 2u) {
                        name += (site_maps.list_pairs[m] & core::kTargetMap) != 0u ? " target" : " map";
                    }
                    if (item.constants < list.constants_count && list.constants != nullptr) {
                        name += ", rows " + std::to_string(list.constants[item.constants].vertex_rows) + "+" +
                                std::to_string(list.constants[item.constants].pixel_rows);
                    }
                    name += "]";
                    rt_->frame_item_names.emplace_back(std::move(name));
                }
                core::RtSkinIn skin;
                // Named by the draw (its object's slot and part), not the mesh, which the game sends again as the waves move.
                skin.key = kRtSiteWaterKey | std::uint64_t{item.slot} << 24u | (item.part & 0xFFFFFFu);
                skin.positions = 0u;  // in the water arena, once it is sent after the loop
                skin.vertex_count = corners;
                skin.rows_byte = row * 16u;
                skin.one_matrix = true;
                skin.id = id;
                skin.mask = site_clear ? rt::kMaskBlended : site_prop && !prop_lit ? rt::kMaskSolid : rt::kMaskOpaque | rt::kMaskSolid;
                skin.water_body = site_water ? rt_site_water_body(site_shader) : core::kRtWaterBodyNone;
                if (skin.water_body != core::kRtWaterBodyNone && i < walk_.now->item_bound.size()) {
                    skin.water_at = walk_.now->item_bound[i];
                }
                skin.kind = site_prop && (words[1] & kRtItemAlphaTested) != 0u ? rt::kKindCutout : 0u;
                rt_->frame_water_parts.push_back({id, static_cast<std::uint32_t>(rt_->frame_skins.size()), water_at});
                rt_->frame_skins.push_back(skin);
                if (site_clear) {
                    // Its raster draw left out once its structure is built: the clear layer's visibility names the
                    // draws listed here alone (rt_water_vis), so one left out of them is traced nowhere the eye looks.
                    // No painted film is laid over a traced bubble.
                    rt_->frame_clear_draws.emplace_back(i, skin.key);
                    rt_->frame_water_clear = true;
                    rt_->frame_water_drawn = rt_->frame_water_drawn || site_water;  // the sea by code is water as a mesh of it is: its waves run
                    ++rt_->frame_blended;
                    ++rt_->frame_site_water;
                } else {
                    ++rt_->frame_site_solid;
                }
                continue;
            }
            if (mesh.site_stride != 0u || mesh.positions == 0u || mesh.indices == 0u || mesh.vertex_count == 0u) {
                // A code-drawn glow the raster draws blended (an electric rail, yellow or red by its colour animation's
                // frame, a moving one; a launch star's path, a warp pod's tube) is a
                // chain of lamps along it all the same: by its row's glow at its program's live colour, or by its own
                // constants where no row names it (rt_site_glow_of). Left at this skip with no structure, its chain
                // never ran and no fence lit the grates and walls beside it.
                std::size_t site_links = 0u;
                if (mesh.site_stride >= 12u && second && !look.hidden && block.calc_mode == 0u && block.camera != NEBULA_NONE32 &&
                    (block.flags & NEBULA_BLOCK_AT_CAMERA) == 0u && item.matrix < block.joint_count && block.joints != nullptr) {
                    float glow_colour[3]{};
                    float per_metre = 0.0f;
                    if (look.glow[3] > 0.0f) {
                        std::uint32_t light_masks = 0u;
                        if (material.material != NEBULA_MODEL_NONE) {
                            const core::GpuModel& masks_model = registries_.model(material.model);
                            if (material.material < masks_model.material_light_masks.size()) {
                                light_masks = masks_model.material_light_masks[material.material];
                            }
                        }
                        std::vector<std::uint32_t> site_live;
                        float live_row[3];
                        const float* live_glow = nullptr;
                        const std::uint8_t code = look.glow_source & 31u;
                        if (code >= 1u && code <= 9u && rt_program_live(list, item, light_masks, site_live) &&
                            site_live.size() >= kRtLiveWords && (site_live[0] >> (code - 1u) & 1u) != 0u &&
                            core::rt_row_colour(site_live.data() + 1u, code, live_row)) {
                            live_glow = live_row;
                        }
                        per_metre = std::max(core::rt_live_glow(look, live_glow, glow_colour), 0.0f);
                        if (material.material != NEBULA_MODEL_NONE && site_live.size() >= kRtLiveWords) {
                            rt_glow_by_program(registries_.model(material.model), look, site_live.data(), glow_colour, per_metre);
                        }
                    } else if (look.glow[3] == 0.0f) {
                        const NebulaFrameConstants* const site_rows =
                            item.constants < list.constants_count && list.constants != nullptr ? &list.constants[item.constants] : nullptr;
                        if (!rt_site_glow_of(site_shader, site_rows, glow_colour, per_metre)) {
                            per_metre = 0.0f;
                        }
                    }
                    if (per_metre > 0.0f) {
                        std::vector<RtGlowLink> site_chain;
                        const float(*rows)[4] = block.joints + 3u * item.matrix;
                        registries_.with_live_mesh(item.mesh, [&](const std::byte* vertices, std::uint32_t vertex_bytes, std::uint32_t stride,
                                                                  const std::uint32_t* indices, std::uint32_t index_count) {
                            if (stride == mesh.site_stride) {
                                site_chain = core::rt_ribbon_chain(vertices, vertex_bytes / stride, stride, indices, index_count, rows);
                                if (site_chain.empty()) {
                                    site_chain = core::rt_glow_chain(vertices, vertex_bytes / stride, stride, rows);
                                }
                            }
                        });
                        core::RtLamp lamp;
                        if (const float length = core::rt_lay_strand(lamp, site_chain); length > 0.0f) {
                            lamp.id = core::rt_lamp_id(block.slot, block.generation, item.mesh, 0u);
                            std::copy_n(glow_colour, 3u, lamp.colour);
                            lamp.candela = per_metre * (length / core::kRtUnitsPerMetre);
                            lamp.bare = true;
                            lamp.slot = numbers[item.block];
                            rt_->frame_glow_candidates.push_back({lamp, kRtGlowNoItem, core::rt_lamp_score(lamp, in.world_from_eye)});
                        }
                        site_links = site_chain.size();
                        rt_->frame_glow_chains += site_chain.empty() ? 0u : 1u;
                    }
                }
                ++rt_->frame_left[3];
                if (census && site_links != 0u) {
                    const std::string glow_why = "no structure: code-drawn and blended, the raster's; a glow chain of " + std::to_string(site_links);
                    tell_left(item, glow_why.c_str());
                    continue;
                }
                if (census && mesh.site_stride != 0u) {
                    const std::string site_why = "no structure: code-drawn and blended, not water (the raster's), site shader " + std::to_string(site_shader);
                    tell_left(item, site_why.c_str());
                    continue;
                }
                tell_left(item, mesh.site_stride != 0u ? "no structure: code-drawn and blended, not water (the raster's)" : "no structure");
                continue;  // a mesh rt_want builds no structure for
            }
            if (look.drawn_shadow) {
                ++rt_->frame_left[0];
                tell_left(item, "a shadow drawn by hand");
                continue;  // a shadow drawn by hand (its record's HIT_DRAWN_SHADOW): the tracer casts the real one
            }
            // A stand-in the tracer replaces (the review's traced hidden or lens: a screen-warp layer, a fall's back-face
            // twin, a black hole's painted warp, a cage's dust drawn opaque), however it is drawn, is neither in the
            // tracer's scene nor drawn while it traces. A black hole's core is a lens besides, at its bound's centre: its mesh is the sphere its painted
            // warp fills (its largest side under the bound's scale), where the lens's whole bend ends (3R: rt_apply.hlsl
            // rt_lens); its horizon R a third of it (at the mesh's own width the black disc and its ring stood four
            // times the console's dark disc, the tower behind it swallowed).
            // Where the walk made no bound for a draw (a draw of weighted matrices: the walk bounds rigid draws alone),
            // its joint's rows in the world (calc mode 0: the camera times the joint), the model's root for a weighted
            // draw: its mesh's middle under them, half its box's diagonal by their largest scale.
            const auto joint_bound_of = [&](std::array<float, 4>& bound, float diagonal) {
                if (bound[3] > 0.0f || block.calc_mode != 0u || block.joints == nullptr) {
                    return;
                }
                const core::ModelTables* model = compose_models_.size() > item.block ? compose_models_[item.block] : nullptr;
                std::uint32_t joint = model == nullptr ? item.matrix : 0u;
                if (model != nullptr && item.matrix < model->draw_matrix_count && model->draw_matrices[item.matrix].weighted == 0u) {
                    joint = model->draw_matrices[item.matrix].index;
                }
                if (joint >= block.joint_count) {
                    return;
                }
                const float (*rows)[4] = block.joints + 3u * joint;
                float scale = 0.0f;
                for (unsigned r = 0; r < 3u; ++r) {
                    bound[r] = rows[r][3];
                    for (unsigned c = 0; c < 3u; ++c) {
                        bound[r] += rows[r][c] * 0.5f * (mesh.min[c] + mesh.max[c]);
                    }
                    scale = std::max(scale, std::sqrt(rows[0][r] * rows[0][r] + rows[1][r] * rows[1][r] + rows[2][r] * rows[2][r]));
                }
                bound[3] = 0.5f * diagonal * scale;
            };
            float mesh_side = 0.0f, mesh_diagonal = 0.0f;
            for (unsigned c = 0; c < 3u; ++c) {
                const float e = mesh.max[c] - mesh.min[c];
                mesh_side = std::max(mesh_side, e);
                mesh_diagonal += e * e;
            }
            mesh_diagonal = std::sqrt(mesh_diagonal);
            if (look.hidden) {  // a mirror's view too (rt_review_hidden, RTAAA-022)
                std::array<float, 4> bound =
                    i < walk_.now->item_bound.size() ? walk_.now->item_bound[i] : std::array<float, 4>{0.0f, 0.0f, 0.0f, -1.0f};
                const float side = mesh_side, diagonal = mesh_diagonal;
                rt_->frame_lens_draws += look.lens ? 1u : 0u;
                rt_->frame_lens_why = look.lens ? (bound[3] > 0.0f ? 1u : 0u) | block.calc_mode << 1u | (block.joints != nullptr ? 8u : 0u) : rt_->frame_lens_why;
                if (look.lens) {
                    joint_bound_of(bound, diagonal);
                }
                if (look.lens && bound[3] > 0.0f && diagonal > 0.0f && std::isfinite(bound[0] + bound[1] + bound[2] + bound[3]) &&
                    rt_->frame_lenses.size() < kRtLensesMost) {
                    rt_->frame_lenses.push_back({bound[0], bound[1], bound[2], bound[3] * side / diagonal / kRtLensWarpReach});
                }
                rt_->frame_hidden_traced.push_back(i);
                ++rt_->frame_left[0];
                continue;
            }
            // A mesh whose vertices name their own matrices (Mario, an enemy) has no standing structure (rt_want): posed
            // each frame it is drawn by the skin pass (core/rt_walk.h RtSkinIn), through its vertices' matrices or, drawn
            // under one matrix, through that one. The rows as the draw reads them (draw_walker.cpp, the instance table).
            const bool skinned = mesh.matrices != 0u && !dome;  // a dome is placed by its draw's first matrix
            const bool one_matrix = (item.flags & NEBULA_ITEM_ONE_MATRIX) != 0u;
            const bool rigid = one_matrix || mesh.single_matrix != NEBULA_MODEL_NONE;
            const std::uint32_t add = rigid ? item.matrix * core::kRowsPerMatrix : 0u;
            const std::uint32_t row = base + walk_block_rows_[item.block] + add;
            const std::uint64_t seen_key = std::uint64_t{item.mesh} << 32u | row;
            // Water, falling water and glass of the second layer: the clear layer's (rt_clear.hlsl), its blended draw
            // left out where its structure is built (each draw of it, a mesh drawn twice too; by the draw, not its
            // object's slot, which names the object's other parts as well). Water drawn opaque (a fall's sheet, a shore's
            // shallows) too: the raster leaves it out (rt_review_hidden), so this list is the one way the first interface
            // has of it (rt_water_vis). Listed only where blended, Beach Bowl's two falling sheets (ExFallMatSplash_v)
            // were in no picture at all, the bare rock behind them showing.
            const std::uint32_t look_class = look.look & 255u;
            // A gem the game draws solid (a Star Bit): a solid to every ray, a stone of the clear layer to the eye (core::rt_gem).
            const bool solid_gem = !second && !dome && !later && core::rt_is_gem(look.look, look.index);
            const bool clear_draw =
                solid_gem || core::rt_clear_layer_draw(second, blended, later_clear, water_body, framed_glass, rt_class_clear(look_class));
            if (clear_draw) {
                rt_->frame_water_drawn = rt_->frame_water_drawn || look_class == kRtClassWater;
                rt_->frame_water_clear = rt_->frame_water_clear || water_body || rt_class_water(look_class);
                const bool plain = rt_curved_ && rt_has_curved(mesh) && (item.flags & NEBULA_ITEM_PLAIN_MESH) != 0u;
                rt_->frame_clear_draws.emplace_back(i, plain ? (kRtPlainForm | item.mesh) : std::uint64_t{item.mesh});
            }
            if (!rt_->frame_seen.insert(seen_key).second) {
                // The same mesh at the same row: one item serves both draws, and both draws' pixels name it.
                if (const auto placed = rt_->frame_seen_items.find(seen_key); placed != rt_->frame_seen_items.end()) {
                    rt_->frame_vis_items[i] = placed->second + 1u;
                }
                continue;
            }
            const auto id = static_cast<std::uint32_t>(items.size() / core::kRtItemWords);  // its row of the item table
            if (id >= rt::kItemsMost) {
                break;
            }
            gpu::Address arena = 0u;
            // Its mesh as the surface pass and a ray's hit read it: a skinned draw's vertices each through the matrix
            // its stream names (rt_common.hlsli vertex_rows), as the skin pass poses them, so its pixels take its
            // colour, map and normals as a standing mesh's do.
            const gpu::Address attributes = mesh.made_attributes != 0u ? mesh.made_attributes : mesh.attributes;
            std::uint32_t slot = attributes != 0u ? slot_of(mesh.arena, arena) : kRtMeshNone;
            const auto offset = [&](gpu::Address at) -> std::uint32_t { return static_cast<std::uint32_t>(at - arena); };
            const bool streamed = skinned && !one_matrix;
            // The form the draw shows, and its structure's key: the mesh's own, or its plain form's beside a curved one.
            const bool curved = rt_curved_ && rt_has_curved(mesh) && (item.flags & NEBULA_ITEM_PLAIN_MESH) == 0u;
            const bool plain_beside = rt_curved_ && rt_has_curved(mesh) && !curved;
            const rt::TriangleInput form = rt_form(mesh, curved);
            const std::uint64_t mesh_key = plain_beside ? (kRtPlainForm | item.mesh) : std::uint64_t{item.mesh};
            if (slot != kRtMeshNone &&
                (attributes < arena || form.indices < arena || mesh.positions < arena || (streamed && mesh.matrices < arena))) {
                slot = kRtMeshNone;
            }
            std::uint32_t words[core::kRtItemWords]{};
            words[0] = numbers[item.block];  // what a ray's own surface is: the object's draws
            // Its flags (rt_frame.hlsli): its program sums the key light at the pixel; it takes the game's drop shadows (drawn
            // before the shadow volumes' phase ends); a sheet drawn from both sides; and its light set from 1.
            const NebulaPipelineDesc& program = registries_.pipeline(item.pipeline).desc;
            // A map part whose rows have changed since the stage began (a planet that turns, a lift, a door): dynamic
            // for the radiance cache like a skinned body, so it never writes light into the cache's still cells.
            bool moved_part = false;
            if (!skinned && block.calc_mode == 0u && block.joints != nullptr) {
                const core::ModelTables* model = compose_models_.size() > item.block ? compose_models_[item.block] : nullptr;
                std::uint32_t joint = item.matrix;
                if (model != nullptr && item.matrix < model->draw_matrix_count && model->draw_matrices[item.matrix].weighted == 0u) {
                    joint = model->draw_matrices[item.matrix].index;
                }
                if (joint < block.joint_count) {
                    std::uint64_t hash = 1469598103934665603ull;
                    const auto* bytes = reinterpret_cast<const unsigned char*>(block.joints + 3u * joint);
                    for (std::size_t n = 0; n < sizeof(float) * 12u; ++n) {
                        hash = (hash ^ bytes[n]) * 1099511628211ull;
                    }
                    const std::uint64_t key = std::uint64_t{item.slot} << 32u | item.mesh;
                    const auto [seen, first] = rt_->part_rows.try_emplace(key, hash);
                    if (!first && seen->second != hash) {
                        seen->second = hash;
                        rt_->moved_parts.insert(key);
                    }
                    moved_part = rt_->moved_parts.count(key) != 0u;
                }
            }
            words[1] = kRtItemSurface | (program_lit(program.pixel) ? kRtItemLit : 0u) | (draws.phase != kRtPhaseNoShadow ? kRtItemGround : 0u) |
                       ((program.state >> 15u & 3u) == NEBULA_CULL_NONE ? kRtItemThin : 0u) |
                       (item.light_set != NEBULA_NONE32 && item.light_set < kRtLightSetsMost ? (item.light_set + 1u) << 8u : 0u) |
                       item_set_kind(item) | (skinned || moved_part || item_set_kind(item) == kRtItemSetCharacter ? kRtItemDynamic : 0u) |
                       (dome ? kRtItemSky : 0u);
            words[2] = slot;
            if (slot != kRtMeshNone) {
                words[3] = offset(attributes);
                words[4] = offset(form.indices);
                words[6] = offset(mesh.positions);
            }
            words[5] = mesh.index_bytes;
            words[7] = row;
            // Its colour map, and for an alpha-tested draw (a leaf, a fence, a flower card) its cutout: a ray asks the
            // map at each hit (rt_common.hlsli cutout_there, rt_shade.hlsli rt_hit_read).
            const DrawMap cut = slot != kRtMeshNone ? draw_map_of(registries_, item, material) : DrawMap{};
            const bool froth = (look.optics >> 8u & 255u) > 1u;  // water laid over other water by its alpha (RtLook::optics' body)
            const bool whole_water = second && core::rt_water_whole(look_class, froth);
            words[1] |= second ? core::rt_holed_flags(look_class, froth, cut.holed, cut.cutout ? kRtItemAlphaTested : 0u)
                               : cut.cutout ? kRtItemAlphaTested : 0u;
            const bool clipped = rt_->frame_clip_active && !second &&
                                 (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT == NEBULA_CATEGORY_CLIPPED_MAP_PARTS;
            words[1] |= clipped ? kRtItemClipped : 0u;
            words[8] = cut.map;  // its colour and alpha; kRtNoMap: no map read
            {
                const float map_bias = rt_map_bias(registries_, item, cut.map, walk_.mip_lines, look.warp_coord != 0u);
                std::memcpy(&words[27], &map_bias, sizeof(float));
            }
            // Its cutout states (word 28, their first byte from 1; 0 none): the cook's micromap of the form drawn, read by a
            // ray before the alpha map (rt_common.hlsli cutout_there; E2E P1-4: Metal's structures take no micromap, so
            // every hit on a leaf read its map). None for a draw that shows another model's material: the states are of
            // the mesh's own.
            {
                const gpu::Address states = curved ? mesh.refined_cutout_states : mesh.cutout_states;
                words[28] = cut.cutout && !whole_water && slot != kRtMeshNone && states >= arena && states != 0u && &material == &mesh &&
                                    rt_states_stand(item.mesh, texture_store_, rt_->micromap_pack_key)
                                ? offset(states) + 1u
                                : 0u;
                rt_->frame_cutout_states += words[28] != 0u ? 1u : 0u;
            }
            std::memcpy(&words[9], &cut.from, sizeof(float));
            // The matrix stream's first byte from 1 (a skinned draw's own matrix per vertex); 0: the one row places
            // every vertex.
            words[10] = streamed && slot != kRtMeshNone ? offset(mesh.matrices) + 1u : 0u;
            // What a ray that meets it shows: its material's record (core::RtLook, RTMT).
            words[11] = look.look;
            words[12] = look.colour;
            words[13] = walk_previous_[item.block] + add;
            words[14] = look.through;
            words[15] = look.index;
            // Water the game draws unblended (Beach Bowl's falls, ExFallMatSplash_v; a shore's shallows), the clear layer's,
            // where that layer is untraced (Water, Glass and Crystals off, the reference): nothing traces its
            // body, so it shows itself, the game's own draw of it at its place (rt_surface.hlsl rt_shows_itself), as the
            // title's far Earth does. Lit as a surface by its first map alone, a fall was a smooth dark band with none of
            // the running foam its second map and warp lay over it (gold6 playtest; the original and enhanced looks' art).
            if (second && (state & kRtBlendBits) == 0u && rt_class_water(look_class) &&
                !(core::rt_part_level(rt_requested_parts(), 4u) != 0u &&
                  !::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseReference))) {
                words[15] |= core::kRtLookShowsItself;
            }
            // The skin of a shape the game draws fur over (the frame's fur draws: its slot and the shape its part names).
            if (!second && item.slot != 0u && !rt_->frame_fur_shapes.empty() &&
                std::binary_search(rt_->frame_fur_shapes.begin(), rt_->frame_fur_shapes.end(), core::rt_fur_key(item.slot, item.part))) {
                words[15] |= core::kRtLookFur;
                ++rt_->frame_furred;
            }
            // A gem is as thick as the game draws it. Its measure is its file's: an item's crystal box is 8 units wide there, and taken so
            // it was a sheet with nothing bent in it.
            float thickness = look.thickness;
            if (core::rt_is_gem(look.look, look.index) && i < walk_.now->item_bound.size() && walk_.now->item_bound[i][3] > 0.0f && mesh_diagonal > 0.0f) {
                thickness *= 2.0f * walk_.now->item_bound[i][3] / mesh_diagonal;
            }
            std::memcpy(&words[17], &thickness, sizeof(float));
            // Its colour map again (word 20): a clear-layer draw over the frame's copy or a mirror's view carries no
            // marker; the clear layer traces what lies behind it and never mixes the game's copy in.
            words[20] = words[8];
            words[23] = look.optics;    // its transmission, body and shine (rt_record.h)
            words[23] |= second && (state & kRtBlendBits) == 0u ? kRtOpticsDrawnOpaque : 0u;
            words[24] = look.env_tint;  // its painted reflection's colour
            // Its fog (rt_fog): word 26 names its block from 1, a byte offset after the items.
            if (rt_fog(list, item, fogs)) {
                words[26] = static_cast<std::uint32_t>(fogs.size() / kRtFogWords);
            }
            if (second) {
                const bool clear = rt_class_clear(look_class);
                words[1] |= (state & 3u) == NEBULA_BLEND_ADD && (state >> 6u & 15u) == NEBULA_FACTOR_ONE && !clear ? kRtItemAdds : 0u;
            }
            // Its vertices' de-baking gains (RTGN; rt_shade.hlsli rt_hit_read, rt_surface.hlsl): the first gain's word
            // in the arena, a word a vertex (bits 28-31); 0 where it has none, or fewer than the form it draws.
            if (slot != kRtMeshNone && mesh.gains >= arena && mesh.gain_count >= form.vertex_count && (mesh.gains - arena) % 4u == 0u &&
                (mesh.gains - arena) / 4u < (gpu::Address{1} << 28u)) {
                words[19] = static_cast<std::uint32_t>((mesh.gains - arena) / 4u) | 1u << 28u;
            }
            // What its surface is (rt_record_of): word 18 names its record. The values the game gives its colour program at
            // this draw (registers C0-C2, constants, material and ambient colours: an animated or written register, a
            // galaxy's colour of a model), as the raster's rows take them (material_block.h block_value), are the
            // record's colour as it is now. Not the sky's dome: the lighting sky is measured from its own words.
            std::uint32_t live_block = 0u;  // in `live`, from 1
            record_live.clear();  // the same, of a material whose program is there for its record alone (RtLook record_only)
            const bool programmed = slot != kRtMeshNone && look.program_at != 0u && !dome;
            if (programmed) {
                std::uint32_t light_masks = 0u;  // its channels' lights (MATL light_masks: COLOR0 ALPHA0 COLOR1 ALPHA1)
                if (material.material != NEBULA_MODEL_NONE) {
                    const core::GpuModel& masks_model = registries_.model(material.model);
                    if (material.material < masks_model.material_light_masks.size()) {
                        light_masks = masks_model.material_light_masks[material.material];
                    }
                }
                if (look.record_only) {
                    static_cast<void>(rt_program_live(list, item, light_masks, record_live));
                } else if (rt_program_live(list, item, light_masks, live)) {
                    live_block = static_cast<std::uint32_t>(live.size() / kRtLiveWords);
                }
            }
            pbr::SurfaceRecord worn{};  // the record it shows, where word 18 names one
            // A face of the sky keeps the game's picture, lava or not: Melty Molten's two suns are its whole sky, and by their record
            // one flat red brown stood there.
            if (slot != kRtMeshNone && !dome) {
                // A part held switched off (the Observatory's) keeps the file's paint in its record: the material darkens it to slate
                // (rt_material.hlsli kItemOffShade). The game does it by a half taken off the paint, and by that every paint under mid
                // grey, its lawns and floors, was nothing before the slate was made of it: one black, with no shadow on it.
                const bool held_off = rt_dark_bits(rt_->frame_dark_parts, item.slot, look_class) != 0u;
                const std::uint32_t* const given = core::rt_record_values(
                    held_off, live_block != 0u ? live.data() + std::size_t{live_block - 1u} * kRtLiveWords : !record_live.empty() ? record_live.data() : nullptr);
                // Its finished picture, unless a texture pack puts another in the place of one that went into it.
                std::uint32_t made = pbr::kNoTexture;
                if (material.made.picture != 0u) {
                    // While the packs are still being listed any of them may be replaced.
                    bool packed = rt_->micromap_pack_key == TextureStore::kPackPending ||
                                  (rt_->micromap_pack_key != 0u && material.made.source_count > core::kRtMadeSources);
                    for (std::uint32_t n = 0u; rt_->micromap_pack_key != 0u && n < std::min(material.made.source_count, core::kRtMadeSources); ++n) {
                        packed = packed || texture_store_.texture_pack_replaces(material.made.sources[n]);
                    }
                    const std::uint32_t picture = packed ? 0u : registries_.pictures().texture(material.made.picture);
                    if (const TextureHandle handle = picture != 0u ? texture_store_.handle(picture) : TextureHandle{}; handle.resource != nullptr) {
                        texture_store_.touch(picture);  // named: the budget keeps its levels
                        made = renderer_.texture_slot(handle) & pbr::kNoTexture;
                    }
                }
                if (const std::optional<pbr::SurfaceRecord> record = rt_record_of(registries_, item, material, cut, given, made)) {
                    pbr::SurfaceRecord shown = *record;
                    if (core::rt_is_gem(words[11], words[15])) {
                        core::rt_gem(!second, words[12], words[15], words[23], shown);
                    }
                    core::rt_glass_hue(words[11], words[12], words[15], shown);
                    words[18] = kRtRecordFlag | rt_->frame_records.add(shown);  // its place, set after the items
                    // Its pictures' coordinate where that is not the mesh's first, which is the one in the vertex a ray reads.
                    words[22] = core::rt_later_word(mesh.later, core::rt_record_coordinate(shown), mesh.further, mesh.further_stride, arena);
                    words[11] = core::rt_look_of_record(words[11], shown);
                    worn = shown;
                }
                // Paint on the surface under it: how it lies there and how much of that it covers (item words 30 and 31).
                const core::RtPaintBlend paint =
                    second ? core::rt_paint_blend(state, look_class, !later, program_written(program.vertex)) : core::RtPaintBlend::None;
                if (paint != core::RtPaintBlend::None) {
                    rt_paint_words(registries_, item, material, cut, given, paint, core::rt_paint_weighed(state), words);
                    tell_left(item, "paint: laid on the surface under it");
                }
            }
            // Its coordinates (rt_coordinates: its painted reflection's, its colour map's where a matrix moves it): word
            // 21 names its block from 1, a byte offset after the items. A solid thing's colour map is its record's, read through the
            // coordinate the record says; a cutout's holes and the second layer's covers are read by their program's own.
            rt_->frame_painted[0] += look.environment != 0xFFu ? 1u : 0u;
            rt_->frame_painted[1] += cut.environment != kRtNoMap ? 1u : 0u;
            const bool by_place = words[18] != 0u && core::rt_record_lit_by_place(worn);
            const std::uint32_t colour_by = words[18] != 0u ? core::rt_colour_read_by(worn, look.base_coord, second, cut.cutout) : look.base_coord;
            const std::uint32_t colour_map = colour_by != look.base_coord ? worn.words[11] & pbr::kNoTexture : cut.map;
            if (slot != kRtMeshNone && rt_coordinates(list, item, colour_map, colour_by, cut.environment, cut.environment_wrap, look, by_place, environments)) {
                words[21] = static_cast<std::uint32_t>(environments.size() / kRtEnvironmentWords);
                rt_->frame_painted[2] += (environments[environments.size() - kRtEnvironmentWords + 3u] & kRtCoordEnvironment) != 0u ? 1u : 0u;
            }
            // A glowing part (its record's glow, rt_glow.tsv's row or the cook's rule: a lamp's bulb, a coin, a star, a
            // rail, lava) lights what is near it as an emitter of the frame's list (RtEmitter kind 1): a sphere about its
            // bound in the world (the walk's R5.7 bound, a rigid draw's), of its glow's colour as the game has it now
            // (rt_record.h rt_live_glow: a lamp the game dims, tints or turns off) and its glow's strength: candela, or
            // a luminance by the part's true size (I = L pi r^2, core::rt_round_radius; a chain's and a cone's by their own
            // measure times kRtGlowShare).
            // Listed and a glowing body (word 14 bits 24, 25): a ray that lights something takes its light through the
            // list alone, and it never lights its own object. A part with no bound (skinned) or wider than an emitter
            // may be (a lava sea) is an area light (kRtItemArea): it lights by the rays that meet it; one the game draws
            // from its own vertices (an electric rail's spark) a chain of emitters along them (rt_glow_chain). A
            // blended glowing part (the rail's spark, a star's halo) lights as an opaque one does.
            // A glowing body that lights as a lamp (not a lava sea, not a rail's chain): the rays that see meet it, the
            // sun's and the lamps' shadow rays pass it (kMaskGlow), so a Li'l Cinder over the sand throws its glow on
            // the ground and no black shadow under itself.
            // A glowing line (a strand: a fence's beam, a ring) stands in no light's way, the sun's neither: kMaskOpaque alone.
            bool glow_body = false, glow_line = false;
            if (look.glow[3] != 0.0f && !dome) {
                ++rt_->frame_glow_draws;
                std::array<float, 4> bound =
                    i < walk_.now->item_bound.size() ? walk_.now->item_bound[i] : std::array<float, 4>{0.0f, 0.0f, 0.0f, -1.0f};
                // A skinned glowing body (a Luma, Li'l Cinder, a Boo, an Amp, a powered-up Mario's glow) has no bound of
                // the walk's: by its model's root it is a lamp of the list too, so its light reaches what is near it by
                // the lamps' sampled rays, not only by the gathered rays that happen to meet it (an area light alone
                // lit nothing a frame's few rays missed: the Lumas and Li'l Cinders gave no light).
                if (skinned) {
                    joint_bound_of(bound, mesh_diagonal);
                    rt_->frame_glow_skinned += bound[3] > 0.0f ? 1u : 0u;
                }
                // Its true size as a round glow (core::rt_round_radius): the bound is some three times a ball's radius.
                float round_radius = 0.0f;
                if (block.calc_mode == 0u && block.joints != nullptr) {
                    const core::ModelTables* model = compose_models_.size() > item.block ? compose_models_[item.block] : nullptr;
                    std::uint32_t joint = model == nullptr ? item.matrix : 0u;
                    if (model != nullptr && item.matrix < model->draw_matrix_count && model->draw_matrices[item.matrix].weighted == 0u) {
                        joint = model->draw_matrices[item.matrix].index;
                    }
                    if (joint < block.joint_count) {
                        round_radius = core::rt_round_radius(mesh.min, mesh.max, block.joints + 3u * joint);
                    }
                }
                round_radius = round_radius > 0.0f ? round_radius : bound[3] / 3.0f;
                // Its row's colour at this draw, where the game gives the program's values (rt_program_live: mask, then
                // the values) and that row among them.
                float live_row[3];
                const float* live_glow = nullptr;
                const std::uint8_t code = look.glow_source & 31u;
                if (live_block != 0u && code >= 1u && code <= 9u) {
                    const std::uint32_t* given = live.data() + std::size_t{live_block - 1u} * kRtLiveWords;
                    if ((given[0] >> (code - 1u) & 1u) != 0u && core::rt_row_colour(given + 1u, code, live_row)) {
                        live_glow = live_row;
                    }
                }
                float colour[3];
                float strength = core::rt_live_glow(look, live_glow, colour);
                // Its row's own colour and light, kept for the star core: how bright its lamp is over the whole plaza.
                float one_colour[3] = {colour[0], colour[1], colour[2]};
                const float one_strength = strength;
                if (live_block != 0u && !skinned && material.material != NEBULA_MODEL_NONE) {
                    rt_glow_by_program(registries_.model(material.model), look, live.data() + std::size_t{live_block - 1u} * kRtLiveWords, colour, strength);
                }
                // A skinned body's live colour is its animation (Rainbow Mario's cycling hue, a Luma's), not a lamp the
                // game turns up: its row's candela is its most, the live colour's hue and its dimming kept. By the live
                // colour over the cooked one (a dark frame of the cycle) each of Rainbow Mario's parts lit at 8 x its
                // row's 1500 cd, 12000 (D16).
                if (skinned && strength > look.glow[3] && look.glow[3] > 0.0f) {
                    strength = look.glow[3];
                }
                // A gold with candela of its own is one lamp up to the Grand Star's 480: no ray takes its light by chance (rt_hit_emission).
                const float lamp_most = strength > 0.0f && rt_metal(material) ? 600.0f : core::kRtGlowMostRadius;
                const bool lamp_fits = bound[3] > 0.0f && bound[3] <= lamp_most && std::isfinite(bound[0] + bound[1] + bound[2]);
                // What a sparkle's owner lights by (rt_drop_owned): a body that shines now and is a lamp, by its true
                // size. A wide mesh's bound took in the sparkles of everything near it, and left floors unlit.
                if (lamp_fits && strength != 0.0f) {
                    rt_->frame_glow_bodies.push_back({bound[0], bound[1], bound[2], std::min(round_radius, 300.0f)});
                }
                // The Observatory's star core's own glow (a glow by luminance whose body stands within the landmark lamp's,
                // rt_takes_lamps): its live colour, its size and its light by its luminance are the landmark lamp's, the
                // core's one light (a lamp of its own besides lit the plaza twice, in two colours). It makes no lamp here.
                bool star_core = false;
                if (strength < 0.0f && bound[3] > 0.0f && std::isfinite(bound[0] + bound[1] + bound[2] + bound[3])) {
                    for (const core::RtLamp& landmark : rt_->frame_lamp_input) {
                        const float dx = bound[0] - landmark.position[0], dy = bound[1] - landmark.position[1],
                                    dz = bound[2] - landmark.position[2];
                        if (landmark.macro && dx * dx + dy * dy + dz * dz <= landmark.radius * landmark.radius) {
                            star_core = true;
                            break;
                        }
                    }
                }
                if (star_core) {
                    // White with a little of the hue the game draws it in now (rt_landmark_hue), as bright to the eye as its row
                    // makes it in the row's own colour.
                    float light[3];
                    core::rt_landmark_hue(colour, light);
                    const auto bright = [](const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
                    const float candela = core::rt_round_candela(-(one_strength < 0.0f ? one_strength : strength), round_radius) * bright(one_colour) / bright(light);
                    if (!rt_->frame_core_found || candela > rt_->frame_core_candela) {
                        rt_->frame_core_found = true;
                        std::copy_n(light, 3u, rt_->frame_core_colour);
                        std::copy_n(bound.data(), 4u, rt_->frame_core_body);
                        rt_->frame_core_candela = candela;
                    }
                }
                const float lamp_strength = star_core ? 0.0f : strength;
                // Rock with lava in it (kRtLookHotHue): a lamp at its bound's centre stood inside the rock, facing none of
                // it, and as its own body lit none of it either. It is an area light: the rays that meet its veins take
                // their emission (rt_shade.hlsli rt_hit_emission), so its rock and the ground about it take its glow.
                const bool hot_rock = (look.index & core::kRtLookHotHue) != 0u;
                float sides[3] = {mesh.max[0] - mesh.min[0], mesh.max[1] - mesh.min[1], mesh.max[2] - mesh.min[2]};
                std::sort(sides, sides + 3);
                bool long_shape = std::isfinite(sides[2]) && sides[2] > kRtGlowLongShape * std::max(sides[1], 1e-3f);
                if (!long_shape && lamp_strength != 0.0f && lamp_fits && !hot_rock && mesh.area >= 0.0f) {
                    long_shape = mesh.area < kRtGlowThinShare * sides[2] * sides[2];  // a model mesh's surface
                } else if (!long_shape && lamp_strength != 0.0f && lamp_fits && !hot_rock && mesh.site_stride >= 12u) {
                    registries_.with_live_mesh(item.mesh, [&](const std::byte* vertices, std::uint32_t vertex_bytes, std::uint32_t stride,
                                                              const std::uint32_t* list, std::uint32_t list_count) {
                        if (stride == mesh.site_stride) {
                            long_shape = rt_glow_thinness(vertices, vertex_bytes / stride, stride, list, list_count, sides[2]) < kRtGlowThinShare;
                        }
                    });
                }
                // A cone of light (core::rt_cone_of: the flat translucent cone under Captain Toad's headlamp, Megaleg's
                // and Kingfin's eye beams, the mansions' glaring lights), drawn from its own vertices under one world
                // matrix: a spotlight along it (a beam that widens, its candela the row's), its light on what the cone
                // falls on and in the air in it, never a lamp about the cone's middle that lit every way. Its draws stand.
                // A model's mesh by its shape measured when it was registered (GpuMesh::cone, rt_cone.h), under the joint
                // its draw matrix names; a code-drawn mesh measured from its vertices here. By the code-drawn path alone no
                // model's cone was ever found (C6).
                core::RtCone cone;
                bool coned = false;
                if (lamp_strength != 0.0f && !skinned && block.calc_mode == 0u && block.camera != NEBULA_NONE32 &&
                    (block.flags & NEBULA_BLOCK_AT_CAMERA) == 0u && block.joints != nullptr) {
                    if (mesh.site_stride >= 12u && item.matrix < block.joint_count) {
                        const float(*rows)[4] = block.joints + 3u * item.matrix;
                        registries_.with_live_mesh(item.mesh, [&](const std::byte* vertices, std::uint32_t vertex_bytes, std::uint32_t stride,
                                                                  const std::uint32_t*, std::uint32_t) {
                            if (stride == mesh.site_stride) {
                                coned = core::rt_cone_of(reinterpret_cast<const unsigned char*>(vertices), vertex_bytes / stride, stride,
                                                         mesh.min, mesh.max, rows, cone);
                            }
                        });
                    } else if (mesh.site_stride == 0u && mesh.cone.found && mesh.single_matrix != NEBULA_MODEL_NONE) {  // one joint's space
                        const core::ModelTables* model = compose_models_.size() > item.block ? compose_models_[item.block] : nullptr;
                        std::uint32_t joint = model == nullptr ? item.matrix : NEBULA_NONE32;
                        if (model != nullptr && item.matrix < model->draw_matrix_count && model->draw_matrices[item.matrix].weighted == 0u) {
                            joint = model->draw_matrices[item.matrix].index;
                        }
                        if (joint < block.joint_count) {
                            coned = core::rt_cone_place(mesh.cone, block.joints + 3u * joint, cone);
                        }
                    }
                }
                // A lamp its row names a spot (rt_glow.tsv spot: Captain Toad's headlamp, a flat disc no cone test can
                // find): from its bound's centre along its mesh's thinnest side (model +z for the headlamp), turned by the
                // joint it is drawn under, its row's cones about that axis.
                float spot_way[3]{};
                bool rowed_spot = false, spot_flipped = false;
                if (lamp_strength != 0.0f && !coned && look.spot_outer > 0.0f && block.joints != nullptr && block.calc_mode == 0u &&
                    block.camera != NEBULA_NONE32 && (block.flags & NEBULA_BLOCK_AT_CAMERA) == 0u) {
                    const core::ModelTables* model = compose_models_.size() > item.block ? compose_models_[item.block] : nullptr;
                    std::uint32_t joint = model == nullptr ? item.matrix : NEBULA_NONE32;
                    if (model != nullptr && item.matrix < model->draw_matrix_count && model->draw_matrices[item.matrix].weighted == 0u) {
                        joint = model->draw_matrices[item.matrix].index;
                    }
                    const float local[3] = {mesh.max[0] - mesh.min[0], mesh.max[1] - mesh.min[1], mesh.max[2] - mesh.min[2]};
                    const unsigned thin = local[0] <= local[1] && local[0] <= local[2] ? 0u : local[1] <= local[2] ? 1u : 2u;
                    if (joint < block.joint_count) {
                        const float(*rows)[4] = block.joints + 3u * joint;
                        const float way[3] = {rows[0][thin], rows[1][thin], rows[2][thin]};
                        const float length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
                        // Out from the joint it hangs on (Toad's head): the lamp stands in front of the joint's origin,
                        // so its way is the side of the axis the lamp lies on. Pointed back, its cone lit his own head
                        // white at 450 cd from a few units (RTAAA-038); out, his head is behind the disc, past the cone.
                        const float off[3] = {bound[0] - rows[0][3], bound[1] - rows[1][3], bound[2] - rows[2][3]};
                        const float side = off[0] * way[0] + off[1] * way[1] + off[2] * way[2] < 0.0f ? -1.0f : 1.0f;
                        if (length > 1e-6f && std::isfinite(length)) {
                            for (unsigned c = 0; c < 3u; ++c) {
                                spot_way[c] = side * way[c] / length;
                            }
                            rowed_spot = true;
                            spot_flipped = side < 0.0f;
                        }
                    }
                }
                // Its chain, where it is not one lamp and the game drew it from its own vertices under one world matrix.
                // A glowing surface by its luminance (a row's negative strength: a lava sea, a sun's face), opaque and
                // neither long nor thin, is no chain: it is an area light, met by the rays, its light where its surface
                // is. Melty Molten's lava sea (48 x 105 x 138 metres, its surface 1.4 times its longest side squared)
                // was a chain of 15 point lamps at its vertices' cells, and the volcano standing in it took no light from
                // it at 30 cd/m2 or 500 (owner 12-17: lava a genuine light). A candela row (a room's lamp fixtures,
                // RTAAA-033) stays a chain.
                const bool surface_glow = core::glow_lights_by_surface(lamp_strength, long_shape, second);
                std::vector<RtGlowLink> chain;
                if (lamp_strength != 0.0f && (!lamp_fits || long_shape) && !hot_rock && !coned && !rowed_spot && !surface_glow &&
                    mesh.site_stride >= 12u) {
                    if (block.calc_mode == 0u && block.camera != NEBULA_NONE32 && (block.flags & NEBULA_BLOCK_AT_CAMERA) == 0u &&
                        item.matrix < block.joint_count && block.joints != nullptr) {
                        const float(*rows)[4] = block.joints + 3u * item.matrix;
                        registries_.with_live_mesh(item.mesh, [&](const std::byte* vertices, std::uint32_t vertex_bytes, std::uint32_t stride,
                                                                  const std::uint32_t* indices, std::uint32_t index_count) {
                            if (stride == mesh.site_stride) {
                                chain = core::rt_ribbon_chain(vertices, vertex_bytes / stride, stride, indices, index_count, rows);
                                if (chain.empty()) {
                                    chain = core::rt_glow_chain(vertices, vertex_bytes / stride, stride, rows);
                                }
                            }
                        });
                    }
                } else if (lamp_strength != 0.0f && (!lamp_fits || long_shape) && !hot_rock && !coned && !rowed_spot && mesh.site_stride == 0u &&
                           mesh.spine.points.size() >= 3u && !surface_glow && core::glow_lights_as_chain(sides, mesh.area, second) &&
                           block.calc_mode == 0u && block.camera != NEBULA_NONE32 &&
                           (block.flags & NEBULA_BLOCK_AT_CAMERA) == 0u && block.joints != nullptr) {
                    // A model's long glowing part (an electric rail's model, RTQA-022): the chain along its spine
                    // (GpuMesh::spine) under its joint's rows, as joint_bound_of takes them. One lamp at its middle
                    // lit the ground by the rail's ends at a fraction. A blended one the game grows past one lamp (the
                    // RingBeamer's ring, every glowing mesh's spine, registries.cpp mesh_spine_of) too: it has no area
                    // light, an opaque part's, and lit nothing (RTAAA-049). An opaque one keeps its area light. A skinned
                    // one (its draw matrix weighted) is placed under its model's root, as joint_bound_of places it: left
                    // out, a long skinned glow was one lamp at its middle (C6).
                    const core::ModelTables* model = compose_models_.size() > item.block ? compose_models_[item.block] : nullptr;
                    std::uint32_t joint = model == nullptr ? item.matrix : 0u;
                    if (model != nullptr && item.matrix < model->draw_matrix_count && model->draw_matrices[item.matrix].weighted == 0u) {
                        joint = model->draw_matrices[item.matrix].index;
                    }
                    // A part drawn through several joints (the RingBeamer's ring: three) stands each point under its own.
                    std::vector<float> posed;
                    float posed_rows[3][4];
                    const auto joint_of = [&](std::uint32_t matrix) {
                        return model != nullptr && matrix < model->draw_matrix_count && model->draw_matrices[matrix].weighted == 0u
                                   ? std::uint32_t{model->draw_matrices[matrix].index}
                                   : 0u;
                    };
                    if ((item.flags & NEBULA_ITEM_ONE_MATRIX) == 0u && model != nullptr &&
                        core::rt_spine_posed(mesh.spine, block.joints, block.joint_count, joint_of, posed, posed_rows)) {
                        chain = core::rt_glow_chain(reinterpret_cast<const std::byte*>(posed.data()),
                                                    static_cast<std::uint32_t>(posed.size() / 3u), 12u, posed_rows);
                    } else if (joint < block.joint_count) {
                        chain = core::rt_glow_chain(reinterpret_cast<const std::byte*>(mesh.spine.points.data()),
                                                    static_cast<std::uint32_t>(mesh.spine.points.size() / 3u), 12u,
                                                    block.joints + 3u * joint);
                    }
                }
                // Its panes' joint, where it is a scatter of lit faces under one joint.
                const float(*pane_rows)[4] = nullptr;
                if (!mesh.panes.empty() && block.calc_mode == 0u && block.camera != NEBULA_NONE32 &&
                    (block.flags & NEBULA_BLOCK_AT_CAMERA) == 0u && block.joints != nullptr) {
                    const core::ModelTables* model = compose_models_.size() > item.block ? compose_models_[item.block] : nullptr;
                    std::uint32_t joint = model == nullptr ? item.matrix : NEBULA_NONE32;
                    if (model != nullptr && item.matrix < model->draw_matrix_count && model->draw_matrices[item.matrix].weighted == 0u) {
                        joint = model->draw_matrices[item.matrix].index;
                    }
                    pane_rows = joint < block.joint_count ? block.joints + 3u * joint : nullptr;
                }
                if (census && lamp_strength != 0.0f && glow_shapes_told < 24u) {
                    ++glow_shapes_told;
                    const core::GpuModel* const shape_model = mesh.material != NEBULA_MODEL_NONE ? &registries_.model(mesh.model) : nullptr;
                    const char* const shape_name = shape_model != nullptr && mesh.material < shape_model->material_names.size()
                                                       ? shape_model->material_names[mesh.material].c_str()
                                                       : "(no name)";
                    const float share = mesh.area >= 0.0f && sides[2] > 0.0f ? mesh.area / (sides[2] * sides[2]) : -1.0f;
                    std::fprintf(stderr, "[rt] glowing draw %s: sides %.0f %.0f %.0f, surface share %.3f, %s, %s, stride %u, "
                                 "chain %zu, panes %zu, %s%s\n",
                                 shape_name, static_cast<double>(sides[0]), static_cast<double>(sides[1]), static_cast<double>(sides[2]),
                                 static_cast<double>(share), lamp_fits ? "fits a lamp" : "past a lamp", long_shape ? "long" : "not long",
                                 unsigned{mesh.site_stride}, chain.size(), mesh.panes.size(), coned ? "a cone" : rowed_spot ? (spot_flipped ? "its row's spot, out along -axis" : "its row's spot, out along +axis") : "no cone",
                                 hot_rock ? ", hot rock" : "");
                }
                // The chain is one light (rt_lay_strand): a per-metre strength over its length once, a luminance over the side it shows.
                core::RtLamp strand;
                if (const float length = core::rt_lay_strand(strand, chain); length > 0.0f) {
                    core::RtLamp& lamp = strand;
                    glow_line = !second && strength > 0.0f;  // a beam; a lit surface (a luminance) stands in the way as before
                    rt_->frame_glow_unshadowed += glow_line ? 1u : 0u;
                    lamp.id = core::rt_lamp_id(block.slot, block.generation, item.mesh, 0u);
                    std::copy_n(colour, 3u, lamp.colour);
                    // A rod of fire by an added picture (an eye beamer's beam, a turning drum's): one straight link in a fire's colour.
                    lamp.flame = blended && chain.size() == 1u && colour[2] < 0.25f * colour[0];
                    const float metres = length / core::kRtUnitsPerMetre;
                    lamp.candela = strength > 0.0f ? strength * metres : -strength * metres * (2.0f * lamp.radius / core::kRtUnitsPerMetre) * kRtGlowShare;
                    lamp.slot = numbers[item.block];
                    rt_->frame_glow_candidates.push_back({lamp, static_cast<std::uint32_t>(items.size() / core::kRtItemWords),
                                                          core::rt_lamp_score(lamp, in.world_from_eye)});
                }
                if (coned) {
                    // A spotlight from the cone's apex along it (Captain Toad's headlamp from his helmet, a boss's eye): whole
                    // within kRtSpotInnerShare of the measured cone's half angle, none past it, its row's candela on its
                    // axis and a lamp's falloff from there. As a beam as wide as the cone, its light spread over the cone's
                    // width, it washed the walls beside him as much as the pool ahead of him.
                    core::RtLamp lamp;
                    lamp.id = core::rt_lamp_id(block.slot, block.generation, item.mesh, 0x100u);
                    std::copy_n(cone.apex, 3u, lamp.position);
                    std::copy_n(cone.way, 3u, lamp.direction);
                    std::copy_n(colour, 3u, lamp.colour);
                    lamp.radius = cone.radius;
                    // Its cones: its row's where the row names a spot (rt_glow.tsv's reviewed angles: Kingfin 4.4, Megaleg
                    // 15.5), the apex and axis the mesh's; else the measured cone's half angle.
                    lamp.outer_degrees = look.spot_outer > 0.0f ? look.spot_outer : std::atan(cone.spread) * (180.0f / 3.14159265f);
                    lamp.inner_degrees = look.spot_outer > 0.0f ? look.spot_inner : lamp.outer_degrees * core::kRtSpotInnerShare;
                    const float wide_metres = (cone.radius + cone.spread * cone.length) / core::kRtUnitsPerMetre;
                    lamp.candela = strength > 0.0f ? strength : -strength * 3.14159265f * wide_metres * wide_metres * kRtGlowShare;
                    lamp.kind = core::kRtEmitterSpot;
                    lamp.slot = numbers[item.block];
                    rt_->frame_beam_lamps.push_back(lamp);
                    ++rt_->frame_glow_cones;
                } else if (rowed_spot) {
                    core::RtLamp lamp;
                    lamp.id = core::rt_lamp_id(block.slot, block.generation, item.mesh, 0x100u);
                    std::copy_n(bound.data(), 3u, lamp.position);
                    std::copy_n(spot_way, 3u, lamp.direction);
                    std::copy_n(colour, 3u, lamp.colour);
                    lamp.radius = round_radius;
                    lamp.outer_degrees = look.spot_outer;
                    lamp.inner_degrees = look.spot_inner;
                    lamp.candela = strength > 0.0f ? strength : core::rt_round_candela(-strength, round_radius);
                    lamp.kind = core::kRtEmitterSpot;
                    lamp.slot = numbers[item.block];
                    rt_->frame_beam_lamps.push_back(lamp);
                    ++rt_->frame_glow_cones;
                } else if (!chain.empty()) {
                    ++rt_->frame_glow_chains;
                } else if (lamp_strength != 0.0f && lamp_fits && !hot_rock) {
                    glow_body = !second;
                    rt_->frame_glow_unshadowed += glow_body ? 1u : 0u;
                    core::RtLamp lamp;
                    lamp.id = core::rt_lamp_id(block.slot, block.generation, item.mesh, 0u);
                    std::copy_n(bound.data(), 3u, lamp.position);
                    lamp.radius = round_radius;
                    std::copy_n(colour, 3u, lamp.colour);
                    lamp.candela = strength > 0.0f ? strength : core::rt_round_candela(-strength, round_radius);
                    lamp.kind = 1u;
                    lamp.slot = numbers[item.block];
                    // A being's glow (skinned, or a character's: Fire Mario, Boo Mario, a Luma) stands at its body's
                    // middle, inside it: it lights none of its own parts (kRtShapeOwnBody).
                    lamp.own_body = skinned || item_set_kind(item) == kRtItemSetCharacter;
                    // A lamp or an area light once the frame has seen every candidate (rt_keep_glow_lamps): word 14's
                    // listed bits, or kRtItemArea, set on this item then.
                    rt_->frame_glow_candidates.push_back({lamp, static_cast<std::uint32_t>(items.size() / core::kRtItemWords),
                                                          core::rt_lamp_score(lamp, in.world_from_eye), std::max(strength, 0.0f)});
                } else if (lamp_strength < 0.0f && !second && pane_rows != nullptr) {
                    // A town's lit windows (GpuMesh::panes): a lamp each, the kRtPaneLampsMost that light the view most
                    // with the others' light on them (rt_keep_panes). The whole mesh counts as listed (rt_shade.hlsli RtHit::listed): no ray that chances on a window brings
                    // its light a second time, nor a far window's that has no lamp now.
                    words[14] |= 1u << 24u;
                    std::vector<core::RtLamp> panes;
                    panes.reserve(mesh.panes.size());
                    for (std::size_t n = 0; n < mesh.panes.size(); ++n) {
                        core::RtLamp lamp;
                        if (core::rt_place_pane(lamp, mesh.panes[n], pane_rows, -strength)) {
                            lamp.id = core::rt_lamp_id(block.slot, block.generation, item.mesh, static_cast<std::uint32_t>(n));
                            std::copy_n(colour, 3u, lamp.colour);
                            lamp.slot = numbers[item.block];
                            panes.push_back(lamp);
                        }
                    }
                    core::rt_keep_panes(panes, core::kRtPaneLampsMost, in.world_from_eye);
                    for (const core::RtLamp& pane : panes) {
                        rt_->frame_glow_candidates.push_back({pane, kRtGlowNoItem, core::rt_lamp_score(pane, in.world_from_eye)});
                    }
                    ++rt_->frame_glow_chains;
                } else if (lamp_strength != 0.0f && !second && !::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseNoGlow)) {
                    // (rt-no-glow: no glowing body is an area light either; its surface shows itself, lights nothing.)
                    words[1] |= kRtItemArea;
                    ++rt_->frame_area_lights;
                    // Its bound's far side past the gathered rays' reach from the eye (Bowser Jr.'s Lava Reactor's lava
                    // sun, a backdrop some tens of thousands of units off): those rays look on for it, else the rock
                    // faces turned to it took the black of space where the game paints them in its red light.
                    if (bound[3] > 0.0f && std::isfinite(bound[0] + bound[1] + bound[2] + bound[3])) {
                        const float dx = bound[0] - in.world_from_eye[0][3], dy = bound[1] - in.world_from_eye[1][3],
                                    dz = bound[2] - in.world_from_eye[2][3];
                        const float reach = std::sqrt(dx * dx + dy * dy + dz * dz) + bound[3];
                        rt_->frame_area_reach = std::max(rt_->frame_area_reach, reach);
                        rt_->frame_far_glow |= reach > core::kRtIndirectReach;
                    }
                }
                if (strength != 0.0f && (skinned || item_set_kind(item) == kRtItemSetCharacter)) {
                    words[1] |= kRtItemBeing;
                }
            }
            // A hot body by its name (lava, a sun: hit_record.rs GLOW_NAME) shows its own colour whatever light reaches it,
            // at the luminance it lights with (its glow's, rt_glow.tsv class:lava 500 cd/m2, at the frame before's white):
            // what the eye sees of it and what it sends every ray that meets it are one number. At its art's colour alone
            // (the emission bytes of a record with none: the stage's white) Melty Molten's lava sea stood
            // as bright as its sunlit sand, and as an area light lit its rock no more than the sand did (owner 12-17).
            if (look.glow_source >> 5u == core::kRtmtGlowName) {
                words[1] |= kRtItemHot;
                if (look.glow[3] < 0.0f && std::isfinite(look.glow[3])) {
                    words[14] = (words[14] & ~0xFFFFFFu) | core::rt_hot_emission_bytes(look.glow, rt_->hot_white);
                }
            }
            words[1] |= rt_dark_bits(rt_->frame_dark_parts, item.slot, words[core::kRtItemClassWord] & 255u);
            // Whether it changes by itself: by its values, its pictures and the rows they lie by; water always. Not the sky's dome: every mirror shows it, and what
            // drifts there is behind all else.
            if (!dome) {
                const std::uint32_t* const given = live_block != 0u ? live.data() + std::size_t{live_block - 1u} * kRtLiveWords : !record_live.empty() ? record_live.data() : nullptr;
                core::RtItemLook shows;
                if (given != nullptr) {
                    std::copy_n(given, shows.values.size(), shows.values.begin());
                }
                shows.pictures = {cut.map, worn.words[11] & pbr::kNoTexture};
                if (words[21] != 0u) {
                    std::memcpy(shows.rows.data(), environments.data() + environments.size() - kRtEnvironmentWords + kRtMovedRowsAt, sizeof(shows.rows));
                }
                const std::uint64_t name = (std::uint64_t{item.slot} << 32u | item.mesh) * 0x9E3779B97F4A7C15ull ^ (std::uint64_t{block.generation} << 32u | item.matrix);
                words[core::kRtItemChangesWord] = rt_->item_changes.told(name, shows) || rt_class_water(look_class) ? core::kRtItemChanges : 0u;
            }
            items.insert(items.end(), std::begin(words), std::end(words));
            rt_vis_name(*rt_, i, id, clear_draw);
            rt_->frame_seen_items.emplace(seen_key, id);
            // What a ray that meets a draw after the point reads (the game draws it over the traced picture, so only
            // reflections, glass and shadows show it): its record and the draw's values for its colour (live, or
            // listed rows the tracer does not read), its first map and its record's colour.
            if (census && later) {
                const core::GpuModel* const reads_model = material.material != NEBULA_MODEL_NONE ? &registries_.model(material.model) : nullptr;
                std::string reads = reads_model != nullptr && material.material < reads_model->material_names.size()
                                        ? reads_model->material_names[material.material]
                                        : std::string("(no name)");
                const bool listed = item.constants < list.constants_count && list.constants[item.constants].rows != nullptr;
                char text[256];
                std::snprintf(text, sizeof(text),
                              " record %s, values %s, map %s, colour %06x, colour coordinate %u, other coordinate %u, "
                              "painted reflection %s",
                              words[18] != 0u ? "yes" : "no",
                              live_block != 0u ? "live" : listed ? "listed rows" : "cooked",
                              words[8] == kRtNoMap ? "none" : "yes", words[12] & 0xFFFFFFu, unsigned{colour_by},
                              unsigned{look.other_coord}, words[21] != 0u ? "block" : "none");
                reads += text;
                // The live block's words (rt_common.hlsli rt_program_colour_over): its mask, then registers C0-C2, the
                // constants, the material and ambient colours as the draw gives them.
                if (live_block != 0u) {
                    reads += ", live";
                    for (std::uint32_t k = 0u; k < kRtLiveWords; ++k) {
                        std::snprintf(text, sizeof(text), " %08x", live[(live_block - 1u) * kRtLiveWords + k]);
                        reads += text;
                    }
                }
                later_reads += later_reads.empty() ? reads : "; " + reads;
            }
            if (census) {
                const core::GpuModel* named_model = material.material != NEBULA_MODEL_NONE ? &registries_.model(material.model) : nullptr;
                const bool has_name = named_model != nullptr && material.material < named_model->material_names.size() &&
                                      !named_model->material_names[material.material].empty();
                std::string name = has_name ? named_model->material_names[material.material] : std::string("(no name)");
                // Its light set (from 1, as the set lines), its kind and whether its key follows the camera (the raster
                // lights it from the eye); whether its program sums the lights.
                if (item.light_set < list.light_set_count) {
                    const NebulaFrameLightSet& set = list.light_sets[item.light_set];
                    const bool key_follows = set.follow_first < list.light_follow_count && (list.light_follow[set.follow_first] & 1u) != 0u;
                    // Its channels' light masks (colour, alpha, second colour, second alpha; bit n light n), as the cook
                    // gives them.
                    char masks[48] = "";
                    if (named_model != nullptr && material.material < named_model->material_light_masks.size()) {
                        std::snprintf(masks, sizeof(masks), ", masks %08x", named_model->material_light_masks[material.material]);
                    }
                    name += " (set " + std::to_string(item.light_set + 1u) + ", " + std::to_string(set.count) + " lights" +
                            (item_set_kind(item) == kRtItemSetCharacter ? ", a character's" : "") +
                            (key_follows ? ", its key follows the camera" : "") + ((words[1] & kRtItemLit) != 0u ? ", lit" : ", unlit") +
                            masks + ")";
                }
                // Its kind and light as the tracer reads them: word 1 (hot, area, listed kinds), word 14 (emission bytes,
                // listed bits), word 15 (index or metal kind, tint keep).
                {
                    char words_told[64];
                    std::snprintf(words_told, sizeof(words_told), " [words 1 %08x, 14 %08x, 15 %08x]", words[1], words[14], words[15]);
                    name += words_told;
                }
                // What a ray that meets it reads for its colour: its program on the draw's own values (live), on the cooked
                // ones, or no program (the record's colour by its map and vertex).
                // Why none: the cook gave it none, its mesh has no slot, its program's arena found no slot of the
                // passes' eight (a material drawn from another model's arena), or the sky's dome.
                // Why cooked: the draw gives its whole block as rows (no form slot: its registers by the rows' places,
                // rt_program_live), it has no slot, or nothing is over its slot (an instance, the ambient, its own).
                const NebulaFrameConstants* given = item.constants < list.constants_count ? &list.constants[item.constants] : nullptr;
                const char* const cooked = given == nullptr                 ? "values cooked: no constants]"
                                           : given->rows != nullptr         ? "values cooked: the draw gives rows]"
                                           : given->slot == NEBULA_NONE32   ? "values cooked: no slot]"
                                                                            : "values cooked: nothing over its slot]";
                name += words[18] != 0u                                           ? " [record, "
                        : material.surface.record == core::RtRecordUse::kNoRecord ? " [no record: none cooked, "
                        : dome                                                    ? " [no record: the dome, "
                                                                                  : " [no record: its map is not the draw's, ";
                if (live_block != 0u) {  // which values the draw gives (rt_program_live's mask), and registers C0 to C2 of them
                    const std::uint32_t* const values = live.data() + std::size_t{live_block - 1u} * kRtLiveWords;
                    char given_text[96];
                    std::snprintf(given_text, sizeof(given_text), "values live %03x: %08x %08x %08x %08x %08x %08x]", values[0], values[1], values[2],
                                  values[3], values[4], values[5], values[6]);
                    name += given_text;
                } else {
                    name += cooked;
                }
                // Its painted reflection as the tracer has it: its map found in the draw's table, its coordinate, its block
                // made (rt_coordinates), or why not; and the clear layer's.
                if (look.environment != 0xFFu) {
                    const bool listed = item.constants < list.constants_count && list.constants[item.constants].rows != nullptr;
                    name += std::string(" [painted reflection: map ") + (cut.environment != kRtNoMap ? std::string("found")
                                                                       : "missing: " + rt_environment_missing_why(registries_, item, material, slot != kRtMeshNone)) +
                            ", coordinate " +
                            std::to_string(look.env_coord) + ", block " + (words[21] != 0u ? "made" : listed ? "none (listed rows)" : "none") + "]";
                }
                // Its colour map's coordinate where a matrix moves it (rt_coordinates' kRtCoordBase rows), as the tracer
                // reads it: the two rows, or none.
                if (colour_by != 0u) {
                    const std::size_t block_at = words[21] != 0u ? std::size_t{words[21] - 1u} * kRtEnvironmentWords : 0u;
                    const bool base_made = words[21] != 0u && block_at + kRtEnvironmentWords <= environments.size() &&
                                           (environments[block_at + 3u] & kRtCoordBase) != 0u;
                    char rows_text[160] = "none";
                    if (base_made) {
                        float r[8];
                        std::memcpy(r, &environments[block_at + 16u], sizeof(r));
                        std::snprintf(rows_text, sizeof(rows_text), "%.3g %.3g %.3g %.3g / %.3g %.3g %.3g %.3g", static_cast<double>(r[0]),
                                      static_cast<double>(r[1]), static_cast<double>(r[2]), static_cast<double>(r[3]), static_cast<double>(r[4]),
                                      static_cast<double>(r[5]), static_cast<double>(r[6]), static_cast<double>(r[7]));
                    }
                    name += " [colour coordinate " + std::to_string(colour_by) + ": " + rows_text + "]";
                }
                // Its program's other coordinate (RtLook::other_coord) and whether its rows are in its block.
                if (look.other_coord != 0u) {
                    const std::size_t block_at = words[21] != 0u ? std::size_t{words[21] - 1u} * kRtEnvironmentWords : 0u;
                    const bool other_made = words[21] != 0u && block_at + kRtEnvironmentWords <= environments.size() &&
                                            (environments[block_at + 3u] & kRtCoordOtherRows) != 0u;
                    char other_text[160] = "none";
                    if (other_made) {
                        float r[8];
                        std::memcpy(r, &environments[block_at + 40u], sizeof(r));
                        std::snprintf(other_text, sizeof(other_text), "%.3g %.3g %.3g %.3g / %.3g %.3g %.3g %.3g", static_cast<double>(r[0]),
                                      static_cast<double>(r[1]), static_cast<double>(r[2]), static_cast<double>(r[3]), static_cast<double>(r[4]),
                                      static_cast<double>(r[5]), static_cast<double>(r[6]), static_cast<double>(r[7]));
                    }
                    name += " [other coordinate " + std::to_string(look.other_coord) + (look.other_own ? " (own)" : "") + ": " + other_text + "]";
                }
                // Its colour map's warp (RtLook::warp_coord) as its block holds it: the warp map's coordinate's rows and the
                // draw's warp matrix, or none.
                if (look.warp_coord != 0u) {
                    const std::size_t block_at = words[21] != 0u ? std::size_t{words[21] - 1u} * kRtEnvironmentWords : 0u;
                    const bool made = words[21] != 0u && block_at + kRtEnvironmentWords <= environments.size();
                    const std::uint32_t flags = made ? environments[block_at + 3u] : 0u;
                    char warp_text[320] = "no block";
                    if (made) {
                        float r[16];
                        std::memcpy(r, &environments[block_at + 24u], sizeof(r));
                        std::snprintf(warp_text, sizeof(warp_text),
                                      "%s%s%s rows %.3g %.3g %.3g %.3g / %.3g %.3g %.3g %.3g matrix %.3g %.3g %.3g %.3g / %.3g %.3g %.3g %.3g",
                                      (flags & kRtCoordWarp) != 0u ? "on" : "off", (flags & kRtCoordWarpRows) != 0u ? ", rows" : "",
                                      (flags & kRtCoordWarpMatrix) != 0u ? ", the draw's matrix" : ", the cooked matrix",
                                      static_cast<double>(r[0]), static_cast<double>(r[1]), static_cast<double>(r[2]), static_cast<double>(r[3]),
                                      static_cast<double>(r[4]), static_cast<double>(r[5]), static_cast<double>(r[6]), static_cast<double>(r[7]),
                                      static_cast<double>(r[8]), static_cast<double>(r[9]), static_cast<double>(r[10]), static_cast<double>(r[11]),
                                      static_cast<double>(r[12]), static_cast<double>(r[13]), static_cast<double>(r[14]), static_cast<double>(r[15]));
                    }
                    name += " [warp coordinate " + std::to_string(look.warp_coord) + ", matrix " + std::to_string(look.warp_matrix) + ", map " +
                            std::to_string(look.warp_map) + ": " + warp_text + "]";
                }
                // Its maps' level biases as the raster's sampler adds them (rt_map_bias): the colour map's (word 27),
                // then each of its table's that has one, by its place.
                {
                    float first = 0.0f;
                    std::memcpy(&first, &words[27], sizeof(float));
                    const core::TextureTable& table = registries_.table(item.textures);
                    std::string biases;
                    // Each map's sampler as the raster takes it: the bias it adds, its levels' least and most, its
                    // level filter (0 the first level only, 1 the nearest, 2 between) and its minifying filter.
                    for (std::uint32_t n = 0; n < table.count && n < table.list.size() && std::size_t{n} * 2u + 1u < table.list_pairs.size(); ++n) {
                        const float b = rt_map_bias(registries_, item, table.list_pairs[std::size_t{n} * 2u], walk_.mip_lines, look.warp_coord != 0u);
                        const NebulaFrameTexture& t = table.list[n];
                        char one[96];
                        std::snprintf(one, sizeof(one), " %u:%+.2f lod %.2f..%.2f mip %u min %u", n, static_cast<double>(b),
                                      static_cast<double>(t.min_lod), static_cast<double>(t.max_lod), static_cast<unsigned>(t.mip_filter),
                                      static_cast<unsigned>(t.min_linear));
                        biases += one;
                    }
                    if (first != 0.0f || !biases.empty()) {
                        char head[40];
                        std::snprintf(head, sizeof(head), " [map levels %+.2f;", static_cast<double>(first));
                        name += head + biases + "]";
                    }
                }
                // Its fog as the tracer lays it (rt_fog): its type, range and colour; none where its form has none.
                if (words[26] != 0u && std::size_t{words[26]} * kRtFogWords <= fogs.size()) {
                    const std::size_t fog_at = std::size_t{words[26] - 1u} * kRtFogWords;
                    float range[2];
                    std::memcpy(range, &fogs[fog_at], sizeof(range));
                    const std::uint32_t tint = fogs[fog_at + 4u];
                    char fog_text[128];
                    std::snprintf(fog_text, sizeof(fog_text), " [fog type %u: %.0f to %.0f, colour %u %u %u]", tint >> 24u,
                                  static_cast<double>(range[0]), static_cast<double>(range[1]), tint & 255u, tint >> 8u & 255u,
                                  tint >> 16u & 255u);
                    name += fog_text;
                } else {
                    name += " [no fog]";
                }
                if (second) {
                    // How it joined the layer: drawn over the frame's copy (framed glass), blended, or water drawn opaque;
                    // and its colour map (word 8) as the clear pass reads it.
                    name += " [clear layer, class " + std::to_string(look_class) +
                            (framed_glass ? ", over the frame's copy" : blended ? ", blended" : water_body ? ", water" : "") +
                            (words[8] == kRtNoMap ? ", no map" : ", its map") + "]";
                }
                rt_->frame_item_names.emplace_back(std::move(name));
            }
            rt_->frame_player_placed += player(item) ? 1u : 0u;
            rt_->frame_looks += look.known ? 1u : 0u;
            // The game's own mirror view: a draw under the mirror camera's matrices (the inverted Mario the console laid
            // under Freezeflame's ice) or of its mirror objects. The traced ice reflects the real model; the copy is placed
            // (every index kept) and met by no ray (rt::kPlacedMirrorView).
            const std::uint32_t item_camera = item.block < walk_.now->block_camera.size() ? walk_.now->block_camera[item.block] : NEBULA_NONE32;
            // The player's floor copy (core::rt_floor_copy_draw: his body under the reflected pose) is one too.
            const std::uint32_t item_category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
            const bool mirror_view =
                (item_camera < list.camera_count && list.cameras[item_camera].role == NEBULA_CAMERA_MIRROR) ||
                item_category == NEBULA_CATEGORY_MIRROR_MAP_OBJ ||
                core::rt_floor_copy_draw(item_category, program_written(registries_.pipeline(item.pipeline).desc.vertex) ? 1u : 0u,
                                         registries_.pipeline(item.pipeline).desc.state);
            // A skinned copy of the mirror's camera is met by no ray: left out before it takes a number, or the real body's key
            // moved by one with the copy's coming and going, and its structure and its poses were the other's.
            if (skinned && mirror_view) {
                continue;
            }
            if (skinned) {
                core::RtSkinIn skin;
                const std::uint32_t draw = rt_->frame_skin_draws[item.mesh]++;
                skin.key = rt::kSkinKeyBit | std::uint64_t{draw} << 32u | item.mesh;  // never a standing mesh's key
                skin.positions = mesh.positions;
                skin.matrices = mesh.matrices;
                skin.indices = form.indices;
                skin.vertex_count = form.vertex_count;
                skin.index_count = form.index_count;
                skin.index_bytes = mesh.index_bytes;
                skin.rows_byte = row * 16u;
                skin.one_matrix = one_matrix;
                skin.id = id;
                // The compose pass's `moving` for the block (draw_walker.cpp plan_compose): paired with its motions, not a
                // placed view's.
                const bool pose_moving = walk_.between && walk_.now->motion_ready && walk_.before != nullptr &&
                                         (item.block >= walk_block_placed_.size() || walk_block_placed_[item.block] == 0u);
                rt_pose_joints(list, item, item.mesh, mesh, walk_cameras_, *walk_.now, walk_.before, pose_moving, walk_.time.t,
                               *rt_, skin);
                // A blended skinned body (a Boo, a ghost's veil) is posed as an opaque one is and joins the second layer a
                // ray passes through (kMaskBlended), its raster draw kept: reflections and the light see it as the
                // screen does.
                skin.mask = second ? rt::kMaskBlended : rt::kMaskOpaque | (glow_line ? 0u : glow_body ? rt::kMaskGlow : rt::kMaskSolid);
                skin.mask |= solid_gem ? rt::kMaskBlended : 0u;
                // Its faces as its material culls them, as a placed draw's below: a one-sided skinned leaf or cloth is
                // met from its drawn side alone (101410: fluffleaf's cards folded back on themselves, both faces met).
                skin.faces = rt::faces_of_cull((rt_solid_site(i) ? core::rt_near_side(program.state) : program.state) >> 15u & 3u, solid_gem || (second && rt_class_clear(look_class)));
                rt_->frame_blended += second ? 1u : 0u;
                rt_->frame_framed_glass += framed_glass ? 1u : 0u;
                skin.mirror_view = mirror_view;
                rt_->frame_skins.push_back(skin);
                continue;
            }
            core::RtInstanceIn instance;
            instance.mirror_view = mirror_view;
            instance.rows_at = row * 16u;
            if (plain_beside) {
                rt_->want(mesh_key, form);  // built once, the first frame an item asks it
                if (!rt_->micromap_decided(mesh_key)) {
                    rt_want_micromap(*rt_, mesh_key, item.mesh, false, form, texture_store_, rt_->micromap_pack_key);
                }
            }
            instance.key = mesh_key;
            instance.id = id;
            // The faces its draw shows (rt_scene.cpp Scene::add): a ray that sees as the raster does (the eye's) passes the
            // back of a one-sided draw, as Beach Bowl's ground seen from behind in front of the far sea.
            // Water, falling water and glass of the second layer are an interface a ray meets from either side (the
            // camera under the sea, a glass shell's far wall): both faces, their back-face twins left out (RtLook::twin).
            instance.faces = rt::faces_of_cull((rt_solid_site(i) ? core::rt_near_side(program.state) : program.state) >> 15u & 3u, solid_gem || (second && rt_class_clear(look_class)));
            // A model's water (not falling water: no ring body is a fall) gives a pool's or an area's traced rings their
            // item, and stands aside for them (core/rt_walk.h RtInstanceIn::water_body). A wall of the water's model is no
            // body's surface: it stays (Beach Bowl's cup, whose gaps the curtain round it was drawn over).
            instance.water_body = second && core::rt_look_body_water(look) ? core::kRtWaterBodyModel : core::kRtWaterBodyNone;
            if ((instance.water_body != core::kRtWaterBodyNone || look_class == kRtClassWater) && i < walk_.now->item_bound.size()) {
                instance.water_at = walk_.now->item_bound[i];  // (of every water: RtWaterBox)
            }
            instance.mask = dome     ? rt::kMaskSky
                            : second ? rt::kMaskBlended
                            : glow_line && !clipped ? rt::kMaskOpaque
                            : glow_body && !clipped ? rt::kMaskOpaque | rt::kMaskGlow
                                     : rt::kMaskOpaque | (cut.cutout || clipped ? rt::kMaskCutout : rt::kMaskSolid);
            instance.mask |= solid_gem ? rt::kMaskBlended : 0u;
            instance.kind = (cut.cutout || clipped) && !dome && !second ? rt::kKindCutout | (clipped ? rt::kKindClipped : 0u) : 0u;
            rt_->frame_cutouts += cut.cutout && !dome && !second ? 1u : 0u;
            rt_->frame_blended += second ? 1u : 0u;
            rt_->frame_framed_glass += framed_glass ? 1u : 0u;
            rt_->frame_domes += dome ? 1u : 0u;
            instances.push_back(instance);
        }
    }
    if (census && left_names != rt_->left_names_told) {
        rt_->left_names_told = left_names;
        if (!left_names.empty()) {
            std::fprintf(stderr, "[rt] frame %llu: draws the tracer leaves out: %s\n", static_cast<unsigned long long>(frame_index_), left_names.c_str());
        }
    }
    if (later_reads != rt_->later_reads_told) {
        rt_->later_reads_told = later_reads;
        if (!later_reads.empty()) {
            std::fprintf(stderr, "[rt] frame %llu: what a ray reads after the tracer's point: %s\n",
                         static_cast<unsigned long long>(frame_index_), later_reads.c_str());
        }
    }
    // Code-drawn water's corners, gathered above, sent in one piece and bound as an arena of their own. Without room (the
    // eight arenas taken, no upload memory) its draws stay the raster's.
    if (!rt_->frame_water_parts.empty()) {
        const std::size_t water_bytes = rt_->frame_water_words.size() * 4u;
        const UploadRing::Allocation water =
            arenas < rt::kPassMeshArenas ? renderer_.constant_ring().allocate(water_bytes, 256u) : UploadRing::Allocation{};
        if (water.cpu != nullptr) {
            std::memcpy(water.cpu, rt_->frame_water_words.data(), water_bytes);
            std::uint32_t water_offset = 0u;
            in.mesh[arenas] = rt_->backend().view_of(water.gpu, water_bytes, water_offset);
            in.mesh_at[arenas] = water_offset;
            for (const auto& part : rt_->frame_water_parts) {
                items[std::size_t{part.id} * core::kRtItemWords + 2u] = arenas;
                rt_->frame_skins[part.skin].positions = water.gpu + part.at;
            }
            ++arenas;
        } else {
            for (auto part = rt_->frame_water_parts.rbegin(); part != rt_->frame_water_parts.rend(); ++part) {
                rt_->frame_skins.erase(rt_->frame_skins.begin() + part->skin);
            }
            std::erase_if(rt_->frame_clear_draws, [](const auto& draw) { return (draw.second >> 62u) == 3u; });
            const auto parts = static_cast<std::uint32_t>(rt_->frame_water_parts.size());
            if (census) {
                std::fprintf(stderr, "[rt] frame %llu: %u code-drawn parts (%zu bytes) left out with no structure: %s\n",
                             static_cast<unsigned long long>(frame_index_), parts, water_bytes,
                             arenas >= rt::kPassMeshArenas ? "every mesh arena taken" : "no upload memory for them");
            }
            rt_->frame_blended -= rt_->frame_site_water;
            rt_->frame_left[3] += parts;
            rt_->frame_site_water = 0u;
            rt_->frame_site_solid = 0u;
        }
    }
    if (census && rt_->frame_bubble_draws + rt_->frame_bubbles_left != 0u) {
        std::fprintf(stderr, "[rt] frame %llu: bubbles: %u traced as spheres in %u draws, %u left as the game's sprites\n",
                     static_cast<unsigned long long>(frame_index_), rt_->frame_bubbles, rt_->frame_bubble_draws, rt_->frame_bubbles_left);
    }
    rt_hold_unseen_glows(*rt_, in);
    // A lamp beam that has a glowing body along it is that body's light (rt_light_volumes).
    std::erase_if(rt_->frame_beam_lamps, [&](const core::RtLamp& beam) {
        return std::any_of(rt_->frame_glow_candidates.begin(), rt_->frame_glow_candidates.end(),
                           [&](const core::RtWalk::GlowCandidate& c) { return core::rt_beam_has_body(beam, c.lamp); });
    });
    rt_keep_glow_lamps(*rt_, items);
    // A sparkle on a thing that shines already (a Power Star, a lava sea) is its picture, not a second light.
    core::rt_drop_owned(rt_->frame_effect_lamps, rt_->frame_glow_bodies);
    rt_steady_effect_lamps(*rt_);
    const std::size_t item_count = items.size() / core::kRtItemWords;  // before the blocks join them
    if (rt_->frame_clip_active) {
        items.resize((items.size() + 3u) & ~std::size_t{3u});  // on 16 bytes
        in.clip[0] = static_cast<std::uint32_t>(items.size() * 4u);
        in.clip[1] = static_cast<std::uint32_t>(rt_->frame_clip_words.size() / kRtClipWords);
        in.clip[2] = 1u;  // the parts show inside the paint (FallOutFieldDraw fills over the rest)
        items.insert(items.end(), rt_->frame_clip_words.begin(), rt_->frame_clip_words.end());
        if (rt_->frame_clip_edge_key != 0u) {
            // The edge glow's colour after the volumes (rt_apply.hlsl), its picture read in rt_scene_end.
            in.clip[2] |= kRtClipEdge;
            for (const float c : rt_->frame_clip_edge) {
                const float held = std::clamp(c, 0.0f, 1.0f);
                std::uint32_t word = 0u;
                std::memcpy(&word, &held, sizeof(word));
                items.push_back(word);
            }
        }
    }
    // The surfaces' decals (W4d: the game's footprints), as the list holds them: the scene camera's eye space is the
    // tracer's. rt_surface.hlsl puts them on the opaque surfaces before any light.
    in.decals[0] = in.decals[1] = 0u;
    if (list.surface_decals != nullptr && list.surface_decal_count != 0u) {
        items.resize((items.size() + 3u) & ~std::size_t{3u});  // on 16 bytes
        const std::uint32_t count = std::min<std::uint32_t>(list.surface_decal_count, NEBULA_SURFACE_DECALS_MOST);
        static_assert(sizeof(NebulaSurfaceDecal) == 16u * sizeof(std::uint32_t), "a decal is sixteen words");
        const std::size_t at = items.size();
        in.decals[0] = static_cast<std::uint32_t>(at * 4u);
        in.decals[1] = count;
        items.resize(at + std::size_t{count} * 16u);
        std::memcpy(items.data() + at, list.surface_decals, std::size_t{count} * sizeof(NebulaSurfaceDecal));
    }
    if (rt_->frame_records.size() != 0u) {
        const std::uint32_t first = rt_->frame_records.append_to(items);
        for (std::size_t n = 0; n < item_count; ++n) {
            std::uint32_t& word = items[n * core::kRtItemWords + 18u];
            word += word != 0u ? first : 0u;
        }
    }
    if (!environments.empty()) {
        items.resize((items.size() + 3u) & ~std::size_t{3u});  // on 16 bytes
        const auto first = static_cast<std::uint32_t>(items.size() * 4u);
        for (std::size_t n = 0; n < item_count; ++n) {
            std::uint32_t& word = items[n * core::kRtItemWords + 21u];
            if (word != 0u) {
                word = first + (word - 1u) * kRtEnvironmentWords * 4u;
            }
        }
        items.insert(items.end(), environments.begin(), environments.end());
    }
    if (!seas.empty()) {
        items.resize((items.size() + 3u) & ~std::size_t{3u});  // on 16 bytes
        const auto first = static_cast<std::uint32_t>(items.size() * 4u);
        for (const std::uint32_t sea_item : rt_->frame_sea_items) {
            std::uint32_t& word = items[std::size_t{sea_item} * core::kRtItemWords + 17u];
            word = first + (word - 1u) * kRtSeaWords * 4u;
        }
        items.insert(items.end(), seas.begin(), seas.end());
    }
    if (!fogs.empty()) {
        items.resize((items.size() + 3u) & ~std::size_t{3u});  // on 16 bytes
        const auto first = static_cast<std::uint32_t>(items.size() * 4u);
        for (std::size_t n = 0; n < item_count; ++n) {
            std::uint32_t& word = items[n * core::kRtItemWords + 26u];
            if (word != 0u) {
                word = first + (word - 1u) * kRtFogWords * 4u;
            }
        }
        items.insert(items.end(), fogs.begin(), fogs.end());
    }
    // The mirror sprites (rt_mirror_sprites, and the bubbles left as sprites): the head (RtWalk::sprite_head), then kRtSpriteWords each.
    core::RtWalk::keep_left_sprites(rt_->frame_sprites, rt_->frame_bubble_sprites, rt_->frame_clear_draws);
    if (!rt_->frame_sprites.empty()) {
        items.resize((items.size() + 3u) & ~std::size_t{3u});  // on 16 bytes
        in.clip[3] = static_cast<std::uint32_t>(items.size() * 4u);
        const auto head = core::RtWalk::sprite_head(rt_->frame_sprites);
        items.insert(items.end(), head.begin(), head.end());
        for (const core::RtWalk::MirrorSprite& sprite : rt_->frame_sprites) {
            items.insert(items.end(), std::begin(sprite.words), std::end(sprite.words));
        }
    }
}

// Each light set's lights for the shaders (t2, rt_common.hlsli g_sets), for a lit alpha channel (rt_set_alpha). Its fill
// slot (kRtSetFillFloats) stays zero: the game's camera rig's fill (light 1, unshadowed, following the camera) is no
// light of ray tracing's; the traced sky, bounce and lamps fill a face turned from the sun.
void RenderCore::rt_set_fills(const NebulaFrameList& list, const Affine34& view_now, core::RtFrameInput& in) {
    std::vector<float>& fills = rt_->frame_set_fills;
    const std::size_t sets = std::min<std::size_t>(list.light_set_count, kRtLightSetsMost);
    fills.assign(sets * kRtSetFloats, 0.0f);
    // The set's lights as the raster reads them (program.hlsli one_light_term), in the eye's space: a world light's place
    // by the view, its direction by the view's turn (the compose pass's); a light that follows the camera as given.
    const auto finite = [](float v) { return std::isfinite(v) ? v : 0.0f; };
    const auto rows = [&](const NebulaFrameLightSet& set, float* out) {
        std::uint32_t kept = 0u;
        for (std::uint32_t n = 0; n < set.count && n < kRtSetLightsMost && set.first + n < list.light_count; ++n) {
            const NebulaFrameLight& light = list.lights[set.first + n];
            const std::uint32_t word = set.follow_first + n / 32u;
            const bool follows = word < list.light_follow_count && (list.light_follow[word] >> (n % 32u) & 1u) != 0u;
            float place[3]{}, way[3]{};
            if (follows) {
                std::memcpy(place, light.position, sizeof(place));
                std::memcpy(way, light.direction, sizeof(way));
            } else {
                affine_transform_point(view_now, light.position, place);
                for (int r = 0; r < 3; ++r) {
                    way[r] = view_now[r * 4u] * light.direction[0] + view_now[r * 4u + 1u] * light.direction[1] +
                             view_now[r * 4u + 2u] * light.direction[2];
                }
            }
            float* row = out + kRtSetFillFloats + 4u + std::size_t{n} * 16u;
            const float values[16] = {light.color[0], light.color[1], light.color[2], light.color[3], light.angle[0], light.angle[1],
                                      light.angle[2], light.distance[0], light.distance[1], light.distance[2], place[0], place[1],
                                      place[2], way[0], way[1], way[2]};
            for (int v = 0; v < 16; ++v) {
                row[v] = finite(values[v]);
            }
            kept = n + 1u;
        }
        std::memcpy(out + kRtSetFillFloats, &kept, sizeof(kept));
    };
    for (std::size_t s = 0; s < sets; ++s) {
        float* out = fills.data() + s * kRtSetFloats;
        rows(list.light_sets[s], out);
    }
    in.sets = fills;
}

// The light a closed room's own air carries (rt_room.hlsli rt_room_light): what the game lights a thing by at every draw, the
// ambient colour and the key light of the light area it stands in (LightDirector: an area's own row of the stage's light data,
// else the zone's; light 0 of the draw's set), as the eye sees a white ball by them (rt_room_seen). The camera's own fill,
// light 1, is left out: a room does not turn with the eye. The mean of the draws', eased over half a second, so the way through
// a door has no step. How much of it a place takes is the light cache's to say: outdoors, none.
void RenderCore::rt_room(const NebulaFrameList& list, core::RtFrameInput& in) {
    struct Light {
        std::uint32_t pair, set;
        float seen[3];
    };
    std::array<Light, 32> known;  // a frame has a handful of areas; what does not fit is worked out again
    std::size_t known_count = 0u;
    double sum[3]{};
    std::uint32_t draws = 0u;
    for (std::uint32_t i = 0; i < list.item_count; ++i) {
        const std::uint32_t c = list.items[i].constants, set = list.items[i].light_set;
        const std::uint32_t pair = c < list.constants_count ? list.constants[c].ambient : NEBULA_NONE32;
        if (pair == NEBULA_NONE32 || pair >= list.ambient_count) {
            continue;
        }
        const auto end = known.begin() + known_count;
        auto at = std::find_if(known.begin(), end, [&](const Light& l) { return l.pair == pair && l.set == set; });
        if (at == end) {
            at = known.begin() + std::min(known_count, known.size() - 1u);
            known_count = std::min(known_count + 1u, known.size());
            const bool keyed = set < list.light_set_count && list.light_sets[set].count != 0u && list.light_sets[set].first < list.light_count;
            const float* ambient = list.ambients[std::size_t{pair} * 2u];
            at->pair = pair;
            at->set = set;
            for (int k = 0; k < 3; ++k) {
                at->seen[k] = core::rt_room_seen(ambient[k], keyed ? list.lights[list.light_sets[set].first].color[k] / 255.0f : 0.0f);
            }
        }
        for (int k = 0; k < 3; ++k) {
            sum[k] += at->seen[k];
        }
        ++draws;
    }
    const std::uint32_t stage = core::rt_stage_now();
    const bool begins = rt_->room_stage != stage;
    if (draws != 0u) {
        const float step = begins ? 1.0f : 1.0f - std::exp(-2.0f * std::clamp(rt_->frame_interval, 0.0f, 0.1f));
        for (int k = 0; k < 3; ++k) {
            rt_->room[k] += (static_cast<float>(sum[k] / draws) - rt_->room[k]) * step;
        }
        rt_->room_stage = stage;
    } else if (begins) {
        std::fill_n(rt_->room, 3u, 0.0f);
    }
    std::copy_n(rt_->room, 3u, in.room);
    // The nearest eight places water falls in, and their rings' phase (a wave every 0.45 s).
    std::sort(rt_->frame_falls.begin(), rt_->frame_falls.end(), [](const auto& a, const auto& b) { return a[4] < b[4]; });
    for (std::size_t k = 0; k < 8u && k < rt_->frame_falls.size(); ++k) {
        std::copy_n(rt_->frame_falls[k].begin(), 4u, in.water_falls[k]);
    }
    rt_->falls_phase = std::fmod(rt_->falls_phase + std::clamp(rt_->frame_interval, 0.0f, 0.1f) * 14.0f, 6.2831853f);
    in.water_falls_phase = rt_->falls_phase;
    const float level = 0.2126f * rt_->room[0] + 0.7152f * rt_->room[1] + 0.0722f * rt_->room[2];
    if (std::fabs(level - rt_->room_told) > 0.02f) {
        rt_->room_told = level;
        std::fprintf(stderr, "[rt] a closed room's own light here: %.3f %.3f %.3f of the stage's white (the game's light on %u draws)\n",
                     static_cast<double>(rt_->room[0]), static_cast<double>(rt_->room[1]), static_cast<double>(rt_->room[2]), draws);
    }
}

// The sun the tracer traces, in the eye's space, its light and the sky's: the stage's own (the pak's record of it,
// rt_records.h), one way and one brightness for as long as the stage is played. Nothing here counts what the frame
// draws: chosen by its draws, Beach Bowl's light jumped threefold as the camera turned (RB-19). A stage the pak has no
// record of (a mod's) has its row's way, else the game's sun object, else the brightest part of its sky, else overhead.
void RenderCore::rt_sun(const NebulaFrameList& list, const Affine34& view_now, core::RtFrameInput& in) {
    const std::uint32_t stage_hash = core::rt_stage_now();
    const core::RtStage& stage = core::rt_stage_row(stage_hash);
    const std::optional<core::RtStageRecord> record = core::rt_surfaces().stage(stage_hash);
    using Sun = core::RtStage::Sun;
    const auto to_eye = [&](const float (&world)[3], float (&eye)[3]) {
        for (unsigned r = 0; r < 3u; ++r) {
            eye[r] = view_now[r * 4u] * world[0] + view_now[r * 4u + 1u] * world[1] + view_now[r * 4u + 2u] * world[2];
        }
    };
    const auto to_world = [&](const float (&eye)[3], float (&world)[3]) {
        for (unsigned c = 0; c < 3u; ++c) {
            world[c] = in.world_from_eye[c][0] * eye[0] + in.world_from_eye[c][1] * eye[1] + in.world_from_eye[c][2] * eye[2];
        }
    };
    // The way the sky's mean is counted about: the stage's one (rt_walk.h RtSkyAxis), told once.
    {
        const float up_now[3] = {in.up[0], in.up[1], in.up[2]};
        float up_there[3];
        to_world(up_now, up_there);
        const bool held = rt_->sky_axis.held && rt_->sky_axis.stage == stage_hash;
        core::rt_sky_axis_step(rt_->sky_axis, stage_hash, list.world_steps, up_there);
        std::copy_n(rt_->sky_axis.way, 3u, in.sky_axis);
        if (rt_->sky_axis.held && !held) {
            std::fprintf(stderr, "[rt] the sky's mean is counted about %.3f %.3f %.3f on the stage %08x\n", static_cast<double>(in.sky_axis[0]),
                         static_cast<double>(in.sky_axis[1]), static_cast<double>(in.sky_axis[2]), static_cast<unsigned>(stage_hash));
        }
    }
    float toward[3]{};
    const char* source = "none";
    in.sun_both_ways = record && record->key.both_ways;
    const float up_size = vector_length(in.up);
    const bool stands = up_size > 0.5f && std::isfinite(up_size);
    if (record) {
        if (record->key.body != pbr::kNoSun) {
            to_eye({record->key.toward.x, record->key.toward.y, record->key.toward.z}, toward);
            source = record->key.both_ways         ? "the stage's two bodies across from each other (each surface's own side's)"
                     : pbr::is_sun(record->key.kind) ? "the stage's own sun"
                                                     : "the stage's brightest body (it has no sun)";
        }
    } else if (stage.sun == Sun::Fixed) {
        to_eye(stage.direction, toward);
        source = "the stage's row";
    } else if (stage.sun != Sun::None) {
        // The game names its sun only on the frames its object is drawn: the stage keeps the last one it named, in the
        // world, so the traced sun stays one sun.
        NebulaRtSignals signals{};
        if (rt_->signals_reader.read(list.game_frame, core::rt_stage_now(), &signals)) {
            for (std::uint32_t l = 0; l < signals.light_count && l < NEBULA_RT_MAX_LIGHTS; ++l) {
                if (signals.lights[l].kind == NEBULA_RT_LIGHT_SUN) {
                    float named[3]{};
                    affine_transform_point(view_now, signals.lights[l].position, named);
                    const float size = vector_length(named);
                    if (size > 1e-6f && std::isfinite(size)) {
                        for (float& c : named) {
                            c /= size;
                        }
                        to_world(named, rt_->sun_world);
                        rt_->sun_world_stage = stage_hash;
                    }
                    break;
                }
            }
        }
        const bool object_sun = rt_->sun_world_stage == stage_hash;
        // A painted sun stands kRtSkySunWeight over its dome's mean (rt_count_dome_directions) and is the one the player
        // sees: the game's object stands elsewhere on some stages (35 degrees off on Buoy Base).
        constexpr float kRtSkySunWeight = 8.0f;
        const bool sky_measured = rt_->sky_sun_stage == stage_hash && rt_->sky_sun_weight > 0.0f;
        if (sky_measured && (rt_->sky_sun_weight >= kRtSkySunWeight || !object_sun)) {
            to_eye(rt_->sky_sun, toward);
            source = "the sun its sky shows";
        } else if (object_sun) {
            to_eye(rt_->sun_world, toward);
            source = "the game's sun";
        } else if (stands) {
            std::copy_n(in.up, 3u, toward);
            source = "overhead (the stage names no sun)";
        }
        if (stands && vector_length(toward) > 1e-6f) {
            const float size = vector_length(toward);
            const float up[3] = {in.up[0] / up_size, in.up[1] / up_size, in.up[2] / up_size};
            for (float& c : toward) {
                c /= size;
            }
            // A sun no one sees, grazing, is lifted (core::rt_sun_lift); one the player sees stays at its height.
            float sky_eye[3]{};
            to_eye(rt_->sky_sun, sky_eye);
            core::rt_sun_lift(toward, up, core::rt_sun_seen(object_sun, true, sky_measured, toward, sky_eye));
        }
    }
    const float length = vector_length(toward);
    const bool traced_sun = length > 1e-6f && std::isfinite(length);
    for (int c = 0; c < 3; ++c) {
        in.sun[c] = traced_sun ? toward[c] / length : 0.0f;  // none: no sun is traced
    }
    if (traced_sun) {
        in.sun[3] = record ? std::tan(record->key.angular_radius) : stage.sun_size;
    }
    rt_room(list, in);  // what the game lights the place by: a closed room's air, and the least of an open sky
    const core::RtStageLight light = core::rt_stage_light(record ? &*record : nullptr, stage, rt_->dome_mean > 0.0f ? rt_->dome_colour : nullptr, in.room);
    std::copy_n(light.air, 3u, in.room);
    std::copy_n(light.sun, 3u, in.sun_light);
    std::copy_n(light.sun, 3u, rt_->light_sun);
    std::copy_n(light.sky, 3u, rt_->light_sky);
    std::copy_n(light.sky, 3u, in.sky_light);
    in.sun_light[3] = rt_day_word(light);  // rt_frame.hlsli g_sun_light.w
    in.sky_light[3] = light.white;  // rt_frame.hlsli g_sky_light.w
    // The lighting sky past the drawn one (rt_sky.hlsli): its glow brighter above and toward the sky's brightest part, as
    // the dome shows it, else the stage's key. A room's light falls from above (its portals, celestial.tsv): a soft wide
    // light that grounds what stands in it (row 565).
    std::copy_n(light.glow, 3u, in.sky_glow);
    in.sky_glow[3] = light.drawn;
    const float world_up[3] = {0.0f, 1.0f, 0.0f};
    float up_eye[3], bright[3]{};
    to_eye(world_up, up_eye);
    if (record && record->room) {
        std::copy_n(up_eye, 3u, bright);
    } else if (rt_->sky_sun_stage == stage_hash && vector_length(rt_->sky_sun) > 1e-3f) {
        to_eye(rt_->sky_sun, bright);
    } else if (traced_sun) {
        std::copy_n(in.sun, 3u, bright);
    } else {
        std::copy_n(up_eye, 3u, bright);
    }
    std::copy_n(light.body, 3u, in.sky_body);
    if (record) {
        const float way[3] = {record->fill_toward.x, record->fill_toward.y, record->fill_toward.z};
        float way_eye[3]{};
        to_eye(way, way_eye);
        std::copy_n(way_eye, 3u, in.sky_body_way);
    }
    in.sky_body_way[3] = light.body_rim;
    const float bright_length = vector_length(bright), up_length = vector_length(up_eye);
    for (int c = 0; c < 3; ++c) {
        in.sky_up[c] = up_length > 1e-6f ? up_eye[c] / up_length : 0.0f;
        in.sky_bright[c] = bright_length > 1e-6f ? bright[c] / bright_length : 0.0f;
    }
    in.sky_up[3] = light.held;  // rt_shade.hlsli rt_sky_lighting
    rt_set_fills(list, view_now, in);
    in.water_clear = stage.water_clear;
    in.wave_scale = stage.wave_scale;
    in.water_hue = stage.water_hue;
    in.water_kind = stage.water_kind;
    if (stage_hash != rt_->stage_told) {
        rt_->stage_told = stage_hash;
        std::fprintf(stderr, "[rt] the stage %08x: %s (sun %u, gains %.2f %.2f, white %.1f cd/m2, water %u clear %.0f)\n",
                     static_cast<unsigned>(stage_hash), &stage != &core::kRtStageDefaults ? "its row" : "the defaults",
                     static_cast<unsigned>(stage.sun), static_cast<double>(stage.sun_gain), static_cast<double>(stage.ambient_gain),
                     static_cast<double>(light.white),
                     static_cast<unsigned>(stage.water_kind), static_cast<double>(stage.water_clear));
    }
    // Its way in the stage's world and its height over the player's ground (after the lift), for a stage row: logged
    // when its source changes or it turns by more than 10 degrees (a sky's brightest part settles over many frames).
    float world[3]{}, rise = 0.0f;
    for (unsigned c = 0; c < 3u; ++c) {
        world[c] = in.world_from_eye[c][0] * in.sun[0] + in.world_from_eye[c][1] * in.sun[1] + in.world_from_eye[c][2] * in.sun[2];
        rise += up_size > 0.5f ? in.sun[c] * in.up[c] / up_size : 0.0f;
    }
    std::copy_n(world, 3u, rt_->sun_traced_world);  // rt_drops: how far the sun's shadow falls from a drop's line
    const float turned = world[0] * rt_->sun_told_world[0] + world[1] * rt_->sun_told_world[1] + world[2] * rt_->sun_told_world[2];
    const bool traced = world[0] * world[0] + world[1] * world[1] + world[2] * world[2] > 0.5f;
    if (source != rt_->sun_told || (traced && turned < 0.985f)) {
        rt_->sun_told = source;
        std::copy_n(world, 3u, rt_->sun_told_world);
        float up_world[3]{};
        for (unsigned c = 0; c < 3u; ++c) {
            up_world[c] = in.world_from_eye[c][0] * in.up[0] + in.world_from_eye[c][1] * in.up[1] + in.world_from_eye[c][2] * in.up[2];
        }
        std::fprintf(stderr, "[rt] the ground's up there: %.3f %.3f %.3f in the world\n", static_cast<double>(up_world[0]),
                     static_cast<double>(up_world[1]), static_cast<double>(up_world[2]));
        std::fprintf(stderr, "[rt] the traced sun: %s (toward %.3f %.3f %.3f in the world, %.1f degrees over the ground; its sky's"
                             " brightest part %.3f %.3f %.3f, weight %.1f)\n",
                     source, static_cast<double>(world[0]), static_cast<double>(world[1]), static_cast<double>(world[2]),
                     static_cast<double>(std::asin(std::clamp(rise, -1.0f, 1.0f)) * 57.29578f), static_cast<double>(rt_->sky_sun[0]),
                     static_cast<double>(rt_->sky_sun[1]), static_cast<double>(rt_->sky_sun[2]),
                     static_cast<double>(rt_->sky_sun_stage == stage_hash ? rt_->sky_sun_weight : 0.0f));
    }
}

}  // namespace galaxy::render

#endif  // NEBULA_RT_HOST
