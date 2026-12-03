// SPDX-License-Identifier: GPL-3.0-only
// RenderCore's side of ray tracing (core/rt_walk.h): starting and stopping the tracer with the config.ini flag and the device,
// handing it the meshes the registries place, and giving it the frame at the scene's opaque end. Built only into the
// Direct3D 12 and Vulkan renderers (NEBULA_RT_HOST). Everything here asks `rt_` first, which exists only while the tracer
// runs, so with ray tracing off nothing below does more than that test.
#include "galaxy/render/render_core.h"

#if defined(NEBULA_RT_HOST)

#include "galaxy/launch_args.h"
#include "galaxy/render/affine.h"
#include "galaxy/render/ambient_occlusion_shape.h"
#include "galaxy/render/rt/rt_active.h"
#include "render/core/rt_walk.h"
#include "rt_game_bridge.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace galaxy::render {

namespace {

// Triangles of structures the tracer builds in one frame (rt::Geometry::frame): the builds spread over frames rather than
// spike one. Measured builds will replace this (the old tracer timed them per GPU).
constexpr std::uint64_t kRtBuildBudget = 32000u;

// Draws whose vertices are the frame's own (the ring, instances, widened lines and points, bands, patterns): no
// registered mesh for a structure.
constexpr std::uint32_t kRtItemNotPlaced = NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES | NEBULA_ITEM_WIDE | NEBULA_ITEM_SPREAD_LINES |
                                           NEBULA_ITEM_SPREAD_POINTS | NEBULA_ITEM_BAND | NEBULA_ITEM_PATTERN;
// A pipeline state's blend (NEBULA_STATE_BLEND: op, source, destination) and depth write (NEBULA_STATE_DEPTH) bits.
constexpr std::uint32_t kRtBlendBits = 0x3FFu, kRtDepthWrite = 1u << 14u;
// rt_frame.hlsli / rt_common.hlsli: an item of the scene's surfaces; no mesh bound.
constexpr std::uint32_t kRtItemSurface = 4u, kRtMeshNone = 9u;
// The sun's disc: the tangent of its half angle (0.4 degrees, a soft edge the filter keeps).
constexpr float kRtSunTangent = 0.00698f;
// The share of a lit face's light the sun gives, the rest the lighting sky's (until the stages' numbers are read).
constexpr float kRtSunShare = 0.7f;
// Frames between the tracer's summary lines in the log.
constexpr std::uint64_t kRtSummaryFrames = 300u;

}  // namespace

// The flag is read at the start of every render chunk: a change in config.ini, or the device gone and come back, starts or
// stops the tracer here, between frames.
void RenderCore::rt_follow_setting() {
    const bool wanted = get_render_config().ray_tracing_enabled;
    rt::set_rt_wanted(wanted);
    if (rt_ != nullptr) {
        if (!wanted || rt_->gave_up()) {
            std::fprintf(stderr, "[rt] ray tracing is off%s\n", wanted ? " until the setting is turned on again (the tracer gave up)" : "");
            renderer_.rt_wait_idle();  // nothing the GPU still reads goes before it has finished
            rt_stop();
            rt_gave_up_ = wanted;
        }
        return;
    }
    if (!wanted) {
        rt_gave_up_ = false;
        rt_refusal_told_ = false;
        return;
    }
    if (rt_gave_up_) {
        return;
    }
    if (!rt_capable(rt_caps())) {
        if (!rt_refusal_told_) {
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
    // Meshes placed before it started want their structures too.
    registries_.for_each_placed_mesh([this](std::uint32_t id, const core::GpuMesh& mesh) { rt_want(id, mesh); });
    std::fprintf(stderr, "[rt] ray tracing started\n");
}

void RenderCore::rt_stop() noexcept {
    if (rt_ != nullptr) {
        rt_->stop();
        delete rt_;
        rt_ = nullptr;
    }
}

// A mesh is traced through a structure built once from its vertices as they lie. A mesh whose vertices carry matrices of
// their own (skinned) is posed each frame it is drawn instead (rt_scene_items, core/rt_walk.h RtSkinIn); a site's
// vertices (one stream with its own stride) need a step of their own and are not traced yet.
void RenderCore::rt_want(std::uint32_t id, const core::GpuMesh& mesh) {
    if (rt_ == nullptr || mesh.site_stride != 0u || mesh.matrices != 0u || mesh.positions == 0u || mesh.indices == 0u ||
        mesh.vertex_count == 0u) {
        return;
    }
    rt::TriangleInput input;
    input.positions = mesh.positions;
    input.position_stride = 12u;
    input.vertex_count = mesh.vertex_count;
    input.indices = mesh.indices;
    input.index_count = mesh.index_count;
    input.index_bytes = mesh.index_bytes;
    rt_->want(id, input);
}

void RenderCore::rt_meshes(const core::RegistryOps& ops) {
    if (rt_ == nullptr) {
        return;
    }
    for (const auto& [id, mesh] : ops.meshes) {
        rt_want(id, mesh);
    }
    for (const std::uint32_t id : ops.freed_meshes) {
        rt_->forget(id);
    }
}

// The frame at the scene's opaque end, where its depth is final: the structures' builds, the scene, the passes, then the
// factor the passes made over the scene's colour. With the tracer started but without what the passes read (see
// RtFrameReport::why) it still builds structures ahead and records no pass.
void RenderCore::rt_scene_end(const NebulaFramePass& pass) {
    if (rt_ == nullptr || !rt::rt_active() || !scene_phase_ || pass.scene_view == NEBULA_NONE32 || pass.scene_camera == NEBULA_NONE32) {
        return;
    }
    const NebulaFrameList& list = *walk_.now->list;
    const NebulaFrameView& view = list.views[pass.scene_view];
    const ScaledViewport viewport = viewport_pixels(view.viewport, renderer_.frame_map());
    if (view.orthographic != 0u || !viewport.valid()) {
        return;
    }
    const SceneView camera = scene_depth_view(walk_view_projections_[pass.scene_view], viewport);
    const Renderer::RtCommands commands = renderer_.rt_commands_begin();
    rt::TextureView depth{};
    unsigned width = 0u, height = 0u;
    if (!renderer_.rt_depth_begin(depth, width, height)) {
        renderer_.rt_commands_end();
        return;
    }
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
        in.depth = depth;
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
        Affine34 eye_from_before = affine_identity();
        Affine34 world_from_before{};
        if (rt_->view_before_known && affine_inverse(rt_->view_before, world_from_before)) {
            eye_from_before = affine_multiply(view_now, world_from_before);
        }
        std::memcpy(in.eye_from_before, eye_from_before.data(), sizeof(in.eye_from_before));
        rt_->view_before = view_now;
        rt_->view_before_known = invertible;
        // A cut list is drawn once a picture: in real time many pictures of one game frame, all the new shot. The history
        // drops at its first picture only, as the shot starts.
        const bool shot_starts = walk_.now->cut && (!rt_->cut_seen || rt_->cut_game_frame != list.game_frame);
        if (walk_.now->cut) {
            rt_->cut_game_frame = list.game_frame;
            rt_->cut_seen = true;
        }
        in.cut = shot_starts || walk_.time.reset || !invertible;
        if (shot_starts) {
            // Where the game's camera cut (the cut stops' frames, tools/rt_verify/capture.py).
            std::fprintf(stderr, "[rt] camera cut at game frame %u\n", static_cast<unsigned>(list.game_frame));
        }
        in.reference = ::galaxy::diagnosing(::galaxy::kDiagnoseRtReference);
        in.no_history = ::galaxy::diagnosing(::galaxy::kDiagnoseRtNoHistory);
        in.budget_triangles = kRtBuildBudget;
        if (list.sky_up_known != 0u) {
            std::memcpy(in.up, list.sky_up, sizeof(list.sky_up));
        }
        const std::uint32_t key_set = rt_scene_items(pass, in);
        rt_sun(list, pass, key_set, view_now, in);
        in.items = rt_->frame_items;
        in.instances = rt_->frame_instances;
        in.skins = rt_->frame_skins;
        // What the GPU counted the last time this frame slot ran (its commands have finished: the renderer waited for them).
        std::uint32_t counted[rt::kCounters]{};
        const bool counts = rt_->started() && frame_index_ >= kFramesInFlight;
        if (counts) {
            rt_->backend().read_counters(in.frame_slot, counted);
        }
        report = rt_->frame(in);
        if (frame_index_ >= rt_->next_summary) {
            // Once every few seconds: what the tracer placed, recorded and changed in the picture.
            rt_->next_summary = frame_index_ + kRtSummaryFrames;
            std::fprintf(stderr,
                         "[rt] frame %llu: %u instances (%u skinned posed, %u wait for structures), scene %s, %u passes (%u refused), "
                         "factor %s%s; pixels named %u, not named %u, darkened by the sun %u\n",
                         static_cast<unsigned long long>(frame_index_), report.instances, report.skinned, report.waiting,
                         report.scene ? "built" : "none",
                         report.recorded, report.refused, report.factor ? "applied" : "none",
                         in.reference ? " (the reference: 1024 samples, no filter)" : "", counts ? counted[30] : 0u,
                         counts ? counted[31] : 0u, counts ? counted[32] : 0u);
        }
        // The renderer's outside denoiser (DLSS Ray Reconstruction, present only with the plug-in installed) evaluates as
        // DLSS alone: this graph makes no guides for it yet.
        if (rt::Denoiser* denoiser = renderer_.rt_denoiser(); denoiser != nullptr) {
            denoiser->guides(rt::DenoiseGuides{});
        }
    }
    renderer_.rt_depth_end();
    if (report.factor) {
        renderer_.rt_apply(report.factor_texture, width, height);
    }
    renderer_.rt_commands_end();
}

// The scene's opaque draws the tracer places, from the scene's begin to this opaque end: a registered mesh whose structure
// the tracer builds (rt_want), under one matrix of a block the compose pass made for the scene's camera, drawn with depth
// written and no blend. Each becomes an instance the GPU places from the draw's own rows (RtInstanceIn::rows_at) and a
// row of the item table (rt_frame.hlsli kItemBytes). The same mesh under the same rows (a material drawn in two passes)
// is one instance. Returns the light set most of them are lit by (NEBULA_NONE32: none), whose key light is the sun where
// the game names none.
std::uint32_t RenderCore::rt_scene_items(const NebulaFramePass& pass, core::RtFrameInput& in) {
    const NebulaFrameList& list = *walk_.now->list;
    std::vector<std::uint32_t>& items = rt_->frame_items;
    std::vector<core::RtInstanceIn>& instances = rt_->frame_instances;
    items.clear();
    instances.clear();
    rt_->frame_skins.clear();
    rt_->frame_skin_draws.clear();
    rt_->frame_seen.clear();
    rt_->frame_set_uses.assign(list.light_set_count, 0u);
    if (!walk_.compose_gpu || walk_.rows_address == 0u) {
        return NEBULA_NONE32;  // the frame's rows are zeros (no compose pass): nothing to place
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
        if (arenas == rt::kPassMeshArenas || !registries_.arena_memory(arena, base, bytes) || bytes == 0u) {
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
    const std::uint32_t base = walk_.rows_base;
    for (std::uint32_t p = begin; list.passes + p != &pass; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (draws.kind != NEBULA_PASS_DRAW || draws.layer != NEBULA_LAYER_SCENE || draws.target != 0u) {
            continue;
        }
        for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            if ((item.flags & kRtItemNotPlaced) != 0u || item.block >= list.block_count) {
                continue;
            }
            const std::uint32_t category = (item.flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
            if (category == NEBULA_CATEGORY_SKY || category == NEBULA_CATEGORY_ASTRO_DOME_SKY || category == NEBULA_CATEGORY_SUN ||
                category == NEBULA_CATEGORY_GAME_SHADOW || category == NEBULA_CATEGORY_GLARING_LIGHT ||
                category == NEBULA_CATEGORY_BLOOM_MODEL) {
                continue;  // not a surface of the world: a dome, a glow, a shadow the game draws itself
            }
            const NebulaFrameBlock& block = list.blocks[item.block];
            if (block.camera != pass.scene_camera || block.calc_mode == 1u || walk_.now->gpu_block[item.block] == 0u) {
                continue;  // rows not in the scene camera's eye, or none made
            }
            const std::uint32_t state = registries_.pipeline(item.pipeline).desc.state;
            if ((state & kRtBlendBits) != 0u || (state & kRtDepthWrite) == 0u) {
                continue;  // blended or not in the depth: not what the depth shows
            }
            const core::GpuMesh& mesh = registries_.mesh(item.mesh);
            if (mesh.site_stride != 0u || mesh.positions == 0u || mesh.indices == 0u || mesh.vertex_count == 0u) {
                continue;  // a mesh rt_want builds no structure for
            }
            // A mesh whose vertices name their own matrices, drawn with them (Mario, an enemy): posed each frame by the
            // skin pass (core/rt_walk.h RtSkinIn). Under one matrix whatever its vertices name, it is not traced yet.
            const bool skinned = mesh.matrices != 0u;
            if (skinned && (item.flags & NEBULA_ITEM_ONE_MATRIX) != 0u) {
                continue;
            }
            const bool rigid = !skinned && ((item.flags & NEBULA_ITEM_ONE_MATRIX) != 0u || mesh.single_matrix != NEBULA_MODEL_NONE);
            const std::uint32_t add = rigid ? item.matrix * core::kRowsPerMatrix : 0u;
            const std::uint32_t row = base + walk_block_rows_[item.block] + add;
            const std::uint64_t seen_key = std::uint64_t{item.mesh} << 32u | row;
            if (!rt_->frame_seen.insert(seen_key).second) {
                continue;
            }
            const auto id = static_cast<std::uint32_t>(items.size() / core::kRtItemWords);  // its row of the item table
            if (id >= rt::kItemsMost) {
                break;
            }
            gpu::Address arena = 0u;
            // A skinned draw's surface is the depth's: its stored vertices are not where it stands.
            std::uint32_t slot = !skinned && mesh.attributes != 0u ? slot_of(mesh.arena, arena) : kRtMeshNone;
            const auto offset = [&](gpu::Address at) -> std::uint32_t { return static_cast<std::uint32_t>(at - arena); };
            if (slot != kRtMeshNone && (mesh.attributes < arena || mesh.indices < arena || mesh.positions < arena)) {
                slot = kRtMeshNone;
            }
            std::uint32_t words[core::kRtItemWords]{};
            words[0] = item.block;  // what a ray's own surface is: the object's draws
            words[1] = kRtItemSurface | (item.light_set != NEBULA_NONE32 && item.light_set < (1u << 19u) ? (item.light_set + 1u) << 8u : 0u);
            words[2] = slot;
            if (slot != kRtMeshNone) {
                words[3] = offset(mesh.attributes);
                words[4] = offset(mesh.indices);
                words[6] = offset(mesh.positions);
            }
            words[5] = mesh.index_bytes;
            words[7] = row;
            words[8] = 0xFFFFFFFFu;  // no map read (no cutout until the materials' records are read)
            const float alpha_from = 0.5f;
            std::memcpy(&words[9], &alpha_from, sizeof(float));
            words[10] = 0u;               // the one row places every vertex
            words[11] = 128u << 16u;      // class 0, no flags, roughness 0.5, no metal
            words[12] = 0x00FFFFFFu;      // white under full light, no painted reflection
            words[13] = walk_previous_[item.block] + add;
            words[20] = words[8];
            items.insert(items.end(), std::begin(words), std::end(words));
            if (skinned) {
                core::RtSkinIn skin;
                const std::uint32_t draw = rt_->frame_skin_draws[item.mesh]++;
                skin.key = std::uint64_t{1} << 63u | std::uint64_t{draw} << 32u | item.mesh;  // never a standing mesh's key
                skin.positions = mesh.positions;
                skin.matrices = mesh.matrices;
                skin.indices = mesh.indices;
                skin.vertex_count = mesh.vertex_count;
                skin.index_count = mesh.index_count;
                skin.index_bytes = mesh.index_bytes;
                skin.rows_byte = row * 16u;
                skin.id = id;
                skin.mask = rt::kMaskOpaque | rt::kMaskEarly | rt::kMaskSolid;
                rt_->frame_skins.push_back(skin);
                if (item.light_set < list.light_set_count) {
                    ++rt_->frame_set_uses[item.light_set];
                }
                continue;
            }
            core::RtInstanceIn instance;
            instance.rows_at = row * 16u;
            instance.key = item.mesh;
            instance.id = id;
            instance.mask = rt::kMaskOpaque | rt::kMaskEarly | rt::kMaskSolid;
            instances.push_back(instance);
            if (item.light_set < list.light_set_count) {
                ++rt_->frame_set_uses[item.light_set];
            }
        }
    }
    std::uint32_t key_set = NEBULA_NONE32, most = 0u;
    for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
        if (rt_->frame_set_uses[s] > most) {
            most = rt_->frame_set_uses[s];
            key_set = s;
        }
    }
    return key_set;
}

// The sun the tracer traces, in the eye's space: the game's visible sun where it names one (the bridge's record,
// rt_game_bridge.h), else the key light (the first) of the light set most of the scene is lit by, as the raster lights
// it. The light a face square to it takes and the lighting sky's are shares of one: the factor is a ratio, so only their
// share matters until the stages' numbers are read.
void RenderCore::rt_sun(const NebulaFrameList& list, const NebulaFramePass& pass, std::uint32_t key_set, const Affine34& view_now,
                        core::RtFrameInput& in) {
    (void)pass;
    float toward[3]{};
    bool found = false;
    const char* source = "none";
    NebulaRtSignals signals{};
    if (galaxy::rt_game_read(&signals)) {
        for (std::uint32_t l = 0; l < signals.light_count && l < NEBULA_RT_MAX_LIGHTS && !found; ++l) {
            if (signals.lights[l].kind == NEBULA_RT_LIGHT_SUN) {
                affine_transform_point(view_now, signals.lights[l].position, toward);
                found = true;
                source = "the game's sun";
            }
        }
    }
    if (!found && key_set != NEBULA_NONE32 && list.light_sets[key_set].count != 0u) {
        const NebulaFrameLightSet& set = list.light_sets[key_set];
        const NebulaFrameLight& key = list.lights[set.first];
        const bool follows = set.follow_first < list.light_follow_count && (list.light_follow[set.follow_first] & 1u) != 0u;
        if (follows) {
            std::memcpy(toward, key.position, sizeof(toward));
        } else {
            affine_transform_point(view_now, key.position, toward);
        }
        found = true;
        source = "the key light";
    }
    const float length = found ? vector_length(toward) : 0.0f;
    if (!(length > 1e-6f) || !std::isfinite(length)) {
        in.sun[0] = in.sun[1] = in.sun[2] = 0.0f;  // no sun traced: the factor stays 1
        source = "none";
    } else {
        for (int c = 0; c < 3; ++c) {
            in.sun[c] = toward[c] / length;
        }
        in.sun[3] = kRtSunTangent;
    }
    for (int c = 0; c < 3; ++c) {
        in.sun_light[c] = kRtSunShare;
        in.sky_light[c] = 1.0f - kRtSunShare;
    }
    if (source != rt_->sun_told) {
        rt_->sun_told = source;
        std::fprintf(stderr, "[rt] the traced sun: %s\n", source);
    }
}

}  // namespace galaxy::render

#endif  // NEBULA_RT_HOST
