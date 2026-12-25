// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RtWalk (rt_walk.h): ray tracing's frame graph. Nothing here runs, allocates or calls the back end unless rt_active().
#include "render/core/rt_walk.h"
#include "render/core/frame_core.h"
#include "render/core/rt_paint.h"

#include "galaxy/benchmark.h"
#include "galaxy/game_step.h"
#include "galaxy/launch_args.h"
#include "render/rt/rt_blue_noise.inc"
#include "galaxy/render/pbr/surface_closure.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace galaxy::render::core {

namespace {

using rt::ImageFormat;

// By RtRes. A `Before` resource is its name's pair, so it has no image of its own.
constexpr RtResInfo kInfo[kRtResCount] = {
    {"none", ImageFormat::Rgba8, RtSize::Full, false},
    {"Nebula RT Item Map", ImageFormat::Rg32ui, RtSize::Full, false},
    {"Nebula RT Guide", ImageFormat::Rgba16f, RtSize::Full, true},
    {"guide-before", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Normal", ImageFormat::Rgba16f, RtSize::Full, true},
    {"normal-before", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Motion", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Material", ImageFormat::Rgba8, RtSize::Full, false},
    {"Nebula RT Base", ImageFormat::Rgba8, RtSize::Full, false},
    {"Nebula RT Surface Groups", ImageFormat::R32ui, RtSize::Groups, false},
    {"Nebula RT Sun Raw", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Sun", ImageFormat::Rgba8, RtSize::Full, false},
    {"Nebula RT Lights Raw", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Reservoirs", ImageFormat::Rgba16f, RtSize::Full, true},
    {"reservoirs-before", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Lights Spec", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Lights Whole", ImageFormat::Rg16f, RtSize::Full, true},
    {"lights-whole-before", ImageFormat::Rg16f, RtSize::Full, false},
    {"Nebula RT Line Tiles", ImageFormat::Rg32ui, RtSize::Blocks, false},
    {"Nebula RT Line Light", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Line Shine", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Line Pick", ImageFormat::Rgba32ui, RtSize::Full, false},
    {"Nebula RT Line Try", ImageFormat::Rg32ui, RtSize::Full, false},
    {"Nebula RT GI Reservoirs", ImageFormat::Rgba32ui, RtSize::Full, true},
    {"gi-reservoirs-before", ImageFormat::Rgba32ui, RtSize::Full, false},
    {"Nebula RT GI Weights", ImageFormat::Rgba16f, RtSize::Full, true},
    {"gi-weights-before", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Indirect Raw", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Light Seen", ImageFormat::R32ui, RtSize::Full, true},
    {"light-seen-before", ImageFormat::R32ui, RtSize::Full, false},
    {"Nebula RT Lamps Held", ImageFormat::R32ui, RtSize::Full, false},
    {"Nebula RT Shine Held", ImageFormat::R32ui, RtSize::Full, false},
    {"Nebula RT Bounce Held", ImageFormat::R32ui, RtSize::Full, false},
    {"Nebula RT Mirror Held", ImageFormat::R32ui, RtSize::Full, false},
    {"Nebula RT Reflect Raw", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Reflect Hit Info", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Reflect Hits", ImageFormat::Rgba32ui, RtSize::Full, false},
    {"Nebula RT Reflect Order", ImageFormat::R32ui, RtSize::Blocks, false},
    {"Nebula RT Indirect Hits", ImageFormat::Rgba32ui, RtSize::Full, false},
    {"Nebula RT Indirect Order", ImageFormat::R32ui, RtSize::Blocks, false},
    {"Nebula RT Denoiser View Z", ImageFormat::R32f, RtSize::Full, false},
    {"Nebula RT Denoiser Surface", ImageFormat::Rgb10a2, RtSize::Full, false},
    {"Nebula RT Denoiser Motion", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Denoiser Diffuse", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Denoiser Specular", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Denoiser Diffuse Trust", ImageFormat::R8, RtSize::Full, false},
    {"Nebula RT Denoiser Specular Trust", ImageFormat::R8, RtSize::Full, false},
    {"Nebula RT Denoiser Soft Edge", ImageFormat::R16f, RtSize::Full, false},
    {"Nebula RT Denoiser Shade", ImageFormat::Rgba8, RtSize::Full, false},
    {"Nebula RT Denoiser Shown", ImageFormat::Rgba8, RtSize::Full, false},
    {"Nebula RT Diffuse Out", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Specular Out", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Mirror", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Blue Noise", ImageFormat::Rgba8, RtSize::Noise, false},
    {"Nebula RT Factor", ImageFormat::R32ui, RtSize::Full, false},
    {"Nebula RT Added", ImageFormat::R32ui, RtSize::Full, false},
    {"Nebula RT Reference Mean A", ImageFormat::Rgba32f, RtSize::Reference, false},
    {"Nebula RT Reference Mean B", ImageFormat::Rgba32f, RtSize::Reference, false},
    {"Nebula RT Paths V", ImageFormat::Rgba32f, RtSize::Reference, true},
    {"paths-v-before", ImageFormat::Rgba32f, RtSize::Reference, false},
    {"Nebula RT Paths D", ImageFormat::Rgba32f, RtSize::Reference, true},
    {"paths-d-before", ImageFormat::Rgba32f, RtSize::Reference, false},
    {"Nebula RT Paths I", ImageFormat::Rgba32f, RtSize::Reference, true},
    {"paths-i-before", ImageFormat::Rgba32f, RtSize::Reference, false},
    {"Nebula RT Paths R", ImageFormat::Rgba32f, RtSize::Reference, true},
    {"paths-r-before", ImageFormat::Rgba32f, RtSize::Reference, false},
    {"Nebula RT Paths T", ImageFormat::Rgba32f, RtSize::Reference, true},
    {"paths-t-before", ImageFormat::Rgba32f, RtSize::Reference, false},
    {"Nebula RT Guide Diffuse", ImageFormat::Rgba16f, RtSize::Guides, false},  // linear half floats (audit 05 R6)
    {"Nebula RT Guide Specular", ImageFormat::Rgba16f, RtSize::Guides, false},
    {"Nebula RT Guide Normal Roughness", ImageFormat::Rgba16f, RtSize::Guides, false},
    {"Nebula RT Guide Hit", ImageFormat::R16f, RtSize::Guides, false},
    {"Nebula RT Guide Diffuse Hit", ImageFormat::R16f, RtSize::Guides, false},
    {"Nebula RT Guide Specular Motion", ImageFormat::Rg16f, RtSize::Guides, false},
    {"Nebula RT Guide Roughness", ImageFormat::R16f, RtSize::Guides, false},
    {"Nebula RT Clear Item Map", ImageFormat::Rg32ui, RtSize::Full, false},
    {"Nebula RT Clear Tiles", ImageFormat::R32ui, RtSize::ClearTiles, false},
    {"Nebula RT Clear Guide", ImageFormat::Rgba16f, RtSize::Full, true},
    {"clear-guide-before", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Clear Normal", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Clear Motion", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Clear Material", ImageFormat::Rgba8, RtSize::Full, false},
    {"Nebula RT Clear Base", ImageFormat::Rgba8, RtSize::Full, false},
    {"Nebula RT Clear Layer Item", ImageFormat::Rg16f, RtSize::Full, false},
    {"Nebula RT Clear Shape", ImageFormat::Rg16f, RtSize::Full, false},
    {"Nebula RT Clear Sun Raw", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Clear Sun Soft Rows", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Clear Sun Soft", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Transmit", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Clear", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Clear Average", ImageFormat::Rgba16f, RtSize::Full, true},
    {"clear-average-before", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Clear Shown", ImageFormat::Rgba16f, RtSize::Full, false},
    {"Nebula RT Clear Mirror Way", ImageFormat::R16f, RtSize::Full, false},
    {"Nebula RT Volume", ImageFormat::Rgba16f, RtSize::Froxel, true},
    {"volume-before", ImageFormat::Rgba16f, RtSize::Froxel, false},
    {"Nebula RT Volume Lights", ImageFormat::Rgba16f, RtSize::Froxel, true},
    {"volume-lights-before", ImageFormat::Rgba16f, RtSize::Froxel, false},
    {"Nebula RT Scatter", ImageFormat::Rgba16f, RtSize::Froxel, false},
};

constexpr bool is_before(RtRes res) noexcept { return rt_res_base(res) != res; }
// An image only the clear layer's or the air's passes write. Their histories are read only where the walk before wrote them (clear_before_,
// volume_before_), so a new one takes nothing from the rest of the picture.
constexpr bool of_a_layer(RtRes res) noexcept {
    bool layer = false;
    for (const RtNode& node : kRtNodes) {
        for (const RtRes write : node.writes) {
            if (write == res && !node.clear && !node.volume) {
                return false;
            }
            layer = layer || write == res;
        }
    }
    return layer;
}

// The node of kRtNodes named `name` (each name is one node's).
constexpr std::size_t node_named(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kRtNodeCount; ++i) {
        if (kRtNodes[i].name == name) {
            return i;
        }
    }
    return kRtNodeCount;
}
constexpr std::size_t kNodeSun = node_named("sun");
constexpr std::size_t kNodeAccumulateFirst = node_named("accumulate-first");
constexpr std::size_t kNodeAccumulate = node_named("accumulate");
constexpr std::size_t kNodeAccumulateBack = node_named("accumulate-back");
constexpr std::size_t kNodeSharcClear = node_named("sharc-clear");
constexpr std::size_t kNodeSharcResolve = node_named("sharc-resolve");
static_assert(kRtTimedCount <= rt::kTimedPasses, "every node of the frame graph, and each extra stretch, has a timed stretch of its own");
static_assert(kNodeSun < kRtNodeCount && kNodeAccumulateFirst < kRtNodeCount && kNodeAccumulate < kRtNodeCount &&
              kNodeAccumulateBack < kRtNodeCount && kNodeSharcClear < kRtNodeCount);

// The bounce light's modes (rt_indirect.hlsl g_pass.y) by its part's level (rt_frame.hlsli rt_part): medium one bounce with ReSTIR GI, high the
// grid's lights shadowed and the light the screen had. (Low is the sky alone, a pass of its own: rt_indirect_sky.hlsl.)
constexpr std::uint32_t kIndirectMedium = 1u, kIndirectHigh = 2u;
// The sun's and the lights' parts (rt_frame.hlsli kPartSun, kPartLights): off, the passes are not planned.
constexpr std::uint32_t sun_level(std::uint32_t parts) noexcept { return parts & 3u; }
constexpr std::uint32_t lights_level(std::uint32_t parts) noexcept { return parts >> 2u & 3u; }
constexpr std::uint32_t kPartIndirect = 2u;  // rt_frame.hlsli kPartIndirect
constexpr float kSharcNearCell = 15.0f;  // rt_frame.hlsli g_sharc_anchor.w
constexpr std::uint32_t indirect_level(std::uint32_t parts) noexcept { return parts >> (kPartIndirect * 2u) & 3u; }
// The reflections' part (rt_frame.hlsli kPartReflect): off, or traced; High (3) every reflecting class up to roughness
// 0.7 with the lamps shadowed at hits, below it to 0.55 and 0.35 at half the pixels a frame (rt_reflect.hlsl g_pass.y).
constexpr std::uint32_t kPartReflect = 3u;
constexpr std::uint32_t reflect_level(std::uint32_t parts) noexcept { return parts >> (kPartReflect * 2u) & 3u; }
// The clear layer's part (rt_frame.hlsli kPartTransmit): off, or water and glass traced (rt_transmit.hlsl, rt_clear.hlsl).
constexpr std::uint32_t kPartTransmit = 4u;
constexpr std::uint32_t transmit_level(std::uint32_t parts) noexcept { return parts >> (kPartTransmit * 2u) & 3u; }

// The light volume's part (rt_frame.hlsli kPartVolume): off, or the air traced (rt_volume.hlsl g_pass.y 2 Low, 0
// Medium, 1 High).
constexpr std::uint32_t kPartVolume = 5u;
// Where a kind's groups lie in the clear tiles' counts, by what a group covers: 16 x 16 pixels (0), 16 x 8 (1), 8 x 8 (2).
constexpr std::uint32_t tile_groups(RtClearTiles kind, std::uint32_t form) noexcept {
    return static_cast<std::uint32_t>(kind) * kRtTileCountBytes + 4u + form * 12u;
}
constexpr std::uint32_t volume_level(std::uint32_t parts) noexcept { return parts >> (kPartVolume * 2u) & 3u; }
constexpr std::uint32_t volume_preset(std::uint32_t level) noexcept { return level >= 3u ? 1u : level == 2u ? 0u : 2u; }

// A node of the reference picture's plan: its own, and the ones it shares with the real-time graph before the filter.
constexpr bool in_reference(const RtNode& node) noexcept {
    return node.reference ||
           (!node.clear && !node.denoised && (node.shader == RtShader::PrimaryVis || node.shader == RtShader::Surface || node.shader == RtShader::Sun));
}

// A node of the path-traced reference's plan: its own, the surfaces before them and the real-time composite after (the
// specular picture, the apply: the means stand in for the denoised images); the clear layer's sun and colour,
// and the radiance cache its colour's mirror ray ends in (rt_plan takes the clear layer's only with water or glass).
constexpr bool in_paths(const RtNode& node) noexcept {
    if (node.guides || node.raw || node.denoised) {
        return false;
    }
    return node.paths || (!node.reference && (node.shader == RtShader::PrimaryVis || node.shader == RtShader::Surface)) ||
           (node.clear && (node.shader == RtShader::Sun || node.shader == RtShader::SunSoft || node.shader == RtShader::Clear)) || node.shader == RtShader::SharcClear ||
           node.shader == RtShader::SharcUpdate || node.shader == RtShader::SharcResolve || node.shader == RtShader::ReflectOut ||
           (node.shader == RtShader::Apply && !node.reference) || node.shader == RtShader::Scatter;
}

// The glowing lines' nodes (rt_lines.hlsli): planned on a frame with a line alone.
constexpr bool for_lines(const RtNode& node) noexcept { return node.shader == RtShader::Lines || node.shader == RtShader::LineLight || node.shader == RtShader::LineShine; }
// The game's lamps' nodes (rt_lights.hlsl), the lines' with them: planned on a frame with emitters alone.
constexpr bool for_lamps(const RtNode& node) noexcept { return node.shader == RtShader::Lights || for_lines(node); }
// The sun's rays over the opaque layer (the real-time graph's; the clear layer's sun pass stays, its shader
// writing an unshadowed V with the part off).
constexpr bool sun_rays(const RtNode& node) noexcept { return !node.clear && !node.reference && !node.paths && node.shader == RtShader::Sun; }

// The built-in denoiser's own pass over the sun's shadow: none where the sun's part is off.
constexpr bool node_writes_sun(const RtNode& node) noexcept { return node.shader == kRtByPlugin && node.writes[0] == RtRes::SunOut; }

// A signal's measure or view (rt_signals.hlsl, kRtNodes' signal-*), where the passes that make the signal are in the plan.
constexpr bool signal_made(const RtNode& node, const RtPlan& plan) noexcept {
    switch (node.step) {
    case 1u: return plan.sun;
    case 2u: case 3u: return plan.lamps;
    case 4u: return plan.reflect;
    case 5u: return plan.indirect;
    case 7u: return plan.clear;
    case 8u: return plan.volume;
    default: return true;
    }
}

unsigned ceil_div(unsigned a, unsigned b) noexcept { return (a + b - 1u) / b; }

// The instance pass's own constants (rt_instances.hlsl InstanceConstants).
struct InstanceConstants {
    std::uint32_t count[4];
    float view[3][4];  // the eye from the world: the transform of an instance placed from the view (a skinned draw)
    std::uint32_t form[4];  // x: the back end's rt::InstanceForm (the layout and stride of what the pass writes)
};

// The skin pass's constants (rt_skin.hlsl SkinConstants).
struct SkinConstants {
    std::uint32_t at[4];   // bytes: the first position, the first matrix number, the block's first row, the first output
    std::uint32_t count[4];
    float root[3][4];      // the root's space from the eye's: here the world's, so the posed vertices are the world's
};

}  // namespace

bool rt_view_held(const RtFrameInput& in) noexcept {
    // The eye's farthest coordinate: a still view's move, the view times the inverse of the same view in floats, keeps
    // up to 2.4e-7 of the eye's distance from the world's origin (1e-4 alone held no still view past ~1000 units, so the
    // path tracer's means started again every frame at 16 paths and the radiance cache aged under a still view).
    float away = 0.0f;
    for (int r = 0; r < 3; ++r) {
        away = std::max(away, std::fabs(in.world_from_eye[r][3]));
    }
    const float moved_most = 1e-4f + 1e-6f * away;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float most = c == 3 ? moved_most : 1e-4f;
            if (!(std::fabs(in.eye_from_before[r][c] - (r == c ? 1.0f : 0.0f)) <= most)) {
                return false;
            }
        }
    }
    return true;
}

float rt_frame_interval_mean(float mean, float interval) noexcept {
    if (!(interval > 0.0f) || !(interval <= kRtIntervalLongest)) {
        return mean;
    }
    return mean > 0.0f ? mean + (interval - mean) * 0.1f : interval;
}

float rt_history_scale_of(float mean_interval) noexcept {
    if (!(mean_interval > 0.0f)) {
        return 1.0f;
    }
    return std::clamp(1.0f / (60.0f * mean_interval), 0.5f, 4.0f);
}

float rt_stage_seconds(std::uint32_t steps_before, std::uint32_t steps, float t) noexcept {
    const std::uint32_t from = std::min(steps_before, steps);  // a new stage's list counts from its own start
    const double at = static_cast<double>(from) + static_cast<double>(steps - from) * static_cast<double>(std::clamp(t, 0.0f, 1.0f));
    return static_cast<float>(std::fmod(at / kGameStepRate, 3600.0));
}

void rt_sky_axis_step(RtSkyAxis& axis, std::uint32_t stage, std::uint32_t world_steps, const float (&up)[3]) noexcept {
    if (stage != axis.stage) {
        axis = RtSkyAxis{};
        axis.stage = stage;
        axis.steps = world_steps;
    }
    axis.gone = world_steps < axis.steps ? world_steps : axis.gone + (world_steps - axis.steps);  // fewer: the world began anew
    axis.steps = world_steps;
    const float size = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (axis.held || !(size > 0.5f) || !std::isfinite(size)) {
        return;
    }
    for (unsigned c = 0; c < 3u; ++c) {
        axis.way[c] = up[c] / size;
    }
    axis.held = axis.gone >= kRtSkyAxisSteps;
}

RtEyeMotion rt_eye_motion(const Affine34& view_now, const Affine34& view_before, bool before_known) noexcept {
    RtEyeMotion motion;
    Affine34 world_from_before{}, world_from_eye{};
    if (before_known && affine_inverse(view_before, world_from_before) && affine_inverse(view_now, world_from_eye)) {
        motion.eye_from_before = affine_multiply(view_now, world_from_before);
        motion.before_from_eye = affine_multiply(view_before, world_from_eye);
    }
    return motion;
}

void RtBlockNumbers::take(const NebulaFrameList& list, std::uint32_t serial, std::uint32_t stage) {
    if (serial == serial_) {
        return;  // the same list drawn again
    }
    serial_ = serial;
    if (stage != stage_) {
        stage_ = stage;
        objects_.clear();
    }
    of.resize(list.block_count);
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const NebulaFrameBlock& block = list.blocks[b];
        const std::uint32_t role = block.camera < list.camera_count ? list.cameras[block.camera].role : NEBULA_CAMERA_ROLE_COUNT;
        Object& object = objects_[rt_lamp_id(block.slot, block.joint_count, block.model, block.calc_mode | role << 8u)];
        if (object.seen != serial) {
            object.seen = serial;
            object.taken = 0u;
        }
        if (object.taken == object.numbers.size()) {
            object.numbers.push_back(next_++ % kCount);
        }
        of[b] = object.numbers[object.taken++];
    }
    if (serial % kKeptLists == 0u) {
        std::erase_if(objects_, [&](const auto& object) { return object.second.seen + kKeptLists < serial; });
    }
}

bool rt_view_held_since(const float (&began)[3][4], const RtFrameInput& in) noexcept {
    const float pixel = std::fabs(in.ray[0]);
    if (!(pixel > 0.0f) || !std::isfinite(pixel)) {
        return false;  // no pixel's angle known: never held
    }
    float away = 0.0f;
    for (int r = 0; r < 3; ++r) {
        away = std::max(away, std::fabs(in.world_from_eye[r][3]));
    }
    const float turned_most = kRtPathsHeldShare * pixel;
    const float moved_most = kRtPathsHeldShare * pixel * kRtPathsNearest + 1e-6f * away;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float most = c == 3 ? moved_most : turned_most;
            if (!(std::fabs(in.world_from_eye[r][c] - began[r][c]) <= most)) {
                return false;
            }
        }
    }
    return true;
}

const RtResInfo& rt_res_info(RtRes res) noexcept { return kInfo[static_cast<std::size_t>(res)]; }

bool RtWalk::reactive(const RtReactiveInput& in) {
    if (!rt::rt_active() || !backend_.started() || in.frame_index != reactive_frame_ || in.commands == nullptr ||
        in.mask.texture == nullptr || !in.allocate) {
        return false;
    }
    reactive_frame_ = ~std::uint64_t{0};
    const RtUpload pass = in.allocate(256u, 256u);
    if (pass.cpu == nullptr) {
        return false;
    }
    RtPassConstants pc{};
    pc.pass[3] = reactive_bits_;
    pc.value[0][0] = reactive_clear_;
    std::memcpy(pass.cpu, &pc, sizeof(pc));
    rt::PassBinds binds = reactive_binds_;
    binds.pass_constants = {pass.gpu, 256u};
    binds.write_texture = in.mask;
    backend_.begin(in.commands, in.frame_slot, in.descriptors);
    const bool done = backend_.dispatch(RtShader::Reactive, binds, ceil_div(reactive_size_[0], 8u), ceil_div(reactive_size_[1], 8u));
    backend_.end();
    if (done && !reactive_told_) {
        reactive_told_ = true;
        std::fprintf(stderr, "[rt] frame %llu: the reactive mask takes the traced light's changes (lamps %u, reflections %u, falling water %u)\n",
                     static_cast<unsigned long long>(in.frame_index), (reactive_bits_ & 4u) != 0u ? 1u : 0u, reactive_bits_ & 1u,
                     (reactive_bits_ & 2u) != 0u ? 1u : 0u);
    }
    return done;
}

bool RtWalk::light_image(LightImage& image, unsigned width, unsigned height, const char* name, std::uint64_t frame_index) {
    if (image.image != rt::kNoImage && image.width == width && image.height == height) {
        return true;
    }
    if (image.image != rt::kNoImage) {
        retired_.emplace_back(frame_index, image.image);
    }
    image = {backend_.make_image(rt::ImageFormat::Rgba16f, width, height, name), width, height};
    return image.image != rt::kNoImage;
}

void RtWalk::free_light_images(std::uint64_t frame_index) noexcept {
    for (LightImage& image : light_images_) {
        if (image.image != rt::kNoImage) {
            retired_.emplace_back(frame_index, image.image);
        }
        image = {};
    }
}

bool RtWalk::light_pass(const RtLightInput& in, bool back, const rt::PassBinds& images, unsigned width, unsigned height) {
    const RtUpload pass = in.allocate(256u, 256u);
    if (pass.cpu == nullptr) {
        return false;
    }
    RtPassConstants pc{};
    pc.pass[0] = back ? 1u : 0u;
    pc.pass[1] = (in.scene.wide ? 1u : 0u) | (!back && images.reads[1] != rt::kNoImage ? 2u : 0u) |
                 (!back && images.writes[1] != rt::kNoImage ? 8u : 0u);
    pc.pass[2] = width;
    pc.pass[3] = height;
    std::memcpy(pass.cpu, &pc, sizeof(pc));
    rt::PassBinds binds = images;
    binds.pass_constants = {pass.gpu, 256u};
    return backend_.dispatch(RtShader::LightBoundary, binds, ceil_div(width, 8u), ceil_div(height, 8u));
}

bool RtWalk::light_to_denoiser(const RtLightInput& in, rt::DenoiseGuides& guides) {
    guides.light = guides.light_out = nullptr;
    const rt::ScenePicture& scene = in.scene;
    if (!rt::rt_active() || !backend_.started() || in.commands == nullptr || scene.picture.texture == nullptr || !in.allocate ||
        scene.width == 0u || scene.height == 0u || scene.width > scene.image_width || scene.height > scene.image_height ||
        scene.output_width == 0u || scene.output_height == 0u) {
        return false;
    }
    if (!light_image(light_images_[0], scene.image_width, scene.image_height, "rt light to denoise", in.frame_index) ||
        !light_image(light_images_[1], scene.output_width, scene.output_height, "rt light denoised", in.frame_index)) {
        return false;
    }
    backend_.begin(in.commands, in.frame_slot, in.descriptors);
    rt::PassBinds binds{};
    binds.textures[0] = scene.picture;
    const bool traced = traced_frame_ == in.frame_index && traced_[0] != rt::kNoImage;  // the tracer's part of the picture
    binds.reads[0] = traced_[0];
    binds.reads[1] = traced_[1];
    binds.writes[0] = light_images_[0].image;
    binds.writes[1] = traced_[2];  // the guides' diffuse albedo: the open sky's is what stands in the picture there
    const bool done = traced && light_pass(in, false, binds, scene.width, scene.height);
    if (traced && traced_[2] != rt::kNoImage) {
        guides.diffuse_albedo = backend_.image_to_sample(traced_[2]);  // back in the use the guides are handed over in
    }
    if (done) {
        guides.light = backend_.image_to_sample(light_images_[0].image);
        guides.light_out = backend_.image_to_write(light_images_[1].image);
    }
    backend_.end();
    if (guides.light == nullptr || guides.light_out == nullptr) {
        guides.light = guides.light_out = nullptr;
        return false;
    }
    return true;
}

bool RtWalk::light_to_scene(const RtLightInput& in) {
    const rt::ScenePicture& scene = in.scene;
    if (!backend_.started() || in.commands == nullptr || scene.picture.texture == nullptr || !in.allocate ||
        light_images_[1].image == rt::kNoImage || scene.width > light_images_[1].width || scene.height > light_images_[1].height) {
        return false;
    }
    backend_.begin(in.commands, in.frame_slot, in.descriptors);
    rt::PassBinds binds{};
    binds.textures[0] = backend_.image_to_read(light_images_[1].image);
    binds.write_texture = scene.picture;
    const bool done = binds.textures[0].texture != nullptr && light_pass(in, true, binds, scene.width, scene.height);
    backend_.end();
    return done;
}

RtPlan rt_plan(const RtPlanInput& in) noexcept {
    RtPlan plan;
    if (!rt::rt_active() && !rt::rt_warming()) {  // the warming asks for the first traced frame's plan before it is active
        plan.why = "ray tracing is not active";
        return plan;
    }
    if (!in.depth) {
        plan.why = "the renderer gives no scene depth";
    } else if (!in.rows) {
        plan.why = "the frame has no rows on the graphics card (the compose pass did not run)";
    } else if (!in.scene) {
        plan.why = "the scene has no instance with a structure (nothing drawn, or its meshes wait for their builds)";
    }
    if (plan.why != nullptr) {
        return plan;
    }
    if (in.paths) {
        plan.paths = true;
        plan.clear = in.clear;
        // The air too where the stage has it: the reference's own light in it (rt_volume_ref.hlsl), integrated as in real
        // time; without, a hazy stage's real time was measured against a picture with no air at all (RTQA-027).
        plan.volume = in.volume;
        for (std::size_t i = 0; i < kRtNodeCount; ++i) {
            if (in_paths(kRtNodes[i]) && (!kRtNodes[i].clear || plan.clear) && (!kRtNodes[i].volume || plan.volume)) {
                plan.nodes[plan.count++] = static_cast<std::uint8_t>(i);
            }
        }
        return plan;
    }
    plan.reference = in.reference;
    plan.lamps = in.lamps && !in.reference;
    plan.lines = plan.lamps && in.lines;
    // Each part on its own: reflections, the clear layer and the air shade what their rays meet with the shading frame
    // and the radiance cache, which run for whichever of them is on (not only with the sky and bounce light).
    plan.indirect = in.indirect && !in.reference;
    plan.reflect = in.reflect && !in.reference;
    plan.clear = in.clear && !in.reference;
    plan.volume = in.volume && !in.reference;
    plan.sun = in.sun || in.reference;
    plan.cache = plan.indirect || plan.reflect || plan.clear;
    plan.guides = in.guides && !in.reference;
    plan.roughness_apart = plan.guides && in.roughness_apart;
    plan.raw = plan.guides;
    plan.denoised = !plan.guides && !in.reference;
    if (plan.denoised && !in.denoiser) {
        plan = {};
        plan.why = "no denoiser is installed";
        return plan;
    }
    plan.preset = in.preset;
    plan.shows = plan.denoised && in.signal == kRtSignalDenoiser;
    for (std::size_t i = 0; i < kRtNodeCount; ++i) {
        if (for_lines(kRtNodes[i]) ? !plan.lines : for_lamps(kRtNodes[i]) && !plan.lamps) {
            continue;
        }
        if (kRtNodes[i].indirect && !rt_keeps_cache(kRtNodes[i]) && (kRtNodes[i].shader == RtShader::IndirectSky) == in.bounce) {
            continue;  // Low's sky light in one pass, or the bounce in three
        }
        if (kRtNodes[i].shader == RtShader::RawHold && !(plan.lamps || plan.indirect || plan.reflect)) {
            continue;  // no signal was traced
        }
        if (plan.raw ? rt_takes_denoised(kRtNodes[i]) : kRtNodes[i].raw) {
            continue;  // the composite of the raw signals, or of the denoised ones
        }
        if (kRtNodes[i].denoised ? !plan.denoised || (node_writes_sun(kRtNodes[i]) && !plan.sun) : plan.denoised && sun_rays(kRtNodes[i])) {
            continue;  // the built-in denoiser's, and the sun's rays that go with it
        }
        const bool cache_node = rt_keeps_cache(kRtNodes[i]);
        if ((cache_node ? !plan.cache : kRtNodes[i].indirect && !plan.indirect) || (kRtNodes[i].reflect && !plan.reflect) ||
            (kRtNodes[i].clear && !plan.clear) || (kRtNodes[i].volume && !plan.volume) || (sun_rays(kRtNodes[i]) && !plan.sun)) {
            continue;
        }
        if (kRtNodes[i].paths || (kRtNodes[i].guides && !plan.guides)) {
            continue;
        }
        if (rt_shows_signal(kRtNodes[i]) && ((!(in.signals && !kRtNodes[i].denoised) && in.signal != kRtNodes[i].step) || !signal_made(kRtNodes[i], plan))) {
            continue;
        }
        if (in.reference ? in_reference(kRtNodes[i]) : !kRtNodes[i].reference) {
            plan.nodes[plan.count++] = static_cast<std::uint8_t>(i);
        }
    }
    return plan;
}

namespace {

// The image a read binds: a `Before` is its pair's other image, but where the resource keeps no pair it is the
// resource's one image (RtWalk::image).
RtRes bound_image(RtRes res) noexcept {
    const RtRes base = rt_res_base(res);
    return base != res && !rt_res_info(base).history ? base : res;
}
bool node_writes(const RtNode& node, RtRes res) noexcept {
    return res != RtRes::None && std::find(std::begin(node.writes), std::end(node.writes), res) != std::end(node.writes);
}
bool node_reads(const RtNode& node, RtRes res) noexcept {
    if (res == RtRes::None) {
        return false;
    }
    for (const RtRes read : node.reads) {
        if (read != RtRes::None && bound_image(read) == res) {
            return true;
        }
    }
    return false;
}
// A pass whose groups cast rays: some of them end long after the others.
bool casts_rays(RtShader shader) noexcept {
    switch (shader) {
        case RtShader::PrimaryVis:
        case RtShader::Sun:
        case RtShader::LineLight:
        case RtShader::LineShine:
        case RtShader::Lights:
        case RtShader::SharcUpdate:
        case RtShader::IndirectSky:
        case RtShader::IndirectTrace:
        case RtShader::Indirect:
        case RtShader::ReflectTrace:
        case RtShader::Reflect:
        case RtShader::Volume:
        case RtShader::Transmit:
        case RtShader::Clear:
            return true;
        default:
            return false;
    }
}

}  // namespace

bool rt_node_needs(const RtNode& later, const RtNode& earlier) noexcept {
    // The visibility buffers (t6): the opaque layer's for every node after it, the clear layer's for the clear nodes.
    if (earlier.shader == RtShader::PrimaryVis && (!earlier.clear || later.clear)) {
        return true;
    }
    for (const RtRes read : later.reads) {
        if (read != RtRes::None && (!is_before(read) || bound_image(read) != read) && node_writes(earlier, bound_image(read))) {
            return true;  // it reads what the earlier one writes
        }
    }
    for (const RtRes write : later.writes) {
        if (write != RtRes::None && (node_reads(earlier, write) || node_writes(earlier, write))) {
            return true;  // it writes what the earlier one reads or writes
        }
    }
    return later.cache != RtCache::None && earlier.cache != RtCache::None &&
           (later.cache == RtCache::Write || earlier.cache == RtCache::Write);  // the radiance cache (RtCache)
}

RtSchedule rt_schedule(const RtPlan& plan) noexcept {
    RtSchedule schedule;
    std::array<std::uint8_t, kRtNodeCount> level{};
    for (std::uint32_t j = 0; j < plan.count && j < kRtNodeCount; ++j) {
        std::uint8_t at = 0u;
        for (std::uint32_t i = 0; i < j; ++i) {
            if (rt_node_needs(kRtNodes[plan.nodes[j]], kRtNodes[plan.nodes[i]])) {
                at = std::max<std::uint8_t>(at, static_cast<std::uint8_t>(level[i] + 1u));
            }
        }
        level[j] = at;
        schedule.levels = std::max<std::uint32_t>(schedule.levels, at + 1u);
    }
    // The levels the nodes aside run beside (RtSchedule): from past the last other node one of them needs, to the first other that needs one.
    std::uint32_t from = 0u, to = schedule.levels;
    for (std::uint32_t j = 0; j < plan.count && j < kRtNodeCount; ++j) {
        const RtNode& later = kRtNodes[plan.nodes[j]];
        for (std::uint32_t i = 0; i < j; ++i) {
            const RtNode& earlier = kRtNodes[plan.nodes[i]];
            if (rt_runs_aside(later) != rt_runs_aside(earlier) && rt_node_needs(later, earlier)) {
                from = rt_runs_aside(later) ? std::max(from, level[i] + 1u) : from;
                to = rt_runs_aside(later) ? to : std::min<std::uint32_t>(to, level[j]);
            }
        }
    }
    bool some = false, beside = false;
    for (std::uint32_t j = 0; j < plan.count && j < kRtNodeCount; ++j) {
        const bool aside = rt_runs_aside(kRtNodes[plan.nodes[j]]);
        some = some || aside;
        beside = beside || (!aside && level[j] >= from && level[j] < to);
    }
    if (some && beside) {
        schedule.aside_from = from;
        schedule.aside_to = to;
    }
    for (std::uint32_t l = 0; l < schedule.levels; ++l) {
        for (const bool rays : {true, false}) {  // the short passes after them fill the time their last groups leave
            for (std::uint32_t j = 0; j < plan.count && j < kRtNodeCount; ++j) {
                if (level[j] == l && casts_rays(kRtNodes[plan.nodes[j]].shader) == rays) {
                    schedule.level[schedule.count] = static_cast<std::uint8_t>(l);
                    schedule.aside[schedule.count] = some && beside && rt_runs_aside(kRtNodes[plan.nodes[j]]);
                    schedule.nodes[schedule.count++] = plan.nodes[j];
                }
            }
        }
    }
    return schedule;
}

RtSchedule rt_schedule_in(const RtPlan& layout, const RtPlan& plan) noexcept {
    RtSchedule schedule = rt_schedule(layout);
    std::array<bool, kRtNodeCount> runs{};
    for (std::uint32_t n = 0; n < plan.count; ++n) {
        runs[plan.nodes[n]] = true;
    }
    std::uint32_t kept = 0u;
    for (std::uint32_t n = 0; n < schedule.count; ++n) {
        if (runs[schedule.nodes[n]]) {
            schedule.level[kept] = schedule.level[n];
            schedule.aside[kept] = schedule.aside[n];
            schedule.nodes[kept++] = schedule.nodes[n];
        }
    }
    schedule.count = kept;
    return schedule;
}

void rt_changes_ahead(const RtSchedule& schedule, bool aside, std::vector<RtChangeAhead>& out) {
    out.clear();
    // From the last level to the first: each image's next use past the level, and what the level before it may begin.
    struct Next {
        std::int32_t level = -1;
        bool write = false;
    };
    std::array<Next, kRtResCount> next{};
    std::array<bool, kRtResCount> theirs{};  // the images of the passes aside: the fork puts them in their use, and none changes beside them
    for (std::uint32_t n = 0; aside && n < schedule.count; ++n) {
        const RtNode& node = kRtNodes[schedule.nodes[n]];
        for (const RtRes res : node.reads) {
            theirs[static_cast<std::size_t>(bound_image(res))] |= schedule.aside[n];
        }
        for (const RtRes res : node.writes) {
            theirs[static_cast<std::size_t>(bound_image(res))] |= schedule.aside[n];
        }
    }
    std::int32_t after = -1;  // the schedule's next level
    for (std::uint32_t end = schedule.count; end != 0u;) {
        std::uint32_t begin = end;
        const std::uint32_t level = schedule.level[end - 1u];
        while (begin != 0u && schedule.level[begin - 1u] == level) {
            --begin;
        }
        for (const bool told : {true, false}) {  // every node of the level reads what comes after it, then all of them are what comes next
            for (std::uint32_t n = begin; n < end; ++n) {
                const RtNode& node = kRtNodes[schedule.nodes[n]];
                const auto use = [&](RtRes res, bool write) {
                    if (res == RtRes::None || res == RtRes::BlueNoise || rt_res_read_after_walk(res)) {
                        return;
                    }
                    const RtRes image = bound_image(res);
                    Next& then = next[static_cast<std::size_t>(image)];
                    if (!told) {
                        then = {static_cast<std::int32_t>(level), write};
                        return;
                    }
                    if (then.level > after && then.write != write && !theirs[static_cast<std::size_t>(image)]) {
                        out.push_back({image, then.write, static_cast<std::uint8_t>(after)});
                        then.level = -1;  // once, however many of the level's nodes have the image
                    }
                };
                if (aside && schedule.aside[n]) {
                    continue;
                }
                for (const RtRes res : node.reads) {
                    use(res, false);
                }
                for (const RtRes res : node.writes) {
                    use(res, true);
                }
            }
        }
        after = static_cast<std::int32_t>(level);
        end = begin;
    }
    std::reverse(out.begin(), out.end());
}

RtPlan RtWalk::layout_plan(const RtPlanInput& in, std::uint32_t parts) noexcept {
    if (in.reference || in.paths) {
        return rt_plan(in);  // not scheduled, nothing shared
    }
    if (parts != layout_parts_ || water_changes_ != layout_stage_) {
        layout_parts_ = parts;
        layout_stage_ = water_changes_;
        layout_clear_ = layout_lamps_ = layout_lines_ = false;
    }
    layout_clear_ = layout_clear_ || in.clear;
    layout_lamps_ = layout_lamps_ || in.lamps;
    layout_lines_ = layout_lines_ || in.lines;
    RtPlanInput all = in;
    all.clear = layout_clear_;
    // The light volume's from the start (10 MB): the frame the camera first dives in, or a beam first shines, held for the whole shared
    // heap made anew.
    all.volume = volume_level(parts) != 0u;
    all.lamps = layout_lamps_;
    all.lines = layout_lines_;
    return rt_plan(all);
}

bool rt_res_read_after_walk(RtRes res) noexcept {
    switch (rt_res_base(res)) {
    case RtRes::ItemMap: case RtRes::ItemMap2:  // every later pass binds them at t6, the reactive pass too
    case RtRes::ClearTiles:                     // and the clear layer's passes its tiles at t19
    case RtRes::Factor: case RtRes::Added: case RtRes::Clear: case RtRes::ClearShown:
    case RtRes::RrDiffuse: case RtRes::RrSpecular: case RtRes::RrNormalRoughness: case RtRes::RrHit: case RtRes::RrDiffuseHit:
    case RtRes::RrSpecularMotion: case RtRes::RrRoughness:
    case RtRes::ReflectHitInfo:  // the reactive pass (reactive()), and the guides' at t8, which has no read left to name it by
        return true;
    default:
        return false;
    }
}

bool rt_res_kept(RtRes res) noexcept { return res == RtRes::BlueNoise || res == RtRes::ClearShown || res == RtRes::SurfaceGroups; }

std::vector<RtImageLife> rt_image_lives(const RtPlan& plan) {
    std::vector<RtImageLife> lives;
    if (plan.reference || plan.paths || plan.count == 0u) {
        return lives;
    }
    const RtSchedule schedule = rt_schedule(plan);
    const bool aside = schedule.aside_to > schedule.aside_from;
    std::array<std::int32_t, kRtResCount> at;
    at.fill(-1);
    std::array<bool, kRtResCount> read_first{};
    const auto touch = [&](RtRes res, std::uint32_t level, bool write) {
        if (res == RtRes::None) {
            return;
        }
        const auto base = static_cast<std::size_t>(rt_res_base(res));
        if (at[base] < 0) {
            at[base] = static_cast<std::int32_t>(lives.size());
            lives.push_back({rt_res_base(res), level, level, false});
            read_first[base] = !write || rt_res_base(res) != res;  // a Before is the frame before's: read, not written
        }
        RtImageLife& life = lives[static_cast<std::size_t>(at[base])];
        life.first = std::min(life.first, level);
        life.last = std::max(life.last, level);
    };
    for (std::uint32_t k = 0; k < schedule.count; ++k) {
        const RtNode& node = kRtNodes[schedule.nodes[k]];
        for (const RtRes res : node.reads) {
            touch(res, schedule.level[k], false);
        }
        for (const RtRes res : node.writes) {
            touch(res, schedule.level[k], true);
        }
        for (const bool write : {false, true}) {  // on the other queue: over every level beside it
            for (const RtRes res : write ? std::span<const RtRes>(node.writes) : std::span<const RtRes>(node.reads)) {
                if (aside && schedule.aside[k]) {
                    touch(res, schedule.aside_from, write);
                    touch(res, schedule.aside_to - 1u, write);
                }
            }
        }
    }
    for (RtImageLife& life : lives) {
        if (rt_res_read_after_walk(life.res) || (plan.denoised && life.res == RtRes::Motion)) {  // (the reactive pass's, where its own denoiser ran)
            life.last = schedule.levels;
        }
        life.shared = !rt_res_info(life.res).history && !rt_res_kept(life.res) && !read_first[static_cast<std::size_t>(life.res)];
    }
    return lives;
}

std::string rt_pass_times_line(const RtPassTimes& times) {
    if (times.walk_frames == 0u) {
        return {};
    }
    char text[160];
    std::snprintf(text, sizeof(text), "%ux%u parts 0x%X, mean of %u frames: walk %.3f ms (%u passes in %u levels);", times.width,
                  times.height, times.parts, times.walk_frames, times.walk_ms / times.walk_frames, times.passes, times.levels);
    std::string line = text;
    if (times.aside != 0u) {
        std::snprintf(text, sizeof(text), " %u of them on the compute queue;", times.aside);
        line += text;
    }
    for (std::size_t n = 0; n < kRtTimedCount; ++n) {
        if (times.frames[n] != 0u) {
            std::snprintf(text, sizeof(text), " %s %.3f", rt_timed_name(n), times.ms[n] / times.frames[n]);
            line += text;
        }
    }
    return line;
}

void RtWalk::mark_first_draw(void* commands, unsigned frame_slot, void* descriptors, std::uint64_t frame_index) {
    if (!::galaxy::bench::tracer_timed() || !backend_.started() || commands == nullptr || ahead_frame_ == frame_index) {
        return;
    }
    ahead_frame_ = frame_index;
    backend_.begin(commands, frame_slot, descriptors);
    backend_.time_mark(rt::kTimedAhead, false);
    backend_.end();
}

void RtWalk::read_pass_times(unsigned frame_slot, unsigned width, unsigned height, std::uint32_t parts, void* graphics_queue) {
    const double ms_per_tick = backend_.ms_per_tick();
    // The queues' spans (benchmark.h note_queue_spans): the tracer's graphics work and the water's async submission on
    // one clock, so the benchmark's async_overlap is what the GPU ran side by side. A frame without async work tells
    // its graphics span alone (the overlap's async time 0 for it).
    if (rt::QueueTimes times; ::galaxy::bench::tracer_timed() && backend_.queue_times(frame_slot, graphics_queue, times)) {
        const char* names[4] = {kRtQueueNames[0]};
        double begin[4] = {times.graphics_begin_ms}, end[4] = {times.graphics_end_ms};
        bool compute[4] = {false};
        std::size_t spans = 1u;
        const auto told = [&](std::size_t name, double from, double to, bool on_compute) {
            names[spans] = kRtQueueNames[name];
            begin[spans] = from;
            end[spans] = to;
            compute[spans++] = on_compute;
        };
        if (times.async) {
            told(1u, times.async_begin_ms, times.async_end_ms, true);
        }
        if (times.async && times.ahead) {
            told(2u, times.ahead_begin_ms, times.ahead_end_ms, false);
        }
        if (times.aside) {
            told(3u, times.aside_begin_ms, times.aside_end_ms, true);
        }
        ::galaxy::bench::note_queue_spans(names, begin, end, compute, spans);
        ++queue_spans_told_;
    }
    if (pass_times_.width != width || pass_times_.height != height || pass_times_.parts != parts) {
        const std::uint32_t levels = pass_times_.levels, passes = pass_times_.passes, on_compute = pass_times_.aside;
        pass_times_ = RtPassTimes{};  // a new size or new parts: a new window
        pass_times_.aside = on_compute;
        pass_times_.width = width;
        pass_times_.height = height;
        pass_times_.parts = parts;
        pass_times_.levels = levels;
        pass_times_.passes = passes;
    }
    if (ms_per_tick <= 0.0) {
        return;
    }
    // Each pass's ticks, read once (timed_ticks clears them): the benchmark's table and the window's means both take them
    // (the means read 0 for every pass under the benchmark before: its table had cleared them first).
    std::array<std::uint64_t, kRtTimedCount> ends{};  // from the walk's first mark (timed_since), read before any is cleared
    for (std::size_t n = 0; n < kRtTimedCount; ++n) {
        ends[n] = backend_.timed_since(rt::kTimedWalk, rt::kTimedPassFirst + static_cast<unsigned>(n), frame_slot);
    }
    const std::uint64_t walk = backend_.timed_ticks(rt::kTimedWalk, frame_slot);
    std::array<std::uint64_t, kRtTimedCount> ticks{};
    std::array<std::uint32_t, kRtTimedCount> order{};
    std::size_t timed = 0u;
    bool tiled = walk != 0u;
    const std::array<bool, kRtTimedCount>& aside = timed_aside_[frame_slot % kFramesInFlight];  // on the other queue: their own time, no part of the walk's stretch
    for (std::size_t n = 0; n < kRtTimedCount; ++n) {
        ticks[n] = backend_.timed_ticks(rt::kTimedPassFirst + static_cast<unsigned>(n), frame_slot);
        if (ticks[n] != 0u && !aside[n]) {
            order[timed++] = static_cast<std::uint32_t>(n);
            tiled = tiled && ends[n] != ~std::uint64_t{0};
        }
    }
    // Where the marks are one stream (Direct3D 12, Vulkan), the passes tile the walk's stretch: a pass's time runs from
    // the end of the pass before it (the walk's first mark, for the first) to its own end, and the last pass's to the
    // walk's end (core/rt_walk.h RtPassTimes: "from the end of the work before its first mark"). What lies between two
    // passes is the next one's: a level's barriers, and the GPU's own writes of the timestamps. With each pass's own two
    // marks, 0.12 to 0.15 ms of a 4K frame's walk (39 passes) fell in no pass: the matrix's untimed gate.
    // Metal times by its encoders: each pass's own time, as before.
    if (tiled && timed != 0u) {
        std::sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(timed),
                  [&](std::uint32_t a, std::uint32_t b) { return ends[a] < ends[b]; });
        std::uint64_t before = 0u;
        for (std::size_t k = 0; k < timed; ++k) {
            const std::uint32_t n = order[k];
            const std::uint64_t end = k + 1u == timed ? std::max(walk, before + 1u) : std::min(std::max(ends[n], before + 1u), walk);
            ticks[n] = end > before ? end - before : 1u;  // a pass that ran keeps a tick: the table drops a pass of none
            before = std::max(before, end);
        }
    }
    if (walk != 0u) {
        pass_times_.walk_ms += static_cast<double>(walk) * ms_per_tick;
        ++pass_times_.walk_frames;
    }
    if (walk != 0u && ::galaxy::bench::tracer_timed()) {
        // The benchmark's table (benchmark.h): the frame's own passes, and the structures' builds before them as one more.
        std::array<const char*, kRtTimedCount + 1u> names{};
        std::array<double, kRtTimedCount + 1u> ms{};
        std::size_t count = 0u;
        double whole = static_cast<double>(walk) * ms_per_tick;
        for (std::size_t n = 0; n < kRtTimedCount; ++n) {
            if (ticks[n] != 0u && !aside[n]) {  // (those aside are told with the queues' spans)
                names[count] = rt_timed_name(n);
                ms[count++] = static_cast<double>(ticks[n]) * ms_per_tick;
            }
        }
        if (const std::uint64_t builds = backend_.timed_ticks(rt::kTimedBuilds, frame_slot); builds != 0u) {
            names[count] = kRtBuildsName;
            ms[count++] = static_cast<double>(builds) * ms_per_tick;
            whole += static_cast<double>(builds) * ms_per_tick;
        }
        ::galaxy::bench::note_tracer_frame(names.data(), ms.data(), count, whole);
    }
    for (std::size_t n = 0; n < kRtTimedCount; ++n) {
        if (ticks[n] != 0u) {
            pass_times_.ms[n] += static_cast<double>(ticks[n]) * ms_per_tick;
            ++pass_times_.frames[n];
        }
    }
    if (++pass_times_.window >= kRtPassTimesFrames) {
        const std::string line = rt_pass_times_line(pass_times_);
        if (!line.empty()) {
            std::fprintf(stderr, "[rt] pass times %s\n", line.c_str());
        }
        const RtPassTimes kept = pass_times_;
        pass_times_ = RtPassTimes{};
        pass_times_.width = kept.width;
        pass_times_.height = kept.height;
        pass_times_.parts = kept.parts;
        pass_times_.levels = kept.levels;
        pass_times_.passes = kept.passes;
        pass_times_.aside = kept.aside;
    }
}

RtWalk::RtWalk() noexcept {
    for (auto& set : images_) {
        set.fill(rt::kNoImage);
    }
}

RtWalk::~RtWalk() { stop(); }

bool RtWalk::start(gpu::Device* device, void* texture_layout) {
    if (backend_.started()) {
        return true;
    }
    rt::nrd_programs_at_start();
    // The back end asks rt_start_allowed itself and makes nothing when it says no.
    if (!backend_.start(device, texture_layout)) {
        return false;
    }
    clear_counts_ = backend_.make_buffer(kRtTileKinds * (kRtTileCountBytes + 4u * kRtTileBlocks) + 4u * kRtTileBlocks, "clear-tiles");
    if (!ensure_cache(true, 0u) || clear_counts_ == rt::kNoBuffer) {
        std::fprintf(stderr, "[rt] the device has no memory for the radiance cache (%.0f MB): ray tracing is off\n",
                     static_cast<double>(2u * (rt::kSharcHashBytes + rt::kSharcDataBytes)) / 1048576.0);
        stop();
        return false;
    }
    history_ = false;
    noise_filled_ = false;
    last_frame_ = 0u;
    image_failures_ = 0u;
    return true;
}

void RtWalk::stop() noexcept {
    if (!backend_.started()) {
        return;
    }
    warming_.cancel();
    first_told_ = false;
    scene_.clear();
    micromaps_.clear();
    water_scene_.clear(water_device_);
    water_device_.release_all();
    water_programs_ = false;
    water_changes_ = 0u;
    pose_schedule_.reset(0u);
    pose_hold_.clear();
    posed_buffer_ = rt::kNoBuffer;
    pose_streams_.clear();
    particle_indices_ = rt::kNoBuffer;
    particles_live_ = false;
    geometry_.clear();
    ring_triangles_.clear();
    retired_.clear();
    retired_buffers_.clear();
    retired_heaps_.clear();
    for (auto& set : images_) {
        set.fill(rt::kNoImage);  // the back end's stop frees its images, buffers and heaps
    }
    if (alias_heap_ != rt::kNoHeap) {
        ::galaxy::bench::note_transient_heap(0u, 0u);
    }
    alias_heap_ = rt::kNoHeap;
    aliased_.fill(false);
    alias_at_.clear();
    alias_lives_.clear();
    alias_plan_ = {};
    images_width_ = images_height_ = 0u;
    light_images_[0] = light_images_[1] = {};
    traced_[0] = traced_[1] = traced_[2] = rt::kNoImage;
    std::fill(std::begin(sharc_hash_), std::end(sharc_hash_), rt::kNoBuffer);
    std::fill(std::begin(sharc_data_), std::end(sharc_data_), rt::kNoBuffer);
    sharc_rest_ = 0u;
    clear_counts_ = instance_buffer_ = rt::kNoBuffer;
    instance_capacity_ = 0u;
    skin_buffer_ = rt::kNoBuffer;
    skin_capacity_ = 0u;
    posed_.clear();
    history_ = false;
    noise_filled_ = false;
    view_before_known = false;
    backend_.stop();
    denoiser_.backend_gone();
}

void RtWalk::want(std::uint64_t key, const rt::TriangleInput& input) {
    if (backend_.started()) {
        geometry_.want(key, input);
    }
}

void RtWalk::forget(std::uint64_t key) {
    if (backend_.started()) {
        geometry_.forget(key);
        micromaps_.forget(key);
        // A freed mesh's pose streams go with it (its id may name another mesh next).
        if (key <= 0xFFFFFFFFull) {
            if (const auto found = pose_streams_.find(static_cast<std::uint32_t>(key)); found != pose_streams_.end()) {
                retired_buffers_.emplace_back(last_frame_, found->second.buffer);  // the last frame may still read it
                pose_streams_.erase(found);
            }
        }
    }
}

void RtWalk::want_micromap(std::uint64_t key, const rt::CookedMicromapChoice& choice) {
    if (backend_.started()) {
        micromaps_.queue(key, choice);
    }
}

std::uint32_t RtWalk::drop_micromaps() {
    return backend_.started() ? micromaps_.drop_all() : 0u;
}

std::uint32_t RtWalk::image(RtRes res) const noexcept {
    const RtRes base = rt_res_base(res);
    const std::uint32_t slot = kInfo[static_cast<std::size_t>(base)].history ? (parity_ ^ (is_before(res) ? 1u : 0u)) : 0u;
    return images_[slot][static_cast<std::size_t>(base)];
}

void RtWalk::release_retired(std::uint64_t frame_index) noexcept {
    std::erase_if(retired_, [&](const std::pair<std::uint64_t, std::uint32_t>& entry) {
        if (frame_index <= entry.first + rt::kFramesToRelease) {
            return false;
        }
        backend_.free_image(entry.second);
        return true;
    });
    std::erase_if(retired_buffers_, [&](const std::pair<std::uint64_t, std::uint32_t>& entry) {
        if (frame_index <= entry.first + rt::kFramesToRelease) {
            return false;
        }
        backend_.free_buffer(entry.second);
        return true;
    });
    // A heap after its placed images (retired with them, so freed with them or later).
    std::erase_if(retired_heaps_, [&](const std::pair<std::uint64_t, std::uint32_t>& entry) {
        if (frame_index <= entry.first + rt::kFramesToRelease) {
            return false;
        }
        backend_.free_heap(entry.second);
        return true;
    });
}

void RtWalk::retire_heap(std::uint64_t frame_index) noexcept {
    for (std::size_t r = 0; r < kRtResCount; ++r) {
        if (aliased_[r] && images_[0][r] != rt::kNoImage) {
            retired_.emplace_back(frame_index, images_[0][r]);
            images_[0][r] = rt::kNoImage;
        }
    }
    if (alias_heap_ != rt::kNoHeap) {
        retired_heaps_.emplace_back(frame_index, alias_heap_);
        alias_heap_ = rt::kNoHeap;
        ::galaxy::bench::note_transient_heap(0u, 0u);
    }
    aliased_.fill(false);
    alias_at_.clear();
    alias_lives_.clear();
    alias_plan_ = {};
}

void RtWalk::free_images(std::uint64_t frame_index) noexcept {
    g_rt_scaled_bytes.store(0u, std::memory_order_relaxed);
    g_rt_scaled_pixels.store(0u, std::memory_order_relaxed);
    retire_heap(frame_index);
    for (auto& set : images_) {
        for (std::uint32_t& image : set) {
            if (image != rt::kNoImage) {
                retired_.emplace_back(frame_index, image);
                image = rt::kNoImage;
            }
        }
    }
    images_width_ = images_height_ = 0u;
    history_ = false;
    noise_filled_ = false;
}

// The images the plan's nodes name, at this size, and the noise: what a part no longer names goes (retired, freed once
// no recorded frame reads it), what it names and lacks is made, so a part off holds no memory and one turned on makes
// its own. A frame that made any image reads no history (the new images hold none), but where all of them are the clear layer's or the air's
// (of_a_layer): the first water or light beam in view made those, and the whole picture forgot what it had gathered and turned grainy. The noise
// is filled once made.
// `until`: no image is made past it but the first (the warming); images_left_ then says some are still to make.
bool RtWalk::ensure_images(unsigned width, unsigned height, const RtPlan& plan, std::uint64_t frame_index,
                           const std::chrono::steady_clock::time_point* until) {
    images_left_ = false;
    std::array<bool, kRtResCount> need{};
    need[static_cast<std::size_t>(RtRes::BlueNoise)] = true;
    for (std::uint32_t n = 0; n < plan.count; ++n) {
        const RtNode& node = kRtNodes[plan.nodes[n]];
        for (const RtRes res : node.reads) {
            // (The frame before's picture is made for the pass that writes it.)
            if (res != RtRes::None && !is_before(res)) {
                need[static_cast<std::size_t>(res)] = true;
            }
        }
        for (const RtRes res : node.writes) {
            if (res != RtRes::None && rt_image_made(res, plan)) {
                need[static_cast<std::size_t>(rt_res_base(res))] = true;
            }
        }
    }
    if (width != images_width_ || height != images_height_) {
        free_images(frame_index);
    }
    const auto extent = [&](const RtResInfo& info, unsigned& w, unsigned& h, unsigned& d) {
        const bool froxel = info.size == RtSize::Froxel;
        w = std::max(1u, info.size == RtSize::Noise ? kRtBlueNoiseSize
                         : info.size == RtSize::Groups ? ceil_div(width, 8u)
                         : info.size == RtSize::Tiles || info.size == RtSize::ClearTiles ? ceil_div(width, 16u)
                         : info.size == RtSize::Blocks ? ceil_div(width, 16u) * 16u
                         : froxel                     ? kRtFroxels[0]
                                                      : width);
        h = std::max(1u, info.size == RtSize::Noise ? kRtBlueNoiseSize
                         : info.size == RtSize::Groups ? ceil_div(height, 8u)
                         : info.size == RtSize::Tiles ? ceil_div(height, 16u)
                         : info.size == RtSize::Blocks ? ceil_div(height, 16u) * 16u
                         : info.size == RtSize::ClearTiles ? kRtTileKinds * ceil_div(height, 16u)
                         : froxel                     ? kRtFroxels[1]
                                                      : height);
        d = froxel ? kRtFroxels[2] : 1u;
    };
    // The transient heap: the images whose lives never meet this frame (rt_image_lives over the plan's levels) share
    // one heap, each placed at its packed offset. Packed again when the lives change (another part, another size): the
    // images placed before and those placed now that were committed go as retired, with the old heap.
    std::vector<RtImageLife> lives = rt_image_lives(plan);
    std::erase_if(lives, [&](const RtImageLife& life) { return !need[static_cast<std::size_t>(life.res)]; });
    const auto same_lives = [](const std::vector<RtImageLife>& a, const std::vector<RtImageLife>& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const RtImageLife& x, const RtImageLife& y) {
                   return x.res == y.res && x.first == y.first && x.last == y.last && x.shared == y.shared;
               });
    };
    bool made = false;
    if (!same_lives(lives, alias_lives_) || alias_lives_.empty()) {
        for (const RtImageLife& life : lives) {
            const auto r = static_cast<std::size_t>(life.res);
            if (life.shared && !aliased_[r] && images_[0][r] != rt::kNoImage) {
                retired_.emplace_back(frame_index, images_[0][r]);
                images_[0][r] = rt::kNoImage;
            }
        }
        retire_heap(frame_index);
        alias_lives_ = lives;
        std::vector<rt::HeapPlacement> transients;
        for (const RtImageLife& life : lives) {
            if (!life.shared) {
                continue;
            }
            unsigned w = 0u, h = 0u, d = 1u;
            const RtResInfo& info = kInfo[static_cast<std::size_t>(life.res)];
            extent(info, w, h, d);
            const rt::ImageFootprint footprint = backend_.image_footprint(info.format, w, h, d);
            if (footprint.bytes != 0u && footprint.alignment != 0u) {
                transients.push_back({static_cast<std::uint32_t>(life.res), life.first, life.last, 0u, footprint.bytes, footprint.alignment});
            }
        }
        if (transients.size() >= 2u) {
            rt::TransientHeapPlan packed = rt::pack_transient_heap(std::move(transients), {});
            if (until != nullptr && !backend_.heap_ready(packed.heap_bytes)) {
                alias_lives_.clear();  // packed again by the next call, which asks for the same heap
                images_width_ = width;
                images_height_ = height;
                images_left_ = true;
                return true;
            }
            const std::uint32_t heap = backend_.make_heap(packed.heap_bytes, "Nebula RT Walk Transient Heap");
            if (heap != rt::kNoHeap) {
                alias_heap_ = heap;
                alias_plan_ = std::move(packed);
                for (const rt::HeapPlacement& placed : alias_plan_.placed) {
                    aliased_[placed.image] = true;
                }
                made = made || until != nullptr;  // the heap is a frame's share of its own
                for (const rt::AliasBarrier& barrier : alias_plan_.barriers) {
                    alias_at_.push_back({barrier.step, static_cast<RtRes>(barrier.image)});
                }
                // What the frame's transient images take shared, and what they took committed one by one.
                ::galaxy::bench::note_transient_heap(alias_plan_.heap_bytes, alias_plan_.committed_bytes);
            } else if (!heap_refused_told_) {
                heap_refused_told_ = true;
                std::fprintf(stderr, "[rt] the device gave no shared memory for the frame's images (%.1f MB): each takes its own (%.1f MB)\n",
                             static_cast<double>(packed.heap_bytes) / 1048576.0, static_cast<double>(packed.committed_bytes) / 1048576.0);
            }
        }
        alias_lives_ = lives;  // (retire_heap cleared it)
    }
    bool all = true, forgets = false;
    // A pair's images one at a time: both at once held a frame of the warming 5 ms at 3840x2160 on Direct3D 12.
    for (std::size_t k = 2; k < kRtResCount * 2u && all; ++k) {
        const std::size_t r = k / 2u, set = k % 2u;
        const RtResInfo& info = kInfo[r];
        if (is_before(static_cast<RtRes>(r)) || (set != 0u && !info.history)) {
            continue;
        }
        std::uint32_t& image = images_[set][r];
        if (!need[r]) {
            if (image != rt::kNoImage) {
                retired_.emplace_back(frame_index, image);
                image = rt::kNoImage;
            }
            continue;
        }
        if (image != rt::kNoImage) {
            continue;
        }
        unsigned w = 0u, h = 0u, d = 1u;
        extent(info, w, h, d);
        const double bytes = until != nullptr && !aliased_[r] ? static_cast<double>(backend_.image_footprint(info.format, w, h, d).bytes) : 0.0;
        const auto from = std::chrono::steady_clock::now();
        // Left for the next call where it would end past the time given, by what the ones before took.
        if (made && until != nullptr &&
            from + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double, std::milli>(bytes * image_ms_per_byte_)) >= *until) {
            images_left_ = true;
            break;
        }
        made = true;
        forgets = forgets || !(aliased_[r] || of_a_layer(static_cast<RtRes>(r)));  // (a shared one holds nothing past its frame)
        if (static_cast<RtRes>(r) == RtRes::BlueNoise) {
            noise_filled_ = false;
        }
        if (aliased_[r]) {
            const auto placed = std::find_if(alias_plan_.placed.begin(), alias_plan_.placed.end(),
                                             [&](const rt::HeapPlacement& p) { return p.image == r; });
            image = placed != alias_plan_.placed.end() ? backend_.make_placed_image(alias_heap_, placed->offset, info.format, w, h, info.name, d)
                                                       : rt::kNoImage;
        } else {
            image = backend_.make_image(info.format, w, h, info.name, d);
        }
        all = image != rt::kNoImage;
        if (bytes >= 1048576.0) {
            image_ms_per_byte_ = std::max(image_ms_per_byte_, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count() / bytes);
        }
    }
    if (!all) {
        // A recorded frame may still read those made before: all go as retired (the heap too), and the next frame makes
        // them again.
        free_images(frame_index);
        return false;
    }
    if (forgets) {
        history_ = false;
    }
    if (made) {
        whole_walks_ = 2u;
    }
    if (images_left_) {
        images_width_ = width;  // those made stay for the next call
        images_height_ = height;
        return true;
    }
    if (made || width != images_width_ || height != images_height_) {
        // The scene-sized images' bytes for the renderers' memory fit (rt_shaders.h g_rt_scaled_bytes): each made one by
        // one at its footprint (twice with its history), and the shared heap by the scene-sized share of what it holds.
        std::uint64_t own = 0u, shared_scaled = 0u, shared_all = 0u;
        for (std::size_t r = 1; r < kRtResCount; ++r) {
            const RtResInfo& info = kInfo[r];
            if (images_[0][r] == rt::kNoImage) {
                continue;
            }
            unsigned w = 0u, h = 0u, d = 1u;
            extent(info, w, h, d);
            const std::uint64_t bytes = backend_.image_footprint(info.format, w, h, d).bytes;
            const bool scaled = info.size != RtSize::Noise && info.size != RtSize::Froxel;
            if (aliased_[r]) {
                shared_all += bytes;
                shared_scaled += scaled ? bytes : 0u;
            } else if (scaled) {
                own += bytes * (info.history ? 2u : 1u);
            }
        }
        const double heap = alias_heap_ != rt::kNoHeap ? static_cast<double>(alias_plan_.heap_bytes) : 0.0;
        const double heap_scaled = shared_all != 0u ? heap * static_cast<double>(shared_scaled) / static_cast<double>(shared_all) : 0.0;
        g_rt_scaled_bytes.store(own + static_cast<std::uint64_t>(heap_scaled), std::memory_order_relaxed);
        g_rt_scaled_pixels.store(std::uint64_t{width} * height, std::memory_order_relaxed);
    }
    images_width_ = width;
    images_height_ = height;
    return true;
}

// The radiance cache's buffers while a part reads them. Retired with no part that does, made again (and cleared before
// its next update: a new buffer holds nothing) when one does.
bool RtWalk::ensure_cache(bool wanted, std::uint64_t frame_index) {
    bool whole = true;
    for (std::uint32_t t = 0u; t < 2u; ++t) {
        if (!wanted) {
            for (std::uint32_t* buffer : {&sharc_hash_[t], &sharc_data_[t]}) {
                if (*buffer != rt::kNoBuffer) {
                    retired_buffers_.emplace_back(frame_index, *buffer);
                    *buffer = rt::kNoBuffer;
                }
            }
            continue;
        }
        if (sharc_hash_[t] == rt::kNoBuffer) {
            sharc_hash_[t] = backend_.make_buffer(rt::kSharcHashBytes, t == 0u ? "sharc-hash" : "sharc-hash-2");
            sharc_clear_ = true;
        }
        if (sharc_data_[t] == rt::kNoBuffer) {
            sharc_data_[t] = backend_.make_buffer(rt::kSharcDataBytes, t == 0u ? "sharc-data" : "sharc-data-2");
            sharc_clear_ = true;
        }
        whole = whole && sharc_hash_[t] != rt::kNoBuffer && sharc_data_[t] != rt::kNoBuffer;
    }
    return whole;
}

// The buffer the instance pass writes and the scene's build reads: room for `count` instances, grown to the next power
// of two; the one before goes when nothing recorded can still read it.
bool RtWalk::ensure_instance_buffer(std::uint32_t count, std::uint64_t frame_index) {
    if (instance_buffer_ != rt::kNoBuffer && count <= instance_capacity_) {
        return true;
    }
    if (instance_buffer_ != rt::kNoBuffer) {
        retired_buffers_.emplace_back(frame_index, instance_buffer_);
        instance_buffer_ = rt::kNoBuffer;
        instance_capacity_ = 0u;
    }
    const std::uint32_t capacity = std::max(rt::Scene::kLeastCapacity, std::bit_ceil(count));
    instance_buffer_ = backend_.make_buffer(std::uint64_t{capacity} * rt::instance_bytes(backend_.instance_form()), "Nebula RT Instances");
    if (instance_buffer_ == rt::kNoBuffer) {
        return false;
    }
    instance_capacity_ = capacity;
    return true;
}

// The buffer the skin pass writes and the skinned meshes' structures are built from: room for `bytes`, grown to the next
// power of two; the one before goes when nothing recorded can still read it (its structures are rebuilt from the new).
bool RtWalk::ensure_skin_buffer(std::uint64_t bytes, std::uint64_t frame_index) {
    if (skin_buffer_ != rt::kNoBuffer && bytes <= skin_capacity_) {
        return true;
    }
    if (skin_buffer_ != rt::kNoBuffer) {
        retired_buffers_.emplace_back(frame_index, skin_buffer_);
        skin_buffer_ = rt::kNoBuffer;
        skin_capacity_ = 0u;
    }
    const std::uint64_t capacity = std::max<std::uint64_t>(std::uint64_t{1} << 20u, std::bit_ceil(bytes));
    skin_buffer_ = backend_.make_buffer(capacity, "Nebula RT Skinned Vertices");
    if (skin_buffer_ == rt::kNoBuffer) {
        return false;
    }
    skin_capacity_ = capacity;
    return true;
}

bool RtWalk::ensure_posed_buffer(std::uint64_t bytes, std::uint64_t frame_index) {
    if (posed_buffer_ != rt::kNoBuffer && bytes <= pose_schedule_.capacity()) {
        return true;
    }
    if (posed_buffer_ != rt::kNoBuffer) {
        // The draws posed in it this frame still build from it: in read use, released once the GPU is past the frame.
        backend_.buffer_for(posed_buffer_, true);
        retired_buffers_.emplace_back(frame_index, posed_buffer_);
        posed_buffer_ = rt::kNoBuffer;
    }
    const std::uint64_t capacity = std::max<std::uint64_t>(std::uint64_t{1} << 20u, std::bit_ceil(bytes));
    posed_buffer_ = backend_.make_buffer(capacity, "Nebula RT Posed Vertices");
    pose_schedule_.reset(posed_buffer_ != rt::kNoBuffer ? capacity : 0u);
    return posed_buffer_ != rt::kNoBuffer;
}

const RtWalk::PoseStreamBuffer* RtWalk::pose_stream_buffer(std::uint32_t mesh, std::uint64_t frame_index) {
    (void)frame_index;
    if (const auto found = pose_streams_.find(mesh); found != pose_streams_.end()) {
        return &found->second;
    }
    PoseStreamBuffer made;
    if (!rt::pose_streams().find(mesh, made.streams) || made.streams.weights == nullptr || made.streams.tables.draw_matrices == nullptr ||
        made.streams.tables.inverse_binds == nullptr ||
        !rt::pose_bind_table(*made.streams.tables.draw_matrices, *made.streams.tables.inverse_binds, made.binds) || made.binds.empty()) {
        return nullptr;
    }
    const auto align = [](std::size_t at) { return (at + 255u) / 256u * 256u; };
    std::vector<std::uint8_t> bytes(made.streams.weights->begin(), made.streams.weights->end());
    if (made.streams.tangents != nullptr) {
        bytes.resize(align(bytes.size()), 0u);
        made.tangents_at = static_cast<std::uint32_t>(bytes.size());
        bytes.insert(bytes.end(), made.streams.tangents->begin(), made.streams.tangents->end());
    }
    if (made.streams.normals != nullptr) {
        bytes.resize(align(bytes.size()), 0u);
        made.normals_at = static_cast<std::uint32_t>(bytes.size());
        bytes.insert(bytes.end(), made.streams.normals->begin(), made.streams.normals->end());
    }
    made.buffer = backend_.make_filled_buffer(bytes, "Nebula RT Pose Streams");
    if (made.buffer == rt::kNoBuffer) {
        return nullptr;  // asked again next frame
    }
    backend_.buffer_for(made.buffer, true);  // only ever read (t30)
    made.vertices = made.streams.vertex_count;
    return &pose_streams_.emplace(mesh, std::move(made)).first->second;
}

bool RtWalk::pose_draw(const RtFrameInput& in, std::size_t index, RtFrameReport& report) {
    const RtSkinIn& skin = in.skins[index];
    if (skin.mesh == ~0u || skin.joint_count == 0u || skin.positions == 0u || skin.vertex_count == 0u ||
        std::size_t{skin.joints_at} + std::size_t{skin.joint_count} * rt::kPoseEntryFloats > frame_pose_tables.size()) {
        return false;
    }
    const PoseStreamBuffer* streams = pose_stream_buffer(skin.mesh, in.frame_index);
    if (streams == nullptr || streams->vertices < skin.vertex_count || streams->streams.tables.joint_count != skin.joint_count ||
        (!skin.one_matrix && skin.matrices == 0u)) {
        return false;
    }
    // The palette in the tracer's world: each joint's eye_from_joint through its inverse bind, then into the world the
    // tracer's vertices are in (rt_skin.hlsl's root: world_from_eye). Its bits are the pose's identity: a draw whose
    // joints, inverse binds and anchor are as last posed is held.
    Affine34 to_tracer{};
    std::memcpy(to_tracer.data(), in.world_from_eye, sizeof(in.world_from_eye));
    const std::span<const float> joints(frame_pose_tables.data() + skin.joints_at, std::size_t{skin.joint_count} * rt::kPoseEntryFloats);
    if (!rt::pose_palette(joints, *streams->streams.tables.inverse_binds, to_tracer, pose_tracer_scratch_)) {
        return false;
    }
    const std::uint64_t hash = pose_hold_.identity(skin.key, pose_tracer_scratch_, in.frame_index);
    rt::PoseStep step;
    if (!pose_schedule_.name(skin.key, skin.vertex_count, hash, in.frame_index, step)) {
        // No room left in a buffer of this size (its slots scattered): a larger one, every draw placed anew in it.
        if (!ensure_posed_buffer(pose_schedule_.capacity() * 2u, in.frame_index) ||
            !pose_schedule_.name(skin.key, skin.vertex_count, hash, in.frame_index, step)) {
            return false;
        }
        backend_.buffer_for(posed_buffer_, false);
    }
    rt::TriangleInput input;
    input.own_buffer = posed_buffer_;
    input.positions = step.write_at;
    input.position_stride = rt::kPosedVertexBytes;
    input.vertex_count = skin.vertex_count;
    input.indices = skin.indices;
    input.index_count = skin.index_count;
    input.index_bytes = skin.index_bytes;
    if (!step.pose) {
        // Its pose as last posed: no dispatch, no refit; a structure not built yet (its first build past the budget) is
        // named again over the same vertices.
        if (geometry_.name(skin.key) != 0u) {
            geometry_.hold(skin.key);
        } else {
            geometry_.move(skin.key, input);
        }
        posed_[index] = 1u;
        ++report.pose_skipped;
        return true;
    }
    const auto lost = [&]() {
        pose_schedule_.not_posed(skin.key);
        return false;
    };
    const std::size_t palette_bytes = pose_tracer_scratch_.size() * sizeof(float);
    const std::size_t binds_bytes = streams->binds.size() * sizeof(float);
    const RtUpload tables = in.allocate(palette_bytes + binds_bytes, 256u);
    const RtUpload constants = in.allocate(256u, 256u);
    if (tables.cpu == nullptr || constants.cpu == nullptr) {
        return lost();  // the upload memory is full: by its draw matrices this frame
    }
    std::memcpy(tables.cpu, pose_tracer_scratch_.data(), palette_bytes);
    std::memcpy(static_cast<std::uint8_t*>(tables.cpu) + palette_bytes, streams->binds.data(), binds_bytes);
    rt::PassBinds binds;
    std::uint32_t positions_at = 0u, matrices_at = 0u, attributes_at = 0u, tables_at = 0u;
    binds.buffers[0] = backend_.view_of(skin.positions, std::uint64_t{skin.vertex_count} * 12u, positions_at);
    binds.buffers[1] = skin.matrices != 0u ? backend_.view_of(skin.matrices, std::uint64_t{skin.vertex_count} * 4u, matrices_at)
                                           : backend_.view_of(skin.positions, std::uint64_t{skin.vertex_count} * 4u, matrices_at);
    const bool bent = streams->normals_at != 0u;
    // The normal from stream 1 where the cook bent none; the positions stand in where it gives neither (read by no lane).
    binds.buffers[2] = skin.attributes != 0u ? backend_.view_of(skin.attributes, std::uint64_t{skin.vertex_count} * 24u, attributes_at)
                                             : backend_.view_of(skin.positions, std::uint64_t{skin.vertex_count} * 12u, attributes_at);
    binds.buffers[3] = backend_.view_of(tables.gpu, palette_bytes + binds_bytes, tables_at);
    binds.sharc_hash_read = streams->buffer;  // t30: the pass's tracer buffer read whole (rt_pose.hlsl g_streams)
    binds.write_buffer = posed_buffer_;
    binds.write_apart = true;
    rt::PoseConstants pc{};
    pc.at[0] = positions_at;
    pc.at[1] = matrices_at;
    pc.at[2] = attributes_at;
    pc.at[3] = static_cast<std::uint32_t>(step.write_at);
    pc.count[0] = skin.vertex_count;
    pc.count[1] = skin.joint_count;
    pc.count[2] = static_cast<std::uint32_t>(streams->binds.size() / rt::kPoseEntryFloats);
    pc.count[3] = (streams->tangents_at != 0u ? rt::kPoseHasTangents : 0u) | (bent ? rt::kPoseHasBentNormals : 0u) |
                  (skin.one_matrix ? rt::kPoseOneMatrix : 0u);
    pc.tables_at[0] = tables_at;
    pc.tables_at[1] = tables_at + static_cast<std::uint32_t>(palette_bytes);
    pc.tables_at[2] = streams->tangents_at;
    pc.tables_at[3] = streams->normals_at;
    if (skin.attributes == 0u && !bent) {
        return lost();  // no normal to pose: by its draw matrices
    }
    std::memcpy(constants.cpu, &pc, sizeof(pc));
    binds.constants = {constants.gpu, 256u};
    if (!backend_.dispatch(RtShader::Pose, binds, ceil_div(skin.vertex_count, 64u), 1u)) {
        return lost();
    }
    geometry_.move(skin.key, input);
    posed_[index] = 1u;
    ++report.skinned;
    ++report.pose_posed;
    return true;
}

std::array<std::uint32_t, RtWalk::kSpriteHeadWords> RtWalk::sprite_head(const std::vector<MirrorSprite>& sprites) noexcept {
    float widest = 0.0f, low[3] = {3.0e38f, 3.0e38f, 3.0e38f}, high[3] = {-3.0e38f, -3.0e38f, -3.0e38f};
    for (const MirrorSprite& sprite : sprites) {
        float at[4];  // its place in the eye's space, its half side
        std::memcpy(at, sprite.words, sizeof(at));
        widest = std::max(widest, at[3]);
        for (unsigned k = 0; k < 3u; ++k) {
            low[k] = std::min(low[k], at[k] - at[3] * kSpriteCorner);
            high[k] = std::max(high[k], at[k] + at[3] * kSpriteCorner);
        }
    }
    std::array<std::uint32_t, kSpriteHeadWords> head{};
    head[0] = static_cast<std::uint32_t>(sprites.size());
    std::memcpy(&head[1], &widest, sizeof(widest));
    std::memcpy(&head[4], low, sizeof(low));
    std::memcpy(&head[8], high, sizeof(high));
    return head;
}

void RtWalk::keep_left_sprites(std::vector<MirrorSprite>& sprites, const std::vector<std::pair<std::uint32_t, MirrorSprite>>& bubbles,
                               const std::vector<std::pair<std::uint32_t, std::uint64_t>>& traced) {
    for (std::size_t from = 0; from < bubbles.size();) {
        const std::uint32_t draw = bubbles[from].first;
        const bool left = std::none_of(traced.begin(), traced.end(), [draw](const auto& one) { return one.first == draw; });
        for (; from < bubbles.size() && bubbles[from].first == draw; ++from) {
            if (left) {
                sprites.push_back(bubbles[from].second);
            }
        }
    }
}

void RtWalk::pose_particles(const RtFrameInput& in, RtFrameReport& report) {
    if (frame_sprites.empty() && !particles_live_) {
        return;  // none now and none to collapse
    }
    // Each sprite the body its square turns in (a mirror's ray sees it square on: rt_reflect.hlsl mirror_sprites), its
    // points along the eye's axes, in the tracer's world.
    std::vector<rt::ParticleQuad> quads;
    quads.reserve(frame_sprites.size());
    Affine34 to_tracer{};
    std::memcpy(to_tracer.data(), in.world_from_eye, sizeof(in.world_from_eye));
    for (const MirrorSprite& sprite : frame_sprites) {
        float at[3], r = 0.0f;
        std::memcpy(at, &sprite.words[0], sizeof(at));
        std::memcpy(&r, &sprite.words[3], sizeof(r));
        rt::ParticleQuad quad;
        for (unsigned p = 0; p < 6u; ++p) {
            float eye[3] = {at[0], at[1], at[2]};
            eye[p / 2u] += ((p & 1u) != 0u ? r : -r) * rt::kParticleReach;
            affine_transform_point(to_tracer, eye, quad.points[p]);
        }
        quads.push_back(quad);
    }
    particles_.update(quads);
    particles_live_ = particles_.live() != 0u;
    report.particles = particles_.live();
    if (particle_indices_ != rt::kNoBuffer && particle_index_room_ != particles_.capacity()) {
        retired_buffers_.emplace_back(in.frame_index, particle_indices_);  // the last frames may still read it
        particle_indices_ = rt::kNoBuffer;
    }
    if (particle_indices_ == rt::kNoBuffer) {
        const std::span<const std::uint32_t> indices = particles_.indices();
        particle_indices_ = backend_.make_filled_buffer(
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(indices.data()), indices.size_bytes()), "Nebula RT Particle Indices");
        if (particle_indices_ == rt::kNoBuffer) {
            return;
        }
        particle_index_room_ = particles_.capacity();
        backend_.buffer_for(particle_indices_, true);
    }
    const std::span<const float> positions = particles_.positions();
    const RtUpload upload = in.allocate(positions.size_bytes(), 256u);
    if (upload.cpu == nullptr) {
        return;
    }
    std::memcpy(upload.cpu, positions.data(), positions.size_bytes());
    geometry_.move_remade(kParticlesKey, particles_.input(upload.gpu, backend_.buffer_address(particle_indices_)));
}

// The frame's skinned draws: those with the cook's pose streams and their joints through the pose pass (each in its two
// slots of the posed buffer, held where its pose did not change), the rest by the skin pass from their draw matrices,
// one after another in the skin buffer; each named to the geometry as a moving mesh over its vertices, the refit (or
// first build) of all of them once every pose is written. `posed_` says which were, so only those are placed.
bool RtWalk::pose_skins(const RtFrameInput& in, RtFrameReport& report) {
    posed_.assign(in.skins.size(), 0u);
    std::uint64_t pose_bytes = 0u;
    for (const RtSkinIn& skin : in.skins) {
        if (skin.mesh != ~0u && skin.joint_count != 0u) {
            pose_bytes += rt::PoseSchedule::slot_bytes(skin.vertex_count);
        }
    }
    if (pose_bytes != 0u && ensure_posed_buffer(std::max(pose_bytes * 2u, pose_schedule_.used_bytes() + pose_bytes), in.frame_index)) {
        backend_.buffer_for(posed_buffer_, false);
        for (std::size_t i = 0; i < in.skins.size(); ++i) {
            if (in.skins[i].mesh != ~0u && in.skins[i].joint_count != 0u) {
                (void)pose_draw(in, i, report);
            }
        }
        backend_.buffer_for(posed_buffer_, true);
    }
    pose_schedule_.end_frame(in.frame_index);
    pose_hold_.forget_unseen(in.frame_index, 120u);
    pose_particles(in, report);
    const rt::BufferView rows = in.mesh[rt::kPassMeshArenas];
    std::uint64_t bytes = 0u;
    for (std::size_t i = 0; i < in.skins.size(); ++i) {
        bytes += posed_[i] != 0u ? 0u : std::uint64_t{in.skins[i].vertex_count} * 12u;
    }
    if (bytes != 0u && rows.at != 0u && rows.bytes != 0u && ensure_skin_buffer(bytes, in.frame_index)) {
        backend_.buffer_for(skin_buffer_, false);
        std::uint64_t out_at = 0u;
        for (std::size_t i = 0; i < in.skins.size(); ++i) {
            const RtSkinIn& skin = in.skins[i];
            if (posed_[i] != 0u) {
                continue;
            }
            const std::uint64_t first = out_at;
            out_at += std::uint64_t{skin.vertex_count} * 12u;
            if (skin.vertex_count == 0u || skin.positions == 0u || (skin.matrices == 0u && !skin.one_matrix)) {
                continue;
            }
            const RtUpload constants = in.allocate(256u, 256u);
            if (constants.cpu == nullptr) {
                break;  // the upload memory is full: the rest wait for the next frame
            }
            rt::PassBinds binds;
            std::uint32_t positions_at = 0u, matrices_at = 0u;
            binds.buffers[0] = backend_.view_of(skin.positions, std::uint64_t{skin.vertex_count} * 12u, positions_at);
            // Under one matrix the stream is not read: the positions stand in its binding.
            binds.buffers[1] = skin.matrices != 0u ? backend_.view_of(skin.matrices, std::uint64_t{skin.vertex_count} * 4u, matrices_at)
                                                   : backend_.view_of(skin.positions, std::uint64_t{skin.vertex_count} * 4u, matrices_at);
            binds.buffers[2] = rows;
            binds.write_buffer = skin_buffer_;
            binds.write_apart = true;
            SkinConstants sc{};
            sc.at[0] = positions_at;
            sc.at[1] = matrices_at;
            sc.at[2] = in.mesh_at[rt::kPassMeshArenas] + skin.rows_byte;
            sc.at[3] = static_cast<std::uint32_t>(first);
            sc.count[0] = skin.vertex_count;
            sc.count[1] = skin.one_matrix ? 1u : 0u;
            std::memcpy(sc.root, in.world_from_eye, sizeof(sc.root));
            std::memcpy(constants.cpu, &sc, sizeof(sc));
            binds.constants = {constants.gpu, 256u};
            if (!backend_.dispatch(RtShader::Skin, binds, ceil_div(skin.vertex_count, 64u), 1u)) {
                continue;
            }
            rt::TriangleInput input;
            input.own_buffer = skin_buffer_;
            input.positions = first;
            input.position_stride = 12u;
            input.vertex_count = skin.vertex_count;
            input.indices = skin.indices;
            input.index_count = skin.index_count;
            input.index_bytes = skin.index_bytes;
            geometry_.move(skin.key, input);
            posed_[i] = 1u;
            ++report.skinned;
        }
        backend_.buffer_for(skin_buffer_, true);
    }
    geometry_.refit();
    return report.skinned != 0u || report.pose_skipped != 0u;
}

void RtWalk::refit_water(RtFrameReport& report) {
    // The water's traced surface (water_gpu_pass.h TracedRing): each refit ring's structure refitted from the stream the
    // async work wrote this frame (the graphics queue waited for it, and acquired it, in the record just made), after
    // the refits the skins asked for; placed under its body's water item by place_water. A ring never named again is
    // forgotten by the geometry after kFramesToForget frames.
    water_rings_.clear();
    std::vector<std::uint32_t> read_back;
    for (const water::WaterGpuPass::TracedRing& t : water_scene_.pass().traced()) {
        const std::optional<water::FluidBodyKind> kind = water_scene_.body_kind(t.body);
        const std::uint32_t vertices = water_device_.buffer_of(t.vertices);
        if (!kind.has_value() || vertices == rt::kNoBuffer) {
            continue;
        }
        rt::TriangleInput input;
        input.own_buffer = vertices;
        input.positions = 0u;
        input.position_stride = t.stride;
        input.vertex_count = t.vertex_count;
        if (t.indices != water::kNoWaterHandle) {
            const std::uint32_t indices = water_device_.buffer_of(t.indices);
            const gpu::Address at = indices != rt::kNoBuffer ? backend_.buffer_address(indices) : 0u;
            if (at == 0u) {
                continue;
            }
            backend_.buffer_for(indices, true);  // read by builds alone from here (written once, by its fill)
            input.indices = at;
            input.index_count = t.index_count;
            input.index_bytes = 4u;
        }
        backend_.buffer_for(vertices, true);
        read_back.push_back(vertices);
        WaterRing ring;
        ring.key = kRtWaterRingKey | std::uint64_t{t.body} << 8u | t.ring;
        ring.body = t.body;
        if (t.body + 1u >= kRtWaterOwners) {
            continue;
        }
        ring.owner = static_cast<std::uint8_t>(t.body + 1u);
        ring.translation[0] = t.translation.x;
        ring.translation[1] = t.translation.y;
        ring.translation[2] = t.translation.z;
        for (unsigned k = 0; k < 3u; ++k) {
            ring.low[k] = (&t.low.x)[k];
            ring.high[k] = (&t.high.x)[k];
        }
        // Other triangles than its structure was built over (the ring snapped, TracedRing::revision): built anew this frame, past the
        // moving meshes' count a frame. Refitted, it kept the tree of triangles that are gone, and a ray that asked it found no water:
        // on Vulkan two thirds of Buoy Base's sea after a fly-in.
        const auto [triangles, fresh] = ring_triangles_.try_emplace(ring.key, t.revision);
        if (!fresh && triangles->second != t.revision) {
            triangles->second = t.revision;
            geometry_.move_remade(ring.key, input);
            ++report.water_remade;
        } else {
            geometry_.move_refitted(ring.key, input);
        }
        water_rings_.push_back(ring);
    }
    if (!water_rings_.empty()) {
        geometry_.refit();
        // Back in the use the async work writes them in (the frame after next, this buffer's parity again).
        for (const std::uint32_t buffer : read_back) {
            backend_.buffer_for(buffer, false);
        }
    }
    report.water_rings = static_cast<std::uint32_t>(water_rings_.size());
}

RtWalk::WaterItems RtWalk::find_water_items(const RtFrameInput& in) const {
    WaterItems items;
    items.instances.assign(in.instances.size(), 0u);
    items.skins.assign(in.skins.size(), 0u);
    // A body's rings stand in for its draws only once every one of them has been built: until then its draws stay in the
    // scene and none of its rings is placed, so no frame shows its sea gone (its draws met by no ray, its rings not there yet)
    // or half its rings beside its sheet. The first builds of a stage's rings take several frames' budgets.
    std::array<bool, kRtWaterOwners> waiting{};
    for (const WaterRing& ring : water_rings_) {
        items.wanted[ring.owner] = true;
        waiting[ring.owner] = waiting[ring.owner] || geometry_.name(ring.key) == 0u;
    }
    if (water_rings_.empty()) {
        return items;
    }
    for (std::size_t v = 1; v < items.ready.size(); ++v) {
        items.ready[v] = items.wanted[v] && !waiting[v];
    }
    const auto owner_of = [&](std::uint8_t water_body, const std::array<float, 4>& at) -> std::uint8_t {
        if (water_body == kRtWaterBodyNone) {
            return 0u;
        }
        const auto kind = water_body == kRtWaterBodyModel ? std::nullopt : std::optional(static_cast<water::FluidBodyKind>(water_body - 1u));
        const std::uint32_t body = water_scene_.owner(kind, {at[0], at[1], at[2]}, at[3]);
        return body + 1u < kRtWaterOwners && body != water::ComputeDispatch::kNoBody ? static_cast<std::uint8_t>(body + 1u) : std::uint8_t{0u};
    };
    const auto see = [&](std::uint8_t owner, std::uint32_t id) {
        if (owner != 0u && items.wanted[owner] && !items.found[owner]) {
            items.found[owner] = true;
            items.id[owner] = id;
        }
        return owner;
    };
    // The code-drawn seas first: their draw's record is the body's, a flat sheet's only where no other is drawn.
    for (std::size_t i = 0; i < in.skins.size(); ++i) {
        items.skins[i] = see(owner_of(in.skins[i].water_body, in.skins[i].water_at), in.skins[i].id);
    }
    for (std::size_t i = 0; i < in.instances.size(); ++i) {
        items.instances[i] = see(owner_of(in.instances[i].water_body, in.instances[i].water_at), in.instances[i].id);
    }
    // A body's draws are left to no ray only where its rings take their place.
    for (std::size_t v = 1; v < items.hidden.size(); ++v) {
        items.hidden[v] = items.found[v] && items.ready[v];
    }
    return items;
}

void RtWalk::place_water(const WaterItems& items, const RtFrameInput& in, RtFrameReport& report) {
    // The water's bodies lie in the stage's world; in.eye_from_world sees the tracer's, which stands off it by
    // in.wave_origin once the eye is far from the stage's origin (rt_glue.cpp kRtSharcAnchorStep).
    rings_placed_ = false;
    ring_bodies_placed_.fill(false);
    const auto waited = report.waiting;
    water_table_.clear();
    const auto first = static_cast<std::uint32_t>(scene_.placed().size());  // the rings follow one another from here
    std::vector<std::uint32_t> bodies;                                      // each placed ring's body
    item_rings_.fill(0u);
    for (const WaterRing& ring : water_rings_) {
        const std::uint64_t name = geometry_.name(ring.key);
        if (!items.found[ring.owner]) {
            continue;  // no draw of its body this frame: nothing to shade it as (and nothing drawn of it to trace)
        }
        if (name == 0u || !items.ready[ring.owner]) {
            ++report.waiting;  // its first build, or a ring of its body's, still to come: its body's draws stand
            continue;
        }
        const float place[3] = {ring.translation[0] - in.wave_origin[0], ring.translation[1] - in.wave_origin[1], ring.translation[2] - in.wave_origin[2]};
        scene_.place_in_view_at(place, items.id[ring.owner], rt_placed_as(in.items, items.id[ring.owner], rt::kMaskBlended).mask, name, rt::Faces::Both);
        water_box_.take(ring.low, ring.high, in.wave_origin);
        bodies.push_back(ring.body);
        if (item_rings_[ring.owner] == 0u) {
            item_rings_[ring.owner] = static_cast<std::uint32_t>(bodies.size());
        }
        ++report.water_placed;
        rings_placed_ = true;
        ring_bodies_placed_[ring.owner] = true;
    }
    water_stood_ = rings_placed_ && report.waiting == waited ? in.frame_index : water_stood_;
    sheet_drawn_ = !rings_placed_ && report.waiting == waited && rt_items_hold(in.items, kRtItemClassWater);
    const bool waves = sea_now_[0].texture != nullptr;
    if (bodies.empty() && !waves) {
        return;
    }
    // What a hit on one reads (rt_common.hlsli rt_hit_triangle, rt_ring_stretch; rt_sea.hlsli): its triangles are its own, never
    // the item's mesh's. The head, four words a ring, the sea's words, then each body's own and its rows.
    const auto count = static_cast<std::uint32_t>(bodies.size());
    constexpr std::size_t kHead = 4u, kRing = 4u;
    water_table_.assign(kHead + kRing * std::size_t{count}, 0u);
    water_table_[0] = first;
    water_table_[1] = count;
    const auto put = [this](const auto& words) {
        const std::size_t at = water_table_.size();
        water_table_.resize(at + sizeof(words) / 4u);
        std::memcpy(&water_table_[at], &words, sizeof(words));
        return static_cast<std::uint32_t>(at * 4u);
    };
    if (waves) {
        water_table_[2] = put(water_scene_.pass().sea_field());
    }
    for (std::uint32_t n = 0; n < count; ++n) {
        const std::size_t ring = kHead + kRing * std::size_t{n};
        const auto same = static_cast<std::uint32_t>(std::find(bodies.begin(), bodies.begin() + n, bodies[n]) - bodies.begin());
        if (same != n) {  // a clipmap's rings are one body's
            std::copy_n(water_table_.begin() + static_cast<std::ptrdiff_t>(kHead + kRing * std::size_t{same}), kRing,
                        water_table_.begin() + static_cast<std::ptrdiff_t>(ring));
            continue;
        }
        if (waves) {
            const std::uint32_t words = put(water_scene_.pass().sea_body(bodies[n]));
            water_table_[ring + 2u] = words;
        }
        const std::span<const rt::RtWaterRow> rows = water_scene_.body_rows(bodies[n]);
        water_table_[ring] = static_cast<std::uint32_t>(water_table_.size() * 4u);
        water_table_[ring + 1u] = static_cast<std::uint32_t>(rows.size());
        water_table_[ring + 3u] = (rt::rt_water_slide(rows) ? 1u : 0u) | (water_scene_.wound_under(bodies[n]) ? 2u : 0u);
        float along = 0.0f;
        for (std::size_t r = 0; r < rows.size(); ++r) {
            const rt::RtWaterRow& row = rows[r];
            along += r != 0u ? water::length(row.place - rows[r - 1u].place) : 0.0f;
            const float place[3] = {row.place.x - in.wave_origin[0], row.place.y - in.wave_origin[1], row.place.z - in.wave_origin[2]};
            const float normal[3] = {row.normal.x, row.normal.y, row.normal.z};
            float words[8]{};
            for (unsigned axis = 0; axis < 3u; ++axis) {
                const float* const m = in.eye_from_world[axis];
                words[axis] = m[0] * place[0] + m[1] * place[1] + m[2] * place[2] + m[3];
                words[4u + axis] = m[0] * normal[0] + m[1] * normal[1] + m[2] * normal[2];
            }
            words[3] = along;  // how far along its rail
            for (const float w : words) {
                water_table_.push_back(std::bit_cast<std::uint32_t>(w));
            }
        }
    }
}

bool RtWalk::bind_node(const RtNode& node, rt::PassBinds& binds, const RtPlan& plan) const {
    for (unsigned i = 0; i < rt::kPassReadsAll; ++i) {
        if (node.reads[i] == RtRes::None) {
            continue;
        }
        const std::uint32_t image_name = image(node.reads[i]);
        if (image_name == rt::kNoImage) {
            if (is_before(node.reads[i])) {
                continue;  // no pass of this plan writes it (ensure_images): an empty slot, which its flag says not to read
            }
            return false;
        }
        binds.reads[i] = image_name;
    }
    for (unsigned i = 0; i < rt::kPassWrites; ++i) {
        if (node.writes[i] == RtRes::None || !rt_image_made(node.writes[i], plan)) {
            continue;
        }
        const std::uint32_t image_name = image(node.writes[i]);
        if (image_name == rt::kNoImage) {
            return false;
        }
        binds.writes[i] = image_name;
    }
    const std::uint32_t rest = sharc_rest_, other = rest ^ 1u;
    if (rt_keeps_cache(node)) {
        const std::uint32_t to = node.cache == RtCache::Add ? other : rest;
        binds.sharc_hash_write = sharc_hash_[to];
        binds.sharc_data_write = sharc_data_[to];
    }
    if (node.cache != RtCache::None && node.shader != RtShader::SharcClear) {
        const std::uint32_t from = node.shader == RtShader::SharcResolve ? other : rest;
        binds.sharc_hash_read = sharc_hash_[from];
        binds.sharc_data_read = sharc_data_[from];
    }
    return true;
}

bool RtWalk::record_denoiser(const RtNode& node, const RtFrameInput& in, const RtPlan& plan) {
    const auto made = [&](RtRes res) { return rt_image_made(res, plan) ? image(res) : rt::kNoImage; };
    rt::NrdImages images;
    images.fill(rt::kNoImage);
    images[NEBULA_NRD_IN_MOTION] = made(RtRes::NrdMotion);
    images[NEBULA_NRD_IN_NORMAL_ROUGHNESS] = made(RtRes::NrdSurface);
    images[NEBULA_NRD_IN_VIEW_Z] = made(RtRes::NrdViewZ);
    images[NEBULA_NRD_IN_DIFFUSE_CONFIDENCE] = made(RtRes::NrdDiffuseTrust);
    images[NEBULA_NRD_IN_SPECULAR_CONFIDENCE] = made(RtRes::NrdSpecularTrust);
    images[NEBULA_NRD_IN_DIFFUSE] = made(RtRes::NrdDiffuse);
    images[NEBULA_NRD_IN_SPECULAR] = made(RtRes::NrdSpecular);
    images[NEBULA_NRD_IN_PENUMBRA] = made(RtRes::NrdSoftEdge);
    images[NEBULA_NRD_IN_TRANSLUCENCY] = made(RtRes::NrdShade);
    images[NEBULA_NRD_OUT_DIFFUSE] = made(RtRes::DiffuseOut);
    images[NEBULA_NRD_OUT_SPECULAR] = made(RtRes::SpecularOut);
    images[NEBULA_NRD_OUT_SHADOW] = made(RtRes::SunOut);
    images[NEBULA_NRD_OUT_VALIDATION] = made(RtRes::NrdShown);
    return denoiser_.record(backend_, node_writes_sun(node) ? NEBULA_NRD_SUN : NEBULA_NRD_LIGHT, images, [&in](std::size_t bytes) {
        const RtUpload at = in.allocate(bytes, 256u);
        return std::pair<void*, gpu::Address>{at.cpu, at.gpu};
    });
}

// The blue noise into its image, once each time the image is made: rt_blue_noise.inc's bytes through the upload memory
// (t1, at byte g_pass.w) into the Rgba8 image (rt_noise_fill.hlsl). False when it could not be recorded this frame (the
// next tries again; the passes read the image as it is meanwhile).
bool RtWalk::fill_noise(const RtFrameInput& in, const rt::PassBinds& common) {
    static_assert(sizeof(kRtBlueNoise) == std::size_t{64u} * 64u * 64u * 2u);  // 64 slices of two numbers; the shader lays them out
    const RtUpload bytes = in.allocate(sizeof(kRtBlueNoise), 256u);
    const RtUpload pass = in.allocate(256u, 256u);
    if (bytes.cpu == nullptr || pass.cpu == nullptr) {
        return false;
    }
    std::memcpy(bytes.cpu, kRtBlueNoise, sizeof(kRtBlueNoise));
    rt::PassBinds binds;
    std::uint32_t offset = 0u;
    binds.buffers[0] = backend_.view_of(bytes.gpu, sizeof(kRtBlueNoise), offset);
    binds.constants = common.constants;
    RtPassConstants pc{};
    pc.pass[3] = offset;
    std::memcpy(pass.cpu, &pc, sizeof(pc));
    binds.pass_constants = {pass.gpu, 256u};
    binds.writes[0] = image(RtRes::BlueNoise);
    return backend_.dispatch(RtShader::NoiseFill, binds, kRtBlueNoiseSize / 8u, kRtBlueNoiseSize / 8u);
}

// Another stage: the stage before's water goes at once (its resources freed once no frame in flight reads them), and its water is
// taken once the preload worker has it ready (rt_fluid_stage.h): the render thread never reads a pak, and a frame before it
// is read draws the stage with no traced water. True while it is not read yet.
bool RtWalk::follow_water_stage() {
    std::string stage;
    const std::uint64_t change = rt::rt_fluid_stage(stage);
    if (change == water_changes_) {
        return false;
    }
    if (water_scene_.loaded()) {
        water_scene_.clear(water_device_);
    }
    rt::RtFluidStage ready;
    if (!rt::rt_fluid_ready(change, ready)) {
        return true;
    }
    water_changes_ = change;
    if (ready.error != water::PakError::None) {
        std::fprintf(stderr, "[rt] water: %s's fluid pak was refused (%s): its water is the calibrated water's\n", stage.c_str(),
                     water::pak_error_name(ready.error));
    }
    water_scene_.load(water_device_, std::move(ready.water));
    return false;
}

// What the first traced frame would make, some of it (rt_warming.h). Every step asks the same makers that frame does, so what is
// made here is what it finds; what it wants besides, it makes itself.
bool RtWalk::warm(const RtWarmInput& in) {
    if (!backend_.started() || in.commands == nullptr || in.width == 0u || in.height == 0u || !in.allocate) {
        return warming_.state() == RtWarming::State::Finished;
    }
    struct Work final : RtWarmWork {
        RtWalk& walk;
        const RtWarmInput& in;
        RtPlan plan;
        bool stage_waits = false;
        Work(RtWalk& w, const RtWarmInput& i) : walk(w), in(i) {}
        RtWarmResult warm(RtWarmStep step, const RtWarmUntil& until) override {
            switch (step) {
                case RtWarmStep::Programs:
                    if (!in.water || !walk.water_scene_.loaded()) {
                        return RtWarmResult::Done;
                    }
                    if (const bool whole = walk.water_device_.make_programs(&until.at); walk.water_device_.programs_left()) {
                        return RtWarmResult::More;
                    } else {
                        return whole ? RtWarmResult::Done : RtWarmResult::Refused;
                    }
                case RtWarmStep::Images:
                    if (!walk.ensure_cache(plan.cache, in.frame_index) ||
                        !walk.ensure_images(in.width, in.height, plan, in.frame_index, &until.at)) {
                        return RtWarmResult::Refused;
                    }
                    return walk.images_left_ ? RtWarmResult::More : RtWarmResult::Done;
                case RtWarmStep::Denoiser:
                    if (plan.denoised && !walk.denoiser_.prepare(walk.backend_, in.width, in.height, plan.preset.performance, walk.retiring(in.frame_index), &until.at)) {
                        return RtWarmResult::Refused;
                    }
                    return plan.denoised && walk.denoiser_.left() ? RtWarmResult::More : RtWarmResult::Done;
                case RtWarmStep::Water: {
                    if (!in.water || stage_waits) {
                        return stage_waits ? RtWarmResult::More : RtWarmResult::Done;
                    }
                    if (!walk.water_scene_.loaded()) {
                        return RtWarmResult::Done;
                    }
                    walk.water_device_.begin_frame(rt::RtWaterFrame{in.commands, in.frame_slot, in.descriptors, in.graphics_queue, in.frame_index,
                                                                    [this](std::size_t bytes, std::size_t alignment) {
                                                                        const RtUpload at = in.allocate(bytes, alignment);
                                                                        return rt::RtWaterUpload{at.cpu, at.gpu};
                                                                    },
                                                                    {}});
                    const bool made = walk.water_scene_.warm(walk.water_device_, in.eye, &until.at);
                    walk.water_device_.end_frame();
                    return made ? RtWarmResult::Done : RtWarmResult::More;
                }
                case RtWarmStep::Structures:
                    walk.geometry_.frame(in.commands, in.frame_slot, in.frame_index, in.budget_triangles, &until.at);
                    walk.backend_.begin(in.commands, in.frame_slot, in.descriptors);
                    return walk.geometry_.stats().waiting != 0u ? RtWarmResult::More : RtWarmResult::Done;
                case RtWarmStep::Count: break;
            }
            return RtWarmResult::Done;
        }
    } work{*this, in};
    RtPlanInput plan_in;
    plan_in.scene = plan_in.depth = plan_in.rows = true;
    plan_in.guides = in.guides;
    plan_in.roughness_apart = in.guide_form.roughness_apart;
    plan_in.lamps = plan_in.lines = in.lamps && lights_level(in.parts) != 0u;
    plan_in.sun = sun_level(in.parts) != 0u;
    plan_in.indirect = indirect_level(in.parts) != 0u;
    plan_in.reflect = reflect_level(in.parts) != 0u;
    plan_in.volume = in.air && volume_level(in.parts) != 0u;
    plan_in.bounce = rt_light_bounces(in.parts);
    plan_in.denoiser = rt::nrd_library() != nullptr;
    plan_in.preset = rt_denoise_preset(in.parts);
    release_retired(in.frame_index);
    last_frame_ = in.frame_index;
    backend_.frame(in.frame_slot);
    backend_.begin(in.commands, in.frame_slot, in.descriptors);
    work.stage_waits = in.water && follow_water_stage();
    plan_in.clear = (in.clear || (in.water && water_scene_.loaded())) && transmit_level(in.parts) != 0u;
    work.plan = layout_plan(plan_in, in.parts);
    const RtWarmKey key{in.device, water_changes_, in.width, in.height, in.parts, in.guides};
    const bool finished = warming_.frame(key, in.share_ms, work);
    backend_.end();
    return finished;
}

RtFrameReport RtWalk::frame(const RtFrameInput& in) {
    RtFrameReport report;
    if (!rt::rt_active() || !backend_.started()) {
        report.why = "ray tracing is not active";
        return report;
    }
    release_retired(in.frame_index);
    if (!in.guides) {
        free_light_images(in.frame_index);
    }
    rings_placed_ = sheet_drawn_ = false;  // place_water's, this frame's alone
    sea_now_ = {};
    ring_bodies_placed_.fill(false);
    ringed_items_.clear();
    const auto tell = [&](const char* why) {
        report.why = why;
        if (why != told_) {
            told_ = why;
            std::fprintf(stderr, "[rt] frame %llu: no pass recorded: %s\n", static_cast<unsigned long long>(in.frame_index), why);
        }
    };
    if (in.commands == nullptr || in.width == 0u || in.height == 0u || !in.allocate) {
        tell("the frame gave no commands, size or upload memory");
        return report;
    }
    const unsigned slot = in.frame_slot;
    backend_.frame(slot);
    // The pass times (rt-pass-times, and a benchmark's windows): the real-time graph's alone (the references run a pass
    // many times a frame); the slot's last finished frame's times into the window first.
    // The first traced frame's time by its parts, told once a start: what it still had to make itself (F-025, rt_warming.h).
    const bool first = !first_told_;
    std::array<double, 6> first_ms{};
    auto first_last = std::chrono::steady_clock::now();
    const auto first_mark = [&](std::size_t part) {
        if (first) {
            const auto now = std::chrono::steady_clock::now();
            first_ms[part] += std::chrono::duration<double, std::milli>(now - first_last).count();
            first_last = now;
        }
    };
    timing_ = (::galaxy::rt_diagnosing(::galaxy::kRtDiagnosePassTimes) || ::galaxy::bench::tracer_timed()) && !in.reference && !in.paths;
    if (timing_) {
        cpu_parts_.start();
        read_pass_times(slot, in.width, in.height, in.parts, in.graphics_queue);
        // The tracer's whole graphics work from here (its builds) to its last pass: the graphics side of the queues'
        // spans (Backend::queue_times), beside the water's async submission.
        backend_.begin(in.commands, slot, in.descriptors);
        backend_.time_mark(rt::kTimedTracer, false);
        backend_.end();
    }
    // The structures first: the builds the frame can afford, so a mesh built here can be named below. The geometry opens
    // the commands itself, without the frame's descriptors; the passes' begin below gives them.
    geometry_.frame(in.commands, slot, in.frame_index, in.budget_triangles);
    first_mark(0u);
    if (timing_) {
        cpu_parts_.mark(0u);
    }
    backend_.begin(in.commands, slot, in.descriptors);
    const auto finish = [&]() { backend_.end(); };
    // A walk that ends with nothing traced: the glue has moved the eye's last view on, so what the histories hold is no
    // longer the frame before's.
    const auto give_up = [&]() {
        history_ = false;
        finish();
    };
    // The cook's micromaps of meshes built by now: copied into the tracer's buffers here, built by the geometry's next
    // frame (its builds recorded before this frame's passes read the structures they replace).
    micromaps_.frame();
    pose_skins(in, report);
    first_mark(1u);
    if (timing_) {
        cpu_parts_.mark(1u);
    }
    // The stage's water (rt_water_scene.h): its compute in the async queue's commands beside the visibility (serial in
    // these on a device without the queue, or a frame that filled the stage's resources into them), its falls and
    // medium for the clear layer below.
    falls_now_ = in.falls;
    std::memcpy(water_medium_now_, in.water_medium, sizeof(water_medium_now_));
    if (in.water) {
        (void)follow_water_stage();
    }
    if (in.water && water_scene_.loaded()) {
        if (!water_programs_) {
            water_programs_ = true;
            if (!water_device_.make_programs()) {
                std::fprintf(stderr, "[rt] water: a program of the water's was refused (this build holds no water shaders, or the driver)\n");
            }
        }
        water_device_.begin_frame(rt::RtWaterFrame{in.commands, slot, in.descriptors, in.graphics_queue, in.frame_index,
                                                   [&in](std::size_t bytes, std::size_t alignment) {
                                                       const RtUpload at = in.allocate(bytes, alignment);
                                                       return rt::RtWaterUpload{at.cpu, at.gpu};
                                                   },
                                                   in.submit_so_far, timing_ && ahead_frame_ == in.frame_index});
        const std::vector<std::string> water_why = water_scene_.record(water_device_, in.water_view);
        if (!water_why.empty() && water_why.front() != water_told_) {
            water_told_ = water_why.front();
            std::fprintf(stderr, "[rt] frame %llu: the water's work was refused: %s\n", static_cast<unsigned long long>(in.frame_index),
                         water_told_.c_str());
        }
        std::uint32_t falls_format = 0u;
        if (const void* falls = water_scene_.falls_view(water_device_, falls_format); falls != nullptr) {
            falls_now_ = rt::TextureView{const_cast<void*>(falls), falls_format};
        }
        // The sea for the passes (place_water names it in the table): asked for within the water's frame, as the falls are.
        if (std::array<rt::RtWaterScene::View, rt::kPassSea> sea{}; water_scene_.sea_views(water_device_, sea)) {
            for (std::size_t i = 0; i < sea.size(); ++i) {
                sea_now_[i] = rt::TextureView{const_cast<void*>(sea[i].texture), sea[i].format};
            }
        }
        std::memcpy(water_medium_now_, water_scene_.medium().values, sizeof(water_medium_now_));
        water_device_.end_frame();
        refit_water(report);
    } else {
        water_rings_.clear();
    }

    // The scene: every instance whose mesh has a structure, placed by the GPU from the frame's rows. One whose mesh
    // waits is asked for (the geometry builds what was drawn first).
    first_mark(2u);
    if (timing_) {
        cpu_parts_.mark(2u);
    }
    scene_.begin();
    water_box_ = {};
    const auto holds_water = [&](std::uint32_t mask, const std::array<float, 4>& at) {
        if ((mask & rt::kMaskWater) != 0u) {
            water_box_.take(at, in.wave_origin);
        }
    };
    // The water draws whose item the traced rings take, and whose flat copies no ray meets this frame (find_water_items).
    const WaterItems water_items = find_water_items(in);
    ringed_items_.clear();
    for (std::size_t n = 0; n < in.instances.size(); ++n) {
        const RtInstanceIn& instance = in.instances[n];
        const std::uint8_t owner = water_items.instances[n];
        if (water_items.hidden[owner]) {
            ringed_items_.emplace_back(instance.id, owner);
        }
        const std::uint64_t name = geometry_.name(instance.key);
        if (name == 0u) {
            geometry_.drawn_at(instance.key, 0.0f);
            ++report.waiting;
            continue;
        }
        report.water_hidden += water_items.hidden[owner] ? 1u : 0u;
        const RtPlacedAs as = rt_placed_as(in.items, instance.id, instance.mask);
        const std::uint32_t mask = water_items.hidden[owner] ? 0u : as.mask;
        scene_.place(instance.rows_at, instance.id, mask, name, instance.faces, instance.kind);
        holds_water(mask, instance.water_at);
        if (as.candidate) {
            scene_.mark_not_opaque();
        }
        if (instance.mirror_view) {
            scene_.mark_mirror_view();
        }
    }
    for (std::size_t i = 0; i < in.skins.size() && i < posed_.size(); ++i) {
        const std::uint8_t owner = water_items.skins[i];
        if (water_items.hidden[owner]) {
            ringed_items_.emplace_back(in.skins[i].id, owner);
        }
        const std::uint64_t name = posed_[i] != 0u ? geometry_.name(in.skins[i].key) : 0u;
        if (name == 0u) {
            report.waiting += posed_[i];  // posed, its first build still to come
            continue;
        }
        report.water_hidden += water_items.hidden[owner] ? 1u : 0u;
        const RtPlacedAs as = rt_placed_as(in.items, in.skins[i].id, in.skins[i].mask);
        const std::uint32_t mask = water_items.hidden[owner] ? 0u : as.mask;
        scene_.place_in_view(in.skins[i].id, mask, name, in.skins[i].faces, in.skins[i].kind);
        holds_water(mask, in.skins[i].water_at);
        if (as.candidate) {
            scene_.mark_not_opaque();
        }
        if (in.skins[i].mirror_view) {
            scene_.mark_mirror_view();
        }
    }
    // The water's displaced rings (refit_water) under their bodies' water items.
    place_water(water_items, in, report);
    // The particles' quads (pose_particles), in the tracer's world as a posed skin's vertices are: placed by the camera's
    // view, under their own mask bit (met by no ray that does not ask for them), a card a ray can pass.
    if (frame_particles_item != kNoParticlesItem && frame_particles_item < in.items.size() / kRtItemWords && particles_.live() != 0u) {
        const std::uint64_t name = geometry_.name(kParticlesKey);
        if (name != 0u) {
            scene_.place_in_view(frame_particles_item, rt::kMaskParticles, name, rt::Faces::Front, rt::kKindCard);
        } else {
            ++report.waiting;  // the quads' first build still to come
        }
    }
    const std::span<const rt::PlacedInstance> placed = scene_.placed();
    report.instances = static_cast<std::uint32_t>(placed.size());
    const bool rows = in.mesh[rt::kPassMeshArenas].at != 0u && in.mesh[rt::kPassMeshArenas].bytes != 0u;
    const RtUpload frame_constants = in.allocate(kRtFrameConstantBytes, 256u);
    if (frame_constants.cpu == nullptr) {
        tell("the frame's upload memory is full");
        give_up();
        return report;
    }
    const char* scene_why = nullptr;  // why the instances gave no scene, when they did not
    if (placed.empty() || !rows) {
        scene_why = nullptr;  // rt_plan names it
    } else if (!ensure_instance_buffer(static_cast<std::uint32_t>(placed.size()), in.frame_index)) {
        scene_why = "the device has no memory for the instances' buffer";
    } else {
        // The placed instances, then the translations of those placed at one (rt::kPlaceFromViewAt: the water's rings).
        const std::span<const std::array<float, 4>> translations = scene_.translations();
        const std::size_t record_bytes = placed.size_bytes() + translations.size_bytes();
        const RtUpload records = in.allocate(record_bytes, 256u);
        const RtUpload constants = in.allocate(256u, 256u);
        scene_why = "the frame's upload memory is full";
        if (records.cpu != nullptr && constants.cpu != nullptr) {
            std::memcpy(records.cpu, placed.data(), placed.size_bytes());
            if (!translations.empty()) {
                std::memcpy(static_cast<std::byte*>(records.cpu) + placed.size_bytes(), translations.data(), translations.size_bytes());
            }
            rt::PassBinds binds;
            std::uint32_t records_at = 0u;
            binds.buffers[0] = backend_.view_of(records.gpu, record_bytes, records_at);
            binds.mesh[rt::kPassMeshArenas] = in.mesh[rt::kPassMeshArenas];
            binds.write_buffer = instance_buffer_;
            InstanceConstants ic{};
            ic.count[0] = static_cast<std::uint32_t>(placed.size());
            ic.count[1] = records_at;
            ic.count[2] = in.mesh_at[rt::kPassMeshArenas];
            ic.count[3] = 0u;
            std::memcpy(ic.view, in.eye_from_world, sizeof(ic.view));
            ic.form[0] = static_cast<std::uint32_t>(backend_.instance_form());
            std::memcpy(constants.cpu, &ic, sizeof(ic));
            binds.constants = {constants.gpu, 256u};
            backend_.buffer_for(instance_buffer_, false);
            scene_why = "the instances' pass was not recorded (no shader, or the driver refused it)";
            if (backend_.dispatch(RtShader::Instances, binds, ceil_div(static_cast<unsigned>(placed.size()), 64u), 1u)) {
                backend_.buffer_for(instance_buffer_, true);
                const gpu::Address address = backend_.buffer_address(instance_buffer_);
                report.scene = address != 0u && scene_.build_placed(address, in.frame_index);
                scene_why = report.scene ? nullptr : "the top-level structure was not built (no memory, or an id past the table)";
            }
        }
    }

    RtPlanInput plan_in;
    plan_in.scene = report.scene;
    plan_in.depth = in.depth.texture != nullptr;
    plan_in.rows = rows;
    plan_in.reference = in.reference;
    plan_in.paths = in.paths;
    plan_in.guides = in.guides;
    plan_in.roughness_apart = in.guide_form.roughness_apart;
    plan_in.signals = in.signals;
    plan_in.signal = in.signal;
    plan_in.lamps = in.emitters != nullptr && !in.emitters->emitters().empty() && lights_level(in.parts) != 0u;
    plan_in.lines = plan_in.lamps && in.emitters->strands() != 0u;
    plan_in.sun = sun_level(in.parts) != 0u;
    if (timing_) {
        cpu_parts_.mark(3u);
    }
    plan_in.indirect = indirect_level(in.parts) != 0u;
    plan_in.reflect = reflect_level(in.parts) != 0u;
    plan_in.clear = in.clear && transmit_level(in.parts) != 0u;
    plan_in.bounce = rt_light_bounces(in.parts);
    // The light volume where the stage has air, wherever the camera is under water (the water the medium on the eye's
    // way, rt_scatter.hlsl: its scattered light and the lamps' glow in it, in a stage with no air too), and wherever a
    // beam's cone shines (its own dust lit in a stage with no air).
    plan_in.volume = ((in.air > 0.0f && std::isfinite(in.air)) || in.under_water || eye_halves(in) || in.beams) && volume_level(in.parts) != 0u;
    plan_in.denoiser = rt::nrd_library() != nullptr;
    plan_in.preset = rt_denoise_preset(in.parts);
    const RtPlan plan = rt_plan(plan_in);
    if (!plan.denoised) {
        denoiser_.release(retiring(in.frame_index));
    }
    first_mark(3u);
    if (plan.count == 0u) {
        tell(scene_why != nullptr && plan_in.depth ? scene_why : plan.why != nullptr ? plan.why : "nothing to trace");
        give_up();
        return report;
    }
    const RtPlan layout = layout_plan(plan_in, in.parts);
    if (!ensure_cache(plan.cache || plan.paths, in.frame_index) || !ensure_images(std::max(in.image_width, in.width), std::max(in.image_height, in.height), layout, in.frame_index)) {
        image_failures_ += 1u;
        tell("the device has no memory for the tracer's images");
        give_up();
        return report;
    }
    if (plan.denoised && !denoiser_.prepare(backend_, images_width_, images_height_, plan.preset.performance, retiring(in.frame_index))) {
        tell(denoiser_.why());
        give_up();
        return report;
    }
    first_mark(4u);
    image_failures_ = 0u;
    parity_ = walk_count_ & 1u;
    if (in.width != drawn_width_ || in.height != drawn_height_) {
        drawn_width_ = in.width;
        drawn_height_ = in.height;
        whole_walks_ = 2u;
    }
    const unsigned wide = whole_walks_ != 0u ? images_width_ : in.width, high = whole_walks_ != 0u ? images_height_ : in.height;
    // (Another denoiser starts again: what the one before kept is not all its own.)
    const bool history = history_ && plan.guides == guides_before_ && !in.cut && !in.no_history && in.frame_index - last_frame_ <= kRtMostFramesApart;
    report.history = history;
    report.cut = in.cut;

    // The item table (t1) and the light sets (t2).
    // The water rings' table (place_water) after the items and their blocks.
    const std::size_t water_table_at = (in.items.size_bytes() + 15u) & ~std::size_t{15u};
    // After it the closure's table of shares (surface_closure.hlsli pbr_dfg, at g_sky.w).
    const std::size_t shares_at = (water_table_at + water_table_.size() * 4u + 15u) & ~std::size_t{15u};
    const std::size_t item_bytes = shares_at + sizeof(pbr::kShadeDfg);
    const std::size_t set_bytes = std::max<std::size_t>(in.sets.size_bytes(), 16u);
    const RtUpload items = in.allocate(item_bytes, 256u);
    const RtUpload sets = in.allocate(set_bytes, 256u);
    if (items.cpu == nullptr || sets.cpu == nullptr) {
        tell("the frame's upload memory is full");
        give_up();
        return report;
    }
    std::memset(items.cpu, 0, item_bytes);
    if (!in.items.empty()) {
        std::memcpy(items.cpu, in.items.data(), in.items.size_bytes());
        // The water draws the rings take: named by no pixel of the clear layer (rt_water_vis.hlsli).
        auto* const words = static_cast<std::uint32_t*>(items.cpu);
        const std::size_t count = in.items.size() / kRtItemWords;
        for (const auto& [id, owner] : ringed_items_) {
            if (ring_bodies_placed_[owner] && id < count) {
                words[std::size_t{id} * kRtItemWords + 1u] |= kRtItemRinged;
                words[std::size_t{id} * kRtItemWords + kRtItemRingWord] = item_rings_[owner];
            }
        }
    }
    if (!water_table_.empty()) {
        auto* const table = static_cast<std::byte*>(items.cpu) + water_table_at;
        std::memcpy(table, water_table_.data(), water_table_.size() * 4u);
    }
    std::memcpy(static_cast<std::byte*>(items.cpu) + shares_at, pbr::kShadeDfg, sizeof(pbr::kShadeDfg));
    std::memset(sets.cpu, 0, set_bytes);
    if (!in.sets.empty()) {
        std::memcpy(sets.cpu, in.sets.data(), in.sets.size_bytes());
    }
    // The primary visibility's table (t3 of the visibility passes, rt_primary_vis.hlsl): the items the frame's table holds,
    // the water slots given, then each slot's item; then the frame list's items mapped, and by list item the tracer's
    // item from 1 (frame_vis_items, 0: none), through which a raster word's list item names the tracer's
    // (vis_buffer.h vis_list_lookup).
    const std::span<const std::uint32_t> water = frame_water_slots.items();
    const std::span<const std::uint32_t> list_map = rt_vis_list_map(frame_vis_items);
    const std::size_t vis_table_bytes = rt_vis_table_bytes(water.size(), list_map.size());
    const RtUpload vis_table = in.allocate(vis_table_bytes, 256u);
    if (vis_table.cpu == nullptr) {
        tell("the frame's upload memory is full");
        give_up();
        return report;
    }
    {
        rt_vis_table_write(static_cast<std::uint32_t>(in.items.size() / kRtItemWords), water, list_map, vis_table.cpu);
    }
    std::uint32_t vis_table_at = 0u;
    const rt::BufferView vis_table_view = backend_.view_of(vis_table.gpu, vis_table_bytes, vis_table_at);
    if (in.vis.texture == nullptr && !vis_missing_told_) {
        vis_missing_told_ = true;
        std::fprintf(stderr, "[rt] frame %llu: the renderer gives no visibility buffer: no pixel is named, each keeps the frame's own light\n",
                     static_cast<unsigned long long>(in.frame_index));
    }
    rt::PassBinds common;
    common.scene = scene_.structure();
    std::uint32_t items_at = 0u, sets_at = 0u;
    common.buffers[0] = backend_.view_of(items.gpu, item_bytes, items_at);
    common.buffers[1] = backend_.view_of(sets.gpu, set_bytes, sets_at);
    // t3: the emitters, the strands' segments (rt_common.hlsli rt_segment), then where the frame before's are in this list (a word each, at least one), then where this
    // list's were (four floats each, at least one); t4: the tiles' runs, then their entries (rt_frame.hlsli g_glow, g_kept).
    // The passes that shade hits (the sky and bounce light, the cache's update) find the shading frame (RtShadeFrame) and
    // the world light grid after the tiles' entries in t4, at `shade_at` (g_pass.w).
    const RtEmitterList* const lamps = in.emitters != nullptr && !in.emitters->emitters().empty() ? in.emitters : nullptr;
    const auto lay_emitters = [](std::uint8_t* d, const RtEmitterList& list) {
        std::memcpy(d, list.emitters().data(), list.emitters().size_bytes());
        if (!list.segments().empty()) {
            std::memcpy(d + list.emitters().size_bytes(), list.segments().data(), list.segments().size_bytes());
        }
    };
    std::uint32_t drops_at = 0u, tiles_at = 0u, remap_at = 0u, entries_at = 0u, shade_at = 0u;
    // The shading frame (t4) for every part that shades what its rays meet.
    const bool shades = plan.indirect || plan.reflect || plan.clear || plan.volume || plan.paths;
    const std::size_t lamp_tile_bytes = lamps != nullptr ? lamps->tiles().size_bytes() + lamps->entries().size_bytes() : 0u;
    const std::size_t shade_from = (lamp_tile_bytes + 255u) & ~std::size_t{255u};
    const std::size_t grid_bytes = shades && lamps != nullptr ? lamps->grid_words().size_bytes() : 0u;
    if (shades) {
        const std::size_t tile_bytes = shade_from + sizeof(RtShadeFrame) + grid_bytes;
        const RtUpload tiles = in.allocate(tile_bytes, 256u);
        RtUpload drops{};
        std::size_t drop_bytes = 16u;
        if (lamps != nullptr) {
            const std::size_t remap_words = std::max<std::size_t>(lamps->remap().size(), 1u);
            drop_bytes = lamps->emitters().size_bytes() + lamps->segments().size_bytes() + remap_words * 4u + lamps->places_before().size_bytes();
            drops = in.allocate(drop_bytes, 256u);
        }
        if (tiles.cpu != nullptr && (lamps == nullptr || drops.cpu != nullptr)) {
            auto* const t = static_cast<std::uint8_t*>(tiles.cpu);
            std::memset(t, 0, tile_bytes);
            RtShadeFrame frame{};
            if (lamps != nullptr) {
                const std::size_t emitter_bytes = lamps->emitters().size_bytes() + lamps->segments().size_bytes();
                const std::size_t remap_words = std::max<std::size_t>(lamps->remap().size(), 1u);
                auto* const d = static_cast<std::uint8_t*>(drops.cpu);
                std::memset(d, 0, drop_bytes);
                lay_emitters(d, *lamps);
                if (!lamps->remap().empty()) {
                    std::memcpy(d + emitter_bytes, lamps->remap().data(), lamps->remap().size_bytes());
                }
                std::memcpy(d + emitter_bytes + remap_words * 4u, lamps->places_before().data(), lamps->places_before().size_bytes());
                std::memcpy(t, lamps->tiles().data(), lamps->tiles().size_bytes());
                std::memcpy(t + lamps->tiles().size_bytes(), lamps->entries().data(), lamps->entries().size_bytes());
                common.buffers[2] = backend_.view_of(drops.gpu, drop_bytes, drops_at);
                remap_at = static_cast<std::uint32_t>(emitter_bytes);
                entries_at = static_cast<std::uint32_t>(lamps->tiles().size_bytes());
                std::memcpy(frame.axis, lamps->grid_axis(), sizeof(frame.axis));
                frame.grid[0] = static_cast<std::uint32_t>(sizeof(RtShadeFrame));
                frame.grid[1] = frame.grid[0] + kRtGridCells * 2u * 4u;
                frame.grid[2] = lamps->grid_entries() != 0u ? 1u : 0u;
                std::memcpy(t + shade_from + sizeof(RtShadeFrame), lamps->grid_words().data(), grid_bytes);
            }
            // The dome against its own mean (rt_shade.hlsli rt_sky_lighting): a channel's mean at least a tenth of the
            // mean luminance.
            if (in.dome_mean > 1e-3f && std::isfinite(in.dome_mean)) {
                frame.look[2] = 1.0f / in.dome_mean;
                if (in.dome_colour[0] + in.dome_colour[1] + in.dome_colour[2] > 0.0f) {
                    for (unsigned c = 0; c < 3u; ++c) {
                        frame.dome[c] = 1.0f / std::max(in.dome_colour[c], 0.1f * in.dome_mean);
                    }
                    frame.dome[3] = 1.0f;
                }
            }
            frame.grid[3] = static_cast<std::uint32_t>(in.frame_index);
            std::memcpy(t + shade_from, &frame, sizeof(frame));
            common.buffers[3] = backend_.view_of(tiles.gpu, tile_bytes, tiles_at);
            shade_at = tiles_at + static_cast<std::uint32_t>(shade_from);
        } else {
            std::fprintf(stderr, "[rt] frame %llu: the upload memory is full: no emitters, no shading frame\n",
                         static_cast<unsigned long long>(in.frame_index));
        }
    } else if (lamps != nullptr) {
        const std::size_t emitter_bytes = lamps->emitters().size_bytes() + lamps->segments().size_bytes();
        const std::size_t remap_words = std::max<std::size_t>(lamps->remap().size(), 1u);
        const std::size_t drop_bytes = emitter_bytes + remap_words * 4u + lamps->places_before().size_bytes();
        const std::size_t tile_bytes = lamps->tiles().size_bytes() + lamps->entries().size_bytes();
        const RtUpload drops = in.allocate(drop_bytes, 256u);
        const RtUpload tiles = in.allocate(tile_bytes, 256u);
        if (drops.cpu != nullptr && tiles.cpu != nullptr) {
            auto* const d = static_cast<std::uint8_t*>(drops.cpu);
            std::memset(d, 0, drop_bytes);
            lay_emitters(d, *lamps);
            if (!lamps->remap().empty()) {
                std::memcpy(d + emitter_bytes, lamps->remap().data(), lamps->remap().size_bytes());
            }
            std::memcpy(d + emitter_bytes + remap_words * 4u, lamps->places_before().data(), lamps->places_before().size_bytes());
            auto* const t = static_cast<std::uint8_t*>(tiles.cpu);
            std::memcpy(t, lamps->tiles().data(), lamps->tiles().size_bytes());
            std::memcpy(t + lamps->tiles().size_bytes(), lamps->entries().data(), lamps->entries().size_bytes());
            common.buffers[2] = backend_.view_of(drops.gpu, drop_bytes, drops_at);
            common.buffers[3] = backend_.view_of(tiles.gpu, tile_bytes, tiles_at);
            remap_at = static_cast<std::uint32_t>(emitter_bytes);
            entries_at = static_cast<std::uint32_t>(lamps->tiles().size_bytes());
        } else {
            std::fprintf(stderr, "[rt] frame %llu: the upload memory is full: no emitters\n", static_cast<unsigned long long>(in.frame_index));
        }
    }
    const bool lit_by_lamps = lamps != nullptr && common.buffers[2].bytes != 0u;
    const bool shading_frame = shades && common.buffers[3].bytes != 0u;
    common.textures[0] = in.depth;
    for (unsigned i = 0; i < rt::kPassSea; ++i) {
        common.sea[i] = sea_now_[i];  // t32 up (rt_sea.hlsli); none made: null views, never read (the table names no sea)
    }
    common.textures[2] = in.sky;  // t7 g_sky_picture (rt_sky.hlsli); none: a null view, never read (g_sky_faces.x 0)
    common.textures[3] = in.edge;  // t8 g_edge_picture (rt_apply.hlsl); none: a null view, never read (g_clip.z kClipEdge 0)
    for (unsigned i = 0; i < rt::kPassMeshBuffers; ++i) {
        common.mesh[i] = in.mesh[i];
    }
    common.counters = true;

    RtFrameConstants fc{};
    std::memcpy(fc.ray, in.ray, sizeof(fc.ray));
    std::memcpy(fc.depth, in.depth_terms, sizeof(fc.depth));
    std::memcpy(fc.viewport, in.viewport, sizeof(fc.viewport));
    fc.at[0] = items_at;
    fc.at[1] = sets_at;
    if (lit_by_lamps) {
        fc.at[2] = drops_at;
        fc.at[3] = tiles_at;
        fc.glow[0] = drops_at;
        fc.glow[1] = tiles_at;
        fc.glow[2] = tiles_at + entries_at;
        fc.glow[3] = static_cast<std::uint32_t>(lamps->emitters().size());
        fc.grid[0] = lamps->across();
        fc.grid[1] = lamps->down();
        fc.grid[2] = kRtEmitterTile;
        fc.grid[3] = lamps->strands();
        fc.kept[0] = drops_at + remap_at;
        fc.kept[1] = history ? lamps->count_before() : 0u;
    }
    // The path tracer's means go on where the frame before ran it, the eye is within a tenth of a pixel of the view they
    // began at (rt_view_held_since) and the world stood since the frame before (stage_seconds): else they start again,
    // from this view of this world. By the view alone, a camera placed before the world was held kept the moving world's
    // paths in the held picture's means. rt-paths-held: a frame the world moved in traces kRtPathsMoving, which the next
    // drops.
    const bool world_held = in.stage_seconds == paths_seconds_;
    paths_seconds_ = in.stage_seconds;
    const bool paths_whole = world_held || !in.paths_held;
    const std::uint32_t paths_each = paths_whole ? kRtPathsEach : kRtPathsMoving;
    const bool paths_history = history && paths_before_ && world_held && paths_whole_ && rt_view_held_since(paths_began_, in);
    paths_whole_ = paths_whole;
    if (!paths_history) {
        std::memcpy(paths_began_, in.world_from_eye, sizeof(paths_began_));
    }
    // The path tracer's seeds count from its means' start, not the run's frames: a picture's paths are then the same
    // whatever the run drew before it: a reference made again alone is the first one's to a level of 255 on some hundred
    // pixels of 4K.
    paths_frame_ = paths_history ? paths_frame_ + 1u : 0u;
    fc.more[1] = plan.paths ? paths_frame_ : walk_count_;
    const bool sun = in.sun[0] != 0.0f || in.sun[1] != 0.0f || in.sun[2] != 0.0f;
    fc.more[2] = (sun ? kRtSunTraced : 0u) | (plan.guides ? kRtRawSignals : 0u) | (in.under_water ? kRtUnderWater : 0u) |
                  (in.landing_cue ? kRtLandingCue : 0u) |
                  (in.view & 7u) << kRtViewShift | (in.wide ? kRtWideScene : 0u) | (in.count_items ? kRtCountItems : 0u) |
                  (in.far_glow ? kRtFarGlow : 0u) | (sun && in.sun_both_ways ? kRtSunBothWays : 0u) | (in.no_glow ? kRtNoGlowLight : 0u) |
                  (in.long_gap ? kRtLongGap : 0u) | (rings_placed_ || rt_items_hold(in.items, kRtItemClassWater) ? kRtHasWater : 0u) |
                  (rt_items_hold_paint(in.items) ? kRtHasPaint : 0u) | (rt_items_hold_bubbles(in.items) ? kRtHasBubbles : 0u) |
                  (rt_items_hold_shells(in.items) || rt_items_hold_paint(in.items) ? kRtHasShells : 0u) |
                  (rings_placed_ || rt_items_tint(in.items) ? kRtHasTints : 0u) |
                  (in.pass_counts ? kRtPassCounts : 0u);
    fc.more[3] = in.parts;
    fc.clip[0] = in.clip[0];
    fc.clip[1] = in.clip[1];
    fc.clip[2] = in.clip[2];
    fc.clip[3] = in.clip[3];
    std::memcpy(fc.sun, in.sun, sizeof(fc.sun));
    std::memcpy(&fc.stage[0], &in.decals[0], sizeof(float));  // g_stage.xy: the decals' first byte and count, as bits
    std::memcpy(&fc.stage[1], &in.decals[1], sizeof(float));
    fc.stage[2] = in.stage_seconds;
    fc.stage[3] = 0.035f;  // the landing cue's edge (rt_frame.hlsli g_stage.w: kDropTan)
    fc.look[3] = in.water_clear;  // the water's clear (the stage's row, rt_stages.tsv)
    std::memcpy(fc.look, in.wave_origin, sizeof(in.wave_origin));  // the waves' world origin (rt_common.hlsli rt_wave_world)
    std::memcpy(fc.mesh_at, in.mesh_at, sizeof(in.mesh_at));
    std::memcpy(fc.up, in.up, sizeof(fc.up));
    fc.sky[3] = std::bit_cast<float>(items_at + static_cast<std::uint32_t>(shares_at));
    std::memcpy(fc.ray_before, in.ray_before, sizeof(fc.ray_before));
    std::memcpy(fc.before, in.before_from_eye, sizeof(fc.before));  // g_before: the frame before's eye from this frame's
    fc.kept[2] = history ? 1u : 0u;
    const float history_scale = std::clamp(in.history_scale, 0.5f, 4.0f);
    std::memcpy(&fc.kept[3], &history_scale, sizeof(float));
    std::memcpy(fc.sun_light, in.sun_light, sizeof(fc.sun_light));
    std::memcpy(fc.sky_light, in.sky_light, sizeof(fc.sky_light));
    std::memcpy(fc.sky_glow, in.sky_glow, sizeof(fc.sky_glow));
    std::memcpy(fc.sky_up, in.sky_up, sizeof(fc.sky_up));
    std::memcpy(fc.sky_bright, in.sky_bright, sizeof(fc.sky_bright));
    std::memcpy(fc.sky_body, in.sky_body, sizeof(fc.sky_body));
    std::memcpy(fc.sky_body_way, in.sky_body_way, sizeof(fc.sky_body_way));
    std::memcpy(fc.room, in.room, sizeof(fc.room));
    std::memcpy(fc.sky_axis, in.sky_axis, sizeof(fc.sky_axis));
    water_box_.write(fc.water_low, fc.water_high);
    if (eye_halves(in)) {
        std::memcpy(fc.eye_sea, in.eye_sea, sizeof(fc.eye_sea));
        fc.water_low[3] = sheet_drawn_ ? 1.0f : 0.0f;  // rt_eye_sheet
    }
    fc.sky_faces[0] = in.sky.texture != nullptr ? 1.0f : 0.0f;  // rt_shade.hlsli rt_sky_drawn
    fc.sky_faces[2] = std::bit_cast<float>(water_table_.empty() ? 0u : static_cast<std::uint32_t>(water_table_at));
    std::memcpy(fc.world_from_eye, in.world_from_eye, sizeof(fc.world_from_eye));
    fc.water[0] = std::clamp(in.wave_scale, 0.01f, 1.0f);  // rt_waves.hlsli sea_calm
    {
        const water::WaterOptics& o = water::water_optics(in.water_kind);  // rt_common.hlsli rt_water_ratio, rt_water_body
        const float hue = std::isfinite(in.water_hue) ? std::clamp(in.water_hue, 0.0f, 1.0f) : o.hue;
        const float absorb[4] = {o.absorb.x, o.absorb.y, o.absorb.z, hue};
        const float body[4] = {o.deep.x, o.deep.y, o.deep.z, o.particle_ways};
        std::copy(std::begin(absorb), std::end(absorb), fc.water_absorb);
        std::copy(std::begin(body), std::end(body), fc.water_body);
        // The kind's fall, authored (rt_transmit.hlsl fall_water_light): never read off its deep colour.
        const float fall[4] = {o.fall_absorb / water::kFallStrandWay, o.fall_scatter / water::kFallStrandWay, in.texture_level, 0.0f};
        std::copy(std::begin(fall), std::end(fall), fc.fall);
    }
    fc.fall[3] = in.water_falls_phase;
    std::memcpy(fc.water_falls, in.water_falls, sizeof(fc.water_falls));
    std::memcpy(fc.lens, in.lens, sizeof(fc.lens));          // rt_apply.hlsl rt_lens
    // The radiance cache: there (bit 0) and its static points written this frame (bit 1), the update rays' stride, a
    // cell's most samples; cleared first where its key (the stage, the anchor) is new.
    if (plan.cache) {
        if (in.sharc_key != sharc_key_) {
            sharc_key_ = in.sharc_key;
            sharc_clear_ = true;
        }
        std::memcpy(fc.sharc_anchor, in.sharc_anchor, sizeof(fc.sharc_anchor));
        if (fc.sharc_anchor[3] <= 0.0f) {
            fc.sharc_anchor[3] = kSharcNearCell;
        }
        fc.sharc[0] = sharc_key_;
        // Bit 2: the cells age this frame. They age only while the view moves (or after a cut): a cell no ray met
        // while the eye stood still is one out of sight of a scene that did not change for it, not a stale one, so a
        // paused game, a held calibration picture or a still camera keeps every cell (rt_sharc.hlsl sharc_resolve).
        fc.sharc[1] = (shading_frame ? 3u : 0u) | (rt_view_held(in) && history ? 0u : 4u);
        fc.sharc[2] = rt_sharc_stride(in.parts);
        fc.sharc[3] = kRtSharcMostSamples;
    }
    std::memcpy(frame_constants.cpu, &fc, sizeof(fc));
    common.constants = {frame_constants.gpu, kRtFrameConstantBytes};
    if (plan.denoised) {
        rt::NrdFrame denoise;
        denoise.width = images_width_;
        denoise.height = images_height_;
        denoise.used_width = in.width;
        denoise.used_height = in.height;
        denoise.frame = walk_count_;
        denoise.restart = !history;
        std::memcpy(denoise.ray, in.ray, sizeof(denoise.ray));
        std::memcpy(denoise.eye_from_world, in.eye_from_world, sizeof(denoise.eye_from_world));
        std::memcpy(denoise.before_from_eye, in.before_from_eye, sizeof(denoise.before_from_eye));
        std::copy_n(in.sun, 3, denoise.to_sun);
        denoise.milliseconds = 1000.0f / 60.0f / std::clamp(in.history_scale, 0.05f, 20.0f);
        denoise.preset = plan.preset;
        denoise.validation = plan.shows;
        if (!denoiser_.begin(denoise)) {
            tell(denoiser_.why());
            give_up();
            return report;
        }
    }
    common.reads[rt::kPassReads - 1u] = image(RtRes::BlueNoise);  // t20, every pass that samples

    if (!noise_filled_) {
        noise_filled_ = fill_noise(in, common);
    }

    if (timing_) {
        cpu_parts_.mark(4u);
    }
    // Every pass in its order. A pass whose inputs an earlier pass of this frame did not write (no shader in this build,
    // the driver refused it) is not recorded: its outputs stay unwritten, so nothing reads them. `step` is g_pass.y;
    // `constants` the frame's constants the pass reads (the reference's sun passes each have their own sample's).
    std::array<std::uint8_t, kRtResCount> written{};
    const bool indirect_history = history && indirect_before_;
    const bool lit_history = history && seen_before_;  // the light on what the frame before showed
    groups_left_ = whole_walks_ == 0u && emptied_walks_ >= 2u;  // (rt_surface_groups.hlsli)
    const std::uint32_t level = indirect_level(in.parts);
    const std::uint32_t indirect_mode = level <= 2u ? kIndirectMedium : kIndirectHigh;
    // The clear layer's checkerboard (rt_checker.hlsli): its phase this frame, 0 for every pixel.
    const std::uint32_t checker = rt_clear_checker_phase(in.parts, std::uint64_t{in.width} * in.height, plan.paths, clear_before_, walk_count_);
    // The bounce light's and the reflections'. Where another denoiser takes them raw the composite fills the rest (rt_denoise_common.hlsli denoise_raw).
    const bool indirect_halved = rt_half_rays(in.parts, kPartIndirect, plan.guides), indirect_quartered = rt_quarter_bounce(in.parts, plan.guides);
    const bool reflect_halved = rt_half_rays(in.parts, kPartReflect, plan.guides), wide_halved = rt_half_wide_lobes(in.parts, plan.guides);
    const bool lamps_halved = rt_half_lamps(in.parts, plan.guides);
    rt::TextureView clear_items{};  // the clear layer's visibility buffer as its passes read it (t6)
    // A pass in two steps: staged (whether it can run, its binds, its constants, its groups; the cache in the use it
    // has for it) and recorded (dispatched, and what it wrote noted). A level of the schedule is staged whole, its
    // images prepared in one batch of barriers, then recorded (below).
    struct Staged {
        std::size_t node = 0u;
        unsigned groups[2]{};
        bool ready = false;
    };
    const auto stage = [&](std::size_t node_index, std::uint32_t step, const decltype(common.constants)& constants,
                           rt::PassBinds& binds) {
        Staged staged;
        staged.node = node_index;
        const RtNode& node = kRtNodes[node_index];
        bool ready = true;
        for (const RtRes res : node.reads) {
            if (res == RtRes::None || is_before(res) || rt_optional_read(node, res)) {
                continue;  // a frame with no history binds the pair's other image; the shader reads none (g_kept.z 0)
            }
            ready = ready && written[static_cast<std::size_t>(res)] != 0u;
        }
        if (node.shader != RtShader::PrimaryVis) {
            ready = ready && written[static_cast<std::size_t>(node.clear ? RtRes::ItemMap2 : RtRes::ItemMap)] != 0u;
        }
        // The cache's passes, the gather, the reflections and the clear layer's light shade hits: they need the shading
        // frame in t4.
        if (node.shader == RtShader::SharcUpdate || node.shader == RtShader::IndirectSky || node.shader == RtShader::Indirect || node.shader == RtShader::Reflect ||
            node.shader == RtShader::Transmit || node.shader == RtShader::Clear || node.volume || node.shader == RtShader::Reference ||
            node.shader == RtShader::TransmitReference) {
            ready = ready && shading_frame;
        }
        binds = common;
        binds.constants = constants;
        if (node.clear && node.shader != RtShader::PrimaryVis) {
            binds.textures[1] = clear_items;  // t6: the clear layer's visibility buffer
        }
        if (node.shader == RtShader::PrimaryVis) {
            backend_.buffer_for(clear_counts_, false);
            binds.write_buffer = clear_counts_;
        } else if (node.grid == RtGrid::ClearTiles) {
            backend_.buffer_for(clear_counts_, true);
            binds.reads[19u - 9u] = image(RtRes::ClearTiles);  // t19
            binds.groups = clear_counts_;
            binds.groups_at = tile_groups(node.shader == RtShader::Transmit ? RtClearTiles::Water : RtClearTiles::Any,
                                          node.shader == RtShader::Sun ? 0u : checker != 0u && (node.shader == RtShader::Transmit || node.shader == RtShader::Clear) ? 1u : 2u);
        }
        if (node.shader == RtShader::PrimaryVis) {
            // What the raster drew (t8) and the visibility table (t3, at g_pass.w): the lookup's inputs.
            binds.textures[3] = node.clear ? in.water_vis : in.vis;
            binds.buffers[2] = vis_table_view;
        } else if (node.shader == RtShader::Surface || node.shader == RtShader::Transmit || node.shader == RtShader::Clear ||
                   node.shader == RtShader::TransmitReference) {
            binds.textures[3] = falls_now_;  // t8: the stage's falls (rt_waves.hlsli g_falls); none: a null view, its height 0
        } else if (node.shader == RtShader::RrGuides && written[static_cast<std::size_t>(RtRes::ReflectHitInfo)] != 0u) {
            binds.textures[3] = backend_.image_to_read(image(RtRes::ReflectHitInfo));  // t8: how what a reflection shows moves
        }
        // The sun's part is on, and what it left is not there: no picture without its shadows.
        ready = ready && !(plan.denoised && plan.sun && (node.shader == RtShader::Apply || node.shader == RtShader::ReflectOut) &&
                           written[static_cast<std::size_t>(RtRes::SunOut)] == 0u);
        if (node.shader == kRtByPlugin) {
            staged.ready = ready;  // its passes have binds and constants of their own (record_denoiser)
            return staged;
        }
        ready = ready && bind_node(node, binds, plan);
        if (ready && node.cache != RtCache::None) {
            // Each table in the use this pass has of it (a table already there costs nothing); the clear writes both.
            for (std::uint32_t t = 0u; t < 2u; ++t) {
                const bool writes = node.shader == RtShader::SharcClear || binds.sharc_hash_write == sharc_hash_[t];
                if (writes || binds.sharc_hash_read == sharc_hash_[t]) {
                    backend_.buffer_for(sharc_hash_[t], !writes);
                    backend_.buffer_for(sharc_data_[t], !writes);
                }
            }
        }
        const RtUpload pass = ready ? in.allocate(256u, 256u) : RtUpload{};
        if (ready && pass.cpu != nullptr) {
            RtPassConstants pc{};
            pc.pass[0] = node.clear ? 1u : 0u;  // g_pass.x: the second layer (rt_frame.hlsli rt_second_layer)
            // g_pass.y: the step; primary-vis-clear's, 1 where the water's rings stand in the scene (rt_water_vis.hlsli).
            pc.pass[1] = node.shader == RtShader::PrimaryVis && node.clear ? (rings_placed_ || rt_items_ray_found(in.items) ? 1u : 0u) : step;
            const bool clear_filtered = !plan.paths;  // clear-time runs
            // primary-vis-clear: 1 where the layer's picture may hold anything off its tiles.
            pc.pass[2] = node.shader == RtShader::PrimaryVis && node.clear && !(clear_filtered && history && clear_before_) ? 1u : node.last;
            if (node.shader == RtShader::RawHold) {
                pc.pass[1] = groups_left_ ? 1u : 0u;  // g_pass.y: the groups that show no surface may be left as they are (rt_surface_groups.hlsli)
            }
            const auto ran = [&](RtRes res) { return written[static_cast<std::size_t>(res)] != 0u; };
            const bool scatter_ran = ran(RtRes::Scatter);
            const auto takes = [&](std::size_t read) { return node.reads[read] != RtRes::None && ran(node.reads[read]); };  // bound and written
            // g_pass.w. The apply: bit 0 the lamps' raw light (t13), 1 the denoised diffuse (t14), 2 the raw I (t16), 3 the specular
            // picture (t17, rt_reflect_out.hlsl), 4 the air's scatter (t18, rt_scatter.hlsl), 5 the sun's V (t11: its part is on), 6 in the denoiser's form. A raw signal of a part
            // that is off is held empty: it is not read.
            pc.pass[3] = node.shader == RtShader::Apply && !node.reference
                             ? (takes(4u) && ran(RtRes::LightsRaw) ? 1u : 0u) | (takes(5u) ? 2u : 0u) | (takes(7u) && ran(RtRes::IndirectRaw) ? 4u : 0u) |
                                   (takes(8u) ? 8u : 0u) | (takes(9u) ? 16u : 0u) | (takes(2u) ? 32u : 0u) | (node.reads[2] == RtRes::SunOut ? 64u : 0u)
                         // The reference's has the sun's V alone, its samples' mean. Not told so, it showed every surface unshadowed.
                         : node.shader == RtShader::Apply ? 32u
                         : node.shader == RtShader::SharcUpdate || node.shader == RtShader::Transmit || node.shader == RtShader::Clear ||
                                 node.volume
                             ? shade_at
                             : 0u;
            if (node.shader == RtShader::Reference) {
                // g_pass.z bit 0 the means start again (no history, or the view moved), bit 2 the dome's counts; w the shading
                // frame; the paths a pixel this frame and the most the means keep.
                pc.pass[2] = (paths_history ? 0u : 1u) | 4u;
                pc.pass[3] = shade_at;
                pc.value[0][0] = static_cast<float>(paths_each);
                pc.value[0][1] = static_cast<float>(kRtPathsMost);
            } else if (node.shader == RtShader::TransmitReference) {
                // The same restart, the shading frame, the paths a pixel and the most kept (rt_transmit.hlsl's reference).
                pc.pass[2] = paths_history ? 0u : 1u;
                pc.pass[3] = shade_at;
                pc.value[0][0] = static_cast<float>(paths_each);
                pc.value[0][1] = static_cast<float>(kRtPathsMost);
            } else if (node.shader == RtShader::Sun) {
                // g_pass.y: the clear layer's pixels its passes show this frame are asked first (rt_sun.hlsl).
                pc.pass[1] = node.clear ? checker : 0u;
                // g_pass.w: the walk before's shadow and guide are there (t13, t14).
                pc.pass[3] = node.denoised && history && shade_before_ ? 1u : 0u;
            } else if (node.shader == RtShader::NrdPack) {
                // g_pass.y the two lights on a board, z the bounce's rays at a quarter of the pixels, w the lamps' rays ran, the bounce's, the mirrors', and the lamps'
                // unshadowed light of the walk before is there.
                pc.pass[1] = plan.preset.board ? 1u : 0u;
                pc.pass[2] = indirect_quartered ? 1u : 0u;
                pc.pass[3] = (takes(0u) && takes(1u) ? 1u : 0u) | (takes(2u) ? 2u : 0u) | (takes(3u) && takes(5u) ? 4u : 0u) |
                             (takes(9u) && history && whole_before_ ? 8u : 0u);
            } else if (node.shader == RtShader::Surface && !node.clear) {
                // g_pass.y 1: the ground water hides whole is named no surface, where the water's own picture is sure to be there (it
                // was in the walk before) and nothing else reads the surface under it: an outside denoiser's guides, the path-traced
                // reference, a developer's view.
                pc.pass[1] = plan.clear && clear_before_ && !plan.paths && !plan.reference && !plan.guides && in.view == 0u &&
                                     written[static_cast<std::size_t>(RtRes::Material2)] != 0u
                                 ? 1u
                                 : 0u;
                // g_pass.w 1: this frame's clear layer says on which side of the sea each pixel is, whoever reads the surface.
                pc.pass[3] = plan.clear && written[static_cast<std::size_t>(RtRes::Material2)] != 0u ? 1u : 0u;
            } else if (node.shader == RtShader::PrimaryVis) {
                pc.pass[3] = vis_table_at;  // g_pass.w: the visibility table's first byte in t3
            } else if (node.shader == RtShader::Clear) {
                pc.pass[1] = checker;
                // g_pass.z bit 1: the air's scatter is bound (t18); bit 3: its filter over time follows and takes light (not the
                // path-traced reference's).
                pc.pass[2] = (scatter_ran ? 2u : 0u) | (clear_filtered ? 8u : 0u);
            } else if (node.shader == RtShader::Volume || node.shader == RtShader::VolumeReference) {
                pc.pass[1] = volume_preset(volume_level(in.parts));
                pc.pass[2] = history && volume_before_ && (node.shader == RtShader::Volume || paths_history) ? 1u : 0u;
            } else if (node.shader == RtShader::Scatter) {
                pc.value[0][0] = in.air;
                pc.value[0][1] = in.air_colour[0];  // the air's colour (rt_scatter.hlsl)
                pc.value[0][2] = in.air_colour[1];
                pc.value[0][3] = in.air_colour[2];
            }
            if (node.shader == RtShader::Apply && in.landing_cue) {
                std::memcpy(pc.value, in.cue, sizeof(pc.value));  // the landing cue's line (rt_apply.hlsl)
            }
            if (node.shader == RtShader::Lights || node.shader == RtShader::LineLight || node.shader == RtShader::LineShine) {
                pc.pass[1] = lamps_halved ? 1u : 0u;  // g_pass.y: the checkerboard (rt_lines.hlsli)
                pc.pass[2] = plan.denoised && node.shader == RtShader::Lights ? 1u : 0u;  // z: their unshadowed light is kept (u3)
            }
            if (node.shader == RtShader::SharcUpdate) {
                pc.pass[2] = (takes(0u) ? 1u : 0u) | (takes(1u) ? 2u : 0u);  // g_pass.z: the sun as traced, the lamps' light are there to read
            }
            if (node.shader == RtShader::IndirectSky || node.shader == RtShader::IndirectTrace || node.shader == RtShader::Indirect) {
                // g_pass.y the mode; z bit 0 the reservoirs of the walk before, 1 the light on what it showed, 2 the dome's counts,
                // 3 half the pixels, 4 this frame's sun as traced is there to read; w the shading frame; the values this frame's eye from the
                // frame before's.
                pc.pass[1] = indirect_mode;
                pc.pass[2] = (indirect_history ? 1u : 0u) | (lit_history ? 2u : 0u) | 4u | (indirect_halved ? 8u : 0u) | (takes(8u) ? 16u : 0u) | (indirect_quartered ? 32u : 0u);
                pc.pass[3] = shade_at;
                std::memcpy(pc.value, in.eye_from_before, sizeof(pc.value));
            } else if (node.shader == RtShader::Reflect || node.shader == RtShader::ReflectTrace) {
                // g_pass.y 3 Ultra, 2 High, 1 below it; z bit 0 the light on what the walk before showed, 2 the lamps' highlights
                // are drawn (a glowing body leaves its lamp's share to them), 3 half the pixels, 5 half the pixels of the wide lobes; w the shading frame.
                pc.pass[1] = reflect_level(in.parts) == 3u ? ((in.parts & kRtPartsTwoRays) != 0u ? 3u : 2u) : 1u;
                pc.pass[2] = (lit_history ? 1u : 0u) | (ran(RtRes::LightsSpec) ? 4u : 0u) | (reflect_halved ? 8u : 0u) | (wide_halved ? 32u : 0u);
                pc.pass[3] = shade_at;
            } else if (node.shader == RtShader::ReflectOut) {
                // g_pass.w bit 1 the lamps' raw highlights (t14), 2 the raw I (t16), 3 the raw R (t17), 4 the sun's V (t15), 5 the denoised two (t9, t18), 6 V in the
                // denoiser's form, 7 the light on what the screen shows is written (u1).
                pc.pass[3] = (takes(5u) && ran(RtRes::LightsSpec) ? 2u : 0u) | (takes(7u) && ran(RtRes::IndirectRaw) ? 4u : 0u) |
                             (takes(8u) && ran(RtRes::ReflectRaw) ? 8u : 0u) | (takes(6u) ? 16u : 0u) | (takes(0u) && takes(9u) ? 32u : 0u) |
                             (node.reads[6] == RtRes::SunOut ? 64u : 0u) | (node.writes[1] == RtRes::LightSeen ? 128u : 0u);
            } else if (node.shader == RtShader::RawHold) {
                pc.pass[3] = (takes(0u) && takes(1u) ? 1u : 0u) | (takes(2u) ? 2u : 0u) | (takes(3u) && takes(5u) ? 4u : 0u);  // g_pass.w: the lamps' rays ran, the bounce's, the mirrors'
            } else if (node.shader == RtShader::ClearTime) {
                pc.pass[1] = checker;  // the pixels the checkerboard left out, which it fills
                pc.pass[3] = history && clear_before_ ? 1u : 0u;  // the walk before's average and clear guide are its own
            } else if (rt_shows_signal(node)) {
                // g_pass.w bit 2 this signal is shown, at bits 4-6's stage; bit 3 it is measured.
                pc.pass[3] = (in.signal == node.step ? 4u : 0u) | (in.signals ? 8u : 0u) | (in.signal_stage & 7u) << 4u;
            } else if (node.shader == RtShader::RrGuides) {
                // g_pass.w bit 0 R raw holds this frame's reflection rays, 1 the shading normals are bound, 2 I raw the
                // bounce rays', 3 the clear layer's surfaces this frame's (t15-t18, t20), 5 the
                // clear layer left alone (filtered by its own pass), 6 what the reflections' rays met is bound (t8); the values' rows the
                // world's turn from the eye's.
                pc.pass[3] = (written[static_cast<std::size_t>(RtRes::ReflectRaw)] != 0u ? 1u : 0u) | 2u |
                             (written[static_cast<std::size_t>(RtRes::IndirectRaw)] != 0u ? 4u : 0u) |
                             (written[static_cast<std::size_t>(RtRes::Material2)] != 0u ? 8u : 0u) |
                             (in.guide_form.clear_apart ? 32u : 0u) | (binds.textures[3].texture != nullptr ? 64u : 0u);
                for (int row = 0; row < 3; ++row) {
                    for (int col = 0; col < 3; ++col) {
                        pc.value[row][col] = in.world_from_eye[row][col];
                    }
                }
            }
            if (node.shader == RtShader::Transmit || node.shader == RtShader::Clear || node.shader == RtShader::TransmitReference) {
                // g_pass_value[1], [2]: the stage's water medium (rt_transmit.hlsl water_medium; zero the calibrated water's).
                std::memcpy(pc.value[1], water_medium_now_, sizeof(water_medium_now_));
            }
            if (node.shader == RtShader::Transmit) {
                pc.pass[1] = checker;  // g_pass.y: the checkerboard's phase (rt_checker.hlsli)
                // g_pass.z bit 0 the light on what the walk before showed is there to read (t18): a hit through glass that it showed takes
                // it (rt_transmit.hlsl transmit_light).
                pc.pass[2] = lit_history ? 1u : 0u;
            }
            unsigned groups_x = ceil_div(wide, 8u), groups_y = ceil_div(high, 8u);
            const bool bounce_rays = node.indirect && !rt_keeps_cache(node);  // (its passes all go by the rays' threads, the mirrors' light by the pixel)
            if ((indirect_halved && bounce_rays) || ((reflect_halved || wide_halved) && node.shader == RtShader::ReflectTrace)) {
                groups_x = ceil_div(ceil_div(wide, indirect_quartered && bounce_rays ? 4u : 2u), 8u);  // half of each row a frame, or a quarter
            } else if (lamps_halved && !node.clear && node.shader == RtShader::Lights) {
                groups_x = ceil_div(ceil_div(wide, 2u), 8u);  // the lamps' checkerboard: a thread a pair of pixels in a row (rt_lights.hlsl main)
            } else if (node.grid == RtGrid::Tiles) {
                groups_x = ceil_div(wide, 16u);
                groups_y = ceil_div(high, 16u);
            } else if (node.grid == RtGrid::TilePairs) {
                groups_x = ceil_div(wide, 32u);
                groups_y = ceil_div(high, 16u);
            } else if (node.grid == RtGrid::Noise) {
                groups_x = groups_y = kRtBlueNoiseSize / 8u;
            } else if (node.grid == RtGrid::Cells) {
                groups_x = rt::kSharcCells / 64u;
                groups_y = 1u;
            } else if (node.grid == RtGrid::Sparse) {
                const unsigned stride = rt_sharc_stride(in.parts);
                groups_x = ceil_div(ceil_div(in.width, stride), 8u);
                groups_y = ceil_div(ceil_div(in.height, stride), 8u);
            } else if (node.grid == RtGrid::Froxels) {
                groups_x = ceil_div(kRtFroxels[0], 8u);
                groups_y = ceil_div(kRtFroxels[1], 8u) * kRtFroxels[2];  // a slice is ceil(54 / 8) = 7 group rows
            } else if (node.grid == RtGrid::FroxelColumns) {
                groups_x = ceil_div(kRtFroxels[0], 8u);
                groups_y = ceil_div(kRtFroxels[1], 8u);
            }
            if (node.grid == RtGrid::RaySquares) {
                // g_pass.y, z the threads of the pass that takes the rays in this order.
                pc.pass[1] = groups_x * 8u;
                pc.pass[2] = groups_y * 8u;
                groups_x = ceil_div(groups_x, 4u);
                groups_y = ceil_div(groups_y, 4u);
            }
            std::memcpy(pass.cpu, &pc, sizeof(pc));
            binds.pass_constants = {pass.gpu, 256u};
            staged.groups[0] = groups_x;
            staged.groups[1] = groups_y;
            staged.ready = true;
        }
        return staged;
    };
    // `begun`: the pass's first mark is already recorded, before its level's barriers (the scheduled walk, below).
    const auto record = [&](const Staged& staged, const rt::PassBinds& binds, bool begun = false) {
        const std::size_t node_index = staged.node;
        const RtNode& node = kRtNodes[node_index];
        bool done = false;
        if (staged.ready && node.shader == kRtByPlugin) {
            const unsigned stretch = rt::kTimedPassFirst + static_cast<unsigned>(node_index);
            if (timing_ && !begun) {
                backend_.time_mark(stretch, false);
            }
            done = record_denoiser(node, in, plan);
            if (timing_ && done) {
                backend_.time_mark(stretch, true);
            }
        } else if (staged.ready) {
            const unsigned stretch = rt::kTimedPassFirst + static_cast<unsigned>(node_index);
            if (timing_ && !begun) {
                backend_.time_mark(stretch, false);
            }
            // Glass and falls each have a build of transmit and of clear (RT_TRANSMIT_PIXELS, RT_CLEAR_PIXELS), with its binds, on their own
            // tiles, timed apart (kRtTimedExtraNames, in this order). They go first and the water beside them: no two write one pixel, and the
            // few pixels whose walks are longest end under the water's many. One refused, the image is not written: half of it is none a pass may read.
            static constexpr struct {
                RtShader before, shader;
                RtClearTiles tiles;
            } kFirst[] = {{RtShader::Transmit, RtShader::TransmitGlass, RtClearTiles::Glass}, {RtShader::Transmit, RtShader::TransmitFall, RtClearTiles::Fall},
                          {RtShader::Clear, RtShader::ClearGlass, RtClearTiles::Glass}, {RtShader::Clear, RtShader::ClearFall, RtClearTiles::Fall}};
            static_assert(std::size(kFirst) == std::size(kRtTimedExtraNames));
            rt::PassBinds beside = binds;
            done = true;
            for (std::size_t k = 0; done && k < std::size(kFirst); ++k) {
                if (kFirst[k].before != node.shader) {
                    continue;
                }
                const unsigned own = rt::kTimedPassFirst + static_cast<unsigned>(kRtNodeCount + k);
                if (timing_) {
                    backend_.time_mark(own, false);
                }
                beside.groups_at = tile_groups(kFirst[k].tiles, checker != 0u ? 1u : 2u);
                done = backend_.dispatch(kFirst[k].shader, beside, staged.groups[0], staged.groups[1]);
                beside.write_apart = true;
                if (timing_ && done) {
                    backend_.time_mark(own, true);
                }
            }
            beside.groups_at = binds.groups_at;
            done = done && backend_.dispatch(rt_node_shader(node, in.lens[0][3] > 0.0f, transmit_level(in.parts) != 0u, in.under_water), beside,
                                             staged.groups[0], staged.groups[1]);
            if (done && node.shader == RtShader::Transmit && eye_halves(in)) {  // the water's looks that begin on the other side than the eye
                beside.write_apart = true;
                done = backend_.dispatch(rt_node_shader(node, in.lens[0][3] > 0.0f, transmit_level(in.parts) != 0u, !in.under_water), beside,
                                         staged.groups[0], staged.groups[1]);
            }
            if (done && node.shader == RtShader::SharcClear) {  // the cache's other table
                rt::PassBinds second = binds;
                second.sharc_hash_write = sharc_hash_[sharc_rest_ ^ 1u];
                second.sharc_data_write = sharc_data_[sharc_rest_ ^ 1u];
                done = backend_.dispatch(RtShader::SharcClear, second, staged.groups[0], staged.groups[1]);
            }
            if (timing_ && done) {
                backend_.time_mark(stretch, true);
            }
        }
        if (done) {
            report.ran[node_index] = 1u;
            ++report.recorded;
            for (const RtRes res : node.writes) {
                if (res != RtRes::None && rt_image_made(res, plan)) {
                    written[static_cast<std::size_t>(res)] = 1u;
                }
            }
            if (node.shader == RtShader::PrimaryVis && node.clear) {
                // The clear layer's passes read its own visibility buffer at t6.
                clear_items = backend_.image_to_read(image(RtRes::ItemMap2));
                written[static_cast<std::size_t>(RtRes::ItemMap2)] = clear_items.texture != nullptr ? 1u : 0u;
            } else if (node.shader == RtShader::PrimaryVis) {
                // Every later pass reads the visibility buffer where the renderer's item map was (t6).
                common.textures[1] = backend_.image_to_read(image(RtRes::ItemMap));
                written[static_cast<std::size_t>(RtRes::ItemMap)] = common.textures[1].texture != nullptr ? 1u : 0u;
            }
        } else {
            ++report.refused;
        }
    };
    const auto run = [&](std::size_t node_index, std::uint32_t step, const decltype(common.constants)& constants) {
        rt::PassBinds binds;
        const Staged staged = stage(node_index, step, constants, binds);
        record(staged, binds);
    };
    // The lamps' pass reads its reservoirs only where the frame before ran it too: else its own constants say there are none.
    auto lamp_constants = common.constants;
    if (plan.lamps && history && !lamps_before_) {
        const RtUpload fresh = in.allocate(kRtFrameConstantBytes, 256u);
        if (fresh.cpu != nullptr) {
            RtFrameConstants lamp_fc = fc;
            lamp_fc.kept[1] = 0u;
            lamp_fc.kept[2] = 0u;
            std::memcpy(fresh.cpu, &lamp_fc, sizeof(lamp_fc));
            lamp_constants = {fresh.gpu, kRtFrameConstantBytes};
        }
    }
    // The clear layer's filter averages where the outside denoiser leaves that layer alone (rt::GuideForm::clear_apart).
    auto clear_constants = common.constants;
    if (plan.guides && plan.roughness_apart && in.guide_form.clear_apart && plan.clear) {
        const RtUpload filtered = in.allocate(kRtFrameConstantBytes, 256u);
        if (filtered.cpu != nullptr) {
            RtFrameConstants clear_fc = fc;
            clear_fc.more[2] &= ~kRtRawSignals;
            std::memcpy(filtered.cpu, &clear_fc, sizeof(clear_fc));
            clear_constants = {filtered.gpu, kRtFrameConstantBytes};
        }
    }
    const auto constants_of = [&](const RtNode& node) -> const auto& {
        return node.shader == RtShader::ClearTime ? clear_constants : for_lamps(node) ? lamp_constants : common.constants;
    };
    bool reference_whole = true;  // every sample of the reference went into its mean
    // The real-time graph by levels (rt_schedule): each level staged, its images prepared in one batch of barriers,
    // then its passes recorded back to back. The radiance cache's clear only where it is due, tried again next frame
    // where it was not recorded.
    const bool scheduled = !plan.reference && !plan.paths;
    if (scheduled) {
        const RtSchedule schedule = rt_schedule_in(layout, plan);
        // The passes that may, on the async compute queue beside the others (RtSchedule::aside): where the device has that queue and the frame's
        // commands can be sent in its middle, before them and before the wait for them. Elsewhere every pass is on the graphics queue, at its level.
        const bool aside = schedule.aside_to > schedule.aside_from && in.submit_so_far && in.graphics_queue != nullptr && backend_.async_compute();
        rt_changes_ahead(schedule, aside, changes_ahead_);
        pass_times_.aside = 0u;
        pass_times_.levels = schedule.levels;
        pass_times_.passes = schedule.count;
        if (timing_) {
            backend_.time_mark(rt::kTimedWalk, false);
        }
        std::array<Staged, kRtNodeCount> staged{};
        std::array<rt::PassBinds, kRtNodeCount> level_binds{};
        bool clear_tried = false;
        std::uint32_t alias_from = 0u;  // the levels from here to this one: one without a pass this frame begins its images too
        // The images that take memory another held (the transient heap) and begin by `level`: their aliasing barriers.
        const auto alias_until = [&](std::uint32_t level) {
            for (const AliasAt& at_level : alias_at_) {
                if (at_level.level >= alias_from && at_level.level <= level) {
                    backend_.alias(images_[0][static_cast<std::size_t>(at_level.image)]);
                }
            }
            alias_from = std::max(alias_from, level + 1u);
        };
        // Whether the frame has this node to run: the cache's clear only where it is due.
        const auto due = [&](std::size_t node_index) {
            clear_tried = clear_tried || (node_index == kNodeSharcClear && sharc_clear_);
            return node_index != kNodeSharcClear || sharc_clear_;
        };
        // The fork. What the passes aside find is made ready in the graphics queue's commands (the memory their images take, the use of each: the
        // raster read some of them last, and the other queue's commands can name no use of its), these are sent, and the passes go into the
        // async queue's after them. Where the renderer sends nothing now (its pipeline statistics span one list), they are recorded here, on the
        // graphics queue: past all they need, before all that needs them.
        std::uint64_t aside_value = 0u;  // the async queue's, once it has them and until the graphics queue waits
        bool forked = false;
        const auto fork = [&] {
            forked = true;
            alias_until(schedule.aside_from);
            for (std::uint32_t t = 0u; t < 2u && plan.cache; ++t) {  // (the cache's tables: the one at rest is read on both queues)
                backend_.buffer_for(sharc_hash_[t], t == sharc_rest_);
                backend_.buffer_for(sharc_data_[t], t == sharc_rest_);
            }
            image_uses_.assign(1u, {image(RtRes::BlueNoise), false});  // every pass binds it (t20)
            std::array<bool, kRtResCount> named{};
            for (std::uint32_t n = 0; n < schedule.count; ++n) {
                const RtNode& node = kRtNodes[schedule.nodes[n]];
                for (const bool write : {false, true}) {
                    for (const RtRes res : write ? std::span<const RtRes>(node.writes) : std::span<const RtRes>(node.reads)) {
                        if (schedule.aside[n] && res != RtRes::None && !std::exchange(named[static_cast<std::size_t>(bound_image(res))], true)) {
                            image_uses_.push_back({image(res), write});  // its first use there
                        }
                    }
                }
            }
            backend_.change(image_uses_);
            void* const next = in.submit_so_far();
            void* async = nullptr;
            if (next != nullptr) {
                backend_.end();
                async = backend_.begin_async(slot, rt::kAsyncWalk);
                backend_.begin(async != nullptr ? async : next, slot, in.descriptors);
            }
            if (async != nullptr) {
                backend_.async_follows(in.graphics_queue);
            }
            const std::uint32_t recorded = report.recorded;
            for (std::uint32_t n = 0; n < schedule.count; ++n) {
                const std::size_t node_index = schedule.nodes[n];
                if (schedule.aside[n] && due(node_index)) {
                    timed_aside_[slot % kFramesInFlight][node_index] = async != nullptr;
                    run(node_index, kRtNodes[node_index].step, constants_of(kRtNodes[node_index]));
                }
            }
            if (async != nullptr) {
                pass_times_.aside = report.aside = report.recorded - recorded;
                backend_.end();
                aside_value = backend_.end_async();
                backend_.begin(next, slot, in.descriptors);
            }
        };
        // The join: the graphics queue's commands so far are sent, to run beside the passes aside; what follows waits for them. (Not sent, they
        // wait too: nothing is wrong, and nothing ran side by side.)
        const auto join = [&] {
            backend_.change({});
            if (void* const next = in.submit_so_far(); next != nullptr) {
                backend_.end();
                backend_.begin(next, slot, in.descriptors);
            }
            backend_.wait_async(in.graphics_queue, std::exchange(aside_value, std::uint64_t{0}));
        };
        std::size_t begun = 0u;  // of changes_ahead_, those of the levels before this one
        for (std::uint32_t at = 0; at < schedule.count;) {
            const std::uint32_t this_level = schedule.level[at];
            if (aside && !forked && this_level >= schedule.aside_from) {
                fork();
            }
            if (aside_value != 0u && this_level >= schedule.aside_to) {
                join();
            }
            std::uint32_t count = 0u;
            for (; at < schedule.count && schedule.level[at] == this_level; ++at) {
                const std::size_t node_index = schedule.nodes[at];
                const RtNode& node = kRtNodes[node_index];
                if ((aside && schedule.aside[at]) || !due(node_index)) {
                    continue;
                }
                timed_aside_[slot % kFramesInFlight][node_index] = false;
                const Staged one = stage(node_index, node.step, constants_of(node), level_binds[count]);
                if (!one.ready) {
                    record(one, level_binds[count]);  // refused: counted, nothing recorded
                    continue;
                }
                staged[count++] = one;
            }
            // The level's barriers are its first pass's time (the matrix's untimed gate): recorded between the last
            // level's end and this one's first mark, the caches' flush and the images' changes of use were in no pass,
            // 0.15-0.23 ms a frame of the walk at 4K. Should that pass be refused after all, its stretch is never ended
            // and so never read (the backend reads a stretch its end marked).
            if (timing_ && count != 0u) {
                backend_.time_mark(rt::kTimedPassFirst + static_cast<unsigned>(staged[0].node), false);
            }
            // The images that take another's memory begin before the level's own barriers put them in the use its passes have.
            alias_until(this_level);
            image_uses_.clear();
            for (; begun < changes_ahead_.size() && changes_ahead_[begun].level <= this_level; ++begun) {
                if (changes_ahead_[begun].level == this_level) {
                    image_uses_.push_back({image(changes_ahead_[begun].res), changes_ahead_[begun].write});
                }
            }
            backend_.prepare(level_binds.data(), count, image_uses_);  // (the denoiser's own passes, with no binds here, put their pictures in their uses themselves)
            for (std::uint32_t k = 0; k < count; ++k) {
                record(staged[k], level_binds[k], k == 0u);
            }
        }
        if (aside && !forked) {
            fork();  // no pass of the graphics queue after them this frame
        }
        if (aside_value != 0u) {
            join();
        } else {
            backend_.change({});  // those begun for a pass that was not recorded
        }
        if (clear_tried) {
            sharc_clear_ = report.ran[kNodeSharcClear] == 0u;
        }
        if (timing_) {
            backend_.time_mark(rt::kTimedWalk, true);
            backend_.time_mark(rt::kTimedTracer, true);
        }
    }
    for (std::uint32_t n = 0; !scheduled && n < plan.count; ++n) {
        const std::size_t node_index = plan.nodes[n];
        if (!plan.reference) {
            const RtNode& node = kRtNodes[node_index];
            if (node_index == kNodeSharcClear) {
                if (sharc_clear_) {
                    const std::uint32_t recorded = report.recorded;
                    run(node_index, node.step, common.constants);
                    sharc_clear_ = report.recorded == recorded;  // tried again next frame where it was not recorded
                }
                continue;
            }
            run(node_index, node.step, constants_of(node));
            continue;
        }
        // The reference picture: the sun pass once for each sample, the frame's constants with that sample's number
        // (g_more.y: rt_sample's sequence), each added into the mean; the other nodes once, in order.
        if (node_index == kNodeAccumulateFirst || node_index == kNodeAccumulate || node_index == kNodeAccumulateBack) {
            continue;
        }
        if (node_index != kNodeSun) {
            // A mean short of its samples is no reference: the frame gives no factor rather than a noisier one.
            if (reference_whole || !kRtNodes[node_index].reference) {
                run(node_index, kRtNodes[node_index].step, common.constants);
            }
            continue;
        }
        RtFrameConstants sample_fc = fc;
        for (std::uint32_t sample = 0; sample < kRtReferenceSamples; ++sample) {
            const RtUpload sample_constants = in.allocate(kRtFrameConstantBytes, 256u);
            if (sample_constants.cpu == nullptr) {
                reference_whole = false;
                break;
            }
            sample_fc.more[1] = sample;
            std::memcpy(sample_constants.cpu, &sample_fc, sizeof(sample_fc));
            written[static_cast<std::size_t>(RtRes::SunRaw)] = 0u;
            const std::uint32_t recorded = report.recorded;
            run(kNodeSun, 0u, {sample_constants.gpu, kRtFrameConstantBytes});
            run(sample == 0u ? kNodeAccumulateFirst : (sample & 1u) != 0u ? kNodeAccumulate : kNodeAccumulateBack, sample,
                common.constants);
            if (report.recorded != recorded + 2u) {
                reference_whole = false;
                break;
            }
        }
        if (!reference_whole) {
            tell("the reference's samples could not all be recorded (upload memory, or a pass refused): no factor this frame");
        }
    }
    backend_.end_counters();
    report.factor = written[static_cast<std::size_t>(RtRes::Factor)] != 0u;
    if (report.factor) {
        // Before the commands end: the renderer's draw that applies it samples it next in the same commands.
        report.factor_texture = backend_.image_to_sample(image(RtRes::Factor));
        report.factor = report.factor_texture != nullptr;
    }
    if (report.factor && written[static_cast<std::size_t>(RtRes::Added)] != 0u) {
        report.added_texture = backend_.image_to_sample(image(RtRes::Added));
    }
    if (written[static_cast<std::size_t>(RtRes::RrDiffuse)] != 0u) {
        const RtRes guides[6] = {RtRes::RrDiffuse, RtRes::RrSpecular,     RtRes::RrNormalRoughness,
                                 RtRes::RrHit,     RtRes::RrDiffuseHit,   RtRes::RrSpecularMotion};
        report.guides = true;
        for (int g = 0; g < 6; ++g) {
            if (rt_image_made(guides[g], plan)) {
                report.guide_textures[g] = backend_.image_to_sample(image(guides[g]));
                report.guides = report.guides && report.guide_textures[g] != nullptr;
            }
        }
        if (plan.roughness_apart) {
            report.guide_roughness = backend_.image_to_sample(image(RtRes::RrRoughness));
            report.guides = report.guides && report.guide_roughness != nullptr;
        }
    }
    // The clear layer's colour over time where its filter ran, else as traced (the path-traced reference's).
    const bool clear_timed = written[static_cast<std::size_t>(RtRes::ClearShown)] != 0u;
    if (report.factor && (clear_timed || written[static_cast<std::size_t>(RtRes::Clear)] != 0u)) {
        report.clear_texture = backend_.image_to_sample(image(clear_timed ? RtRes::ClearShown : RtRes::Clear));
    }
    traced_frame_ = in.frame_index;
    traced_[0] = report.added_texture != nullptr ? image(RtRes::Added) : rt::kNoImage;
    traced_[1] = report.clear_texture != nullptr ? image(clear_timed ? RtRes::ClearShown : RtRes::Clear) : rt::kNoImage;
    traced_[2] = report.guides ? image(RtRes::RrDiffuse) : rt::kNoImage;
    finish();
    history_ = report.recorded != 0u && written[static_cast<std::size_t>(RtRes::Guide)] != 0u;
    guides_before_ = plan.guides;
    lamps_before_ = written[static_cast<std::size_t>(RtRes::Reservoirs)] != 0u;
    seen_before_ = written[static_cast<std::size_t>(RtRes::LightSeen)] != 0u;
    shade_before_ = plan.denoised && written[static_cast<std::size_t>(RtRes::SunOut)] != 0u;
    whole_before_ = plan.denoised && written[static_cast<std::size_t>(RtRes::LightsWhole)] != 0u;
    emptied_walks_ = seen_before_ && plan.raw ? std::min(emptied_walks_ + 1u, 2u) : 0u;
    clear_before_ = clear_timed;
    indirect_before_ = written[static_cast<std::size_t>(RtRes::GiReservoirs)] != 0u;
    volume_before_ = written[static_cast<std::size_t>(RtRes::Volume)] != 0u;
    paths_before_ = written[static_cast<std::size_t>(RtRes::PathV)] != 0u;
    // The reactive pass's reads, for the scene's end (reactive()): what changed this frame, where it ran.
    reactive_frame_ = ~std::uint64_t{0};
    reactive_binds_ = rt::PassBinds{};
    reactive_bits_ = 0u;
    if (report.recorded != 0u && !plan.reference && !plan.paths) {
        reactive_binds_.constants = common.constants;
        reactive_binds_.buffers[0] = common.buffers[0];
        if (plan.guides && written[static_cast<std::size_t>(RtRes::ReflectHitInfo)] != 0u) {
            reactive_binds_.reads[1] = image(RtRes::ReflectHitInfo);  // t10: something that moves in a mirror (rt_reactive.hlsl)
            reactive_bits_ |= 64u;
        }
        if (written[static_cast<std::size_t>(RtRes::ItemMap2)] != 0u && clear_items.texture != nullptr) {
            reactive_binds_.textures[1] = clear_items;
            reactive_bits_ |= 2u;
            reactive_clear_ = plan.guides && in.guide_form.clear_apart ? std::clamp(in.guide_form.clear_reactive, 0.0f, 1.0f) : 0.0f;
            reactive_bits_ |= reactive_clear_ > 0.0f ? 8u : 0u;
            if (!plan.guides && written[static_cast<std::size_t>(RtRes::ClearAverage)] != 0u) {
                reactive_binds_.reads[2] = image(RtRes::ClearAverage);  // t11: how far a sea's waves move (rt_reactive.hlsl)
                reactive_bits_ |= 16u;
            }
        }
        if (plan.denoised && lit_history && seen_before_) {
            // t9, t12-t15: how far the light on each surface went in this frame (rt_reactive.hlsl reactive_went).
            reactive_binds_.reads[0] = image(RtRes::LightSeen);
            reactive_binds_.reads[3] = image(RtRes::LightSeenBefore);
            reactive_binds_.reads[4] = image(RtRes::Motion);
            reactive_binds_.reads[5] = image(RtRes::Guide);
            reactive_binds_.reads[6] = image(RtRes::GuideBefore);
            reactive_bits_ |= 4u;
        }
        // Before an outside denoiser always: DLSS Ray Reconstruction takes the mask for its bias toward this frame's colour, one ray a
        // pixel, and what the blended draws left in it (their alpha) must not stand as it is (rt_reactive.hlsl).
        if (reactive_bits_ != 0u || plan.guides) {
            reactive_frame_ = in.frame_index;
            reactive_size_[0] = in.width;
            reactive_size_[1] = in.height;
        }
    }
    last_frame_ = in.frame_index;
    if (report.ran[kNodeSharcResolve] != 0u) {
        sharc_rest_ ^= 1u;  // the table the update added to is whole and at rest now
    }
    if (report.recorded != 0u) {
        ++walk_count_;
        whole_walks_ -= whole_walks_ != 0u ? 1u : 0u;
    }
    if (report.recorded == 0u) {
        tell("no pass could be recorded (this build holds no tracer shaders, or the driver refused them)");
    } else {
        told_ = nullptr;
    }
    first_mark(5u);
    if (first && report.recorded != 0u) {
        first_told_ = true;
        std::fprintf(stderr, "[rt] the first traced frame: structures %.1f ms, skins %.1f, water %.1f, scene %.1f, images %.1f, passes %.1f\n",
                     first_ms[0], first_ms[1], first_ms[2], first_ms[3], first_ms[4], first_ms[5]);
    }
    if (timing_) {
        cpu_parts_.mark(5u);
        cpu_parts_.end();
    }
    return report;
}

void RtWalk::CpuParts::mark(std::size_t part) noexcept {
    const auto now = std::chrono::steady_clock::now();
    ms[part] += std::chrono::duration<double, std::milli>(now - last).count();
    last = now;
}

void RtWalk::CpuParts::end() noexcept {
    if (++frames == kFrames) {
        std::fprintf(stderr,
                     "[rt] walk cpu a frame over %u: structures %.3f ms, skins %.3f ms, water %.3f ms, instances %.3f ms, "
                     "tables %.3f ms, passes %.3f ms\n",
                     kFrames, ms[0] / kFrames, ms[1] / kFrames, ms[2] / kFrames, ms[3] / kFrames, ms[4] / kFrames,
                     ms[5] / kFrames);
        *this = CpuParts{};
    }
}

void rt_smooth_corner_normals(const std::uint32_t* places, std::uint32_t corners, float* normals) {
    corners -= corners % 3u;
    // The corners that share a place's bits, found in an open table at most half full: `first`, one of each. (Sorted by their places,
    // they cost 0.2 ms a thousand, every frame.)
    constexpr std::uint32_t kNone = 0xFFFFFFFFu;
    const std::uint32_t slots = std::bit_ceil(std::max(corners, 1u) * 2u);
    std::vector<std::uint32_t> table(slots, kNone), first(corners);
    std::vector<std::array<double, 3>> sums(corners);
    for (std::uint32_t f = 0; f < corners; f += 3u) {
        // The face's unnormalized cross product: twice its area along its normal.
        float p[3][3];
        std::memcpy(p, places + std::size_t{f} * 3u, sizeof(p));
        const float a[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]}, b[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
        const float face[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        for (std::uint32_t c = f; c < f + 3u; ++c) {
            const std::uint32_t* const place = places + std::size_t{c} * 3u;
            const std::uint32_t mixed = place[0] * 0x9E3779B1u ^ place[1] * 0x85EBCA77u ^ place[2] * 0xC2B2AE3Du;
            std::uint32_t slot = (mixed ^ mixed >> 15u) & (slots - 1u);
            while (table[slot] != kNone && std::memcmp(places + std::size_t{table[slot]} * 3u, place, 12u) != 0) {
                slot = (slot + 1u) & (slots - 1u);
            }
            if (table[slot] == kNone) {
                table[slot] = c;
            }
            first[c] = table[slot];
            for (int i = 0; i < 3; ++i) {
                sums[first[c]][i] += face[i];
            }
        }
    }
    for (std::uint32_t c = 0; c < corners; ++c) {
        const std::array<double, 3>& sum = sums[first[c]];
        const double length = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
        for (int i = 0; i < 3; ++i) {
            normals[std::size_t{c} * 3u + i] = length > 1e-20 && std::isfinite(length) ? static_cast<float>(sum[i] / length) : 0.0f;
        }
    }
}

RtNormalMapMaps rt_normal_map_maps(std::span<const std::uint32_t> pairs, std::uint32_t count, const float (*rows)[4], std::uint32_t row_count,
                                   bool coordinate, std::uint32_t target_bit) noexcept {
    RtNormalMapMaps maps;
    if (!coordinate) {
        return maps;
    }
    constexpr std::uint32_t kTexture = 0x000FFFFFu;  // pbr/surface_record.hlsli kPbrNoTexture: a map word's texture
    const auto map = [&](std::uint32_t n) -> std::optional<std::uint32_t> {
        const std::size_t at = std::size_t{n} * 2u;
        if (n >= count || at + 1u >= pairs.size() || (pairs[at] & target_bit) != 0u) {
            return std::nullopt;
        }
        return pairs[at];
    };
    if (const std::optional<std::uint32_t> relief = map(0u)) {
        maps.relief = kRtObjectRelief | (*relief & kTexture);
    }
    if (const std::optional<std::uint32_t> colour = map(2u)) {
        maps.colour = *colour;
        if (rows != nullptr && row_count >= kRtNormalMapColourRow + 2u) {
            bool finite = true;
            for (unsigned r = 0; r < 2u; ++r) {
                for (unsigned c = 0; c < 4u; ++c) {
                    finite = finite && std::isfinite(rows[kRtNormalMapColourRow + r][c]);
                    maps.rows[r][c] = rows[kRtNormalMapColourRow + r][c];
                }
            }
            maps.moved = finite;
        }
    }
    return maps;
}

bool rt_pose_joints_at(const NebulaFrameBlock& block, std::uint32_t block_index, const ListData& now, const ListData* before,
                       bool moving, const std::vector<Affine34>& cameras, float t, std::vector<float>& tables) {
    if (block.joints == nullptr || block.joint_count == 0u || block.calc_mode > 2u || (block.flags & NEBULA_BLOCK_AT_CAMERA) != 0u) {
        return false;
    }
    Affine34 eye = affine_identity();
    if (block.calc_mode != 1u && (block.flags & NEBULA_BLOCK_EYE_SPACE) == 0u && block.camera != NEBULA_NONE32) {
        if (block.camera >= cameras.size()) {
            return false;
        }
        eye = cameras[block.camera];
        if (block.calc_mode == 2u) {
            Affine34 base{};
            std::memcpy(base.data(), block.base, sizeof(block.base));
            // The base at t as the compose pass mixes it (compose_plan.cpp base_pair): the paired step's, linearly.
            const std::uint32_t pair = moving && before != nullptr && before->list != nullptr && block_index < now.block_before.size()
                                           ? now.block_before[block_index]
                                           : NEBULA_NONE32;
            if (pair != NEBULA_NONE32 && pair < before->list->block_count) {
                const float* from = &before->list->blocks[pair].base[0][0];
                for (std::size_t i = 0; i < 12u; ++i) {
                    base[i] = from[i] + (base[i] - from[i]) * t;
                }
            }
            eye = affine_multiply(eye, base);
        }
    }
    const std::uint32_t first = moving && block_index < now.motion_first.size() ? now.motion_first[block_index] : NEBULA_NONE32;
    const bool eye_joints = block.camera == NEBULA_NONE32 || block.calc_mode == 1u;
    static const CameraMotion kNoCamera{};
    const std::uint32_t camera = block_index < now.block_camera.size() ? now.block_camera[block_index] : NEBULA_NONE32;
    const CameraMotion& camera_motion = camera < now.camera_motion.size() ? now.camera_motion[camera] : kNoCamera;
    const Affine34 camera_t = camera < cameras.size() ? cameras[camera] : affine_identity();
    const std::size_t at = tables.size();
    tables.resize(at + std::size_t{block.joint_count} * 12u);
    for (std::uint32_t j = 0; j < block.joint_count; ++j) {
        Affine34 joint{};
        std::memcpy(joint.data(), block.joints[std::size_t{j} * 3u], sizeof(float) * 12u);
        const std::uint32_t motion = first != NEBULA_NONE32 ? now.joint_motion[first + j] : NEBULA_NONE32;
        if (motion != NEBULA_NONE32 && eye_joints) {
            joint = eye_at(now.eye_motions[motion], camera_motion, camera_t, t);
        } else if (motion != NEBULA_NONE32) {
            joint = affine_motion_at(now.motions[motion], t);
        }
        const Affine34 placed = affine_multiply(eye, joint);
        std::copy(placed.begin(), placed.end(), tables.begin() + static_cast<std::ptrdiff_t>(at + std::size_t{j} * 12u));
    }
    return true;
}

}  // namespace galaxy::render::core
