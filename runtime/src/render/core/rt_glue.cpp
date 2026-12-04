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
#include "galaxy/render/program_table.h"
#include "galaxy/render/rt/rt_active.h"
#include "render/core/rt_stages.h"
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
constexpr std::uint32_t kRtItemLit = 1u, kRtItemGround = 2u, kRtItemThin = 8u, kRtItemAlphaTested = 128u;  // rt_frame.hlsli kItem*
constexpr std::uint32_t kRtItemSetCharacter = 1u << 28u, kRtItemSetPlanet = 1u << 29u;
// The game's draw3D phase after the shadow volumes (NebulaFramePass.phase, MotionSignal::ScenePhase_OpaBeforeSilhouette):
// what is drawn in it takes no drop shadow.
constexpr std::uint8_t kRtPhaseNoShadow = 1u;
constexpr std::uint32_t kRtNoMap = 0xFFFFFFFFu;
// The share of a lit face's light the sun gives, the rest the lighting sky's, where no key light is named.
constexpr float kRtSunShare = 0.7f;
// Frames between the tracer's summary lines in the log.
constexpr std::uint64_t kRtSummaryFrames = 300u;
// The landing cue (rt_apply.hlsl landing_cue): the player's body across his drop, in game units (the game holds him in a
// ball of 60, MarioActor's binder: his body inside it), and how far above his feet the cue starts (the ground on a slope
// under one foot, the tops of his shoes).
constexpr float kRtCueRadius = 50.0f, kRtCueAbove = 30.0f;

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
// alpha that is there.
struct DrawMap {
    std::uint32_t map = kRtNoMap;
    float from = 0.5f;
    bool cutout = false;
};

// The draw's form (core::FormMap, by its pipeline's programs) and the texture slot its table holds for the form's
// colour map, as the walk wrote the table for this draw (texture_lists.h walk_list). A target's picture or a table
// without slots (Vulkan without descriptor indexing) gives no map: the draw is met whole and coloured by its record.
// A compare the hit test cannot make (alpha below the cutoff) leaves the draw whole; a greater-than compare takes the
// next float up, as the hit test is >=.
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
        const std::size_t at = std::size_t{form.map} * 2u;
        if (form.map >= table.count || at + 1u >= table.list_pairs.size() || (table.list_pairs[at] & core::kTargetMap) != 0u) {
            return out;
        }
        out.map = table.list_pairs[at];
        if (form.alpha == NEBULA_FORM_ALPHA_GREATER || form.alpha == NEBULA_FORM_ALPHA_GEQUAL) {
            out.cutout = true;
            out.from = form.alpha == NEBULA_FORM_ALPHA_GREATER ? std::nextafter(form.cutoff, 2.0f) : form.cutoff;
        }
        return out;
    }
    return out;
}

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
                in.landing_cue = true;
            }
        }
        // The game's lamps this walk read (rt_takes_lamps), as emitters in the eye's space, finished at the stage's
        // exposure, binned to the picture's tiles and linked to the frame before's.
        const auto luma = [](const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
        rt_->frame_lamps.begin();
        for (const core::RtLamp& lamp : rt_->frame_lamp_input) {
            static_cast<void>(rt_->frame_lamps.add_lamp(lamp, view_now.data()));
        }
        const core::RtStage& stage = core::rt_stage_row(core::rt_stage_now());
        rt_->frame_lamps.finish(core::rt_stage_exposure(luma(in.sky_light), luma(in.sun_light), stage.exposure_low, stage.exposure_high));
        rt_->frame_lamps.bin(width, height, in.ray);
        rt_->frame_lamps.link(!in.cut && !in.no_history);
        in.emitters = &rt_->frame_lamps;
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
                         "factor %s%s; pixels named %u, not named %u, darkened by the sun %u; the player: %u of %u draws placed; %u cutouts, %u items with material records; %u lamps traced%s; %u drop shadows traced%s, under the landing cue %u\n",
                         static_cast<unsigned long long>(frame_index_), report.instances, report.skinned, report.waiting,
                         report.scene ? "built" : "none",
                         report.recorded, report.refused, report.factor ? "applied" : "none",
                         in.reference ? " (the reference: 1024 samples, no filter)" : "", counts ? counted[30] : 0u,
                         counts ? counted[31] : 0u, counts ? counted[32] : 0u,
                         rt_->frame_player_placed, rt_->frame_player_draws, rt_->frame_cutouts, rt_->frame_looks,
                         static_cast<unsigned>(rt_->frame_lamps.emitters().size()), report.added_texture != nullptr ? ", added" : "",
                         rt_->frame_drops_taken, in.landing_cue ? " (the player's as the landing cue)" : "", counts ? counted[33] : 0u);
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
        if (report.added_texture != nullptr) {
            renderer_.rt_add(report.added_texture, width, height);
        }
    }
    renderer_.rt_commands_end();
}

// The game's lamps this walk (rt_game_bridge.h: an actor's point light, the star core, a mod's light), read before the
// walk writes its light rows. True: the tracer will light the scene by them (it runs, the frame is not the reference's,
// and one of them is a light), so the raster's own point light is put out (draw_walker.cpp).
bool RenderCore::rt_takes_lamps() {
    if (rt_ == nullptr) {
        return false;
    }
    std::vector<core::RtLamp>& lamps = rt_->frame_lamp_input;
    lamps.clear();
    rt_->frame_hidden_volumes.clear();
    rt_->frame_cue_on = false;
    rt_->frame_drops_taken = 0u;
    if (!rt::rt_active()) {
        return false;
    }
    NebulaRtSignals signals{};
    if (!galaxy::rt_game_read(&signals)) {
        return false;
    }
    rt_drops(signals);
    if (::galaxy::diagnosing(::galaxy::kDiagnoseRtReference)) {
        return false;  // the reference is the sun's and the sky's: the raster's lamps stay
    }
    for (std::uint32_t l = 0; l < signals.light_count && l < NEBULA_RT_MAX_LIGHTS; ++l) {
        const NebulaRtLight& light = signals.lights[l];
        if (light.kind != NEBULA_RT_LIGHT_ACTOR && light.kind != NEBULA_RT_LIGHT_STAR_CORE && light.kind != NEBULA_RT_LIGHT_MOD) {
            continue;
        }
        core::RtLamp lamp;
        lamp.id = light.id != 0u ? light.id : 0x100000000ull + l;
        std::copy_n(light.position, 3u, lamp.position);
        std::copy_n(light.color, 3u, lamp.colour);
        lamp.reach = light.reach;
        lamp.radius = light.radius;
        lamp.candela = light.candela;
        if (core::RtEmitterList::is_light(lamp)) {
            lamps.push_back(lamp);
        }
    }
    return !lamps.empty();
}

// The game's drop shadows (NebulaRtDropShadow: a stencil volume under an actor, along its drop) the tracer draws in place
// of the game's: those whose caster the scene's opaque draws hold. The player's is the landing cue (rt_apply.hlsl): a
// soft disc of shade under his feet along the drop, where the game's shows him where he will land. Another's is the
// traced sun's shadow, so its volume is left out only while a sun is traced (a stage with none keeps the game's).
void RenderCore::rt_drops(const NebulaRtSignals& signals) {
    std::vector<std::uint32_t>& drawn = rt_->frame_drawn_slots;
    std::vector<std::uint32_t>& players = rt_->frame_player_slots;
    std::vector<std::uint32_t>& hidden = rt_->frame_hidden_volumes;
    drawn.clear();
    players.clear();
    const std::uint32_t count = std::min(signals.drop_shadow_count, NEBULA_RT_MAX_DROP_SHADOWS);
    if (count == 0u || walk_.now == nullptr || walk_.now->list == nullptr) {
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
    for (std::uint32_t d = 0; d < count; ++d) {
        const NebulaRtDropShadow& drop = signals.drop_shadows[d];
        const float size = vector_length(drop.direction);
        if (drop.caster == 0u || drop.volume == 0u || !holds(drawn, drop.caster) || !(size > 1e-6f) || !(drop.length > 0.0f) ||
            !std::isfinite(size + drop.length + drop.position[0] + drop.position[1] + drop.position[2])) {
            continue;  // the game's volume stays
        }
        bool taken = rt_->sun_traced;
        if (holds(players, drop.caster) && landing.valid != 0u && !rt_->frame_cue_on &&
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
                rt_->frame_cue_on = taken = true;
            }
        }
        if (taken) {
            hidden.push_back(drop.volume);
            ++rt_->frame_drops_taken;
        }
    }
    std::sort(hidden.begin(), hidden.end());
    hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
}

bool RenderCore::rt_hides(std::uint32_t slot) const noexcept {
    return rt_ != nullptr && slot != 0u && !rt_->frame_hidden_volumes.empty() &&
           std::binary_search(rt_->frame_hidden_volumes.begin(), rt_->frame_hidden_volumes.end(), slot);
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
    rt_->frame_player_draws = 0u;
    rt_->frame_player_placed = 0u;
    rt_->frame_cutouts = 0u;
    rt_->frame_looks = 0u;
    rt_->frame_seen.clear();
    rt_->frame_set_uses.assign(list.light_set_count, 0u);
    rt_->frame_set_ambient.assign(list.light_set_count, NEBULA_NONE32);
    // A draw's light set counted, and the ambient pair its material reads (the first draw of the set to name one).
    const auto count_set = [&](const NebulaFrameItem& item) {
        if (item.light_set >= list.light_set_count) {
            return;
        }
        ++rt_->frame_set_uses[item.light_set];
        if (rt_->frame_set_ambient[item.light_set] == NEBULA_NONE32 && item.constants < list.constants_count && list.constants != nullptr &&
            list.constants[item.constants].ambient < list.ambient_count && list.ambients != nullptr) {
            rt_->frame_set_ambient[item.light_set] = list.constants[item.constants].ambient;
        }
    };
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
    const auto player = item_is_player;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& draws = list.passes[p];
        if (draws.kind == NEBULA_PASS_DRAW && draws.layer == NEBULA_LAYER_SCENE && draws.target == 0u) {
            for (std::uint32_t i = draws.first_item; i < draws.first_item + draws.item_count; ++i) {
                rt_->frame_player_draws += player(list.items[i]) ? 1u : 0u;
            }
        }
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
            if (mesh.look.drawn_shadow) {
                continue;  // a shadow drawn by hand (its record's HIT_DRAWN_SHADOW): the tracer casts the real one
            }
            // A mesh whose vertices name their own matrices (Mario, an enemy) has no standing structure (rt_want): posed
            // each frame it is drawn by the skin pass (core/rt_walk.h RtSkinIn), through its vertices' matrices or, drawn
            // under one matrix, through that one. The rows as the draw reads them (draw_walker.cpp, the instance table).
            const bool skinned = mesh.matrices != 0u;
            const bool one_matrix = (item.flags & NEBULA_ITEM_ONE_MATRIX) != 0u;
            const bool rigid = one_matrix || mesh.single_matrix != NEBULA_MODEL_NONE;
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
            // Its flags (rt_frame.hlsli): its program sums the key light at the pixel; it takes the game's drop shadows (drawn
            // before the shadow volumes' phase ends); a sheet drawn from both sides; and its light set from 1.
            const NebulaPipelineDesc& program = registries_.pipeline(item.pipeline).desc;
            words[1] = kRtItemSurface | (program_lit(program.pixel) ? kRtItemLit : 0u) | (draws.phase != kRtPhaseNoShadow ? kRtItemGround : 0u) |
                       ((program.state >> 15u & 3u) == NEBULA_CULL_NONE ? kRtItemThin : 0u) |
                       (item.light_set != NEBULA_NONE32 && item.light_set < (1u << 19u) ? (item.light_set + 1u) << 8u : 0u) |
                       item_set_kind(item);
            words[2] = slot;
            if (slot != kRtMeshNone) {
                words[3] = offset(mesh.attributes);
                words[4] = offset(mesh.indices);
                words[6] = offset(mesh.positions);
            }
            words[5] = mesh.index_bytes;
            words[7] = row;
            // Its colour map, and for an alpha-tested draw (a leaf, a fence, a flower card) its cutout: a ray asks the
            // map at each hit (rt_common.hlsli cutout_there, rt_shade.hlsli rt_hit_read).
            const DrawMap cut = slot != kRtMeshNone ? draw_map_of(registries_, item, mesh) : DrawMap{};
            words[1] |= cut.cutout ? kRtItemAlphaTested : 0u;
            words[8] = cut.map;  // its colour and alpha; kRtNoMap: no map read
            std::memcpy(&words[9], &cut.from, sizeof(float));
            words[10] = 0u;               // the one row places every vertex
            // What a ray that meets it shows: its material's record (core::RtLook, RTMT).
            words[11] = mesh.look.look;
            words[12] = mesh.look.colour;
            words[13] = walk_previous_[item.block] + add;
            words[14] = mesh.look.through;
            words[15] = mesh.look.index;
            std::memcpy(&words[17], &mesh.look.thickness, sizeof(float));
            words[20] = words[8];
            items.insert(items.end(), std::begin(words), std::end(words));
            rt_->frame_player_placed += player(item) ? 1u : 0u;
            rt_->frame_looks += mesh.look.known ? 1u : 0u;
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
                skin.one_matrix = one_matrix;
                skin.id = id;
                skin.mask = rt::kMaskOpaque | rt::kMaskEarly | rt::kMaskSolid;
                rt_->frame_skins.push_back(skin);
                count_set(item);
                continue;
            }
            core::RtInstanceIn instance;
            instance.rows_at = row * 16u;
            instance.key = item.mesh;
            instance.id = id;
            instance.mask = rt::kMaskOpaque | rt::kMaskEarly | (cut.cutout ? rt::kMaskCutout : rt::kMaskSolid);
            instance.kind = cut.cutout ? rt::kKindCutout : 0u;
            rt_->frame_cutouts += cut.cutout ? 1u : 0u;
            instances.push_back(instance);
            count_set(item);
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
// it. The light a face square to it takes and the lighting sky's are the key light's colour and the ambient as the raster
// sums them.
void RenderCore::rt_sun(const NebulaFrameList& list, const NebulaFramePass& pass, std::uint32_t key_set, const Affine34& view_now,
                        core::RtFrameInput& in) {
    (void)pass;
    // The stage's row (rt_stages.tsv): which sun it has, and its gains.
    const std::uint32_t stage_hash = core::rt_stage_now();
    const core::RtStage& stage = core::rt_stage_row(stage_hash);
    using Sun = core::RtStage::Sun;
    float toward[3]{};
    bool found = false;
    const char* source = "none";
    if (stage.sun == Sun::Fixed) {
        // A direction in the stage's world: turned into the eye's.
        for (unsigned r = 0; r < 3u; ++r) {
            toward[r] = view_now[r * 4u] * stage.direction[0] + view_now[r * 4u + 1u] * stage.direction[1] +
                        view_now[r * 4u + 2u] * stage.direction[2];
        }
        found = true;
        source = "the stage's row";
    }
    NebulaRtSignals signals{};
    if ((stage.sun == Sun::Auto || stage.sun == Sun::Object) && galaxy::rt_game_read(&signals)) {
        for (std::uint32_t l = 0; l < signals.light_count && l < NEBULA_RT_MAX_LIGHTS && !found; ++l) {
            if (signals.lights[l].kind == NEBULA_RT_LIGHT_SUN) {
                affine_transform_point(view_now, signals.lights[l].position, toward);
                found = true;
                source = "the game's sun";
            }
        }
    }
    if (!found && (stage.sun == Sun::Auto || stage.sun == Sun::Key) && key_set != NEBULA_NONE32 && list.light_sets[key_set].count != 0u) {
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
        in.sun[3] = stage.sun_size;
    }
    // The light the raster gives the scene's lit faces (GX's channel: ambient + key x facing, program.hlsli light_term):
    // the key light's colour (0-255 in the list) and the ambient its draws read (0-1), channel by channel; the factor's
    // ratio is that light with the traced visibility over it without. A set without both keeps the even shares.
    float key_light[3]{}, ambient_light[3]{};
    bool stage_named = false;
    if (key_set != NEBULA_NONE32 && list.light_sets[key_set].count != 0u && rt_->frame_set_ambient[key_set] != NEBULA_NONE32) {
        const NebulaFrameLight& key = list.lights[list.light_sets[key_set].first];
        const float* ambient = list.ambients[std::size_t{rt_->frame_set_ambient[key_set]} * 2u];
        float key_sum = 0.0f, ambient_sum = 0.0f;
        for (int c = 0; c < 3; ++c) {
            key_light[c] = std::isfinite(key.color[c]) ? std::clamp(key.color[c] / 255.0f, 0.0f, 4.0f) : 0.0f;
            ambient_light[c] = std::isfinite(ambient[c]) ? std::clamp(ambient[c], 0.0f, 4.0f) : 0.0f;
            key_sum += key_light[c];
            ambient_sum += ambient_light[c];
        }
        stage_named = key_sum > 0.02f;
    }
    for (int c = 0; c < 3; ++c) {
        in.sun_light[c] = (stage_named ? key_light[c] : kRtSunShare) * stage.sun_gain;
        in.sky_light[c] = (stage_named ? ambient_light[c] : 1.0f - kRtSunShare) * stage.ambient_gain;
    }
    in.water_clear = stage.water_clear;
    if (stage_hash != rt_->stage_told) {
        rt_->stage_told = stage_hash;
        std::fprintf(stderr, "[rt] the stage %08x: %s (sun %u, gains %.2f %.2f, exposure %.0f to %.0f lux, water clear %.0f)\n",
                     static_cast<unsigned>(stage_hash), &stage != &core::kRtStageDefaults ? "its row" : "the defaults",
                     static_cast<unsigned>(stage.sun), static_cast<double>(stage.sun_gain), static_cast<double>(stage.ambient_gain),
                     static_cast<double>(stage.exposure_low), static_cast<double>(stage.exposure_high),
                     static_cast<double>(stage.water_clear));
    }
    if (stage_named != rt_->stage_light_told) {
        rt_->stage_light_told = stage_named;
        std::fprintf(stderr, "[rt] the light's shares: %s (key %.2f %.2f %.2f, ambient %.2f %.2f %.2f)\n",
                     stage_named ? "the key light and the ambient its draws read" : "even (no key light named)",
                     static_cast<double>(in.sun_light[0]), static_cast<double>(in.sun_light[1]), static_cast<double>(in.sun_light[2]),
                     static_cast<double>(in.sky_light[0]), static_cast<double>(in.sky_light[1]), static_cast<double>(in.sky_light[2]));
    }
    if (source != rt_->sun_told) {
        rt_->sun_told = source;
        std::fprintf(stderr, "[rt] the traced sun: %s\n", source);
    }
}

}  // namespace galaxy::render

#endif  // NEBULA_RT_HOST
