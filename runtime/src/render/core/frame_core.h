// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The renderer's side of the frame list: what the game registered, how two lists pair, and the one walk every presented
// frame takes. Real frames walk at t = 1, generated frames at their t.

#include "galaxy/render/device_gate.h"
#include "galaxy/render/ambient_occlusion_objects.h"
#include "galaxy/render/frame_interpolation.h"
#include "galaxy/render/frame_pass.h"
#include "galaxy/render/texture_sampler.h"
#include "galaxy/render/gpu_types.h"
#include "galaxy/render/renderer_common.h"
#include "render/core/rt_spine.h"
#include "render/core/clean_pictures.h"
#include "render/core/compose.h"
#include "render/core/gpu_encoder.h"
#include "render/core/texture_lists.h"
#include "render/core/frame_plan.h"
#include "render/core/rt_cone.h"
#include "render/core/rt_map_places.h"
#include "render/core/rt_panes.h"
#include "render/core/rt_pictures.h"
#include "render/core/rt_record.h"
#include "render/core/walk_plan.h"

#include <nebula_frame_list.h>
#include <nebula_game_api.h>
#include <nebula_model.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace galaxy::render {
struct TextureHandle;
}

namespace galaxy::render::core {

// What the tracer's sky picture draws (RenderCore::rt_sky_capture): the sky and the air the game draws around the scene,
// as the screen shows them; not the sun's sprite (the tracer adds the sun's own glint).
constexpr bool item_draws_sky_picture(const NebulaFrameItem& item) noexcept {
    const std::uint32_t category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
    return category == NEBULA_CATEGORY_SKY || category == NEBULA_CATEGORY_AIR || category == NEBULA_CATEGORY_ASTRO_DOME_SKY;
}

// Whether a draw is the game's sky or its air: the draws whose hand-drawn levels keep the game's level bias in every look
// (material_block.h game_lod_bias). Not the Observatory domes' skies: they hold a water (astrodomeskya WaterMat).
constexpr bool item_is_painted_sky(const NebulaFrameItem& item) noexcept {
    const std::uint32_t category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
    return category == NEBULA_CATEGORY_SKY || category == NEBULA_CATEGORY_AIR;
}

// A light set in the rows: one header row (x the light count, as a float; program.hlsli light_count), then four rows a light.
// The rows before the sets hold an empty set, the one a draw without lights reads.
inline constexpr std::uint32_t kLightSetHeaderRows = 1u;
inline constexpr std::uint32_t kRowsPerLight = 4u;
[[nodiscard]] constexpr std::uint32_t light_set_rows(std::uint32_t lights) noexcept {
    return kLightSetHeaderRows + kRowsPerLight * lights;
}
static_assert(sizeof(NebulaFrameLight) == kRowsPerLight * 16u);
// A particle's shape's rows (NebulaParticleShape), as particle_shapes.hlsl reads them (R4.4).
inline constexpr std::uint32_t kParticleShapeRows = 8u;
static_assert(sizeof(NebulaParticleShape) == kParticleShapeRows * 16u);
// An instanced glyph's rows (NebulaGlyphInstance), as glyph_instances.hlsl reads them.
inline constexpr std::uint32_t kGlyphRows = 3u;
static_assert(sizeof(NebulaGlyphInstance) == kGlyphRows * 16u);
// An instanced shape's rows (NebulaShapeInstance), as shape_instances.hlsl reads them.
inline constexpr std::uint32_t kShapeRows = 6u;
static_assert(sizeof(NebulaShapeInstance) == kShapeRows * 16u);

// A presented frame's place between two lists.
struct WalkTime {
    float t = 1.0f;
    float t_prev = 0.0f;      // of the frame presented before it, in this list's pair
    bool generated = false;   // a frame between lists
    bool reset = false;       // motion history starts again
};

// How a picture's eye stands to the water by it: `was` and `is` whether the cameras of the steps before and after it are in water, and
// where a surface is known (NebulaFrameList water_point, water_up) the way out of it, world space, and how far over its still level the
// eye itself is. No way: none known.
struct EyeWater {
    bool was = false, is = false;
    float up[3]{};
    float over = 0.0f;
    [[nodiscard]] bool known() const noexcept { return up[0] * up[0] + up[1] * up[1] + up[2] * up[2] > 0.5f && std::isfinite(over); }
};
[[nodiscard]] inline EyeWater eye_water(bool was, bool is, const float (&point)[3], const float (&up)[3], const float (&eye)[3]) noexcept {
    EyeWater w{was, is, {up[0], up[1], up[2]}, 0.0f};
    for (unsigned k = 0; k < 3u; ++k) {
        w.over += up[k] * (eye[k] - point[k]);
    }
    return w;
}
// Whether the eye of a picture at `t` between two steps is in water: by where it is itself, against the surface as it is drawn there,
// `raised` over its still level (a sea's swell, under 0 in a hollow). By the steps' own word alone every picture of the step the camera
// dives in was drawn as from under water with the eye still in the air; by the still level alone a sea that stood 13 units up was drawn as
// from over it for every picture of the way down through those 13. No surface known: the nearer step's word; nor one the eye went by on
// another side than its steps say (the wall of an area).
[[nodiscard]] inline bool eye_in_water(const EyeWater& w, float t, float raised) noexcept {
    if (!w.known()) {
        return t < 0.5f ? w.was : w.is;
    }
    return w.was == w.is && (w.over < 0.0f) != w.is ? w.is : w.over < raised;
}

// A form of a model's material that reads a map, as its first stage's colour or in any other way: what a ray that meets
// its draw samples (a hit's colour), and for a form that tests alpha with one compare (NEBULA_FORM_KIND_ALPHA_TESTED;
// FORM's alpha_mode NEBULA_FORM_ALPHA_GREATER to _LEQUAL) where it is there (a leaf, a fence, a flower card). The form is
// known by its programs' hashes (a draw's pipeline); its colour map by its place in the draw's texture table.
struct FormMap {
    std::uint64_t vertex = 0u, pixel = 0u;
    float cutoff = 0.0f;
    std::uint8_t alpha = 0u;  // NEBULA_FORM_ALPHA_*; NEBULA_FORM_ALPHA_NONE where the form is not alpha-tested
    bool holed = false;       // its program leaves pixels out by their alpha, by whatever test, blended or not (rt_water_unnamed)
    std::uint8_t map = 0xFFu;          // the draw's texture table entry the first stage reads as its colour; 0xFF none
    std::uint8_t environment = 0xFFu;  // the entry of the map it reads through the normal (RtLook::environment); 0xFF none
    // The entry of each of the material's maps 0-7 (0xFF: the form samples it not): its map numbers (FTEX) are in the
    // order its program samples them (programs.rs: a warp map, read first, is entry 0), not the material's.
    std::uint8_t entries[8]{0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu};

    // Whether the form reads any map. One whose stages take only a map's alpha has neither a colour map nor a painted
    // reflection, yet its surface record needs its entries.
    [[nodiscard]] bool names_a_map() const noexcept {
        return map != 0xFFu || environment != 0xFFu || std::any_of(std::begin(entries), std::end(entries), [](std::uint8_t entry) { return entry != 0xFFu; });
    }
};

// Whether a model mesh takes a spine (registries.cpp mesh_spine_of), by its box's sides (sorted, least first), its
// surface (-1 not known) and whether its material glows: a long box (its longest side over kMeshSpineLong times the
// next), a thin surface (under kMeshSpineThin of its longest side squared), or a glowing mesh wider than one lamp holds
// (its longest side over kMeshSpineRoom: twice rt_glue.cpp's kRtGlowMostRadius). A large room's lamp fixtures (Good
// Egg's capsule, DownGLight and lambert39 in reversegravitytowerinside, 1800 x 3250 x 1800) were neither long nor
// thin: with no spine its one lamp, too wide to place, was dropped, and the room stood unlit (RTAAA-033). The
// thresholds are rt_glue.cpp's kRtGlowLongShape and kRtGlowThinShare.
constexpr float kMeshSpineLong = 3.0f, kMeshSpineThin = 0.25f, kMeshSpineRoom = 800.0f;
inline bool mesh_wants_spine(const float (&sides)[3], float area, bool glows) noexcept {
    const bool long_box = sides[2] > kMeshSpineLong * (sides[1] > 1e-3f ? sides[1] : 1e-3f);
    const bool thin = area >= 0.0f && area < kMeshSpineThin * sides[2] * sides[2];
    const bool room = glows && sides[2] > kMeshSpineRoom;
    return long_box || thin || room;
}

// Whether a glowing model part wider than one lamp (or long or thin) lights as a chain of lamps along its spine: a long, thin
// or room-wide one always (mesh_wants_spine), and any blended one, which has no light else (an area light, met by the
// rays, is an opaque part's): the RingBeamer's red ring, 26 x 89 x 89 in its own units, scaled past one lamp as it grows,
// lit nothing (RTAAA-049). Every glowing mesh takes a spine for it (registries.cpp mesh_spine_of).
inline bool glow_lights_as_chain(const float (&sides)[3], float area, bool blended) noexcept {
    return blended || mesh_wants_spine(sides, area, true);
}

// Whether a glowing part wider than one lamp is an area light whatever its box (no chain of lamps): a glow given as a
// surface's luminance (its row's strength below 0, cd/m2: a lava sea, a sun's face), opaque, and neither long nor thin
// (`long_shape`: rt_glue.cpp kRtGlowLongShape, kRtGlowThinShare). Its light is where its surface is, and the rays that
// meet it take it. A candela row (a lamp fixture's, strength above 0) is a point source's and stays a chain.
inline bool glow_lights_by_surface(float strength, bool long_shape, bool blended) noexcept {
    return strength < 0.0f && !long_shape && !blended;
}

// A mesh on the GPU. Model meshes have the four streams, site meshes one.
struct GpuMesh {
    gpu::Address positions = 0u;
    gpu::Address attributes = 0u;
    // The attribute stream the tracer reads where the mesh has no normals, or is level ground (made_normals.h); 0: its own.
    gpu::Address made_attributes = 0u;
    gpu::Address matrices = 0u;
    gpu::Address further = 0u;
    gpu::Address indices = 0u;
    gpu::Address refined_indices = 0u;
    // The de-baking gains (the model's RTGN section, debake.rs): a u32 a vertex, the light painted into its colour taken
    // out, placed after the model's geometry; 0 where the mesh has none. For the tracer alone.
    gpu::Address gains = 0u;
    std::uint32_t gain_count = 0u;
    // Its material's colour program (RTMT, rt_measure.rs program), placed after the gains: the stages a ray's hit runs
    // for the colour the game draws (rt_common.hlsli rt_program_colour). 0 where it has none.
    gpu::Address program = 0u;
    // The cook's cutout states (its model's RTOM, omm_bake.rs), placed after the programs where a tracer can run: the
    // first byte of the plain triangles' states, then of the refined triangles', 64 bytes a triangle (level 4, two bits a
    // micro-triangle); 0 where the form has none. A ray on a back end whose structures take no micromap (Metal, Shader
    // Model 6.6) reads them before the alpha map (rt_common.hlsli cutout_there): E2E P1-4.
    gpu::Address cutout_states = 0u, refined_cutout_states = 0u;
    // A code-drawn mesh that never changes (NEBULA_MESH_STANDING): the tracer's streams of it, beside its one stream
    // (rt_mii.h standing_streams); 0 for any other.
    gpu::Address standing_positions = 0u, standing_attributes = 0u;
    std::uint32_t vertex_count = 0u, refined_vertex_count = 0u;
    std::uint32_t index_count = 0u, refined_index_count = 0u;
    float refined_bow = 0.0f;  // NebulaModelMesh.refined_bow: 0 unknown, the refined triangles wherever curved surfaces are on
    std::uint32_t site_stride = 0u;     // nonzero: one stream at `positions`
    std::uint32_t further_stride = 0u;
    RtLaterCoordinates later{};  // where the further stream has each coordinate past the first
    std::uint32_t single_matrix = NEBULA_MODEL_NONE;
    std::uint8_t index_bytes = 4u;
    std::uint8_t billboard = 0u;  // NebulaModelMesh.billboard: 1 a billboard, 2 a Y billboard (it turns to the eye)
    float min[3]{}, max[3]{};
    // A model mesh's shape as a cone of light, measured once from its file's positions (rt_cone.h rt_cone_shape_of):
    // the tracer places it each frame by the matrix it is drawn under (rt_glue.cpp). Not found: no cone.
    RtConeShape cone;
    // Its triangles' surface in its own units (registries.cpp mesh_area_of): a model mesh's, summed as it is registered;
    // -1 where it is not known (a code-drawn mesh, whose vertices change: rt_glue.cpp rt_glow_thinness reads them).
    float area = -1.0f;
    // A long or thin model mesh's spine, or a glowing room's (mesh_wants_spine; registries.cpp mesh_spine_of): the means of its vertices by cell, three floats
    // each in its own units (rt_spine.h); empty for any other. A glowing one (an electric rail) is a chain of
    // emitters along it (rt_glue.cpp rt_glow_chain), as a code-drawn one is along its vertices.
    RtSpine spine;
    std::vector<RtGlowPane> panes;  // a wide scatter of glowing faces (a town's lit windows): its lamps (rt_panes.h); empty for any other
    std::uint32_t object_slots_first = 0u, object_slots_count = 0u;
    std::uint32_t form_maps_first = 0u, form_maps_count = 0u;  // in its model's form_maps
    RtLook look{};
    RtRecordUse surface{};  // what a hit on it is (registries.cpp surface_of); none: the look's own words
    RtMadeUse made{};       // the finished picture that record reads, if it reads one (rt_pictures.h)
    std::uint32_t wrap = 0u;  // its material's, above NEBULA_MATL_WRAP_SHIFT (gpu::DrawRoot::wrap)
    std::uint32_t arena = 0u;
    std::uint32_t model = 0u;
    std::uint32_t material = NEBULA_MODEL_NONE;  // its model's material (NebulaModelMesh.material); none on its own
    bool opaque_material = false;  // that material is not translucent by its own data (NebulaModelMatl.flags bit 0 clear)
    std::uint8_t fades = 0u;       // the value that fades it, of a material blended for that alone (NEBULA_MATL_FADES_SHIFT)
    // A mesh registered on its own (mesh_register): its place in `arena`, given back when it retires. Zero for a model's
    // meshes, whose place is the model's.
    std::size_t arena_offset = 0u, arena_size = 0u;
    // Freed and drawn by no list to come (Registries::apply): its memory stays only until the work submitted so far ends.
    bool leaving = false;
};

struct GpuModel {
    std::vector<NebulaModelDrawMatrix> draw_matrices;
    std::vector<NebulaModelEnvelope> envelopes;
    std::vector<NebulaModelMix> mixes;
    std::vector<float> inverse_binds;  // 12 per joint
    std::vector<NebulaModelJoint> joints;
    std::vector<ao::ObjectSlot> object_slots;
    std::vector<FormMap> form_maps;
    // Each material's name, lower case (NAME at NebulaModelMatl.name_at; empty where it is not whole), and its hash
    // (name_hash): what a draw names its material by (Material.cpp mSourceHash, rt_glue.cpp rt_material_mesh).
    std::vector<std::string> material_names;
    std::vector<std::uint32_t> material_hashes;
    // Each material's colour channel's lights (NebulaModelMatl.light_masks[0]: bit n light n; 0 unlit): which of its
    // light set's lights the raster sums for it (rt_glue.cpp: a lit alpha channel's lights, rt_program_live).
    std::vector<std::uint32_t> material_light_masks;
    // Its colour programs (RTMT after its records, as the tracer reads them from the arena) from the file's byte
    // `programs_from`: a draw's painted reflection colour measured with the values the game gives it (rt_glue.cpp,
    // rt_program_tint.h). Empty where it has none.
    std::vector<std::uint32_t> programs;
    std::uint32_t programs_from = 0u;
    ModelTables tables{};
    std::uint32_t first_mesh = 0u, mesh_count = 0u;
    std::uint32_t arena = 0u;
    std::uint32_t generation = 0u;
    // The model's geometry in `arena`: where, and how many bytes (zero: none placed), given back when the model retires.
    std::size_t arena_offset = 0u, arena_size = 0u;
    // Its surfaces' pictures without their dither, by the image each stands for (clean_pictures.h).
    std::vector<std::pair<std::uint64_t, std::uint64_t>> clean;
};

// One registered list of textures: what it names, and what the draws read it through (this walk's texture list of
// {texture slot, sampler slot} pairs; Vulkan without descriptor indexing: the bound tables).
struct TextureTable {
    std::vector<NebulaFrameTexture> list;
    std::uint32_t count = 0u;
    std::vector<std::uint32_t> sampler_slots;
    gpu::Address lists = 0u;
    std::uint32_t list_first = 0u;
    // Its list in core::TextureLists and the pairs written there: written again only when the pairs change.
    TextureLists::Place list_place{};
    std::vector<std::uint32_t> list_pairs;
    bool clamp_logged = false;  // a bound table drew fewer maps than the list names (told once)
    std::uint64_t key = 0u;
    // The tables a draw binds where the programs read no array of every texture, their maps' SamplerFrameBias
    // (gpu::DrawRoot::maps) and what they were made from.
    gpu::Table textures{};
    gpu::Table samplers{};
    std::uint32_t map_bias = 0u;
    BoundMarks bound{};
    // What the list was made from (walk_list).
    std::uint64_t textures_revision = ~0ull;
    std::uint32_t samplers_generation = 0u;
    bool has_target = false;
    std::uint64_t walk_stamp = 0u;
    // The last game frame (the walked list's serial) a walk named the table; a table idle for kTableIdleFrames gives up what
    // was built for it (retire_idle_tables) and is `retired` until a walk names it again. Game frames, not pictures: the
    // pictures a game frame is shown in vary with the rate (without bound at Unlimited).
    std::uint64_t last_frame = 0u;
    bool retired = false;
    // Which draws have named it, ever: bit 0 a painted sky's (item_is_painted_sky), bit 1 any other. Told before its samplers
    // are asked for; one draw that is no sky and the table is no sky's for good.
    std::uint8_t named_by = 0u;
    void name(const NebulaFrameItem& item) noexcept { named_by |= item_is_painted_sky(item) ? 1u : 2u; }
    [[nodiscard]] bool sky_only() const noexcept { return named_by == 1u; }
};

struct StaticSlot {
    gpu::Address vertex_rows = 0u, pixel_rows = 0u;
    // A registered material's rows as registered (vertex rows, then pixel rows): the registries' copy, kept for their
    // life. Null for a frame's own constants (their rows are the list's).
    const float* cpu = nullptr;
    // A form registered with its CROW (material_form_register, FRAME-MODEL 2.11): each row's source, as long as `cpu`.
    const NebulaModelRowSource* sources = nullptr;
};

struct PipelineEntry {
    NebulaPipelineDesc desc{};
    std::vector<NebulaLayoutInput> inputs;  // desc.input_count of them
    bool reads_world = false;  // its vertex program reads the world rows
    bool lit_form = false;     // its pixel program lights at the pixel
    // Where its vertices keep their matrix number (NEBULA_INPUT_MATRIX, one uint, stream 0), or none.
    std::uint32_t matrix_at = NEBULA_NONE32;
};

// The view constant (b0, program.hlsli).
struct ViewRows {
    float projection[4][4];
    float previous[2][4];
    float motion[4];
    float raster[4];
    float sky_up[3];          // the player's up in eye space (unit), else the view's up
    std::uint32_t view_flags; // bit 0 sky up known, bit 1 enhanced, bit 2 wide target, bit 3 the effects' light
    float scale[4];
    // The level biases the programs add for a map's SamplerFrameBias: x the scene's, y the lines'; z, w unused.
    float map_bias[4];
};
// The cbuffer's packing: view_sky_up and view_flags share one 16-byte row.
static_assert(offsetof(ViewRows, sky_up) == 128 && offsetof(ViewRows, view_flags) == 140 &&
              offsetof(ViewRows, scale) == 144 && offsetof(ViewRows, map_bias) == 160 && sizeof(ViewRows) == 176);

// Everything one list needs that lasts as long as the list.
// A view's projection at a walk's time (P-254): the list's whole matrix in the host's depth terms (clip z / w 1 at the near
// plane, 0 at the far one) and a perspective camera's planes and vertical field of view as the game built them.
struct ViewProjection {
    float matrix[4][4]{};
    float near_z = 0.0f;
    float far_z = 0.0f;
    float fov_y = 0.0f;
    bool orthographic = false;

    // The x and y offsets: a perspective view's from z, an orthographic one's constant.
    [[nodiscard]] float x_offset() const { return orthographic ? matrix[0][3] : matrix[0][2]; }
    [[nodiscard]] float y_offset() const { return orthographic ? matrix[1][3] : matrix[1][2]; }
};

struct ListData {
    NebulaFrameList* list = nullptr;
    std::uint64_t fence = 0u;
    std::uint32_t serial = 0u;

    // The pair with the list before; made on first need.
    bool paired = false;
    bool cut = false;
    std::vector<std::uint32_t> block_before;
    std::vector<std::uint32_t> camera_before;
    std::vector<CameraMotion> camera_motion;
    std::vector<std::uint32_t> motion_first;   // per block: its first in `motions`, or none
    std::vector<AffineMotion> motions;
    std::vector<std::uint32_t> joint_motion;   // per block's joint in order, index in `motions` or none
    std::vector<std::uint32_t> constants_before;
    std::vector<std::uint32_t> view_before;
    std::vector<std::uint32_t> light_set_before;
    std::vector<std::uint32_t> item_before;
    bool motion_ready = false;
    bool coverage_counted = false;  // --diagnostics present-stats: its items counted in RenderCore::coverage_
    std::vector<EyeMotion> eye_motions;        // an eye-space block's joints, in `joint_motion`'s place

    // The walk's plans, made at the list's first walk (render/core/frame_plan.h): the runs of passes drawn, in the order
    // drawn, the passes dropped, and what the frame's depth and stencil are to each pass.
    bool refused = false;  // it names an id no table holds (Registries::bad_id): never walked
    bool targets_planned = false;
    std::vector<core::PlannedRun> plan_runs;
    std::uint32_t plan_dropped = 0u;
    std::vector<std::uint8_t> scene_depth;  // each pass's core::kDepth* bits (plan_depth_needs)
    bool color_fresh = false;  // the list's first touch of the frame's colour writes it whole (core::written_whole_first)
    std::vector<std::uint32_t> copies_unmade;  // the passes of the list-only copies the plan dropped (core::list_only_copy)
    bool records_parallel = false;          // a draw pass drawn is recorded in parallel (RenderCore::recording_workers)

    // Read once from the list.
    bool scanned = false;
    std::vector<std::uint32_t> block_camera;   // the camera an eye-space block holds still under, or none
    std::vector<std::uint32_t> light_camera;
    std::vector<std::uint8_t> block_world_wanted;

    // The compose pass's inputs (compose_rows_shape.h, render/core/compose_plan.h), packed once a list and again when its
    // motions are first ready, in 16-byte rows, and placed once each time in the matrix ring's kept region (compose_kept:
    // at its row from the ring's base, the block's end and the region's identity then); each walk writes its cameras at t,
    // and their inverses where a world job reads them (compose_inverses). gpu_block: per block, its rows are the pass's.
    std::vector<std::uint8_t> gpu_block;
    std::vector<float> compose_inputs;
    std::uint32_t compose_jobs = 0u;
    bool compose_packed = false;
    bool compose_moving = false;
    std::uint8_t compose_placed = 0u;  // G2.6: plan_compose's `placed` when packed
    bool compose_inverses = false;
    bool compose_kept = false;
    std::uint32_t compose_kept_row = 0u;
    std::uint64_t compose_kept_end = 0u;
    std::uint64_t compose_kept_identity = 0u;
    // R5.7: per item, its cull bound over both steps in the world (compose_plan.h joint_bound: x, y, z, radius) where the
    // pass makes its block's rows; a radius below 0 for none (the item is drawn).
    std::vector<std::array<float, 4>> item_bound;

    // The last walk's: where the rows and vertices were, and the views' projections.
    std::vector<std::uint32_t> block_rows;
    std::vector<ViewProjection> view_projections;
    gpu::Address ring_address = 0u;
    std::uint64_t rows_walk = 0u;
};

struct RegistryOps {
    std::vector<std::pair<std::uint32_t, GpuModel>> models;
    std::vector<std::pair<std::uint32_t, GpuMesh>> meshes;
    std::vector<StaticSlot> slots;
    std::vector<PipelineEntry> pipelines;
    std::vector<TextureTable> tables;
    std::vector<std::uint32_t> freed_models, freed_meshes;
};

// The model a list's block names as it will be when that list walks. RenderCore::begin_walk_frame sizes the frame's ring
// rows from it before the walk applies any operations: those of the lists left undrawn before it (RenderCore::
// deferred_ops_, applied first, oldest first) and then its own. Registries::apply places each registration over what the id
// held, so the last one wins: the list's own, else the newest deferred list's, else the registry's. Without the deferred
// lists a model first registered by an undrawn list was looked up in the registry before it was there (an id past the
// registry's end). A freed model stays in the registry until its retirement passes (Registries::apply, reclaim), so
// frees change nothing here; an id the registry has never held is none (nullptr), never an index past its end.
class IncomingModels {
public:
    // `deferred`: the undrawn lists' operations, oldest first.
    void gather(const RegistryOps& own, const RegistryOps* const* deferred, std::size_t deferred_count) {
        entries_.clear();
        const auto add = [this](const RegistryOps& ops, std::uint32_t rank) {
            for (std::uint32_t i = 0; i < ops.models.size(); ++i) {
                entries_.push_back({ops.models[i].first, rank, i, &ops.models[i].second});
            }
        };
        add(own, 0u);
        for (std::size_t d = deferred_count; d != 0u; --d) {
            add(*deferred[d - 1u], static_cast<std::uint32_t>(deferred_count - d + 1u));  // the newest: rank 1
        }
        // By id; of one id the newest list first and, in one list, its last registration first.
        std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
            return a.id != b.id ? a.id < b.id : a.rank != b.rank ? a.rank < b.rank : a.index > b.index;
        });
    }
    // A registration among the gathered lists, else nullptr.
    [[nodiscard]] const GpuModel* incoming(std::uint32_t id) const noexcept {
        const auto found = std::lower_bound(entries_.begin(), entries_.end(), id, [](const Entry& e, std::uint32_t v) { return e.id < v; });
        return found != entries_.end() && found->id == id ? found->model : nullptr;
    }
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

private:
    struct Entry {
        std::uint32_t id, rank, index;
        const GpuModel* model;
    };
    std::vector<Entry> entries_;
};

class Registries {
public:
    void initialize(gpu::Device* device, DeviceGate& gate);
    // The store the finished pictures of surfaces are loaded into (rt_pictures.h); before the first model.
    void set_textures(TextureStore& textures) noexcept { pictures_.set_textures(&textures); }
    [[nodiscard]] const RtPictures& pictures() const noexcept { return pictures_; }
    // The game registered `texture` for `image`, or freed it: which picture of the file it shows (clean_pictures.h). Any thread.
    void note_picture(std::uint32_t texture, const NebulaTextureImage& image);
    void forget_picture(std::uint32_t texture);
    // Render thread.
    [[nodiscard]] CleanPictures& clean_pictures() noexcept { return clean_pictures_; }
    void shutdown() noexcept;
    // A lost card: its memory goes, then everything live is queued again under its id, read from the game's files.
    void lose_device() noexcept;
    void restart(gpu::Device* device);

    // Any thread.
    std::uint32_t model_register(const void* file, std::uint32_t* first_mesh);
    void model_free(std::uint32_t model);
    std::uint32_t mesh_register(const NebulaFrameMesh& mesh);
    void mesh_free(std::uint32_t mesh);
    std::uint32_t material_register(const float (*rows)[4], std::uint32_t vertex_rows, std::uint32_t pixel_rows);
    // A form's block and each row's source (CBLK and CROW, FRAME-MODEL 2.11): one slot for the same rows and sources.
    std::uint32_t material_form_register(const float (*rows)[4], const NebulaModelRowSource* sources, std::uint32_t vertex_rows,
                                         std::uint32_t pixel_rows);
    std::uint32_t pipeline_register(const NebulaPipelineDesc& desc, const NebulaLayoutInput* inputs);
    std::uint32_t texture_table(const NebulaFrameTexture* list, std::uint32_t count);

    // Game thread, as a list is handed over: what the services queued since the last list.
    [[nodiscard]] RegistryOps take_ops();
    // Render thread, at that list's first walk. Its frees are held until the next list's ops arrive (it walks, maybe
    // more than once, with them named), then wait for `submitted_fence` of that call to complete (reclaim).
    void apply(RegistryOps& ops, std::uint64_t submitted_fence);
    void reclaim(std::uint64_t completed_fence);
    // Tables naming a freed texture go; their descriptor tables join `retired`.
    void forget_textures(std::span<const std::uint32_t> freed, std::vector<gpu::Table>& retired);
    // Render thread, every kTableSweepFrames: the one rule for a table's life. A table no walk has named for kTableIdleFrames
    // frames releases what the renderer built for it (a Vulkan device without descriptor indexing: its persistent texture table,
    // which joins `retired` for the renderer to hand back once the fence of the work that may read it has passed; a device with
    // texture lists builds nothing per table) and the arrays it caches per walk; the registered list itself stays, and a
    // walk that names the table again builds it anew. A table's id is kept for the session: the game keeps the ids it was
    // given in its materials (checked against its own stamps), so an id given to another list would draw the wrong textures.
    static constexpr std::uint64_t kTableIdleFrames = 600u;
    static constexpr std::uint64_t kTableSweepFrames = 60u;
    // `frame`: the newest list's serial; tables idle for more than `idle_frames` game frames go.
    void retire_idle_tables(std::uint64_t frame, std::vector<gpu::Table>& retired, std::uint64_t idle_frames = kTableIdleFrames);
    struct TableCounts {
        std::uint32_t live = 0u;     // named within kTableIdleFrames
        std::uint32_t retired = 0u;  // idle longer: built resources released
        std::uint64_t retirements = 0u;  // retire_idle_tables's releases since the start
    };
    [[nodiscard]] TableCounts table_counts() const noexcept;
    // The texture lists of tables dropped or retired since the last call (RenderCore gives them up to its
    // core::TextureLists at the renderer's fence).
    void take_released_lists(std::vector<TextureLists::Place>& out) {
        out.swap(released_lists_);
        released_lists_.clear();
    }

    // A list's ids are checked as it arrives (bad_id); a read past the tables is a fault of that check.
    [[nodiscard]] const GpuMesh& mesh(std::uint32_t id) const noexcept {
        assert(id < meshes_.size());
        return meshes_[id];
    }
    [[nodiscard]] std::size_t mesh_count() const noexcept { return meshes_.size(); }
    // A mesh registered on its own (mesh_register) as the game gave it: visit(vertices, vertex_bytes, stride, indices or
    // null, index_count) under the registry's lock, the game being free to let it go meanwhile; false where the id names
    // none now. A mesh the game let go stays until its GPU copy retires (apply): the list walking now may draw it, as
    // the game's code-drawn sea does, sent anew each frame and let go once drawn. Ray tracing's code-drawn water copies
    // its corners so (rt_glue.cpp rt_site_water).
    template <class Visit>
    bool with_live_mesh(std::uint32_t id, Visit&& visit) {
        const std::lock_guard guard(lock_);
        auto found = live_meshes_.find(id);
        if (found == live_meshes_.end()) {
            found = freed_live_meshes_.find(id);
            if (found == freed_live_meshes_.end()) {
                return false;
            }
        }
        if (!found->second.bytes) {
            return false;
        }
        const LiveMesh& live = found->second;
        const std::byte* const bytes = live.bytes.get();
        visit(bytes, live.vertex_bytes, live.stride,
              live.index_count != 0u ? reinterpret_cast<const std::uint32_t*>(bytes + live.vertex_bytes) : nullptr, live.index_count);
        return true;
    }
    // What a holder of the meshes' GPU addresses past a frame (ray tracing: its structures, and the builds still waiting)
    // follows, called right before `next` is applied: forget(id) for each mesh the list before let go, its models' too,
    // now that it has walked for good (it may draw what it frees); their memory is given back once the work submitted so
    // far ends, and another mesh takes it and the id. Then want(id, mesh) for each mesh `next` brings.
    template <class Forget, class Want>
    void follow_meshes(const RegistryOps& next, Forget&& forget, Want&& want) const {
        for (const std::uint32_t id : held_freed_models_) {
            const GpuModel& model = models_[id];
            for (std::uint32_t m = 0; m < model.mesh_count; ++m) {
                forget(model.first_mesh + m);
            }
        }
        for (const std::uint32_t id : held_freed_meshes_) {
            forget(id);
        }
        for (const auto& [id, mesh] : next.meshes) {
            want(id, mesh);
        }
    }
    // Every mesh now placed (its vertices on the GPU) and not leaving, by id: ray tracing's start asks for the structures
    // of what is there.
    template <class Visit>
    void for_each_placed_mesh(Visit&& visit) const {
        for (std::uint32_t id = 0; id < meshes_.size(); ++id) {
            if (meshes_[id].positions != 0u && !meshes_[id].leaving) {
                visit(id, meshes_[id]);
            }
        }
    }
    [[nodiscard]] const GpuModel& model(std::uint32_t id) const noexcept {
        assert(id < models_.size());
        return models_[id];
    }
    // Its model, or nullptr for an id it has never held (an IncomingModels lookup's last step).
    [[nodiscard]] const GpuModel* model_if_held(std::uint32_t id) const noexcept { return id < models_.size() ? &models_[id] : nullptr; }
    [[nodiscard]] const StaticSlot& slot(std::uint32_t id) const noexcept {
        assert(id < slots_.size());
        return slots_[id];
    }
    [[nodiscard]] const PipelineEntry& pipeline(std::uint32_t id) const noexcept {
        assert(id < pipelines_.size());
        return pipelines_[id];
    }
    // After apply, for the list whose ops it applied: the first id it names that no table holds ("mesh 12 of 10"), or
    // empty. A list with one is refused (ListData::refused).
    [[nodiscard]] std::string bad_id(const NebulaFrameList& list) const;
    void write_pipeline_list(const std::filesystem::path& path);
    [[nodiscard]] std::uint32_t pipeline_count() const noexcept { return static_cast<std::uint32_t>(pipelines_.size()); }
    // Every pipeline the game has registered (any thread), those the render thread has not been handed yet among them.
    [[nodiscard]] std::uint32_t registered_pipeline_count() const noexcept {
        return registered_pipelines_.load(std::memory_order_acquire);
    }
    [[nodiscard]] TextureTable& table(std::uint32_t id) noexcept {
        return id < tables_.size() && tables_[id] != nullptr ? *tables_[id] : no_table_;
    }
    [[nodiscard]] std::span<const ao::ObjectSlot> object_slots(const GpuMesh& mesh) const noexcept;
    [[nodiscard]] std::uint64_t memory_bytes() noexcept;
    // What the geometry pages and the material slot pages hold (any thread).
    struct MemoryStats {
        std::uint32_t pages = 0u;         // geometry pages holding memory
        std::uint32_t empty_pages = 0u;   // of them, with no model or mesh in
        std::uint64_t page_bytes = 0u;    // their memory
        std::uint64_t local_bytes = 0u;   // of it, in video memory
        std::uint64_t live_bytes = 0u;    // the part of it placed models and meshes hold
        std::uint64_t slot_bytes = 0u;    // material slot pages (never given back: a slot's id is the game's)
        std::uint32_t slots = 0u;         // material slots registered
    };
    [[nodiscard]] MemoryStats memory_stats() noexcept;
    // Arena `index`'s memory, where the meshes placed in it lie (GpuMesh::arena): its first byte and its size. False
    // when there is no such arena now.
    [[nodiscard]] bool arena_memory(std::uint32_t index, gpu::Address& base, std::size_t& bytes) noexcept;

private:
    friend struct RegistriesTests;  // gpu_sampler_tests.cpp: reads a page's bytes
    // A page of upload memory models and meshes are placed in: free ranges (offset -> size), taken best fit and given back
    // when what was placed retires, so a model that lives on does not keep the space of the ones freed around it.
    struct Arena {
        gpu::UploadMemory memory;  // video memory where the device offers it: written in order, never read back
        std::size_t bytes = 0u;
        std::size_t free_bytes = 0u;
        std::map<std::size_t, std::size_t> free;
        std::uint32_t live = 0u;
    };
    struct Placed {
        std::byte* cpu = nullptr;
        gpu::Address gpu = 0u;
        std::uint32_t arena = 0u;
        std::size_t offset = 0u, size = 0u;
    };
    struct Retired {
        std::uint64_t fence = 0u;
        std::uint32_t arena = 0u;
        std::uint32_t model = 0u;
        std::uint32_t first_mesh = 0u, mesh_count = 0u;
        bool has_geometry = false;
        std::size_t arena_offset = 0u, arena_size = 0u;
    };
    struct SlotRecord {
        std::uint32_t vertex_rows = 0u, pixel_rows = 0u, id = 0u;
        std::unique_ptr<float[]> cpu;
        std::unique_ptr<NebulaModelRowSource[]> sources;  // material_form_register's; null for material_register's
    };
    struct TableKey {
        std::vector<NebulaFrameTexture> list;
        std::uint32_t count = 0u;
        std::uint32_t id = 0u;
    };
    struct LiveModel {
        const void* file = nullptr;  // valid until model_free
        std::uint32_t first_mesh = 0u;
        NebulaModelView view{};  // its arrays' places and counts, from the section table at model_register
    };
    struct LiveMesh {
        std::unique_ptr<std::byte[]> bytes;
        std::uint32_t vertex_bytes = 0u, stride = 0u, index_count = 0u;
        std::uint32_t standing_bytes = 0u;  // the tracer's streams, after the indices (GpuMesh::standing_positions)
    };
    Placed place(std::size_t bytes);
    // `bytes` from `source` into the placed range: one sequential write.
    static void fill(const Placed& placed, const void* source, std::size_t bytes) noexcept;
    // `size` bytes at `offset` of page `index` are free again (lock_ held). The last thing leaving a page frees the page's
    // memory, except for one spare page that stays for the next scene.
    void give_back(std::uint32_t index, std::size_t offset, std::size_t size);
    void place_model(std::uint32_t id, const LiveModel& live, GpuModel model, std::vector<GpuMesh>& meshes, const Placed& placed);
    void place_mesh(std::uint32_t id, const LiveMesh& live);
    void place_slot(const float (*rows)[4], std::uint32_t vertex_rows, std::uint32_t pixel_rows,
                    const NebulaModelRowSource* sources = nullptr);
    std::uint32_t material_register_locked(const float (*rows)[4], std::uint32_t vertex_rows, std::uint32_t pixel_rows,
                                           const NebulaModelRowSource* sources = nullptr);
    std::uint32_t take_mesh_ids(std::uint32_t count);
    static std::uint64_t make_serial() noexcept;

    // This object among every Registries a process has made (texture_table's per-thread answers name it), and how many
    // times forget_textures has dropped registered lists: an answer given before a drop is asked again.
    const std::uint64_t serial_ = make_serial();
    std::atomic<std::uint64_t> tables_dropped_{0u};
    gpu::Device* device_ = nullptr;
    // A material's finished picture, loaded: what its meshes' records read in place of the pak's plain answer.
    struct MadeSurface {
        std::uint32_t material = 0u;
        RtRecordUse surface{};
        RtMadeUse made{};
        std::uint64_t clean_of = 0u;  // the image the picture is the clean copy of; 0: it is a finished one
    };
    [[nodiscard]] std::vector<MadeSurface> acquire_pictures(const void* file);
    static void give_pictures(const std::vector<MadeSurface>& made, std::vector<GpuMesh>& meshes);
    static void give_clean(const std::vector<MadeSurface>& made, GpuModel& model);

    DeviceGate* gate_ = nullptr;
    RtPictures pictures_;
    CleanPictures clean_pictures_;
    std::unordered_map<std::uint32_t, std::vector<MadeSurface>> model_pictures_;  // by model id; under lock_
    std::mutex lock_;
    std::vector<Arena> arenas_;
    std::unordered_map<std::uint32_t, LiveModel> live_models_;
    std::unordered_map<std::uint32_t, LiveMesh> live_meshes_;
    // Meshes the game let go whose GPU copies have not retired yet (with_live_mesh).
    std::unordered_map<std::uint32_t, LiveMesh> freed_live_meshes_;
    std::vector<Retired> retired_;
    // The frees the list walking now came with (render thread).
    std::vector<std::uint32_t> held_freed_models_, held_freed_meshes_;

    // Written under lock_ by services.
    RegistryOps incoming_;
    std::vector<std::uint32_t> free_models_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> free_mesh_runs_;

    std::vector<GpuModel> models_;
    std::vector<GpuMesh> meshes_;
    std::vector<StaticSlot> slots_;
    std::vector<PipelineEntry> pipelines_;
    // A freed table's id stays empty: a stale id reads no table, not another one.
    std::vector<std::unique_ptr<TextureTable>> tables_;
    TextureTable no_table_;
    std::uint64_t table_retirements_ = 0u;
    std::vector<TextureLists::Place> released_lists_;

    std::uint32_t next_model_ = 1u, next_mesh_ = 1u, next_slot_ = 0u, next_table_ = 1u;
    // Every pipeline the game registered, with its inputs (the entries' copies, in registration order).
    std::vector<PipelineEntry> all_pipelines_;
    std::atomic<std::uint32_t> registered_pipelines_{0u};  // all_pipelines_'s size, read without the lock
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> pipeline_by_hash_;
    std::unordered_map<std::uint64_t, std::vector<TableKey>> table_by_hash_;
    // Each texture's tables (by their table_by_hash_ bucket and id), for forget_textures. A list may keep the ids of
    // tables already dropped through another of their textures; such a ref finds no key and is skipped, and a list is
    // compacted when it doubles (index_table).
    struct TableRef {
        std::uint64_t hash = 0u;
        std::uint32_t id = 0u;
    };
    std::unordered_map<std::uint32_t, std::vector<TableRef>> tables_by_texture_;
    void index_table(const TableKey& key, std::uint64_t hash);  // under lock_
    [[nodiscard]] bool table_listed(const TableRef& ref) const;  // under lock_
    std::unordered_map<std::uint64_t, std::vector<SlotRecord>> slot_by_hash_;

    gpu::UploadMemory slot_page_;
    std::size_t slot_page_used_ = 0u, slot_page_capacity_ = 0u;
    std::uint64_t slot_bytes_ = 0u;
    std::vector<gpu::UploadMemory> slot_pages_;
};

// Whether ring item `now` has the shape of its pair `before`: the same vertex count, index count and vertex stride. Only
// then are the pair's vertices blended and read as the frame before's; an item whose shape changed (a strip that grew, a
// polygon clipped to fewer corners) shows its newest vertices, as a teleport does.
inline bool ring_shape_matches(const NebulaFrameItem& now, const NebulaFrameItem& before) noexcept {
    return (before.flags & NEBULA_ITEM_RING) != 0u && before.ring_count == now.ring_count && before.count == now.count &&
           before.mesh == now.mesh;
}

// Pairing: Pairing::pair fills `now`'s before-tables from `before`. No GPU, no Windows: tested offline.
class Pairing {
public:
    void pair(ListData& now, const ListData* before);
    // The joints' motions, once per moving matrix.
    void prepare_motion(ListData& now, const ListData& before);
    std::uint64_t teleports = 0u, flips = 0u, camera_cuts = 0u, game_cuts = 0u;

private:
    // The last list's blocks by slot: the first of each, `next_in_slot_` chaining the rest.
    struct SlotEntry {
        std::uint32_t stamp = 0u;
        std::uint32_t slot = 0u;
        std::uint32_t first = NEBULA_NONE32;
    };
    std::vector<SlotEntry> slots_;
    std::uint32_t slot_stamp_ = 0u;
    std::vector<std::uint32_t> next_in_slot_;
    std::vector<std::uint8_t> used_;
    std::vector<std::uint32_t> next_item_;
    // The last list's items by identity (slot, generation, part): the first of each, `next_item_` chaining the rest.
    struct ItemEntry {
        std::uint32_t stamp = 0u;
        std::uint32_t slot = 0u, generation = 0u, part = 0u;
        std::uint32_t head = NEBULA_NONE32;
    };
    std::vector<ItemEntry> item_table_;
    std::uint32_t item_stamp_ = 0u;
    // OTHER-role cameras pair by the nearest view matrix: every (now, before) candidate, closest first.
    struct CameraCandidate {
        float distance;
        std::uint32_t now, before;
    };
    static constexpr std::uint64_t kNearestCameraPairs = 65536u;
    std::vector<CameraCandidate> camera_pairs_;
    std::vector<std::uint8_t> camera_used_;
    float camera_move_ = 0.0f;
};

}  // namespace galaxy::render::core
