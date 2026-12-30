// SPDX-License-Identifier: GPL-3.0-only
// The one path every presented frame takes through a frame list: a real frame at t = 1, a generated one at its t.
#include "galaxy/render/present_pointer.h"
#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/program_table.h"
#include "galaxy/render/render_core.h"
#include "galaxy/render/render_queue.h"

#include "galaxy/cpu_count.h"
#include "galaxy/frame_timeline.h"
#include "galaxy/launch_args.h"
#include "galaxy/loss_report.h"
#include "galaxy/math/continuous_motion.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/compose_rows_shape.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/scene_camera_shape.h"
#include "render/core/compose_plan.h"
#if defined(NEBULA_RT_HOST)
#include "render/core/rt_records.h"
#include "render/core/rt_stages.h"
#endif
#include "render/core/fade_stencil.h"
#include "render/core/walk_plan.h"
#include "render/core/shape_walk.h"
#include "render/core/frame_plan.h"
#include "render/core/traced_shapes.h"
#include "render/core/material_block.h"
#include "render/core/walk_plan_shape.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <set>
#include <tuple>
#include <utility>

namespace {

// --diagnostics programs-drawn: the program pairs draws asked for with how many maps they set, each logged once.
std::mutex g_drawn_lock;
std::set<std::tuple<std::uint64_t, std::uint64_t, std::uint32_t>> g_drawn;

void note_program_drawn(std::uint64_t vertex, std::uint64_t pixel, std::uint32_t maps) {
    const std::lock_guard guard(g_drawn_lock);
    if (g_drawn.emplace(vertex, pixel, maps).second) {
        std::fprintf(stderr, "[programs-drawn] %llx %llx maps %u\n", static_cast<unsigned long long>(vertex),
                     static_cast<unsigned long long>(pixel), maps);
    }
}

}  // namespace

namespace galaxy::render {

using core::game_lod_bias;
using core::kRowsPerLight;
using core::kRowsPerMatrix;
using core::levels_are_the_picture;
using core::sampler_generation_in;
using core::take_made_levels;
using core::ListData;
using core::WalkTime;

namespace {

// The state word's fields (nebula_model.h).
constexpr bool state_stencil(std::uint32_t s) noexcept { return ((s >> 20u) & 3u) != 0u; }
constexpr bool state_color_write(std::uint32_t s) noexcept { return (s & NEBULA_STATE_COLOR_WRITE) != 0u; }
// The game's draw3D phase of the drop shadows' volumes (MotionSignal::ScenePhase_OpaBeforeVolumeShadow, DrawType_ShadowVolume).
constexpr std::uint8_t kPhaseVolumes = 0u;
constexpr std::uint8_t kPhaseFill = 6u;  // MotionSignal::ScenePhase_SilhouetteAndFillShadow (rt_glue.cpp kRtPhaseFill)


// A material form's record (FRAME-MODEL 2.11): no rows of its own, the form's registered block by `slot`.
inline bool material_block(const NebulaFrameConstants& c) noexcept {
    return c.rows == nullptr && c.slot != NEBULA_NONE32;
}

// A material form's record whose rows take values over its registered block: an instance's, the ambient pair's, the
// picture's camera's or its own.
inline bool material_moves(const NebulaFrameConstants& c) noexcept {
    return material_block(c) &&
           (c.instance != NEBULA_NONE32 || c.ambient != NEBULA_NONE32 || c.source_count != 0u || c.camera != NEBULA_NONE32);
}

// Two constants entries are one material when they are one entry or name one registered slot as it is.
inline bool same_material(const NebulaFrameList& list, std::uint32_t a, std::uint32_t b) noexcept {
    const NebulaFrameConstants& ca = list.constants[a];
    const NebulaFrameConstants& cb = list.constants[b];
    return a == b || (ca.slot != NEBULA_NONE32 && ca.slot == cb.slot && !material_moves(ca) && !material_moves(cb));
}

// What the walk's plans (render/core/walk_plan.h) read of the registries.
struct PlanLookup {
    core::Registries& registries;
    [[nodiscard]] std::uint32_t state(std::uint32_t pipeline) const noexcept { return registries.pipeline(pipeline).desc.state; }
    template <class Fn>
    void textures(std::uint32_t table, Fn&& fn) const {
        const core::TextureTable& entry = registries.table(table);
        for (std::uint32_t t = 0; t < entry.count; ++t) {
            fn(entry.list[t].texture);
        }
    }
    [[nodiscard]] static bool is_target(std::uint32_t texture) noexcept { return TextureStore::is_target(texture); }
};

// --diagnostics frame-plans: every kFramePlanEvery-th list's shape and its plans (walk_plan_shape.h), appended to the
// diagnostics folder's frame-plans-<pid>.txt; a tour's file becomes walk_plan_tests' fixtures (ledger P-044).
constexpr std::uint32_t kFramePlanEvery = 60u;

// --diagnostics gpu-passes: a [draw-counts] line every kDrawCountWalks walks (two seconds of pictures at 60).
constexpr std::uint64_t kDrawCountWalks = 120u;

// The triangles a list's item asks for as the game made it (the plain mesh, never the refined one): indices / 3.
std::uint64_t plain_triangles(const NebulaFrameItem& item, const core::GpuMesh* mesh) noexcept {
    if ((item.flags & NEBULA_ITEM_INSTANCES) != 0u) {
        return static_cast<std::uint64_t>(item.count / 3u) * item.ring_count;
    }
    if (mesh == nullptr) {
        return item.count / 3u;
    }
    return (mesh->index_count != 0u ? mesh->index_count : mesh->vertex_count) / 3u;
}

void write_frame_plan(const NebulaFrameList& list, const PlanLookup& lookup, const core::ListData& now) {
    const std::filesystem::path folder = ::galaxy::nebula_diagnostics_directory();
    if (folder.empty()) {
        return;
    }
    std::string text;
    // The keys the list states against the ones the host derives (FRAME-MODEL 2.15 landing 1).
    std::vector<std::uint32_t> reads, writes;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        core::derive_pass_keys(list, lookup, p, reads, writes);
        if (!core::stated_keys_are(list, p, reads, writes)) {
            std::fprintf(stderr, "[frame-plans] list of frame %u, pass %u (kind %u): its stated keys differ from the derived\n",
                         list.game_frame, p, list.passes[p].kind);
        }
    }
    core::write_plan_shape(list, lookup, now.plan_runs, now.plan_dropped, now.scene_depth, text);
    std::ofstream file(folder / ("frame-plans-" + std::to_string(::galaxy::current_process_id()) + ".txt"),
                       std::ios::binary | std::ios::app);
    file << text;
}

inline Affine34 affine_of(const float (*rows)[4]) noexcept {
    Affine34 out;
    std::memcpy(out.data(), rows, sizeof(out));
    return out;
}

// One presented frame's light at t, in its own space (the world, or the eye for one that follows the camera): the compose
// pass takes a world one into the picture's view.
void light_rows_at(const NebulaFrameLight* a, const NebulaFrameLight& b, const CameraMotion& camera, float t,
                   float (*out)[4]) noexcept {
    float words[16];
    light_at(reinterpret_cast<const float*>(a), reinterpret_cast<const float*>(&b), camera, t, words);
    std::memcpy(out, words, sizeof(words));
}

}  // namespace

void RenderCore::scan_list(ListData& now) {
    const NebulaFrameList& list = *now.list;
    now.scanned = true;
    now.block_camera.assign(list.block_count, NEBULA_NONE32);
    now.block_world_wanted.assign(list.block_count, 0u);
    now.light_camera.assign(list.light_set_count, NEBULA_NONE32);
    for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
        const auto camera = list.light_sets[s].camera_plus_one;
        if (camera != 0u && camera <= list.camera_count) now.light_camera[s] = camera - 1u;
    }
    std::uint32_t scene_camera = NEBULA_NONE32;
    std::uint32_t mirror_camera = NEBULA_NONE32;
    for (std::uint32_t c = list.camera_count; c != 0u; --c) {
        if (list.cameras[c - 1u].role == NEBULA_CAMERA_SCENE) scene_camera = c - 1u;
        if (list.cameras[c - 1u].role == NEBULA_CAMERA_MIRROR) mirror_camera = c - 1u;
    }
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        now.block_camera[b] = list.blocks[b].camera;
    }
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        if (pass.kind != NEBULA_PASS_DRAW) {
            continue;
        }
        for (std::uint32_t i = pass.first_item; i < pass.first_item + pass.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            const NebulaFrameBlock& block = list.blocks[item.block];
            if ((block.flags & NEBULA_BLOCK_WORLD_ROWS) != 0u && registries_.pipeline(item.pipeline).reads_world) {
                now.block_world_wanted[item.block] = 1u;
            }
            // Eye-space matrices hold still in the world under the camera they were drawn for, when the view is the camera's.
            std::uint32_t camera = block.camera;
            if (camera == NEBULA_NONE32 && !list.views[item.view].orthographic) {
                const std::uint32_t role_camera = pass.layer == NEBULA_LAYER_SCENE    ? scene_camera
                                                  : pass.layer == NEBULA_LAYER_MIRROR ? mirror_camera
                                                                                      : NEBULA_NONE32;
                if (role_camera != NEBULA_NONE32) {
                    camera = role_camera;
                    now.block_camera[item.block] = static_cast<std::uint32_t>(role_camera);
                }
            }
            if (item.light_set != NEBULA_NONE32 && camera != NEBULA_NONE32 && now.light_camera[item.light_set] == NEBULA_NONE32) {
                now.light_camera[item.light_set] = static_cast<std::uint32_t>(camera);
            }
        }
    }
}

void RenderCore::count_coverage(const ListData& now, const ListData& before) noexcept {
    const NebulaFrameList& list = *now.list;
    const NebulaFrameList& last = *before.list;
    ++coverage_lists_;
    try {
        coverage_slots_.resize(last.item_count);
    } catch (...) {
        return;
    }
    for (std::uint32_t i = 0; i < last.item_count; ++i) coverage_slots_[i] = last.items[i].slot;
    std::sort(coverage_slots_.begin(), coverage_slots_.end());
    for (std::uint32_t i = 0; i < list.item_count; ++i) {
        const NebulaFrameItem& item = list.items[i];
        CoverageCount& count = coverage_[(item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT];
        ++count.items;
        const std::uint32_t pair = now.item_before[i];
        const bool ring = (item.flags & NEBULA_ITEM_RING) != 0u;
        if ((item.flags & NEBULA_ITEM_DISCRETE_VERTICES) != 0u) {
            ++count.discrete;
        } else if (pair == NEBULA_NONE32 && (item.block >= now.block_before.size() || now.block_before[item.block] == NEBULA_NONE32)) {
            ++count.new_items;
            if (std::binary_search(coverage_slots_.begin(), coverage_slots_.end(), item.slot)) {
                ++count.missed;
                std::uint8_t& logged = coverage_misses_logged_[(item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT];
                if (logged < 6u) {
                    // The item of the same slot and part before (else of the slot), and what of it differs.
                    const NebulaFrameItem* other = nullptr;
                    for (std::uint32_t j = 0; j < last.item_count; ++j) {
                        const NebulaFrameItem& o = last.items[j];
                        if (o.slot == item.slot && (other == nullptr || (o.part == item.part && other->part != item.part))) other = &o;
                    }
                    ++logged;
                    std::fprintf(stderr,
                                 "[interp-miss] frame %u category %u slot %u part %u/%u generation %u/%u%s%s%s%s%s%s%s block %u/%u "
                                 "blocks(joints %u/%u model %u/%u calc %u/%u)\n",
                                 list.game_frame, (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT,
                                 item.slot, item.part, other->part, item.generation, other->generation,
                                 item.pipeline != other->pipeline ? " pipeline" : "", item.mesh != other->mesh ? " mesh" : "",
                                 item.textures != other->textures ? " textures" : "", item.matrix != other->matrix ? " matrix" : "",
                                 item.flags != other->flags ? " flags" : "", item.source_hash != other->source_hash ? " source" : "",
                                 (item.flags & NEBULA_ITEM_RING) != 0u ? " ring" : "", item.block, other->block,
                                 item.block < list.block_count ? list.blocks[item.block].joint_count : 0u,
                                 other->block < last.block_count ? last.blocks[other->block].joint_count : 0u,
                                 item.block < list.block_count ? list.blocks[item.block].model : 0u,
                                 other->block < last.block_count ? last.blocks[other->block].model : 0u,
                                 item.block < list.block_count ? list.blocks[item.block].calc_mode : 0u,
                                 other->block < last.block_count ? last.blocks[other->block].calc_mode : 0u);
                }
            }
        } else if (ring && (pair == NEBULA_NONE32 || !core::ring_shape_matches(item, before.list->items[pair]))) {
            ++count.ring_at_b;
        }
    }
}

// The compose pass's blocks and the list's inputs for it (render/core/compose_plan.h), packed once and again when its
// motions are first ready.
void RenderCore::plan_compose(ListData& now, const ListData* before, bool moving, std::uint8_t placed) {
    const NebulaFrameList& list = *now.list;
    if (now.compose_packed && (!moving || (now.compose_moving && now.compose_placed == placed))) {
        return;
    }
    now.compose_packed = true;
    now.compose_moving = moving;
    now.compose_placed = placed;
    now.compose_jobs = 0u;
    release_compose_inputs(now);
    compose_models_.resize(list.block_count);
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const std::uint32_t model = list.blocks[b].model;
        compose_models_[b] = model != 0u ? &registries_.model(model).tables : nullptr;
    }
    if (core::select_compose(now, compose_models_) != 0u || core::world_lights(list) != 0u) {
        core::pack_compose(now, before, moving, compose_models_, walk_block_rows_, walk_block_world_, walk_light_rows_,
                           &walk_block_placed_);
    }
    // R5.7: the pass's items culled by one draw matrix get their bound over both steps, once a packing: a calc-mode-0
    // block's under a camera (not a sky), a joint's draw matrix (not an envelope's). The rest are drawn.
    now.item_bound.assign(list.item_count, std::array<float, 4>{0.0f, 0.0f, 0.0f, -1.0f});
    for (std::uint32_t i = 0; i < list.item_count; ++i) {
        const NebulaFrameItem& item = list.items[i];
        if (now.gpu_block[item.block] == 0u || (item.flags & (NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES)) != 0u) {
            continue;
        }
        const NebulaFrameBlock& block = list.blocks[item.block];
        if (block.calc_mode != 0u || block.camera == NEBULA_NONE32 || (block.flags & NEBULA_BLOCK_AT_CAMERA) != 0u) {
            continue;
        }
        const core::GpuMesh& mesh = registries_.mesh(item.mesh);
        if ((item.flags & NEBULA_ITEM_ONE_MATRIX) == 0u && mesh.single_matrix == NEBULA_MODEL_NONE) {
            continue;
        }
        const core::ModelTables* model = compose_models_[item.block];
        std::uint32_t joint = item.matrix;
        bool billboard = false;
        if (model != nullptr) {
            if (item.matrix >= model->draw_matrix_count || model->draw_matrices[item.matrix].weighted != 0u) {
                continue;
            }
            joint = model->draw_matrices[item.matrix].index;
            billboard = model->has_billboard && joint < model->joint_count && model->joints[joint].billboard != 0u;
        }
        if (joint >= block.joint_count) {
            continue;
        }
        const AffineMotion* motion = nullptr;
        if (moving && now.motion_first[item.block] != NEBULA_NONE32) {
            const std::uint32_t at = now.joint_motion[now.motion_first[item.block] + joint];
            motion = at != NEBULA_NONE32 ? &now.motions[at] : nullptr;
        }
        now.item_bound[i] = core::joint_bound(motion, block.joints + 3u * joint, billboard, mesh.min, mesh.max);
    }
}

// The list's packed inputs in the matrix ring's kept region, placed once a packing and again in a new buffer of the ring;
// false while the region has no room (it grows with the ring's next buffer), and the walk copies them.
bool RenderCore::keep_compose_inputs(ListData& now) {
    UploadRing& ring = renderer_.matrix_ring();
    if (now.compose_kept && now.compose_kept_identity == ring.kept_identity()) {
        return true;
    }
    now.compose_kept = false;
    if (walk_.display) {
        return false;  // drawn once: the kept region is the lists' that are drawn again
    }
    const std::size_t bytes = now.compose_inputs.size() * sizeof(float);
    const UploadRing::Kept kept = ring.keep(bytes, 16u);
    if (kept.at.cpu == nullptr) {
        return false;
    }
    std::memcpy(kept.at.cpu, now.compose_inputs.data(), bytes);
    now.compose_kept = true;
    now.compose_kept_row = static_cast<std::uint32_t>((kept.at.gpu - ring.gpu_base()) / 16u);
    now.compose_kept_end = kept.end;
    now.compose_kept_identity = ring.kept_identity();
    return true;
}

// The list's kept inputs given back (the ring holds them until the frames in flight that read them are done); none from
// an earlier buffer of the ring, which took its region with it.
void RenderCore::release_compose_inputs(ListData& now) noexcept {
    if (now.compose_kept) {
        UploadRing& ring = renderer_.matrix_ring();
        if (now.compose_kept_identity == ring.kept_identity()) {
            ring.release_kept(now.compose_kept_end);
        }
        now.compose_kept = false;
    }
}

bool RenderCore::prepare_walk(ListData& now, ListData* before, const WalkTime& time) {
    const std::int64_t rows_start = galaxy::qpc_now();
    const NebulaFrameList& list = *now.list;
    if (!now.scanned) {
        scan_list(now);
    }
    pairing_.pair(now, before);
    walk_ = {};
    walk_.now = &now;
    walk_.before = before;
    walk_.time = time;
    walk_.display = display_walk_;
    walk_.serial = walk_.display ? ++display_walk_serial_ : ++walk_serial_;
    // The lines the scene is drawn at (dynamic resolution's last rectangle; the render size without it) over the authored
    // lines: levels drawn by hand are chosen as the game chose them, finer or coarser (make_sampler_key).
    walk_.mip_lines = static_cast<float>(
        std::log2(std::max(1.0, static_cast<double>(renderer_.scene_rectangle().height)) / kAuthoredLines));
    const bool between = time.t < 1.0f && before != nullptr;
    if (between) {
        pairing_.prepare_motion(now, *before);
        if (!now.coverage_counted && !now.cut && ::galaxy::diagnosing(::galaxy::kDiagnosePresentStats)) {
            now.coverage_counted = true;
            count_coverage(now, *before);
        }
    }
    walk_.between = between;
    walk_.apart = walk_.display ? kDisplayPicture << display_output_ : between ? kGeneratedPicture : 0u;

    // G2.6 (P-078, P-163): a view whose draws follow the pointer or the finger (NebulaFrameMove) is moved by the newest
    // one's distance from where the step saw it, read once for the picture. Its blocks and ring vertices are drawn as the
    // step left them, not blended from the frame before: the move alone takes them to the newest place, and a blend as
    // well would move them twice as fast within a step and back by a step at the next.
    PresentPointer present[2];
    bool present_known[2] = {false, false};
    bool present_read[2] = {false, false};
    bool any_placed = false;
    walk_view_placed_.assign(list.view_count, 0u);
    if (list.move_count != 0u && list.moves != nullptr) {
        for (std::uint32_t v = 0; v < list.view_count; ++v) {
            const std::uint32_t m = list.views[v].move;
            if (m == 0u || m > list.move_count) {
                continue;
            }
            const NebulaFrameMove& move = list.moves[m - 1u];
            const std::uint32_t source = move.source == NEBULA_MOVE_FINGER ? 1u : 0u;
            if (!present_read[source]) {
                present_read[source] = true;
                present_known[source] = read_present_pointer(move.source, present[source]);
            }
            if (present_known[source]) {
                walk_view_placed_[v] = 1u;
                any_placed = true;
            }
        }
    }
    walk_block_placed_.assign(list.block_count, 0u);
    if (any_placed) {
        for (std::uint32_t i = 0; i < list.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            if (item.view < list.view_count && walk_view_placed_[item.view] != 0u && item.block < list.block_count) {
                walk_block_placed_[item.block] = 1u;
            }
        }
    }

    // Cameras at t.
    walk_cameras_.resize(list.camera_count);
    for (std::uint32_t c = 0; c < list.camera_count; ++c) {
        walk_cameras_[c] = between && now.motion_ready ? camera_at(now.camera_motion[c], time.t) : affine_of(list.cameras[c].view);
    }
    walk_camera_stretch_.resize(list.camera_count);
    for (std::uint32_t c = 0; c < list.camera_count; ++c) {
        walk_camera_stretch_[c] = core::view_stretch(walk_cameras_[c]);
    }
    const bool in_water = (list.flags & NEBULA_FRAME_CAMERA_IN_WATER) != 0u;
    walk_.eye_water = {in_water, in_water};
    for (std::uint32_t c = 0; c < list.camera_count; ++c) {
        Affine34 world{};
        if (list.cameras[c].role != NEBULA_CAMERA_SCENE || !affine_inverse(walk_cameras_[c], world)) {
            continue;
        }
        // The camera's own cut (a turn or a jump past its limits): the new shot from its first picture on.
        const bool cut = !between || now.cut || (c < now.camera_motion.size() && now.camera_motion[c].cut);
        const bool was = cut ? in_water : (before->list->flags & NEBULA_FRAME_CAMERA_IN_WATER) != 0u;
        const auto by_water = [](const NebulaFrameList& l) { return l.water_up[0] != 0.0f || l.water_up[1] != 0.0f || l.water_up[2] != 0.0f; };
        const NebulaFrameList& wet = cut || by_water(list) ? list : *before->list;
        walk_.eye_water = core::eye_water(was, in_water, wet.water_point, wet.water_up, {world[3], world[7], world[11]});
        break;
    }
    walk_.eye_in_water = core::eye_in_water(walk_.eye_water, time.t, 0.0f);

    // Rows: each block's eye rows, its world rows where a program reads them, the light sets, then the instance rows
    // of instanced draws as the list holds them.
    std::uint32_t total = 0u;
    walk_block_rows_.resize(list.block_count);
    walk_block_world_.resize(list.block_count);
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const NebulaFrameBlock& block = list.blocks[b];
        const std::uint32_t matrices = block.model != 0u ? registries_.model(block.model).tables.draw_matrix_count : block.joint_count;
        walk_block_rows_[b] = total;
        total += matrices * kRowsPerMatrix;
        walk_block_world_[b] = now.block_world_wanted[b] != 0u ? total : walk_block_rows_[b];
        total += now.block_world_wanted[b] != 0u ? matrices * kRowsPerMatrix : 0u;
    }
    // The light sets: an empty one first (a draw without a light set reads it), then each set as its own count of lights
    // makes it.
    const std::uint32_t lights_first = total;
    total += core::light_set_rows(0u);
    walk_light_rows_.resize(list.light_set_count);
    for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
        walk_light_rows_[s] = total;
        total += core::light_set_rows(list.light_sets[s].count);
    }
    const std::uint32_t instances_first = total;
    total += list.instance_row_count;
    walk_rows_.resize(std::size_t{instances_first} * 4u + 4u);
    auto* rows = reinterpret_cast<float (*)[4]>(walk_rows_.data());
    UploadRing& matrix_ring = renderer_.matrix_ring();
    // The ring has no chunks (the compose pass writes into it, its rows indexed from its base): rows that fit neither the
    // frame's segment nor its spill left miss this frame. Thrown, they stopped the renderer (TO-PEER 27/32); the frame's
    // ask (render_core.cpp begin_walk_frame) makes the ring large enough before the frame whenever it can be made.
    const std::size_t rows_bytes = std::size_t{total} * 16u + 16u;
    const std::size_t instance_bytes = std::size_t{list.item_count} * 16u + 16u;
    const auto missed = [&](std::size_t bytes) {
        matrix_ring.require_frame_bytes(matrix_ring.bytes_per_frame() + bytes + instance_bytes);
        if (matrix_rows_missed_++ < 5u) {
            std::fprintf(stderr, "[render] the matrix ring had no room for a walk's %zu bytes (asked %zu, segment %zu, "
                                 "spill left %zu): this frame draws nothing new, and the ring grows before the next\n",
                         bytes, matrix_ring.requested(), matrix_ring.bytes_per_frame(), matrix_ring.spill_left());
        }
        return false;
    };
    const UploadRing::Allocation rows_at = matrix_ring.try_allocate(rows_bytes, 16u);
    if (rows_at.cpu == nullptr) {
        return missed(rows_bytes);
    }
    const auto base = static_cast<std::uint32_t>((rows_at.gpu - matrix_ring.gpu_base()) / 16u);

    // The compose pass makes every block's rows (compose_rows.hlsl; the CPU makes none, R5.8). A walk whose renderer cannot
    // run it here (a pass open) draws none of them.
    const bool moving = between && now.motion_ready && before != nullptr;
    // G2.6: a placed view's blocks are packed without their motions; the packing is made again when the placed views change.
    plan_compose(now, before, moving, static_cast<std::uint8_t>((present_known[0] ? 1u : 0u) | (present_known[1] ? 2u : 0u)));
    walk_.compose_gpu = now.compose_jobs != 0u && renderer_.compose_ready();
    stat_compose_missed_walks_ += now.compose_jobs != 0u && !walk_.compose_gpu ? 1u : 0u;

    // Each set's header row holds its light count as a float; its lights follow, four rows each.
    std::memset(rows + lights_first, 0, core::kLightSetHeaderRows * sizeof(float[4]));
    for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
        const NebulaFrameLightSet& set = list.light_sets[s];
        float (*header)[4] = rows + walk_light_rows_[s];
        float (*out)[4] = header + core::kLightSetHeaderRows;
        header[0][0] = static_cast<float>(set.count);
        header[0][1] = header[0][2] = header[0][3] = 0.0f;
        const NebulaFrameLight* lights = list.lights + set.first;
        const std::uint32_t pair = now.light_set_before.empty() ? NEBULA_NONE32 : now.light_set_before[s];
        if (!between || !now.motion_ready) {
            if (set.count != 0u) {
                std::memcpy(out, lights, std::size_t{set.count} * sizeof(NebulaFrameLight));
            }
            continue;
        }
        const std::uint32_t camera = now.light_camera[s];
        static const CameraMotion kNoCamera{};
        const CameraMotion& motion = camera != NEBULA_NONE32 ? now.camera_motion[camera] : kNoCamera;
        // The set the light was in before: its lights of the same number (a paired set holds the same follow words), each
        // mixed in its own space.
        const NebulaFrameLightSet* paired = pair != NEBULA_NONE32 ? &before->list->light_sets[pair] : nullptr;
        for (std::uint32_t l = 0; l < set.count; ++l) {
            const NebulaFrameLight* a = paired != nullptr && l < paired->count ? before->list->lights + paired->first + l : nullptr;
            light_rows_at(a, lights[l], motion, time.t, out + std::size_t{kRowsPerLight} * l);
        }
    }

    // The tracer lights the scene by the game's lamps this walk (rt_takes_lamps): the raster's point lights (a set's light
    // 4, and the ones from 8 on: program.hlsli's point light terms) are put out, so a lamp lights once, traced, shadowed.
    if (rt_takes_lamps()) {
        for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
            float (*out)[4] = rows + walk_light_rows_[s] + core::kLightSetHeaderRows;
            for (std::uint32_t l = 4u; l < list.light_sets[s].count; l = l == 4u ? 8u : l + 1u) {
                out[std::size_t{kRowsPerLight} * l][0] = out[std::size_t{kRowsPerLight} * l][1] = out[std::size_t{kRowsPerLight} * l][2] = 0.0f;
            }
        }
    }

    // The light sets from the CPU. The blocks' rows are the compose pass's; a block it does not make (no joints, a calc mode
    // past 2, a model of other joints), and every block of a walk that cannot run it, has rows of zeros: none of it draws.
    std::memcpy(rows_at.cpu + std::size_t{lights_first} * 16u, rows + lights_first,
                std::size_t{instances_first - lights_first} * 16u);
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        if (!walk_.compose_gpu || now.gpu_block[b] == 0u) {
            const std::uint32_t end = b + 1u < list.block_count ? walk_block_rows_[b + 1u] : lights_first;
            std::memset(rows_at.cpu + std::size_t{walk_block_rows_[b]} * 16u, 0, std::size_t{end - walk_block_rows_[b]} * 16u);
        }
    }
    walk_rows_upload_ = rows_at.cpu;
    if (list.instance_row_count != 0u) {
        std::memcpy(rows_at.cpu + std::size_t{instances_first} * 16u, list.instance_rows, std::size_t{list.instance_row_count} * 16u);
    }
    walk_.rows_address = matrix_ring.gpu_base();
    walk_.rows_base = base;

    // Where these rows were on the frame presented before: its own last walk, or its pair's.
    const bool ring_same = walk_rows_ring_ == matrix_ring.gpu_base() && walk_vertex_ring_ == renderer_.vertex_ring().gpu_base();
    walk_rows_ring_ = matrix_ring.gpu_base();
    walk_vertex_ring_ = renderer_.vertex_ring().gpu_base();
    const bool same_list = ring_same && !time.reset && now.rows_walk + 1u == walk_.serial;
    const bool from_before = ring_same && !time.reset && before != nullptr && !same_list && before->rows_walk + 1u == walk_.serial;
    walk_previous_.resize(list.block_count);
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        std::uint32_t previous = base + walk_block_rows_[b];
        if (same_list) {
            previous = now.block_rows[b];
        } else if (from_before && now.block_before[b] != NEBULA_NONE32) {
            previous = before->block_rows[now.block_before[b]];
        }
        walk_previous_[b] = previous;
    }
    now.block_rows.resize(list.block_count);
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        now.block_rows[b] = base + walk_block_rows_[b];
    }
    now.rows_walk = walk_.serial;

    // The instance table: one entry per item, in draw order. An instanced draw's light base is its first instance's
    // row. Vulkan binds it at its offset, which must be a multiple of minStorageBufferOffsetAlignment (at most 256).
    const UploadRing::Allocation instances = matrix_ring.try_allocate(instance_bytes, 256u);
    if (instances.cpu == nullptr) {
        return missed(instance_bytes);
    }
    walk_.instances = instances.gpu;
    {
        auto* out = reinterpret_cast<std::uint32_t*>(instances.cpu);
        for (std::uint32_t i = 0; i < list.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            const bool ring = (item.flags & NEBULA_ITEM_RING) != 0u;
            const bool instanced = (item.flags & NEBULA_ITEM_INSTANCES) != 0u;
            const bool rigid = ring || instanced || (item.flags & NEBULA_ITEM_ONE_MATRIX) != 0u ||
                               registries_.mesh(item.mesh).single_matrix != NEBULA_MODEL_NONE;
            const std::uint32_t add = rigid ? item.matrix * kRowsPerMatrix : 0u;
            out[0] = base + walk_block_rows_[item.block] + add;
            out[1] = walk_previous_[item.block] + add;
            out[2] = instanced                         ? base + instances_first + item.ring_at
                     : item.light_set != NEBULA_NONE32 ? base + walk_light_rows_[item.light_set]
                                                       : base + lights_first;
            out[3] = base + walk_block_world_[item.block] + add;
            out += 4u;
        }
    }

    if (walk_.compose_gpu) {
        // The pass writes its blocks' rows into this walk's rows, after the walk's last write of the ring and before any
        // draw reads them, from the list's kept inputs and the walk's cameras at t (and their inverses), in the ring past
        // the instance table.
        const UploadRing::Allocation cameras = matrix_ring.try_allocate(core::compose_camera_rows(now) * 16u, 16u);
        // The list's inputs where they are kept, or this walk's copy of them while the kept region has no room.
        const bool kept = cameras.cpu != nullptr && keep_compose_inputs(now);
        const std::size_t input_bytes = now.compose_inputs.size() * sizeof(float);
        const UploadRing::Allocation inputs =
            cameras.cpu != nullptr && !kept ? matrix_ring.try_allocate(input_bytes, 16u) : UploadRing::Allocation{};
        if (cameras.cpu == nullptr || (!kept && inputs.cpu == nullptr)) {
            // No room left in the frame's bytes (render_core.cpp asks for them before the frame; this one asked too few):
            // the ring grows before the next frame, and this walk draws none of the composed blocks (as with a pass open,
            // above): one picture without them, where the game stopped before.
            matrix_ring.require_frame_bytes(matrix_ring.bytes_per_frame() + input_bytes);
            walk_.compose_gpu = false;
            ++stat_compose_missed_walks_;
            if (compose_room_missed_++ < 5u) {
                std::fprintf(stderr, "[render] the matrix ring had no room for the compose pass's %zu bytes: this picture "
                                     "draws none of its composed blocks, and the ring grows before the next\n",
                             input_bytes);
            }
        } else {
            const float* sky_tilt = nullptr;
#if defined(NEBULA_RT_HOST)
            // The ray traced look: the sky the game draws (and with it the picture the rays read of it) turned as the
            // stage's record turns its sky and its sun, where the game does not turn it so itself. The model's up is its
            // first joint's; Original and Enhanced draw it as the game does.
            float tilt[9];
            if (rt_ready_ && rt::rt_active()) {
                for (std::uint32_t b = 0; b < list.block_count && sky_tilt == nullptr; ++b) {
                    const NebulaFrameBlock& block = list.blocks[b];
                    if ((block.flags & NEBULA_BLOCK_AT_CAMERA) == 0u || block.joint_count == 0u || block.joints == nullptr) {
                        continue;
                    }
                    if (const std::optional<core::RtStageRecord> record = core::rt_surfaces().stage(core::rt_stage_now())) {
                        const float drawn_up[3] = {block.joints[0][1], block.joints[1][1], block.joints[2][1]};
                        core::rt_sky_tilt(drawn_up, record->sky_up, tilt);
                        sky_tilt = tilt;
                        if (!sky_tilt_told_) {
                            sky_tilt_told_ = true;
                            std::fprintf(stderr, "[rt] the sky's up as drawn %.3f %.3f %.3f, as the table holds it %.3f %.3f %.3f\n",
                                         static_cast<double>(drawn_up[0]), static_cast<double>(drawn_up[1]), static_cast<double>(drawn_up[2]),
                                         static_cast<double>(record->sky_up[0]), static_cast<double>(record->sky_up[1]),
                                         static_cast<double>(record->sky_up[2]));
                        }
                    }
                }
            }
#endif
            core::write_compose_cameras(now, walk_cameras_, reinterpret_cast<float (*)[4]>(cameras.cpu), sky_tilt);
            std::uint32_t inputs_at = now.compose_kept_row;
            if (!kept) {
                std::memcpy(inputs.cpu, now.compose_inputs.data(), input_bytes);
                inputs_at = static_cast<std::uint32_t>((inputs.gpu - matrix_ring.gpu_base()) / 16u);
            }
            compose::Constants constants;
            constants.job_count = now.compose_jobs;
            constants.inputs_at = inputs_at;
            constants.cameras_at = static_cast<std::uint32_t>((cameras.gpu - matrix_ring.gpu_base()) / 16u);
            constants.rows_at = base;
            constants.moving = moving ? 1u : 0u;
            constants.t = moving ? time.t : 1.0f;
            renderer_.compose_rows(constants);
            stat_compose_jobs_ += now.compose_jobs;
            // The ring's next write starts on a page of its own: a renderer that copies its upload memory to the GPU by
            // the page (Direct3D 11's write-watched shadow) would copy a page holding these rows over the pass's.
            static_cast<void>(matrix_ring.try_allocate(16u, compose::kPageBytes));
        }
    }
    // The walk's CPU time to its rows (P-156's measure: from the walk's start to the end of the row fill).
    stat_rows_qpc_ += static_cast<std::uint64_t>(galaxy::qpc_now() - rows_start);
    ++stat_rows_walks_;

    // The frame's vertices for this walk: copied once a walk, positions moved at t where an item's pair has as many.
    if (list.ring_vertex_bytes != 0u) {
        const UploadRing::Allocation vertices = renderer_.vertex_ring().allocate(list.ring_vertex_bytes, 16u);
        walk_.ring_vertices = vertices.gpu;
        // The ring is write-combined memory: the positions moved at t are made in a copy of the vertices, which then go
        // out in one sequential copy, not patched in place after it.
        if (between && before != nullptr && !now.cut) {
            const auto* source = static_cast<const std::byte*>(list.ring_vertices);
            walk_ring_stage_.assign(source, source + list.ring_vertex_bytes);
            std::byte* const shaped = walk_ring_stage_.data();
            for (std::uint32_t i = 0; i < list.item_count; ++i) {
                const NebulaFrameItem& item = list.items[i];
                const std::uint32_t pair = now.item_before[i];
                if ((item.flags & NEBULA_ITEM_RING) == 0u || pair == NEBULA_NONE32 ||
                    (any_placed && item.view < list.view_count && walk_view_placed_[item.view] != 0u)) {
                    continue;
                }
                const NebulaFrameItem& other = before->list->items[pair];
                if (!core::ring_shape_matches(item, other)) {
                    continue;
                }
                const auto* a = static_cast<const std::byte*>(before->list->ring_vertices) + other.ring_at;
                const auto* b = static_cast<const std::byte*>(list.ring_vertices) + item.ring_at;
                std::byte* to = shaped + item.ring_at;
                const std::uint32_t second = (item.flags & NEBULA_ITEM_WIDE) != 0u ? item.mesh - 16u : 0u;
                const auto lerp3 = [t = time.t](const std::byte* from_a, const std::byte* from_b, std::byte* out) {
                    float pa[3], pb[3], p[3];
                    std::memcpy(pa, from_a, sizeof(pa));
                    std::memcpy(pb, from_b, sizeof(pb));
                    for (unsigned c = 0; c < 3u; ++c) p[c] = pa[c] + (pb[c] - pa[c]) * t;
                    std::memcpy(out, p, sizeof(p));
                };
                for (std::uint32_t v = 0; v < item.ring_count; ++v) {
                    lerp3(a + v * item.mesh, b + v * item.mesh, to + v * item.mesh);
                    if (second != 0u) {
                        lerp3(a + v * item.mesh + second, b + v * item.mesh + second, to + v * item.mesh + second);
                    }
                }
            }
            std::memcpy(vertices.cpu, shaped, list.ring_vertex_bytes);
        } else {
            std::memcpy(vertices.cpu, list.ring_vertices, list.ring_vertex_bytes);
        }
        // The vertices they were at on the frame before, for what writes motion: its own, or its pair's.
        walk_ring_previous_ = same_list ? now.ring_address : from_before ? before->ring_address : gpu::Address{0u};
        walk_.same_list_ring = same_list;
        now.ring_address = vertices.gpu;
    }
    walk_.same_list_shapes = same_list;
    walk_.shapes_from_before = from_before;
    walk_kept_shapes(now, before, time, any_placed);
    if (list.ring_index_count != 0u) {
        const std::size_t bytes = std::size_t{list.ring_index_count} * 4u;
        const UploadRing::Allocation indices = renderer_.index_ring().allocate(bytes, 4u);
        std::memcpy(indices.cpu, list.ring_indices, bytes);
        walk_.ring_indices = indices.gpu;
    }

    // Views: their projections at t (A1.4, galaxy::math::view_lens_at: a perspective lens by its parameters, any other
    // record each value on a line), and where the projection was on the frame before.
    walk_view_projections_.resize(list.view_count);
    walk_view_previous_.resize(list.view_count);
    // A placed view (above) moves by the newest pointer's distance from where the step saw it, in the view's own units
    // before its projection. The game's rules keep the step's place.
    bool pointer_moved = false;
    for (std::uint32_t v = 0; v < list.view_count; ++v) {
        const NebulaFrameView& view = list.views[v];
        core::ViewProjection& at = walk_view_projections_[v];
        std::memcpy(at.matrix, view.projection, sizeof(at.matrix));
        at.near_z = view.near_z;
        at.far_z = view.far_z;
        at.fov_y = view.fov_y;
        at.orthographic = view.orthographic != 0u;
        const std::uint32_t pair = now.view_before.empty() ? NEBULA_NONE32 : now.view_before[v];
        const NebulaFrameView* other = pair != NEBULA_NONE32 ? &before->list->views[pair] : nullptr;
        if (between && other != nullptr && other->orthographic == view.orthographic && !now.cut) {
            galaxy::math::ViewLens from;
            galaxy::math::ViewLens to;
            std::memcpy(from.matrix, other->projection, sizeof(from.matrix));
            std::memcpy(to.matrix, view.projection, sizeof(to.matrix));
            from.near_z = other->near_z;
            from.far_z = other->far_z;
            from.fov_y = other->fov_y;
            to.near_z = view.near_z;
            to.far_z = view.far_z;
            to.fov_y = view.fov_y;
            galaxy::math::ViewLens lens;
            galaxy::math::view_lens_at(from, to, time.t, lens);
            std::memcpy(at.matrix, lens.matrix, sizeof(at.matrix));
            at.near_z = lens.near_z;
            at.far_z = lens.far_z;
            at.fov_y = lens.fov_y;
        }
        if (walk_view_placed_[v] != 0u) {
            const NebulaFrameMove& move = list.moves[view.move - 1u];
            const std::uint32_t source = move.source == NEBULA_MOVE_FINGER ? 1u : 0u;
            {
                const float newest[2] = {present[source].x, present[source].y};
                float by[2] = {0.0f, 0.0f};
                for (unsigned k = 0; k < 2u; ++k) {
                    if ((move.axes & (1u << k)) != 0u && std::isfinite(newest[k]) && move.least[k] <= move.most[k]) {
                        by[k] = (std::clamp(newest[k], move.least[k], move.most[k]) - move.from[k]) * move.units[k];
                    }
                }
                if (std::isfinite(by[0]) && std::isfinite(by[1]) && (by[0] != 0.0f || by[1] != 0.0f)) {
                    // The view's space moved by `by` at each vertex in the move's weight (galaxy::math::move_projection): all
                    // of it, or with NEBULA_MOVE_WEIGHTED (A2.6) a trail's head by its depth or a tether along its line.
                    static constexpr float kWhole[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                    galaxy::math::move_projection(at.matrix, by[0], by[1],
                                                  (move.axes & NEBULA_MOVE_WEIGHTED) != 0u ? move.weight : kWhole);
                }
                pointer_moved = pointer_moved || source == 0u;
            }
        }
        core::ViewProjection& previous = walk_view_previous_[v];
        previous = at;
        if (same_list) {
            previous = now.view_projections[v];
        } else if (from_before && other != nullptr && other->orthographic == view.orthographic) {
            previous = before->view_projections[pair];
        }
    }
    now.view_projections = walk_view_projections_;
    // --diagnostics pointer-latency: a picture that draws the pointer at its moment answers the newest sample, timed from
    // when the host read it; a sample once counted is not counted again.
    if (pointer_moved && ::galaxy::diagnosing(::galaxy::kDiagnosePointerLatency)) {
        const std::uint64_t serial_base = present[0].sequence * kPointerSerialRoom;
        if (present_stamp_.serial < serial_base || present[0].x != present_pointer_last_[0] || present[0].y != present_pointer_last_[1]) {
            present_pointer_last_[0] = present[0].x;
            present_pointer_last_[1] = present[0].y;
            const auto now_ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
            present_stamp_.serial = present_stamp_.serial < serial_base ? serial_base : std::min(present_stamp_.serial + 1u, serial_base + kPointerSerialRoom - 1u);
            present_stamp_.generation = 1u;
            present_stamp_.selected_ns = present[0].sampled_ns != 0u && present[0].sampled_ns <= now_ns ? present[0].sampled_ns : now_ns;
            present_stamp_.processed_ns = now_ns;
            present_stamp_.drawn_ns = now_ns;
            present_stamp_.acquisition_age_known = false;
        }
        render_pointer_response_ = present_stamp_;
        ++present_moved_pictures_;
    }
    // Each view's four side planes in eye space, from x and y against w = -z, with the jitter's room: normal and length.
    walk_view_planes_.resize(list.view_count);
    for (std::uint32_t v = 0; v < list.view_count; ++v) {
        const core::ViewProjection& projection = walk_view_projections_[v];
        const float a = projection.matrix[0][0], b = projection.x_offset(), c = projection.matrix[1][1], d = projection.y_offset();
        const float x_slack = std::fabs(a) * 0.01f + 0.01f, y_slack = std::fabs(c) * 0.01f + 0.01f;
        const float sides[4][3] = {{a, 0.0f, b - 1.0f - x_slack}, {-a, 0.0f, -b - 1.0f - x_slack},
                                   {0.0f, c, d - 1.0f - y_slack}, {0.0f, -c, -d - 1.0f - y_slack}};
        std::array<float, 16>& planes = walk_view_planes_[v];
        for (unsigned k = 0; k < 4u; ++k) {
            const float nx = sides[k][0], ny = sides[k][1], nz = sides[k][2];
            planes[k * 4u] = nx;
            planes[k * 4u + 1u] = ny;
            planes[k * 4u + 2u] = nz;
            planes[k * 4u + 3u] = std::sqrt(nx * nx + ny * ny + nz * nz);
        }
    }
    walk_views_.assign(list.view_count, WalkView{});
    walk_constants_.assign(list.constants_count, core::StaticSlot{});
    walk_constants_known_.assign(list.constants_count, 0u);
    rt_white_reset();
    walk_constants_static_.assign(list.constants_count, 0u);
    walk_material_at_.assign(list.constants_count, NEBULA_NONE32);
    walk_lerped_.clear();
    ++walk_view_stamp_;
    return true;
}

const RenderCore::WalkView& RenderCore::walk_view(std::uint32_t index, const NebulaFramePass& pass) {
    WalkView& entry = walk_views_[index];
    if (entry.stamp == walk_view_stamp_) {
        return entry;
    }
    entry.stamp = walk_view_stamp_;
    const NebulaFrameView& view = walk_.now->list->views[index];
    const FrameMap& map = renderer_.frame_map();

    const ScaledViewport scaled = viewport_pixels(view.viewport, map);
    entry.viewport = gpu::ViewportRect{scaled.x, scaled.y, scaled.width, scaled.height, scaled.min_depth, scaled.max_depth};
    const auto left = static_cast<std::int32_t>(view.scissor[0]);
    const auto top = static_cast<std::int32_t>(view.scissor[1]);
    const ScaledSceneRect rect = rect_pixels(left, top, left + static_cast<std::int32_t>(view.scissor[2]),
                                             top + static_cast<std::int32_t>(view.scissor[3]), map);
    entry.empty = rect.empty() || !scaled.valid();
    entry.scissor = gpu::rect(rect.left, rect.top, rect.right, rect.bottom);
    // --diagnostics scene-pixels-off: a perspective view's draws keep their vertices and lose their pixels (one pixel left).
    if (view.orthographic == 0u && !entry.empty && ::galaxy::diagnosing(::galaxy::kDiagnoseScenePixelsOff)) {
        entry.scissor = gpu::rect(rect.left, rect.top, rect.left + 1, rect.top + 1);
    }

    const UploadRing::Allocation out = renderer_.constant_ring().allocate(sizeof(core::ViewRows), 256u);
    core::ViewRows rows{};
    // The record's projection, its depth a hair inside the far plane (fill_vs_projection: nothing at the far plane is
    // clipped by it).
    constexpr float kFarEps = 1.0f - 1e-7f;
    std::memcpy(rows.projection, walk_view_projections_[index].matrix, sizeof(rows.projection));
    for (unsigned col = 0; col < 4u; ++col) {
        rows.projection[2][col] *= kFarEps;
    }
    float width = std::fabs(view.viewport[2]) * map.sx;
    float height = std::fabs(view.viewport[3]) * map.sy;
    if (rt_sky_face_ >= 0 && view.orthographic == 0u) {
        // A face of the tracer's sky picture (rt_sky_capture): the view's own depth terms (z' = P22 z + P23 at w = -z, the
        // distance along -z), a square 90-degree frustum turned to the face (clip = P R x, R's rows the face's right, up
        // and forward), its square of the picture.
        const auto face = static_cast<unsigned>(rt_sky_face_);
        const float* forward = kRtSkyFaces[face][0];
        const float* up = kRtSkyFaces[face][1];
        const float right[3] = {forward[1] * up[2] - forward[2] * up[1], forward[2] * up[0] - forward[0] * up[2],
                                forward[0] * up[1] - forward[1] * up[0]};
        const float depth_scale = -rows.projection[2][2], depth_offset = rows.projection[2][3];
        std::memset(rows.projection, 0, sizeof(rows.projection));
        for (unsigned k = 0; k < 3u; ++k) {
            rows.projection[0][k] = right[k];
            rows.projection[1][k] = up[k];
            rows.projection[2][k] = depth_scale * forward[k];
            rows.projection[3][k] = forward[k];
        }
        rows.projection[2][3] = depth_offset;
        const auto size = static_cast<float>(kRtSkyFace);
        const float x = static_cast<float>(face % 3u) * size, y = static_cast<float>(face / 3u) * size;
        entry.viewport = gpu::ViewportRect{x, y, size, size, scaled.min_depth, scaled.max_depth};
        entry.scissor = gpu::rect(static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), static_cast<std::int32_t>(x + size),
                                  static_cast<std::int32_t>(y + size));
        entry.empty = false;
        width = height = size;
    }
    float jitter_x = 0.0f, jitter_y = 0.0f;
    if (temporal_scene_ && pass.layer == NEBULA_LAYER_SCENE && view.orthographic == 0u && width > 0.0f && height > 0.0f) {
        jitter_x = 2.0f * scene_jitter_px_[0] / width;
        jitter_y = -2.0f * scene_jitter_px_[1] / height;
        for (unsigned col = 0; col < 4u; ++col) {
            rows.projection[0][col] += jitter_x * rows.projection[3][col];
            rows.projection[1][col] += jitter_y * rows.projection[3][col];
        }
    }
    // The frame before's projection as the motion rows take it: x scale and offset, y's, and the depth row's two terms
    // in the console's sign (the shaders' previous_projection).
    const core::ViewProjection& previous = walk_view_previous_[index];
    rows.previous[0][0] = previous.matrix[0][0];
    rows.previous[0][1] = previous.x_offset();
    rows.previous[0][2] = previous.matrix[1][1];
    rows.previous[0][3] = previous.y_offset();
    rows.previous[1][0] = -previous.matrix[2][2];
    rows.previous[1][1] = -previous.matrix[2][3];
    rows.previous[1][2] = view.orthographic != 0u ? 1.0f : 0.0f;
    rows.motion[0] = jitter_x;
    rows.motion[1] = jitter_y;
    rows.motion[2] = 0.5f * width;
    rows.motion[3] = -0.5f * height;
    rows.raster[0] = width;
    rows.raster[1] = height;
    std::memcpy(rows.sky_up, sky_up_, sizeof(rows.sky_up));
    // Bits 5 and 6: where the shown movie's chroma sits (movie.hlsl).
    rows.view_flags = view_flags_ | (static_cast<std::uint32_t>(texture_store_.movie_chroma_siting()) << 5u);
    rows.scale[1] = walk_.time.t;
    rows.scale[2] = walk_.time.t_prev;
    // The frame's part of the maps' level bias (SamplerFrameBias): the views are written again where the scene begins
    // and ends, so the scene's holds only inside it.
    rows.map_bias[0] = scene_mip_bias_;
    rows.map_bias[1] = walk_.mip_lines;
    std::memcpy(out.cpu, &rows, sizeof(rows));
    entry.address = out.gpu;
    // Half a line's and a point's width in this target's pixels (the item's are lines of the frame).
    entry.frame_height = static_cast<float>(map.height);
    // Far scenery's size (far_fade): half the height times the projection's y scale, in the pixels the picture is shown at
    // (a temporal upscaler's output, where it makes more than the scene draws).
    entry.pixel_scale = 0.0f;
    if (view.orthographic == 0u && height > 0.0f) {
        const unsigned output_width = renderer_.temporal_output_width();
        const float upscale = temporal_scene_ && map.width != 0u && output_width > map.width
                                  ? static_cast<float>(output_width) / static_cast<float>(map.width)
                                  : 1.0f;
        entry.pixel_scale = 0.5f * std::fabs(walk_view_projections_[index].matrix[1][1]) * height * upscale;
    }
    return entry;
}

const core::StaticSlot& RenderCore::walk_material(std::uint32_t index) {
    const NebulaFrameList& list = *walk_.now->list;
    const NebulaFrameConstants& constants = list.constants[index];
    core::StaticSlot& slot = walk_constants_[index];
    if (walk_constants_known_[index] != 0u) {
        return slot;
    }
    walk_constants_known_[index] = 1u;
    if (material_block(constants)) {
        // A material form's record (FRAME-MODEL 2.11): the registered block as it is, an instance's block written once while
        // its values hold, or rows made for this walk.
        const NebulaFrameConstants* before = walk_material_before(index);
        const bool off = rt_draw_off(index) > 0.0f;  // its colours are this frame's own (core::slate_rows)
        if (before == nullptr && !material_moves(constants) && !off) {
            slot = registries_.slot(constants.slot);
            walk_constants_static_[index] = 1u;
            return slot;
        }
        const bool held = constants.instance != NEBULA_NONE32 && constants.ambient == NEBULA_NONE32 && constants.source_count == 0u &&
                          constants.camera == NEBULA_NONE32;
        const core::InstanceValues* values = held ? material_instances_.at(constants.instance, walk_.now->serial) : nullptr;
        const bool still = held && !off && (before == nullptr ||
                                    (before->instance == constants.instance && before->slot == constants.slot &&
                                     before->ambient == NEBULA_NONE32 && before->source_count == 0u &&
                                     material_instances_.at(before->instance, walk_.before->serial) == values));
        if (still) {
            const std::uint32_t version = values != nullptr ? values->serial : 0u;
            if (const core::StaticSlot* kept = instance_blocks_.find(constants.instance, constants.slot, version)) {
                slot = *kept;
                return slot;
            }
            walk_material_settle(index);
            slot = instance_blocks_.write(constants.instance, constants.slot, version, walk_material_rows(index), constants.vertex_rows,
                                          constants.pixel_rows);
            return slot;
        }
        ++material_ring_blocks_;
    }
    UploadRing& ring = renderer_.constant_ring();
    const std::size_t vertex_bytes = std::size_t{constants.vertex_rows} * 16u;
    const std::size_t pixel_bytes = std::size_t{constants.pixel_rows} * 16u;
    const UploadRing::Allocation vertex = ring.allocate(std::max<std::size_t>(vertex_bytes, 16u), 256u);
    const UploadRing::Allocation pixel = ring.allocate(std::max<std::size_t>(pixel_bytes, 16u), 256u);
    slot.vertex_rows = vertex.gpu;
    slot.pixel_rows = pixel.gpu;

    walk_material_settle(index);
    const float* rows = walk_material_rows(index);
    std::vector<float> lit;
    rt_white_rows(index, rows, std::size_t{constants.vertex_rows} + constants.pixel_rows, lit);
    rt_off_rows(index, rows, lit);
    std::memcpy(vertex.cpu, rows, vertex_bytes);
    std::memcpy(pixel.cpu, rows + std::size_t{constants.vertex_rows} * 4u, pixel_bytes);
    return slot;
}

// The record of the list before that entry `index` moves from at this walk's t, or null (none paired, another path or
// shape, a cut). For step 3's new path, also null when both are their registered blocks as they are.
const NebulaFrameConstants* RenderCore::walk_material_before(std::uint32_t index) const {
    return walk_.between ? material_pair(index) : nullptr;
}

// walk_material_before's record at any picture of the pair, in-between or not (G2.8: whether an entry's rows follow t).
const NebulaFrameConstants* RenderCore::material_pair(std::uint32_t index) const {
    const NebulaFrameConstants& constants = walk_.now->list->constants[index];
    if (walk_.before == nullptr || walk_.now->constants_before.empty() || walk_.now->constants_before[index] == NEBULA_NONE32 ||
        walk_.now->cut) {
        return nullptr;
    }
    const NebulaFrameConstants& candidate = walk_.before->list->constants[walk_.now->constants_before[index]];
    // Rows of the step before mix in only when the same step's path wrote them (the switch's bits, FRAME-MODEL 2.7.3).
    if (candidate.flags != constants.flags || candidate.vertex_rows != constants.vertex_rows || candidate.pixel_rows != constants.pixel_rows ||
        candidate.coord_row_count != constants.coord_row_count ||
        (constants.coord_row_count != 0u &&
         std::memcmp(candidate.coord_rows, constants.coord_rows, constants.coord_row_count * sizeof(constants.coord_rows[0])) != 0)) {
        return nullptr;
    }
    if (!material_block(constants)) {
        return candidate.slot == NEBULA_NONE32 ? &candidate : nullptr;
    }
    if (candidate.rows != nullptr || candidate.slot == NEBULA_NONE32 || (!material_moves(candidate) && !material_moves(constants))) {
        return nullptr;
    }
    return &candidate;
}

// A new-path record's rows (FRAME-MODEL 2.11): its registered block with the values over it from `list`, as list `serial`
// had them.
void RenderCore::walk_material_build(const NebulaFrameList& list, std::uint32_t serial, const NebulaFrameConstants& constants,
                                     float (*out)[4]) const {
    const core::StaticSlot& base = registries_.slot(constants.slot);
    core::BlockValues values;
    values.instance = constants.instance != NEBULA_NONE32 ? material_instances_.at(constants.instance, serial) : nullptr;
    values.ambient = constants.ambient != NEBULA_NONE32 && constants.ambient < list.ambient_count
                         ? list.ambients + std::size_t{constants.ambient} * 2u
                         : nullptr;
    values.sources = constants.sources;
    values.source_count = constants.source_count;
    values.source_values = list.source_values;
    values.source_value_count = list.source_value_count;
    core::build_block(reinterpret_cast<const float (*)[4]>(base.cpu), base.sources, constants.vertex_rows + constants.pixel_rows, values, out);
}

namespace {
constexpr std::uint32_t kWalkRowsAsListed = NEBULA_NONE32 - 1u;
}

// The list's own rows, or at t: once a walk, kept in walk_lerped_ for walk_same_material. The only place walk_lerped_
// grows, so no pointer from walk_material_rows is held across it. Step 3's new path makes its rows here (FRAME-MODEL 2.11).
void RenderCore::walk_material_settle(std::uint32_t index) {
    constexpr std::uint32_t kAsListed = kWalkRowsAsListed;
    const NebulaFrameConstants& constants = walk_.now->list->constants[index];
    std::uint32_t& at = walk_material_at_[index];
    if (at != NEBULA_NONE32) {
        return;
    }
    const std::size_t count = std::size_t{constants.vertex_rows} + constants.pixel_rows;
    const NebulaFrameConstants* other = walk_material_before(index);
    if (material_block(constants)) {
        const std::size_t first = walk_lerped_.size();
        walk_lerped_.resize(first + count * 4u * (other != nullptr ? 3u : 1u));
        auto* out = reinterpret_cast<float (*)[4]>(walk_lerped_.data() + first);
        if (other == nullptr) {
            walk_material_build(*walk_.now->list, walk_.now->serial, constants, out);
        } else {
            auto* now = out + count;
            auto* before = now + count;
            walk_material_build(*walk_.now->list, walk_.now->serial, constants, now);
            walk_material_build(*walk_.before->list, walk_.before->serial, *other, before);
            core::mix_block(before, now, static_cast<std::uint32_t>(count), constants.coord_rows, constants.coord_row_count,
                            walk_.time.t, out);
            walk_lerped_.resize(first + count * 4u);
        }
        if (constants.camera != NEBULA_NONE32 && constants.camera < walk_cameras_.size()) {
            // A billboard's coordinates that read the eye, turned by this picture's view of the camera (R3.7).
            core::turn_eye_rows(registries_.slot(constants.slot).sources, static_cast<std::uint32_t>(count),
                                reinterpret_cast<const float (*)[4]>(walk_cameras_[constants.camera].data()), out, constants.sources,
                                constants.source_count);
            // An anchored fog's range from the anchor (at t, between its two steps) in this picture's view (R5.6).
            const NebulaFrameList& frame = *walk_.now->list;
            if (const float* anchor = core::fog_anchor(constants.sources, constants.source_count, frame.source_values,
                                                       frame.source_value_count)) {
                float place[4];
                std::memcpy(place, anchor, sizeof(place));
                const float* was = other != nullptr ? core::fog_anchor(other->sources, other->source_count,
                                                                         walk_.before->list->source_values,
                                                                         walk_.before->list->source_value_count)
                                                    : nullptr;
                const float t = walk_.time.t;
                if (was != nullptr && t < 1.0f) {
                    for (unsigned i = 0; i < 4u; ++i) place[i] = was[i] + (anchor[i] - was[i]) * t;
                }
                core::resolve_fog_rows(registries_.slot(constants.slot).sources, static_cast<std::uint32_t>(count),
                                       reinterpret_cast<const float (*)[4]>(walk_cameras_[constants.camera].data()), place, out);
            }
        }
        at = static_cast<std::uint32_t>(first);
        return;
    }
    at = kAsListed;
    if (other != nullptr && count != 0u) {
        const float t = walk_.time.t;
        const std::size_t first = walk_lerped_.size();
        walk_lerped_.resize(first + count * 4u);
        float* out = walk_lerped_.data() + first;
        const float* a = &other->rows[0][0];
        const float* b = &constants.rows[0][0];
        for (std::size_t i = 0; i < count * 4u; ++i) {
            out[i] = std::isfinite(a[i]) && std::isfinite(b[i]) ? a[i] + (b[i] - a[i]) * t : b[i];
        }
        // Coordinate matrices move as matrices: scrolling unwraps, and a step shows the new cell.
        for (std::uint32_t i = 0; i < constants.coord_row_count; ++i) {
            const auto row = constants.coord_rows[i];
            if (row + 3u > count) {
                continue;
            }
            const float* ma = &other->rows[row][0];
            const float* mb = &constants.rows[row][0];
            tex_matrix_at(ma, mb, tex_matrix_spatial(ma, mb), t, out + row * 4u);
        }
        at = static_cast<std::uint32_t>(first);
    }
}

const float* RenderCore::walk_material_rows(std::uint32_t index) const {
    const std::uint32_t at = walk_material_at_[index];
    assert(at != NEBULA_NONE32);
    return at == kWalkRowsAsListed ? reinterpret_cast<const float*>(walk_.now->list->constants[index].rows) : walk_lerped_.data() + at;
}

bool RenderCore::walk_same_material(std::uint32_t a, std::uint32_t b) {
    const NebulaFrameList& list = *walk_.now->list;
    if (same_material(list, a, b)) {
        return true;
    }
    const NebulaFrameConstants& ca = list.constants[a];
    const NebulaFrameConstants& cb = list.constants[b];
    if (ca.slot != NEBULA_NONE32 || cb.slot != NEBULA_NONE32 || ca.vertex_rows != cb.vertex_rows || ca.pixel_rows != cb.pixel_rows) {
        return false;
    }
    const std::size_t bytes = (std::size_t{ca.vertex_rows} + ca.pixel_rows) * 16u;
    if (bytes == 0u) {
        return true;
    }
    walk_material_settle(a);
    walk_material_settle(b);
    return std::memcmp(walk_material_rows(a), walk_material_rows(b), bytes) == 0;
}

// Ring draws after `first` are drawn under its state while they differ from it only in their rows, vertices and
// indices: each is a draw of its own, its indices as listed from its own first vertex (a base vertex from the first
// draw's), its rows named through its own instance row (DrawRoot::first_instance: its item's), so no vertex or index is
// rewritten in the ring (P-046; the vertices are as their site wrote them, FRAME-MODEL 2.12). Pattern draws
// (NEBULA_ITEM_PATTERN) of one index list are drawn the same way from the list.
std::uint32_t RenderCore::merge_ring_run(std::uint32_t first, std::uint32_t end, std::uint32_t& index_count, bool always) {
    const NebulaFrameList& list = *walk_.now->list;
    const NebulaFrameItem& head = list.items[first];
    const std::uint32_t stride = head.mesh;
    index_count = head.count;
    const bool pattern = (head.flags & NEBULA_ITEM_PATTERN) != 0u;
    if (stride == 0u) {
        return 1u;
    }
    std::uint32_t count = 1u;
    while (first + count < end) {
        const NebulaFrameItem& next = list.items[first + count];
        if (next.flags != head.flags || next.pipeline != head.pipeline || next.textures != head.textures || next.view != head.view ||
            next.light_set != head.light_set || next.mesh != stride || next.line_width != head.line_width ||
            next.point_size != head.point_size || (pattern && next.first != head.first) || next.ring_at < head.ring_at ||
            (next.ring_at - head.ring_at) % stride != 0u) {
            break;
        }
        if (always ? !walk_same_material_always(next.constants, head.constants)
                   : !walk_same_material(next.constants, head.constants)) {
            break;
        }
        // A drop shadow's volume the tracer draws, and water or glass whose colour it gave, are left out by themselves:
        // they never ride in a run that is drawn.
        if (rt_hides(next.slot) != rt_hides(head.slot) || rt_hides_clear(first + count) != rt_hides_clear(first) ||
            rt_hides_site(first + count) != rt_hides_site(first)) {
            break;
        }
        index_count += next.count;
        ++count;
    }
    return count;
}

std::uint32_t RenderCore::drawn_picture(std::uint32_t texture) {
    struct Host {
        RenderCore& core;
        [[nodiscard]] static bool traced() noexcept { return rt::rt_wanted(); }
        [[nodiscard]] bool replaced(std::uint64_t name) const noexcept {
            const std::uint64_t packs = core.texture_store_.texture_pack_replace_key();
            return packs == TextureStore::kPackPending || (packs != 0u && core.texture_store_.texture_pack_replaces(name));
        }
        // Registered before the model that brought it was handed over, so the store knows its id (Registries::apply).
        [[nodiscard]] std::uint32_t loaded(std::uint64_t picture) const {
            const std::uint32_t copy = core.registries_.pictures().texture(picture);
            return copy != 0u && core.texture_store_.handle(copy).resource != nullptr ? copy : 0u;
        }
    };
    return core::drawn_picture(registries_.clean_pictures(), Host{*this}, texture);
}

std::uint64_t RenderCore::pictures_revision() noexcept {
    registries_.clean_pictures().packs(texture_store_.texture_pack_replace_key());
    return core::pictures_revision(texture_store_.revision(), registries_.clean_pictures().changes(), rt::rt_wanted());
}

void RenderCore::walk_tables(std::uint32_t id, gpu::Address& lists, std::uint32_t& first, std::uint32_t& targets) {
    core::TextureTable& table = registries_.table(id);
    table.last_frame = walk_.now->serial;
    table.retired = false;
    const bool traced = rt::rt_wanted();
    const bool native_look = enhanced_lighting_ || traced;
    const std::uint32_t generation = sampler_generation_in(renderer_.sampler_generation(), native_look, traced);
    // The targets' pictures stand until the next walk, a picture's view changed (a copy, a take, a target pass or the
    // scene published it in another image), a generated frame's copy was written or the generation moved (the null
    // slot): then the target slots are written again (core::TargetSlots).
    const TargetState state{walk_.serial, texture_store_.views_changed(), generated_notes_, generation};
    if (!(state == target_state_seen_)) {
        target_state_seen_ = state;
        ++target_state_;
    }
    // core::walk_list's host: the store, the renderer and this walk.
    struct Host {
        using Handle = TextureHandle;
        RenderCore& core;
        [[nodiscard]] std::uint64_t walk() const noexcept { return core.walk_.serial; }
        [[nodiscard]] std::uint64_t state() const noexcept { return core.target_state_; }
        bool native_look;
        bool traced;
        bool sky_only;  // samplers made for a sky's table are stale once another draw names it
        [[nodiscard]] std::uint32_t generation() const noexcept {
            return sampler_generation_in(core.renderer_.sampler_generation(), native_look, traced) << 1u | (sky_only ? 1u : 0u);
        }
        [[nodiscard]] std::uint64_t revision() const noexcept { return core.pictures_revision(); }
        [[nodiscard]] static bool is_target(std::uint32_t texture) noexcept { return TextureStore::is_target(texture); }
        [[nodiscard]] TextureHandle handle(std::uint32_t texture) { return core.texture_store_.handle(core.drawn_picture(texture)); }
        [[nodiscard]] std::uint32_t texture_slot(const TextureHandle& handle) const noexcept {
            return core.renderer_.texture_slot(handle);
        }
        [[nodiscard]] std::uint32_t target_slot(std::uint32_t target) const {
            const std::uint64_t key =
                core.walk_.apart != 0u && core.generated_written(target) ? (core.walk_.apart | target) : target;
            TextureHandle picture;
            (void)core.renderer_.target_picture(key, picture);
            return core.renderer_.texture_slot(picture);
        }
        // A sampler depends on its texture (levels, generated levels, a replacement's shift). The frame's part of its
        // bias is the programs'.
        [[nodiscard]] std::uint32_t sampler_slot(const NebulaFrameTexture& t, const TextureHandle& handle) {
            TextureSampler mode;
            mode.wrap_s = static_cast<TexWrap>(t.wrap_s);
            mode.wrap_t = static_cast<TexWrap>(t.wrap_t);
            mode.min_linear = t.min_linear != 0u;
            mode.mag_linear = t.mag_linear != 0u;
            mode.mip = t.mip_filter;
            mode.anisotropy = t.anisotropy;
            mode.lod_bias = game_lod_bias(t.lod_bias, native_look, levels_are_the_picture(handle, sky_only, traced));
            mode.min_lod = t.min_lod;
            mode.max_lod = t.max_lod;
            // Original keeps to the game's first level; Enhanced and Ray Traced read the cook's levels too.
            take_made_levels(mode, handle.generated_mips, native_look);
            const std::uint32_t slot = core.renderer_.sampler_slot(
                make_sampler_key(mode, handle.mip_levels, handle.lod_shift, handle.lod_arbitrary, handle.authored_levels));
            const auto bias = sampler_frame_bias(mode, handle.lod_arbitrary, handle.authored_levels);
            return slot | static_cast<std::uint32_t>(bias) << gpu::kTableBiasShift;
        }
        [[nodiscard]] std::uint64_t completed() const noexcept { return core.renderer_.completed_fence_value(); }
        [[nodiscard]] std::uint64_t submitted() const noexcept { return core.renderer_.submitted_fence_value(); }
        core::TextureLists::Chunk make(std::uint32_t pairs) {
            core::TextureLists::Chunk chunk;
            chunk.pairs = pairs;
            const std::uint32_t made = pairs + core::TextureLists::kReadBehind;
            if (!core.renderer_.make_texture_list_chunk(made, chunk.mapped, chunk.address)) {
                chunk.mapped = nullptr;
            } else if (::galaxy::launch_args().gpu_validation != 0u) {
                // No slot at all wherever no list is written: the validation layer names a program that reads there.
                std::memset(chunk.mapped, 0x5A, std::size_t{made} * 8u);
            }
            return chunk;
        }
    };
    Host host{*this, native_look, traced, table.sky_only()};
    // The list lives as long as the table (core::TextureLists), written again only when a pair changed; a target is read
    // through the target slots of this state (FRAME-MODEL 2.10).
    if (!core::walk_list(table, host, texture_lists_, target_slots_, walk_handles_, walk_pairs_, targets)) {
        throw std::runtime_error("[textures] the texture lists could not be made");
    }
    lists = table.lists;
    first = table.list_first;
}

#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
// A device without descriptor indexing: each draw binds its table, as many maps as a bound table holds on this device
// (renderer_.table_slots(); program.hlsli NEBULA_BOUND_TABLES). A longer list draws with its first maps.
void RenderCore::walk_bound_tables(std::uint32_t id, gpu::Table& textures, gpu::Table& samplers, std::uint32_t& map_bias) {
    core::TextureTable& table = registries_.table(id);
    table.last_frame = walk_.now->serial;
    table.retired = false;
    // The list cut to the bound table's compile-time size; told once per list.
    const std::uint32_t listed = table.count;
    const std::uint32_t count = std::min(listed, renderer_.table_slots());
    if (count < listed && !table.clamp_logged) {
        table.clamp_logged = true;
        std::fprintf(stderr, "[textures] a list of %u maps: this device's bound tables hold %u, the first are drawn\n",
                     listed, count);
    }
    const NebulaFrameTexture none{};
    const auto entry_of = [&](std::uint32_t i) -> const NebulaFrameTexture& {
        return table.count == 0u ? none : table.list[std::min(i, table.count - 1u)];
    };
    const bool traced = rt::rt_wanted();
    const bool native_look = enhanced_lighting_ || traced;
    const bool sky_only = table.sky_only();
    const core::BoundNow now{pictures_revision(),
                             sampler_generation_in(renderer_.sampler_generation(), native_look, traced) << 1u | (sky_only ? 1u : 0u),
                             walk_.serial, pictures_moved_ + generated_notes_, texture_store_.views_changed()};
    const core::BoundNeed need = core::bound_need(table, table.textures.ptr != 0u, table.samplers.ptr != 0u, now);
    // The tracer reads each map of the list by its slot in the array of every texture and its sampler's frame bias
    // (rt_glue.cpp: table.list_pairs), so the list is walked too, as where the draws read that array.
    if (rt::rt_wanted()) {
        gpu::Address lists = 0u;
        std::uint32_t list_first = 0u, list_targets = 0u;
        walk_tables(id, lists, list_first, list_targets);
    }
    if (need.any()) {
        walk_handles_.assign(count, TextureHandle{});
        std::vector<TextureHandle>& handles = walk_handles_;
        bool has_target = false;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t texture = entry_of(i).texture;
            if (texture == 0u) {
                continue;
            }
            if (TextureStore::is_target(texture)) {
                has_target = true;
                const std::uint64_t key = walk_.apart != 0u && generated_written(texture) ? (walk_.apart | texture) : texture;
                (void)renderer_.target_picture(key, handles[i]);
            } else {
                handles[i] = texture_store_.handle(drawn_picture(texture));
            }
        }
        if (need.textures || has_target) {
            // A target's picture changes from frame to frame: its table lives for this frame.
            table.textures = has_target ? renderer_.texture_table_for(handles.data(), count, texture_store_)
                                        : renderer_.persistent_texture_table(handles.data(), count, texture_store_, table.textures);
            core::note_bound_textures(table, has_target, now);
        }
        // A sampler depends on its texture as well (levels, generated levels, a replacement's shift), so new textures
        // take new samplers: a painted replacement kept its original's single level before (N-1032).
        if (need.textures || need.samplers || has_target) {
            std::vector<SamplerKey>& keys = walk_keys_;
            keys.assign(count, SamplerKey{});
            table.map_bias = 0u;
            for (std::uint32_t i = 0; i < count; ++i) {
                const NebulaFrameTexture& t = entry_of(i);
                const TextureHandle& handle = handles[i];
                TextureSampler mode;
                mode.wrap_s = static_cast<TexWrap>(t.wrap_s);
                mode.wrap_t = static_cast<TexWrap>(t.wrap_t);
                mode.min_linear = t.min_linear != 0u;
                mode.mag_linear = t.mag_linear != 0u;
                mode.mip = t.mip_filter;
                mode.anisotropy = t.anisotropy;
                mode.lod_bias = game_lod_bias(t.lod_bias, native_look, levels_are_the_picture(handle, sky_only, traced));
                mode.min_lod = t.min_lod;
                mode.max_lod = t.max_lod;
                // Original keeps to the game's first level; Enhanced and Ray Traced read the cook's levels too.
                take_made_levels(mode, handle.generated_mips, native_look);
                keys[i] = make_sampler_key(mode, handle.mip_levels, handle.lod_shift, handle.lod_arbitrary,
                                           handle.authored_levels);
                table.map_bias |= static_cast<std::uint32_t>(
                    sampler_frame_bias(mode, handle.lod_arbitrary, handle.authored_levels)) << (2u * i);
            }
            table.samplers = renderer_.sampler_table_for(keys.data(), count);
            core::note_bound_samplers(table, now);
        }
    } else if (table.bound.touched_walk != walk_.serial) {
        // The table stands as it was built: its textures are named again all the same (the budget evicts the unnamed ones). Once
        // a walk is enough (the store counts frames), and this runs for every draw that binds the table.
        table.bound.touched_walk = walk_.serial;
        for (std::uint32_t i = 0; i < count; ++i) {
            texture_store_.touch(drawn_picture(entry_of(i).texture));
        }
    }
    textures = table.textures;
    samplers = table.samplers;
    map_bias = table.map_bias;
}
#endif

// The places the reflection's occlusion reads of block `b` (ao_objects_), in walk_ao_rows_ as rows of six a draw matrix
// like the walk's: the camera at t times the joint at t for each rigid draw matrix of a calc-mode-0 block under a camera;
// false for any other block, whose items give no object (the compose pass makes the rows the draws read, R5.8).
bool RenderCore::ao_places(std::uint32_t b) {
    const core::ListData& now = *walk_.now;
    const NebulaFrameBlock& block = now.list->blocks[b];
    if (block.calc_mode != 0u || block.camera == NEBULA_NONE32 || (block.flags & NEBULA_BLOCK_AT_CAMERA) != 0u) {
        return false;
    }
    const core::ModelTables* model = block.model != 0u ? &registries_.model(block.model).tables : nullptr;
    if (model != nullptr && (model->has_weighted || model->has_billboard)) {
        return false;
    }
    const std::uint32_t matrices = model != nullptr ? model->draw_matrix_count : block.joint_count;
    walk_ao_rows_.assign(std::size_t{matrices} * kRowsPerMatrix * 4u, 0.0f);
    const bool moving = walk_.between && now.motion_ready && walk_.before != nullptr && now.motion_first[b] != NEBULA_NONE32;
    const Affine34& view = walk_cameras_[block.camera];
    for (std::uint32_t d = 0; d < matrices; ++d) {
        const std::uint32_t joint = model != nullptr ? model->draw_matrices[d].index : d;
        if (joint >= block.joint_count) {
            continue;
        }
        Affine34 at{};
        std::memcpy(at.data(), block.joints + 3u * joint, sizeof(float) * 12u);
        const std::uint32_t motion = moving ? now.joint_motion[now.motion_first[b] + joint] : NEBULA_NONE32;
        if (motion != NEBULA_NONE32) {
            at = affine_motion_at(now.motions[motion], walk_.time.t);
        }
        const Affine34 place = affine_multiply(view, at);
        std::memcpy(walk_ao_rows_.data() + std::size_t{d} * kRowsPerMatrix * 4u, place.data(), sizeof(float) * 12u);
    }
    return true;
}

// The bound item_culled tests, or null where the item is drawn whatever its place: no mesh of its own, a layer or state
// that is never culled, more than one matrix, an orthographic view or a site mesh, no bound the compose pass made.
const std::array<float, 4>* RenderCore::cull_bound(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                                                   const core::GpuMesh* mesh) const noexcept {
    if (mesh == nullptr || (item.flags & NEBULA_ITEM_NO_CULL) != 0u || pass.layer != NEBULA_LAYER_SCENE || !state_color_write(state) ||
        state_stencil(state)) {
        return nullptr;
    }
    if ((item.flags & NEBULA_ITEM_ONE_MATRIX) == 0u && mesh->single_matrix == NEBULA_MODEL_NONE) {
        return nullptr;
    }
    const NebulaFrameView& frame_view = walk_.now->list->views[item.view];
    if (frame_view.orthographic != 0u || mesh->site_stride != 0u) {
        return nullptr;
    }
    // The item's bound over both steps (R5.7) through the picture's camera: the rows are the compose pass's, none the CPU's
    // to read. An item of no bound is drawn.
    if (!walk_.compose_gpu || walk_.now->gpu_block[item.block] == 0u) {
        return nullptr;
    }
    const std::array<float, 4>& bound = walk_.now->item_bound[static_cast<std::size_t>(&item - walk_.now->list->items)];
    return bound[3] < 0.0f ? nullptr : &bound;
}

bool RenderCore::item_culled(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                             const core::GpuMesh* mesh) noexcept {
    const std::array<float, 4>* found = cull_bound(item, pass, state, mesh);
    if (found == nullptr) {
        return false;
    }
    const std::array<float, 4>& bound = *found;
    const std::uint32_t camera = walk_.now->list->blocks[item.block].camera;
    const float* view = walk_cameras_[camera].data();
    float centre[3];
    for (unsigned r = 0; r < 3u; ++r) {
        centre[r] = view[r * 4u + 3u] + view[r * 4u] * bound[0] + view[r * 4u + 1u] * bound[1] + view[r * 4u + 2u] * bound[2];
    }
    const float radius = bound[3] * walk_camera_stretch_[camera];
    if (!std::isfinite(radius) || !std::isfinite(centre[0] + centre[1] + centre[2])) {
        return false;
    }
    // The view's side planes (prepare_walk).
    const float* planes = walk_view_planes_[item.view].data();
    const auto outside = [&](const float* plane) {
        return plane[0] * centre[0] + plane[1] * centre[1] + plane[2] * centre[2] < -radius * plane[3];
    };
    return outside(planes) || outside(planes + 4) || outside(planes + 8) || outside(planes + 12);
}

// G10.15: far scenery by the span of its bound on the picture shown (the bound item_culled tests, from its nearest point)
// against the eased level's thresholds (eased_detail_share: none under the level's pixels, all from twice them, a fade
// between): all of it at level 0, all but the smallest at the last. One the walk cannot size (no bound, an orthographic
// view, the eye inside its bound) is drawn at every level.
unsigned RenderCore::far_fade(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                              const core::GpuMesh* mesh, const WalkView& view) const noexcept {
    // A solid the game fades: its own share, whatever the detail level.
    if ((item.flags & NEBULA_ITEM_FADE) != 0u) {
        return core::game_fade(item.flags);
    }
    if (!(detail_eased_ > 0.0f)) {
        return kFadeSteps;
    }
    // The near share the game still gives it (its actor crossed its far clip distance in the last few steps): the far
    // share fades in from drawn whole over those steps, never in one picture.
    const unsigned near_steps = (item.flags >> NEBULA_ITEM_FAR_NEAR_SHIFT) & 0xFu;
    const float near_share =
        near_steps >= NEBULA_ITEM_FAR_NEAR_STEPS ? 1.0f : static_cast<float>(near_steps) / NEBULA_ITEM_FAR_NEAR_STEPS;
    const float share = eased_detail_share(kDetailFarPixels, far_span(item, pass, state, mesh, view), detail_eased_);
    const unsigned steps = detail_fade(share + near_share * (1.0f - share));
    return kFarFadesCut ? cut_fade(steps) : steps;
}

float RenderCore::far_span(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                           const core::GpuMesh* mesh, const WalkView& view) const noexcept {
    constexpr float kUnsized = std::numeric_limits<float>::infinity();
    const std::array<float, 4>* bound = view.pixel_scale > 0.0f ? cull_bound(item, pass, state, mesh) : nullptr;
    if (bound == nullptr) {
        return kUnsized;
    }
    const std::uint32_t camera = walk_.now->list->blocks[item.block].camera;
    const float* rows = walk_cameras_[camera].data();
    const float depth = -(rows[11] + rows[8] * (*bound)[0] + rows[9] * (*bound)[1] + rows[10] * (*bound)[2]);
    const float radius = (*bound)[3] * walk_camera_stretch_[camera];
    const float nearest = depth - radius;
    if (!(nearest > 0.0f) || !std::isfinite(nearest) || !std::isfinite(radius)) {
        return kUnsized;
    }
    return 2.0f * radius * view.pixel_scale / nearest;
}

// The pipeline a fading draw takes: the game's with its stencil a test of the stipple's steps (core::stencil_state). It is
// registered once and made as any pipeline is (Pipelines::get: null until made).
gpu::Pipeline* RenderCore::fade_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant, std::uint8_t aux,
                                         bool parked) {
    auto [it, added] = fade_ids_.try_emplace(id << 1u | (parked ? 1u : 0u), NEBULA_NONE32);
    if (added) {
        NebulaPipelineDesc desc = entry.desc;
        desc.state = (desc.state & ~core::kStateRendererBits) | (parked ? core::kStateFadeParked : core::kStateFadeBelow);
        it->second = registries_.pipeline_register(desc, entry.inputs.data());
    }
    if (it->second >= registries_.pipeline_count()) {
        return nullptr;  // registered this list: the next takes it
    }
    return pipelines_.get(it->second, registries_.pipeline(it->second), variant, aux, true);
}

void RenderCore::ask_fade_forms(std::uint32_t id, const core::PipelineEntry& entry, bool parked) {
    const std::uint8_t want = parked ? 3u : 1u;
    if (id < fade_asked_.size() && (fade_asked_[id] & want) == want) {
        return;
    }
    if (id >= fade_asked_.size()) {
        fade_asked_.resize(std::size_t{id} + 1u, 0u);
    }
    for (unsigned form = 0; form < (parked ? 2u : 1u); ++form) {
        auto [it, added] = fade_ids_.try_emplace(id << 1u | form, NEBULA_NONE32);
        if (added) {
            NebulaPipelineDesc desc = entry.desc;
            desc.state = (desc.state & ~core::kStateRendererBits) | (form != 0u ? core::kStateFadeParked : core::kStateFadeBelow);
            it->second = registries_.pipeline_register(desc, entry.inputs.data());
        }
    }
    for (unsigned form = 0; form < kPatternForms; ++form) {
        (void)pattern_id(form);
    }
    fade_asked_[id] |= want;
}

// The pattern's own pipelines: 0 to 3 the writes of a step bit each, 4 the erase, 5 the erase beside the parked mark.
std::uint32_t RenderCore::pattern_id(unsigned form) {
    std::uint32_t& id = pattern_ids_[form];
    if (id == NEBULA_NONE32) {
        NebulaPipelineDesc desc{};
        desc.vertex = NEBULA_PROGRAM_SITE | static_cast<std::uint64_t>(NEBULA_SHADER_FADE_PATTERN) << 1u;
        desc.pixel = desc.vertex;
        desc.state = form < 4u    ? core::kStatePatternWrite | form << core::kStatePatternShift
                     : form == 4u ? core::kStatePatternErase
                                  : core::kStatePatternEraseParked;
        id = registries_.pipeline_register(desc, nullptr);
    }
    return id;
}

// The pattern's pipelines in the pass form `aux`, each one not made yet asked of the workers; false until all are made.
bool RenderCore::pattern_made(std::uint8_t aux, std::array<gpu::Pipeline*, kPatternForms>& made) {
    bool all = true;
    for (unsigned form = 0; form < kPatternForms; ++form) {
        const std::uint32_t id = pattern_id(form);
        // One registered this list: the next takes it.
        made[form] = id < registries_.pipeline_count() ? pipelines_.get(id, registries_.pipeline(id), renderer_.scene_variant(), aux, true) : nullptr;
        all = all && made[form] != nullptr;
    }
    return all;
}

// The pattern's four writes (one bit of the steps each: the pixels whose step has it) and its erase (the steps set to 0 again,
// every pixel), each a triangle over the whole target that writes only the stencil's high bits. All its pipelines are made
// before any is drawn, so steps written are always erased again: outside a pass's fading draws the high bits are 0.
template <class Draws>
bool RenderCore::fade_pattern(Draws& encoder, bool erase, bool parked, std::uint8_t aux) {
    std::array<gpu::Pipeline*, kPatternForms> made{};
    if (!pattern_made(aux, made)) {
        return false;
    }
    const FrameMap& map = renderer_.frame_map();
    const gpu::ViewportRect whole{0.0f, 0.0f, static_cast<float>(map.width), static_cast<float>(map.height), 0.0f, 1.0f};
    const unsigned first = erase ? (parked ? 5u : 4u) : 0u, last = erase ? first + 1u : core::pattern_writes(parked);
    for (unsigned b = first; b < last; ++b) {
        if (count_draws_) [[unlikely]] {
            ++draw_counts_.fade_patterns;
        }
        encoder.set_draw_aux(aux_bound(aux));
        encoder.set_pipeline(made[b]);
        encoder.set_stencil_reference(erase ? 0u : core::kPatternReference);
        gpu::DrawRoot root;
        // The bit, and the frame's shift of the blue-noise tile (core::fade_shift): every write of a pass the same.
        root.flags = erase ? 1u << 10u : core::pattern_step_bit(b, parked) << 8u | core::fade_shift(frame_index_) << 12u;
        encoder.set_root(root);
        encoder.set_scissor(gpu::rect(0, 0, static_cast<std::int32_t>(map.width), static_cast<std::int32_t>(map.height)));
        encoder.set_viewport(whole);
        const gpu::StreamView zero{renderer_.zero_stream(16u), 16u, 0u};
        encoder.set_stream(gpu::kStreamPosition, zero);
        encoder.set_stream(gpu::kStreamZero, zero);
        encoder.draw(3u, 1u, 0u);
    }
    return true;
}

// G2.8: the pair's ends for item_culled_pair, once a recording walk: each camera at t = 0 (its path's start) and t = 1 (the
// list's own), the larger stretch of the two, and its turn and eye move where camera_at turns it; each view whose side
// planes hold over the pair (its projection the same at both ends, not placed by a pointer).
void RenderCore::prepare_pair_cull() {
    const core::ListData& now = *walk_.now;
    const NebulaFrameList& list = *now.list;
    const bool moving = walk_.between && now.motion_ready;
    pair_cameras_.resize(list.camera_count);
    for (std::uint32_t c = 0; c < list.camera_count; ++c) {
        PairCamera& pair = pair_cameras_[c];
        pair.ends[1] = affine_of(list.cameras[c].view);
        pair.ends[0] = pair.ends[1];
        pair.turn = 0.0f;
        pair.moved = 0.0f;
        if (moving) {
            const CameraMotion& motion = now.camera_motion[c];
            pair.ends[0] = camera_at(motion, 0.0f);
            if (motion.known && !motion.cut && motion.rigid) {
                pair.turn = motion.turn_degrees * (3.14159265358979f / 180.0f);
                pair.moved = motion.moved;
            }
        }
        pair.stretch = std::max(core::view_stretch(pair.ends[0]), core::view_stretch(pair.ends[1]));
    }
    pair_view_fixed_.assign(list.view_count, 0u);
    for (std::uint32_t v = 0; v < list.view_count; ++v) {
        const NebulaFrameView& view = list.views[v];
        const std::uint32_t pair = now.view_before.empty() ? NEBULA_NONE32 : now.view_before[v];
        const NebulaFrameView* other = walk_.between && pair != NEBULA_NONE32 ? &walk_.before->list->views[pair] : nullptr;
        const bool lerped = other != nullptr && other->orthographic == view.orthographic && !now.cut;
        pair_view_fixed_[v] = walk_view_placed_[v] == 0u &&
                              (!lerped || std::memcmp(other->projection, view.projection, sizeof(view.projection)) == 0)
                                  ? 1u
                                  : 0u;
    }
}

// G2.8: item_culled for a recorded pass: culled only where every picture of the pair would cull it (core::culled_over_pair).
bool RenderCore::item_culled_pair(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                                  const core::GpuMesh* mesh) const noexcept {
    const std::array<float, 4>* bound = cull_bound(item, pass, state, mesh);
    if (bound == nullptr || pair_view_fixed_[item.view] == 0u) {
        return false;
    }
    const PairCamera& pair = pair_cameras_[walk_.now->list->blocks[item.block].camera];
    float centre[2][3];
    float farthest = 0.0f;
    for (unsigned e = 0; e < 2u; ++e) {
        const float* view = pair.ends[e].data();
        for (unsigned r = 0; r < 3u; ++r) {
            centre[e][r] = view[r * 4u + 3u] + view[r * 4u] * (*bound)[0] + view[r * 4u + 1u] * (*bound)[1] + view[r * 4u + 2u] * (*bound)[2];
        }
        farthest = std::max(farthest, std::sqrt(centre[e][0] * centre[e][0] + centre[e][1] * centre[e][1] + centre[e][2] * centre[e][2]));
    }
    return core::culled_over_pair(walk_view_planes_[item.view].data(), centre[0], centre[1], (*bound)[3] * pair.stretch,
                                  core::path_stray(pair.turn, pair.moved, farthest));
}

// G2.8: one material at every t of the pair: one entry or one still registered slot (same_material), or rows the same to the
// byte where neither entry's rows follow t (none blended from the list before, no billboard or fog turned by the camera).
bool RenderCore::walk_same_material_always(std::uint32_t a, std::uint32_t b) {
    const NebulaFrameList& list = *walk_.now->list;
    if (same_material(list, a, b)) {
        return true;
    }
    const auto still = [&](std::uint32_t index) {
        const NebulaFrameConstants& constants = list.constants[index];
        return material_pair(index) == nullptr && (!material_block(constants) || constants.camera == NEBULA_NONE32);
    };
    return still(a) && still(b) && walk_same_material(a, b);
}

// G2.8: the state a record holds for: the pair it was made for, the frame map its views were placed in, and every switch of
// the walk and the renderer that changes what a draw binds.
core::ReplayKey RenderCore::replay_key() {
    core::ReplayKey key;
    key.list = walk_.now->serial;
    key.before = walk_.before != nullptr ? walk_.before->serial : 0u;
    const FrameMap& map = renderer_.frame_map();
    key.width = map.width;
    key.height = map.height;
    key.sx = map.sx;
    key.sy = map.sy;
    key.variant = renderer_.scene_variant();
    key.settings = pipelines_settings_;
    key.flags = (motion_scene_ ? 1u : 0u) | (renderer_.motion_pass_only() ? 2u : 0u) | (renderer_.layer_window() ? 4u : 0u) |
                (collect_ao_objects_ ? 8u : 0u) | (temporal_scene_ ? 16u : 0u) | (curved_refine_ ? 64u : 0u) |
                (walk_.compose_gpu ? 128u : 0u);
#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
    key.flags |= renderer_.bindless() ? 32u : 0u;
#endif
    key.detail = detail_eased_;
    key.flags |= rt_sky_walk_ ? 256u : 0u;
    key.flags |= rt_early_drawn_ ? 512u : 0u;
    key.flags |= renderer_.temporal_targets_shared() ? 1024u : 0u;
    key.rt = rt_replay_state() << 1u | (traced_picture_ ? 1u : 0u);
    return key;
}

// G2.8: a recorded pass drawn at this picture: its tables, views, materials, ring and rows as this picture has them, written
// into its ops, then handed to the encoder as a recorded pass is (submit_recorded).
void RenderCore::replay_pass(core::PassReplay& replay, const NebulaFramePass& pass, unsigned workers) {
    replay_tables_.resize(replay.tables.size());
    for (std::size_t s = 0; s < replay.tables.size(); ++s) {
        core::ReplayTable& table = replay_tables_[s];
#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
        if (!renderer_.bindless()) {
            walk_bound_tables(replay.tables[s], table.textures, table.samplers, table.maps);
            continue;
        }
#endif
        gpu::Address lists = 0u;
        walk_tables(replay.tables[s], lists, table.table, table.maps);
        table.arrays = renderer_.draw_texture_arrays(lists);
    }
    struct Resolve {
        RenderCore& core;
        const NebulaFramePass& pass;
        gpu::Address view(std::uint32_t index) { return core.walk_view(index, pass).address; }
        void material(std::uint32_t index, std::uint64_t& vertex, std::uint64_t& pixel) {
            const core::StaticSlot& slot = core.walk_material(index);
            vertex = slot.vertex_rows;
            pixel = slot.pixel_rows;
        }
        gpu::Address ring_vertices() const noexcept { return core.walk_.ring_vertices; }
        gpu::Address ring_before(std::uint32_t item, gpu::Address own) const noexcept { return core.ring_item_before(item, own); }
        gpu::Address ring_indices() const noexcept { return core.walk_.ring_indices; }
        gpu::Address shape_positions(std::uint32_t item) const { return core.shape_positions(item); }
        gpu::Address shape_before(std::uint32_t item) const { return core.shape_before(item); }
        gpu::Address zero(std::uint32_t bytes) { return core.renderer_.zero_stream(bytes); }
        const core::ReplayTable& table(std::uint32_t slot) const noexcept { return core.replay_tables_[slot]; }
    };
    Resolve resolve{*this, pass};
    core::patch_replay(replay, walk_.rows_address, walk_.instances, resolve);
    for (const std::uint32_t state : replay.states) {
        renderer_.note_scene_draw(state);
    }
    for (const core::PassReplay::Occluder& occluder : replay.occluders) {
        if (ao_places(occluder.block)) {
            const float* places = walk_ao_rows_.data();
            ao_objects_.add(occluder.block, registries_.object_slots(registries_.mesh(occluder.mesh)),
                            [places](std::uint32_t row, unsigned col) { return places[row * 4u + col]; });
        }
    }
    stat_items_culled_ += replay.culled;
    ++stat_replayed_passes_;
    submit_recorded(replay.ops, workers);
}

namespace {

// The walker's draws as the renderer takes them at once: the encoder, and the renderer's own draw targets and texture arrays.
class DirectDraws {
public:
    static constexpr bool kReplay = false;
    DirectDraws(gpu::Encoder& encoder, Renderer& renderer) noexcept : encoder_(encoder), renderer_(renderer) {}
    [[nodiscard]] gpu::Encoder& raw() noexcept { return encoder_; }
    void set_rows(gpu::Address rows, gpu::Address instances) noexcept { encoder_.set_rows(rows, instances); }
    void set_draw_aux(unsigned aux) { renderer_.set_draw_aux(aux); }
    void bind_textures(gpu::Address lists) { renderer_.bind_draw_textures(lists); }
#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
    void set_tables(gpu::Table textures, gpu::Table samplers) noexcept {
        renderer_.bind_draw_tables(textures, samplers);
        encoder_.set_tables(textures, samplers);
    }
#endif
    void set_pipeline(gpu::Pipeline* pipeline) noexcept { encoder_.set_pipeline(pipeline); }
    void set_stencil_reference(std::uint32_t reference) noexcept { encoder_.set_stencil_reference(reference); }
    void set_view(gpu::Address view) noexcept { encoder_.set_view(view); }
    void set_material(gpu::Address vertex_rows, gpu::Address pixel_rows) noexcept { encoder_.set_material(vertex_rows, pixel_rows); }
    void set_root(const gpu::DrawRoot& root) noexcept { encoder_.set_root(root); }
    void set_scissor(const gpu::Rect& rect) noexcept { encoder_.set_scissor(rect); }
    void set_viewport(const gpu::ViewportRect& rect) noexcept { encoder_.set_viewport(rect); }
    void set_stream(unsigned slot, const gpu::StreamView& view) noexcept { encoder_.set_stream(slot, view); }
    void set_indices(gpu::Address address, std::uint32_t bytes, std::uint32_t index_bytes) noexcept {
        encoder_.set_indices(address, bytes, index_bytes);
    }
    void draw_indexed(std::uint32_t count, std::uint32_t instances, std::uint32_t first, std::int32_t base_vertex) noexcept {
        encoder_.draw_indexed(count, instances, first, base_vertex);
    }
    void draw(std::uint32_t count, std::uint32_t instances, std::uint32_t first) noexcept { encoder_.draw(count, instances, first); }

private:
    gpu::Encoder& encoder_;
    Renderer& renderer_;
};

// The same calls recorded (draw_record.h) for a pass replayed in chunks. What the renderer's own state answers is asked now.
class RecordedDraws {
public:
    static constexpr bool kReplay = false;
    RecordedDraws(gpu::DrawRecorder& recorder, Renderer& renderer) noexcept : recorder_(recorder), renderer_(renderer) {}
    void set_rows(gpu::Address rows, gpu::Address instances) noexcept { recorder_.set_rows(rows, instances); }
    void set_draw_aux(unsigned aux) { recorder_.set_draw_aux(aux); }
    void bind_textures(gpu::Address lists) { recorder_.set_texture_arrays(renderer_.draw_texture_arrays(lists)); }
#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
    void set_tables(gpu::Table textures, gpu::Table samplers) { recorder_.set_tables(textures, samplers); }
#endif
    void set_pipeline(gpu::Pipeline* pipeline) { recorder_.set_pipeline(pipeline); }
    void set_stencil_reference(std::uint32_t reference) { recorder_.set_stencil_reference(reference); }
    void set_view(gpu::Address view) { recorder_.set_view(view); }
    void set_material(gpu::Address vertex_rows, gpu::Address pixel_rows) { recorder_.set_material(vertex_rows, pixel_rows); }
    void set_root(const gpu::DrawRoot& root) { recorder_.set_root(root); }
    void set_scissor(const gpu::Rect& rect) { recorder_.set_scissor(rect); }
    void set_viewport(const gpu::ViewportRect& rect) { recorder_.set_viewport(rect); }
    void set_stream(unsigned slot, const gpu::StreamView& view) { recorder_.set_stream(slot, view); }
    void set_indices(gpu::Address address, std::uint32_t bytes, std::uint32_t index_bytes) {
        recorder_.set_indices(address, bytes, index_bytes);
    }
    void draw_indexed(std::uint32_t count, std::uint32_t instances, std::uint32_t first, std::int32_t base_vertex) {
        recorder_.draw_indexed(count, instances, first, base_vertex);
    }
    void draw(std::uint32_t count, std::uint32_t instances, std::uint32_t first) { recorder_.draw(count, instances, first); }

private:
    gpu::DrawRecorder& recorder_;
    Renderer& renderer_;
};

// G2.8: the calls recorded for the list's later pictures (core/pass_replay.h): RecordedDraws' ops, with which op holds which of
// the picture's addresses, the tables named, the states drawn, the occlusion objects added, the items left out, and whether a
// draw a later picture would make was missing (no pipeline yet, a mesh not yet sent): such a record is not replayed.
class ReplayDraws {
public:
    static constexpr bool kReplay = true;
    ReplayDraws(core::PassReplay& replay, Renderer& renderer, std::unordered_map<std::uint32_t, std::uint32_t>& table_slots) noexcept
        : replay_(replay), recorder_(replay.ops), renderer_(renderer), table_slots_(table_slots) {}
    void set_rows(gpu::Address rows, gpu::Address instances) noexcept { recorder_.set_rows(rows, instances); }
    void set_draw_aux(unsigned aux) { recorder_.set_draw_aux(aux); }
    void bind_textures(gpu::Address lists) { recorder_.set_texture_arrays(renderer_.draw_texture_arrays(lists)); }
#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
    void set_tables(gpu::Table textures, gpu::Table samplers) { recorder_.set_tables(textures, samplers); }
#endif
    void set_pipeline(gpu::Pipeline* pipeline) { recorder_.set_pipeline(pipeline); }
    void set_stencil_reference(std::uint32_t reference) { recorder_.set_stencil_reference(reference); }
    void set_view(gpu::Address view) { recorder_.set_view(view); }
    void set_material(gpu::Address vertex_rows, gpu::Address pixel_rows) { recorder_.set_material(vertex_rows, pixel_rows); }
    void set_root(const gpu::DrawRoot& root) { recorder_.set_root(root); }
    void set_scissor(const gpu::Rect& rect) { recorder_.set_scissor(rect); }
    void set_viewport(const gpu::ViewportRect& rect) { recorder_.set_viewport(rect); }
    // A stream of zeros reads the renderer's zero buffer, which a later picture may find made again larger: each is a fix.
    void set_stream(unsigned slot, const gpu::StreamView& view) {
        recorder_.set_stream(slot, view);
        if (view.address != 0u && view.address == renderer_.zero_stream(0u)) {
            fix(core::ReplayFixKind::Zero, view.bytes);
        }
    }
    void set_indices(gpu::Address address, std::uint32_t bytes, std::uint32_t index_bytes) {
        recorder_.set_indices(address, bytes, index_bytes);
    }
    void draw_indexed(std::uint32_t count, std::uint32_t instances, std::uint32_t first, std::int32_t base_vertex) {
        recorder_.draw_indexed(count, instances, first, base_vertex);
    }
    void draw(std::uint32_t count, std::uint32_t instances, std::uint32_t first) { recorder_.draw(count, instances, first); }
    // The op just recorded holds a picture's address of this kind.
    void fix(core::ReplayFixKind kind, std::uint32_t index, std::uint32_t extra = 0u) {
        replay_.fixes.push_back(core::ReplayFix{static_cast<std::uint32_t>(recorder_.ops().size() - 1u), kind, index, extra});
    }
    // The op just recorded holds what texture table `table` binds at a picture.
    void fix_table(core::ReplayFixKind kind, std::uint32_t table) {
        const auto [at, added] = table_slots_.try_emplace(table, static_cast<std::uint32_t>(replay_.tables.size()));
        if (added) {
            replay_.tables.push_back(table);
        }
        fix(kind, at->second);
    }
    void state(std::uint32_t state) {
        if (std::find(replay_.states.begin(), replay_.states.end(), state) == replay_.states.end()) {
            replay_.states.push_back(state);
        }
    }
    void occluder(std::uint32_t block, std::uint32_t mesh) { replay_.occluders.push_back({block, mesh}); }
    void culled() noexcept { ++replay_.culled; }
    void lacks() noexcept { complete_ = false; }
    [[nodiscard]] bool complete() const noexcept { return complete_; }

private:
    core::PassReplay& replay_;
    gpu::DrawRecorder& recorder_;
    Renderer& renderer_;
    std::unordered_map<std::uint32_t, std::uint32_t>& table_slots_;
    bool complete_ = true;
};

// A draw pass of at least this many items is recorded in chunks, on a machine with at least kRecordMinCores logical processors.
// A chunk is at least kRecordMinChunkDraws draws, and a recorded pass of fewer than kRecordMinParallelDraws draws is replayed by the render thread.
constexpr std::uint32_t kRecordThreshold = 1500u;
constexpr unsigned kRecordMinCores = 6u;
constexpr std::uint32_t kRecordMinChunkDraws = 64u;
constexpr std::uint32_t kRecordMinParallelDraws = 96u;

}  // namespace

// --diagnostics replay-check: the pass walked again at this picture by the record's rules, its ops not drawn; a replay is
// right when they are the replay's, word for word (the picture's addresses in every op a fix names, the rest as recorded).
void RenderCore::check_replay(const core::PassReplay& replay, const NebulaFramePass& pass, unsigned workers) {
    core::PassReplay& check = replay_check_;
    check.fixes.clear();
    check.tables.clear();
    check.states.clear();
    check.occluders.clear();
    check.culled = 0u;
    replay_table_slots_.clear();
    check.ops.begin(workers != 0u ? std::max(kRecordMinChunkDraws, pass.item_count / (workers * 2u)) : ~0u);
    ReplayDraws draws(check, renderer_, replay_table_slots_);
    walk_draw_items(pass, draws);
    check.ops.finish();
    if (!draws.complete()) {
        return;  // the walk lacks a draw the record has (a pipeline being made again): nothing to compare
    }
    ++replay_checked_;
    const std::vector<gpu::DrawOp>& a = replay.ops.ops();
    const std::vector<gpu::DrawOp>& b = check.ops.ops();
    std::size_t at = 0u;
    const auto same = [](const gpu::DrawOp& x, const gpu::DrawOp& y) {
        return x.kind == y.kind && x.slot == y.slot && std::memcmp(x.w, y.w, sizeof(x.w)) == 0 && std::memcmp(x.a, y.a, sizeof(x.a)) == 0;
    };
    while (at < a.size() && at < b.size() && same(a[at], b[at])) {
        ++at;
    }
    if (at == a.size() && at == b.size() && replay.culled == check.culled) {
        return;
    }
    ++replay_differed_;
    if (replay_differed_ <= 20u) {
        const auto index = static_cast<std::uint32_t>(&pass - walk_.now->list->passes);
        std::fprintf(stderr,
                     "[replay-check] list %llu pass %u: the replay differs from its walk at op %zu of %zu/%zu (kind %d/%d, "
                     "a0 %llx/%llx, w0 %u/%u), culled %u/%u\n",
                     static_cast<unsigned long long>(walk_.now->serial), index, at, a.size(), b.size(),
                     at < a.size() ? static_cast<int>(a[at].kind) : -1, at < b.size() ? static_cast<int>(b[at].kind) : -1,
                     static_cast<unsigned long long>(at < a.size() ? a[at].a[0] : 0u),
                     static_cast<unsigned long long>(at < b.size() ? b[at].a[0] : 0u), at < a.size() ? a[at].w[0] : 0u,
                     at < b.size() ? b[at].w[0] : 0u, replay.culled, check.culled);
    }
}

// 0: the pass is drawn through the encoder as it is walked. Else the threads that replay its recording.
unsigned RenderCore::recording_workers(const NebulaFramePass& pass) const {
    // Asked once: this runs for every draw pass of every walk, and the count asks the OS (it cannot change in a run).
    static const unsigned cores = logical_cores();
    static const std::uint32_t threshold =
        ::galaxy::diagnosing(::galaxy::kDiagnoseRecordAll) ? kRecordMinParallelDraws : kRecordThreshold;
    if (cores < kRecordMinCores || pass.item_count < threshold) {
        return 0u;
    }
    return std::clamp(cores / 2u, 2u, 8u);
}

// The recorded pass, replayed: in chunks on the pool's threads and the render thread, each into a command list or secondary
// command buffer of its own (the renderer runs them in order), or chunk by chunk on the render thread's own list.
void RenderCore::submit_recorded(const gpu::DrawRecorder& record, unsigned workers) {
    const std::vector<gpu::DrawRecorder::Chunk>& chunks = record.chunks();
    const std::vector<gpu::DrawOp>& ops = record.ops();
    if (record.draws() == 0u) {
        return;
    }
    bool parallel = workers > 1u && chunks.size() > 1u && record.draws() >= kRecordMinParallelDraws;
    if (parallel) {
        record_chunk_aux_.clear();
        for (const gpu::DrawRecorder::Chunk& chunk : chunks) {
            record_chunk_aux_.push_back(chunk.aux);
        }
        parallel = renderer_.parallel_record_begin(record_chunk_aux_.data(), static_cast<unsigned>(record_chunk_aux_.size()));
    }
    if (!parallel) {
        for (const gpu::DrawRecorder::Chunk& chunk : chunks) {
            renderer_.replay_draws(chunk.aux, ops.data() + chunk.first, chunk.count);
        }
        return;
    }
    if (record_pool_ == nullptr || record_pool_->extra_threads() + 1u != workers) {
        record_pool_ = std::make_unique<core::RecordPool>(workers - 1u);
    }
    record_pool_->run(static_cast<unsigned>(chunks.size()), [this, &chunks, &ops](unsigned chunk) {
        renderer_.parallel_record_chunk(chunk, ops.data() + chunks[chunk].first, chunks[chunk].count);
    });
    renderer_.parallel_record_end();
}

// --diagnostics gpu-passes: one draw as walk_draw_items issues it ([draw-counts]).
void RenderCore::count_draw(const NebulaFrameItem& item, const core::GpuMesh* mesh, const NebulaFramePass& pass,
                            const void* pipeline, std::uint32_t instances, std::uint32_t ring_indices, bool refined) noexcept {
    DrawCounts& c = draw_counts_;
    ++c.draws;
    c.instances += instances;
    std::uint64_t tris = 0u;
    if ((item.flags & NEBULA_ITEM_INSTANCES) != 0u) {
        tris = static_cast<std::uint64_t>(item.count / 3u) * item.ring_count;
    } else if (mesh == nullptr) {
        tris = ring_indices / 3u;
    } else {
        const std::uint64_t plain = plain_triangles(item, mesh) * instances;
        tris = refined ? static_cast<std::uint64_t>(mesh->refined_index_count / 3u) * instances : plain;
        if (refined) {
            ++c.refined_draws;
            c.refined_extra += tris - std::min(tris, plain);
        }
    }
    c.tris_drawn += tris;
    (pass.layer == NEBULA_LAYER_TARGET ? c.drawn_target : c.drawn_scene) += tris;
    c.pipeline_changes += pipeline != count_last_pipeline_ ? 1u : 0u;
    c.material_changes += item.constants != count_last_material_ ? 1u : 0u;
    c.texture_changes += item.textures != count_last_textures_ ? 1u : 0u;
    count_last_pipeline_ = pipeline;
    count_last_material_ = item.constants;
    count_last_textures_ = item.textures;
}

void RenderCore::walk_draw_pass(const NebulaFramePass& pass) {
    if (count_draws_) [[unlikely]] {
        const NebulaFrameList& list = *walk_.now->list;
        ++draw_counts_.draw_passes;
        draw_counts_.items += pass.item_count;
        for (std::uint32_t i = pass.first_item; i < pass.first_item + pass.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            const bool own_mesh = (item.flags & (NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES)) == 0u;
            const std::uint64_t tris = plain_triangles(item, own_mesh ? &registries_.mesh(item.mesh) : nullptr);
            draw_counts_.tris_asked += tris;
            (pass.layer == NEBULA_LAYER_TARGET ? draw_counts_.asked_target : draw_counts_.asked_scene) += tris;
        }
    }
    // The pass at whose draw the clear layer's colour is drawn over the scene (rt_clear_over) makes its draws at once, in
    // the walk's order with that draw: neither recorded nor replayed.
    const bool clear_over = rt_clear_over_in(pass);
    const unsigned workers = clear_over ? 0u : recording_workers(pass);
    rt_count_overlay_pass(pass, 9u);
    // G2.8: a list's later pictures replay what its first in-between picture recorded of a pass, with their own addresses.
    if (clear_over && replay_walk_ != ReplayWalk::None) {
        if (const auto index = static_cast<std::uint32_t>(&pass - walk_.now->list->passes); index < replays_.size()) {
            replays_[index].held = false;
        }
    } else if (replay_walk_ != ReplayWalk::None) {
        const auto index = static_cast<std::uint32_t>(&pass - walk_.now->list->passes);
        core::PassReplay& replay = replays_[index];
        if (replay_walk_ == ReplayWalk::Replay) {
            if (replay.held && replay.key == replay_key()) {
                rt_count_overlay_pass(pass, 0u);
                replay_pass(replay, pass, workers);
                if (::galaxy::diagnosing(::galaxy::kDiagnoseReplayCheck)) [[unlikely]] {
                    check_replay(replay, pass, workers);
                }
                return;
            }
        } else if (replay_pass_sorted_[index] == 0u) {
            replay.held = false;
            replay.key = replay_key();
            replay.fixes.clear();
            replay.tables.clear();
            replay.states.clear();
            replay.occluders.clear();
            replay.culled = 0u;
            replay_table_slots_.clear();
            replay.ops.begin(workers != 0u ? std::max(kRecordMinChunkDraws, pass.item_count / (workers * 2u)) : ~0u);
            ReplayDraws draws(replay, renderer_, replay_table_slots_);
            rt_count_overlay_pass(pass, 1u);
            walk_draw_items(pass, draws);
            replay.ops.finish();
            replay.held = draws.complete();
            ++stat_recorded_passes_;
            submit_recorded(replay.ops, workers);
            return;
        }
    }
    if (workers == 0u) {
        rt_count_overlay_pass(pass, 2u);
        DirectDraws draws(renderer_.encoder(), renderer_);
        walk_draw_items(pass, draws);
        return;
    }
    rt_count_overlay_pass(pass, 3u);
    // A big pass is resolved here as ever, in order; its encoder calls are recorded and replayed afterwards.
    draw_counts_.recorded_passes += count_draws_ ? 1u : 0u;
    draw_record_.begin(std::max(kRecordMinChunkDraws, pass.item_count / (workers * 2u)));
    RecordedDraws draws(draw_record_, renderer_);
    walk_draw_items(pass, draws);
    draw_record_.finish();
    submit_recorded(draw_record_, workers);
}

template <class Draws>
void RenderCore::walk_draw_items(const NebulaFramePass& pass, Draws& encoder) {
    const NebulaFrameList& list = *walk_.now->list;
    encoder.set_rows(walk_.rows_address, walk_.instances);
    const unsigned target_variant = renderer_.scene_variant();
    const bool scene_layer = pass.layer == NEBULA_LAYER_SCENE;
    // The scene's own picture (not a picture drawn into a texture, not the sky picture): where the clear layer's colour is.
    const bool scene_picture = scene_layer && pass.target == 0u && !rt_sky_walk_;
    const bool layer_window = renderer_.layer_window();
    const bool one_pass = renderer_.motion_pass_only();
    const bool shared = scene_layer && motion_scene_ && renderer_.temporal_targets_shared();
    const bool collect_ao = collect_ao_objects_ && scene_layer;
    bool pattern_live = false;    // G10.15: the stipple's steps stand in the stencil (fade_pattern)
    bool pattern_parked = false;  // ... as half steps, beside the traced fill's parked mark (kStateFadeParked)
    std::uint8_t pattern_aux = 0u;  // the pass form they were written in, the erase's at the walk's end
    // The player's draws: his fading forms are asked for at his first whole draw, so they stand before the camera nears him.
    const bool player_here = scene_picture && rt_zeroes_in(pass);
    // The planner's order of the pass's items (frame_plan.h): the list's, or a sort run's at this picture's camera. The sky
    // picture draws a copy of a scene pass in the target layer (rt_sky_capture): the list's pass is the one it names.
    const auto pass_index = rt_sky_walk_ ? rt_sky_pass_ : static_cast<std::uint32_t>(&pass - list.passes);
    core::ordered_ranges(
        list, pass_index,
        [this](std::uint32_t camera) -> const float* {
            return walk_.between && camera < walk_cameras_.size() ? walk_cameras_[camera].data() : nullptr;
        },
        walk_ranges_, walk_order_);
    // The tracer reads the raster's visibility buffer (vis_scene): the scene picture's motion draws write the word too
    // (aux 5; 6 for the draws that leave the motion), each naming its frame list item (program.hlsli NATIVE_VIS_WORD).
    const bool vis_picture = scene_picture && motion_scene_ && renderer_.vis_scene();
    for (const core::ItemRange& range : walk_ranges_) {
        const std::uint32_t end = range.end;
        for (std::uint32_t i = range.first; i < end;) {
            // The clear layer's first interface (rt_water_vis): its draws alone, whatever else holds them back.
            if (rt_water_vis_walk_ && !rt_water_vis_item(i)) {
                ++i;
                continue;
            }
            // An overlay held back until the clear layer's colour is drawn (rt_holds_overlay); in that walk, it alone.
            // The game's fill: drawn at its place too, by the form that parks the stencil's bit (rt_fill_pipeline).
            const bool fill = scene_picture && !rt_zero_walk_ && rt_fills(i);
            if (scene_picture && (rt_zero_walk_ ? !rt_zeroes_stencil(i)
                                                : rt_holds_overlay(i) != rt_overlay_walk_ && !(fill && !rt_overlay_walk_))) {
                ++i;
                continue;
            }
            // A code-drawn stand-in the traced picture replaces (rt_hides_site), in whichever layer it is drawn.
            if (rt_hides_site(i)) {
                ++i;
                continue;
            }
            // A whole solid the game draws after the tracer's point stands in the depth already (rt_draw_early): there, and there alone.
            if (scene_picture && (rt_early_walk_ ? !rt_early_item(i) : rt_early_drawn_ && rt_early_item(i))) {
                ++i;
                continue;
            }
            const NebulaFrameItem& item = list.items[i];
            if (!core::item_in_picture(item, traced_picture_, console_distance_)) {
                ++i;
                continue;
            }
            const bool ring = (item.flags & NEBULA_ITEM_RING) != 0u;
            const bool instanced = (item.flags & NEBULA_ITEM_INSTANCES) != 0u;
            if (rt_water_vis_walk_ && instanced) {
                ++i;  // its instances are rows, not items: it names none, so its depth would hide what is behind it
                continue;
            }
            const core::GpuMesh* mesh = ring || instanced ? nullptr : &registries_.mesh(item.mesh);
            const core::PipelineEntry& entry = registries_.pipeline(item.pipeline);
            const std::uint32_t state = entry.desc.state;
            if (collect_ao && (item.flags & NEBULA_ITEM_REFLECT_AO) != 0u && mesh != nullptr && ao_places(item.block)) {
                const float* places = walk_ao_rows_.data();
                ao_objects_.add(item.block, registries_.object_slots(*mesh),
                                [places](std::uint32_t row, unsigned col) { return places[row * 4u + col]; });
                if constexpr (Draws::kReplay) {
                    encoder.occluder(item.block, item.mesh);
                }
            }
            // A drop shadow's stencil volume whose shadow the tracer draws (rt_drops) is left out, in the game's volume
            // phase alone: the player's mark where a surface hides him (DrawType_PlayerSilhouette, the phase after) writes
            // the same stencil, and left out with the volumes it took his shape from the fill. A lamp beam's draws are left
            // out where the tracer lights by the beam (rt_light_volumes): its colour draw and the volume's marks with it.
            // Its colour draw clears the marks it reads (IF_SET, ZERO); left out alone, the marks stood in the stencil
            // and every later draw that reads it (the player's silhouette, a fill) took the beam's shape (C5).
            if (scene_layer && state_stencil(state) &&
                (rt_hides_light(item.slot) || (!state_color_write(state) && pass.phase == kPhaseVolumes && rt_hides(item.slot)))) {
                ++i;
                continue;
            }
            // Water or glass whose colour the tracer gave (rt_clear.hlsl) is left out; at the first, that colour is drawn
            // over the scene (the pass is walked with its draws made at once: walk_draw_pass).
            if (scene_picture && !rt_water_vis_walk_ && rt_hides_clear(i)) {
                if (pattern_live && rt_clear_over_in(pass)) {  // what is held is drawn there, with steps of its own
                    pattern_live = !fade_pattern(encoder, true, pattern_parked, pattern_aux);
                }
                rt_clear_over_at(i);
                ++i;
                continue;
            }
            // An overlay the game draws over the clear layer (rt_lays_clear): that layer's colour first.
            if (scene_picture && !rt_water_vis_walk_) {
                rt_count_overlay(i);
            }
            if (scene_picture && !rt_water_vis_walk_ && rt_lays_clear(i)) {
                if (pattern_live && rt_clear_over_in(pass)) {
                    pattern_live = !fade_pattern(encoder, true, pattern_parked, pattern_aux);
                }
                rt_clear_over_at(i);
            }
            // The tracer's sky picture: the sky's items alone (rt_sky_capture).
            if (rt_sky_walk_ && !core::item_draws_sky_picture(item)) {
                ++i;
                continue;
            }
            const WalkView& view = walk_view(item.view, pass);
            // A recorded pass leaves out only what every picture of the pair would (item_culled_pair).
            bool culled = false;
            if constexpr (Draws::kReplay) {
                culled = item_culled_pair(item, pass, state, mesh);
            } else {
                culled = item_culled(item, pass, state, mesh);
            }
            const bool unsent = mesh != nullptr && mesh->positions == 0u;
            if (view.empty || unsent || culled) {
                ++stat_items_culled_;
                if (count_draws_) [[unlikely]] {
                    ++draw_counts_.culled;
                }
                if constexpr (Draws::kReplay) {
                    // A mesh not sent yet may be by a later picture of the list: that picture walks the pass.
                    if (unsent && !view.empty) {
                        encoder.lacks();
                    }
                    encoder.culled();
                }
                ++i;
                continue;
            }
            // With one pass for the scene, a draw that writes no motion stays in the motion draws' pass (aux 4).
            std::uint8_t aux = scene_layer && motion_scene_ ? core::scene_aux(state, layer_window) : 0u;
            if (scene_layer && motion_scene_ && one_pass && aux != 1u) {
                aux = 4u;
            }
            if (shared) {
                aux = static_cast<std::uint8_t>(aux_with_shared(aux));  // the motion and the mask in one pass: none ends between draws
            }
            if (vis_picture) {
                aux = static_cast<std::uint8_t>(aux_with_vis(aux));  // the motion draws write the word, 4's bind it
            }
            if (rt_water_vis_walk_) {
                aux = static_cast<std::uint8_t>(kAuxFirstInterface);  // the word alone, over the first interface's depth
            }
            if (::galaxy::diagnosing(::galaxy::kDiagnoseProgramsDrawn)) [[unlikely]] {
                note_program_drawn(entry.desc.vertex, entry.desc.pixel, registries_.table(item.textures).count);
            }
            // A blended code-drawn surface the tracer shades (a flag, a vine, a normal-mapped object) is drawn as a solid,
            // its visibility word with it; as the game draws it until that form is made.
            gpu::Pipeline* pipeline = nullptr;
            if (vis_picture && !rt_zero_walk_ && !rt_water_vis_walk_ && !fill && rt_solid_site(i)) {
                const std::uint8_t solid_aux = static_cast<std::uint8_t>(aux_with_vis(core::scene_aux(core::rt_solid_state(state), false)));
                pipeline = rt_solid_pipeline(item.pipeline, entry, target_variant, solid_aux);
                aux = pipeline != nullptr ? solid_aux : aux;
            }
            if (pipeline == nullptr) {
                // A fur shell held over the traced picture multiplies it (rt_fur_pipeline): its own blend would lay the
                // game's light over the light the tracer gave the skin.
                const RtFurForm fur = rt_overlay_walk_ && !rt_zero_walk_ && !fill
                                          ? rt_fur_pipeline(item.pipeline, entry, target_variant, aux)
                                          : RtFurForm{};
                if (fur.shell && fur.pipeline == nullptr) {
                    ++i;  // its form is not made yet: the lit skin shows alone
                    continue;
                }
                pipeline = fur.shell      ? fur.pipeline
                           : rt_zero_walk_ ? rt_zero_pipeline(item.pipeline, entry, target_variant, aux)
                           : fill          ? rt_fill_pipeline(item.pipeline, entry, target_variant, aux)
                                           : pipelines_.get(item.pipeline, entry, target_variant, aux, rt_water_vis_walk_);
            }
            if (pipeline == nullptr && aux_vis(aux) && !rt_zero_walk_ && !fill) {
                // Its visibility form not made yet (ray tracing just turned on in play): its motion form, the word left as
                // cleared there (no item: the tracer keeps the frame's own light on those pixels). Without a temporal
                // upscaler the motion forms were never made: the colour alone, which is made for every scene. Neither is
                // asked for: the visibility form is on its way.
                const auto motion_form = static_cast<std::uint8_t>(aux == 5u ? 1u : 4u);
                pipeline = pipelines_.made(item.pipeline, target_variant, motion_form);
                if (pipeline != nullptr) {
                    aux = motion_form;
                } else if (!one_pass && (pipeline = pipelines_.made(item.pipeline, target_variant, 0u)) != nullptr) {
                    aux = 0u;
                }
                if constexpr (Draws::kReplay) {
                    encoder.lacks();  // a later picture of the list may have the visibility form: it walks the pass
                }
            }
            // The fill by one of its parked forms takes the parked bit as its stencil reference. Before its forms are
            // made (its first frames) it is the game's own pipeline, which holds its own reference: Vulkan refuses a
            // reference set for it (VUID-vkCmdDrawIndexed-None-08608, four at each boot's title).
            const bool fill_parked = fill && pipeline != nullptr && pipeline != pipelines_.get(item.pipeline, entry, target_variant, aux);
            if (pipeline == nullptr && fill && rt_overlay_walk_) {
                ++i;  // not parked at its place: drawn there as the game's
                continue;
            }
            if (pipeline == nullptr && rt_water_vis_walk_) {
                ++i;  // no visibility form (a mod's program without one) or not made yet: the tracer finds it by a ray
                continue;
            }
            if (pipeline == nullptr && rt_zero_walk_) {
                rt_zero_lacking_ = true;  // the tracer's own draw, not one the game asked for: no loss; the fill waits
                ++i;
                continue;
            }
            if (pipeline == nullptr) {  // refused, or not made yet (Pipelines::missing): this picture lacks the draw
                galaxy::loss::note(galaxy::loss::Kind::DrawNoPipeline);
                ++stat_draws_no_pipeline_;
                if constexpr (Draws::kReplay) {
                    encoder.lacks();  // made for a later picture of the list, perhaps: that picture walks the pass
                }
                ++i;
                continue;
            }
            // G10.15: far scenery at its share of the eased detail level (far_fade): whole, through its pipeline's fading
            // form on the stipple's steps, or left out. A fading form not made yet: drawn whole from half its share, else
            // left out (a recorded pass is not held then: a later picture walks it).
            const bool far_item = (item.flags & (NEBULA_ITEM_FAR | NEBULA_ITEM_FADE)) != 0u;
            unsigned fade = kFadeSteps;
            bool fade_unmade = false;  // drawn whole or left out because a fading form is not made yet
            if (player_here && !rt_zero_walk_ && !state_stencil(state) && rt_zeroes_stencil(i)) {
                ask_fade_forms(item.pipeline, entry, true);
                std::array<gpu::Pipeline*, kPatternForms> made{};
                (void)fade_pipeline(item.pipeline, entry, target_variant, aux, rt_stencil_parked_);
                (void)pattern_made(aux, made);
            }
            if (far_item) {
                if (!state_stencil(state) && (!kFarFadesCut || (item.flags & NEBULA_ITEM_FADE) != 0u)) {
                    ask_fade_forms(item.pipeline, entry, rt_stencil_parked_);
                }
                fade = far_fade(item, pass, state, mesh, view);
                if ((rt_water_vis_walk_ || rt_zero_walk_) && fade != 0u) {
                    // Whole where seen: the first interface's depth has no stencil for the stipple, and the fill's mark goes
                    // wherever the player stands, or the ground between his pixels would be darkened.
                    fade = kFadeSteps;
                }
                if (fade != 0u && fade != kFadeSteps) {
                    // A draw of the game's stencil has no fading form (its stencil is its own): whole or left out.
                    const bool parked = rt_stencil_parked_;  // the top step bit holds the fill's mark: eighths under it
                    gpu::Pipeline* const fading =
                        state_stencil(state) ? nullptr : fade_pipeline(item.pipeline, entry, target_variant, aux, parked);
                    if (pattern_live && pattern_parked != parked) {
                        pattern_live = !fade_pattern(encoder, true, pattern_parked, aux);
                    }
                    if (fading == nullptr || (!pattern_live && !fade_pattern(encoder, false, parked, aux))) {
                        if (!state_stencil(state)) {
                            if (count_draws_) [[unlikely]] {
                                ++draw_counts_.fade_unmade;
                            }
                            if constexpr (Draws::kReplay) {
                                encoder.lacks();
                            }
                        }
                        fade = fade * 2u >= kFadeSteps ? kFadeSteps : 0u;
                        fade_unmade = true;
                    } else {
                        pattern_live = true;
                        pattern_parked = parked;
                        pattern_aux = aux;
                        pipeline = fading;
                    }
                }
                if (count_draws_) [[unlikely]] {
                    ++draw_counts_.far_items;
                    draw_counts_.far_out += fade == 0u ? 1u : 0u;
                    if (fade == 0u) {
                        note_fade_seen(item, pass_index, 0u, 0xFFu, fade_unmade);
                    }
                }
                if (fade == 0u) {
                    if constexpr (Draws::kReplay) {
                        encoder.culled();
                    }
                    ++i;
                    continue;
                }
            }
            if (pattern_live && state_stencil(state)) {
                // The game's counts are the low bits, its saturating steps the whole value's: the steps go first.
                pattern_live = !fade_pattern(encoder, true, pattern_parked, aux);
            }
            // G10.15 (e): a curved mesh's refined triangles, whole at every detail level (detail_governor.h
            // kDetailRefinePixels, detail_keeps_shape): a level that drew its plain facets would draw what the tracer's
            // structures and the visibility buffer do not hold (audit 02 2.7), one with a stencil of its own included.
            const bool refinable = mesh != nullptr && !ring && !instanced && curved_refine_ && mesh->site_stride == 0u &&
                                   mesh->refined_index_count != 0u && (item.flags & NEBULA_ITEM_PLAIN_MESH) == 0u;
            // Without tracing a small far object is drawn from its plain mesh (kFarRefinePixels): nothing else holds its shape.
            const bool far_plain = refinable && !traced_picture_ && (item.flags & NEBULA_ITEM_FAR) != 0u &&
                                   far_span(item, pass, state, mesh, view) < kFarRefinePixels;
            const bool refined = refinable && !far_plain;
            const unsigned refine = refined ? kFadeSteps : 0u;
            const unsigned far_chosen = fade;  // what the run's instances must match

            // Consecutive draws of one mesh under one material are one instanced draw.
            std::uint32_t instances = 1u;
            if (mesh != nullptr) {
                while (i + instances < end) {
                    const NebulaFrameItem& next = list.items[i + instances];
                    bool same = false;
                    if constexpr (Draws::kReplay) {
                        same = walk_same_material_always(next.constants, item.constants);
                    } else {
                        same = walk_same_material(next.constants, item.constants);
                    }
                    if (next.mesh != item.mesh || next.pipeline != item.pipeline || !same ||
                        next.textures != item.textures || next.view != item.view || next.flags != item.flags ||
                        next.first != item.first || next.count != item.count ||
                        next.line_width != item.line_width || next.point_size != item.point_size) {
                        break;
                    }
                    if (collect_ao && (next.flags & NEBULA_ITEM_REFLECT_AO) != 0u && ao_places(next.block)) {
                        const float* places = walk_ao_rows_.data();
                        ao_objects_.add(next.block, registries_.object_slots(*mesh),
                                        [places](std::uint32_t row, unsigned col) { return places[row * 4u + col]; });
                        if constexpr (Draws::kReplay) {
                            encoder.occluder(next.block, next.mesh);
                        }
                    }
                    bool next_culled = false;
                    if constexpr (Draws::kReplay) {
                        next_culled = item_culled_pair(next, pass, state, mesh);
                    } else {
                        next_culled = item_culled(next, pass, state, mesh);
                    }
                    if (next_culled ||
                        (scene_layer && state_stencil(state) && (state_color_write(state) ? rt_hides_light(next.slot) : rt_hides(next.slot))) ||
                        rt_hides_site(i + instances) ||
                        (scene_picture && (rt_hides_clear(i + instances) || rt_lays_clear(i + instances) ||
                                            rt_holds_overlay(i + instances) != rt_overlay_walk_ ||
                                            (rt_zero_walk_ && !rt_zeroes_stencil(i + instances)) || rt_solid_site(i + instances) != rt_solid_site(i) ||
                                            rt_early_item(i + instances) != rt_early_item(i))) ||
                        (far_item && far_fade(next, pass, state, mesh, view) != far_chosen) ||
                        (refinable && !traced_picture_ && (next.flags & NEBULA_ITEM_FAR) != 0u &&
                         (far_span(next, pass, state, mesh, view) < kFarRefinePixels) != far_plain) ||
                        (rt_water_vis_walk_ && !rt_water_vis_item(i + instances))) {
                        break;  // a traced drop shadow's volume (left out when its turn comes), or another fade's step
                    }
                    ++instances;
                }
            }
            // Consecutive ring draws of one material are one draw.
            std::uint32_t ring_index_count = item.count;
            const bool motion_form = aux_motion_form(aux);
            if (ring && !instanced && (item.flags & (NEBULA_ITEM_INDEXED | NEBULA_ITEM_PATTERN)) != 0u && !motion_form) {
                instances = merge_ring_run(i, end, ring_index_count, Draws::kReplay);
            }

            if (count_draws_) [[unlikely]] {
                for (std::uint32_t k = 0; k < instances; ++k) {
                    note_fade_seen(list.items[i + k], pass_index, far_chosen, refined ? refine : 0xFFu, fade_unmade);
                }
                count_draw(item, mesh, pass, pipeline, instances, ring ? ring_index_count : 0u, refined);
                draw_counts_.faded_draws += fade != kFadeSteps ? 1u : 0u;
            }
            encoder.set_draw_aux(aux_bound(aux));
            renderer_.note_scene_draw(state);
            encoder.set_pipeline(pipeline);
            if (fade != kFadeSteps) {
                encoder.set_stencil_reference(pattern_parked ? core::parked_fade_reference(fade) : core::fade_reference(fade));
            } else if (fill_parked || rt_zero_walk_) {
                encoder.set_stencil_reference(core::kParkStencilBit);  // the game's tests read it 0 (kGameStencilMask)
            }
            encoder.set_view(view.address);
            if constexpr (Draws::kReplay) {
                encoder.fix(core::ReplayFixKind::View, item.view);
            }
            const core::StaticSlot& material = walk_material(item.constants);
            encoder.set_material(material.vertex_rows, material.pixel_rows);
            if constexpr (Draws::kReplay) {
                encoder.state(state);
                // A registered block as it is stands at every picture of the list; any other is the picture's.
                if (walk_constants_static_[item.constants] == 0u) {
                    encoder.fix(core::ReplayFixKind::Material, item.constants);
                }
            }
            gpu::DrawRoot root;
    #if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
            if (!renderer_.bindless()) {
                gpu::Table textures{}, samplers{};
                registries_.table(item.textures).name(item);
                walk_bound_tables(item.textures, textures, samplers, root.maps);
                encoder.set_tables(textures, samplers);
                if constexpr (Draws::kReplay) {
                    encoder.fix_table(core::ReplayFixKind::Tables, item.textures);
                }
            } else
    #endif
            {
                gpu::Address lists = 0u;
                registries_.table(item.textures).name(item);
                walk_tables(item.textures, lists, root.table, root.maps);
                encoder.bind_textures(lists);
                if constexpr (Draws::kReplay) {
                    encoder.fix_table(core::ReplayFixKind::Arrays, item.textures);
                }
            }
            root.first_instance = i;
            // The visibility form's word: the draw's frame list item from 1, each instance the next (a run's draws and
            // a mesh's batch are one item an instance). A ring draw of its own instances (NEBULA_ITEM_INSTANCES: rows,
            // not items) names none.
            const bool names_items = aux_vis_form(aux) && !instanced;
            root.vis_item = vis_item_of(names_items, i);
            root.flags = ((item.flags & NEBULA_ITEM_SPREAD_LINES) != 0u ? 1u : 0u) |
                         ((item.flags & NEBULA_ITEM_SPREAD_POINTS) != 0u ? 2u : 0u) |
                         ((item.flags & NEBULA_ITEM_BAND) != 0u ? 4u : 0u);
            root.wrap = mesh != nullptr ? mesh->wrap : 0u;
            root.half_line = item.line_width * view.frame_height;
            root.half_point = item.point_size * view.frame_height;
            encoder.set_root(root);
            if constexpr (Draws::kReplay) {
                encoder.fix_table(core::ReplayFixKind::Root, item.textures);
            }
            encoder.set_scissor(view.scissor);
            encoder.set_viewport(view.viewport);

            if (instanced) {
                // The vertex stage reads its instances from the rows: every stream the layout names reads zero.
                const gpu::StreamView zero{renderer_.zero_stream(16u), 16u, 0u};
                encoder.set_stream(gpu::kStreamPosition, zero);
                if (motion_form) {
                    encoder.set_stream(gpu::kStreamBefore, zero);
                }
                encoder.set_stream(gpu::kStreamZero, zero);
                encoder.draw(item.count, item.ring_count, 0u);
            } else if (ring) {
                const std::uint32_t stride = item.mesh;
                const auto bytes = static_cast<std::uint32_t>(list.ring_vertex_bytes - item.ring_at);
                const gpu::Address at = walk_.ring_vertices + item.ring_at;
                encoder.set_stream(gpu::kStreamPosition, {at, bytes, stride});
                if constexpr (Draws::kReplay) {
                    encoder.fix(core::ReplayFixKind::RingVertices, item.ring_at);
                }
                if (motion_form) {
                    encoder.set_stream(gpu::kStreamBefore, {ring_item_before(i, at), bytes, stride});
                    if constexpr (Draws::kReplay) {
                        encoder.fix(core::ReplayFixKind::RingBefore, i, item.ring_at);
                    }
                }
                encoder.set_stream(gpu::kStreamZero, {renderer_.zero_stream(16u), 16u, 0u});
                if ((item.flags & NEBULA_ITEM_PATTERN) != 0u) {
                    // The pattern's registered list; the run's draws each from their own first vertex, in the order listed.
                    const core::GpuMesh& indices = registries_.mesh(item.first);
                    encoder.set_indices(indices.indices, indices.index_count * 4u, 4u);
                    for (std::uint32_t k = 0; k < instances; ++k) {
                        const NebulaFrameItem& run = list.items[i + k];
                        if (k != 0u) {
                            root.first_instance = i + k;
                            root.vis_item = vis_item_of(names_items, i + k);
                            encoder.set_root(root);
                            if constexpr (Draws::kReplay) {
                                encoder.fix_table(core::ReplayFixKind::Root, item.textures);
                            }
                        }
                        encoder.draw_indexed(run.count, 1u, 0u, static_cast<std::int32_t>((run.ring_at - item.ring_at) / stride));
                    }
                } else if ((item.flags & NEBULA_ITEM_INDEXED) != 0u) {
                    // The run's draws each from their own indices and first vertex, their rows through their own instance row.
                    encoder.set_indices(walk_.ring_indices, list.ring_index_count * 4u, 4u);
                    if constexpr (Draws::kReplay) {
                        encoder.fix(core::ReplayFixKind::RingIndices, 0u);
                    }
                    for (std::uint32_t k = 0; k < instances; ++k) {
                        const NebulaFrameItem& run = list.items[i + k];
                        if (k != 0u) {
                            root.first_instance = i + k;
                            root.vis_item = vis_item_of(names_items, i + k);
                            encoder.set_root(root);
                            if constexpr (Draws::kReplay) {
                                encoder.fix_table(core::ReplayFixKind::Root, item.textures);
                            }
                        }
                        encoder.draw_indexed(run.count, 1u, run.first, static_cast<std::int32_t>((run.ring_at - item.ring_at) / stride));
                    }
                } else {
                    encoder.draw(item.count, 1u, item.first);
                }
            } else if (mesh->site_stride != 0u) {
                // A state mesh whose shape changed since the step before is drawn between the two (walk_kept_shapes).
                const std::uint32_t bytes = mesh->vertex_count * mesh->site_stride;
                encoder.set_stream(gpu::kStreamPosition, {shape_positions(i), bytes, mesh->site_stride});
                if constexpr (Draws::kReplay) {
                    encoder.fix(core::ReplayFixKind::ShapePositions, i);
                }
                if (motion_form) {
                    encoder.set_stream(gpu::kStreamBefore, {shape_before(i), bytes, mesh->site_stride});
                    if constexpr (Draws::kReplay) {
                        encoder.fix(core::ReplayFixKind::ShapeBefore, i);
                    }
                }
                encoder.set_stream(gpu::kStreamZero, {renderer_.zero_stream(16u), 16u, 0u});
                if (mesh->index_count != 0u) {
                    // The item's run of the list: from index `first`, `count` of them (all of it at most).
                    const std::uint32_t first = std::min(item.first, mesh->index_count);
                    const std::uint32_t count = std::min(item.count, mesh->index_count - first);
                    encoder.set_indices(mesh->indices, mesh->index_count * 4u, 4u);
                    encoder.draw_indexed(count, instances, first, 0);
                } else {
                    encoder.draw(mesh->vertex_count, instances, 0u);
                }
            } else {
                // The refined triangles (or the plain ones).
                const auto draw_mesh = [&](bool with_refined) {
                    const std::uint32_t vertices = with_refined ? mesh->refined_vertex_count : mesh->vertex_count;
                    encoder.set_stream(gpu::kStreamPosition, {mesh->positions, vertices * 12u, 12u});
                    encoder.set_stream(gpu::kStreamAttributes, {mesh->attributes, vertices * 24u, 24u});
                    const bool own_matrix = mesh->matrices != 0u && (item.flags & NEBULA_ITEM_ONE_MATRIX) == 0u;
                    encoder.set_stream(gpu::kStreamMatrix, own_matrix ? gpu::StreamView{mesh->matrices, vertices * 4u, 4u}
                                                                      : gpu::StreamView{renderer_.zero_stream(vertices * 4u), vertices * 4u, 4u});
                    if (mesh->further != 0u) {
                        encoder.set_stream(gpu::kStreamFurther, {mesh->further, vertices * mesh->further_stride, mesh->further_stride});
                    }
                    encoder.set_stream(gpu::kStreamZero, {renderer_.zero_stream(16u), 16u, 0u});
                    const std::uint32_t index_count = with_refined ? mesh->refined_index_count : mesh->index_count;
                    encoder.set_indices(with_refined ? mesh->refined_indices : mesh->indices, index_count * mesh->index_bytes,
                                        mesh->index_bytes);
                    encoder.draw_indexed(index_count, instances, 0u, 0);
                };
                draw_mesh(refined);
            }
            i += instances;
        }
    }
    if (pattern_live) {
        (void)fade_pattern(encoder, true, pattern_parked, pattern_aux);
    }
}

// Ropes, vines, webs, flags, ribbons, water plants and shadows are kept meshes, rewritten on the step: each draw of a
// changed one that pairs with its shape before is moved at t in a copy of the mesh (its own run of the indices), so it is
// drawn between the two steps as Mario and the ring's vertices are.
void RenderCore::walk_kept_shapes(const core::ListData& now, const core::ListData* before, const core::WalkTime& time, bool any_placed) {
    const NebulaFrameList& list = *now.list;
    walk_shapes_last_.swap(walk_shapes_);
    walk_shapes_.clear();
    walk_shape_bytes_.clear();
    const bool moving = time.t < 1.0f && before != nullptr && !now.cut;
    std::uint32_t from_mesh = NEBULA_NONE32, from_stride = 0u;  // the mesh walk_shape_from_ holds (many draws share one)
    for (std::uint32_t i = 0; i < list.item_count; ++i) {
        const NebulaFrameItem& item = list.items[i];
        if ((item.flags & NEBULA_ITEM_BEFORE_MESH) == 0u || (item.flags & (NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES)) != 0u) {
            continue;
        }
        auto shape = std::find_if(walk_shapes_.begin(), walk_shapes_.end(), [&](const KeptShape& s) { return s.mesh == item.mesh; });
        if (shape == walk_shapes_.end()) {
            walk_shapes_.push_back(KeptShape{item.mesh});
            shape = walk_shapes_.end() - 1;
        }
        if (!moving || (any_placed && item.view < list.view_count && walk_view_placed_[item.view] != 0u)) {
            continue;
        }
        const std::uint32_t pair = now.item_before[i];
        if (pair == NEBULA_NONE32 || !core::shape_pair_matches(item, before->list->items[pair])) {
            continue;
        }
        const NebulaFrameItem& other = before->list->items[pair];
        // Two visits, one at a time: each takes the registry's lock.
        if (other.mesh != from_mesh) {
            from_mesh = NEBULA_NONE32;
            if (!registries_.with_live_mesh(other.mesh, [&](const std::byte* v, std::uint32_t bytes, std::uint32_t stride,
                                                            const std::uint32_t* indices, std::uint32_t count) {
                    walk_shape_from_.assign(v, v + bytes);
                    walk_shape_from_indices_.assign(indices, indices + count);
                    from_stride = stride;
                })) {
                continue;
            }
            from_mesh = other.mesh;
        }
        registries_.with_live_mesh(item.mesh, [&](const std::byte* v, std::uint32_t bytes, std::uint32_t stride,
                                                  const std::uint32_t* indices, std::uint32_t count) {
            if (!shape->copied) {
                shape->at = walk_shape_bytes_.size();
                shape->bytes = bytes;
                shape->copied = true;
                walk_shape_bytes_.insert(walk_shape_bytes_.end(), v, v + bytes);
            }
            const core::ShapeMesh to{v, bytes, stride, indices, count};
            const core::ShapeMesh from{walk_shape_from_.data(), static_cast<std::uint32_t>(walk_shape_from_.size()), from_stride,
                                       walk_shape_from_indices_.data(), static_cast<std::uint32_t>(walk_shape_from_indices_.size())};
            const std::uint32_t run = std::min(item.count, count - std::min(item.first, count));
            shape->moved = core::blend_shape(to, item.first, from, other.first, run, core::shape_floats(item), time.t,
                                             walk_shape_bytes_.data() + shape->at) ||
                           shape->moved;
        });
    }
    for (KeptShape& shape : walk_shapes_) {
        if (!shape.moved) {
            continue;
        }
        const UploadRing::Allocation out = renderer_.vertex_ring().try_allocate(shape.bytes, 16u);
        if (out.cpu == nullptr) {
            continue;  // no room: drawn as the step left it
        }
        std::memcpy(out.cpu, walk_shape_bytes_.data() + shape.at, shape.bytes);
        shape.address = out.gpu;
    }
}

gpu::Address RenderCore::shape_positions(std::uint32_t index) const {
    const std::uint32_t mesh = walk_.now->list->items[index].mesh;
    for (const KeptShape& shape : walk_shapes_) {
        if (shape.mesh == mesh && shape.address != 0u) {
            return shape.address;
        }
    }
    return registries_.mesh(mesh).positions;
}

gpu::Address RenderCore::shape_before(std::uint32_t index) const {
    const NebulaFrameItem& item = walk_.now->list->items[index];
    const core::GpuMesh& mesh = registries_.mesh(item.mesh);
    // What the last walk drew under `id`: its moved copy, when it has these vertices.
    const auto drawn = [&](std::uint32_t id) -> gpu::Address {
        const core::GpuMesh& other = registries_.mesh(id);
        if (other.site_stride != mesh.site_stride || other.vertex_count != mesh.vertex_count) {
            return 0u;
        }
        for (const KeptShape& shape : walk_shapes_last_) {
            if (shape.mesh == id && shape.address != 0u) {
                return shape.address;
            }
        }
        return 0u;
    };
    if (walk_.same_list_shapes) {
        const gpu::Address at = drawn(item.mesh);
        return at != 0u ? at : mesh.positions;  // this list again: its own shape as it was drawn
    }
    if (walk_.shapes_from_before && !walk_.now->item_before.empty()) {
        const std::uint32_t pair = walk_.now->item_before[index];
        if (pair != NEBULA_NONE32) {
            if (const gpu::Address at = drawn(walk_.before->list->items[pair].mesh); at != 0u) {
                return at;
            }
        }
    }
    // A state mesh's shape a list before, when it has the same vertices (NEBULA_ITEM_BEFORE_MESH).
    if ((item.flags & NEBULA_ITEM_BEFORE_MESH) != 0u) {
        const core::GpuMesh& previous = registries_.mesh(item.ring_count);
        if (previous.positions != 0u && previous.site_stride == mesh.site_stride && previous.vertex_count == mesh.vertex_count) {
            return previous.positions;
        }
    }
    return mesh.positions;
}

gpu::Address RenderCore::ring_item_before(std::uint32_t index, gpu::Address own) const noexcept {
    if (walk_ring_previous_ == 0u) {
        return own;
    }
    const NebulaFrameItem& item = walk_.now->list->items[index];
    if (walk_.same_list_ring) {
        return walk_ring_previous_ + item.ring_at;
    }
    const std::uint32_t pair = walk_.now->item_before.empty() ? NEBULA_NONE32 : walk_.now->item_before[index];
    if (pair == NEBULA_NONE32) {
        return own;
    }
    const NebulaFrameItem& other = walk_.before->list->items[pair];
    if (!core::ring_shape_matches(item, other)) {
        return own;
    }
    return walk_ring_previous_ + other.ring_at;
}

// The sky's up and the flags a scene's views carry (walk_view), from its SCENE_BEGIN.
void RenderCore::set_scene_sky(const NebulaFramePass& scene_begin) {
    const NebulaFrameList& list = *walk_.now->list;
    const bool wide = wide_scene_;
    std::memcpy(sky_up_, list.sky_up, sizeof(sky_up_));
    view_flags_ = (list.sky_up_known != 0u ? 1u : 0u) | (enhanced_lighting_ ? 2u : 0u) | (wide ? 4u : 0u) | (effects_lit_ ? 8u : 0u);
    if (scene_begin.scene_camera != NEBULA_NONE32 && walk_.between && list.sky_up_known != 0u) {
        eye_direction_at(list.sky_up, affine_of(list.cameras[scene_begin.scene_camera].view),
                         walk_cameras_[scene_begin.scene_camera], sky_up_);
    }
}

namespace {
// The settings' level bias a renderer cannot put in its samplers (Metal before macOS 26 and iOS 26), added to the
// scene-kind maps' frame bias (program.hlsli BIAS) instead; nothing for the others.
template <class R>
float program_mip_bias(R& renderer) {
    if constexpr (requires { renderer.program_mip_bias(); }) {
        return renderer.program_mip_bias();
    }
    return 0.0f;
}
}  // namespace

void RenderCore::walk_scene_begin(const NebulaFramePass& pass) {
    if (!walk_.display) {
        pipelines_settle_list_ = walk_.now->serial;
    }
    const NebulaFrameList& list = *walk_.now->list;
    const bool wide = wide_scene_;
    // The scene is drawn in dynamic resolution's rectangle from here (its clear may have opened it already).
    renderer_.begin_scene_rectangle();
    set_scene_sky(pass);
    scene_phase_ = true;
    std::array<float, 12> view_at{};
    const float* view_rows = nullptr;
    if (pass.scene_camera != NEBULA_NONE32) {
        std::memcpy(view_at.data(), walk_cameras_[pass.scene_camera].data(), sizeof(view_at));
        view_rows = view_at.data();
        renderer_.set_scene_view(&view_at);
    } else {
        renderer_.set_scene_view(nullptr);
    }
    collect_ao_objects_ = ambient_occlusion_;
    if (collect_ao_objects_) {
        ao_objects_.begin(view_rows);
    }
    temporal_scene_ = renderer_.scene_temporal_begin(scene_jitter_px_[0], scene_jitter_px_[1]);
    {
        const unsigned output_width = renderer_.temporal_output_width();
        const unsigned render_width = renderer_.frame_map().width;
        scene_mip_bias_ = program_mip_bias(renderer_);
        if (temporal_scene_ && output_width > render_width && render_width != 0u) {
            scene_mip_bias_ += static_cast<float>(std::log2(static_cast<double>(render_width) / output_width));
        }
    }
    // Several views in one list (NEBULA_FRAME_SPLIT_VIEWS): no ray tracing, whose histories and structures follow one
    // camera (the views show the raster looks), and nothing of one view's history in another.
    const bool split = (list.flags & NEBULA_FRAME_SPLIT_VIEWS) != 0u;
    bool traces = false;
#if defined(NEBULA_RT_HOST)
    traces = rt::rt_active();
#endif
    motion_scene_ = !(split && traces) && renderer_.begin_motion_scene();
    traced_picture_ = motion_scene_ && renderer_.vis_scene();
    // F5: the temporal histories start over on a shot's first picture alone (core/temporal_continuity.h), not on each
    // picture of its list (four at 240 Hz).
    // A display's picture (svc.display) has no history and leaves the main screen's as it is.
    walk_resets_ = walk_.display ? decltype(walk_resets_){}
                                 : continuity_.picture(walk_.now->list->game_frame, walk_.time.t, walk_.now->cut || walk_.time.reset,
                                                       walk_.now->cut ? CutReason::GameCut : CutReason::Resume);
    if (split && !walk_.display) {
        walk_resets_.upscaler = true;
        walk_resets_.rt = true;
    }
    if (walk_resets_.upscaler) {
        renderer_.reset_temporal_history();
    }
    if (pass.scene_view != NEBULA_NONE32) {
        const core::ViewProjection& projection = walk_view_projections_[pass.scene_view];
        if (!projection.orthographic) {
            renderer_.set_scene_camera(projection.near_z, projection.far_z, projection.fov_y);
        }
    }
    bool switched = false;
    if (renderer_.output_scene_active()) {
        renderer_.end_output_scene();
        renderer_.begin_scene_rectangle();
        switched = true;
    }
    renderer_.begin_wide_scene(wide);
    if (switched) {
        display_pictures_.set_frame_map(renderer_.frame_map());
    }
    ++walk_view_stamp_;
    // The scene's camera for the passes after its end (draw.post's depth, draw.native's matrices).
    post_scene_known_ = false;
    if (pass.scene_view != NEBULA_NONE32 && pass.scene_camera != NEBULA_NONE32) {
        const NebulaFrameView& view = list.views[pass.scene_view];
        const ScaledViewport viewport = viewport_pixels(view.viewport, renderer_.frame_map());
        if (viewport.valid()) {
            post_scene_view_ = scene_depth_view(walk_view_projections_[pass.scene_view], viewport);
            std::memcpy(post_scene_camera_.data(), walk_cameras_[pass.scene_camera].data(), sizeof(post_scene_camera_));
            post_scene_ortho_ = view.orthographic != 0u;
            if (!post_scene_ortho_) {
                picture_eye_view_ = post_scene_camera_;
                picture_eye_fov_y_ = walk_view_projections_[pass.scene_view].fov_y;
                picture_eye_known_ = true;
            }
            post_scene_target_[0] = static_cast<float>(renderer_.frame_map().width);
            post_scene_target_[1] = static_cast<float>(renderer_.frame_map().height);
            post_scene_known_ = true;
        }
    }
}

void RenderCore::walk_opaque_end(const NebulaFramePass& pass) {
    // The scene's camera as its opaque end gives it (MR::sceneOpaqueEnd): its begin names it too (Frame::sceneView, with
    // the scene's projection loaded), and a scene that loads another view on the way ends with that one. The passes
    // after the scene (draw.post's depth, draw.native's matrices) and the upscaler read this one.
    if (scene_phase_ && pass.scene_view != NEBULA_NONE32 && pass.scene_camera != NEBULA_NONE32) {
        const NebulaFrameList& list = *walk_.now->list;
        const NebulaFrameView& view = list.views[pass.scene_view];
        const ScaledViewport viewport = viewport_pixels(view.viewport, renderer_.frame_map());
        if (viewport.valid()) {
            post_scene_view_ = scene_depth_view(walk_view_projections_[pass.scene_view], viewport);
            std::memcpy(post_scene_camera_.data(), walk_cameras_[pass.scene_camera].data(), sizeof(post_scene_camera_));
            post_scene_ortho_ = view.orthographic != 0u;
            if (!post_scene_ortho_) {
                picture_eye_view_ = post_scene_camera_;
                picture_eye_fov_y_ = walk_view_projections_[pass.scene_view].fov_y;
                picture_eye_known_ = true;
            }
            post_scene_target_[0] = static_cast<float>(renderer_.frame_map().width);
            post_scene_target_[1] = static_cast<float>(renderer_.frame_map().height);
            post_scene_known_ = true;
        }
        if (view.orthographic == 0u) {
            const core::ViewProjection& projection = walk_view_projections_[pass.scene_view];
            renderer_.set_scene_camera(projection.near_z, projection.far_z, projection.fov_y);
        }
    }
    rt_draw_early();     // the whole solids the game draws after this point: in the depth and the names the tracer reads
    rt_scene_end(pass);  // ray tracing's frame, where the scene's depth is final (core/rt_glue.cpp); nothing when it is off
    if (!ambient_occlusion_ || !scene_phase_ || pass.scene_view == NEBULA_NONE32) {
        return;
    }
    const NebulaFrameView& view = walk_.now->list->views[pass.scene_view];
    const ScaledViewport viewport = viewport_pixels(view.viewport, renderer_.frame_map());
    if (!viewport.valid()) {
        return;
    }
    renderer_.set_scene_ao_view(scene_depth_view(walk_view_projections_[pass.scene_view], viewport));
    ao_objects_.finish();
    collect_ao_objects_ = false;
    renderer_.set_scene_ao_objects(ao_objects_.list());
    renderer_.record_scene_ao();
}

void RenderCore::follow_vis_forms() {
    // On while the player wants ray tracing on a device that traces (or a first start makes its pipelines ahead), off with the setting. Asked for here, before the
    // frame's pipelines are queued, they are made beside the tracer's own passes, and the start's set that a load waits
    // for holds them. Asked for by the first scene that drew the visibility buffer, as they once were, they came after
    // that scene: on a cold driver cache its first pictures lacked hundreds of draws.
    const bool want = rt::rt_makes_pipelines() && renderer_.draws_vis();
    // The raster's own stay made and drawn with, and a start waits for the visibility forms (rt_ready_told).
    if (want != pipelines_.vis_forms()) {
        pipelines_.set_vis_forms(want);
        if (pipelines_.vis_forms() && pipelines_queued_.exchange(0u, std::memory_order_relaxed) != 0u) {
            std::fprintf(stderr, "[pipelines] the visibility forms on: every pipeline is queued again\n");
        }
    }
}

void RenderCore::walk_scene_end() {
    rt_clear_over();  // a clear layer whose draws the walk never reached (all culled): over the scene as it ends
    rt_draw_held_overlays();  // the held overlays where no clear layer was drawn: at the scene's end
    rt_reactive();    // the blended draws wrote their alpha into the reactive mask: the traced light's changes join it
    pipelines_.scene_drawn();
    scene_phase_ = false;
    temporal_scene_ = false;
    motion_scene_ = false;
    scene_mip_bias_ = program_mip_bias(renderer_);
    collect_ao_objects_ = false;
    renderer_.end_wide_scene();
    rt_light_to_denoiser();
    // Once 3D is complete, post-AA and the 2D layer need one value per pixel. Keep all the selected
    // geometry samples through the resolve, without writing their identical post-AA result back N times.
    if (renderer_.begin_output_scene(true)) {
        display_pictures_.set_frame_map(renderer_.frame_map());
    }
    renderer_.record_scene_aa();
    if (renderer_.begin_output_scene()) {
        display_pictures_.set_frame_map(renderer_.frame_map());
    }
    // HDR output: the HUD and menus from here in the scene's 10-bit format, ending at the paper white.
    renderer_.begin_layer_2d();
    // The game lays out by the screen's lines, not by a screenshot's frame.
    if (!renderer_.screenshot_frame() && !walk_.display) {
        note_layer_2d_lines(renderer_.frame_map().height);
    }
    ++walk_view_stamp_;
}

void RenderCore::walk_target_begin(const NebulaFramePass& pass) {
    std::uint64_t key = pass.target;
    if (walk_.apart != 0u) {
        key |= walk_.apart;
        note_generated_written(pass.target);
    }
    const bool over_frame = pass.over_frame_texture != 0u || pass.over_frame_depth != 0u;
    if (over_frame) {
        std::uint64_t color = pass.over_frame_texture, depth = pass.over_frame_depth;
        if (walk_.apart != 0u) {
            if (color != 0u) {
                color |= walk_.apart;
                note_generated_written(pass.over_frame_texture);
            }
            if (depth != 0u) {
                depth |= walk_.apart;
                note_generated_written(pass.over_frame_depth);
            }
        }
        renderer_.open_frame_for_pass(color, static_cast<std::uint8_t>(pass.over_frame_channels), depth, texture_store_);
    }
    const FrameMap& frame = renderer_.frame_map();
    const auto pixels = [&](std::uint32_t size, float scale) {
        return pass.pixels != 0u ? size : std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::lround(size * scale)));
    };
    if (!renderer_.begin_target_pass(key, pixels(pass.width, frame.sx), pixels(pass.height, frame.sy))) {
        if (over_frame) {
            renderer_.close_frame_for_pass(texture_store_);
        }
        static bool warned = false;
        if (!warned) {
            warned = true;
            std::fprintf(stderr, "[target] a pass into %x could not begin\n", pass.target);
        }
        ::galaxy::loss::note(::galaxy::loss::Kind::TargetPassLost);
        return;
    }
    target_open_ = true;
    ++walk_view_stamp_;
    if (count_draws_) [[unlikely]] {
        ++draw_counts_.target_passes;
    }
    renderer_.clear_scene(pass.clear_rgba, true, true);
}

#if defined(NEBULA_RT_HOST)
// The tracer's sky picture (render_core.h kRtSkyPicture), at the scene's opaque end (rt_scene_end, before its passes):
// the scene's sky draws since its begin, again, under each face's view into its square of one target (the target layer:
// no jitter, no culling by the screen's frustum, no motion), behind them what the screen has there (the frame's last
// clear before the scene). None where the scene draws no sky: a ray that leaves the scene then reads the dome's own
// colour (rt_shade.hlsli rt_dome_light).
void RenderCore::rt_sky_capture(const NebulaFramePass& end) {
    rt_sky_drawn_ = false;
    const NebulaFrameList& list = *walk_.now->list;
    const auto at = static_cast<std::uint32_t>(&end - list.passes);
    std::uint32_t begin = at;
    while (begin > 0u && list.passes[begin].kind != NEBULA_PASS_SCENE_BEGIN) {
        --begin;
    }
    if (list.passes[begin].kind != NEBULA_PASS_SCENE_BEGIN) {
        return;
    }
    const auto scene_draw = [&](const NebulaFramePass& pass) {
        return pass.kind == NEBULA_PASS_DRAW && pass.layer == NEBULA_LAYER_SCENE;
    };
    bool any = false;
    for (std::uint32_t p = begin + 1u; p < at && !any; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        for (std::uint32_t i = pass.first_item; scene_draw(pass) && !any && i < pass.first_item + pass.item_count; ++i) {
            any = core::item_draws_sky_picture(list.items[i]);
        }
    }
    if (!any) {
        return;
    }
    std::uint32_t clear = 0u;
    for (std::uint32_t q = begin; q-- > 0u;) {
        const NebulaFramePass& pass = list.passes[q];
        if (pass.kind == NEBULA_PASS_CLEAR && pass.layer != NEBULA_LAYER_TARGET && (pass.clear_channels & 1u) != 0u) {
            clear = pass.clear_rgba;
            break;
        }
    }
    if (!renderer_.begin_target_pass(kRtSkyPicture, 3u * kRtSkyFace, 2u * kRtSkyFace)) {
        return;
    }
    ++walk_view_stamp_;
    renderer_.clear_scene(clear, true, true);
    rt_sky_walk_ = true;
    for (int face = 0; face < 6; ++face) {
        rt_sky_face_ = face;
        ++walk_view_stamp_;  // each view's rows again, for this face
        for (std::uint32_t p = begin + 1u; p < at; ++p) {
            if (scene_draw(list.passes[p])) {
                NebulaFramePass pass = list.passes[p];
                pass.layer = NEBULA_LAYER_TARGET;
                rt_sky_pass_ = p;
                DirectDraws draws(renderer_.encoder(), renderer_);
                walk_draw_items(pass, draws);
            }
        }
    }
    rt_sky_walk_ = false;
    rt_sky_face_ = -1;
    renderer_.end_target_pass(0u, texture_store_);
    ++walk_view_stamp_;
    rt_sky_drawn_ = true;
}

// The overlays the walk held back (rt_holds_overlay), drawn in the list's order over the clear layer's colour: from
// rt_clear_over, perhaps at a draw's turn inside another pass's walk, whose ranges are kept and given back.
void RenderCore::rt_draw_held_overlays() {
    const std::vector<std::uint32_t>* const taken = rt_overlay_walk_ || walk_.now == nullptr ? nullptr : rt_take_held_overlays();
    if (taken == nullptr) {
        return;
    }
    const NebulaFrameList& list = *walk_.now->list;
    const std::vector<std::uint32_t>& held = *taken;
    std::vector<core::ItemRange> ranges = std::move(walk_ranges_);
    rt_overlay_walk_ = true;
    view_flags_ |= 16u;  // fur.hlsl: a shell held over the traced picture
    ++walk_view_stamp_;
    bool zeroed = false;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        if (pass.kind != NEBULA_PASS_DRAW || pass.layer != NEBULA_LAYER_SCENE || pass.target != 0u) {
            continue;
        }
        const auto first = std::lower_bound(held.begin(), held.end(), pass.first_item);
        if (first == held.end() || *first >= pass.first_item + pass.item_count) {
            continue;
        }
        // Before the fill, and the player's rim the phase before it: the player's visible draws, the stencil set to 0
        // where they pass the depth, so his marks stay only where a surface hides him (the game draws him after its
        // fill, over it wherever he is seen).
        const bool fills = pass.phase == kPhaseFill || rt_fills_in(pass);
        if (fills && !zeroed) {
            zeroed = true;
            rt_zero_walk_ = true;
            rt_zero_lacking_ = false;
            for (std::uint32_t z = 0; z < list.pass_count; ++z) {
                const NebulaFramePass& own = list.passes[z];
                if (own.kind == NEBULA_PASS_DRAW && own.layer == NEBULA_LAYER_SCENE && own.target == 0u && rt_zeroes_in(own)) {
                    DirectDraws zero_draws(renderer_.encoder(), renderer_);
                    walk_draw_items(own, zero_draws);
                }
            }
            rt_zero_walk_ = false;
        }
        // Where one of them is not made yet (its first frames), no fill: the visible Mario is never darkened.
        if (fills && rt_zero_lacking_) {
            continue;
        }
        DirectDraws draws(renderer_.encoder(), renderer_);
        walk_draw_items(pass, draws);
    }
    rt_overlay_walk_ = false;
    view_flags_ &= ~16u;
    ++walk_view_stamp_;
    if (!rt_zero_lacking_) {
        rt_stencil_parked_ = false;  // the held fill cleared its bit
    }
    walk_ranges_ = std::move(ranges);
}

// The whole solids the game draws after the tracer's point (core::rt_fade_draw Early), drawn before it, in the list's order and in their
// solid form: in the depth, the motion and the names the tracer reads. Their own passes leave them out from here on (walk_draw_items).
// Only where the scene writes those names: any other picture draws them at their place, as the game does.
void RenderCore::rt_draw_early() {
    const std::vector<std::uint32_t>* const early = rt_early_drawn_ || walk_.now == nullptr ? nullptr : rt_early_items();
    if (early == nullptr || !motion_scene_ || !renderer_.vis_scene()) {
        return;
    }
    const NebulaFrameList& list = *walk_.now->list;
    std::vector<core::ItemRange> ranges = std::move(walk_ranges_);
    rt_early_walk_ = true;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        if (pass.kind != NEBULA_PASS_DRAW || pass.layer != NEBULA_LAYER_SCENE || pass.target != 0u) {
            continue;
        }
        const auto first = std::lower_bound(early->begin(), early->end(), pass.first_item);
        if (first == early->end() || *first >= pass.first_item + pass.item_count) {
            continue;
        }
        DirectDraws draws(renderer_.encoder(), renderer_);
        walk_draw_items(pass, draws);
    }
    rt_early_walk_ = false;
    rt_early_drawn_ = true;
    walk_ranges_ = std::move(ranges);
}

// The clear layer's first interface (rt_water_vis): the draws of rt_water_vis_items_, each in its own programs'
// visibility form (its vertex program's waves and all), the word alone over the first interface's own depth (aux 7: the
// nearest wins, colour and motion not written), in the list's order.
void RenderCore::walk_water_vis() {
    if (walk_.now == nullptr || rt_water_vis_items_.empty() || !renderer_.rt_water_vis_begin()) {
        return;
    }
    const NebulaFrameList& list = *walk_.now->list;
    std::vector<core::ItemRange> ranges = std::move(walk_ranges_);
    rt_water_vis_walk_ = true;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        if (pass.kind != NEBULA_PASS_DRAW || pass.layer != NEBULA_LAYER_SCENE || pass.target != 0u) {
            continue;
        }
        const auto first = std::lower_bound(rt_water_vis_items_.begin(), rt_water_vis_items_.end(), pass.first_item);
        if (first == rt_water_vis_items_.end() || *first >= pass.first_item + pass.item_count) {
            continue;
        }
        DirectDraws draws(renderer_.encoder(), renderer_);
        walk_draw_items(pass, draws);
    }
    rt_water_vis_walk_ = false;
    walk_ranges_ = std::move(ranges);
    renderer_.rt_water_vis_end();
}
#endif

void RenderCore::walk_target_end(std::uint32_t channels) {
    renderer_.end_target_pass(static_cast<std::uint8_t>(channels), texture_store_);
    target_open_ = false;
    ++walk_view_stamp_;
}

// A target pass breaks the frame's pass where it stands: on a tiled GPU the frame target's colour, depth and stencil are
// stored and loaded again around it (about 100 MB at 2960x1848). The planner (frame_plan.h) draws a target run that
// touches no key of the frame just after the runs it depends on: its picture is the same, the frame unbroken.
void RenderCore::walk_list(ListData& now, ListData* before, const WalkTime& time) {
    if (now.refused) {
        return;  // it names an id no table holds (Registries::bad_id): nothing of it is drawn, the picture shown stays
    }
    if (!prepare_walk(now, before, time)) {
        return;  // no room for its rows (prepare_walk): the picture shown stays
    }
    rt_mark_first_draw();
    const NebulaFrameList& list = *now.list;
    count_draws_ = !walk_.display &&
                   (::galaxy::diagnosing(::galaxy::kDiagnoseGpuPasses) || count_every_draw_.load(std::memory_order_relaxed));
    if (count_draws_) [[unlikely]] {
        if (!walk_.between) {
            count_fade_pops();  // the walk before against the one before it
            fades_level_[1] = static_cast<int>(detail_eased_);
            fades_epoch_[1] = list.camera_epoch;
            fades_frame_[1] = list.game_frame;
        }
        ++draw_counts_.walks;
        draw_counts_.detail_sum += detail_eased_;
        draw_counts_.light_sets += list.light_set_count;
        for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
            draw_counts_.lights += list.light_sets[s].count;
        }
        draw_counts_.world_lights += core::world_lights(list);
        count_last_pipeline_ = nullptr;
        count_last_material_ = count_last_textures_ = NEBULA_NONE32;
    }
    target_open_ = false;
    post_scene_known_ = false;
    if (walk_picture_list_ == &list && walk_picture_frame_ == list.game_frame) {
        ++walk_picture_;
    } else {
        walk_picture_list_ = &list;
        walk_picture_frame_ = list.game_frame;
        walk_picture_ = 0u;
    }
    // G2.8 (I-003): a list's first in-between picture records its draw passes; its later pictures (the in-between ones and
    // its own, seen or not) replay them with their own addresses. A pass a sort run orders at the picture's camera, a
    // picture that starts the history again, and the diagnostics that count every draw walk as before.
    replay_walk_ = ReplayWalk::None;
    const std::uint64_t before_serial = before != nullptr ? before->serial : 0u;
    if (!count_draws_ && !time.reset &&
        !::galaxy::diagnosing(::galaxy::kDiagnoseWalkEveryPicture | ::galaxy::kDiagnoseProgramsDrawn)) {
        if (replay_list_ != 0u && replay_list_ == now.serial && replay_before_ == before_serial) {
            replay_walk_ = ReplayWalk::Replay;
        } else if (walk_.between) {
            replay_walk_ = ReplayWalk::Record;
            replay_list_ = now.serial;
            replay_before_ = before_serial;
            if (replays_.size() < list.pass_count) {
                replays_.resize(list.pass_count);
            }
            for (std::uint32_t p = 0; p < list.pass_count; ++p) {
                replays_[p].held = false;
            }
            replay_pass_sorted_.assign(list.pass_count, 0u);
            for (std::uint32_t r = 0; r < list.sort_run_count; ++r) {
                if (list.sort_runs[r].pass < list.pass_count) {
                    replay_pass_sorted_[list.sort_runs[r].pass] = 1u;
                }
            }
            prepare_pair_cull();
        }
    }
    std::uint32_t target_channels = 0u;
    if (!now.targets_planned) {
        now.targets_planned = true;
        const PlanLookup lookup{registries_};
        now.plan_dropped = core::plan_frame(list, now.plan_runs, get_render_config().bloom == 0u);
        core::plan_depth_needs(list, now.plan_runs, now.scene_depth);
        now.color_fresh = core::written_whole_first(list, NEBULA_KEY_FRAME_COLOR);
        core::owed_copies(list, now.plan_runs, now.copies_unmade);
        now.records_parallel = false;
        for (const core::PlannedRun& run : now.plan_runs) {
            for (std::uint32_t p = run.first; p < run.end && !now.records_parallel; ++p) {
                now.records_parallel = list.passes[p].kind == NEBULA_PASS_DRAW && recording_workers(list.passes[p]) != 0u;
            }
        }
        if (::galaxy::diagnosing(::galaxy::kDiagnoseFramePlans) && list.game_frame % kFramePlanEvery == 0u) [[unlikely]] {
            write_frame_plan(list, lookup, now);
        }
    }
    // Until the list's first pass the depth may hold what the list before left for it.
    renderer_.set_scene_depth_needed(true, false);
    renderer_.set_scene_records_parallel(now.records_parallel);
    renderer_.set_scene_color_fresh(now.color_fresh);
    // The planner's runs (frame_plan.h). A run drawn away from its place touches no key of the frame: it is drawn with
    // its target opened and closed around it, under the sky of the scene it sat in.
    std::uint32_t open_scene = NEBULA_NONE32;
    walk_frame_drawn_ = false;
    for (const core::PlannedRun& run : now.plan_runs) {
        if (run.moved) {
            if (target_open_) {
                walk_target_end(target_channels);
            }
            if (run.scene != NEBULA_NONE32) {
                set_scene_sky(list.passes[run.scene]);  // as its views had it in place
            }
            for (std::uint32_t p = run.first; p < run.end; ++p) {
                walk_pass(now, p, target_channels);
            }
            if (target_open_) {
                walk_target_end(target_channels);
            }
            if (open_scene != NEBULA_NONE32 && run.scene != open_scene) {
                set_scene_sky(list.passes[open_scene]);
            }
            continue;
        }
        for (std::uint32_t p = run.first; p < run.end; ++p) {
            // What the renderer may drop of the frame's depth and stencil (plan_depth_needs).
            const std::uint8_t depth = p < now.scene_depth.size() ? now.scene_depth[p] : core::kDepthNeeded;
            renderer_.set_scene_depth_needed((depth & core::kDepthNeeded) != 0u, (depth & core::kDepthDies) != 0u);
            walk_pass(now, p, target_channels);
            walk_frame_drawn_ = walk_frame_drawn_ || list.passes[p].kind != NEBULA_PASS_COPY_FRAME;
            if (list.passes[p].kind == NEBULA_PASS_SCENE_BEGIN) {
                open_scene = p;
            } else if (list.passes[p].kind == NEBULA_PASS_SCENE_END) {
                open_scene = NEBULA_NONE32;
            }
        }
    }
    if (target_open_) {
        walk_target_end(target_channels);
    }
    // The list-only copies this list left unmade: the next list makes each where it reads it before its own copy.
    draw_counts_.copies_unmade += now.copies_unmade.size();
    auto& unmade = walk_unmade_copies();
    for (const std::uint32_t p : now.copies_unmade) {
        const NebulaFramePass& pass = list.passes[p];
        if (std::none_of(unmade.begin(), unmade.end(), [&](const auto& u) { return u.first == pass.target; })) {
            unmade.emplace_back(pass.target, pass.channels);
        }
    }
    if (count_draws_) [[unlikely]] {
        draws_counted_.store(draws_reported_ + draw_counts_.draws, std::memory_order_relaxed);
        if (draw_counts_.walks >= kDrawCountWalks) {
            report_draw_counts();
        }
    }
}

namespace {
// The renderer's upload counts where it keeps them (Direct3D 11, R3.12); nothing for the others.
template <class R>
void report_uploads(R& renderer, std::uint64_t walks) {
    if constexpr (requires { renderer.report_upload_counts(walks); }) {
        renderer.report_upload_counts(walks);
    }
}
}  // namespace

void RenderCore::report_draw_counts() {
    const DrawCounts& c = draw_counts_;
    const double w = static_cast<double>(std::max<std::uint64_t>(c.walks, 1u));
    std::fprintf(stderr,
                 "[draw-counts] walks=%llu a walk: draw-passes=%.1f recorded-passes=%.2f target-passes=%.1f items=%.1f culled=%.1f draws=%.1f "
                 "instances=%.1f tris-asked=%.0f tris-drawn=%.0f (asked/drawn: frame layers %.0f/%.0f, targets %.0f/%.0f) refined-draws=%.1f "
                 "refined-extra-tris=%.0f pipeline-changes=%.1f material-changes=%.1f texture-changes=%.1f material-list-bytes=%.0f "
                 "material-ring-blocks=%.1f material-instance-writes=%llu material-instances=%zu ring-vertex-bytes=%.0f "
                 "ring-index-bytes=%.0f light-sets=%.1f lights=%.1f world-lights=%.1f far=%.1f far-out=%.1f faded-draws=%.1f "
                 "fade-unmade=%.1f fade-patterns=%.1f cross-fades=%.1f detail=%.2f copies-unmade=%.2f copies-filled=%llu "
                 "far-pops=%llu far-pops-level=%llu curve-pops=%llu curve-pops-level=%llu pops-cut=%llu "
                 "pops-far-flag=%llu pops-unmade=%llu pops-in-fade=%llu pops-hitch=%llu fade-forms=%zu\n",
                 static_cast<unsigned long long>(c.walks), c.draw_passes / w, c.recorded_passes / w, c.target_passes / w, c.items / w, c.culled / w,
                 c.draws / w, c.instances / w, c.tris_asked / w, c.tris_drawn / w, c.asked_scene / w, c.drawn_scene / w,
                 c.asked_target / w, c.drawn_target / w, c.refined_draws / w, c.refined_extra / w, c.pipeline_changes / w,
                 c.material_changes / w, c.texture_changes / w,
                 static_cast<double>(material_list_bytes_) / static_cast<double>(std::max<std::uint64_t>(material_lists_, 1u)),
                 static_cast<double>(material_ring_blocks_ - reported_ring_blocks_) / w,
                 static_cast<unsigned long long>(instance_blocks_.writes() - reported_instance_writes_), material_instances_.count(),
                 static_cast<double>(ring_vertex_list_bytes_) / static_cast<double>(std::max<std::uint64_t>(material_lists_, 1u)),
                 static_cast<double>(ring_index_list_bytes_) / static_cast<double>(std::max<std::uint64_t>(material_lists_, 1u)),
                 c.light_sets / w, c.lights / w, c.world_lights / w, c.far_items / w, c.far_out / w, c.faded_draws / w,
                 c.fade_unmade / w, c.fade_patterns / w, c.cross_fades / w, c.detail_sum / w, c.copies_unmade / w,
                 static_cast<unsigned long long>(c.copies_filled), static_cast<unsigned long long>(c.far_pops),
                 static_cast<unsigned long long>(c.far_pops_level), static_cast<unsigned long long>(c.curve_pops),
                 static_cast<unsigned long long>(c.curve_pops_level), static_cast<unsigned long long>(c.pops_cut),
                 static_cast<unsigned long long>(c.pops_far_flag), static_cast<unsigned long long>(c.pops_unmade),
                 static_cast<unsigned long long>(c.pops_in_fade), static_cast<unsigned long long>(c.pops_hitch), fade_ids_.size());
    report_uploads(renderer_, c.walks);  // Direct3D 11's uploads (R3.12)
    draws_reported_ += c.draws;
    draw_counts_ = DrawCounts{};
    material_list_bytes_ = 0u;
    material_lists_ = 0u;
    ring_vertex_list_bytes_ = 0u;
    ring_index_list_bytes_ = 0u;
    reported_ring_blocks_ = material_ring_blocks_;
    reported_instance_writes_ = instance_blocks_.writes();
}

void RenderCore::note_fade_seen(const NebulaFrameItem& item, std::uint32_t pass_index, unsigned far_share,
                                unsigned refine_share, bool unmade) {
    if (walk_.between) {
        return;
    }
    // One model draws several meshes and a mesh more than once: the key takes the mesh, the material and the pass, and
    // the n-th item of a key in this walk takes the n-th slot after it, in the game's order of drawing.
    std::uint64_t key = (std::uint64_t{item.slot} << 32u) ^ (std::uint64_t{item.part} << 20u) ^ pass_index;
    key = (key ^ item.mesh) * 0x9E3779B97F4A7C15ull;
    key = (key ^ item.source_hash) * 0xC2B2AE3D27D4EB4Full;
    FadeSeen seen{item.generation, static_cast<std::uint8_t>(far_share), static_cast<std::uint8_t>(refine_share),
                  (item.flags & NEBULA_ITEM_FAR) != 0u, unmade, 0u, item.mesh, item.slot};
    while (!fades_seen_[1].try_emplace(key, seen).second) {
        ++key;
        seen.probe = static_cast<std::uint8_t>(seen.probe < 255u ? seen.probe + 1u : 255u);
    }
}

// A pop: whole in one real picture and none in the next, or back, with no step of the fade between (G10.15 proof 2).
void RenderCore::count_fade_pops() {
    const auto jump = [](std::uint8_t a, std::uint8_t b) {
        return a != 0xFFu && b != 0xFFu && ((a == 0u && b == kFadeSteps) || (a == kFadeSteps && b == 0u));
    };
    const auto inside = [](std::uint8_t share) { return share != 0u && share < kFadeSteps; };
    const bool level_moved = fades_level_[0] != fades_level_[1];
    const bool cut = fades_epoch_[0] != fades_epoch_[1];
    const bool hitch = fades_frame_[1] - fades_frame_[0] >= NEBULA_ITEM_FAR_NEAR_STEPS;
    if (!fades_seen_[0].empty()) {
        for (const auto& [key, now] : fades_seen_[1]) {
            const auto at = fades_seen_[0].find(key);
            if (at == fades_seen_[0].end() || at->second.generation != now.generation) {
                continue;
            }
            const FadeSeen& was = at->second;
            const bool far_jump = jump(was.far_share, now.far_share);
            const bool curve_jump = jump(was.refine_share, now.refine_share);
            if (!far_jump && !curve_jump) {
                continue;
            }
            if (cut) {
                ++draw_counts_.pops_cut;
            } else if (was.unmade || now.unmade) {
                ++draw_counts_.pops_unmade;
            } else if (far_jump && was.far_flag != now.far_flag && hitch) {
                ++draw_counts_.pops_hitch;  // the fade's whole length of steps went by between the two pictures
            } else if (far_jump && was.far_flag != now.far_flag) {
                ++draw_counts_.pops_far_flag;
            } else if (!far_jump && (inside(was.far_share) || inside(now.far_share))) {
                ++draw_counts_.pops_in_fade;
            } else if (level_moved) {
                ++(far_jump ? draw_counts_.far_pops_level : draw_counts_.curve_pops_level);
            } else {
                ++(far_jump ? draw_counts_.far_pops : draw_counts_.curve_pops);
            }
            const bool counted = !cut && !was.unmade && !now.unmade && !(far_jump && was.far_flag != now.far_flag && hitch) &&
                                 !(!far_jump && (inside(was.far_share) || inside(now.far_share))) && !level_moved;
            if (!counted || pops_named_ >= 24u) {
                continue;
            }
            ++pops_named_;
            std::fprintf(stderr,
                         "[pop] %s mesh=%u slot=%u probe=%u/%u far=%u->%u refine=%u->%u far-flag=%d->%d unmade=%d->%d "
                         "level=%d->%d detail=%.3f frames=%u->%u\n",
                         far_jump ? "far" : "curve", now.mesh, now.slot, static_cast<unsigned>(was.probe),
                         static_cast<unsigned>(now.probe), static_cast<unsigned>(was.far_share),
                         static_cast<unsigned>(now.far_share), static_cast<unsigned>(was.refine_share),
                         static_cast<unsigned>(now.refine_share), was.far_flag ? 1 : 0, now.far_flag ? 1 : 0,
                         was.unmade ? 1 : 0, now.unmade ? 1 : 0, fades_level_[0], fades_level_[1],
                         static_cast<double>(detail_eased_), fades_frame_[0], fades_frame_[1]);
        }
    }
    fades_seen_[0].swap(fades_seen_[1]);
    fades_seen_[1].clear();
    fades_level_[0] = fades_level_[1];
    fades_epoch_[0] = fades_epoch_[1];
    fades_frame_[0] = fades_frame_[1];
}

void RenderCore::walk_copy_frame(std::uint32_t target, std::uint32_t channels, bool before_frame, bool wide) {
    FramePassRequest request{};
    request.key = target;
    request.wide = wide;
    if (walk_.apart != 0u) {
        request.key |= walk_.apart;
        note_generated_written(target);
    }
    request.channels = channels < kCopyLayoutDisplay ? static_cast<std::uint8_t>(channels) : 0u;
    const DisplayTexture* shown = before_frame ? display_pictures_.latest() : nullptr;
    if (shown != nullptr ? renderer_.draw_shown_frame_pass(request, *shown, texture_store_)
                         : renderer_.draw_frame_pass(request, texture_store_)) {
        ++pictures_moved_;
    }
}

// The first frame a screen blur reads the distortion capture after frames that left it unmade takes the frame as it stands
// at the blur, the capture's place one draw type later: one frame newer than the console's picture there, never an old one.
void RenderCore::fill_unmade_copies(const NebulaFrameList& list, const NebulaFramePass& pass) {
    auto& unmade = walk_unmade_copies();
    if (unmade.empty()) {
        return;
    }
    const std::uint32_t* keys = list.pass_keys + pass.first_key;
    for (std::uint32_t k = 0; k < pass.read_count; ++k) {
        for (std::size_t u = 0; u < unmade.size(); ++u) {
            if (unmade[u].first == keys[k]) {
                const auto copy = unmade[u];
                unmade.erase(unmade.begin() + static_cast<std::ptrdiff_t>(u));
                walk_copy_frame(copy.first, copy.second, !walk_frame_drawn_);
                ++draw_counts_.copies_filled;
                break;
            }
        }
    }
}

void RenderCore::walk_pass(ListData& now, std::uint32_t p, std::uint32_t& target_channels) {
    const NebulaFrameList& list = *now.list;
    {
        const NebulaFramePass& pass = list.passes[p];
        if (target_open_ && (pass.layer != NEBULA_LAYER_TARGET || (pass.kind == NEBULA_PASS_DRAW && pass.load != 0u))) {
            walk_target_end(target_channels);
        }
        if (!target_open_) {
            fill_unmade_copies(list, pass);
        }
        core::owed_written(list, pass, walk_unmade_copies());
        switch (pass.kind) {
        case NEBULA_PASS_DRAW:
            if (pass.layer == NEBULA_LAYER_TARGET && pass.load != 0u) {
                walk_target_begin(pass);
            }
            if (pass.layer == NEBULA_LAYER_TARGET) {
                target_channels = pass.channels;
            }
            walk_draw_pass(pass);
            break;
        case NEBULA_PASS_CLEAR: {
            // The whole frame cleared just before the scene begins: the scene's own pass can open with the clear.
            const bool starts_scene = !target_open_ && (pass.clear_channels & 5u) == 5u &&
                p + 1u < list.pass_count && list.passes[p + 1u].kind == NEBULA_PASS_SCENE_BEGIN;
            const bool starts_hdr = starts_scene && wide_scene_ && !renderer_.temporal_mode();
            if (starts_scene && (list.flags & NEBULA_FRAME_SPLIT_VIEWS) != 0u && renderer_.output_scene_active()) {
                // svc.viewport: the next view's scene after the last one's end. Its clear is the scene's targets', not
                // the finished picture's (walk_scene_begin would leave them holding the last view's depth).
                renderer_.end_output_scene();
            }
            if (starts_scene) {
                // The scene's pass opens with this clear: in dynamic resolution's rectangle.
                renderer_.begin_scene_rectangle();
            }
            SceneClearValues clear = make_scene_clear_values(pass.clear_rgba);
            if (starts_hdr) {
                // The skipped SDR attachment would have rounded the clear before widening it to FP16.
                // Preserve that RGB10A2 conversion for non-black clears as well.
                for (unsigned c = 0u; c < 4u; ++c) {
                    const float levels = c == 3u ? 3.0f : 1023.0f;
                    clear.color[c] = std::round(clear.color[c] * levels) / levels;
                }
            }
            const bool depth = (pass.clear_channels & NEBULA_CLEAR_DEPTH) != 0u;
            if (!depth && (pass.clear_channels & NEBULA_CLEAR_STENCIL) != 0u && !target_open_) {
                renderer_.clear_scene_stencil();  // the stencil alone (P-239)
            }
            if ((!starts_hdr || !renderer_.begin_wide_scene(true, &clear)) &&
                (!starts_scene || starts_hdr || !renderer_.begin_cleared_motion_scene(pass.clear_rgba)) &&
                (depth || (pass.clear_channels & NEBULA_CLEAR_COLOR) != 0u)) {
                renderer_.clear_scene(pass.clear_rgba, (pass.clear_channels & NEBULA_CLEAR_COLOR) != 0u, depth);
            }
            if (pass.layer == NEBULA_LAYER_TARGET) {
                target_channels = pass.channels;
            }
            break;
        }
        case NEBULA_PASS_COPY_FRAME: {
            // A copy before the list writes the frame (the camera's cover asks one in the game's step, before its frame
            // starts) takes the picture shown last, as the console's frame buffer still held it.
            bool before_frame = true;
            for (std::uint32_t q = 0; q < p && before_frame; ++q) {
                before_frame = list.passes[q].kind == NEBULA_PASS_COPY_FRAME;
            }
            walk_copy_frame(pass.target, pass.channels, before_frame, (pass.arg0 & NEBULA_COPY_WIDE) != 0u);
            if ((pass.arg0 & NEBULA_COPY_XR_EYE) != 0u && walk_.apart == 0u) {
                renderer_.xr_eye(pass.target, (pass.arg0 >> NEBULA_COPY_XR_EYE_SHIFT) & 1u, pass.arg1);
            }
            break;
        }
        case NEBULA_PASS_COPY_DEPTH: {
            std::uint64_t key = pass.target;
            if (walk_.apart != 0u) {
                key |= walk_.apart;
                note_generated_written(pass.target);
            }
            if (renderer_.draw_depth_pass(key, texture_store_)) {
                ++pictures_moved_;
            }
            break;
        }
        case NEBULA_PASS_TAKE_FRAME: {
            const core::FrameTake take = core::frame_take(list, p, [this](std::uint32_t i) { return rt_hides_site(i); });
            if (take == core::FrameTake::Leave) {
                break;
            }
            std::uint64_t key = pass.target;
            if (walk_.apart != 0u) {
                key |= walk_.apart;
                note_generated_written(pass.target);
            }
            if (take == core::FrameTake::Trade && renderer_.can_take_scene()) {
                const FrameMap& map = renderer_.frame_map();
                const auto width = static_cast<std::uint32_t>(map.width);
                const auto height = static_cast<std::uint32_t>(map.height);
                gpu::TextureRef released;
                if (renderer_.take_scene(key, display_pictures_.take_idle_texture(width, height), texture_store_, released)) {
                    ++pictures_moved_;
                }
                display_pictures_.release_texture(std::move(released), width, height);
            } else {
                FramePassRequest request{};
                request.key = key;
                if (renderer_.draw_frame_pass(request, texture_store_)) {
                    ++pictures_moved_;
                }
            }
            break;
        }
        case NEBULA_PASS_SCENE_BEGIN:
            walk_scene_begin(pass);
            break;
        case NEBULA_PASS_OPAQUE_END:
            walk_opaque_end(pass);
            break;
        case NEBULA_PASS_SCENE_END:
            walk_scene_end();
            break;
        case NEBULA_PASS_BLOOM_HOLD:
        case NEBULA_PASS_BLOOM_NORMAL:
        case NEBULA_PASS_BLOOM_SIMPLE:
            if (pass.kind == NEBULA_PASS_BLOOM_HOLD) {
                walk_.bloom_left_out = core::bloom_left_out(list, p, [this](std::uint32_t i) { return rt_hides_site(i); });
            }
            if (!walk_.bloom_left_out || pass.kind == NEBULA_PASS_BLOOM_SIMPLE) {
                renderer_.game_bloom(pass.kind, bloom_values(list, pass));
            }
            break;
        case NEBULA_PASS_SHOW:
            walk_show();
            break;
        case NEBULA_PASS_POST:
            walk_post(list, pass);
            break;
        case NEBULA_PASS_NATIVE:
            walk_native(list, pass);
            break;
        default:
            break;
        }
    }
}

// A bloom pass's values: its row (threshold, level 1's and level 2's tap weights, intensity), the channel in `arg0` and
// the ring's radius per unit in `arg1` (Frame::bloom). The hold has none; a pass whose row is outside the list adds
// nothing.
bloom::Values RenderCore::bloom_values(const NebulaFrameList& list, const NebulaFramePass& pass) {
    bloom::Values values{};
    if (pass.kind == NEBULA_PASS_BLOOM_HOLD || list.instance_rows == nullptr || pass.item_count != 1u ||
        pass.first_item >= list.instance_row_count) {
        return values;
    }
    const float* const row = list.instance_rows[pass.first_item];
    values.threshold = row[0];
    values.tap1 = row[1];
    values.tap2 = row[2];
    values.intensity = row[3];
    values.channel = pass.arg0;
    values.ring = std::bit_cast<float>(pass.arg1);
    return values;
}

void RenderCore::walk_post(const NebulaFrameList& list, const NebulaFramePass& pass) {
    // A program the game freed after the list was made, or rows outside the list: the frame stays as it is.
    const std::shared_ptr<const ModPostProgram> program = mod_post_program(pass.arg0);
    if (!program || list.instance_rows == nullptr || pass.first_item > list.instance_row_count ||
        list.instance_row_count - pass.first_item < 4u) {
        return;
    }
    ModPostConstants constants{};
    // The game's time at this picture: between the frame before (t = 0) and this one (t = 1) in a generated picture,
    // so the program's animation moves at the display's rate.
    constants.time = static_cast<float>((static_cast<double>(list.game_frame) - 1.0 + static_cast<double>(walk_.time.t)) /
                                        kGameStepRate);
    constants.frame = list.game_frame;
    std::memcpy(constants.params, list.instance_rows + pass.first_item, sizeof(constants.params));
    // Distance along the view axis from the depth target's value D (scene_depth_view: the host's clip z is
    // z z_scale + z_offset, w = -z; reversed, the far plane at 0). With distance = -z,
    // ndc = (D - min) / (max - min) = z_offset / distance - z_scale, so
    // distance = z_offset (max - min) / (D - min + z_scale (max - min)). A perspective record's depth row is
    // n / (f - n) and f n / (f - n), times k, both positive: the numerator is positive and so is the denominator for
    // every depth the scene drew (D 0, the far plane, gives z_offset / z_scale = f).
    bool depth = false;
    constants.depth_terms[3] = 3.0e38f;
    if (post_scene_known_ && !post_scene_ortho_ && (program->reads & kModPostReadsDepth) != 0u) {
        const SceneView& v = post_scene_view_;
        const float range = v.max_depth - v.min_depth;
        constants.depth_terms[0] = v.z_offset * range;
        constants.depth_terms[1] = 1.0f;
        constants.depth_terms[2] = v.z_scale * range - v.min_depth;
        // The far plane: z_offset / z_scale (ndc 0); an infinite one (z_scale 0) the largest number.
        constants.depth_terms[3] = v.z_scale != 0.0f ? std::min(v.z_offset / v.z_scale, 3.0e38f) : 3.0e38f;
        depth = constants.depth_terms[0] > 0.0f && constants.depth_terms[3] > 0.0f;
    }
    // The picture trades places with the scene target: its allocated size (frame_extent; the frame is drawn in a part of
    // it under dynamic resolution).
    const FrameMap& map = renderer_.frame_extent();
    const auto width = static_cast<std::uint32_t>(map.width);
    const auto height = static_cast<std::uint32_t>(map.height);
    if (width == 0u || height == 0u) {
        return;
    }
    // The frame so far becomes the program's input picture; a fresh target takes its place as the frame.
    gpu::TextureRef picture = renderer_.take_frame_picture(display_pictures_.take_idle_texture(width, height));
    if (!picture) {
        return;
    }
    // The pass's pictures (draw.post 1.1): four texture ids in the row after the params.
    TextureHandle images[kModPostImages]{};
    if (pass.item_count >= 5u && list.instance_row_count - pass.first_item >= 5u) {
        std::uint32_t ids[kModPostImages];
        static_assert(sizeof(ids) == sizeof(*list.instance_rows));
        std::memcpy(ids, list.instance_rows + pass.first_item + 4u, sizeof(ids));
        for (std::uint32_t i = 0; i < kModPostImages; ++i) {
            if (ids[i] != 0u && !TextureStore::is_target(ids[i])) {
                images[i] = texture_store_.handle(drawn_picture(ids[i]));
                texture_store_.touch(drawn_picture(ids[i]));
            }
        }
    }
    renderer_.record_mod_post(*program, constants, picture, depth, images, texture_store_);
    display_pictures_.release_texture(std::move(picture), width, height);
}

void RenderCore::walk_native(const NebulaFrameList& list, const NebulaFramePass& pass) {
    if (list.native_calls == nullptr || pass.first_item >= list.native_call_count) {
        return;
    }
    const NebulaCall& call = list.native_calls[pass.first_item];
    if (call.fn == nullptr) {
        return;
    }
    NebulaFrame frame{};
    frame.size = sizeof(frame);
    frame.point = pass.arg0;
    frame.game_frame = list.game_frame;
    frame.picture = walk_picture_;
    // As a post program's (walk_post): between the frame before (t = 0) and this one (t = 1) in a generated picture.
    frame.time = (static_cast<double>(list.game_frame) - 1.0 + static_cast<double>(walk_.time.t)) / kGameStepRate;
    frame.contract = LUMA_RENDER_CONTRACT;
    frame.traced = traced_picture_ ? 1u : 0u;
    // Points 0 to 2 are in the scene. view: the game's 3x4 camera and 0 0 0 1. projection: the one the host draws the
    // scene with, in Direct3D's clip space (x right, y up, z 0 to 1 reversed: near 1), with this picture's jitter,
    // and the scene's viewport and depth range folded in: a vertex drawn with projection x view through a viewport
    // over the whole target (depth 0 to 1) lands on the scene's own pixel and depth. The Vulkan renderer turns y for
    // its positive-height viewport (record_native_call).
    const bool scene_point = pass.arg0 <= 2u;
    if (scene_point && post_scene_known_ && post_scene_target_[0] > 0.0f && post_scene_target_[1] > 0.0f) {
        for (unsigned i = 0; i < 12u; ++i) {
            frame.view[i] = post_scene_camera_[i];
        }
        frame.view[15] = 1.0f;
        const SceneView& v = post_scene_view_;
        // The host's clip rows over the scene viewport (scene_depth_view's terms, its jitter in [1] and [3]).
        float rows[4][4]{};
        if (post_scene_ortho_) {
            rows[0][0] = v.projection[0];
            rows[0][3] = v.projection[1];
            rows[1][1] = v.projection[2];
            rows[1][3] = v.projection[3];
            rows[2][2] = v.z_scale;
            rows[2][3] = v.z_offset;
            rows[3][3] = 1.0f;
        } else {
            rows[0][0] = v.projection[0];
            rows[0][2] = v.projection[1];
            rows[1][1] = v.projection[2];
            rows[1][2] = v.projection[3];
            rows[2][2] = v.z_scale;
            rows[2][3] = v.z_offset;
            rows[3][2] = -1.0f;
        }
        // The viewport (pixels, y down) and depth range into the whole target's: x' = x sx + w tx, y' = y sy + w ty,
        // z' = z (max - min) + w min.
        const float width = post_scene_target_[0];
        const float height = post_scene_target_[1];
        const float sx = v.viewport[2] / width;
        const float tx = (2.0f * v.viewport[0] + v.viewport[2]) / width - 1.0f;
        const float sy = v.viewport[3] / height;
        const float ty = 1.0f - (2.0f * v.viewport[1] + v.viewport[3]) / height;
        const float range = v.max_depth - v.min_depth;
        for (unsigned c = 0; c < 4u; ++c) {
            frame.projection[0u * 4u + c] = rows[0][c] * sx + rows[3][c] * tx;
            frame.projection[1u * 4u + c] = rows[1][c] * sy + rows[3][c] * ty;
            frame.projection[2u * 4u + c] = rows[2][c] * range + rows[3][c] * v.min_depth;
            frame.projection[3u * 4u + c] = rows[3][c];
        }
    }
    renderer_.record_native_call(call, frame, scene_point);
}

void RenderCore::walk_show() {
    if (walk_.display) {
        display_shown_ = true;
        renderer_.show_display();
        ++walk_view_stamp_;
        return;
    }
    FramePassRequest request{};
    request.display = true;
    const bool real = !walk_.between;
    if (real) {
        galaxy::timeline::record(galaxy::timeline::Event::DisplayCopy, stat_pictures_made_);
        picture_made_in_chunk_ = true;
    }
    DisplayTexture* picture = display_pictures_.acquire_display(request, frame_index_);
    if (picture == nullptr) {
        return;
    }
    const FrameMap& map = renderer_.frame_extent();  // trades places with the scene target: its allocated size
    display_pictures_.adopt_picture(*picture, renderer_.take_frame_picture(display_pictures_.take_idle_texture(
                                                  static_cast<std::uint32_t>(map.width), static_cast<std::uint32_t>(map.height))));
    renderer_.copy_fg_hudless_display(*picture);
    if (renderer_.output_scene_active()) {
        renderer_.end_output_scene();
        display_pictures_.set_frame_map(renderer_.frame_map());
    }
    ++walk_view_stamp_;
    picture->pointer_response = render_pointer_response_;
    picture->still_run = render_still_run_;
    picture->for_screenshot = renderer_.screenshot_due();
    picture->prerecorded_movie = render_movie_content_;
    display_pictures_.mark_display_copied(*picture, frame_index_);
    if (real) {
        ++stat_pictures_made_;
        record_monotonic_cadence_sample(picture_made_cadence_);
    }
}

bool RenderCore::generated_written(std::uint32_t texture) const noexcept {
    const auto found = generated_written_.find(texture);
    return found != generated_written_.end() && found->second == walk_.serial;
}

void RenderCore::note_generated_written(std::uint32_t texture) {
    generated_written_[texture] = walk_.serial;
    ++generated_notes_;
}

}  // namespace galaxy::render
