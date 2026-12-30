// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RtWalk (core/rt_walk.h) against the stand-in back end. Row 14 of the spec: with ray tracing not active no pass is
// scheduled and nothing is allocated, whatever else the frame holds. With it active the GPU places the instances, the scene
// is built over them and the frame graph runs in its order; a frame that lacks what the passes read says why and records
// none.
#include "galaxy/benchmark.h"
#include "galaxy/render/affine.h"
#include "galaxy/render/gpu_pass_times.h"
#include "galaxy/render/program_table.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/rt/rt_stage.h"
#include "galaxy/render/rt/vis_buffer.h"
#include "render/core/fade_stencil.h"
#include "render/core/gpu_encoder.h"
#include "render/core/frame_core.h"
#include "render/core/made_normals.h"
#include "render/core/material_block.h"
#include "render/core/picture_eye.h"
#include "render/core/rt_map_places.h"
#include "render/core/rt_mii.h"
#include "render/core/rt_paint.h"
#include "render/core/rt_particles.h"
#include "render/core/rt_program_tint.h"
#include "render/core/rt_record.h"
#include "render/core/rt_sphere.h"
#include "render/core/rt_stages.h"
#include "render/core/rt_walk.h"

#include "render/rt/rt_backend_fake.h"
#include "render/rt/rt_nrd_fake.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace galaxy::render;
using namespace galaxy::render::core;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

// What a frame gives a plan at least: a scene, its depth and its rows; and the built-in denoiser is installed.
RtPlanInput traced() {
    RtPlanInput in{true, true, true};
    in.denoiser = true;
    return in;
}

// Upload memory that outlives the frame: every allocation its own block, 256-byte aligned by padding.
class Arena {
public:
    RtAllocate allocator() {
        return [this](std::size_t bytes, std::size_t alignment) {
            blocks_.emplace_back(bytes + alignment, std::uint8_t{0});
            const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(blocks_.back().data());
            const std::uintptr_t at = (base + alignment - 1u) & ~(std::uintptr_t{alignment} - 1u);
            given_.emplace_back(reinterpret_cast<const std::uint8_t*>(at), bytes);
            return RtUpload{reinterpret_cast<void*>(at), static_cast<gpu::Address>(at)};
        };
    }

    // The bytes of the last allocation `fits` takes; empty where none does.
    template <typename Fits>
    std::span<const std::uint8_t> last(Fits fits) const {
        for (auto given = given_.rbegin(); given != given_.rend(); ++given) {
            if (fits(*given)) {
                return *given;
            }
        }
        return {};
    }

private:
    std::deque<std::vector<std::uint8_t>> blocks_;
    std::vector<std::span<const std::uint8_t>> given_;
};

rt::TriangleInput triangle_mesh(std::uint64_t at) {
    rt::TriangleInput input;
    input.positions = at;
    input.vertex_count = 3000u;
    input.indices = at + 0x100000u;
    input.index_count = 3000u;
    return input;
}

// An instance names its rows by byte (the GPU reads its transform there), never a pose.
RtInstanceIn instance(std::uint64_t key, std::uint32_t id) {
    RtInstanceIn in{};
    in.rows_at = id * 96u;
    in.key = key;
    in.id = id;
    in.mask = rt::kMaskOpaque;
    return in;
}

// A frame with everything the graph reads: depth, the frame's rows and two instances.
struct World {
    Arena arena;
    int depth = 0;
    std::vector<RtInstanceIn> instances{instance(1u, 1u), instance(2u, 2u)};
    std::uint64_t frame_index = 0u;

    RtFrameInput input() {
        RtFrameInput in;
        in.commands = &depth;
        in.descriptors = &depth;  // a ring of descriptors: without one no pass is recorded
        in.frame_slot = static_cast<unsigned>(frame_index % kFramesInFlight);
        in.frame_index = frame_index;
        in.width = 640u;
        in.height = 360u;
        in.depth.texture = &depth;
        in.mesh[rt::kPassMeshArenas] = {0x40000000u, 1u << 20};
        in.allocate = arena.allocator();
        in.instances = instances;
        in.sun[2] = 1.0f;
        return in;
    }
};

rt::fake::Log snapshot() { return rt::fake::log(); }

bool nothing_made(const rt::fake::Log& log) {
    return log.pages == 0u && log.buffers == 0u && log.images == 0u && log.passes == 0u && log.builds == 0u && log.scenes == 0u &&
           log.structures == 0u && log.barriers == 0u;
}

// The graph itself: every pass reads only what an earlier pass writes, the frame before's image of one some pass writes (the sun's rays
// the shadow the denoiser left, which is no pair: read before it is written again), or nothing; the visibility pass comes first; no pass binds more than the registers hold; and the last pass writes the
// factor the renderer applies.
bool the_graph_is_in_order() {
    bool ok = true;
    bool written[kRtResCount] = {};
    ok &= expect(kRtNodes[0].shader == RtShader::PrimaryVis, "the visibility buffer is the first pass");
    for (std::size_t i = 0; i < kRtNodeCount; ++i) {
        const RtNode& node = kRtNodes[i];
        for (const RtRes res : node.reads) {
            if (res == RtRes::None) {
                continue;
            }
            const RtRes base = rt_res_base(res);
            const bool before = base != res;
            ok &= expect(!before || rt_res_info(base).history, "a Before is the pair of a resource with history");
            const bool left = node.shader == RtShader::Sun && res == RtRes::SunOut && rt_optional_read(node, res);
            if (!before && !left && !written[static_cast<std::size_t>(res)]) {
                std::cerr << "  " << node.name << " reads " << rt_res_info(res).name << " before any pass writes it\n";
                ok = false;
            }
        }
        for (const RtRes res : node.writes) {
            if (res == RtRes::None) {
                continue;
            }
            ok &= expect(rt_res_base(res) == res && res != RtRes::BlueNoise, "a pass writes this frame's image, never the noise");
            written[static_cast<std::size_t>(res)] = true;
        }
    }
    for (std::size_t r = 1; r < kRtResCount; ++r) {
        const RtRes res = static_cast<RtRes>(r);
        if (rt_res_base(res) == res && res != RtRes::BlueNoise) {
            if (!written[r]) {
                std::cerr << "  " << rt_res_info(res).name << " is made but no pass writes it\n";
                ok = false;
            }
        }
    }
    ok &= expect(kRtNodes[kRtNodeCount - 1u].shader == RtShader::Apply, "the factor is the last pass");
    // Each plan, real-time and reference, starts with the visibility buffer and ends with the factor; the reference's
    // is the sun and its mean, the real-time one has none of the reference's.
    rt::fake::ScopedRtOn on;
    RtWalk started;  // active needs a started tracer
    ok &= expect(started.start(nullptr, nullptr), "the walk starts");
    for (const bool reference : {false, true}) {
        RtPlanInput in = traced();
        in.reference = reference;
        const RtPlan plan = rt_plan(in);
        if (!expect(plan.count > 2u && plan.reference == reference, "a plan with everything it needs has its passes")) {
            ok = false;
            continue;
        }
        ok &= expect(kRtNodes[plan.nodes[0]].shader == RtShader::PrimaryVis && kRtNodes[plan.nodes[plan.count - 1u]].shader == RtShader::Apply,
                     "each plan starts with the visibility buffer and ends with the factor");
        bool own = false;
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            own = own || kRtNodes[plan.nodes[n]].reference;
        }
        ok &= expect(reference ? own && plan.count == 7u : !own, reference ? "the reference: the sun and its mean" : "the real-time plan: none of the reference's");
    }
    return ok;
}

// The nodes whose passes are the denoiser plug-in's own.
constexpr std::uint32_t kByPlugin = 2u;

// The clear layer's nodes (planned on a frame with water or glass).
std::uint32_t clear_nodes() {
    std::uint32_t count = 0u;
    for (const RtNode& node : kRtNodes) {
        count += node.clear && !node.paths && !node.guides ? 1u : 0u;  // the real-time graph's (the reference's T is its own)
    }
    return count;
}

// The real-time graph's node count on a frame without the game's lamps, water or glass: every node but the reference's,
// the lamps', the clear layer's, the raw signals' composite, an outside denoiser's and Low's sky light, which stands in for the bounce.
std::uint32_t real_time_nodes() {
    std::uint32_t count = 0u;
    for (const RtNode& node : kRtNodes) {
        const bool lamps = node.shader == RtShader::Lights || node.shader == RtShader::Lines || node.shader == RtShader::LineLight || node.shader == RtShader::LineShine;
        count += node.reference || lamps || node.clear || node.volume || node.paths || node.guides || rt_shows_signal(node) ||
                         node.shader == RtShader::IndirectSky || node.raw || (node.shader == RtShader::Sun && !node.denoised)
                     ? 0u
                     : 1u;
    }
    return count;
}

// How many of a plan's nodes `of` holds for, and where the last of them stands (~0 none).
template <typename Of>
std::pair<std::uint32_t, std::uint32_t> planned(const RtPlan& plan, Of of) {
    std::uint32_t count = 0u, at = ~0u;
    for (std::uint32_t n = 0; n < plan.count; ++n) {
        if (of(kRtNodes[plan.nodes[n]])) {
            ++count;
            at = n;
        }
    }
    return {count, at};
}

// What changes by itself is told within half a second and for as long after its last change (rt_item_changes.h): a lamp that pulses, a picture that runs over its
// surface, a pattern shown one picture after another. Not what stands, not what the walk rounds between two steps, nor a picture put back by a whole one; and what
// is seen for the first time, or by a second draw of its name in the frame, asks nothing of the ones after it. Planted: a fault in each, below.
bool what_changes_by_itself_is_told() {
    bool ok = true;
    const auto run = [](const auto& look, std::uint32_t steps, std::uint32_t frames_a_step) {
        RtItemChanges changes;
        std::uint32_t told = 0u, frames = 0u;
        for (std::uint32_t step = 0u; step < steps; ++step) {
            for (std::uint32_t frame = 0u; frame < frames_a_step; ++frame, ++frames) {
                changes.begin(step);
                told += changes.told(7u, look(step)) ? 1u : 0u;
            }
        }
        return static_cast<double>(told) / static_cast<double>(frames);
    };
    const auto steady = [](std::uint32_t) {
        RtItemLook look;
        look.values[7] = 0x40302010u;
        return look;
    };
    const auto pulses = [](std::uint32_t step) {
        RtItemLook look;
        look.values[7] = 0x10101010u * (step / 10u % 2u + 1u);
        return look;
    };
    const auto runs = [](std::uint32_t step) {
        RtItemLook look;
        look.rows[3] = static_cast<float>(step) * 0.01f;
        return look;
    };
    const auto shown_in_turn = [](std::uint32_t step) {
        RtItemLook look;
        look.pictures[0] = step / 8u;
        return look;
    };
    const auto rounded = [](std::uint32_t step) {
        RtItemLook look;
        look.values[7] = 0x40302010u + step % 2u;
        look.rows[3] = 0.001f * static_cast<float>(step % 3u);
        look.rows[7] = static_cast<float>(step % 5u);  // whole pictures on
        return look;
    };
    for (const std::uint32_t many : {1u, 4u}) {  // at 60 pictures a second and at 240
        ok &= expect(run(steady, 240u, many) == 0.0 && run(rounded, 240u, many) == 0.0, "what stands changes nothing");
        ok &= expect(run(pulses, 240u, many) > 0.9 && run(runs, 240u, many) > 0.9 && run(shown_in_turn, 240u, many) > 0.9, "what pulses, runs or is shown in turn does");
    }
    RtItemChanges one;
    one.begin(0u);
    ok &= expect(!one.told(1u, pulses(0u)) && !one.told(1u, pulses(10u)), "seen for the first time, and by a second draw of its name: no change");
    one.begin(1u);
    ok &= expect(one.told(1u, pulses(10u)) && !one.told(2u, pulses(10u)), "then it is told, and of itself alone");
    bool lasts = true;
    for (std::uint32_t step = 2u; step < 1u + kRtChangeSteps; ++step) {
        one.begin(step);
        lasts = lasts && one.told(1u, pulses(10u));
    }
    one.begin(1u + kRtChangeSteps);
    ok &= expect(lasts && !one.told(1u, pulses(10u)), "for half a second after its last change");
    return ok;
}

// A frame with the game's lamps plans their one pass; one without them does not, nor does the reference. The denoiser's two steps are
// planned once whichever of the lamps, the bounce light and the reflections ran, in their order, between the rays and the composite.
bool the_lamps_plan_their_passes() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    RtWalk started;
    ok &= expect(started.start(nullptr, nullptr), "the walk starts");
    const auto is_lamps = [](const RtNode& node) { return node.shader == RtShader::Lights; };
    const std::vector<std::string_view> whole{"nrd-pack", "denoise-light"};
    for (unsigned mix = 0u; mix < 8u; ++mix) {
        RtPlanInput in = traced();
        in.lamps = (mix & 1u) != 0u;
        in.indirect = (mix & 2u) != 0u;
        in.reflect = (mix & 4u) != 0u;
        const RtPlan plan = rt_plan(in);
        const auto [lights, at_lights] = planned(plan, is_lamps);
        ok &= expect(plan.lamps == in.lamps && lights == (in.lamps ? 1u : 0u), "the lamps' pass where they are traced");
        const auto is_lines = [](const RtNode& node) { return node.shader == RtShader::Lines || node.shader == RtShader::LineLight || node.shader == RtShader::LineShine; };
        RtPlanInput lined = in;
        lined.lines = true;
        ok &= expect(planned(plan, is_lines).first == 0u && planned(rt_plan(lined), is_lines).first == (in.lamps ? 3u : 0u), "the glowing lines' passes on a frame with one alone");
        std::vector<std::string_view> names;
        std::uint32_t first = ~0u, rays = 0u;
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            const RtNode& node = kRtNodes[plan.nodes[n]];
            if (node.denoised && node.shader != RtShader::Sun && node.writes[0] != RtRes::SunOut) {
                first = names.empty() ? n : first;
                names.emplace_back(node.name);
            }
            rays = node.shader == RtShader::Lights || node.shader == RtShader::Indirect || node.shader == RtShader::Reflect ? n : rays;
        }
        const auto [out, at_out] = planned(plan, [](const RtNode& node) { return node.shader == RtShader::ReflectOut; });
        const auto [applies, at_apply] = planned(plan, [](const RtNode& node) { return node.shader == RtShader::Apply; });
        ok &= expect(out == 1u && applies == 1u && at_out < at_apply && at_apply + (plan.cache ? 2u : 1u) == plan.count, "one specular picture, one composite, last but for the cache's means");
        ok &= expect(names == whole && (mix == 0u || rays < first) && first + 1u < at_out, "the signals packed and denoised once for every mix of them, after their rays, before the composite");
    }
    RtPlanInput reference = traced();
    reference.reference = true;
    reference.lamps = reference.indirect = reference.reflect = true;
    const RtPlan plan = rt_plan(reference);
    ok &= expect(planned(plan, is_lamps).first == 0u && !plan.lamps && planned(plan, [](const RtNode& node) { return node.shader == RtShader::RawHold; }).first == 0u,
                 "the reference traces no lamps and holds no signal");
    return ok;
}

// The sky and bounce light's part plans the radiance cache (cleared, updated, resolved) and the gather at full size, before the denoiser and
// the apply; with the part off, or in the reference, none of them.
bool the_indirect_light_plans_its_passes() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    RtWalk started;
    ok &= expect(started.start(nullptr, nullptr), "the walk starts");
    for (const bool indirect : {false, true}) {
        RtPlanInput in = traced();
        in.indirect = indirect;
        const RtPlan plan = rt_plan(in);
        std::vector<std::string_view> names;
        std::uint32_t at_apply = 0u, at_gather = 0u;
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            const RtNode& node = kRtNodes[plan.nodes[n]];
            if (node.indirect) {
                names.emplace_back(node.name);
            }
            at_apply = node.shader == RtShader::Apply ? n : at_apply;
            at_gather = node.shader == RtShader::Indirect ? n : at_gather;
        }
        const std::vector<std::string_view> expected{"sharc-clear", "indirect-trace", "indirect-order", "indirect", "sharc-update", "sharc-resolve"};
        ok &= expect(plan.indirect == indirect, "the plan says whether the sky and bounce light is traced");
        ok &= expect(indirect ? names == expected && at_gather < at_apply : names.empty(),
                     indirect ? "with the part on: the gather, the cache by this frame's lamps, then the apply"
                              : "with the part off: none of them");
    }
    // Low's sky light is one small pass, whatever denoiser follows: none of the bounce's, and no reservoir. The cache its mirrors' and glass's rays read runs beside it.
    for (const bool guides : {false, true}) {
        RtPlanInput low = traced();
        low.indirect = true;
        low.bounce = false;
        low.guides = guides;
        const RtPlan plan = rt_plan(low);
        std::vector<std::string_view> names;
        bool reservoirs = false;
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            const RtNode& node = kRtNodes[plan.nodes[n]];
            if (node.indirect) {
                names.emplace_back(node.name);
            }
            for (const RtRes res : node.writes) {
                reservoirs = reservoirs || res == RtRes::GiReservoirs || res == RtRes::GiWeights;
            }
        }
        ok &= expect(names == std::vector<std::string_view>{"sharc-clear", "indirect-sky", "sharc-update", "sharc-resolve"} && !reservoirs, "Low: the sky's light in one pass, no bounce and no reservoir");
    }
    ok &= expect(!rt_light_bounces(kRtPartsLow) && !rt_light_bounces(0u) && rt_light_bounces(kRtPartsMedium) && rt_light_bounces(kRtPartsUltra), "every preset but Low bounces");
    RtPlanInput reference = traced();
    reference.reference = true;
    reference.indirect = true;
    const RtPlan plan = rt_plan(reference);
    bool any = false;
    for (std::uint32_t n = 0; n < plan.count; ++n) {
        any = any || kRtNodes[plan.nodes[n]].indirect;
    }
    ok &= expect(!any && !plan.indirect, "the reference plans none of the real-time sky and bounce light");
    // The reads a pass may go without: the glowing lines' at the lamps' where the frame has none; a signal whose part is off, at the pass that holds the raw signals and at the composites; the denoised pictures
    // and the air at the composites; the clear layer's surfaces at the opaque
    // layer's (g_pass.y, rt_surface.hlsl hidden_by_water). The gather's histories are pairs.
    for (const RtNode& node : kRtNodes) {
        for (const RtRes res : node.reads) {
            const bool signal = res == RtRes::LightsRaw || res == RtRes::LightsSpec || res == RtRes::LightsWhole || res == RtRes::IndirectRaw || res == RtRes::ReflectRaw || res == RtRes::ReflectHitInfo;
            const bool picture = res == RtRes::DiffuseOut || res == RtRes::SpecularOut, sun = res == RtRes::SunOut || res == RtRes::SunRaw;
            const bool held = res == RtRes::LampsHeld || res == RtRes::ShineHeld || res == RtRes::BounceHeld || res == RtRes::MirrorHeld;
            const bool allowed =
                (node.shader == RtShader::Apply && (held || picture || res == RtRes::Mirror || res == RtRes::Scatter || (sun && !node.reference))) ||
                (node.shader == RtShader::ReflectOut && (held || picture || sun)) ||
                ((node.shader == RtShader::Indirect || node.shader == RtShader::SharcUpdate) && res == RtRes::SunRaw) ||
                (node.shader == RtShader::SharcUpdate && res == RtRes::LightsRaw) ||
                (node.shader == RtShader::Lights && (res == RtRes::LineLight || res == RtRes::LineShine || res == RtRes::LinePick || res == RtRes::LineTiles)) ||
                (node.shader == RtShader::RrGuides && (res == RtRes::ReflectRaw || res == RtRes::IndirectRaw || res == RtRes::Guide2 || res == RtRes::Normals2 ||
                                                       res == RtRes::Material2 || res == RtRes::LayerItem || res == RtRes::Motion2)) ||
                (node.shader == RtShader::Clear && res == RtRes::Scatter) || ((node.shader == RtShader::RawHold || node.shader == RtShader::NrdPack) && signal) ||
                (node.shader == RtShader::Sun && res == RtRes::SunOut) ||  // (the frame before's)
                (node.shader == RtShader::Surface && !node.clear && (res == RtRes::Guide2 || res == RtRes::Material2));
            ok &= expect(!rt_optional_read(node, res) || allowed, "only the reads that may be missing are optional");
        }
    }
    // Each light once: the lamps' highlights reach the picture through the pass that holds the raw signals, or the one that packs them for the denoiser, and
    // through nothing else; the reflections' rays read none (folded into R they were moved as the mirror image moves).
    for (const RtNode& node : kRtNodes) {
        const auto reads = [&node](RtRes res) { return std::find(std::begin(node.reads), std::end(node.reads), res) != std::end(node.reads); };
        if (reads(RtRes::LightsSpec)) {
            ok &= expect(rt_shows_signal(node) || node.shader == RtShader::RawHold || node.shader == RtShader::NrdPack, "the highlights are read by the pass that holds the raw signals");
        }
        ok &= expect(!(reads(RtRes::DiffuseOut) && (reads(RtRes::LightsRaw) || reads(RtRes::IndirectRaw))) || rt_shows_signal(node),
                     "no pass adds a raw signal to the denoised light that holds it");
        ok &= expect(!(reads(RtRes::SpecularOut) && (reads(RtRes::LightsSpec) || reads(RtRes::ReflectRaw))) || rt_shows_signal(node),
                     "nor to the denoised specular");
    }
    ok &= expect(rt_res_info(RtRes::LightSeen).history && rt_res_info(RtRes::LightSeen).size == RtSize::Full, "the light on what the screen shows is a pair at full size");
    // What the composite takes is a word a pixel, or the denoiser's own half floats. Planted: a signal in half floats.
    const auto words = [](RtRes res) { return rt_res_info(res).format == rt::ImageFormat::R32ui; };
    ok &= expect(rt_res_info(RtRes::DiffuseOut).format == rt::ImageFormat::Rgba16f && rt_res_info(RtRes::SpecularOut).format == rt::ImageFormat::Rgba16f,
                 "the light the composite takes, in the denoiser's half floats");
    for (const RtRes res : {RtRes::LightSeen, RtRes::LightSeenBefore, RtRes::LampsHeld, RtRes::ShineHeld, RtRes::BounceHeld, RtRes::MirrorHeld, RtRes::Factor, RtRes::Added}) {
        ok &= expect(words(res), "and what the composite writes, and the next frame's rays read: a word a pixel");
    }
    ok &= expect(!words(RtRes::ReflectRaw), "a signal in half floats is told");
    // The clear layer: planned with water or glass whatever the sky and bounce light's part (the shading frame and the
    // radiance cache run for it), its visibility first and its colour before the apply; never in the reference.
    for (const bool with_indirect : {false, true}) {
        RtPlanInput clear_in = traced();
        clear_in.clear = true;
        clear_in.indirect = with_indirect;
        const RtPlan clear_plan = rt_plan(clear_in);
        std::vector<std::string_view> clear_names;
        std::uint32_t at_clear = 0u, at_apply = 0u, at_clear_time = 0u, at_over = 0u, at_ground = 0u;
        for (std::uint32_t n = 0; n < clear_plan.count; ++n) {
            const RtNode& node = kRtNodes[clear_plan.nodes[n]];
            if (node.clear) {
                clear_names.emplace_back(node.name);
            }
            at_clear = node.shader == RtShader::Clear ? n : at_clear;
            at_clear_time = node.shader == RtShader::ClearTime ? n : at_clear_time;
            at_over = node.shader == RtShader::Surface && node.clear ? n : at_over;
            at_ground = node.shader == RtShader::Surface && !node.clear ? n : at_ground;
            at_apply = node.shader == RtShader::Apply ? n : at_apply;
        }
        const std::vector<std::string_view> expected{"primary-vis-clear", "surface-clear", "sun-clear", "sun-soft-1", "sun-soft-2", "transmit", "clear", "clear-time"};
        // The ground's surfaces are named after the water's: the ground water hides whole is lit by no pass.
        ok &= expect(at_over != 0u && at_over < at_ground && rt_node_needs(kRtNodes[clear_plan.nodes[at_ground]], kRtNodes[clear_plan.nodes[at_over]]),
                     "the clear layer's surfaces come before the opaque layer's, which reads them");
        bool cache = false;
        for (std::uint32_t n = 0; n < clear_plan.count; ++n) {
            cache = cache || kRtNodes[clear_plan.nodes[n]].shader == RtShader::SharcUpdate;
        }
        ok &= expect(clear_plan.clear && clear_plan.cache && cache && clear_names == expected && at_clear < at_clear_time &&
                         at_clear < at_apply,
                     with_indirect ? "water or glass: the clear layer's eight passes (its colour then its filter over time) before the apply"
                                   : "water or glass without the sky and bounce light: the same eight, the radiance cache for them");
        const RtNode &drawn = kRtNodes[clear_plan.nodes[at_clear]], &over_time = kRtNodes[clear_plan.nodes[at_clear_time]];
        ok &= expect(drawn.writes[1] == RtRes::ClearMirror && over_time.reads[7] == RtRes::ClearMirror && rt_res_info(RtRes::ClearMirror).format == rt::ImageFormat::R16f,
                     "how far the clear layer's mirror ray went reaches its filter over time at t16");
    }
    RtPlanInput clear_reference = traced();
    clear_reference.reference = true;
    clear_reference.clear = true;
    clear_reference.indirect = true;
    const RtPlan clear_ref_plan = rt_plan(clear_reference);
    bool clear_any = false;
    for (std::uint32_t n = 0; n < clear_ref_plan.count; ++n) {
        clear_any = clear_any || kRtNodes[clear_ref_plan.nodes[n]].clear;
    }
    ok &= expect(!clear_any && !clear_ref_plan.clear, "the reference plans no clear layer");
    ok &= expect(rt_res_info(RtRes::GiReservoirs).history && rt_res_info(RtRes::GiReservoirs).size == RtSize::Full &&
                     rt_res_info(RtRes::IndirectRaw).size == RtSize::Full && rt_res_info(RtRes::ReflectHitInfo).size == RtSize::Full,
                 "the reservoirs keep their history, and they, I and the reflected hits are at full size");
    return ok;
}

// The light in the air: planned where the frame has air (or water about the eye, or a beam) whatever the sky and bounce
// light's part, the volume then its integral before the clear layer and the apply that read it; never in the reference.
// Its images are volumes of kRtFroxels, the volume's two with their frame before's.
bool the_air_plans_its_passes() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    RtWalk started;
    ok &= expect(started.start(nullptr, nullptr), "the walk starts");
    for (const bool air : {false, true}) {
        for (const bool indirect : {false, true}) {
            RtPlanInput in = traced();
            in.volume = air;
            in.indirect = indirect;
            in.clear = true;
            const RtPlan plan = rt_plan(in);
            std::vector<std::string_view> names;
            std::uint32_t at_scatter = 0u, at_clear = 0u, at_apply = 0u;
            for (std::uint32_t n = 0; n < plan.count; ++n) {
                const RtNode& node = kRtNodes[plan.nodes[n]];
                if (node.volume) {
                    names.emplace_back(node.name);
                }
                at_scatter = node.shader == RtShader::Scatter ? n : at_scatter;
                at_clear = node.shader == RtShader::Clear ? n : at_clear;
                at_apply = node.shader == RtShader::Apply ? n : at_apply;
            }
            const bool planned = air;
            const std::vector<std::string_view> expected{"volume", "scatter"};
            ok &= expect(plan.volume == planned && (planned ? names == expected && at_scatter < at_clear && at_clear < at_apply : names.empty()),
                         planned ? "air: the volume, its integral, then the clear layer and the apply, with or without the bounce"
                                 : "no air: no volume");
        }
    }
    RtPlanInput reference = traced();
    reference.reference = true;
    reference.volume = true;
    reference.indirect = true;
    const RtPlan plan = rt_plan(reference);
    bool any = false;
    for (std::uint32_t n = 0; n < plan.count; ++n) {
        any = any || kRtNodes[plan.nodes[n]].volume;
    }
    ok &= expect(!any && !plan.volume, "the reference plans no volume");
    ok &= expect(rt_res_info(RtRes::Volume).size == RtSize::Froxel && rt_res_info(RtRes::Volume).history &&
                     rt_res_info(RtRes::VolumeLights).history && rt_res_info(RtRes::Scatter).size == RtSize::Froxel &&
                     !rt_res_info(RtRes::Scatter).history && rt_res_base(RtRes::VolumeBefore) == RtRes::Volume &&
                     rt_res_base(RtRes::VolumeLightsBefore) == RtRes::VolumeLights,
                 "the volumes are froxels; the volume's two keep the frame before's, the integral none");
    return ok;
}

// The world light grid (RtEmitterList::grid): an emitter is listed in the cells its reach touches about the eye, and in
// no other; one past the grid in none.
bool the_light_grid_lists_each_emitter_where_it_reaches() {
    bool ok = true;
    const float eye[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    RtEmitterList list;
    list.begin();
    RtLamp near_lamp;
    near_lamp.id = 1u;
    near_lamp.position[0] = 100.0f;
    near_lamp.reach = 100.0f;
    near_lamp.colour[0] = near_lamp.colour[1] = near_lamp.colour[2] = 1.0f;
    RtLamp far_lamp = near_lamp;
    far_lamp.id = 2u;
    far_lamp.position[0] = 100000.0f;
    ok &= expect(list.add_lamp(near_lamp, eye) && list.add_lamp(far_lamp, eye), "two lamps");
    list.finish(100.0f / 3.14159265f);
    const float up[3] = {0.0f, 1.0f, 0.0f};
    list.grid(up);
    const auto& axis = list.grid_axis();
    const std::span<const std::uint32_t> words = list.grid_words();
    ok &= expect(words.size() >= std::size_t{kRtGridCells} * 2u + 1u, "two words a cell, then the entries");
    const auto cell_at = [&](const float at[3]) {
        int c[3];
        for (unsigned a = 0; a < 3u; ++a) {
            c[a] = static_cast<int>(std::floor(at[0] * axis[a][0] + at[1] * axis[a][1] + at[2] * axis[a][2] + axis[a][3]));
        }
        return (static_cast<std::uint32_t>(c[2]) * kRtGridUp + static_cast<std::uint32_t>(c[1])) * kRtGridAcross + static_cast<std::uint32_t>(c[0]);
    };
    const float at_lamp[3] = {100.0f, 0.0f, 0.0f};
    const std::uint32_t cell = cell_at(at_lamp);
    const std::uint32_t first = words[cell * 2u], count = words[cell * 2u + 1u];
    ok &= expect(count == 1u && (words[std::size_t{kRtGridCells} * 2u + first] & 0xFFFFu) == 0u &&
                     words[std::size_t{kRtGridCells} * 2u + first] >> 16u == 1u,
                 "the near lamp is listed in its own cell, standing for itself");
    std::uint32_t total = 0u, far_listed = 0u;
    for (std::uint32_t c = 0; c < kRtGridCells; ++c) {
        total += words[c * 2u + 1u];
        for (std::uint32_t e = 0; e < words[c * 2u + 1u]; ++e) {
            far_listed += (words[std::size_t{kRtGridCells} * 2u + words[c * 2u] + e] & 0xFFFFu) == 1u ? 1u : 0u;
        }
    }
    ok &= expect(total == list.grid_entries() && total >= 1u && far_listed == 0u, "the far lamp is in no cell");
    std::uint32_t most_seen = 0u, over_seen = 0u;
    for (std::uint32_t c = 0; c < kRtGridCells; ++c) {
        most_seen = std::max(most_seen, words[c * 2u + 1u]);
        over_seen += words[c * 2u + 1u] > 0u ? 1u : 0u;
    }
    ok &= expect(list.grid_cell_most() == most_seen && most_seen == 1u && list.grid_cells_over(0u) == over_seen &&
                     list.grid_cells_over(1u) == 0u,
                 "the grid's census: the most entries in one cell, and the cells over a count");
    // Held (C6): the most emitters, each a landmark's reach over every cell, list at most kRtGridMostEntries entries,
    // the strongest among them; and the particles among a full grid stand for those left out.
    RtEmitterList full;
    full.begin();
    RtLamp landmark = near_lamp;
    landmark.macro = true;
    landmark.radius = 1000.0f;
    landmark.candela = 100000.0f;
    for (std::uint32_t n = 0; n < kRtMostEmitters; ++n) {
        landmark.id = 1000u + n;
        landmark.candela = n == 300u ? 200000.0f : 100000.0f;
        landmark.kind = n % 4u == 3u ? 2u : 0u;
        full.add_lamp(landmark, eye);
    }
    full.finish(100.0f / 3.14159265f);
    full.grid(up);
    const std::span<const std::uint32_t> held = full.grid_words();
    std::size_t held_total = 0u, strongest = 0u, standing_for = 0u, particle_entries = 0u;
    for (std::uint32_t c = 0; c < kRtGridCells; ++c) {
        held_total += held[c * 2u + 1u];
        for (std::uint32_t e = 0; e < held[c * 2u + 1u]; ++e) {
            const std::uint32_t entry = held[std::size_t{kRtGridCells} * 2u + held[c * 2u] + e];
            strongest += (entry & 0xFFFFu) == 300u ? 1u : 0u;
            if ((entry & 0xFFFFu) % 4u == 3u) {
                ++particle_entries;
                standing_for += entry >> 16u;
            }
        }
    }
    ok &= expect(held_total == full.grid_entries() && held_total <= kRtGridMostEntries && held_total > kRtGridMostEntries / 2u,
                 "a full grid is held to its most entries");
    ok &= expect(strongest == kRtGridCells, "the strongest lamp keeps every cell it reaches");
    ok &= expect(particle_entries != 0u && standing_for > particle_entries, "the particles kept stand for those left out");
    return ok;
}

// A lamp's beam (rt_emitters.h kRtEmitterBeam, the game's light volumes): one emitter whose way turns with the eye
// and comes back from its octahedral bits as the shader reads them, whose colour stays the share the game's alpha
// gives (finish leaves it, as its reach) and which is no light without a way or a share.
bool a_beam_keeps_its_way_share_and_reach() {
    bool ok = true;
    const float eye[12] = {1, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, -500};  // the world's z is the eye's -y: a turn about x
    RtEmitterList list;
    list.begin();
    RtLamp beam;
    beam.id = 0xBEA;
    beam.kind = kRtEmitterBeam;
    beam.position[1] = 300.0f;
    beam.direction[2] = 1.0f;  // along the world's z: the eye's -y
    beam.radius = 150.0f;
    beam.reach = 1600.0f;
    beam.candela = 1.2f;
    beam.colour[0] = beam.colour[1] = beam.colour[2] = 1.0f;
    ok &= expect(list.add_lamp(beam, eye), "a beam with a way, a share and a reach is a light");
    RtLamp wayless = beam;
    wayless.direction[2] = 0.0f;
    ok &= expect(!list.add_lamp(wayless, eye), "a beam with no way is none");
    RtLamp dark = beam;
    dark.candela = 0.0f;
    ok &= expect(!list.add_lamp(dark, eye), "a beam with no share is none");
    ok &= expect(list.emitters().size() == 1u, "one emitter");
    const float shared_before = list.emitters()[0].colour[2];
    list.finish(100.0f / 3.14159265f);
    const RtEmitter& e = list.emitters()[0];
    ok &= expect(e.kind == kRtEmitterBeam && (e.shape & 7u) == kRtShapeBeam, "its kind and shape");
    ok &= expect(e.reach == 1600.0f && e.radius == 150.0f, "finish keeps its reach and radius");
    ok &= expect(e.colour[2] == shared_before && std::fabs(e.colour[2] - 1.2f) < 1e-4f, "finish keeps its share (white at 1.2)");
    ok &= expect(e.centre[1] == 0.0f && e.centre[2] == -200.0f, "its disc in the eye's space");
    // The shader's decoding (rt_common.hlsli emitter_light).
    float n[3] = {static_cast<float>(e.shape >> 4u & 0x3FFFu) * (2.0f / 16383.0f) - 1.0f,
                  static_cast<float>(e.shape >> 18u) * (2.0f / 16383.0f) - 1.0f, 0.0f};
    n[2] = 1.0f - std::fabs(n[0]) - std::fabs(n[1]);
    const float fold = std::clamp(-n[2], 0.0f, 1.0f);
    n[0] += n[0] >= 0.0f ? -fold : fold;
    n[1] += n[1] >= 0.0f ? -fold : fold;
    const float size = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    ok &= expect(std::fabs(n[0] / size) < 1e-3f && std::fabs(n[1] / size + 1.0f) < 1e-3f && std::fabs(n[2] / size) < 1e-3f,
                 "its way comes back as the eye's -y");
    return ok;
}

// A cone of light (rt_emitters.h rt_cone_of): a ring of 8 vertices of radius 10 at z 0 and one of radius 100 at z 400
// is a cone from the narrow ring along +z, its radius 10, its length 400, its spread 90 / 400; taken through rows that
// double it and move it, all of those doubled and moved. Its rings swapped it runs the other way. A cylinder (both rings
// 100) and a short wide funnel (length under the wide radius) are none, and so is a shape fatter between its ends than
// the cone through them: a spindle (a tip, a ring of 100 at the middle, a ring of 60 at the far end) and a Star Bit (five
// spikes of 40 about its middle between a tip and a spread of spikes at the far end). As a lamp its spread rides in its kind word
// (1/4096 a unit), it keeps a candela, and finish makes its colour I spread^2 / r^2 over the exposure.
// A kept picture's camera line (core/picture_eye.h, RTQA-052): the harness camera step's form. The identity view's eye is
// the origin looking along -z, up +y; a camera at (10, 20, 30) turned to look along +x (its rows: x (0, 0, 1), y up,
// z (-1, 0, 0); t = -R e) gives that eye, a point 1000 along +x and its up, its fov_y in degrees. A view with no look
// and an orthographic one (fov_y 0) give no line.
bool a_pictures_camera_is_logged_as_the_camera_step_takes_it() {
    bool ok = true;
    const std::array<float, 12> identity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    ok &= expect(picture_eye_line(identity, 0.7853982f) ==
                     "[rt] picture eye: eye -0.000 -0.000 -0.000 at -0.000 -0.000 -1000.000 up 0.00000 1.00000 0.00000 fov_y 45.0000" ||
                     picture_eye_line(identity, 0.7853982f) ==
                         "[rt] picture eye: eye 0.000 0.000 0.000 at 0.000 0.000 -1000.000 up 0.00000 1.00000 0.00000 fov_y 45.0000",
                 "the identity view: the origin, looking along -z");
    const std::array<float, 12> turned = {0, 0, 1, -30, 0, 1, 0, -20, -1, 0, 0, 10};
    ok &= expect(picture_eye_line(turned, 1.0471976f) ==
                     "[rt] picture eye: eye 10.000 20.000 30.000 at 1010.000 20.000 30.000 up 0.00000 1.00000 0.00000 fov_y 60.0000",
                 "a camera at (10, 20, 30) looking along +x");
    ok &= expect(picture_eye_line(std::array<float, 12>{}, 1.0f).empty() && picture_eye_line(identity, 0.0f).empty(),
                 "no look, or an orthographic view: no line");
    return ok;
}

bool a_cone_of_light_is_measured_and_spreads() {
    bool ok = true;
    const auto rings = [](float near_r, float far_r, float far_z) {
        std::vector<float> v;
        for (int k = 0; k < 8; ++k) {
            const float a = 0.785398f * static_cast<float>(k);
            v.insert(v.end(), {near_r * std::cos(a), near_r * std::sin(a), 0.0f});
            v.insert(v.end(), {far_r * std::cos(a), far_r * std::sin(a), far_z});
        }
        return v;
    };
    const float identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    const float doubled[3][4] = {{2, 0, 0, 50}, {0, 2, 0, 0}, {0, 0, 2, 0}};
    std::vector<float> cone_v = rings(10.0f, 100.0f, 400.0f);
    const float lo[3] = {-100, -100, 0}, hi[3] = {100, 100, 400};
    const auto bytes = [](const std::vector<float>& v) { return reinterpret_cast<const unsigned char*>(v.data()); };
    RtCone cone;
    ok &= expect(rt_cone_of(bytes(cone_v), 16u, 12u, lo, hi, identity, cone), "a cone is a cone");
    ok &= expect(std::fabs(cone.radius - 10.0f) < 0.01f && std::fabs(cone.length - 400.0f) < 0.01f &&
                     std::fabs(cone.spread - 90.0f / 400.0f) < 1e-4f && std::fabs(cone.way[2] - 1.0f) < 1e-5f && std::fabs(cone.apex[2]) < 1e-4f,
                 "its radius, length, spread, way and apex");
    RtCone big;
    ok &= expect(rt_cone_of(bytes(cone_v), 16u, 12u, lo, hi, doubled, big) && std::fabs(big.radius - 20.0f) < 0.01f &&
                     std::fabs(big.length - 800.0f) < 0.01f && std::fabs(big.spread - 90.0f / 400.0f) < 1e-4f && std::fabs(big.apex[0] - 50.0f) < 1e-3f,
                 "through rows that double and move it");
    std::vector<float> turned = rings(100.0f, 10.0f, 400.0f);
    RtCone back;
    ok &= expect(rt_cone_of(bytes(turned), 16u, 12u, lo, hi, identity, back) && std::fabs(back.way[2] + 1.0f) < 1e-5f &&
                     std::fabs(back.apex[2] - 400.0f) < 1e-3f,
                 "its rings swapped, it runs from the far end back");
    std::vector<float> rod = rings(100.0f, 100.0f, 400.0f);
    RtCone none;
    ok &= expect(!rt_cone_of(bytes(rod), 16u, 12u, lo, hi, identity, none), "a cylinder is no cone");
    std::vector<float> funnel = rings(10.0f, 100.0f, 60.0f);
    const float lo_f[3] = {-100, -100, 0}, hi_f[3] = {100, 100, 60};
    ok &= expect(!rt_cone_of(bytes(funnel), 16u, 12u, lo_f, hi_f, identity, none), "a short wide funnel is none");
    {
        std::vector<float> spindle = {0.0f, 0.0f, 0.0f};
        for (int k = 0; k < 8; ++k) {
            const float a = 0.785398f * static_cast<float>(k);
            spindle.insert(spindle.end(), {100.0f * std::cos(a), 100.0f * std::sin(a), 200.0f});
            spindle.insert(spindle.end(), {60.0f * std::cos(a), 60.0f * std::sin(a), 400.0f});
        }
        const float lo_s[3] = {-100, -100, 0}, hi_s[3] = {100, 100, 400};
        ok &= expect(!rt_cone_shape_of(bytes(spindle), 17u, 12u, lo_s, hi_s).found && !rt_cone_of(bytes(spindle), 17u, 12u, lo_s, hi_s, identity, none),
                     "a spindle, fat at its middle, is no cone");
        std::vector<float> star = {0.0f, 0.0f, -41.0f};  // the tip
        for (int k = 0; k < 5; ++k) {
            const float a = 1.256637f * static_cast<float>(k);
            star.insert(star.end(), {40.0f * std::cos(a), 40.0f * std::sin(a), 0.0f});           // a spike about the middle
            star.insert(star.end(), {12.0f * std::cos(a + 0.6f), 12.0f * std::sin(a + 0.6f), 0.0f});  // between spikes
            star.insert(star.end(), {30.0f * std::cos(a), 30.0f * std::sin(a), 41.0f});          // the far end's spread
        }
        const float lo_b[3] = {-40, -40, -41}, hi_b[3] = {40, 40, 41};
        ok &= expect(!rt_cone_shape_of(bytes(star), 16u, 12u, lo_b, hi_b).found && !rt_cone_of(bytes(star), 16u, 12u, lo_b, hi_b, identity, none),
                     "a Star Bit is no cone");
    }
    // A model's mesh (C6): its shape measured once from its positions (rt_cone_shape_of, as the registries do), then
    // placed under each frame's matrix (rt_cone_place), is the cone measured and placed at once under that matrix.
    const RtConeShape shape = rt_cone_shape_of(bytes(cone_v), 16u, 12u, lo, hi);
    RtCone placed, placed_big;
    ok &= expect(shape.found && rt_cone_place(shape, identity, placed) && rt_cone_place(shape, doubled, placed_big),
                 "a shape measured once places under any matrix");
    ok &= expect(std::memcmp(&placed, &cone, sizeof(RtCone)) == 0 && std::memcmp(&placed_big, &big, sizeof(RtCone)) == 0,
                 "placed, it is the cone measured where it is placed");
    ok &= expect(!rt_cone_place(rt_cone_shape_of(bytes(rod), 16u, 12u, lo, hi), identity, none) && !rt_cone_place(RtConeShape{}, identity, none),
                 "a cylinder's shape places as none, and no shape at all as none");
    // A glow chain's links share the part's length (C6): four links of radius 150 along 900 units share 1200, each 300;
    // the same links out of order the same; links of radius 400 about a bend share their walk, not 8 x 400; one link
    // keeps its diameter.
    {
        const float line_at[12] = {0, 0, 0, 300, 0, 0, 600, 0, 0, 900, 0, 0}, line_r[4] = {150, 150, 150, 150};
        const std::vector<float> line = rt_chain_lengths(line_at, line_r, 4u);
        const float mixed_at[12] = {600, 0, 0, 0, 0, 0, 900, 0, 0, 300, 0, 0};
        const std::vector<float> mixed = rt_chain_lengths(mixed_at, line_r, 4u);
        ok &= expect(line.size() == 4u && std::fabs(line[0] - 300.0f) < 0.01f && std::fabs(line[3] - 300.0f) < 0.01f &&
                         std::fabs(mixed[0] + mixed[1] + mixed[2] + mixed[3] - 1200.0f) < 0.01f,
                     "a straight chain's links share its length, in any order");
        const float bend_at[12] = {0, 0, 0, 300, 0, 0, 300, 300, 0, 0, 300, 0}, bend_r[4] = {400, 400, 400, 400};
        const std::vector<float> bend = rt_chain_lengths(bend_at, bend_r, 4u);
        ok &= expect(std::fabs(bend[0] + bend[1] + bend[2] + bend[3] - 1700.0f) < 0.01f, "a bent chain shares its walk and its ends, not each link's diameter");
        const float one_r[1] = {80};
        ok &= expect(rt_chain_lengths(line_at, one_r, 1u)[0] == 160.0f && rt_chain_lengths(nullptr, nullptr, 0u).empty(), "one link keeps its diameter");
    }
    // As a lamp.
    const float eye[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    RtEmitterList list;
    list.begin();
    RtLamp spot;
    spot.id = 0x5907;
    spot.kind = kRtEmitterBeam;
    std::copy_n(cone.way, 3u, spot.direction);
    spot.radius = cone.radius;
    spot.spread = cone.spread;
    spot.reach = 800.0f;
    spot.candela = 400.0f;
    spot.colour[0] = spot.colour[1] = spot.colour[2] = 1.0f;
    ok &= expect(list.add_lamp(spot, eye), "a spotlight is a light");
    const float exposure = 100.0f;  // pi W
    list.finish(exposure / 3.14159265f);
    const RtEmitter& e = list.emitters()[0];
    ok &= expect((e.kind & 0xFFFFu) == kRtEmitterBeam && (e.kind >> 16u) == static_cast<std::uint32_t>(std::lround(cone.spread * 4096.0f)),
                 "its spread in its kind word");
    const float want = 400.0f * cone.spread * cone.spread / (exposure * 0.1f * 0.1f);
    ok &= expect(std::fabs(e.colour[0] - want) < want * 1e-3f && e.reach == 800.0f, "its colour from its candela, its reach kept");
    // Far along it (the shader's (r / R)^2), I / d^2 over the exposure, within the apex's own few percent.
    const float d = 2000.0f, width = e.radius + cone.spread * d, far_share = e.colour[0] * (e.radius / width) * (e.radius / width);
    ok &= expect(std::fabs(far_share - 400.0f / (exposure * 20.0f * 20.0f)) < 0.05f * far_share, "I / d^2 far along it");
    // As a spot (kRtEmitterSpot, rt_glue.cpp's cones): its inner and outer half angles in its kind word, its way in its
    // shape as a beam's, its colour and reach a lamp's from its candela; no way, no light.
    RtEmitterList spots;
    spots.begin();
    RtLamp lamp;
    lamp.id = 0x5908;
    lamp.kind = kRtEmitterSpot;
    std::copy_n(cone.way, 3u, lamp.direction);
    lamp.radius = cone.radius;
    lamp.outer_degrees = 38.0f;
    lamp.inner_degrees = 20.0f;
    lamp.candela = 450.0f;
    lamp.colour[0] = lamp.colour[1] = lamp.colour[2] = 1.0f;
    RtLamp wayless = lamp;
    std::fill_n(wayless.direction, 3u, 0.0f);
    ok &= expect(!spots.add_lamp(wayless, eye) && spots.emitters().empty(), "a spot with no way is none, and leaves no emitter");
    ok &= expect(spots.add_lamp(lamp, eye), "a spot is a light");
    spots.finish(exposure / 3.14159265f);
    const RtEmitter& s = spots.emitters()[0];
    const auto degrees = [](std::uint32_t step) { return static_cast<float>(step) * kRtSpotAngleStep; };
    ok &= expect((s.kind & 0xFFFFu) == kRtEmitterSpot && (s.shape & 7u) == kRtShapeBeam, "its kind and shape");
    ok &= expect(std::fabs(degrees(s.kind >> 16u & 255u) - 20.0f) < kRtSpotAngleStep && std::fabs(degrees(s.kind >> 24u) - 38.0f) < kRtSpotAngleStep,
                 "its inner and outer cones in its kind word");
    const float spot_metres = s.radius / kRtUnitsPerMetre;
    ok &= expect(std::fabs(s.colour[0] - 450.0f / (exposure * spot_metres * spot_metres)) < 1e-3f * s.colour[0] && s.reach > s.radius,
                 "its colour a lamp's from its candela, a reach of its own");
    return ok;
}

// The emitter list (rt_emitters.h): a game lamp becomes one emitter in the eye's space, its colour the share of a
// surface's colour it adds at its radius at the stage's exposure, its reach where that falls under a fiftieth; the tiles
// list it where it reaches; the frame before's are linked by what they are.
// A landmark's lamp (RtLamp::macro: the star core) passes a small lamp's caps on candela, radius and reach; the same
// lamp not marked is held to them.
bool a_landmark_lamp_reaches_past_the_small_caps() {
    bool ok = true;
    const float eye[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -1000};
    RtEmitterList list;
    list.begin();
    RtLamp big;
    big.id = 0x77;
    big.colour[0] = big.colour[1] = big.colour[2] = 1.0f;
    big.radius = 600.0f;
    big.candela = 40000.0f;
    RtLamp core = big;
    core.id = 0x78;
    core.macro = true;
    ok &= expect(list.add_lamp(big, eye) && list.add_lamp(core, eye), "both are lights");
    list.finish(150.0f / 3.14159265f);
    const RtEmitter& capped = list.emitters()[0];
    const RtEmitter& landmark = list.emitters()[1];
    ok &= expect(capped.radius == kRtLampMostRadius && capped.reach == kRtLampMostReach, "unmarked: held to a small lamp's caps");
    ok &= expect(landmark.radius == 600.0f && landmark.reach > 10000.0f && landmark.reach <= kRtMacroMostReach,
                 "a landmark keeps its size and reaches past 10,000 units");
    list.begin();
    ok &= expect(list.add_lamp(core, eye) && list.add_lamp(big, eye), "listed again, the other way round");
    list.finish(150.0f / 3.14159265f);
    ok &= expect(list.emitters()[0].reach > 10000.0f && list.emitters()[1].reach == kRtLampMostReach,
                 "the mark follows its own lamp after a new frame's begin");
    return ok;
}

bool the_emitters_are_finished_binned_and_linked() {
    bool ok = true;
    const float eye[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -1000};  // the world 10 m in front of the eye
    RtEmitterList list;
    list.begin();
    RtLamp lamp;
    lamp.id = 0x1234;
    lamp.reach = 200.0f;  // halves at 2 m: 37.5 x 4 = 150 candela
    lamp.colour[0] = lamp.colour[1] = lamp.colour[2] = 1.0f;
    ok &= expect(list.add_lamp(lamp, eye), "a lamp with a reach is a light");
    RtLamp dark;
    ok &= expect(!list.add_lamp(dark, eye), "a lamp with no reach and no candela is none");
    RtLamp broken = lamp;
    broken.position[1] = std::numeric_limits<float>::quiet_NaN();
    ok &= expect(!list.add_lamp(broken, eye), "a lamp whose place is not finite is none");
    ok &= expect(list.emitters().size() == 1u, "one emitter");
    const RtEmitter& e = list.emitters()[0];
    ok &= expect(e.centre[2] == -1000.0f && e.radius == 25.0f && e.slot == 0xFFFFFFFFu && e.kind == 0u, "its place, size and kind");
    const auto luma = [](const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    float overhead[3]{}, low_sun[3]{};
    rt_sun_through_air(1.0f, overhead);
    rt_sun_through_air(0.32f, low_sun);  // 18.7 degrees, Dusty Dune's
    ok &= expect(std::fabs(overhead[0] - 1.0f) < 1e-4f && std::fabs(overhead[2] - 1.0f) < 1e-4f, "an overhead sun is white");
    ok &= expect(std::fabs(luma(low_sun) - 1.0f) < 1e-4f && low_sun[0] > 1.05f && low_sun[0] < 1.1f && low_sun[2] > 0.78f &&
                     low_sun[2] < 0.85f, "a low sun is warmer at the same brightness");
    {
        // A stage lit by a wide body where the game names no key: Battlerock's planet (201 127 27.4 lux) amber at a
        // luminance of 1, its blue held to half its red; a grey body grey; a light of nothing or no number white.
        float amber[3]{}, grey[3]{}, nothing[3]{}, no_number[3]{};
        rt_body_tint(201.0f, 127.0f, 27.4f, amber);
        rt_body_tint(50.0f, 50.0f, 50.0f, grey);
        rt_body_tint(0.0f, 0.0f, 0.0f, nothing);
        rt_body_tint(NAN, 1.0f, 1.0f, no_number);
        ok &= expect(std::fabs(luma(amber) - 1.0f) < 1e-4f && amber[0] > 1.1f && amber[2] < 0.7f &&
                         amber[0] / amber[2] <= 2.0f + 1e-3f && amber[0] / amber[2] > 1.95f,
                     "a planet's amber, its saturation held to two to one");
        ok &= expect(std::fabs(grey[0] - 1.0f) < 1e-5f && std::fabs(grey[2] - 1.0f) < 1e-5f, "a grey body lights white");
        ok &= expect(nothing[0] == 1.0f && nothing[2] == 1.0f && no_number[0] == 1.0f && no_number[1] == 1.0f, "nothing or no number: white");
        float pure[3]{};
        rt_body_tint(0.0f, 0.0f, 400.0f, pure);
        ok &= expect(std::fabs(luma(pure) - 1.0f) < 1e-4f && pure[2] / std::max(pure[0], 1e-6f) <= 2.0f + 1e-3f,
                     "a pure blue body taken back to two to one");
    }
    {
        // Dusty Dune's painted sun 18.7 degrees up, Buoy Base's 2 degrees, over a ground whose up is y.
        const float up[3] = {0.0f, 1.0f, 0.0f};
        const float s187 = std::sin(18.7f / 57.29578f), c187 = std::cos(18.7f / 57.29578f);
        float seen[3] = {c187, s187, 0.0f}, unseen[3] = {c187, s187, 0.0f};
        rt_sun_lift(seen, up, true);
        rt_sun_lift(unseen, up, false);
        ok &= expect(seen[1] == s187 && seen[0] == c187 && unseen[1] == s187, "a sun over 18 degrees stays, seen or not");
        const float s2 = std::sin(2.0f / 57.29578f), c2 = std::cos(2.0f / 57.29578f);
        float low_seen[3] = {0.0f, s2, c2}, grazing[3] = {std::cos(0.1f), std::sin(0.1f), 0.0f};
        rt_sun_lift(low_seen, up, true);
        rt_sun_lift(grazing, up, false);
        ok &= expect(std::fabs(low_seen[1] - 0.0698f) < 1e-4f && low_seen[0] == 0.0f && low_seen[2] > 0.99f &&
                         std::fabs(low_seen[1] * low_seen[1] + low_seen[2] * low_seen[2] - 1.0f) < 1e-4f,
                     "a sun the player sees on the horizon stays on its bearing, at 4 degrees");
        ok &= expect(std::fabs(grazing[1] - 0.375f) < 1e-4f, "a grazing sun no one sees lifted to 22 degrees");
        // Beach Bowl (RTAAA-016): the game's sun object 4 degrees up, its sky's sun 31 degrees up on another bearing.
        const float s4 = std::sin(4.0f / 57.29578f), c4 = std::cos(4.0f / 57.29578f);
        const float s31 = std::sin(31.2f / 57.29578f), c31 = std::cos(31.2f / 57.29578f);
        const float object_low[3] = {0.0f, s4, c4}, sky_sun[3] = {c31, s31, 0.0f}, sky_far[3] = {2.0f * c31, 2.0f * s31, 0.0f};
        const float object_on_sky[3] = {c31, s31, 0.0f}, none[3] = {0.0f, 0.0f, 0.0f};
        ok &= expect(!rt_sun_seen(true, true, true, object_low, sky_sun), "a game sun the sky does not show there is no sun the player sees");
        ok &= expect(rt_sun_seen(true, true, true, object_on_sky, sky_far), "a game sun along its sky's sun is the one the player sees");
        ok &= expect(!rt_sun_seen(true, true, false, object_on_sky, sky_sun), "a game sun with no sun in its sky is none the player sees");
        ok &= expect(!rt_sun_seen(true, true, true, object_on_sky, none), "no sky way: not seen");
        ok &= expect(rt_sun_seen(false, true, false, object_low, none) && !rt_sun_seen(false, false, true, object_low, sky_sun),
                     "a sun from the sky's picture is seen; a key light is not");
        float beach[3] = {0.0f, s4, c4};
        rt_sun_lift(beach, up, rt_sun_seen(true, true, true, beach, sky_sun));
        ok &= expect(std::fabs(beach[1] - 0.375f) < 1e-4f && beach[0] == 0.0f && beach[2] > 0.9f,
                     "a low game sun its sky does not show lifted to 22 degrees, on its own bearing");
        float over[3] = {0.0f, 0.9f, std::sqrt(1.0f - 0.81f)};
        rt_sun_lift(over, up, false);
        ok &= expect(over[1] == 0.9f, "an unseen sun over 18 degrees stays");
    }
    const float cyan[3] = {0.095f, 0.612f, 0.934f};  // Dusty Dune's painted sky
    float sky[3]{};
    rt_sky_hue(cyan, 0.55f, 2.2f, sky);
    ok &= expect(std::fabs(luma(sky) - 1.0f) < 1e-4f && sky[0] < sky[1] && sky[1] < sky[2] &&
                     std::fabs(sky[2] / sky[0] - 2.2f) < 0.01f, "a painted cyan sky lights as a blue sky, twice as blue as red at most");
    const float grey_dome[3] = {0.3f, 0.3f, 0.3f}, black[3] = {0.0f, 0.0f, 0.0f};
    float grey[3]{}, none[3]{};
    rt_sky_hue(grey_dome, 0.55f, 2.2f, grey);
    rt_sky_hue(black, 0.55f, 2.2f, none);
    ok &= expect(std::fabs(grey[0] - 1.0f) < 1e-4f && std::fabs(grey[2] - 1.0f) < 1e-4f && none[1] == 1.0f, "a grey or black dome lights grey");
    list.finish(150.0f / 3.14159265f);
    // 150 cd over (pi W = 150 lux x (0.25 m)^2): 16 times a lit surface's colour at d = 0, so a quarter of it at 2 m, where the
    // game's falloff halves (r^2 / (d^2 + r^2)); reach sqrt(150 / 3) m.
    ok &= expect(std::fabs(list.emitters()[0].colour[1] - 16.0f) < 1e-3f, "its colour is its light at the source over pi W");
    ok &= expect(std::fabs(list.emitters()[0].reach - 100.0f * std::sqrt(50.0f)) < 0.1f, "its reach is where it falls under a fiftieth");
    const float ray[4] = {2.0f / 64.0f * 0.5f, -0.5f, -2.0f / 64.0f * 0.5f, 0.5f};  // 64 x 64 pixels, 90 degrees
    list.bin(64u, 64u, ray);
    ok &= expect(list.across() == 4u && list.down() == 4u && list.tiles().size() == 32u, "16-pixel tiles");
    std::uint32_t listed = 0u;
    for (std::size_t t = 0; t < 16u; ++t) {
        listed += list.tiles()[t * 2u + 1u];
    }
    ok &= expect(listed >= 1u && list.entries().size() == listed, "the lamp in front is listed in the tiles it reaches");
    list.link(true);
    ok &= expect(list.count_before() == 0u && list.places_before()[3] == 0.0f, "the first frame has none before");
    list.begin();
    lamp.position[0] = 10.0f;
    RtLamp other = lamp;
    other.id = 0x99;
    ok &= expect(list.add_lamp(other, eye) && list.add_lamp(lamp, eye), "two lamps the next frame");
    list.finish(150.0f / 3.14159265f);
    list.bin(64u, 64u, ray);
    list.link(true);
    ok &= expect(list.count_before() == 1u && list.remap()[0] == 1u, "the frame before's lamp is found at its new place in the list");
    ok &= expect(list.places_before()[3] == 0.0f && list.places_before()[4 + 2] == -1000.0f && list.places_before()[4 + 0] == 0.0f &&
                     list.places_before()[4 + 3] > 0.0f, "where it was before, with its reach; the new one was not there");
    list.begin();
    list.finish(150.0f / 3.14159265f);
    list.bin(64u, 64u, ray);
    list.link(false);
    ok &= expect(list.count_before() == 0u && list.emitters().empty(), "a cut links none");
    // Two lamps whose ids fold to the same 32 bits (their halves crossed: 1:2 and 2:1, C6) keep their own histories.
    RtLamp crossed_a = lamp, crossed_b = lamp;
    crossed_a.id = std::uint64_t{1} << 32u | 2u;
    crossed_b.id = std::uint64_t{2} << 32u | 1u;
    crossed_b.position[0] = 500.0f;
    list.begin();
    ok &= expect(list.add_lamp(crossed_a, eye), "the first lamp");
    list.finish(150.0f / 3.14159265f);
    list.bin(64u, 64u, ray);
    list.link(true);
    list.begin();
    ok &= expect(list.add_lamp(crossed_b, eye) && list.add_lamp(crossed_a, eye), "a lamp of the same folded id before it");
    ok &= expect(list.emitters()[0].id == list.emitters()[1].id, "the two fold to one 32-bit id");
    list.finish(150.0f / 3.14159265f);
    list.bin(64u, 64u, ray);
    list.link(true);
    ok &= expect(list.count_before() == 1u && list.remap()[0] == 1u, "the lamp before is found as itself, not the other");
    ok &= expect(list.places_before()[3] == 0.0f && list.places_before()[4 + 3] > 0.0f, "the new lamp was not there; the old one was");
    return ok;
}


// Spec row 14: not active, nothing scheduled and nothing allocated. Three ways to be not active.
bool inactive_schedules_nothing_and_allocates_nothing() {
    bool ok = true;
    World world;
    {
        // The setting off: the walk does not start and a frame given to it does nothing.
        rt::fake::reset_log();
        set_rt_caps(RtCaps{});
        rt::set_rt_wanted(false);
        RtWalk walk;
        ok &= expect(!walk.start(nullptr, nullptr), "setting off: the walk does not start");
        const RtFrameReport report = walk.frame(world.input());
        ok &= expect(report.recorded == 0u && report.refused == 0u && !report.scene && report.why != nullptr, "setting off: a frame records no pass");
        ok &= expect(nothing_made(rt::fake::log()), "setting off: no page, buffer, image, pass, build or structure was made");
        ok &= expect(rt_plan(RtPlanInput{true, true, true}).count == 0u, "setting off: the plan is empty");
    }
    {
        // Started, then the setting turned off while the game runs (the renderer stops the walk at its next frame start;
        // a frame that arrives before that still does nothing).
        rt::fake::ScopedRtOn on;
        RtWalk walk;
        ok &= expect(walk.start(nullptr, nullptr), "setting on: the walk starts");
        // Meshes wait for their structures and the frame has instances: whatever a frame would do, it would do here.
        walk.want(1u, triangle_mesh(0x10000u));
        walk.want(2u, triangle_mesh(0x20000u));
        rt::set_rt_wanted(false);
        const rt::fake::Log before = snapshot();
        const RtFrameReport report = walk.frame(world.input());
        const rt::fake::Log& after = rt::fake::log();
        ok &= expect(report.recorded == 0u && !report.scene, "turned off: a frame records no pass");
        ok &= expect(after.passes == before.passes && after.images == before.images && after.buffers == before.buffers &&
                         after.builds == before.builds && after.scenes == before.scenes && after.barriers == before.barriers &&
                         after.pages == before.pages,
                     "turned off: the frame called nothing and allocated nothing");
        ok &= expect(after.structures == before.structures && after.builds == 0u, "turned off: no structure was built for the waiting meshes");
        rt::set_rt_wanted(true);
    }
    {
        // A device that cannot trace.
        rt::fake::reset_log();
        RtCaps caps;
        caps.ray_queries = caps.acceleration_structures = caps.bindless = caps.enabled = true;  // no shaders in this build
        set_rt_caps(caps);
        rt::set_rt_wanted(true);
        RtWalk walk;
        ok &= expect(!walk.start(nullptr, nullptr), "no shaders: the walk does not start");
        ok &= expect(walk.frame(world.input()).recorded == 0u && nothing_made(rt::fake::log()), "no shaders: nothing is made, no pass scheduled");
        set_rt_caps(RtCaps{});
        rt::set_rt_wanted(false);
    }
    return ok;
}

// Active: the instances placed by the GPU, the scene built over them, then the graph in its order.
bool active_runs_the_graph() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    const rt::fake::Log& log = rt::fake::log();
    ok &= expect(log.buffers == 5u && walk.sharc_hash() != rt::kNoBuffer && walk.sharc_data() != rt::kNoBuffer,
                 "the cache's buffers and the clear tiles' counts are made at the start");
    ok &= expect(log.images == 0u && log.passes == 0u, "and no image or pass until a frame has something to trace");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));

    ++world.frame_index;
    const RtFrameReport first = walk.frame(world.input());
    ok &= expect(first.scene && first.instances == 2u && log.scene_instances == 2u, "the first frame builds its meshes and its scene");
    ok &= expect(walk.instance_buffer() != rt::kNoBuffer && log.buffers == 6u, "the instances are written into a buffer of the tracer's");
    // The instances, the noise (once), the cache's second table cleared (once), and every node.
    const std::uint32_t nodes = real_time_nodes();
    ok &= expect(first.recorded == nodes && first.refused == 0u && first.factor, "every pass of the graph is recorded and the factor written");
    ok &= expect(log.passes == nodes - kByPlugin + 3u, "and the back end saw them with the instances' pass, the noise's and the second table's clear");
    ok &= expect(log.faults == 0u, "no buffer is both read and written");
    ok &= expect(log.images != 0u, "the images were made by the frame that needed them");
    const std::uint32_t images = log.images;

    ++world.frame_index;
    const std::uint32_t passes = log.passes;
    const RtFrameReport second = walk.frame(world.input());
    // The radiance cache is cleared on its first frame alone.
    ok &= expect(second.recorded == nodes - 1u && log.passes == passes + nodes - kByPlugin, "the next frame fills no noise and clears no cache again");
    ok &= expect(log.images == images, "and makes no image at the same size");
    ok &= expect(second.clear_texture == nullptr, "a frame with no water or glass gives the clear layer's colour to no pixel");

    // A frame with water or glass records the clear layer's passes too, and the apply takes its colour.
    ++world.frame_index;
    RtFrameInput with_clear = world.input();
    with_clear.clear = true;
    const RtFrameReport clear = walk.frame(with_clear);
    ok &= expect(clear_nodes() == 8u && clear.recorded == nodes - 1u + clear_nodes() && clear.refused == 0u && clear.clear_texture != nullptr,
                 "water or glass: the clear layer's visibility, surfaces, sun and its two softening steps, T, colour and its filter over time, then the apply");
    const void* const raw_clear = reinterpret_cast<void*>(std::uintptr_t{walk.image(RtRes::Clear)} + 1u);
    ok &= expect(walk.image(RtRes::Clear) != rt::kNoImage && walk.image(RtRes::ClearAverage) != rt::kNoImage &&
                     clear.clear_texture == reinterpret_cast<void*>(std::uintptr_t{walk.image(RtRes::ClearShown)} + 1u) && clear.clear_texture != raw_clear,
                 "the renderer draws the clear layer's light over time, toned and fogged (rt_clear_time.hlsl), not its single frame");
    // T is told by one node: the water's build, then glass's and the falls', each on its own tiles (none in view: no group). The camera under
    // water: the water seen from under its surface in place of the water seen from over it.
    const unsigned transmit = static_cast<unsigned>(RtShader::Transmit), under = static_cast<unsigned>(RtShader::TransmitUnder),
                   glass = static_cast<unsigned>(RtShader::TransmitGlass), fall = static_cast<unsigned>(RtShader::TransmitFall);
    ok &= expect(log.shader_passes[transmit] == 1u && log.shader_passes[under] == 0u && log.shader_passes[glass] == 1u && log.shader_passes[fall] == 1u,
                 "the camera above water: T by transmit, transmit_glass and transmit_fall");
    for (const RtShader part : {RtShader::Clear, RtShader::ClearGlass, RtShader::ClearFall}) {
        ok &= expect(log.shader_passes[static_cast<unsigned>(part)] == 1u, "the layer's colour by clear, clear_glass and clear_fall");
    }
    ++world.frame_index;
    RtFrameInput in_water = world.input();
    in_water.clear = true;
    in_water.under_water = true;
    const RtFrameReport under_frame = walk.frame(in_water);
    ok &= expect(under_frame.refused == 0u && under_frame.clear_texture != nullptr && log.shader_passes[transmit] == 1u && log.shader_passes[under] == 1u &&
                     log.shader_passes[glass] == 2u && log.shader_passes[fall] == 2u,
                 "the camera under water: transmit_under in transmit's place");

    // What the frame lacks: it says why and records no pass of the graph.
    ++world.frame_index;
    RtFrameInput no_rows = world.input();
    no_rows.mesh[rt::kPassMeshArenas] = {};
    const RtFrameReport rowless = walk.frame(no_rows);
    ok &= expect(rowless.recorded == 0u && rowless.why != nullptr && !rowless.factor, "no rows: no pass, and a reason");
    ++world.frame_index;
    RtFrameInput no_depth = world.input();
    no_depth.depth.texture = nullptr;
    ok &= expect(walk.frame(no_depth).recorded == 0u, "no depth: no pass");
    ++world.frame_index;
    RtFrameInput none = world.input();
    none.instances = {};
    const RtFrameReport empty = walk.frame(none);
    ok &= expect(empty.recorded == 0u && !empty.scene && empty.why != nullptr, "no instance: no pass, and a reason");

    walk.stop();
    ok &= expect(!walk.started(), "stopping lets everything go");
    return ok;
}

// Ray tracing turned on in play (rt_warming.h): the images and structures are made over the frames before, no pass recorded, and the
// first traced frame finds them all; the same frame without the warming makes them itself.
bool the_first_traced_frame_finds_its_things_made() {
    bool ok = true;
    const rt::fake::Log& log = rt::fake::log();
    const auto first_frame = [&](bool warmed) {
        rt::fake::ScopedRtOn on;
        rt::fake::reset_log();
        World world;
        RtWalk walk;
        rt::set_rt_warming(warmed);
        ok &= expect(walk.start(nullptr, nullptr), "warming: the walk starts");
        for (std::uint64_t key = 1u; key <= 40u; ++key) {
            walk.want(key, triangle_mesh(0x10000u * key));
        }
        unsigned frames = 0u;
        if (warmed) {
            walk.begin_warming();
            rt::fake::log().heap_wait = 5u;  // a thread makes the shared heap meanwhile
            rt::fake::log().sizes_wait = 9u;  // and another has the driver's first answer about sizes
            std::uint32_t images = 0u, builds = 0u;
            bool finished = false;
            while (!finished && frames < 2000u) {
                ++world.frame_index;
                const RtFrameInput in = world.input();
                RtWarmInput warm;
                warm.commands = in.commands;
                warm.descriptors = in.descriptors;
                warm.frame_slot = in.frame_slot;
                warm.frame_index = in.frame_index;
                warm.width = in.width;
                warm.height = in.height;
                warm.parts = in.parts;
                warm.budget_triangles = 32000u;
                warm.share_ms = 0.0;  // no time to spare: one thing a step
                warm.lamps = in.emitters != nullptr && !in.emitters->emitters().empty();
                warm.air = in.air > 0.0f;
                warm.clear = in.clear;
                warm.allocate = in.allocate;
                finished = walk.warm(warm);
                ok &= expect(log.heap_wait == 0u || (log.heaps == 0u && log.images == 0u), "warming: nothing waits for the heap, and no image is placed before it");
                ok &= expect(log.images <= images + 1u && log.builds <= builds + 1u, "warming: a frame with no time makes one thing a step");
                images = log.images;
                builds = log.builds;
                ++frames;
            }
            ok &= expect(finished && frames > 40u && log.passes == 0u && log.faults == 0u, "warming: over many frames, no pass recorded");
            ok &= expect(log.sizes_wait == 0u && log.sizes_held == 0u, "warming: no structure is asked for before the driver answers at once");
            ok &= expect(log.heap_wait == 0u && log.heaps == 1u, "warming: one shared heap, taken once it is made");
            ok &= expect(walk.warming().restarts() == 0u && !walk.warming().gave_up(), "warming: once, to its end");
            rt::set_rt_warming(false);
        }
        const std::uint32_t images = log.images, builds = log.builds;
        ++world.frame_index;
        const RtFrameReport first = walk.frame(world.input());
        ok &= expect(first.scene && first.factor && first.refused == 0u && log.faults == 0u, "the first traced frame is whole");
        return std::pair<std::uint32_t, std::uint32_t>{log.images - images, log.builds - builds};
    };
    const auto cold = first_frame(false), warm = first_frame(true);
    ok &= expect(cold.first > 20u && cold.second == 40u, "without the warming it makes every image and structure itself");
    ok &= expect(warm.first <= 1u && warm.second == 0u, "with it, the noise at most");
    if (!ok) {
        std::cerr << "  cold " << cold.first << " images " << cold.second << " builds, warm " << warm.first << ' ' << warm.second << '\n';
    }
    return ok;
}

// The stage's water traced (RtWalk refit_water, find_water_items, place_water): the golden fluid pak's bowl, its rings
// refitted from the streams its async work wrote (rt::Geometry::move_refitted, once built only refitted), placed at their
// snapped translations (rt::kPlaceFromViewAt), and the ring channel's sweep by its index list, each under the item of
// its body's code-drawn sea, whose own copy no ray then meets; a frame with no draw of them places no ring.
const unsigned char kWalkGoldenPak[] = {
#include "render/water/water_pak_golden.inc"
};
// A frame's items with water are told (kRtHasWater), so no gathered ray walks the scene's glass for water that is not there. Planted: glass
// taken for it.
bool water_is_told_by_the_items() {
    std::vector<std::uint32_t> items(3u * kRtItemWords, 0u);
    items[kRtItemWords + kRtItemClassWord] = kRtItemClassGlass | 0x00AB0000u;
    bool ok = expect(!rt_items_hold(items, kRtItemClassWater) && rt_items_hold(items, kRtItemClassGlass), "glass is no water");
    items[2u * kRtItemWords + kRtItemClassWord] = kRtItemClassWater | 0x12340000u;
    ok &= expect(rt_items_hold(items, kRtItemClassWater) && !rt_items_hold({}, kRtItemClassWater), "an item of water is, whatever its other bytes");
    // An item no raster draws (a bubble's sphere) is told too: the clear layer's visibility then sends the eye's ray.
    ok &= expect(!rt_items_ray_found(items), "no item of these is found by the ray");
    items[kRtItemWords + 1u] = kRtItemRinged;
    ok &= expect(rt_items_ray_found(items) && !rt_items_ray_found({}), "a marked item is");
    // A bubble is a marked item of the glass class (kRtHasBubbles): the marked item above is glass. Planted: glass the raster draws,
    // marked water.
    ok &= expect(rt_items_hold_bubbles(items) && !rt_items_hold_bubbles({}), "a marked item of glass is a bubble");
    items[kRtItemWords + 1u] = 0u;
    ok &= expect(!rt_items_hold_bubbles(items), "glass the raster draws is none");
    items[kRtItemWords + 15u] = 33u << 12u;
    items[kRtItemWords + kRtItemClassWord] = kRtItemClassGlass | 8u << 16u;
    ok &= expect(!rt_items_hold_bubbles(items), "nor a fall of water's index");
    items[kRtItemWords + kRtItemClassWord] = kRtItemClassGlass | 3u << 16u;
    ok &= expect(rt_items_hold_bubbles(items), "a soap film of water's index is");
    items[kRtItemWords + 15u] = 1u << 12u;
    ok &= expect(rt_items_hold_bubbles(items), "a body of air is");
    items[kRtItemWords + 15u] = 0u;
    items[2u * kRtItemWords + 1u] = kRtItemRinged;
    ok &= expect(!rt_items_hold_bubbles(items), "nor is marked water");
    return ok;
}

// The box all of a frame's water lies in (RtWaterBox): every ball's, in the tracer's world; of none, a point no ray comes by; one of no known
// bound makes it everything, whatever is known of the others, before it or after.
bool the_waters_box_holds_all_of_it() {
    const float origin[3] = {1000.0f, 0.0f, -500.0f};
    float low[4], high[4];
    RtWaterBox box;
    box.write(low, high);
    bool ok = expect(low[0] == RtWaterBox::kAll && high[0] == RtWaterBox::kAll && low[2] == high[2], "no water: a point far off");
    box.take({1100.0f, 50.0f, -500.0f, 30.0f}, origin);
    box.take({900.0f, -50.0f, -400.0f, 10.0f}, origin);
    box.write(low, high);
    ok &= expect(low[0] <= -110.0f && low[0] > -115.0f && high[0] >= 130.0f && high[0] < 135.0f, "two pools, across, off the anchor");
    ok &= expect(low[1] <= -60.0f && high[1] >= 80.0f && low[2] <= -30.0f && high[2] >= 110.0f && high[2] < 115.0f, "and up and along");
    RtWaterBox unknown = box;
    unknown.take({0.0f, 0.0f, 0.0f, -1.0f}, origin);
    unknown.take({0.0f, 0.0f, 0.0f, 5.0f}, origin);
    unknown.write(low, high);
    ok &= expect(low[0] == -RtWaterBox::kAll && high[1] == RtWaterBox::kAll && low[2] == -RtWaterBox::kAll, "one that is not known: everything");
    RtWaterBox broken = box;
    broken.take({std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 5.0f}, origin);
    broken.write(low, high);
    ok &= expect(low[0] == -RtWaterBox::kAll && high[0] == RtWaterBox::kAll, "nor one whose place is no number");
    return ok;
}

// How an instance stands in the scene (rt_placed_as): water is asked for by its own bit beside the blended one, a blended draw is a candidate
// to the rays that ask unless the eye's ray is to find it, and of the solid ones a lamp's own body alone is, so any other ends a shadow ray
// without a word of shader. Planted: a table in which every solid glows for the lamp, and one short of the item.
bool an_instance_is_asked_only_where_it_must_be() {
    std::vector<std::uint32_t> items(5u * kRtItemWords, 0u);
    items[1u * kRtItemWords + kRtItemClassWord] = kRtItemClassWater | 0x00560000u;
    items[2u * kRtItemWords + kRtItemClassWord] = kRtItemClassGlass;
    items[3u * kRtItemWords + kRtItemGlowWord] = kRtItemGlowBody | 7u;
    items[4u * kRtItemWords + kRtItemGlowWord] = ~kRtItemGlowBody;
    constexpr std::uint32_t wall = rt::kMaskOpaque | rt::kMaskSolid, leaves = wall | rt::kMaskCutout;
    const auto as = [&items](std::uint32_t id, std::uint32_t mask) { return rt_placed_as(items, id, mask); };
    bool ok = expect(as(1u, rt::kMaskBlended).mask == (rt::kMaskBlended | rt::kMaskWater) && as(1u, rt::kMaskBlended).candidate, "water is met as water and as blended");
    ok &= expect(as(2u, rt::kMaskBlended).mask == rt::kMaskBlended && as(2u, rt::kMaskBlended).candidate, "glass is no water, and lets through what the ray's shader says");
    items[1u * kRtItemWords + 1u] = kRtItemRinged;
    ok &= expect(as(1u, rt::kMaskBlended).mask == (rt::kMaskBlended | rt::kMaskWater) && !as(1u, rt::kMaskBlended).candidate, "water the eye's ray finds is met by it");
    for (const std::uint32_t mask : {wall, leaves}) {
        ok &= expect(as(0u, mask).mask == mask && !as(0u, mask).candidate && !as(4u, mask).candidate && !as(1u, mask).candidate, "a solid ends a shadow ray by itself");
        ok &= expect(as(3u, mask).mask == mask && as(3u, mask).candidate, "a lamp's own body is asked for by the lamp's own ray");
    }
    ok &= expect(as(9u, wall).mask == wall && !as(9u, wall).candidate && as(9u, rt::kMaskBlended).candidate, "an item past the table is as drawn");
    ok &= expect(!rt_items_hold_shells({}) && rt_items_hold_shells(items), "glass is a shell of a mirror's look");
    items[2u * kRtItemWords + kRtItemClassWord] = 1u;
    ok &= expect(!rt_items_hold_shells(items), "water and solids are none");
    items[4u * kRtItemWords + 1u] = 1u << 27u;
    ok &= expect(rt_items_hold_shells(items), "a cone of light is");
    items[4u * kRtItemWords + 1u] = 0u;
    items[4u * kRtItemWords + kRtItemClassWord] = 8u;
    ok &= expect(rt_items_hold_shells(items), "a ghost is");
    // What a sun ray passes through and leaves with less light (rt_items_tint). Planted: what adds light alone; solids alone.
    ok &= expect(rt_items_tint(items), "a ghost takes some of the sun's light");
    items[4u * kRtItemWords + 1u] = 1u << 27u;
    ok &= expect(rt_items_tint(items), "water does too");
    items[1u * kRtItemWords + kRtItemClassWord] = 1u;
    ok &= expect(!rt_items_tint(items) && !rt_items_tint({}), "a cone of light and solids take none");
    for (const std::uint32_t klass : {kRtItemClassGlass, kRtItemClassFall}) {
        items[1u * kRtItemWords + kRtItemClassWord] = klass;
        ok &= expect(rt_items_tint(items), "glass and a fall do");
    }
    return ok;
}

// Water has no holes: a water draw whose program leaves pixels out by their alpha is found by the eye's ray, whole, and no ray asks that test;
// a fall's torn edge, a froth's and a grating keep theirs. The Star Festival's moat keeps the game's test, 'at most 160 or else at least 40'.
bool water_has_no_holes() {
    constexpr std::uint32_t kTested = 128u, kFoam = 10u;
    const auto moat = [](unsigned alpha) { return (alpha <= 160u) != (alpha >= 40u); };
    unsigned holes = 0u;
    for (unsigned a = 0u; a < 256u; ++a) {
        holes += moat(a) ? 0u : 1u;
    }
    bool ok = expect(holes == 121u, "the moat's own test leaves out every alpha from 40 to 160");
    ok &= expect(rt_holed_flags(kRtItemClassWater, false, true, 0u) == kRtItemRinged && rt_holed_flags(kRtItemClassWater, false, true, kTested) == kRtItemRinged,
                 "a body of water drawn with holes is found whole by the eye's ray, and no ray asks its test");
    ok &= expect(rt_holed_flags(kRtItemClassWater, false, false, 0u) == 0u, "water drawn whole is named by the raster");
    ok &= expect(rt_holed_flags(kRtItemClassWater, true, true, kTested) == kTested && rt_holed_flags(kFoam, false, true, kTested) == kTested &&
                     rt_holed_flags(kRtItemClassGlass, false, true, kTested) == kTested && rt_holed_flags(0u, false, true, kTested) == kTested,
                 "a froth, a fall's torn edge, a pane and a grating keep their test");
    std::vector<std::uint32_t> items(kRtItemWords, 0u);
    items[kRtItemClassWord] = kRtItemClassWater;
    items[1] = kTested;  // planted: the test taken over, as it was
    ok &= expect(!rt_items_ray_found(items), "planted: water left to its draw's test is not looked for");
    items[1] = rt_holed_flags(kRtItemClassWater, false, true, kTested);
    ok &= expect(rt_items_ray_found(items) && !rt_items_hold_bubbles(items), "and with its flags it is, as water");
    return ok;
}

// The build of its shader each node takes (rt_node_shader): the waves' normals in the clear layer's surfaces, or the opaque's where no clear
// layer takes the water; the lens where a black hole is in view; every other node its own.
bool each_layer_takes_its_own_build() {
    bool ok = true;
    unsigned surfaces = 0u, applies = 0u;
    for (const RtNode& node : kRtNodes) {
        for (const bool lens : {false, true}) {
            for (const bool clear_on : {false, true}) {
                const RtShader taken = rt_node_shader(node, lens, clear_on, false);
                if (node.shader == RtShader::Surface) {
                    ok &= expect((taken == RtShader::SurfaceClear) == (node.clear || !clear_on), "a layer that may hold water takes the waves' build");
                    ++surfaces;
                } else if (node.shader == RtShader::Apply) {
                    ok &= expect((taken == RtShader::ApplyLens) == lens, "a frame with a black hole takes the lens");
                    ++applies;
                } else {
                    ok &= expect(taken == node.shader, "every other node its own shader");
                }
            }
        }
    }
    return ok & expect(surfaces == 8u && applies == 12u, "two surface nodes and three composites (apply, apply-raw, apply-reference)");
}

bool the_water_rings_are_traced_under_their_draw() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    rt::set_rt_pak_reader([](std::string_view, std::vector<std::byte>& out) {
        out.assign(reinterpret_cast<const std::byte*>(kWalkGoldenPak), reinterpret_cast<const std::byte*>(kWalkGoldenPak) + sizeof kWalkGoldenPak);
        return true;
    });
    rt::note_rt_fluid_stage("GoldenBowl");
    rt::rt_fluid_preload_settle();  // the worker's read done: the first frame takes the pak
    World world;
    RtInstanceIn sea = instance(3u, 7u);
    sea.water_body = static_cast<std::uint8_t>(1u + static_cast<unsigned>(water::FluidBodyKind::Bowl));
    sea.mask = rt::kMaskBlended;
    world.instances.push_back(sea);
    RtInstanceIn channel = instance(4u, 8u);  // the golden pak's ring channel (OceanRing's code-drawn sea)
    channel.water_body = static_cast<std::uint8_t>(1u + static_cast<unsigned>(water::FluidBodyKind::Ring));
    channel.mask = rt::kMaskBlended;
    world.instances.push_back(channel);
    // The stage's model carries a flat sheet at the bowl's level (Beach Bowl's CxSeaMat), and a pool no body of the stage's is.
    RtInstanceIn sheet = instance(3u, 5u), pool = instance(4u, 6u);
    sheet.water_body = pool.water_body = kRtWaterBodyModel;
    sheet.mask = pool.mask = rt::kMaskBlended;
    sheet.water_at = {0.0f, 0.0f, 0.0f, 130.0f};  // the golden bowl: at the world's origin, 125 across half of it
    pool.water_at = {0.0f, 90000.0f, 0.0f, 300.0f};
    world.instances.push_back(sheet);
    world.instances.push_back(pool);
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    rt::fake::log().async_queue = true;
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    walk.want(3u, triangle_mesh(0x30000u));
    walk.want(4u, triangle_mesh(0x40000u));
    // The frame's item table (a word 0 that names each item) and what the walk uploads of it: the water draws the rings
    // take are marked kRtItemRinged on its copy (the clear layer's visibility names the rings, never them).
    std::vector<std::uint32_t> table(10u * kRtItemWords, 0u);
    for (std::uint32_t id = 0u; id < 10u; ++id) {
        table[std::size_t{id} * kRtItemWords] = 0xA5000000u | id;
        table[std::size_t{id} * kRtItemWords + 1u] = 4u | (id + 1u) << 8u;  // a surface, light set id + 1
    }
    std::vector<std::pair<const std::uint32_t*, std::size_t>> uploads;
    const auto table_word = [&](std::uint32_t id, std::size_t word) -> std::uint32_t {
        for (const auto& [words, bytes] : uploads) {
            if (bytes >= table.size() * 4u && words[0] == table[0] && words[std::size_t{9u} * kRtItemWords] == table[std::size_t{9u} * kRtItemWords]) {
                return words[std::size_t{id} * kRtItemWords + word];
            }
        }
        return 0xFFFFFFFFu;
    };
    const auto uploaded_flags = [&](std::uint32_t id) { return table_word(id, 1u); };
    float anchor[3] = {0.0f, 0.0f, 0.0f};  // the tracer's world off the stage's (RtFrameInput::wave_origin)
    water::Vec3 eye{100.0f, 400.0f, 1500.0f};
    std::array<float, 4> eye_sea{};  // RtFrameInput::eye_sea of the next frames
    bool pool_alone = false;         // of the water the pool alone is drawn, which no ring stands for
    const auto water_frame = [&](bool drawn, bool paths = false, std::uint64_t budget = 0u, bool water = true) {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.paths = paths;
        in.budget_triangles = budget;
        in.items = table;
        uploads.clear();
        const RtAllocate inner = in.allocate;
        in.allocate = [&uploads, inner](std::size_t bytes, std::size_t alignment) {
            const RtUpload up = inner(bytes, alignment);
            uploads.emplace_back(static_cast<const std::uint32_t*>(up.cpu), up.cpu != nullptr ? bytes : 0u);
            return up;
        };
        std::vector<RtInstanceIn> instances = world.instances;
        if (!drawn) {
            instances.resize(2u);  // neither sea drawn
            if (pool_alone) {
                instances.push_back(pool);
            }
        }
        in.instances = instances;
        in.water = water;
        std::copy(eye_sea.begin(), eye_sea.end(), in.eye_sea);
        in.under_water = eye_sea[3] < 0.0f;
        in.clear = in.clear || eye_sea[1] != 0.0f;  // (the water's T is the clear layer's)
        // A camera turned a quarter about y and moved: the rows' places and normals go through it.
        float view[3][4] = {{0.0f, 0.0f, 1.0f, 10.0f}, {0.0f, 1.0f, 0.0f, -20.0f}, {-1.0f, 0.0f, 0.0f, 30.0f}};
        for (auto& row : view) {
            row[3] += row[0] * anchor[0] + row[1] * anchor[1] + row[2] * anchor[2];  // the same eye, from the tracer's world
        }
        std::memcpy(in.eye_from_world, view, sizeof(view));
        std::memcpy(in.wave_origin, anchor, sizeof(anchor));
        rt::RtWaterView& v = in.water_view;
        const float f = 1.0f / std::tan(0.5f), a = 16.0f / 9.0f, z_near = 10.0f, z_far = 60000.0f;
        const std::array<float, 16> p{f / a, 0, 0, 0, 0, f, 0, 0, 0, 0, z_far / (z_near - z_far), z_near * z_far / (z_near - z_far), 0, 0, -1, 0};
        for (int r = 0; r < 4; ++r) {
            v.world_to_clip[r * 4 + 0] = p[r * 4 + 0];
            v.world_to_clip[r * 4 + 1] = p[r * 4 + 1];
            v.world_to_clip[r * 4 + 2] = p[r * 4 + 2];
            v.world_to_clip[r * 4 + 3] = p[r * 4 + 3] - p[r * 4 + 0] * eye.x - p[r * 4 + 1] * eye.y - p[r * 4 + 2] * eye.z;
        }
        v.eye = eye;
        v.focus = {eye.x, 0.0f, eye.z - 300.0f};
        v.time = 2.0 + static_cast<double>(world.frame_index) / 60.0;
        v.game_step = true;
        v.game_step_index = world.frame_index;
        v.frame = world.frame_index;
        v.fence_value = 900u + world.frame_index;
        return walk.frame(in);
    };
    RtFrameReport last{};
    // The stage's first frames, one first build a frame (the smallest budget: rt::Geometry builds one a frame at least): a
    // body's draws leave the rays only with all its rings in the scene, and its rings enter only all together, so no frame
    // has its sea out of the scene or half of it. Planted (as it stood to 12-20): the draws hidden as soon as the body is
    // seen, beside rings still to come.
    // The draws' own structures first (no water yet: the stage's waves start later than its models), so the draws stand built
    // while the rings' first builds come one a frame.
    for (unsigned f = 0; f < 4u; ++f) {
        last = water_frame(true, false, 0u, false);
    }
    unsigned early = 0u, waited = 0u, wrong = 0u, stood_wrong = 0u;
    for (; early < 40u; ++early) {
        last = water_frame(true, false, 1u);
        // Two bodies (the bowl, the channel) may come in apart, each whole: draws hidden only beside rings in the scene, and all
        // three only with every ring there (a body's rings may stand before its draws' own structures are built: none hidden).
        const bool none = last.water_placed == 0u && last.water_hidden == 0u;
        const bool whole = last.water_rings != 0u && last.water_placed == last.water_rings && last.water_hidden == 3u;
        const bool held = (last.water_hidden == 0u || last.water_placed != 0u) && (last.water_hidden < 3u || whole);
        wrong += held ? 0u : 1u;
        if (!held) {
            std::printf("  first frames %u: water rings %u, placed %u, draws hidden %u\n", early, last.water_rings, last.water_placed,
                        last.water_hidden);
        }
        waited += none && last.water_rings != 0u ? 1u : 0u;
        // What the next walk's start may leave of the game's water: nothing while a ring is still to come, and only in the frame after.
        const bool stood = walk.water_stood(world.frame_index + 1u);
        stood_wrong += (stood && !whole) || (whole && !stood) || walk.water_stood(world.frame_index) || walk.water_stood(world.frame_index + 2u) ? 1u : 0u;
        if (whole) {
            break;
        }
    }
    ok &= expect(wrong == 0u && stood_wrong == 0u, "the first frames: a body's draws stand until all its rings are there, and its rings come in together");
    ok &= expect(waited != 0u && early < 40u, "the rings' first builds took frames, and then they all stood in for the draws");
    for (unsigned f = 0; f < 6u; ++f) {
        last = water_frame(true);
    }
    ok &= expect(last.refused == 0u && last.water_rings != 0u, "the bowl's rings are refitted from this frame's streams");
    ok &= expect(last.water_placed == last.water_rings, "each in the scene under its body's water item once built");
    ok &= expect(last.water_hidden == 3u, "the bowl's and the channel's code-drawn seas and the model's sheet at the bowl's level are met by no ray: the rings stand in for them");
    {
        // The card's second queue: one submission a frame and one wait for it, before the scene structure (the stand-in
        // counts a scene built ahead of the wait as a fault).
        const std::uint32_t submits = rt::fake::log().async_submits, waits = rt::fake::log().async_waits;
        last = water_frame(true);
        ok &= expect(rt::fake::log().async_submits == submits + 1u && rt::fake::log().async_waits == waits + 1u && rt::fake::log().faults == 0u,
                     "the water's async work is submitted once a frame and waited for once, before the scene is built");
    }
    {
        const RtFrameReport traced = last, reference = water_frame(true, true);
        ok &= expect(reference.water_placed == traced.water_placed && reference.water_rings == traced.water_rings &&
                         reference.water_hidden == traced.water_hidden,
                     "the path-traced reference meets the same water, its rings under the same items");
        last = water_frame(true);
        ok &= expect(rt_water_moves(false, false, 3.0f, 3.0f), "played, the water moves with the display");
        ok &= expect(!rt_water_moves(false, true, 3.0f, 3.0f) && !rt_water_moves(true, false, 3.0f, 3.0f) && rt_water_moves(false, true, 3.1f, 3.0f),
                     "under a reference, as in fixed steps, it stands while the stage's time does");
    }
    // The frame's box of all water (g_water_low, g_water_high) holds the bowl, 125 about the world's origin, though its flat draws are met by no ray.
    {
        bool holds = false;
        for (const auto& [words, bytes] : uploads) {
            if (words != nullptr && bytes >= sizeof(RtFrameConstants) && bytes < sizeof(RtFrameConstants) + 256u) {
                RtFrameConstants fc{};
                std::memcpy(&fc, words, sizeof(fc));
                holds = holds || (fc.water_low[0] < -125.0f && fc.water_high[0] > 125.0f && fc.water_low[1] < 0.0f && fc.water_high[1] > 0.0f &&
                                  fc.water_high[0] < RtWaterBox::kAll);
            }
        }
        ok &= expect(holds, "the box of the frame's water holds its rings");
    }
    // The camera in the sea's face: a frame of halves (rt_eye_halves) has the way out of the water in its constants and runs both builds of the
    // water's T, each for its own side's pixels; well over the sea or under it, one build and no way.
    {
        bool sheet_frame = false;  // rt_frame.hlsli rt_eye_sheet of the last one
        const auto at_height = [&](float over, bool drawn = true) {
            uploads.clear();
            sheet_frame = false;
            eye_sea = {0.0f, 1.0f, 0.0f, over};
            const unsigned t0 = rt::fake::log().shader_passes[static_cast<unsigned>(RtShader::Transmit)],
                           u0 = rt::fake::log().shader_passes[static_cast<unsigned>(RtShader::TransmitUnder)];
            last = water_frame(drawn);
            unsigned ways = 0u;
            for (const auto& [words, bytes] : uploads) {
                if (words != nullptr && bytes >= sizeof(RtFrameConstants) && bytes < sizeof(RtFrameConstants) + 256u) {
                    RtFrameConstants fc{};
                    std::memcpy(&fc, words, sizeof(fc));
                    ways += fc.eye_sea[1] == 1.0f && fc.eye_sea[3] == over ? 1u : 0u;
                    sheet_frame = sheet_frame || fc.water_low[3] != 0.0f;
                }
            }
            return std::array<unsigned, 3>{ways != 0u ? 1u : 0u, rt::fake::log().shader_passes[static_cast<unsigned>(RtShader::Transmit)] - t0,
                                           rt::fake::log().shader_passes[static_cast<unsigned>(RtShader::TransmitUnder)] - u0};
        };
        ok &= expect(at_height(2.0f) == std::array<unsigned, 3>{1u, 1u, 1u} && at_height(-2.0f) == std::array<unsigned, 3>{1u, 1u, 1u},
                     "in the sea's face: the picture is of two halves, over the water and under it");
        ok &= expect(!sheet_frame, "and its waves' rings are what the looks go by, no drawn sheet");
        ok &= expect(at_height(300.0f) == std::array<unsigned, 3>{0u, 1u, 0u} && at_height(-300.0f) == std::array<unsigned, 3>{0u, 0u, 1u},
                     "well off the face the whole picture is of the eye's own side");
        // Deep Dark's pools are one sheet of the stage's model, no body's: by it too, and with no water drawn by the eye not at all.
        std::uint32_t& klass = table[6u * kRtItemWords + kRtItemClassWord];
        const std::uint32_t was = klass;
        ok &= expect(at_height(2.0f, false)[0] == 0u, "no water drawn: no halves");
        klass = was | kRtItemClassWater;
        pool_alone = true;
        const auto over = at_height(2.0f, false), under = at_height(-2.0f, false);
        ok &= expect(sheet_frame && last.water_placed == 0u && over == std::array<unsigned, 3>{1u, 1u, 1u} && under == over,
                     "in the face of a pool the stage's model draws the picture is of two halves too");
        ok &= expect(at_height(300.0f, false) == std::array<unsigned, 3>{0u, 1u, 0u} && !sheet_frame, "well over it, of one");
        pool_alone = false;
        klass = was;
        eye_sea = {};
        last = water_frame(true);
    }
    // As placed: each sea's own copy with no mask (no ray meets it), each ring under its id with the sea's mask.
    std::uint32_t flat_unmasked = 0u, flat_masked = 0u, rings_masked = 0u, rings_unmasked = 0u;
    for (const rt::PlacedInstance& placed : walk.scene().placed()) {
        const std::uint32_t id = placed.id_mask & (rt::kItemsMost - 1u), mask = placed.id_mask >> 24u;
        if (id == sheet.id) {
            ok &= expect(mask == 0u && placed.from != rt::kPlaceFromViewAt, "the sheet in the bowl's own surface is met by no ray, and the rings take the sea's item, not its");
        }
        if (id == pool.id) {
            ok &= expect(mask == rt::kMaskBlended, "a pool no body of the stage's covers stays as drawn");
            ok &= expect((placed.flags >> 24u & rt::kInstanceNotOpaque) != 0u, "and the eye's ray for the rings passes it (rt_water_vis.hlsli)");
        }
        if (id != sea.id && id != channel.id) {
            continue;
        }
        if (placed.from == rt::kPlaceFromViewAt) {
            (mask == rt::kMaskBlended && (placed.flags >> 24u & rt::kInstanceNotOpaque) == 0u ? rings_masked : rings_unmasked) += 1u;
        } else {
            (mask == 0u ? flat_unmasked : flat_masked) += 1u;
        }
    }
    ok &= expect(flat_unmasked == 2u && flat_masked == 0u, "the bowl's and the channel's flat copies are placed with no mask: no ray meets them");
    ok &= expect(rings_masked == last.water_placed && rings_unmasked == 0u, "every ring is placed with its sea's mask, met as the water");
    ok &= expect(rt::fake::log().faults == 0u, "no buffer is both read and written, no structure named before it was built");
    const auto ringed = [&](std::uint32_t id) { return (uploaded_flags(id) & kRtItemRinged) != 0u; };
    ok &= expect(ringed(sea.id) && ringed(channel.id) && !ringed(1u) && !ringed(2u) && !ringed(9u),
                 "the bowl's and the channel's seas are marked ringed on the uploaded table, no other item");
    ok &= expect((uploaded_flags(sea.id) & ~kRtItemRinged) == table[std::size_t{sea.id} * kRtItemWords + 1u] && (table[std::size_t{sea.id} * kRtItemWords + 1u] & kRtItemRinged) == 0u,
                 "the mark leaves the item's other flags and light set, and the frame's own table, as they were");
    // What a hit on a ring reads (rt_common.hlsli rt_hit_triangle): the table names the rings' instances as placed, one
    // after another, and each ring's body's still surface: the bowl's one normal, the channel's rail.
    {
        const std::span<const std::uint32_t> rings = walk.water_table();
        const std::span<const rt::PlacedInstance> placed = walk.scene().placed();
        ok &= expect(rings.size() > 4u && rings[1] == last.water_placed && rings[0] + rings[1] <= placed.size(),
                     "the table counts the placed rings");
        // rt_common.hlsli's layout: a head of four words, four a ring (its rows, their count, its body's words), then the sea's.
        constexpr std::size_t kHead = 4u, kRing = 4u, kSea = sizeof(water::SeaFieldC) / 4u, kBody = sizeof(water::SeaBodyC) / 4u;
        // A channel's normal is as long as its bank is far (water_waves.h ring_normal, read back by ring_bank_of): the golden ring is
        // 1200 from its rail to its bank at every point. A bowl's is unit.
        constexpr float kBank = 1200.0f;
        bool rings_only = rings.size() > 4u, rows_inside = rings.size() > 4u, told = true, bodies = rings.size() > 4u, along = true;
        std::uint32_t flat = 0u, rails = 0u;
        for (std::uint32_t n = 0; rings_only && n < placed.size(); ++n) {
            rings_only = (placed[n].from == rt::kPlaceFromViewAt) == (n - rings[0] < rings[1]);
        }
        for (std::uint32_t n = 0; rows_inside && n < rings[1]; ++n) {
            const std::uint32_t* const ring = &rings[kHead + kRing * n];
            const std::uint32_t at = ring[0] / 4u, rows = ring[1], body = ring[2] / 4u;
            rows_inside = ring[0] % 4u == 0u && at >= kHead + kRing * rings[1] && rows != 0u && at + std::size_t{rows} * 8u <= rings.size();
            bodies = bodies && rings[2] != 0u && rings[2] / 4u + kSea <= rings.size() && ring[2] % 4u == 0u && body >= kHead + kRing * rings[1] &&
                     body + kBody <= rings.size() &&
                     rings[body + 3u] == static_cast<std::uint32_t>(rows == 1u ? water::FluidBodyKind::Bowl : water::FluidBodyKind::Ring);
            (rows == 1u ? flat : rails) += 1u;
            float before = -1.0f;
            for (std::uint32_t r = 0; rows_inside && r < rows; ++r) {
                float n3[3];
                std::memcpy(n3, rings.data() + at + r * 8u + 4u, sizeof(n3));
                const float here = std::bit_cast<float>(rings[at + r * 8u + 3u]);
                along = along && here > before && (r != 0u || here == 0.0f);
                before = here;
                const float far_ = std::sqrt(n3[0] * n3[0] + n3[1] * n3[1] + n3[2] * n3[2]) - 1.0f;
                told &= std::fabs(far_ - (rows == 1u ? 0.0f : kBank * water::kRingBankShare)) < 1e-3f;
            }
        }
        ok &= expect(rings_only, "the instances the table names are the rings, every one and no other");
        ok &= expect(rows_inside, "each ring's rows lie in the table");
        ok &= expect(told, "a bowl's normal is unit, a channel's says how far its bank is");
        ok &= expect(along, "each row says how far along its rail it stands");
        ok &= expect(bodies, "each ring names its own body's words, and the head the sea's, once the waves are made");
        const auto item_ring = [&](std::uint32_t id) { return table_word(id, kRtItemRingWord); };
        const std::uint32_t sea_ring = item_ring(sea.id), channel_ring = item_ring(channel.id);
        ok &= expect(sea_ring != 0u && channel_ring != 0u && sea_ring <= rings[1] && channel_ring <= rings[1] && item_ring(1u) == 0u &&
                         rings[kHead + kRing * (sea_ring - 1u) + 1u] == 1u && rings[kHead + kRing * (channel_ring - 1u) + 1u] > 1u,
                     "each sea's item names a ring of its own body, no other item any");
        ok &= expect(flat != 0u && rails != 0u, "the bowl's rings have one row, the channel's its rail");
        // As sent: the frame's constants name the table's place in the items' buffer; what it names is from its own first byte.
        std::uint32_t table_at = 0u;
        (void)world.arena.last([&](std::span<const std::uint8_t> b) {
            if (b.size() != kRtFrameConstantBytes) {
                return false;
            }
            std::memcpy(&table_at, b.data() + offsetof(RtFrameConstants, sky_faces) + 8u, 4u);
            return table_at != 0u;
        });
        const auto sent = world.arena.last([&](std::span<const std::uint8_t> b) {
            return table_at != 0u && b.size() >= table_at + rings.size() * 4u &&
                   std::memcmp(b.data() + table_at, rings.data(), rings.size() * 4u) == 0;
        });
        ok &= expect(!sent.empty(), "the table is sent after the items, as it was made");
    }
    // Far from the stage's origin the tracer's world stands off the stage's: the rings stand off with it, so the eye sees
    // the sea and its surface where it saw them.
    {
        using Places = std::vector<std::array<float, 4>>;
        const std::vector<std::uint32_t> rows(walk.water_table().begin(), walk.water_table().end());
        const Places at(walk.scene().translations().begin(), walk.scene().translations().end());
        anchor[0] = 15360.0f, anchor[2] = -30720.0f;
        const RtFrameReport off = water_frame(true);
        const std::span<const std::uint32_t> rows_off = walk.water_table();
        const std::span<const std::array<float, 4>> at_off = walk.scene().translations();
        bool moved = off.water_placed != 0u && at_off.size() == at.size() && !at.empty(), same = rows_off.size() == rows.size() && rows.size() > 2u;
        for (std::size_t n = 0; moved && n < at.size(); ++n) {
            for (unsigned c = 0; c < 3u; ++c) {
                moved = moved && std::fabs(at_off[n][c] - (at[n][c] - anchor[c])) < 0.01f;
            }
        }
        for (std::size_t ring = 0; same && ring < rows[1]; ++ring) {
            const std::uint32_t* const named = &rows[4u + 4u * ring];
            for (std::size_t n = named[0] / 4u; same && n < named[0] / 4u + std::size_t{named[1]} * 8u; ++n) {
                same = std::fabs(std::bit_cast<float>(rows_off[n]) - std::bit_cast<float>(rows[n])) < 0.01f;
            }
        }
        ok &= expect(moved, "the tracer's world off the stage's: every ring off by as much");
        ok &= expect(same, "and its body's surface where the eye saw it");
        anchor[0] = anchor[2] = 0.0f;
    }
    // A ring's structure is built once and refitted while its triangles stay the same ones; where the eye goes over the bowl and a ring
    // steps to its next place, its slots handed to other triangles (TracedRing::revision), it is built anew that very frame, and once.
    // Refitted there, the planted fault (builds would not move), its tree stays that of triangles that are gone.
    {
        (void)water_frame(true);
        (void)water_frame(true);
        const std::uint32_t still = rt::fake::log().builds;
        (void)water_frame(true);
        (void)water_frame(true);
        ok &= expect(rt::fake::log().builds == still, "the eye still: no ring is built again");
        std::uint32_t told = 0u, rings = 0u;
        for (const float x : {140.0f, 640.0f, 1640.0f}) {
            eye.x = x;
            // The nets are built beside the frames: until the first is there, and four frames on.
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            for (unsigned after = 0u; after < 4u && std::chrono::steady_clock::now() < until;) {
                const std::uint32_t before = rt::fake::log().builds;
                const RtFrameReport moved = water_frame(true);
                told += moved.water_remade;
                rings = moved.water_rings;
                after += after != 0u || moved.water_remade != 0u ? 1u : 0u;
                ok &= expect(rt::fake::log().builds == before + moved.water_remade, "a ring is built anew in the frame its triangles change, and in no other");
            }
        }
        ok &= expect(told != 0u && told <= 3u * rings && rt::fake::log().faults == 0u, "the rings that stepped were built anew, once a step, and refitted from there");
        eye.x = 100.0f;
    }
    const RtFrameReport undrawn = water_frame(false);
    ok &= expect(walk.water_table().size() == 4u + sizeof(water::SeaFieldC) / 4u && walk.water_table()[1] == 0u && walk.water_table()[2] == 16u,
                 "no ring placed: the sea's words alone, for water no ring takes");
    ok &= expect(undrawn.water_rings != 0u && undrawn.water_placed == 0u && undrawn.water_hidden == 0u,
                 "no draw of the seas this frame: their rings are refitted but placed under no item");
    ok &= expect(uploaded_flags(sea.id) != 0xFFFFFFFFu && !ringed(sea.id) && !ringed(channel.id),
                 "no ring placed: no item is marked, the clear layer names the game's water as drawn");
    walk.stop();
    rt::note_rt_fluid_stage("");
    rt::set_rt_pak_reader({});
    return ok;
}

// The queues' spans (bench::note_queue_spans): while a benchmark times the tracer, each frame slot's finished frame
// tells the tracer's graphics stretch (rt::kTimedTracer, from its builds to its last pass) on the back end's clock; a
// frame with no async submission tells it alone, so the run's async_overlap is measured, never left unknown.
struct SpansSeen {
    std::uint32_t calls = 0u;
    std::size_t last_count = 0u;
    double begin = 0.0, end = 0.0;
    bool compute = true;
};
SpansSeen g_spans_seen;
void see_spans(const char* const* names, const double* begin_ms, const double* end_ms, const bool* compute, std::size_t count) {
    ++g_spans_seen.calls;
    g_spans_seen.last_count = count;
    if (count != 0u && names[0] != nullptr) {
        g_spans_seen.begin = begin_ms[0];
        g_spans_seen.end = end_ms[0];
        g_spans_seen.compute = compute[0];
    }
}
// The tracer's frames the benchmark is told: how many, the worst gap between the passes' sum and the whole, and the
// fewest milliseconds a told pass had.
struct TracerFramesSeen {
    std::uint32_t frames = 0u;
    double worst_gap = 0.0, least_pass = 1e9;
};
TracerFramesSeen g_tracer_frames;
void see_tracer_frame(const char* const*, const double* ms, std::size_t count, double whole) {
    double sum = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        sum += ms[i];
        g_tracer_frames.least_pass = std::min(g_tracer_frames.least_pass, ms[i]);
    }
    ++g_tracer_frames.frames;
    g_tracer_frames.worst_gap = std::max(g_tracer_frames.worst_gap, std::fabs(whole - sum));
}

// Timed passes tile the walk (RtWalk::read_pass_times): what lies between two passes is the next one's, so the benchmark's
// table has no untimed share (gpu_buckets_ms.untimed, the matrix's gate), and the window's means (rt-pass-times) are read
// as well while the benchmark times the tracer. The stand-in's timestamps each take a tick, as a GPU's do: each pass's
// own two marks left one tick a pass in none.
bool the_timed_passes_tile_the_walk() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    g_tracer_frames = {};
    ::galaxy::bench::g_tracer_frame_hook.store(see_tracer_frame);
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    rt::fake::log().tick_ms = 0.001;
    rt::fake::log().mark_tick = true;
    walk.want(1u, triangle_mesh(0x10000u));
    for (unsigned f = 0; f < 2u * kFramesInFlight + 4u; ++f) {
        ++world.frame_index;
        (void)walk.frame(world.input());
    }
    ::galaxy::bench::g_tracer_frame_hook.store(nullptr);
    std::cout << "  tiled: " << g_tracer_frames.frames << " frames told, worst gap " << g_tracer_frames.worst_gap << " ms, least pass "
              << g_tracer_frames.least_pass << " ms\n";
    ok &= expect(g_tracer_frames.frames >= 2u, "the benchmark is told the timed frames");
    ok &= expect(g_tracer_frames.worst_gap < 1e-9, "the told passes add up to the walk: no time in no pass");
    ok &= expect(g_tracer_frames.least_pass > 0.0, "every told pass has time of its own");
    const RtPassTimes& times = walk.pass_times();
    double passes = 0.0;
    for (std::size_t n = 0; n < kRtNodeCount; ++n) {
        passes += times.ms[n];
    }
    ok &= expect(times.walk_frames != 0u && std::fabs(passes - times.walk_ms) < 1e-9,
                 "the window's passes are read too, and add up to its walks");
    walk.stop();
    return ok;
}

bool the_queues_spans_are_told_while_timed() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    g_spans_seen = {};
    ::galaxy::bench::g_tracer_frame_hook.store(see_tracer_frame);
    ::galaxy::bench::g_queue_spans_hook.store(see_spans);
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    rt::fake::log().tick_ms = 0.001;  // after the start, which clears the log
    walk.want(1u, triangle_mesh(0x10000u));
    for (unsigned f = 0; f < 2u * kFramesInFlight + 2u; ++f) {
        ++world.frame_index;
        (void)walk.frame(world.input());
    }
    ok &= expect(walk.queue_spans_told() != 0u && g_spans_seen.calls == walk.queue_spans_told(),
                 "each timed frame slot's finished frame tells the benchmark its queues' spans");
    ok &= expect(g_spans_seen.last_count == 1u && !g_spans_seen.compute && g_spans_seen.end > g_spans_seen.begin,
                 "a frame with no async submission: the tracer's graphics stretch alone, a real span");
    ::galaxy::bench::g_queue_spans_hook.store(nullptr);
    ::galaxy::bench::g_tracer_frame_hook.store(nullptr);
    const std::uint64_t told = walk.queue_spans_told();
    ++world.frame_index;
    (void)walk.frame(world.input());
    ok &= expect(walk.queue_spans_told() == told, "no benchmark timing the tracer: nothing told");
    walk.stop();
    return ok;
}

// The transient heap (rt_image_lives, rt::pack_transient_heap, RtWalk::ensure_images): over every mix of the parts, with
// and without the guides, the images that share memory are no history, no noise, and written before any read in the
// frame; those the renderer reads after the walk live to its end; the packing is sound (validate_packing) and takes
// less than the same images committed. A frame on the stand-in device makes one heap, places those images in it, and
// issues each aliasing barrier before its image's level, so no pass touches memory another image took (alias_faults);
// the benchmark is told the heap and the committed size, and the stop tells it the heap is gone.
bool the_transient_images_share_memory_by_their_lives() {
    bool ok = true;
    rt::fake::ScopedRtOn planned;  // no plan without a tracer that has started: the checks below saw 128 empty ones
    auto started = std::make_unique<RtWalk>();
    ok &= expect(started->start(nullptr, nullptr), "the walk starts");
    unsigned saves = 0u;  // the mixes whose heap is smaller than their images
    for (unsigned mix = 0u; mix < 128u; ++mix) {
        RtPlanInput in = traced();
        in.sun = (mix & 1u) != 0u;
        in.lamps = (mix & 2u) != 0u;
        in.indirect = (mix & 4u) != 0u;
        in.reflect = (mix & 8u) != 0u;
        in.clear = (mix & 16u) != 0u;
        in.volume = (mix & 32u) != 0u;
        in.guides = (mix & 64u) != 0u;
        const RtPlan plan = rt_plan(in);
        const RtSchedule schedule = rt_schedule(plan);
        const std::vector<RtImageLife> lives = rt_image_lives(plan);
        ok &= expect(plan.count > 0u && lives.size() > 8u, "a plan with images to place");
        std::vector<rt::HeapPlacement> transients;
        for (const RtImageLife& life : lives) {
            const RtResInfo& info = rt_res_info(life.res);
            if (life.shared && (info.history || rt_res_kept(life.res))) {
                std::cerr << "  mix " << mix << ": " << info.name << " shares memory but must keep its own\n";
                ok = false;
            }
            if (rt_res_read_after_walk(life.res) && life.last != schedule.levels) {
                std::cerr << "  mix " << mix << ": " << info.name << " is read after the walk but its life ends before\n";
                ok = false;
            }
            // What the renderer reads whole and no pass writes whole holds the frames before off the tiles written: memory of its own. (The layer's picture
            // as traced is read where no filter ran over it, and is written whole then: primary-vis-clear's g_pass.z.)
            if (life.shared && rt_res_read_after_walk(life.res) && life.res != RtRes::Clear) {
                bool whole = false;
                for (std::uint32_t k = 0; k < schedule.count; ++k) {
                    const RtNode& node = kRtNodes[schedule.nodes[k]];
                    whole = whole || (node.grid != RtGrid::ClearTiles && std::find(std::begin(node.writes), std::end(node.writes), life.res) != std::end(node.writes));
                }
                if (!whole) {
                    std::cerr << "  mix " << mix << ": " << info.name << " shares memory, is read whole and written on some tiles alone\n";
                    ok = false;
                }
            }
            // Its first touch in the recorded order is a write.
            bool written = false, read_unwritten = false;
            for (std::uint32_t k = 0; k < schedule.count && !written; ++k) {
                const RtNode& node = kRtNodes[schedule.nodes[k]];
                for (const RtRes res : node.reads) {
                    read_unwritten = read_unwritten || (res != RtRes::None && rt_res_base(res) == life.res);
                }
                for (const RtRes res : node.writes) {
                    written = written || res == life.res;
                }
            }
            if (life.shared && read_unwritten) {
                std::cerr << "  mix " << mix << ": " << info.name << " is read before it is written yet shares memory\n";
                ok = false;
            }
            if (life.shared) {
                const rt::ImageFootprint size = rt::estimated_footprint(info.format, 2560u, 1440u, 1u);
                transients.push_back({static_cast<std::uint32_t>(life.res), life.first, life.last, 0u, size.bytes, size.alignment});
            }
        }
        const rt::TransientHeapPlan packed = rt::pack_transient_heap(transients, {});
        const std::vector<std::string> why = rt::validate_packing(packed);
        for (const std::string& reason : why) {
            std::cerr << "  mix " << mix << ": " << reason << '\n';
        }
        ok &= expect(why.empty(), "the walk's packing is sound for every mix of parts");
        ok &= expect(packed.heap_bytes <= packed.committed_bytes, "and never takes more than the images committed");
        saves += transients.size() >= 2u && packed.heap_bytes < packed.committed_bytes ? 1u : 0u;
    }
    ok &= expect(saves >= 127u, "and less in every mix but another denoiser's guides with no signal at all, whose images are all of one time");
    // The reference's and the path tracer's plans are not scheduled: nothing shares.
    RtPlanInput reference_in = traced();
    reference_in.reference = true;
    ok &= expect(rt_image_lives(rt_plan(reference_in)).empty(), "the reference's images are committed each on its own");
    started.reset();

    // On the stand-in device, every part on.
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    ::galaxy::bench::note_transient_heap(0u, 0u);
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    const rt::fake::Log& log = rt::fake::log();
    walk.want(1u, triangle_mesh(0x10000u));
    ++world.frame_index;
    RtFrameInput in = world.input();
    in.clear = true;
    const RtFrameReport first = walk.frame(in);
    const rt::TransientHeapPlan& plan = walk.transient_heap_plan();
    ok &= expect(first.refused == 0u && first.factor, "the frame records every pass");
    ok &= expect(plan.heap_bytes != 0u && plan.heap_bytes < plan.committed_bytes && log.heaps == 1u,
                 "its transient images take one heap, smaller than they took committed");
    ok &= expect(log.placed_images == plan.placed.size() && log.placed_images >= 2u, "each placed in it");
    ok &= expect(rt::validate_packing(plan).empty(), "at offsets whose images never live at once");
    ok &= expect(log.aliases == plan.barriers.size() && log.alias_faults == 0u && log.faults == 0u,
                 "each aliasing barrier recorded before its image's level: no pass touches memory another image took");
    ok &= expect(::galaxy::bench::g_transient_heap.load() == plan.heap_bytes &&
                     ::galaxy::bench::g_transient_unaliased.load() == plan.committed_bytes,
                 "the benchmark is told the heap and what the same images take committed (note_transient_heap)");
    ++world.frame_index;
    const std::uint32_t aliases = log.aliases;
    const RtFrameReport second = walk.frame(in);
    ok &= expect(second.refused == 0u && log.heaps == 1u && log.aliases == aliases + plan.barriers.size() && log.alias_faults == 0u,
                 "the next frame keeps the heap and issues its barriers again (the frame before's last holder first)");
    // Water out of the view: the heap and the images stay for its return, none of the clear layer's passes runs, and what stays
    // reads its history (the filters' constants say so) as if nothing had gone.
    const std::uint32_t made = log.images;
    const RtFrameReport before_dry = second;
    for (int frame = 0; frame < 4; ++frame) {
        ++world.frame_index;
        RtFrameInput dry = world.input();
        dry.clear = frame % 2 != 0;
        const RtFrameReport report = walk.frame(dry);
        ok &= expect(report.refused == 0u && report.factor && log.heaps == 1u && log.images == made && log.alias_faults == 0u && log.faults == 0u,
                     "water leaving the view and coming back makes no image and no heap");
        ok &= expect((report.clear_texture != nullptr) == dry.clear && (dry.clear ? report.recorded == before_dry.recorded : report.recorded < before_dry.recorded),
                     "without water none of the clear layer's passes runs");
    }
    // A beam that shines and a camera that dives find the light volume's images there: made at the first dive, the whole heap was laid out
    // anew in that frame (one frame of black and a stall).
    for (int frame = 0; frame < 4; ++frame) {
        ++world.frame_index;
        RtFrameInput airy = world.input();
        airy.beams = frame % 2 == 0;
        airy.under_water = frame == 1;
        const RtFrameReport report = walk.frame(airy);
        ok &= expect(report.refused == 0u && log.heaps == 1u && log.images == made && log.alias_faults == 0u && log.faults == 0u,
                     "a beam and a dive make no image and no heap");
    }
    // And a lamp and a glowing line: a line at the edge of the view that came and went made the heap anew every few pictures (Honeyhive, 25 ms each).
    RtEmitterList lamp_alone, lamp_and_line;
    {
        const float eye[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -1000};
        RtGlowLink link{};
        link.half = 50.0f;
        link.way[0] = 1.0f;
        link.radius = 4.0f;
        RtLamp lamp, line;
        lamp.id = 5u;
        lamp.reach = 200.0f;
        std::fill_n(lamp.colour, 3u, 1.0f);
        line.candela = rt_lay_strand(line, {link});
        line.id = 9u;
        std::fill_n(line.colour, 3u, 1.0f);
        for (RtEmitterList* const list : {&lamp_alone, &lamp_and_line}) {
            list->begin();
            ok &= expect(list->add_lamp(lamp, eye) && (list == &lamp_alone || list->add_lamp(line, eye)), "a lamp, and a line beside it");
            list->finish(100.0f / 3.14159265f);
        }
        ok &= expect(lamp_alone.strands() == 0u && lamp_and_line.strands() == 1u, "one list has the line");
    }
    const auto lit_by = [&](int frame) { return frame % 3 == 0 ? &lamp_and_line : frame % 3 == 1 ? &lamp_alone : nullptr; };
    std::uint32_t with_line = 0u;
    for (int frame = 0; frame < 9; ++frame) {
        ++world.frame_index;
        RtFrameInput lit = world.input();
        lit.emitters = lit_by(frame);
        const RtFrameReport report = walk.frame(lit);
        ok &= expect(report.refused == 0u && log.heaps == 2u && log.alias_faults == 0u && log.faults == 0u,
                     "a lamp and a glowing line lay the images out once, not at each coming");
        with_line = frame == 0 ? report.recorded : with_line;
        ok &= expect(frame % 3 == 0 ? report.recorded == with_line : report.recorded < with_line, "without them none of their passes runs");
    }
    // Other parts pack a heap of their own: the old one goes with its images.
    ++world.frame_index;
    RtFrameInput other = world.input();
    other.parts = rt_parts_without(other.parts, 4u);
    const RtFrameReport third = walk.frame(other);
    ok &= expect(third.refused == 0u && log.heaps == 3u && log.alias_faults == 0u, "another mix of parts packs a heap of its own");
    // Over every mix of the parts and the outside denoiser's guides, the water and the air coming and going: no pass touches memory another image took, and each mix
    // packs its heap once for all four.
    std::uint32_t shifted = 0u, empty_levels = 0u;
    for (unsigned mix = 0u; mix < 128u; ++mix) {
        std::uint32_t parts = kRtPartsHigh;
        for (unsigned part = 0u; part < 6u; ++part) {
            parts = (mix >> part & 1u) != 0u ? rt_parts_without(parts, part) : parts;
        }
        std::uint32_t heaps = 0u;
        for (int frame = 0; frame < 6; ++frame) {
            ++world.frame_index;
            RtFrameInput some = world.input();
            some.parts = parts;
            some.guides = (mix & 64u) != 0u;
            some.clear = frame == 0 || (frame & 1) != 0;
            some.beams = frame == 0 || (frame & 2) != 0;
            some.emitters = lit_by(frame);
            (void)walk.frame(some);
            heaps = frame == 0 ? log.heaps : heaps;
            ok &= expect(log.heaps == heaps && log.alias_faults == 0u && log.faults == 0u, "every mix of parts: water, air, lamps and lines come and go over one heap, no memory taken early");
        }
    }
    for (unsigned mix = 0u; mix < 256u; ++mix) {
        RtPlanInput in_mix = traced();
        in_mix.sun = (mix & 1u) != 0u;
        in_mix.lamps = (mix & 2u) != 0u;
        in_mix.lines = in_mix.lamps && (mix & 128u) != 0u;
        in_mix.indirect = (mix & 4u) != 0u;
        in_mix.reflect = (mix & 8u) != 0u;
        in_mix.clear = (mix & 16u) != 0u;
        in_mix.volume = (mix & 32u) != 0u;
        in_mix.guides = (mix & 64u) != 0u;
        RtPlanInput wide = in_mix;
        wide.clear = wide.volume = wide.lamps = wide.lines = true;
        const RtPlan layout = rt_plan(wide), as_run = rt_plan(in_mix);
        const RtSchedule own = rt_schedule(as_run), within = rt_schedule_in(layout, as_run);
        std::array<bool, 64> has{};
        for (std::uint32_t n = 0; n < within.count; ++n) {
            has[within.level[n]] = true;
        }
        const std::vector<RtImageLife> lives = rt_image_lives(layout);
        // The shared images a schedule's passes touch at a level their memory is another's.
        const auto outside = [&lives](const RtSchedule& schedule, const auto& wrong) {
            std::uint32_t found = 0u;
            for (std::uint32_t n = 0; n < schedule.count; ++n) {
                const RtNode& node = kRtNodes[schedule.nodes[n]];
                for (const RtImageLife& life : lives) {
                    const auto names = [&life](RtRes res) { return res != RtRes::None && rt_res_base(res) == life.res; };
                    const bool touched = std::any_of(std::begin(node.reads), std::end(node.reads), names) || std::any_of(std::begin(node.writes), std::end(node.writes), names);
                    found += life.shared && touched && wrong(life, schedule.level[n]) ? 1u : 0u;
                }
            }
            return found;
        };
        const auto not_in_life = [](const RtImageLife& life, std::uint32_t level) { return level < life.first || level > life.last; };
        ok &= expect(own.count == within.count && outside(within, not_in_life) == 0u, "each pass of a frame without water, air, lamps or lines finds its images in their lives of the layout");
        shifted += outside(own, not_in_life);
        empty_levels += outside(within, [&has](const RtImageLife& life, std::uint32_t) { return !has[life.first]; });
    }
    std::cout << "water and air gone: " << shifted << " touches outside an image's life at the frame's own levels, " << empty_levels
              << " of images begun at a level without a pass\n";
    walk.stop();
    ok &= expect(::galaxy::bench::g_transient_heap.load() == 0u && ::galaxy::bench::g_transient_unaliased.load() == 0u,
                 "stopping tells the benchmark the heap is gone");
    return ok;
}

// The eye held: a view the same as the frame before's, its move made as rt_glue.cpp makes it (the view times the inverse
// of the view before, in floats), is held at every distance from the world's origin; a real move or turn, however
// small against the scene, is not.
// The clear layer's checkerboard (rt_clear_checker_phase): WATER, GLASS AND CRYSTALS below Ultra trace half the pixels a frame,
// the phase alternating frame by frame, and Ultra where a half is plenty; never the path-traced reference, nor a frame whose
// before did not run the filter that fills the other half.
bool the_clear_layer_is_checkered_below_ultra() {
    bool ok = true;
    // The pictures' pixels: 1440p, 4K, an ultrawide 1440p and a 4K window short of its title bar.
    constexpr std::uint64_t kQ = 2560u * 1440u, kK = 3840u * 2160u, kWide = 3440u * 1440u, kTall = 3840u * 2130u;
    for (unsigned level = 0u; level <= 4u; ++level) {
        const unsigned levels[kRtPartCount] = {3u, 3u, 3u, 3u, level, 3u};  // the clear layer's level alone decides
        const std::uint32_t parts = rt_parts_of_levels(levels);
        for (std::uint64_t frame = 10u; frame < 14u; ++frame) {
            for (const std::uint64_t pixels : {kQ, kWide, kK, kTall}) {
                const bool half = level != 0u && (level < 4u || pixels == kK || pixels == kTall);
                ok &= expect(rt_clear_checker_phase(parts, pixels, false, true, frame) == (half ? 1u + (frame & 1u) : 0u),
                             "Low to High alternate the checkerboard's phase each frame, Ultra at 4K alone; off traces every pixel");
                ok &= expect(rt_clear_checker_phase(parts, pixels, true, true, frame) == 0u &&
                                 rt_clear_checker_phase(parts, pixels, false, false, frame) == 0u,
                             "the path-traced reference and a frame with no filter before trace every pixel of the clear layer");
            }
        }
    }
    ok &= expect(rt_clear_checker_phase(kRtPartsUltra, kRtHalfIsPlenty - 1u, false, true, 8u) == 0u &&
                     rt_clear_checker_phase(kRtPartsUltra, kRtHalfIsPlenty, false, true, 8u) == 1u,
                 "Ultra's line is twice 1440p's pixels");
    return ok;
}

// What each preset's rays start from: the cache's update paths (rt_sharc_stride), the bounce, the lamps and the reflections, at
// 1440p and native 4K. High is lighter than Ultra by its pixels, for the built-in denoiser.
bool the_presets_trace_from_fewer_pixels() {
    bool ok = true;
    ok &= expect(rt_sharc_stride(kRtPartsUltra) == 6u && rt_sharc_stride(kRtPartsHigh) == 6u && rt_sharc_stride(kRtPartsMedium) == 8u &&
                     rt_sharc_stride(kRtPartsLow) == 10u && rt_sharc_stride(rt_parts_without(kRtPartsHigh, 2u)) == 10u,
                 "the cache: High and Ultra 1 in 36, Medium 1 in 64, with no traced bounce 1 in 100");
    for (const std::uint32_t parts : {kRtPartsLow, kRtPartsMedium, kRtPartsHigh, kRtPartsUltra}) {
        const bool ultra = parts == kRtPartsUltra;
        ok &= expect(rt_half_rays(parts, 2u, false) && rt_half_rays(parts, 3u, false) == !ultra && rt_half_wide_lobes(parts, false) == ultra &&
                         !rt_half_rays(rt_parts_without(parts, 2u), 2u, false) && !rt_half_wide_lobes(rt_parts_without(parts, 3u), false),
                     "half the pixels: the bounce everywhere, the reflections below Ultra, there their wide lobes alone; none of a part that is off");
        ok &= expect(rt_half_rays(parts, 2u, true) == (parts == kRtPartsLow) && rt_half_rays(parts, 3u, true) == (parts == kRtPartsLow) && !rt_half_wide_lobes(parts, true),
                     "another denoiser is given the bounce and the mirrors at every pixel, on Low at half of them");
    }
    ok &= expect(rt_quarter_bounce(kRtPartsMedium, false) && rt_quarter_bounce(kRtPartsHigh, false) && rt_quarter_bounce(kRtPartsLow, false) &&
                     !rt_quarter_bounce(kRtPartsUltra, false) && !rt_quarter_bounce(rt_parts_without(kRtPartsHigh, 2u), false),
                 "the bounce, and Low's sky light, at a pixel in four: Low to High; Ultra's at half of any picture");
    ok &= expect(!rt_quarter_bounce(kRtPartsHigh, true), "another denoiser never takes the bounce at a quarter of the pixels");
    ok &= expect(!rt_half_lamps(kRtPartsLow, true) && !rt_half_lamps(kRtPartsMedium, true) && !rt_half_lamps(kRtPartsHigh, true), "and the lamps at every pixel");
    ok &= expect(rt_half_lamps(kRtPartsLow, false) && rt_half_lamps(kRtPartsMedium, false) && rt_half_lamps(kRtPartsHigh, false) && !rt_half_lamps(kRtPartsUltra, false) &&
                     !rt_half_lamps(rt_parts_without(kRtPartsHigh, 1u), false),
                 "the lamps and the glowing lines at every other pixel from Low to High, at every one of any picture on Ultra");
    return ok;
}

// A pixel the checkerboards leave out holds no light (LightsRaw, IndirectRaw, a under 0). No ray that meets a thing the screen shows reads those
// pictures: it takes the light from one where such a pixel has its neighbours' on its own surface, or says it has none (LightSeen; the bounce's rays the built-in
// denoiser's short memory). Good Egg's capsule was 21 levels too dark, in dots, with the zeros. Planted: the marks not asked.
bool a_left_out_pixel_is_no_light() {
    bool ok = expect(rt_res_info(RtRes::LightSeen).history, "the light on what the screen shows is kept for the next frame's rays");
    for (const RtNode& node : kRtNodes) {
        const auto reads = [&node](RtRes res) { return std::ranges::find(node.reads, res) != std::ranges::end(node.reads); };
        const bool meets = node.shader == RtShader::Indirect || node.shader == RtShader::Reflect || node.shader == RtShader::Transmit;
        ok &= expect(!meets || !(reads(RtRes::LightsRaw) || reads(RtRes::IndirectRaw)), "no ray's hit takes its light from a picture with holes in it");
        ok &= expect(!meets || !(reads(RtRes::DiffuseOut) || reads(RtRes::LightSeen)), "nor waits for this frame's light");
        ok &= expect(!meets || reads(RtRes::LightSeenBefore), "they read the light on what the frame before showed");
    }
    const std::filesystem::path shaders = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path() / "shaders" / "rt";
    const auto text_of = [&shaders](const char* name) {
        std::ifstream file(shaders / name, std::ios::binary);
        std::stringstream text;
        text << file.rdbuf();
        return text.str();
    };
    const std::string shade = text_of("rt_shade.hlsli"), seen = text_of("rt_raw_hold.hlsl");
    const auto marked = [](const std::string& text) { return text.find("return kept != kNoLight;") != std::string::npos; };
    std::string planted = shade;
    ok &= expect(marked(shade) && !marked(planted.replace(planted.find("return kept != kNoLight;"), 24u, "return true;")), "a hit asks the picture whether it has a light there");
    const auto filled = [](const std::string& text) {
        return text.find("own |= same && rt_tile_faces(") != std::string::npos && text.find("if (luma < 0.0f || (those >> uint(n) & 1u) == 0u) {") != std::string::npos &&
               text.find("uint seen = kNoLight;") != std::string::npos && text.find("&& lamps.a > 0.0f && bounce.a > 0.0f) {") != std::string::npos;
    };
    planted = seen;
    ok &= expect(filled(seen) && !filled(planted.replace(planted.find("luma < 0.0f || (those"), 21u, "(those")), "a pixel without a ray takes those of its own surface about it, or has none");
    return ok;
}

// A surface blended only so that the game can fade it (rt_fade_drawn, rt_fade_whole): the walls of the Observatory's dome rooms as the
// disc's files hold them. Their state is the landing ring's, word for word: what tells them apart is that they are opaque in every texel
// and corner, which the cook marks (GpuMesh::fades).
bool a_surface_blended_for_its_fade_alone_is_a_solid() {
    bool ok = true;
    // The walls' own programs, as the disc's files hold them: hashes, two of the three with the written shaders' bit in them.
    for (const std::uint64_t program : {0x98AED290959E64EEull, 0xE11DA355575BDA0Full, 0x3CC1931C6A5382DBull}) {
        ok &= expect(!program_written(program), "a model's program is no written shader, whatever its hash's top bit");
    }
    ok &= expect(program_written(NEBULA_PROGRAM_SITE | std::uint64_t{NEBULA_SHADER_FUR} << 1u) &&
                     program_written(NEBULA_PROGRAM_SITE | std::uint64_t{NEBULA_SHADER_SNOW_SURFACE} << 1u | 1u),
                 "the game's own shaders are, their widened lines too");
    constexpr std::uint32_t kWall = 0x000ADD51u, kC0 = 1u, kKonst1 = 5u, kSecondColour = 9u;  // astrodomewell/Kabe_02_v: register C0's alpha
    ok &= expect(rt_fade_drawn(kWall, kC0), "a wall blended for its fade alone is drawn as a solid may be");
    ok &= expect(!rt_fade_drawn(kWall, 0u), "a layer with the same state that shows what is under it is not");
    ok &= expect(!rt_fade_drawn(kWall & ~(1u << 14u), kC0) && !rt_fade_drawn(kWall & ~(1u << 10u), kC0) &&
                     !rt_fade_drawn(kWall & ~static_cast<std::uint32_t>(NEBULA_STATE_COLOR_WRITE), kC0),
                 "nor one that leaves no depth, tests none or draws no colour");
    ok &= expect(!rt_fade_drawn(0x000A5C51u, kC0) && !rt_fade_drawn(kWall & ~0x3FFu, kC0), "nor one that is added, nor a solid, which is one already");
    // As a solid it keeps its depth, its culling and its colour, and blends no more.
    ok &= expect((rt_solid_state(kWall) & 0x3FFu) == 0u && ((rt_solid_state(kWall) ^ kWall) & 0x000FFC00u) == 0u, "a solid's state is the draw's own without its blend");
    // The draw's block (rt_program_live): word 0 which values it gives, C0's blue and alpha in word 2, constant 1 in 8, the second colour in 12.
    std::uint32_t live[16]{};
    ok &= expect(rt_fade_whole(kC0, nullptr) && rt_fade_whole(kC0, live), "a draw that gives no value of its own is as the file has it: whole");
    const auto c0 = [&live](std::uint32_t alpha) {
        live[0] = 1u;
        live[2] = 255u | alpha << 16u;
        return rt_fade_whole(1u, live);
    };
    ok &= expect(c0(250u) && c0(255u) && c0(230u), "whole while the register that fades it is");
    ok &= expect(!c0(229u) && !c0(128u) && !c0(0u) && !c0(0xFFFFu), "blended as the game draws it from the fade's first step on");
    live[0] = 1u << 4u | 1u << 8u;
    live[8] = 40u << 24u;
    live[12] = 255u << 24u;
    ok &= expect(!rt_fade_whole(kKonst1, live) && rt_fade_whole(kSecondColour, live) && rt_fade_whole(kC0, live), "each value by its own alpha, one the draw does not give by the file's");
    ok &= expect(rt_fade_whole(NEBULA_MATL_FADES_NONE, live), "one that nothing fades is always whole");
    ok &= expect((NEBULA_MATL_FADES_MASK & (NEBULA_MATL_TRANSLUCENT | NEBULA_MATL_NORMAL_SCALE | NEBULA_MATL_ON_BILLBOARD)) == 0 &&
                     NEBULA_MATL_FADES_MASK >> NEBULA_MATL_WRAP_SHIFT == 0,
                 "the mark shares no bit with the material's other flags");
    return ok;
}

// Where a surface that only fades is drawn while tracing (rt_fade_draw, rt_scene_reach). The Observatory's first dome draws its star floor and
// three of its walls after the tracer's point, its kitchen 12 of 20: left there they stood over the traced picture, flat and with no shadow.
bool a_whole_surface_is_drawn_before_the_tracers_point() {
    bool ok = true;
    ok &= expect(rt_fade_draw(true, true, false) == RtFadeDraw::Solid, "whole and drawn before the point it is a solid at its own place");
    ok &= expect(rt_fade_draw(true, false, true) == RtFadeDraw::Early, "whole and drawn after it, it is a solid drawn before it");
    ok &= expect(rt_fade_draw(false, true, false) == RtFadeDraw::Blended && rt_fade_draw(false, false, true) == RtFadeDraw::Blended,
                 "one that fades now stays blended at its own place, before the point or after it");
    ok &= expect(rt_fade_draw(true, false, false) == RtFadeDraw::Blended, "and one that is no part of the scene the tracer shows is the game's");
    // A solid the game draws late for its kind alone (rt_solid_ahead): Matter Splatter's Spring Mushroom in its crystal box.
    constexpr std::uint32_t kSolid = 1u << 10u | 1u << 14u | static_cast<std::uint32_t>(NEBULA_STATE_COLOR_WRITE);
    constexpr std::uint32_t kItem = NEBULA_CATEGORY_INDIRECT_MAP_OBJ_STRONG_LIGHT;
    ok &= expect(rt_solid_ahead(kSolid, kItem, false, true), "a solid drawn late for its kind is drawn before the point");
    ok &= expect(!rt_solid_ahead(kSolid, kItem, true, true) && !rt_solid_ahead(kSolid, kItem, false, false), "one drawn before it, or past the scene, stays");
    ok &= expect(!rt_solid_ahead(kSolid | 1u, kItem, false, true) && !rt_solid_ahead(kSolid & ~(1u << 14u), kItem, false, true),
                 "nor is one that is blended or writes no depth");
    ok &= expect(!rt_solid_ahead(kSolid, NEBULA_CATEGORY_CRYSTAL_BOX, false, true) && !rt_solid_ahead(kSolid, NEBULA_CATEGORY_BLOOM_MODEL, false, true),
                 "nor a crystal's body or a glow");
    // A frame as the game lists it: its solids, the point, its see-through things, the scene's end and what is drawn over the picture.
    std::array<NebulaFramePass, 7> passes{};
    const auto lists = [&passes](std::initializer_list<std::uint32_t> kinds) {
        std::size_t at = 0u;
        for (const std::uint32_t kind : kinds) {
            passes[at] = NebulaFramePass{};
            passes[at++].kind = static_cast<decltype(passes[0].kind)>(kind);
        }
    };
    const std::span<const NebulaFramePass> all(passes);
    lists({NEBULA_PASS_SCENE_BEGIN, NEBULA_PASS_DRAW, NEBULA_PASS_OPAQUE_END, NEBULA_PASS_DRAW, NEBULA_PASS_COPY_FRAME, NEBULA_PASS_SCENE_END, NEBULA_PASS_DRAW});
    ok &= expect(rt_scene_reach(all, 2u) == 5u, "the scene's see-through things reach to its end, past a copy of the frame");
    lists({NEBULA_PASS_SCENE_BEGIN, NEBULA_PASS_DRAW, NEBULA_PASS_OPAQUE_END, NEBULA_PASS_DRAW, NEBULA_PASS_CLEAR, NEBULA_PASS_DRAW, NEBULA_PASS_SCENE_END});
    passes[4].layer = NEBULA_LAYER_SCENE;
    passes[4].clear_channels = NEBULA_CLEAR_DEPTH;
    ok &= expect(rt_scene_reach(all, 2u) == 4u, "what is drawn on a cleared depth lies over the scene, not in it");
    passes[4].layer = NEBULA_LAYER_TARGET;
    ok &= expect(rt_scene_reach(all, 2u) == 6u, "a texture's own depth cleared is nothing to the scene");
    lists({NEBULA_PASS_DRAW, NEBULA_PASS_OPAQUE_END, NEBULA_PASS_DRAW, NEBULA_PASS_SCENE_BEGIN, NEBULA_PASS_DRAW, NEBULA_PASS_SHOW, NEBULA_PASS_DRAW});
    ok &= expect(rt_scene_reach(all, 1u) == 3u, "nor is another scene's");
    ok &= expect(rt_scene_reach(all, 7u) == 7u, "a frame with no such point has none after it");
    return ok;
}

// Paint a surface wears (rt_paint_blend): the game's own draws of it, their states and colour programs as the disc's files hold them.
bool a_marking_laid_over_a_surface_is_its_paint() {
    bool ok = true;
    // Dreadnought's flight deck: the white landing rings (z_beamering_v: over, its depth written, a dielectric) and the blue stripes
    // (normalline_v: the deck times a colour, translucent). Freezeflame's cracks (BIceCrack01_v: added, painted).
    constexpr std::uint32_t kRing = 0x000ADD51u, kStripe = 0x000A9C21u, kCrack = 0x000A5C51u;
    ok &= expect(rt_paint_blend(kRing, 0u, true, false) == RtPaintBlend::Over, "a lit layer blended over a surface before the point is its paint");
    ok &= expect(rt_paint_blend(kStripe, 8u, true, false) == RtPaintBlend::Times, "a stain over a surface is its paint, though its class is translucent");
    ok &= expect(rt_paint_blend(kCrack, 7u, true, false) == RtPaintBlend::Plus, "a lit layer added to a surface is its paint");
    for (const std::uint32_t lit : {0u, 1u, 2u, 7u}) {
        ok &= expect(rt_paint_blend(kRing, lit, true, false) == RtPaintBlend::Over, "every class that takes light can be paint");
    }
    // Glass, a light, a cloud, water and foam are what they are: the clear layer's, or the game's own picture.
    for (const std::uint32_t other : {3u, 6u, 8u, 9u, 10u}) {
        ok &= expect(rt_paint_blend(kRing, other, true, false) == RtPaintBlend::None && rt_paint_blend(kCrack, other, true, false) == RtPaintBlend::None,
                     "a layer that takes no light as a surface is no paint");
    }
    ok &= expect(rt_paint_blend(kStripe, 3u, true, false) == RtPaintBlend::None, "a pane that tints what is behind it is glass, no stain");
    ok &= expect(rt_paint_blend(kRing, 0u, false, false) == RtPaintBlend::None, "drawn after the point it is over the traced picture already");
    ok &= expect(rt_paint_blend(kRing, 0u, true, true) == RtPaintBlend::None, "a code-drawn sheet has rules of its own");
    ok &= expect(rt_paint_blend(kRing & ~0x3FFu, 0u, true, false) == RtPaintBlend::None, "a solid is a surface, not its paint");
    ok &= expect(rt_paint_blend(kRing & ~(1u << 10u), 0u, true, false) == RtPaintBlend::None &&
                     rt_paint_blend(kRing & ~static_cast<std::uint32_t>(NEBULA_STATE_COLOR_WRITE), 0u, true, false) == RtPaintBlend::None,
                 "drawn flat over the frame or without colour it is none");
    ok &= expect(rt_paint_weighed(kRing) && rt_paint_weighed(kCrack) && !rt_paint_weighed(kStripe), "a stain is whole, the others weigh by their alpha");

    // How much each covers, by its colour program: the ring by its picture's alpha times its corners', the crack by its material's
    // alone, 169 of 255, whatever its picture's alpha is.
    constexpr std::uint32_t kRingStages[33] = {
        0x50010001u, 0x3020100u, 0x3020100u, 0x3020100u, 0x3020100u, 0xFF00FFu, 0xFF00FFu, 0xFF00FFu, 0xFF00FFu, 0xFF00FFu, 0xFF00FFu,
        0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xC3646464u, 0x0u, 0x122u, 0x11111111u, 0xFF808080u,
        0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xC000400u, 0xF0F0F0Au, 0x1C010000u, 0x7050407u, 0x10000u};
    std::uint32_t crack[33] = {
        0x50010001u, 0x3020100u, 0x3020100u, 0x3020100u, 0x3020100u, 0xFF00FFu, 0xFF00FFu, 0xFF00FFu, 0xFF00FFu, 0xFF00FFu, 0xFF00FFu,
        0xFF351C05u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xA9518100u, 0xA9518100u, 0xC3646464u, 0x0u, 0x102u, 0x44444444u, 0xFF808080u,
        0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xC000400u, 0xF0A080Eu, 0x1C010000u, 0x7070705u, 0x10000u};
    ok &= expect(rt_paint_cover(kRingStages, 33u, 0xFFu, nullptr) == 0xFF000000u, "the ring covers where both its picture's and its corners' alpha do");
    ok &= expect(rt_paint_cover(crack, 33u, 0xFFu, nullptr) == 0xA9A9A9A9u, "the crack covers by its material's alpha alone");
    // The game fades it at a draw (rt_program_live's block: the first material colour, bit 7).
    std::uint32_t live[16]{};
    live[0] = 1u << 7u;
    live[11] = 0x40518100u;
    ok &= expect(rt_paint_cover(crack, 33u, 0xFFu, live) == 0x40404040u, "and by what the game makes of that at the draw");
    ok &= expect(rt_paint_cover(nullptr, 0u, 0xFFu, nullptr) == 0xFF00FF00u, "with no program, by its picture's alpha");

    // Its words, and the frame's flag: the shaders look for paint only where an item is some.
    ok &= expect(rt_paint_word(RtPaintBlend::None, 5u, 1u, 1u) == 0u, "no paint, no word");
    ok &= expect(rt_paint_word(RtPaintBlend::Plus, 0x1234u, 1u, 2u) == (3u | 1u << 2u | 2u << 4u | 0x1234u << 8u), "its blend, how its picture repeats, its picture");
    std::vector<std::uint32_t> items(3u * kRtItemWords, 0u);
    ok &= expect(!rt_items_hold_paint(items), "a frame with none has no paint to look for");
    items[2u * kRtItemWords + kRtItemPaintWord] = rt_paint_word(RtPaintBlend::Over, 0xFFFFFFFFu, 0u, 0u);
    ok &= expect(rt_items_hold_paint(items), "one item is enough");
    return ok;
}

// Glass drawn opaque after the tracer's point (rt_later_glass): a silvered sheet or framed glass is the clear layer's,
// bare glass the game's art over the picture.
bool silvered_glass_after_the_point_is_the_clear_layers() {
    bool ok = true;
    // A crystal cage's IndTex: glass the game draws opaque over the frame's copy, before the point (rt_clear_layer_draw).
    ok &= expect(rt_clear_layer_draw(true, false, false, false, true, true),
                 "glass drawn opaque over a copy of the frame is traced as the clear layer's, its raster draw left out");
    ok &= expect(!rt_clear_layer_draw(true, false, false, false, false, true),
                 "opaque glass of no frame copy before the point is no draw of the clear layer");
    ok &= expect(!rt_clear_layer_draw(false, false, false, false, true, true) && !rt_clear_layer_draw(true, true, false, false, true, false),
                 "a draw outside the second layer, or of no clear class, never");
    ok &= expect(rt_clear_layer_draw(true, true, false, false, false, true) && rt_clear_layer_draw(true, false, false, true, false, true) &&
                     rt_clear_layer_draw(true, false, true, false, false, true),
                 "blended, water drawn opaque, and glass after the point that is the layer's, as before");
    // Freezeflame's lake: BackFaceMat, glass, metal 0.32 (82 of 255), drawn opaque after the point.
    ok &= expect(rt_later_glass(true, false, false, true, 82u, false, false) == RtLaterGlass::Clear,
                 "a silvered lake after the point is traced as the clear layer's, its raster draw left out (RTAAA-022)");
    // Good Egg's capsule: IceMat_v, glass, metal 0, no frame copy.
    ok &= expect(rt_later_glass(true, false, false, true, 0u, false, false) == RtLaterGlass::LeftOut,
                 "bare glass after the point stays the game's art over the picture (RTQA-005: the capsule keeps its sun)");
    ok &= expect(rt_later_glass(true, false, false, true, 0u, true, false) == RtLaterGlass::Clear,
                 "glass over a copy of the frame after the point is the clear layer's");
    // Battlerock's bell (capsulecage CrystalBackFace): an opaque material, drawn after the point.
    ok &= expect(rt_later_glass(true, false, false, true, 0u, false, true) == RtLaterGlass::Clear,
                 "glass of an opaque material after the point is traced as glass, never left as an opaque slab");
    ok &= expect(rt_later_glass(false, false, false, true, 82u, false, false) == RtLaterGlass::NotGlass &&
                     rt_later_glass(true, true, false, true, 82u, false, false) == RtLaterGlass::NotGlass &&
                     rt_later_glass(true, false, true, true, 82u, true, true) == RtLaterGlass::NotGlass &&
                     rt_later_glass(true, false, false, false, 255u, true, true) == RtLaterGlass::NotGlass,
                 "before the point, blended, the dome and a draw not of glass are the walk's other rules");
    return ok;
}

bool a_still_view_is_held_anywhere() {
    bool ok = true;
    const auto input = [](const Affine34& now, const Affine34& before) {
        RtFrameInput in;
        Affine34 world_from_eye{}, world_from_before{};
        (void)affine_inverse(now, world_from_eye);
        (void)affine_inverse(before, world_from_before);
        const Affine34 eye_from_before = affine_multiply(now, world_from_before);
        std::memcpy(in.world_from_eye, world_from_eye.data(), sizeof(in.world_from_eye));
        std::memcpy(in.eye_from_before, eye_from_before.data(), sizeof(in.eye_from_before));
        return in;
    };
    // A view turned about two axes (no term of it 0 or 1), its eye `away` units out along (0.6, 0.48, -0.64).
    const auto view = [](float away, float nudge, float turn) {
        const float a = 0.7f + turn, b = 0.4f, ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
        const float r[3][3] = {{ca, 0.0f, -sa}, {sa * sb, cb, ca * sb}, {sa * cb, -sb, ca * cb}};
        const float eye[3] = {0.6f * away + nudge, 0.48f * away, -0.64f * away};
        Affine34 v{};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                v[static_cast<std::size_t>(i * 4 + j)] = r[i][j];
            }
            v[static_cast<std::size_t>(i * 4 + 3)] = -(r[i][0] * eye[0] + r[i][1] * eye[1] + r[i][2] * eye[2]);
        }
        return v;
    };
    for (const float away : {0.0f, 300.0f, 2000.0f, 8000.0f, 30000.0f, 120000.0f}) {
        const Affine34 still = view(away, 0.0f, 0.0f);
        ok &= expect(rt_view_held(input(still, still)), "a still view is held, however far from the origin");
        ok &= expect(!rt_view_held(input(view(away, 0.05f + 2e-6f * away, 0.0f), still)), "a move of a twentieth of a unit is not");
        ok &= expect(!rt_view_held(input(view(away, 0.0f, 3e-4f), still)), "a turn of 0.0003 radians is not");
    }
    // The path tracer's view (RTQA-052): held within a tenth of a pixel of where its means began, however the eye got
    // there. A 4K pixel at 45 degrees: 3.8e-4 of a unit a unit away; a tenth of it 1.9e-3 units at kRtPathsNearest.
    const float pixel = 2.0f * std::tan(0.3927f) / 2160.0f;
    const auto paths_input = [&](const Affine34& now) {
        RtFrameInput in = input(now, now);
        in.ray[0] = -pixel;  // (its sign is the image's way: the angle is its size)
        return in;
    };
    for (const float away : {0.0f, 2000.0f, 120000.0f}) {
        float b[3][4];
        std::memcpy(b, paths_input(view(away, 0.0f, 0.0f)).world_from_eye, sizeof(b));
        ok &= expect(rt_view_held_since(b, paths_input(view(away, 0.0f, 0.0f))), "the view the means began at is held");
        ok &= expect(rt_view_held_since(b, paths_input(view(away, 1e-4f, 0.0f))), "a spring's ten-thousandth of a unit is held");
        ok &= expect(rt_view_held_since(b, paths_input(view(away, 0.0f, 0.02f * pixel))), "a turn of a fiftieth of a pixel is held");
        ok &= expect(!rt_view_held_since(b, paths_input(view(away, 0.01f + 2e-6f * away, 0.0f))), "a move of a hundredth of a unit is not");
        ok &= expect(!rt_view_held_since(b, paths_input(view(away, 0.0f, 0.3f * pixel))), "a turn of 0.3 pixels is not");
        // Drift that adds up: each frame's step half the frame-to-frame rule's bound, 80 of them past a tenth of a pixel from
        // where the means began.
        const float step = 0.5f * (1e-4f + 1e-6f * away);
        bool every_step_held = true;
        for (int k = 1; k <= 80; ++k) {
            every_step_held &= rt_view_held(input(view(away, step * float(k), 0.0f), view(away, step * float(k - 1), 0.0f)));
        }
        ok &= expect(every_step_held && !rt_view_held_since(b, paths_input(view(away, 80.0f * step, 0.0f))),
                     "drift held frame to frame, past a tenth of a pixel from the start, starts the means again");
    }
    RtFrameInput no_pixel = paths_input(view(0.0f, 0.0f, 0.0f));
    no_pixel.ray[0] = 0.0f;
    float b0[3][4];
    std::memcpy(b0, no_pixel.world_from_eye, sizeof(b0));
    ok &= expect(!rt_view_held_since(b0, no_pixel), "no pixel's angle known: never held");
    return ok;
}

// The reference picture (--diagnostics rt-reference): the sun pass and its mean once for each of kRtReferenceSamples
// samples, the factor from the last mean; its two images are made only while it is asked for.
bool the_reference_traces_every_sample() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    ++world.frame_index;
    const RtFrameReport real_time = walk.frame(world.input());
    const std::uint32_t images = rt::fake::log().images;
    ok &= expect(real_time.factor && walk.image(RtRes::MeanA) == rt::kNoImage && walk.image(RtRes::MeanB) == rt::kNoImage,
                 "a real-time frame makes no image of the reference's");
    ++world.frame_index;
    RtFrameInput in = world.input();
    in.reference = true;
    // The last pass's constants of a frame: the apply's, whose word 3 says which images it may read (bit 5 the sun's V).
    struct Given {
        std::uint8_t* cpu = nullptr;
        std::size_t bytes = 0u;
    };
    std::vector<Given> given;
    const auto allocate = in.allocate;
    in.allocate = [&](std::size_t bytes, std::size_t align) {
        const RtUpload upload = allocate(bytes, align);
        if (upload.cpu != nullptr && bytes == 256u) {
            given.push_back({static_cast<std::uint8_t*>(static_cast<void*>(upload.cpu)), bytes});
        }
        return upload;
    };
    const RtFrameReport reference = walk.frame(in);
    RtPassConstants last{};
    if (!given.empty()) {
        std::memcpy(&last, given.back().cpu, sizeof(last));
    }
    ok &= expect(!given.empty() && last.pass[3] == 32u, "the reference's last pass is told that the sun's mean is there, and nothing else");
    ok &= expect(reference.recorded == 2u + 2u * kRtReferenceSamples + 1u && reference.refused == 0u && reference.factor,
                 "the visibility buffer, the surfaces, the sun and its mean for every sample, and the factor");
    ok &= expect(walk.image(RtRes::MeanA) != rt::kNoImage && walk.image(RtRes::MeanB) != rt::kNoImage &&
                     rt::fake::log().images > images,
                 "the reference's means are made when it is asked for");
    ++world.frame_index;
    const RtFrameReport back = walk.frame(world.input());
    ok &= expect(back.factor && walk.image(RtRes::MeanA) == rt::kNoImage, "back to real time, the means go");
    walk.stop();
    return ok;
}

// The path-traced reference (--diagnostics rt-paths): the surfaces, the path tracer once a frame, its means as the
// filters' images, the air by its own volume (rt_volume_ref.hlsl) where the stage has air, then the real-time composite;
// none of the real-time filters or the sun's reference; its eight images made only while it is asked for.
bool the_paths_trace_once_a_frame() {
    bool ok = true;
    RtPlanInput plan_in = traced();
    plan_in.paths = true;
    plan_in.reference = true;
    plan_in.indirect = plan_in.reflect = plan_in.clear = plan_in.volume = plan_in.lamps = plan_in.lines = true;
    {
        rt::fake::ScopedRtOn on;
        RtWalk started;  // active needs a started tracer
        ok &= expect(started.start(nullptr, nullptr), "the walk starts");
        const RtPlan plan = rt_plan(plan_in);
        std::vector<std::string_view> names;
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            names.emplace_back(kRtNodes[plan.nodes[n]].name);
        }
        const std::vector<std::string_view> expected{"primary-vis",       "primary-vis-clear", "surface-clear", "surface",
                                                     "sharc-clear",       "sharc-update",
                                                     "paths",             "paths-out",         "reflect-out",
                                                     "volume-paths",      "scatter",        "sun-clear",   "sun-soft-1", "sun-soft-2", "transmit-paths",
                                                     "clear",             "apply",          "sharc-resolve"};
        std::string got;
        for (const std::string_view name : names) {
            got.append(name).append(" ");
        }
        ok &= expect(plan.paths && !plan.reference && !plan.indirect && plan.clear && plan.volume && names == expected,
                     ("the paths' plan: the surfaces, the cache, the path tracer, its images, the specular picture, the air by "
                      "the reference's own volume, the clear layer with T traced, the lit apply, the cache's means; got " + got).c_str());
        RtPlanInput no_air = plan_in;
        no_air.volume = false;
        const RtPlan no_air_plan = rt_plan(no_air);
        bool air_node = false;
        for (std::uint32_t n = 0; n < no_air_plan.count; ++n) {
            air_node = air_node || kRtNodes[no_air_plan.nodes[n]].volume;
        }
        ok &= expect(no_air_plan.paths && !no_air_plan.volume && !air_node && no_air_plan.count == expected.size() - 2u,
                     "a stage without air: none of the air's");
        RtPlanInput dry = plan_in;
        dry.clear = false;
        const RtPlan dry_plan = rt_plan(dry);
        bool clear_node = false;
        for (std::uint32_t n = 0; n < dry_plan.count; ++n) {
            clear_node = clear_node || kRtNodes[dry_plan.nodes[n]].clear;
        }
        ok &= expect(dry_plan.paths && !dry_plan.clear && !clear_node && dry_plan.count == expected.size() - 7u,
                     "without water or glass, none of the clear layer's");
        RtPlanInput real_time = traced();
        real_time.indirect = real_time.reflect = real_time.lamps = real_time.lines = true;
        const RtPlan normal = rt_plan(real_time);
        bool any = false;
        for (std::uint32_t n = 0; n < normal.count; ++n) {
            any = any || kRtNodes[normal.nodes[n]].paths;
        }
        ok &= expect(!any && !normal.paths, "a real-time plan has none of the path tracer's nodes");
    }
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    ++world.frame_index;
    const RtFrameReport real_time = walk.frame(world.input());
    ok &= expect(real_time.factor && walk.image(RtRes::PathV) == rt::kNoImage && walk.image(RtRes::PathR) == rt::kNoImage,
                 "a real-time frame makes no image of the path tracer's");
    ++world.frame_index;
    RtFrameInput in = world.input();
    in.paths = true;
    const RtFrameReport paths = walk.frame(in);
    const auto ran_in = [&](const RtFrameReport& report, RtShader shader) {
        std::uint32_t times = 0u;
        for (std::size_t i = 0; i < kRtNodeCount; ++i) {
            times += kRtNodes[i].shader == shader ? report.ran[i] : 0u;
        }
        return times;
    };
    const auto ran = [&](RtShader shader) { return ran_in(paths, shader); };
    // The radiance cache's passes run as in real time (its clear only where it is due), the rest once each.
    const auto cache_ran = [&](const RtFrameReport& report) {
        return ran_in(report, RtShader::SharcClear) + ran_in(report, RtShader::SharcUpdate) + ran_in(report, RtShader::SharcResolve);
    };
    ok &= expect(paths.recorded == 6u + cache_ran(paths) && ran(RtShader::SharcUpdate) == 1u && ran(RtShader::SharcResolve) == 1u &&
                     paths.refused == 0u && paths.factor,
                 "the visibility buffer, the surfaces, the cache, the path tracer, its images, the specular picture, the factor");
    ok &= expect(ran(RtShader::Reference) == 1u && ran(RtShader::ReferenceOut) == 1u && ran(RtShader::ReflectOut) == 1u, "the path tracer once, its images once, the specular picture once");
    ok &= expect(ran(RtShader::Sun) == 0u && ran(RtShader::RawHold) == 0u && ran(RtShader::Indirect) == 0u &&
                     ran(RtShader::Accumulate) == 0u,
                 "no real-time estimate and none of the sun's reference");
    ok &= expect(walk.image(RtRes::PathV) != rt::kNoImage && walk.image(RtRes::PathR) != rt::kNoImage, "its means are made when asked for");
    // A second frame from the same view adds to the first's means: the pair's other image is this frame's.
    const std::uint32_t first = walk.image(RtRes::PathV);
    ++world.frame_index;
    in = world.input();
    in.paths = true;
    const RtFrameReport again = walk.frame(in);
    ok &= expect(again.recorded == 6u + cache_ran(again) && again.factor && walk.image(RtRes::PathV) != first && walk.image(RtRes::PathVBefore) == first,
                 "the next frame's paths go into the pair's other image, over the first's means");
    // The means start again where the world moved, though the view held; rt-paths-held traces the least until it holds.
    const auto pass_of = [&](bool held_only, float seconds) {
        ++world.frame_index;
        RtFrameInput at = world.input();
        at.paths = true;
        at.paths_held = held_only;
        at.stage_seconds = seconds;
        at.ray[0] = 0.001f;  // a pixel's angle, without which no view is held
        std::vector<const void*> uploads;
        const RtAllocate inner = at.allocate;
        at.allocate = [&uploads, inner](std::size_t bytes, std::size_t alignment) {
            const RtUpload given = inner(bytes, alignment);
            if (given.cpu != nullptr && bytes >= sizeof(RtPassConstants) && bytes <= 256u) {
                uploads.push_back(given.cpu);
            }
            return given;
        };
        (void)walk.frame(at);
        // The path tracer's own pass names the most its means keep and asks for the dome's counts (g_pass.z bit 2).
        RtPassConstants found{};
        for (const void* const upload : uploads) {
            RtPassConstants pc{};
            std::memcpy(&pc, upload, sizeof(pc));
            if (pc.value[0][1] == static_cast<float>(kRtPathsMost) && (pc.pass[2] & 4u) != 0u) {
                found = pc;
            }
        }
        return found;
    };
    ok &= expect((pass_of(false, 5.0f).pass[2] & 1u) != 0u, "a world that moved: the means start again");
    ok &= expect((pass_of(false, 5.0f).pass[2] & 1u) == 0u, "the world held: they go on");
    const RtPassConstants moving = pass_of(true, 6.0f);
    ok &= expect((moving.pass[2] & 1u) != 0u && moving.value[0][0] == static_cast<float>(kRtPathsMoving), "held only: a moving world's least paths");
    const RtPassConstants first_held = pass_of(true, 6.0f);
    ok &= expect((first_held.pass[2] & 1u) != 0u && first_held.value[0][0] == static_cast<float>(kRtPathsEach),
                 "held only: the first held frame starts the means, none of the moving world's in them");
    const RtPassConstants next_held = pass_of(true, 6.0f);
    ok &= expect((next_held.pass[2] & 1u) == 0u && next_held.value[0][0] == static_cast<float>(kRtPathsEach), "held only: then they go on");
    ++world.frame_index;
    const RtFrameReport back = walk.frame(world.input());
    ok &= expect(back.factor && walk.image(RtRes::PathV) == rt::kNoImage, "back to real time, its means go");
    walk.stop();
    return ok;
}

// Every field of the material record the runtime reads (rt_record.h rt_look_of_record) lands in the item words where
// the shaders read it, each value distinct so a field read from the wrong offset or into the wrong bits fails.
// A painted reflection's colour is measured with the values the draw gives its program (rt_program_tint.h). The
// Good Egg's warp pipe (EarthenPipeMat_v): stage 0 lerps its sphere map (map 0) from C0 to C1, doubled and clamped;
// stage 1 multiplies by the vertex colour. The file holds C1 orange, the game writes it green: by the file's values
// the pipe mirrored yellow (RTAAA-054), by the draw's it mirrors green.
bool a_painted_reflection_takes_the_draws_registers() {
    bool ok = true;
    std::vector<std::uint32_t> program(kRtProgramHeadWords + 2u * kRtProgramStageWords, 0u);
    const auto half = [](int v) { return static_cast<std::uint32_t>(static_cast<std::uint16_t>(static_cast<std::int16_t>(v))); };
    const auto pair = [&](int a, int b) { return half(a) | half(b) << 16u; };
    program[0] = 2u | 1u << 16u;  // two stages, one colour channel
    for (std::uint32_t s = 1u; s <= 4u; ++s) {
        program[s] = 0x03020100u;  // each channel order as it is
    }
    program[5] = pair(30, 0);  // C0 30 0 5 255
    program[6] = pair(5, 255);
    program[7] = pair(208, 107);  // C1 208 107 0 255, the file's orange
    program[8] = pair(0, 255);
    program[19] = 2u | 2u << 4u;  // COLOR0 and ALPHA0 the vertex's, no light
    std::uint32_t* stage = program.data() + kRtProgramHeadWords;
    // Stage 0: map 0; C0 + (C1 - C0) TEXC, x2, clamped, into the output register; its alpha 0.
    stage[0] = 0u | 0u << 8u;
    stage[1] = 2u | 4u << 8u | 8u << 16u | 15u << 24u;
    stage[2] = 0u | 1u << 12u | 1u << 16u;
    stage[3] = 7u | 7u << 8u | 7u << 16u | 7u << 24u;
    stage[4] = 1u << 16u;
    // Stage 1: no map; 0 + (RASC - 0) CPREV + APREV, clamped.
    stage += kRtProgramStageWords;
    stage[0] = 255u | 0u << 8u;
    stage[1] = 15u | 10u << 8u | 0u << 16u | 1u << 24u;
    stage[2] = 1u << 16u;
    stage[3] = 7u | 7u << 8u | 7u << 16u | 0u << 24u;
    stage[4] = 1u << 16u;

    float file[3]{}, live[3]{}, same[3]{};
    ok &= expect(rt_program_env_tint(program.data(), program.size(), 0u, nullptr, file), "the file's program adds its painted reflection");
    ok &= expect(file[1] == 1.0f && file[0] > 0.8f && file[2] < 0.05f, "by the file's C1 the reflection is orange-yellow");
    // The draw's block (rt_glue.cpp rt_program_live): mask bit 1 (C1), block words 3 and 4.
    std::uint32_t block[16]{};
    block[0] = 1u << 1u;
    block[3] = pair(0, 200);
    block[4] = pair(40, 255);
    ok &= expect(rt_program_env_tint(program.data(), program.size(), 0u, block, live), "the draw's program adds its painted reflection");
    ok &= expect(live[1] == 1.0f && live[0] < 0.01f && live[2] > 0.15f && live[2] < 0.4f, "by the draw's C1 the reflection is green");
    // A block that gives nothing leaves the file's values; another map numbered as the reflection adds none.
    block[0] = 0u;
    ok &= expect(rt_program_env_tint(program.data(), program.size(), 0u, block, same) && same[0] == file[0] && same[1] == file[1] &&
                     same[2] == file[2],
                 "a block that gives no value measures the file's colour");
    ok &= expect(!rt_program_env_tint(program.data(), program.size(), 1u, nullptr, same), "a map no stage reads adds no reflection");
    ok &= expect(!rt_program_env_tint(program.data(), kRtProgramHeadWords + 3u, 0u, nullptr, same), "a cut program is refused");
    return ok;
}

// A record's pictures are read by the coordinate it says (rt_map_places.h, rt_shade.hlsli rt_corners): the mesh's first, in the vertex the
// tracer reads, or a later one in the mesh's further stream. The pie fortresses' grass lies by their second and stood by their first.
bool a_records_pictures_lie_where_it_says() {
    bool ok = true;
    const auto slot = [](std::uint32_t picture, std::uint32_t set, std::uint32_t wrap) { return picture | set << 20u | wrap << 23u | wrap << 25u; };
    galaxy::pbr::SurfaceRecord record{};
    record.words[11] = slot(3u, 1u, 1u) | 5u << 27u;  // its art's own bits past the slot's
    record.words[14] = slot(3u, 1u, 1u);
    ok &= expect(rt_record_coordinate(record) == 1u && !rt_record_lit_by_place(record), "the art's coordinate; its light is the art's");
    for (const std::uint32_t wraps : {3u << 23u | 1u << 25u, 1u << 23u | 3u << 25u, 3u << 23u | 3u << 25u}) {
        record.words[11] = 3u | 5u << 20u | wraps;
        ok &= expect(rt_record_coordinate(record) == 0u, "a made picture's tiles, either way, stand in those bits: it lies by the first");
    }
    record.words[11] = galaxy::pbr::kNoTexture | 2u << 20u;
    ok &= expect(rt_record_coordinate(record) == 0u, "no picture, no coordinate");
    record.words[11] = slot(3u, kRtMapByPlace, 1u), record.words[14] = record.words[11];
    ok &= expect(rt_record_coordinate(record) == 0u && !rt_record_lit_by_place(record), "only a light of its own lies by the place");
    record.words[11] = slot(3u, 0u, 1u), record.words[14] = slot(4u, kRtMapByPlace, 0u);
    ok &= expect(rt_record_coordinate(record) == 0u && rt_record_lit_by_place(record), "a ramp of light by the place beside a picture by the mesh");
    record.words[11] = galaxy::pbr::kNoTexture, record.words[14] = slot(4u, kRtMapByPlace, 1u);
    ok &= expect(rt_record_lit_by_place(record), "and beside no picture");
    record.words[14] = slot(4u, kRtMapByPlace, 3u);
    ok &= expect(!rt_record_lit_by_place(record), "a made picture of eight tiles is none");
    // The material's coordinate its colour's picture is read through, beside the mask's slot, whatever maps the draw binds.
    record.words[12] = galaxy::pbr::kNoTexture;
    ok &= expect(rt_record_read_by(record) == 0u, "its stages' first colour's coordinate");
    record.words[12] = galaxy::pbr::kNoTexture | 3u << 27u;
    const std::uint32_t bound[5] = {70u, 71u, 72u, 73u, galaxy::pbr::kNoHeight};
    ok &= expect(rt_record_read_by(record) == 3u && rt_record_read_by(galaxy::pbr::with_maps(record, bound)) == 3u &&
                     rt_record_read_by(galaxy::pbr::pack_surface(galaxy::pbr::unpack_surface(record))) == 3u,
                 "its third, kept as the draw's maps and its colour now are set");
    ok &= expect(rt_colour_read_by(record, 1u, false, false) == 3u && rt_colour_read_by(record, 1u, true, false) == 1u &&
                     rt_colour_read_by(record, 1u, false, true) == 1u,
                 "a solid thing's by its own; a cover's and a cutout's by their program's");
    record.words[12] = galaxy::pbr::kNoTexture;
    ok &= expect(rt_colour_read_by(record, 2u, false, false) == 2u, "one that says none: its stages' first colour's");

    // A mesh of three coordinates: the second and the third in its further stream, colour 1 after them.
    struct {
        NebulaModelMesh mesh{};
        NebulaModelMeshCoord coords[4]{{1u, 0u, 16u}, {3u, 0u, 0u}, {3u, 0u, 8u}, {NEBULA_MESH_NO_COORD, 0u, 0u}};
    } model;
    model.mesh.coord_count = 4u, model.mesh.coords_at = sizeof(NebulaModelMesh);
    const RtLaterCoordinates later = rt_later_coordinates(model.mesh);
    ok &= expect(later.at[0] == RtLaterCoordinates::kNone && later.at[1] == 0u && later.at[2] == 8u && later.at[3] == RtLaterCoordinates::kNone &&
                     later.at[7] == RtLaterCoordinates::kNone,
                 "where the further stream has each");
    // The arena's bytes, and what the shader reads of them by the word: coordinate n of vertex v is n * 100 + v, its other half -v.
    constexpr std::uint32_t kStride = 20u, kFurther = 64u, kVertices = 5u;
    std::vector<std::uint8_t> arena(kFurther + kStride * kVertices, 0u);
    for (std::uint32_t v = 0; v < kVertices; ++v) {
        for (std::uint32_t n = 1u; n <= 2u; ++n) {
            const float uv[2] = {static_cast<float>(n * 100u + v), -static_cast<float>(v)};
            std::memcpy(&arena[kFurther + v * kStride + (n - 1u) * 8u], uv, sizeof(uv));
        }
    }
    const auto read = [&](std::uint32_t word, std::uint32_t v) {  // rt_shade.hlsli rt_corners `uv_at`
        std::array<float, 2> uv{};
        std::memcpy(uv.data(), &arena[(word & 0x0FFFFFFFu) * 4u + v * ((word >> 28u) * 4u)], sizeof(uv));
        return uv;
    };
    constexpr gpu::Address kArena = 0x7000'0000u;
    const auto word_of = [&](std::uint32_t n) { return rt_later_word(later, n, kArena + kFurther, kStride, kArena); };
    for (std::uint32_t n = 1u; n <= 2u; ++n) {
        const std::uint32_t word = word_of(n);
        ok &= expect(word != 0u, "a later coordinate the mesh has is named");
        for (std::uint32_t v = 0; v < kVertices; ++v) {
            ok &= expect(read(word, v) == std::array<float, 2>{static_cast<float>(n * 100u + v), -static_cast<float>(v)}, "each vertex's own");
        }
    }
    ok &= expect(word_of(0u) == 0u && word_of(3u) == 0u && word_of(8u) == 0u, "the first, one the mesh has not, one past all: the first's");
    ok &= expect(rt_later_word(later, 1u, 0u, kStride, kArena) == 0u && rt_later_word(later, 1u, kArena + kFurther, 0u, kArena) == 0u, "no stream");
    ok &= expect(rt_later_word(later, 1u, kArena + kFurther + 2u, kStride, kArena) == 0u && rt_later_word(later, 1u, kArena + kFurther, 64u, kArena) == 0u &&
                     rt_later_word(later, 1u, kArena + (gpu::Address{1} << 30u), kStride, kArena) == 0u,
                 "where the word's bits do not reach: the first");

    // The rows of a ramp by the place: over the third, which has to be the same everywhere.
    const float rows[3][4] = {{0.0f, 2.0f, 0.0f, 8.0f}, {0.0f, -0.5f, 0.0f, 3.0f}, {0.0f, 0.0f, 0.0f, 2.0f}};
    float out[2][4]{};
    ok &= expect(rt_place_rows(rows, out) && out[0][1] == 1.0f && out[0][3] == 4.0f && out[1][1] == -0.25f && out[1][3] == 1.5f, "over their third");
    for (unsigned k = 0; k < 3u; ++k) {
        float thrown[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
        thrown[2][k] = 0.5f;
        ok &= expect(!rt_place_rows(thrown, out), "thrown from a point, along any way of the world: no light");
    }
    const float none[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}};
    const float lost[3][4] = {{1.0f, 0.0f, 0.0f, std::numeric_limits<float>::quiet_NaN()}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
    ok &= expect(!rt_place_rows(none, out) && !rt_place_rows(lost, out), "no third, no number: no light");
    return ok;
}

bool the_record_round_trips() {
    bool ok = true;
    std::uint8_t r[kRtmtBytes]{};
    const auto put = [&](std::uint32_t at, float v) { std::memcpy(r + at, &v, sizeof(v)); };
    r[0] = kRtmtGlass;
    r[2] = kRtmtEnvironment | kRtmtDrawnShadow;
    r[3] = 0x45u;                                        // glow_source
    put(4u, 0.25f);                                      // roughness
    put(8u, 0.5f);                                       // metal
    put(12u, 1.5f);                                      // ior
    put(20u, 0.2f), put(24u, 0.4f), put(28u, 0.6f);      // base
    put(32u, 1.0f), put(36u, 0.0f), put(40u, 4.0f);      // emission
    put(44u, 0.8f);                                      // environment share
    put(68u, 12.5f);                                     // thickness
    put(72u, 1.0f), put(76u, 0.5f), put(80u, 0.25f), put(84u, 300.0f);  // glow
    r[kRtmtEnvMapAt] = 3u;
    r[kRtmtFlags2At] = kRtmtLens2;
    r[kRtmtWaveScaleAt] = 77u;                           // a water row's alone: not glass's
    r[kRtmtThroughAt] = 255u;
    put(kRtmtTintKeepAt, 0.5f);
    r[kRtmtEnvCoordAt] = 2u, r[kRtmtEnvCoordAt + 1u] = 1u, r[kRtmtBaseCoordAt] = 4u | 6u << 4u;
    RtLook look;
    rt_look_of_record(r, look);
    const float emission[3] = {1.0f, 0.0f, 4.0f};
    ok &= expect(look.look == (kRtmtGlass | std::uint32_t{0x30u} << 8u | 64u << 16u | 128u << 24u), "class, flags, roughness, metal");
    ok &= expect(look.colour == (51u | 102u << 8u | 153u << 16u | 204u << 24u), "base and the environment's share");
    ok &= expect(look.through == (63u << 26u | rt_emission_bytes(emission)), "the sun's share through it and the emission");
    ok &= expect(look.index == (50u << 12u | rt_tint_keep_byte(0.5f)), "the index of refraction and the tint keep (no waves on glass)");
    ok &= expect(look.thickness == 12.5f && look.known && look.drawn_shadow && look.lens && !look.twin && !look.hidden,
                 "thickness and the flags");
    ok &= expect(look.environment == 3u && look.env_coord == 2u && look.env_space == 1u && look.base_coord == 4u && look.place_coord == 6u,
                 "the painted reflection's map and coordinate, the colour map's coordinate, a light's by the place");
    ok &= expect(look.spot_outer == 0.0f && look.spot_inner == 0.0f, "no spot bits: not a spot");
    // Captain Toad's headlamp as cooked (Agent 8 23d68362fa): byte 116 128, byte 117 104: 39 degrees, 8/15 of it inside.
    r[kRtmtEnvCoordAt] = 2u | 8u << 4u, r[kRtmtEnvCoordAt + 1u] = 1u | 13u << 3u;
    rt_look_of_record(r, look);
    ok &= expect(look.spot_outer == 39.0f && std::fabs(look.spot_inner - 20.8f) < 1e-4f, "the spot's outer and inner half angles");
    ok &= expect(look.env_coord == 2u && look.env_space == 1u, "the spot's bits leave the painted reflection's coordinate as it was");
    r[kRtmtEnvCoordAt] = 2u, r[kRtmtEnvCoordAt + 1u] = 1u;
    ok &= expect(look.glow[0] == 1.0f && look.glow[1] == 0.5f && look.glow[2] == 0.25f && look.glow[3] == 300.0f && look.glow_source == 0x45u,
                 "the glow and its source");
    // The optics (transmission 16, body 104, shine 108) and the painted reflection's colour (env_tint 88).
    ok &= expect(look.optics == (255u | 1u << 8u | 1u << 16u) && look.env_tint == 0u,
                 "glass with a transmission of 0 passes all; a body and shine of 0 are given (1), no tint");
    put(kRtmtTransmissionAt, 0.6f);
    put(kRtmtBodyAt, 0.5f);
    put(kRtmtShineAt, 2.0f);
    put(kRtmtEnvTintAt, 0.5f), put(kRtmtEnvTintAt + 4u, 1.0f), put(kRtmtEnvTintAt + 8u, 0.25f);
    rt_look_of_record(r, look);
    ok &= expect(look.optics == (153u | 128u << 8u | 33u << 16u), "transmission x 255, 1 + body x 254, 1 + shine / 16 x 254");
    ok &= expect(look.env_tint == (128u | 255u << 8u | 64u << 16u | kRtEnvTintKnown), "the reflection's tint a byte a channel, known");
    put(kRtmtBodyAt, 3.0f);
    put(kRtmtShineAt, 100.0f);
    put(kRtmtEnvTintAt, 2.0f), put(kRtmtEnvTintAt + 4u, 4.0f), put(kRtmtEnvTintAt + 8u, 0.0f);
    rt_look_of_record(r, look);
    ok &= expect((look.optics >> 8u & 255u) == 255u && (look.optics >> 16u & 255u) == 255u, "body and shine past their most: held to it");
    ok &= expect(look.env_tint == (128u | 255u << 8u | kRtEnvTintKnown), "a tint over 1: by its largest channel");
    put(kRtmtTransmissionAt, 0.0f);
    put(kRtmtBodyAt, -1.0f);
    put(kRtmtShineAt, std::numeric_limits<float>::quiet_NaN());
    put(kRtmtEnvTintAt, std::numeric_limits<float>::infinity()), put(kRtmtEnvTintAt + 4u, 0.0f), put(kRtmtEnvTintAt + 8u, -1.0f);
    rt_look_of_record(r, look);
    ok &= expect(look.optics == 255u && look.env_tint == 0u, "below 0 and not finite: the class's own; glass that passes nothing passes all");
    put(kRtmtTransmissionAt, 0.5f);
    put(kRtmtBodyAt, 0.0f);
    r[0] = 0u;  // a dielectric
    rt_look_of_record(r, look);
    ok &= expect(look.optics == (128u | 1u << 8u), "a body of 0 is its own (1), apart from none (0); half passes");
    put(kRtmtTransmissionAt, 0.0f);
    rt_look_of_record(r, look);
    ok &= expect((look.optics & 255u) == 0u, "an opaque class that passes nothing keeps 0");
    r[0] = kRtmtWater;
    rt_look_of_record(r, look);
    ok &= expect((look.optics & 255u) == 255u, "water that the record says passes nothing passes all");
    ok &= expect((look.index >> 20u & 255u) == 77u && (look.index >> 12u & 255u) == 50u, "water: its waves' scale beside its index");
    r[0] = kRtmtPainted;
    r[kRtmtFlags2At] = 0u;
    rt_look_of_record(r, look);
    ok &= expect((look.index & kRtLookShowsItself) != 0u && look.index == kRtLookShowsItself, "painted, not lit: shows itself, no index");
    r[kRtmtFlags2At] = kRtmtPaintedLit2;
    rt_look_of_record(r, look);
    ok &= expect((look.index & kRtLookShowsItself) == 0u, "painted and lit: lit as a surface");
    r[kRtmtFlags2At] = kRtmtPaintedLit2 | kRtmtHotHue2;
    rt_look_of_record(r, look);
    ok &= expect((look.index & kRtLookHotHue) != 0u && (look.index & kRtLookShowsItself) == 0u, "rock with lava in it: lit, glowing where hot");
    r[0] = kRtmtEmissive;
    rt_look_of_record(r, look);
    ok &= expect((look.index & kRtLookHotHue) == 0u, "an emissive glows whole: no hot mask");
    r[0] = kRtmtPainted;
    r[kRtmtFlags2At] = kRtmtPaintedLit2;
    r[2] = kRtmtEnvironment;
    r[kRtmtEnvCoordAt] = 0u;
    rt_look_of_record(r, look);
    ok &= expect(look.environment == 0xFFu && look.env_coord == 0u, "a painted reflection with no coordinate is none");
    // The cook's added mark (byte 119 bit 6) beside the warp's coordinate and matrix in the same byte.
    r[kRtmtEnvCoordAt] = 2u;
    r[kRtmtWarpAt] = static_cast<std::uint8_t>(kRtmtEnvAdded | 2u << 4u | 3u);
    rt_look_of_record(r, look);
    ok &= expect((look.index & kRtLookEnvAdded) != 0u && look.warp_coord == 3u && look.warp_matrix == 2u,
                 "an added painted reflection: marked, the warp's fields kept");
    r[kRtmtWarpAt] = static_cast<std::uint8_t>(2u << 4u | 3u);
    rt_look_of_record(r, look);
    ok &= expect((look.index & kRtLookEnvAdded) == 0u, "a painted reflection that is not added: unmarked");
    r[kRtmtWarpAt] = kRtmtEnvAdded;
    r[2] = 0u;
    rt_look_of_record(r, look);
    ok &= expect((look.index & kRtLookEnvAdded) == 0u, "the mark with no painted reflection: unmarked");
    r[kRtmtWarpAt] = 0u;
    return ok;
}

// A material's draw name (ModelData.cpp setResourceName: FNV-1a over the file's stem, "/" and the material's name, lower
// case) carried on from its model's resource hash and undone back to it, for any resource hash.
bool the_material_names_undo() {
    bool ok = true;
    const std::uint32_t resource = rt_name_hash_on(rt_name_hash_on(2166136261u, "Mario"), "/");
    const std::uint32_t face = rt_name_hash_on(resource, "Face0");
    ok &= expect(face == rt_stage_hash("mario/face0"), "carried on as one name over the file's stem, a slash and the material's");
    ok &= expect(rt_name_hash_before(face, "face0") == resource, "undone to the model's resource hash");
    ok &= expect(rt_name_hash_before(face, "hand0") != resource, "another name undoes to another hash");
    for (std::uint32_t seed = 1u; seed < 4000000000u; seed += 397000001u) {
        ok &= expect(rt_name_hash_before(rt_name_hash_on(seed, "BodyMat_v1"), "bodymat_v1") == seed, "undone from any hash");
    }
    return ok;
}

// Past the emitter list's room the lamps that light the view most are kept, in their own order, never the first drawn:
// a near bright lamp drawn last stays, a far dim one drawn first goes; ties at the bar fill the room exactly.
bool the_strongest_lamps_are_kept() {
    bool ok = true;
    const float eye[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    const auto lamp = [](float x, float candela, std::uint64_t id) {
        RtLamp l;
        l.position[0] = x;
        l.colour[0] = l.colour[1] = l.colour[2] = 1.0f;
        l.candela = candela;
        l.radius = 10.0f;
        l.id = id;
        return l;
    };
    std::vector<RtLamp> lamps;
    for (std::uint64_t n = 0; n < 600u; ++n) {
        lamps.push_back(lamp(5000.0f + float(n), 10.0f, n));  // far and dim, drawn first
    }
    lamps.push_back(lamp(50.0f, 1000.0f, 9999u));  // near and bright, drawn last
    const auto score = [&](const RtLamp& l) { return rt_lamp_score(l, eye); };
    ok &= expect(score(lamps.back()) > score(lamps.front()), "the near bright lamp lights the view more");
    rt_keep_strongest(lamps, kRtMostEmitters, score);
    ok &= expect(lamps.size() == kRtMostEmitters, "the list's room, exactly");
    ok &= expect(lamps.back().id == 9999u, "the near bright lamp drawn last is kept, last in its own order");
    ok &= expect(std::is_sorted(lamps.begin(), lamps.end() - 1, [](const RtLamp& a, const RtLamp& b) { return a.id < b.id; }),
                 "the kept far lamps in their own order");
    ok &= expect(lamps[kRtMostEmitters - 2u].id < 600u && lamps.front().id == 0u, "of the far ones the nearest kept");
    std::vector<RtLamp> few{lamp(1.0f, 1.0f, 1u), lamp(2.0f, 1.0f, 2u)};
    rt_keep_strongest(few, 8u, score);
    ok &= expect(few.size() == 2u, "under the room every lamp stays");
    std::vector<RtLamp> ties(10u, lamp(100.0f, 5.0f, 7u));
    rt_keep_strongest(ties, 4u, score);
    ok &= expect(ties.size() == 4u, "ties at the bar fill the room, no more");
    RtLamp broken = lamp(0.0f, 1.0f, 3u);
    broken.position[1] = std::numeric_limits<float>::quiet_NaN();
    ok &= expect(score(broken) == 0.0f, "a lamp that is not a number scores nothing");
    return ok;
}

// The way the sky's mean is counted about (rt_sky_axis_step): the player runs round a small planet under a sky that is bright on one side, his up
// turning once round the world. The mean counted (cosine-weighted, as rt_count_dome_directions) and with it the even light that is added to the drawn
// sky's (rt_stage_light: what is wanting to the open stage's least) are the same all the way; about his up as it stands, the fault, they are not.
bool the_sky_is_counted_about_one_axis(bool blind) {
    constexpr std::uint32_t kStage = 0x2822383Eu, kSteps = 600u;
    RtSkyAxis axis;
    float least = 1e9f, most = 0.0f;
    for (std::uint32_t step = 0u; step < kSteps; ++step) {
        const float turn = 6.2831853f * static_cast<float>(step > kRtSkyAxisSteps ? step - kRtSkyAxisSteps : 0u) / static_cast<float>(kSteps - kRtSkyAxisSteps);
        const float up[3] = {std::sin(turn), std::cos(turn), 0.0f};
        rt_sky_axis_step(axis, kStage, step, up);
        const float* about = blind ? up : axis.way;
        // A sky of 0.2 over the level and black under it: what a face turned to `about` takes of it is that by (1 + its height) / 2.
        const float glow = std::max(kRtOpenShare - 0.2f * (0.5f + 0.5f * about[1]), 0.0f);
        least = std::min(least, glow);
        most = std::max(most, glow);
    }
    std::printf("the sky's even light as he runs round a planet%s: %.3f to %.3f\n", blind ? " (the fault)" : "", static_cast<double>(least), static_cast<double>(most));
    return most - least < 1e-5f;
}
// When it is taken: thirty steps into a stage, by the world's steps; from a new stage's own start though the list still named the last one's steps; one no
// up is named on waits for it.
bool the_skys_axis_is_the_stages_start() {
    bool ok = true;
    const float over[3] = {0.0f, 2.0f, 0.0f}, side[3] = {1.0f, 0.0f, 0.0f}, none[3] = {0.0f, 0.0f, 0.0f};
    RtSkyAxis a;
    rt_sky_axis_step(a, 7u, 0u, none);
    ok &= expect(a.way[1] == 0.0f && !a.held, "no up is named: no axis, nothing is counted");
    rt_sky_axis_step(a, 7u, 40u, none);
    rt_sky_axis_step(a, 7u, 41u, over);
    ok &= expect(a.held && a.way[1] == 1.0f, "the first up named after thirty steps is taken, to one's length");
    rt_sky_axis_step(a, 7u, 900u, side);
    ok &= expect(a.way[0] == 0.0f && a.way[1] == 1.0f, "and kept");
    rt_sky_axis_step(a, 7u, 3u, side);
    ok &= expect(a.way[1] == 1.0f, "a life lost on the stage: its sky is the same");
    rt_sky_axis_step(a, 8u, 5000u, over);  // the last stage's steps and up
    rt_sky_axis_step(a, 8u, 1u, side);
    ok &= expect(!a.held && a.way[0] == 1.0f, "a new stage: its own, from its own first step");
    for (std::uint32_t s = 2u; s <= 31u; ++s) {
        rt_sky_axis_step(a, 8u, s, s < 20u ? over : side);
    }
    ok &= expect(a.held && a.way[0] == 1.0f, "held where he stands after thirty steps");
    RtSkyAxis fast, slow;
    for (std::uint32_t frame = 0u; frame < 400u; ++frame) {  // his up turns from the first step; 240 and 30 pictures a second
        const auto at = [](std::uint32_t s, float (&way)[3]) { way[0] = std::sin(0.01f * static_cast<float>(s)); way[1] = std::cos(0.01f * static_cast<float>(s)); way[2] = 0.0f; };
        float way[3];
        at(frame / 4u, way);
        rt_sky_axis_step(fast, 9u, frame / 4u, way);
        at(frame * 2u, way);
        rt_sky_axis_step(slow, 9u, frame * 2u, way);
    }
    return ok && expect(fast.held && slow.held && std::fabs(fast.way[0] - slow.way[0]) < 1e-6f, "the same at 30 and at 240 pictures a second");
}

// The traced water's time: it went nowhere, set by nothing, until a live run's judge told it (W5b).
bool the_water_goes_by_the_stages_time() {
    bool ok = true;
    const auto close = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
    ok &= expect(close(rt_stage_seconds(59u, 60u, 1.0f), 1.0f), "sixty steps: one second");
    ok &= expect(close(rt_stage_seconds(60u, 61u, 0.25f), 1.0f + 0.25f / 60.0f), "a picture between two steps: its share of the step");
    ok &= expect(close(rt_stage_seconds(60u, 64u, 0.5f), 62.0f / 60.0f), "four steps in a frame: all of them gone through");
    ok &= expect(rt_stage_seconds(60u, 60u, 0.0f) == rt_stage_seconds(60u, 60u, 1.0f), "a held world: the water stands");
    ok &= expect(close(rt_stage_seconds(9000u, 0u, 0.3f), 0.0f) && close(rt_stage_seconds(9000u, 6u, 0.3f), 0.1f), "a new stage: from its own start");
    ok &= expect(close(rt_stage_seconds(3600u * 60u - 1u, 3600u * 60u, 1.0f), 0.0f), "an hour: round again");
    ok &= expect(std::fmod(3600.0f, water::kFallFlowPeriod) == 0.0f, "and the falls' periods end there");
    return ok;
}

// The histories' length factor from the real time between frames (C2): the frame rate over 60, 0.5 to 4, from a mean
// that a pause or a hitch does not move.
bool the_histories_hold_their_seconds_at_any_rate() {
    bool ok = true;
    const auto settle = [](float interval) {
        float mean = 0.0f;
        for (int i = 0; i < 200; ++i) {
            mean = rt_frame_interval_mean(mean, interval);
        }
        return mean;
    };
    const auto close = [](float a, float b) { return std::fabs(a - b) <= 1e-3f * std::max(1.0f, std::fabs(b)); };
    ok &= expect(rt_history_scale_of(0.0f) == 1.0f, "no mean known: 1");
    // A history of n frames gives each new one 1 / n; n scaled by the rate, that is 1 - exp(-dt / tau) at tau = 32 / 60 s, and what
    // is left of an old light after half a second is the same at any rate.
    for (const float rate : {30.0f, 60.0f, 120.0f, 240.0f}) {
        const float n = 32.0f * rt_history_scale_of(1.0f / rate), by_time = 1.0f - std::exp(-60.0f / (32.0f * rate));
        ok &= expect(std::fabs(1.0f / n / by_time - 1.0f) < 0.04f && std::fabs(std::pow(1.0f - 1.0f / n, 0.5f * rate) - std::exp(-0.5f * 60.0f / 32.0f)) < 0.02f,
                     "an old light goes as fast at any frame rate");
    }
    ok &= expect(close(rt_history_scale_of(settle(1.0f / 60.0f)), 1.0f), "60 frames a second: 1");
    ok &= expect(close(rt_history_scale_of(settle(1.0f / 120.0f)), 2.0f), "120: 2");
    ok &= expect(close(rt_history_scale_of(settle(1.0f / 240.0f)), 4.0f), "240: 4");
    ok &= expect(close(rt_history_scale_of(settle(1.0f / 30.0f)), 0.5f), "30: a half");
    ok &= expect(close(rt_history_scale_of(settle(1.0f / 500.0f)), 4.0f), "500: held at 4");
    ok &= expect(close(rt_history_scale_of(settle(1.0f / 10.0f)), 0.5f), "10: held at a half");
    const float at_120 = settle(1.0f / 120.0f);
    ok &= expect(rt_frame_interval_mean(at_120, 2.0f) == at_120, "a two-second pause does not move the mean");
    ok &= expect(rt_frame_interval_mean(at_120, 0.0f) == at_120 && rt_frame_interval_mean(at_120, -1.0f) == at_120,
                 "nor an interval of none");
    const float one_slow = rt_frame_interval_mean(at_120, 1.0f / 30.0f);
    ok &= expect(std::fabs(one_slow - (at_120 + 0.1f * (1.0f / 30.0f - at_120))) < 1e-6f && rt_history_scale_of(one_slow) > 1.5f,
                 "one slow frame moves the mean a tenth of the way, not all of it");
    ok &= expect(close(rt_frame_interval_mean(0.0f, 1.0f / 144.0f), 1.0f / 144.0f), "the first interval is the mean");
    return ok;
}

// The camera's move both ways (C1): eye_from_before carries a point the frame before saw into this frame's eye space,
// before_from_eye a point of this frame back to where the frame before's eye saw it, and the frame's g_before (the
// passes that reproject by the camera: rt_surface, rt_reflect_time, rt_lights, rt_volume, rt_rr_guides) is the latter.
// The stencil-zero form drawn over the player's own depth passes where equal (C5): LESS to LEQUAL, GREATER to GEQUAL,
// every other test kept, and a state with no depth test as it was.
static_assert(rt_zero_depth_func(1u << 10u | 1u << 11u | 1u << 17u) == (1u << 10u | 3u << 11u | 1u << 17u));
static_assert(rt_zero_depth_func(1u << 10u | 4u << 11u) == (1u << 10u | 6u << 11u));
static_assert(rt_zero_depth_func(1u << 10u | 3u << 11u) == (1u << 10u | 3u << 11u));
static_assert(rt_zero_depth_func(1u << 10u | 7u << 11u) == (1u << 10u | 7u << 11u));
static_assert(rt_zero_depth_func(1u << 17u) == 1u << 17u);
// A blended prop's solid form: no blend, marked the renderer's, every other bit kept; a solid's the same but the mark.
static_assert(rt_solid_state(0x00035051u) == (0x00035000u | kStateTracedSolid));
static_assert(rt_solid_state(0x00035000u) == (0x00035000u | kStateTracedSolid));
// A goo's hull drawn by its far wall is its near side; a blended one, one drawn by both sides and one by its near side stay.
static_assert(rt_near_side(0x00035000u) == 0x0002D000u && rt_near_side(0x00035051u) == 0x00035051u);
static_assert(rt_near_side(0x0002D000u) == 0x0002D000u && rt_near_side(0x00025000u) == 0x00025000u);
static_assert((kStateTracedSolid & ~kStateRendererBits) == 0u && stencil_state(rt_solid_state(0x00035051u)).enabled == stencil_state(0x00035000u).enabled);

bool the_frame_before_is_found_from_this_frames_eye() {
    bool ok = true;
    // Two views turned about two axes and moved (no term 0 or 1): the eye from the world.
    const auto view = [](float a, float b, float x, float y, float z) {
        const float ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
        const float r[3][3] = {{ca, 0.0f, -sa}, {sa * sb, cb, ca * sb}, {sa * cb, -sb, ca * cb}};
        const float eye[3] = {x, y, z};
        Affine34 v{};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                v[static_cast<std::size_t>(i * 4 + j)] = r[i][j];
            }
            v[static_cast<std::size_t>(i * 4 + 3)] = -(r[i][0] * eye[0] + r[i][1] * eye[1] + r[i][2] * eye[2]);
        }
        return v;
    };
    const auto apply = [](const Affine34& m, const std::array<float, 3>& p) {
        std::array<float, 3> q{};
        for (int i = 0; i < 3; ++i) {
            q[static_cast<std::size_t>(i)] = m[static_cast<std::size_t>(i * 4)] * p[0] + m[static_cast<std::size_t>(i * 4 + 1)] * p[1] +
                                             m[static_cast<std::size_t>(i * 4 + 2)] * p[2] + m[static_cast<std::size_t>(i * 4 + 3)];
        }
        return q;
    };
    const auto close_to = [](const std::array<float, 3>& a, const std::array<float, 3>& b, float most) {
        return std::fabs(a[0] - b[0]) <= most && std::fabs(a[1] - b[1]) <= most && std::fabs(a[2] - b[2]) <= most;
    };
    const Affine34 before = view(0.7f, 0.4f, 120.0f, 40.0f, -300.0f);
    const Affine34 now = view(0.78f, 0.35f, 131.0f, 38.5f, -287.0f);  // turned 0.08 and 0.05 radians, moved 17 units
    const RtEyeMotion motion = rt_eye_motion(now, before, true);
    const Affine34 round = affine_multiply(motion.before_from_eye, motion.eye_from_before);
    const Affine34 id = affine_identity();
    float most = 0.0f;
    for (std::size_t i = 0; i < 12u; ++i) {
        most = std::max(most, std::fabs(round[i] - id[i]));
    }
    ok &= expect(most <= 1e-4f, "before_from_eye times eye_from_before is the identity");
    const std::array<float, 3> world_point = {80.0f, 55.0f, -420.0f};
    const std::array<float, 3> seen_now = apply(now, world_point), seen_before = apply(before, world_point);
    ok &= expect(close_to(apply(motion.before_from_eye, seen_now), seen_before, 1e-3f),
                 "before_from_eye takes this frame's point to where the frame before's eye saw it");
    ok &= expect(close_to(apply(motion.eye_from_before, seen_before), seen_now, 1e-3f),
                 "eye_from_before takes the frame before's point to this frame's eye");
    ok &= expect(!close_to(apply(motion.eye_from_before, seen_now), seen_before, 1.0f),
                 "and the two are not the same matrix under a real move (the fault C1 was)");
    const RtEyeMotion unknown = rt_eye_motion(now, before, false);
    ok &= expect(unknown.before_from_eye == id && unknown.eye_from_before == id, "no frame before known: both the identity");

    // The frame's g_before is before_from_eye.
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    ++world.frame_index;
    RtFrameInput in = world.input();
    const RtAllocate inner = in.allocate;
    RtFrameConstants* constants = nullptr;
    in.allocate = [&](std::size_t bytes, std::size_t alignment) {
        const RtUpload up = inner(bytes, alignment);
        if (constants == nullptr && bytes == kRtFrameConstantBytes) {
            constants = static_cast<RtFrameConstants*>(up.cpu);
        }
        return up;
    };
    std::memcpy(in.eye_from_before, motion.eye_from_before.data(), sizeof(in.eye_from_before));
    std::memcpy(in.before_from_eye, motion.before_from_eye.data(), sizeof(in.before_from_eye));
    const RtFrameReport report = walk.frame(in);
    ok &= expect(report.factor && constants != nullptr, "a frame with its constants");
    if (constants != nullptr) {
        ok &= expect(std::memcmp(constants->before, motion.before_from_eye.data(), sizeof(constants->before)) == 0,
                     "the frame's g_before is the frame before's eye from this frame's");
    }
    walk.stop();
    return ok;
}

// The radiance cache's cells age only while the view moves (frame constants g_sharc.y bit 2, rt_sharc.hlsl
// sharc_resolve): a paused game, a held calibration picture or a still camera keeps every cell a second on; a moving
// view, a cut or the first frame ages them.
bool the_cache_ages_only_while_the_view_moves() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    const auto frame = [&](bool held, bool cut) -> std::uint32_t {
        ++world.frame_index;
        RtFrameInput in = world.input();
        const RtAllocate inner = in.allocate;
        RtFrameConstants* constants = nullptr;
        in.allocate = [&](std::size_t bytes, std::size_t alignment) {
            const RtUpload up = inner(bytes, alignment);
            if (constants == nullptr && bytes == kRtFrameConstantBytes) {
                constants = static_cast<RtFrameConstants*>(up.cpu);  // the frame's own, the walk's first of that size
            }
            return up;
        };
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) {
                in.eye_from_before[r][c] = (r == c ? 1.0f : 0.0f) + (!held && r == 0 && c == 3 ? 5.0f : 0.0f);
            }
        }
        in.cut = cut;
        const RtFrameReport report = walk.frame(in);
        ok &= expect(report.factor && constants != nullptr, "a frame with its constants");
        return constants != nullptr ? constants->sharc[1] : 0u;
    };
    const std::uint32_t first = frame(true, false);
    ok &= expect((first & 1u) != 0u, "the cache is there");
    ok &= expect((first & 4u) != 0u, "the first frame (no history) ages the cells");
    ok &= expect((frame(true, false) & 4u) == 0u, "a held view does not age them");
    ok &= expect((frame(true, false) & 4u) == 0u, "nor the next held frame (a paused game)");
    ok &= expect((frame(false, false) & 4u) != 0u, "a moving view ages them");
    ok &= expect((frame(true, true) & 4u) != 0u, "a cut ages them, the view held or not");
    ok &= expect((frame(true, false) & 4u) == 0u, "held again: they keep");
    walk.stop();
    return ok;
}

// What a mirror's ray meets is lit in a pass of its own, in the order a pass between them makes (rt_hit_record.hlsli): the three run one after another,
// the order is over the very threads of the pass that takes it, whatever the picture's size (each thread it leaves out would show the ray of
// another), and its image holds the threads past the picture's edge. The mirrors' rays alone go by half the width where half the pixels have one, their
// light by the pixel; the bounce's rays, their order and their light all go by the threads that cast them.
bool what_a_ray_meets_is_lit_apart() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    RtPlanInput all = traced();
    all.lamps = all.lines = all.indirect = all.reflect = all.clear = all.volume = true;
    for (const bool guides : {false, true}) {
        all.guides = guides;
        const RtPlan plan = rt_plan(all);
        const RtSchedule schedule = rt_schedule(plan);
        const auto level = [&](RtShader shader, RtRes writes) {
            for (std::uint32_t n = 0; n < schedule.count; ++n) {
                if (kRtNodes[schedule.nodes[n]].shader == shader && kRtNodes[schedule.nodes[n]].writes[0] == writes) {
                    return static_cast<int>(schedule.level[n]);
                }
            }
            return -1;
        };
        const int cast = level(RtShader::ReflectTrace, RtRes::ReflectHits), sorted = level(RtShader::HitOrder, RtRes::ReflectOrder), lit = level(RtShader::Reflect, RtRes::ReflectRaw);
        ok &= expect(cast >= 0 && cast < sorted && sorted < lit, "the mirrors' rays, their order, their light");
        const int sent = level(RtShader::IndirectTrace, RtRes::IndirectHits), sent_sorted = level(RtShader::HitOrder, RtRes::IndirectOrder),
                  bounced = level(RtShader::Indirect, RtRes::GiReservoirs);
        ok &= expect(sent >= 0 && sent < sent_sorted && sent_sorted < bounced, "the bounce's rays, their order, their light");
    }
    ok &= expect(rt_res_info(RtRes::ReflectHits).format == rt::ImageFormat::Rgba32ui && !rt_res_info(RtRes::ReflectHits).history &&
                     rt_res_info(RtRes::ReflectOrder).format == rt::ImageFormat::R32ui && rt_res_info(RtRes::ReflectOrder).size == RtSize::Blocks,
                 "four whole words a ray, and an order as wide as the groups are");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    const unsigned sizes[][2] = {{640u, 360u}, {2560u, 1440u}, {1283u, 721u}, {9u, 7u}, {264u, 33u}};
    for (const auto& size : sizes) {
        for (const std::uint32_t parts : {kRtPartsLow, kRtPartsMedium, kRtPartsHigh, kRtPartsUltra}) {
            ++world.frame_index;
            RtFrameInput in = world.input();
            in.width = size[0];
            in.height = size[1];
            in.parts = parts;
            std::vector<RtUpload> uploads;
            const RtAllocate inner = in.allocate;
            in.allocate = [&uploads, inner](std::size_t bytes, std::size_t alignment) {
                uploads.push_back(inner(bytes, alignment));
                return uploads.back();
            };
            const auto passes = [](RtShader shader) { return rt::fake::log().shader_passes[static_cast<unsigned>(shader)]; };
            const std::uint32_t before[] = {passes(RtShader::IndirectTrace), passes(RtShader::Indirect), passes(RtShader::IndirectSky), passes(RtShader::HitOrder)};
            const RtFrameReport report = walk.frame(in);
            ok &= expect(report.refused == 0u, "every pass is recorded");
            const std::uint32_t bounces = rt_light_bounces(parts) ? 1u : 0u;
            ok &= expect(passes(RtShader::IndirectTrace) == before[0] + bounces && passes(RtShader::Indirect) == before[1] + bounces &&
                             passes(RtShader::IndirectSky) == before[2] + 1u - bounces && passes(RtShader::HitOrder) == before[3] + 1u + bounces,
                         "the bounce in three passes, Low's sky light in one");
            const auto groups = [](RtShader shader) { return rt::fake::log().shader_groups[static_cast<unsigned>(shader)]; };
            const unsigned* lit = groups(RtShader::Reflect);
            const unsigned* sorted = groups(RtShader::HitOrder);
            const unsigned* cast = groups(RtShader::ReflectTrace);
            ok &= expect(lit[0] == (size[0] + 7u) / 8u && lit[1] == (size[1] + 7u) / 8u, "a thread a pixel lights them");
            const unsigned across = rt_half_rays(parts, 3u, false) || rt_half_wide_lobes(parts, false) ? (size[0] + 1u) / 2u : size[0];
            ok &= expect(cast[0] == (across + 7u) / 8u && cast[1] == lit[1], "a thread a pixel, or a pair of them, casts them");
            const unsigned every = !rt_half_rays(parts, 2u, false) ? 1u : rt_quarter_bounce(parts, false) ? 4u : 2u;
            const unsigned* bounced = groups(bounces != 0u ? RtShader::Indirect : RtShader::IndirectSky);
            const unsigned* sent = groups(bounces != 0u ? RtShader::IndirectTrace : RtShader::IndirectSky);
            ok &= expect(sent[0] == ((size[0] + every - 1u) / every + 7u) / 8u && sent[1] == lit[1] && bounced[0] == sent[0] && bounced[1] == sent[1],
                         "the bounce's light by the threads that cast its rays");
            // The last order recorded is one of the two; each is told the threads of the pass that takes it.
            const auto squares = [&](const unsigned* of) { return sorted[0] == (of[0] + 3u) / 4u && sorted[1] == (of[1] + 3u) / 4u; };
            ok &= expect(squares(lit) || (bounces != 0u && squares(bounced)), "a group sorts a square of 32");
            const auto told = [&](const unsigned* of) {
                return std::any_of(uploads.begin(), uploads.end(), [&](const RtUpload& up) {
                    RtPassConstants pc{};
                    if (up.cpu != nullptr) {
                        std::memcpy(&pc, up.cpu, sizeof(pc));
                    }
                    return up.cpu != nullptr && pc.pass[0] == 0u && pc.pass[1] == of[0] * 8u && pc.pass[2] == of[1] * 8u && pc.pass[3] == 0u;
                });
            };
            ok &= expect(told(lit) && (bounces == 0u || told(bounced)), "each order is told the threads it is for");
        }
    }
    walk.stop();
    return ok;
}

// Every reader of the walk before's light (the gather and the reflections, which take what the screen showed) is told it is there only where the walk before
// ran the pass that keeps it: never after a frame without it, whose image is an older frame's. Planted by the walks below: a refused pass, the references, a
// cut, a new size, a new device.
bool the_light_shown_is_read_from_the_frame_before_alone() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    struct Reader {
        RtShader shader;
        unsigned word;
        std::uint32_t bit;
    };
    const Reader readers[] = {{RtShader::Indirect, 2u, 2u}, {RtShader::Reflect, 2u, 1u},
                              // The water's filter and the air's, which run on a frame with either alone.
                              {RtShader::ClearTime, 3u, 1u}, {RtShader::Volume, 2u, 1u}};
    struct Told {
        std::uint32_t ran = 0u, history = 0u;  // of the readers, by bit
    };
    const auto frame = [&](const std::function<void(RtFrameInput&)>& change) {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.parts = kRtPartsHigh;
        change(in);
        std::vector<RtUpload> uploads;
        const RtAllocate inner = in.allocate;
        in.allocate = [&uploads, inner](std::size_t bytes, std::size_t alignment) {
            uploads.push_back(inner(bytes, alignment));
            return uploads.back();
        };
        std::uint32_t before[std::size(readers)];
        for (std::size_t r = 0; r < std::size(readers); ++r) {
            before[r] = rt::fake::log().shader_passes[static_cast<unsigned>(readers[r].shader)];
        }
        (void)walk.frame(in);
        Told told;
        for (std::size_t r = 0; r < std::size(readers); ++r) {
            const unsigned shader = static_cast<unsigned>(readers[r].shader);
            if (rt::fake::log().shader_passes[shader] != before[r] + 1u) {
                continue;
            }
            told.ran |= 1u << r;
            for (const RtUpload& up : uploads) {
                if (up.cpu != nullptr && up.gpu == rt::fake::log().shader_pass_constants[shader]) {
                    RtPassConstants pc{};
                    std::memcpy(&pc, up.cpu, sizeof(pc));
                    told.history |= (pc.pass[readers[r].word] & readers[r].bit) != 0u ? 1u << r : 0u;
                }
            }
        }
        return told;
    };
    constexpr std::uint32_t kAll = 3u;
    const auto plain = [](RtFrameInput&) {};
    const auto there = [](const Told& t) { return t.ran == kAll && t.history == kAll; };
    const auto none = [](const Told& t) { return t.ran == kAll && t.history == 0u; };
    ok &= expect(none(frame(plain)), "the first frame has nothing before it");
    ok &= expect(there(frame(plain)), "the next reads it");
    // Frames that ran none of it, each with a surface of its own: the references.
    const std::pair<const char*, std::function<void(RtFrameInput&)>> without[] = {
        {"the reference", [](RtFrameInput& in) { in.reference = true; }},
        {"the path tracer", [](RtFrameInput& in) { in.paths = true; }},
    };
    for (const auto& [name, change] : without) {
        ok &= expect(frame(change).ran == 0u, (std::string(name) + " runs none of the readers").c_str());
        ok &= expect(none(frame(plain)), (std::string(name) + ": the frame after it starts again").c_str());
        ok &= expect(there(frame(plain)), (std::string(name) + ": and the one after that reads it").c_str());
    }
    const auto raw = [](RtFrameInput& in) { in.guides = true; };
    ok &= expect(none(frame(raw)) && there(frame(raw)) && none(frame(plain)) && there(frame(plain)), "another denoiser starts again, once");
    // The pass that keeps it refused, every other pass as before (so the walk keeps its history): the picture is an older frame's.
    const std::pair<RtShader, std::function<void(RtFrameInput&)>> keeps[] = {{RtShader::RawHold, raw}, {RtShader::ReflectOut, plain}};
    for (const auto& [pass, kind] : keeps) {
        (void)frame(kind);
        ok &= expect(there(frame(kind)), "the picture is there");
        rt::fake::log().refuse_shader = static_cast<unsigned>(pass);
        (void)frame(kind);
        ok &= expect(none(frame(kind)), "that pass refused, none is read: the radiance cache answers");
        rt::fake::log().refuse_shader = ~0u;
        ok &= expect(none(frame(kind)) && there(frame(kind)), "then it is there again");
    }
    // The first water or glass, and the first beam of light in the air, make images of their own: the rest of the picture keeps its history.
    const auto water = [](RtFrameInput& in) { in.clear = true; };
    const auto beam = [](RtFrameInput& in) { in.air = 1.0f; };
    constexpr std::uint32_t kWater = 4u, kAir = 8u;
    const auto told = [](const Told& t, std::uint32_t ran, std::uint32_t history) { return t.ran == ran && t.history == history; };
    ok &= expect(told(frame(water), kAll | kWater, kAll), "the first water in view leaves the picture its history, and has none of its own");
    ok &= expect(told(frame(water), kAll | kWater, kAll | kWater), "then it has its own");
    ok &= expect(there(frame(plain)) && told(frame(water), kAll | kWater, kAll), "gone and come again, it starts again alone");
    ok &= expect(told(frame(beam), kAll | kAir, kAll) && told(frame(beam), kAll | kAir, kAll | kAir), "and so does the first light in the air");
    ok &= expect(there(frame(plain)), "the picture's own is there throughout");
    ok &= expect(none(frame([](RtFrameInput& in) { in.cut = true; })), "a cut starts it again");
    ok &= expect(there(frame(plain)), "once");
    const auto larger = [](RtFrameInput& in) { in.width = 1280u; in.height = 720u; };
    ok &= expect(none(frame(larger)) && there(frame(larger)), "another size starts it again, once");
    walk.stop();
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts on the next device");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    ok &= expect(none(frame(plain)) && there(frame(plain)), "a new device has nothing before it, then its own");
    walk.stop();
    return ok;
}

// The sky's and the background's groups cost the pass that holds the raw signals one read (rt_surface_groups.hlsli): the surface pass says of each 8 x 8 pixels
// when they last showed a surface, in an image that outlives the frame, and that pass reads it at t36. It may leave a group only once it ran in the two walks
// before, in these images: each image of a pair then holds what an empty pixel has. Planted by the walks below: the first ones, a refused pass, a new size.
bool the_skys_groups_are_left() {
    bool ok = true;
    unsigned readers = 0u;
    for (const RtNode& node : kRtNodes) {
        const bool reads = node.reads[rt::kPassReads] == RtRes::SurfaceGroups, asked = node.shader == RtShader::RawHold;
        const bool writes = std::count(std::begin(node.writes), std::end(node.writes), RtRes::SurfaceGroups) != 0;
        readers += reads ? 1u : 0u;
        ok &= expect(reads == asked && !(reads && rt_optional_read(node, RtRes::SurfaceGroups)), node.name);
        ok &= expect(writes == (node.shader == RtShader::Surface && !node.clear), "the opaque surfaces' pass says which groups show one");
    }
    ok &= expect(readers == 1u, "the pass that holds the raw signals");
    const RtResInfo& info = rt_res_info(RtRes::SurfaceGroups);
    ok &= expect(info.size == RtSize::Groups && info.format == rt::ImageFormat::R32ui && !info.history && rt_res_kept(RtRes::SurfaceGroups), "a word a group, kept from frame to frame");

    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    constexpr RtShader kPasses[] = {RtShader::RawHold};
    // Whether it ran in the next frame, and whether it was told that it may leave a group (g_pass.y).
    const auto frame = [&](std::uint32_t parts, bool raw, unsigned less = 0u) {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.parts = parts;
        in.guides = raw;
        in.width -= less;
        std::vector<RtUpload> uploads;
        const RtAllocate inner = in.allocate;
        in.allocate = [&uploads, inner](std::size_t bytes, std::size_t alignment) {
            uploads.push_back(inner(bytes, alignment));
            return uploads.back();
        };
        std::uint32_t before[std::size(kPasses)];
        for (std::size_t p = 0; p < std::size(kPasses); ++p) {
            before[p] = rt::fake::log().shader_passes[static_cast<unsigned>(kPasses[p])];
        }
        (void)walk.frame(in);
        std::pair<std::uint32_t, std::uint32_t> ran{0u, 0u};
        for (std::size_t p = 0; p < std::size(kPasses); ++p) {
            const unsigned index = static_cast<unsigned>(kPasses[p]);
            if (rt::fake::log().shader_passes[index] != before[p] + 1u) {
                continue;
            }
            ran.first |= 1u << p;
            for (const RtUpload& up : uploads) {
                if (up.cpu != nullptr && up.gpu == rt::fake::log().shader_pass_constants[index]) {
                    RtPassConstants pc{};
                    std::memcpy(&pc, up.cpu, sizeof(pc));
                    ran.second |= pc.pass[1] == 1u ? 1u << p : 0u;
                }
            }
        }
        return ran;
    };
    using Ran = std::pair<std::uint32_t, std::uint32_t>;
    const auto twice_then = [&](std::uint32_t parts, bool raw, const char* why) {
        const Ran first = frame(parts, raw), second = frame(parts, raw), third = frame(parts, raw);
        return expect(first == Ran{1u, 0u} && second == Ran{1u, 0u} && third == Ran{1u, 1u}, why);
    };
    ok &= twice_then(kRtPartsHigh, true, "the first two frames empty both images of each pair; from the third on the groups are left");
    ok &= expect(frame(kRtPartsHigh, false) == Ran{0u, 0u} && frame(kRtPartsHigh, false) == Ran{0u, 0u}, "the built-in denoiser's frame has no such pass");
    ok &= twice_then(kRtPartsHigh, true, "after it, two whole frames first");
    rt::fake::log().refuse_shader = static_cast<unsigned>(RtShader::RawHold);
    (void)frame(kRtPartsHigh, true);
    rt::fake::log().refuse_shader = ~0u;
    ok &= twice_then(kRtPartsHigh, true, "a frame without that pass emptied nothing");
    ok &= expect(frame(kRtPartsHigh, true, 8u) == Ran{1u, 0u} && frame(kRtPartsHigh, true, 8u) == Ran{1u, 0u} && frame(kRtPartsHigh, true, 8u) == Ran{1u, 1u},
                 "a new size of the picture: two whole frames first");
    walk.stop();
    return ok;
}

// Two denoisers, two plans. An outside denoiser's takes the signals raw (RtPlan::raw): no pass that reads a denoised picture, none of the built-in one's; the raw nodes stand
// in for the composite's, one for one, and its guides come after. The built-in one's takes them packed and denoised: none of the raw nodes, and no raw signal in a composite.
// Without either nothing is traced. The whole plan with every part on is at most twenty-five passes (the mirrors one and the bounce one, whose rays and their order have
// passes of their own: rt_hit_record.hlsli) but for the clear layer's filter. Planted: the path-traced reference's plan, whose composite takes its means as denoised pictures.
bool each_denoiser_has_its_plan() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    RtWalk started;
    ok &= expect(started.start(nullptr, nullptr), "the walk starts");
    const auto takes_denoised = [](const RtPlan& plan) { return planned(plan, [](const RtNode& node) { return rt_takes_denoised(node); }).first; };
    const auto of_raw = [](const RtPlan& plan) { return planned(plan, [](const RtNode& node) { return node.raw; }).first; };
    const auto of_built_in = [](const RtPlan& plan) { return planned(plan, [](const RtNode& node) { return node.denoised; }).first; };
    for (unsigned mix = 0u; mix < 64u; ++mix) {
        RtPlanInput in = traced();
        in.sun = (mix & 1u) != 0u, in.lamps = (mix & 2u) != 0u, in.indirect = (mix & 4u) != 0u;
        in.reflect = (mix & 8u) != 0u, in.clear = (mix & 16u) != 0u, in.volume = (mix & 32u) != 0u;
        const RtPlan built_in = rt_plan(in);
        in.guides = true;
        const RtPlan outside = rt_plan(in);
        in.denoiser = false;
        const RtPlan without = rt_plan(in);
        in.guides = false;
        const RtPlan none = rt_plan(in);
        in.paths = true;
        const RtPlan paths = rt_plan(in);
        const bool signals = in.lamps || in.indirect || in.reflect;
        ok &= expect(outside.raw && !outside.denoised && takes_denoised(outside) == 0u && of_built_in(outside) == 0u && of_raw(outside) == (signals ? 3u : 2u),
                     "an outside denoiser's plan takes the signals raw");
        ok &= expect(built_in.denoised && !built_in.raw && !built_in.guides && of_raw(built_in) == 0u && takes_denoised(built_in) == 2u && of_built_in(built_in) == (in.sun ? 4u : 2u),
                     "the built-in one's takes them denoised");
        ok &= expect(without.count == outside.count, "the outside one's needs no plug-in");
        ok &= expect(none.count == 0u && none.why != nullptr, "without a denoiser nothing is traced");
        ok &= expect(paths.count != 0u && takes_denoised(paths) != 0u && of_built_in(paths) == 0u, "the path-traced reference needs none, and its means stand in for the denoised pictures");
        for (const RtPlan* const plan : {&built_in, &outside}) {
            const std::uint32_t own = planned(*plan, [](const RtNode& node) {
                return !(node.shader == RtShader::ClearTime ||
                         node.shader == RtShader::ReflectTrace || node.shader == RtShader::IndirectTrace || node.shader == RtShader::HitOrder);
            }).first;
            ok &= expect(own <= 25u, "at most twenty-five passes");
            for (const RtShader shader : {RtShader::ReflectOut, RtShader::Apply}) {
                ok &= expect(planned(*plan, [shader](const RtNode& node) { return node.shader == shader; }).first == 1u, "the specular picture and the composite once");
            }
        }
    }
    return ok;
}

// An outside denoiser's guides (DLSS Ray Reconstruction): the guides pass and its six images only while one asks, after
// the reflections' rays; the report hands the four the denoiser reads.
bool the_guides_are_made_when_asked() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    {
        RtWalk started;
        ok &= expect(started.start(nullptr, nullptr), "the walk starts");
        RtPlanInput plan_in = traced();
        plan_in.indirect = plan_in.reflect = true;
        const RtPlan without = rt_plan(plan_in);
        plan_in.guides = true;
        const RtPlan with = rt_plan(plan_in);
        std::uint32_t at_guides = ~0u, at_rays = ~0u, guides_count = 0u, raw_count = 0u;
        for (std::uint32_t n = 0; n < with.count; ++n) {
            const RtNode& node = kRtNodes[with.nodes[n]];
            at_guides = node.shader == RtShader::RrGuides ? n : at_guides;
            at_rays = node.shader == RtShader::Reflect ? n : at_rays;
            guides_count += node.shader == RtShader::RrGuides ? 1u : 0u;
            raw_count += node.guides ? 1u : 0u;
        }
        ok &= expect(with.guides && guides_count == 1u && raw_count == 1u && !without.guides && at_rays < at_guides, "asked: one guides pass, after the reflections");
        plan_in.reference = true;
        ok &= expect(!rt_plan(plan_in).guides, "the reference makes none");
    }
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    ++world.frame_index;
    const RtFrameReport plain = walk.frame(world.input());
    ok &= expect(plain.factor && !plain.guides && walk.image(RtRes::RrDiffuse) == rt::kNoImage, "not asked: no guides, no images");
    ++world.frame_index;
    RtFrameInput in = world.input();
    in.guides = true;
    const RtFrameReport asked = walk.frame(in);
    bool all = asked.guides;
    for (void* texture : asked.guide_textures) {
        all = all && texture != nullptr;
    }
    ok &= expect(asked.factor && all && walk.image(RtRes::RrSpecularMotion) != rt::kNoImage, "asked: the six guides handed over");
    ok &= expect(asked.guide_roughness == nullptr && walk.image(RtRes::RrRoughness) == rt::kNoImage, "with the roughness in the normal's a, none apart");
    // MetalFX's form: the roughness apart and no reflection's motion; the fifth image is the mask of what it leaves alone.
    ++world.frame_index;
    in = world.input();
    in.guides = true;
    in.guide_form.roughness_apart = true;
    const RtFrameReport apart = walk.frame(in);
    bool four = apart.guides && apart.guide_roughness != nullptr;
    for (int g = 0; g < 6; ++g) {
        four = four && (apart.guide_textures[g] != nullptr) == (g < 5);
    }
    ok &= expect(apart.factor && four && walk.image(RtRes::RrRoughness) != rt::kNoImage, "the roughness apart: five guides and the mask handed over");
    ok &= expect(walk.image(RtRes::RrSpecularMotion) == rt::kNoImage, "and no image for what such a denoiser does not take");
    ++world.frame_index;
    in = world.input();
    in.guides = true;
    const RtFrameReport again = walk.frame(in);
    ok &= expect(again.guides && again.guide_textures[5] != nullptr && again.guide_roughness == nullptr, "and back to the six");
    ++world.frame_index;
    const RtFrameReport after = walk.frame(world.input());
    ok &= expect(!after.guides && walk.image(RtRes::RrDiffuse) == rt::kNoImage, "no longer asked: its images go");
    walk.stop();
    return ok;
}

// The open sky's albedo for an outside denoiser is what stands in the finished picture there (rt_light_boundary.hlsl): the way to light
// writes into the frame's own guide, which is handed over again as it was. A frame without guides binds none.
bool the_open_sky_is_its_own_albedo() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    for (const bool asked : {true, false, true}) {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.guides = asked;
        const RtFrameReport report = walk.frame(in);
        ok &= expect(report.factor && report.guides == asked, "the frame is traced");
        std::vector<RtUpload> uploads;
        RtLightInput light;
        light.commands = in.commands;
        light.descriptors = in.descriptors;
        light.frame_slot = in.frame_slot;
        light.frame_index = in.frame_index;
        light.scene.picture.texture = &world.depth;
        light.scene.width = light.scene.image_width = light.scene.output_width = in.width;
        light.scene.height = light.scene.image_height = light.scene.output_height = in.height;
        light.allocate = [&uploads, inner = in.allocate](std::size_t bytes, std::size_t alignment) {
            uploads.push_back(inner(bytes, alignment));
            return uploads.back();
        };
        rt::DenoiseGuides guides;
        guides.diffuse_albedo = report.guide_textures[0];
        ok &= expect(walk.light_to_denoiser(light, guides) && guides.light != nullptr && uploads.size() == 1u, "the picture goes to light");
        RtPassConstants pc{};
        std::memcpy(&pc, uploads.front().cpu, sizeof(pc));
        ok &= expect(((pc.pass[1] & 8u) != 0u) == asked, "the albedo is bound where this frame made one");
        ok &= expect(guides.diffuse_albedo == report.guide_textures[0], "and is handed over as it was");
    }
    walk.stop();
    return ok;
}

// The denoised pictures are the built-in denoiser's and the path-traced reference's: a frame for another denoiser holds none.
bool the_denoised_pictures_are_held_by_who_makes_them() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    for (const unsigned kind : {0u, 0u, 1u, 1u, 2u, 0u}) {  // plain, for another denoiser, the reference
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.guides = kind == 1u;
        in.paths = kind == 2u;
        const RtFrameReport report = walk.frame(in);
        ok &= expect(report.factor && report.refused == 0u && report.guides == (kind == 1u), "every pass is recorded");
        for (const RtRes picture : {RtRes::SunOut, RtRes::DiffuseOut, RtRes::SpecularOut}) {
            ok &= expect((walk.image(picture) != rt::kNoImage) == (kind != 1u), "a denoised picture is held by the plan that makes it alone");
        }
    }
    walk.stop();
    return ok;
}

// The signals' measure and views (--diagnostics rt-signals, rt-signal-*) cost nothing where nobody asked: no plan, real-time,
// reference or path-traced, holds a pass of theirs. Asked: one a signal whose own passes run, after the composite they
// may draw over; one shown alone plans itself alone.
bool the_signals_are_measured_only_when_asked() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    RtWalk started;  // active needs a started tracer
    ok &= expect(started.start(nullptr, nullptr), "the walk starts");
    const auto steps = [](const RtPlan& plan) {
        std::uint32_t found = 0u;
        bool composed = false;
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            const RtNode& node = kRtNodes[plan.nodes[n]];
            composed = composed || node.shader == RtShader::Apply;
            if (rt_shows_signal(node)) {
                found |= composed ? 1u << node.step : 1u;  // bit 0: one before the composite
            }
        }
        return found;
    };
    for (std::uint32_t mode = 0u; mode < 3u; ++mode) {
        RtPlanInput in = traced();
        in.lamps = in.lines = in.indirect = in.reflect = in.clear = in.volume = true;
        in.reference = mode == 1u;
        in.paths = mode == 2u;
        ok &= expect(rt_plan(in).count != 0u && steps(rt_plan(in)) == 0u, "not asked: no pass of theirs in any plan");
        in.signals = true;
        ok &= expect(steps(rt_plan(in)) == (mode == 0u ? 0x1BEu : 0u), "asked: every signal of the real-time graph, after the composite");
    }
    RtPlanInput in = traced();
    in.sun = false;
    in.signals = true;
    ok &= expect(steps(rt_plan(in)) == 0u, "no signal runs: none is measured");
    in.reflect = true;
    in.signals = false;
    in.signal = 4u;
    ok &= expect(steps(rt_plan(in)) == 1u << 4u, "the reflections shown: their pass alone");
    in.signal = 2u;
    ok &= expect(steps(rt_plan(in)) == 0u, "the lamps shown where none shine: no pass");
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    const auto ran = [](const RtFrameReport& report) {
        std::uint32_t times = 0u;
        for (std::size_t i = 0; i < kRtNodeCount; ++i) {
            times += rt_shows_signal(kRtNodes[i]) ? report.ran[i] : 0u;
        }
        return times;
    };
    ++world.frame_index;
    const RtFrameReport plain = walk.frame(world.input());
    ++world.frame_index;
    RtFrameInput asked_in = world.input();
    asked_in.signals = true;
    const RtFrameReport asked = walk.frame(asked_in);
    ok &= expect(plain.factor && ran(plain) == 0u && asked.factor && asked.refused == 0u && ran(asked) != 0u &&
                     asked.recorded >= plain.recorded + ran(asked) - 1u,
                 "recorded when asked, the picture's own passes with them");
    walk.stop();
    return ok;
}

// A frame the built-in denoiser refuses, or one without its plug-in, is not composed: the raster's picture stands, never the rays' own.
bool nothing_is_shown_as_its_rays_leave_it() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    const auto frame = [&] {
        ++world.frame_index;
        return walk.frame(world.input());
    };
    ok &= expect(frame().factor, "a denoised frame is composed");
    rt::fake::g_nrd.strange_picture = NEBULA_NRD_TRANSIENT + 1u;
    const RtFrameReport refused = frame();
    rt::fake::g_nrd.strange_picture = 0u;
    ok &= expect(!refused.factor && refused.refused != 0u, "one whose passes are refused is not");
    ok &= expect(frame().factor, "the next is again");
    rt::use_nrd_library(nullptr);
    const RtFrameReport without = frame();
    rt::use_nrd_library(&rt::fake::nrd_stand_in());
    ok &= expect(!without.factor && without.recorded == 0u, "without the plug-in nothing is traced");
    walk.stop();
    return ok;
}

// The built-in denoiser trusts its history of the lamps' light by how much of that light is another than a frame ago: the lamps' pass keeps it (g_pass.z), and the
// pass that lays out the denoiser's pictures compares it with the walk before's where that is there (g_pass.w bit 3).
bool the_lamps_light_is_known_a_frame_on() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    const float eye[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -1000};
    struct Told {
        bool kept, compared;
    };
    const auto told = [&](bool guides, bool cut, bool lit) {
        ++world.frame_index;
        RtFrameInput in = world.input();
        RtEmitterList list;
        list.begin();
        RtLamp lamp;
        lamp.id = 0x1234;
        lamp.reach = 200.0f;
        lamp.colour[0] = lamp.colour[1] = lamp.colour[2] = 1.0f;
        if (lit) {
            ok &= expect(list.add_lamp(lamp, eye), "a lamp");
        }
        list.finish(100.0f / 3.14159265f);
        in.emitters = &list;
        in.guides = guides;
        in.cut = cut;
        std::vector<std::pair<std::uint64_t, const void*>> given;
        const RtAllocate inner = in.allocate;
        in.allocate = [&](std::size_t bytes, std::size_t alignment) {
            const RtUpload up = inner(bytes, alignment);
            if (up.cpu != nullptr && bytes >= sizeof(RtPassConstants)) {
                given.emplace_back(up.gpu, up.cpu);
            }
            return up;
        };
        ok &= expect(walk.frame(in).factor, "a frame with a lamp");
        const auto pass = [&](RtShader shader, unsigned word) -> std::uint32_t {
            const std::uint64_t at = rt::fake::log().shader_pass_constants[static_cast<unsigned>(shader)];
            for (const auto& [gpu, cpu] : given) {
                if (gpu == at) {
                    RtPassConstants pc{};
                    std::memcpy(&pc, cpu, sizeof(pc));
                    return pc.pass[word];
                }
            }
            return 0u;
        };
        return Told{lit && (pass(RtShader::Lights, 2u) & 1u) != 0u, !guides && (pass(RtShader::NrdPack, 3u) & 8u) != 0u};
    };
    const Told first = told(false, false, true), second = told(false, false, true);
    ok &= expect(first.kept && !first.compared, "the first frame keeps it and has none to compare it with");
    ok &= expect(second.kept && second.compared, "the second compares");
    ok &= expect(!told(false, true, true).compared && told(false, false, true).compared, "a cut has none before it, the frame after it has");
    ok &= expect(!told(false, false, false).compared && !told(false, false, true).compared, "nor has a frame without lamps, or the one after it");
    ok &= expect(told(false, false, true).compared, "two with lamps compare again");
    rt::fake::log().refuse_shader = static_cast<unsigned>(RtShader::Lights);
    (void)told(false, false, true);
    rt::fake::log().refuse_shader = ~0u;
    ok &= expect(!told(false, false, true).compared, "a frame whose lamps' pass was refused left none");
    ok &= expect(!told(true, false, true).kept, "an outside denoiser asks for none");
    ok &= expect(!told(false, false, true).compared, "and leaves none");
    walk.stop();
    return ok;
}

// The surfaces' pass is told that this frame's clear layer says on which side of the sea each pixel is (g_pass.w), with either denoiser: told with
// the built-in one alone (g_pass.y), a picture for Ray Reconstruction had the sky over a ball of water on the still plane's side.
bool each_denoiser_has_the_side_of_every_pixel() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    const auto told = [&](bool guides, bool clear) {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.parts = kRtPartsHigh;
        in.guides = guides;
        in.clear = clear;
        std::vector<RtUpload> uploads;
        const RtAllocate inner = in.allocate;
        in.allocate = [&uploads, inner](std::size_t bytes, std::size_t alignment) {
            uploads.push_back(inner(bytes, alignment));
            return uploads.back();
        };
        (void)walk.frame(in);
        std::uint32_t word = ~0u;
        for (const RtUpload& up : uploads) {
            if (up.cpu != nullptr && up.gpu == rt::fake::log().shader_pass_constants[static_cast<unsigned>(RtShader::Surface)]) {
                RtPassConstants pc{};
                std::memcpy(&pc, up.cpu, sizeof(pc));
                word = pc.pass[3];
            }
        }
        return word;
    };
    for (const bool guides : {false, true}) {
        (void)told(guides, true);
        ok &= expect(told(guides, true) == 1u, "with a clear layer its surfaces say every pixel's side");
        ok &= expect(told(guides, false) == 0u, "without one the still plane does");
    }
    walk.stop();
    return ok;
}

// The shaders are told of an outside denoiser (g_more.z kRtRawSignals) with its guides alone.
bool the_signals_go_raw_only_with_the_guides() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    const auto flags = [&](bool guides, bool sun = true, bool both_ways = false) -> std::uint32_t {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.guides = guides;
        in.sun_both_ways = both_ways;
        if (!sun) {
            in.sun[0] = in.sun[1] = in.sun[2] = 0.0f;
        }
        const RtAllocate inner = in.allocate;
        RtFrameConstants* constants = nullptr;
        in.allocate = [&](std::size_t bytes, std::size_t alignment) {
            const RtUpload up = inner(bytes, alignment);
            if (constants == nullptr && bytes == kRtFrameConstantBytes) {
                constants = static_cast<RtFrameConstants*>(up.cpu);
            }
            return up;
        };
        const RtFrameReport report = walk.frame(in);
        ok &= expect(report.factor && constants != nullptr && report.guides == guides, "a frame with its constants");
        return constants != nullptr ? constants->more[2] : 0u;
    };
    ok &= expect((flags(false) & kRtRawSignals) == 0u, "no outside denoiser: not told");
    ok &= expect((flags(true) & kRtRawSignals) != 0u, "an outside denoiser: told");
    ok &= expect((flags(false) & kRtRawSignals) == 0u, "no longer: not told");
    // The clear layer's filter: copied through as the others for a denoiser that takes every pixel, running for one that leaves
    // that layer alone (rt::GuideForm::clear_apart); the others' signals go raw either way.
    const auto raw_to = [&](RtShader shader, bool guides, bool apart) -> bool {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.guides = guides;
        in.clear = true;
        in.guide_form.roughness_apart = in.guide_form.clear_apart = apart;
        std::vector<std::pair<std::uint64_t, const RtFrameConstants*>> given;
        const RtAllocate inner = in.allocate;
        in.allocate = [&](std::size_t bytes, std::size_t alignment) {
            const RtUpload up = inner(bytes, alignment);
            if (bytes == kRtFrameConstantBytes) {
                given.emplace_back(up.gpu, static_cast<const RtFrameConstants*>(up.cpu));
            }
            return up;
        };
        ok &= expect(walk.frame(in).factor, "a frame with a clear layer");
        const std::uint64_t at = rt::fake::log().shader_constants[static_cast<unsigned>(shader)];
        for (const auto& [gpu, constants] : given) {
            if (gpu == at) {
                return (constants->more[2] & kRtRawSignals) != 0u;
            }
        }
        ok &= expect(false, "the pass ran on constants of its frame");
        return false;
    };
    ok &= expect(!raw_to(RtShader::ClearTime, false, false), "no denoiser: the water's filter runs");
    // One that takes every pixel: the water's filter runs on raw constants, so it fills what the checkerboard left out and averages nothing.
    ok &= expect(raw_to(RtShader::Reflect, true, false) && raw_to(RtShader::ClearTime, true, false), "one that takes every pixel: the water goes raw");
    ok &= expect(!raw_to(RtShader::ClearTime, true, true), "one that leaves the water alone: its filter runs");
    ok &= expect(raw_to(RtShader::Reflect, true, true), "and the opaque picture's signals still go raw");
    // The sun both ways (rt_frame.hlsli rt_sun_about): the frame says so only of a sun it traces.
    ok &= expect((flags(false) & kRtSunBothWays) == 0u, "one sun: one way");
    ok &= expect((flags(false, true, true) & (kRtSunBothWays | kRtSunTraced)) == (kRtSunBothWays | kRtSunTraced), "two across from each other: both");
    ok &= expect((flags(false, false, true) & kRtSunBothWays) == 0u, "none traced: neither");
    walk.stop();
    return ok;
}

// A mesh whose structure is not built yet leaves its instance out of the scene; it comes in once built.
bool an_instance_waits_for_its_structure() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));  // key 2 is never asked for
    ++world.frame_index;
    const RtFrameReport report = walk.frame(world.input());
    ok &= expect(report.instances == 1u, "the instance of a mesh nobody asked a structure for is not in the scene");
    walk.stop();
    return ok;
}

// A skinned draw: posed by the skin pass into the walk's buffer, its structure built from those vertices and refitted
// from the next pose, its instance placed with the camera's view; a draw not posed this frame is not placed.
bool a_skinned_draw_is_posed_on_the_gpu() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    RtSkinIn skin;
    skin.key = std::uint64_t{1} << 63u | 7u;
    skin.positions = 0x30000u;
    skin.matrices = 0x40000u;
    skin.indices = 0x50000u;
    skin.vertex_count = 300u;
    skin.index_count = 300u;
    skin.rows_byte = 3u * 96u;
    skin.id = 3u;
    skin.mask = rt::kMaskOpaque;
    const std::vector<RtSkinIn> skins{skin};
    const rt::fake::Log& log = rt::fake::log();

    ++world.frame_index;
    RtFrameInput in = world.input();
    in.skins = skins;
    const std::uint32_t passes = log.passes;
    const RtFrameReport first = walk.frame(in);
    ok &= expect(first.skinned == 1u && walk.skin_buffer() != rt::kNoBuffer, "the skinned draw is posed into the walk's buffer");
    ok &= expect(first.instances == 3u && first.scene, "its structure, built from this frame's pose, is in the scene");
    const std::span<const rt::PlacedInstance> placed = walk.scene().placed();
    ok &= expect(placed.size() == 3u && placed[2].from == rt::kPlaceFromView && placed[0].from == rt::kPlaceFromRows &&
                     placed[1].from == rt::kPlaceFromRows,
                 "it is placed by the camera's view, the standing meshes by their rows");
    ok &= expect(log.passes == passes + real_time_nodes() - kByPlugin + 4u, "one skin pass besides the instances', the noise's, the second table's clear and the graph's");

    ++world.frame_index;
    in = world.input();
    in.skins = skins;
    const std::uint32_t refits = log.refits;
    const RtFrameReport second = walk.frame(in);
    ok &= expect(second.skinned == 1u && second.instances == 3u && log.refits == refits + 1u, "the next frame refits it from the new pose");

    ++world.frame_index;
    const RtFrameReport third = walk.frame(world.input());
    ok &= expect(third.skinned == 0u && third.instances == 2u, "a frame that does not draw it does not place it");
    ok &= expect(log.faults == 0u, "no fault in the back end's use");
    walk.stop();
    return ok;
}

// The box a mirror's ray is held against before it looks for particles (rt_walk.cpp sprite_head, rt_mirror_sprites.hlsli): every ray
// that a square would show in meets it, from any side, and a ray far off does not. The planted fault: a box of the half sides alone,
// which a square seen by its corner stands out of.
bool the_particles_box_holds_every_square() {
    std::uint32_t state = 5u;
    const auto random = [&] {
        state = state * 747796405u + 2891336453u;
        return static_cast<float>((((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u) >> 8u) / 16777216.0f;
    };
    std::vector<RtWalk::MirrorSprite> sprites(24u);
    for (RtWalk::MirrorSprite& sprite : sprites) {
        const float at[4] = {random() * 400.0f - 200.0f, random() * 60.0f, -300.0f - random() * 200.0f, 2.0f + 30.0f * random()};
        std::memcpy(sprite.words, at, sizeof(at));
    }
    const auto head = RtWalk::sprite_head(sprites);
    float widest, low[3], high[3];
    std::memcpy(&widest, &head[1], sizeof(widest));
    std::memcpy(low, &head[4], sizeof(low));
    std::memcpy(high, &head[8], sizeof(high));
    bool ok = expect(head[0] == 24u && widest > 2.0f && widest <= 32.0f, "the head: how many, the largest half side");
    // The shader's: the ray within the box's slabs, from its start to its reach and the largest half side past it.
    const auto meets = [&](const float* from, const float* dir, float reach, float shrink) {
        float in = 0.0f, out = reach + widest;
        for (int k = 0; k < 3; ++k) {
            const float along = std::fabs(dir[k]) > 1e-12f ? dir[k] : 1e-12f;
            const float a = (low[k] + shrink - from[k]) / along, b = (high[k] - shrink - from[k]) / along;
            in = std::max(in, std::min(a, b));
            out = std::min(out, std::max(a, b));
        }
        return in <= out;
    };
    unsigned seen = 0u, lost = 0u, spared = 0u, rays = 0u, lost_by_sides = 0u;
    // Rays past each square's corner, from every side, and rays anywhere.
    for (int n = 0; n < 40000; ++n) {
        float from[3] = {random() * 900.0f - 450.0f, random() * 500.0f - 220.0f, -random() * 900.0f}, dir[3] = {random() - 0.5f, random() - 0.5f, random() - 0.5f};
        const float size = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        for (float& d : dir) {
            d /= std::max(size, 1e-6f);
        }
        float at[4];
        std::memcpy(at, sprites[static_cast<std::size_t>(n) % sprites.size()].words, sizeof(at));
        if (n % 2 == 0) {  // aimed within the square's corner
            float off[3] = {random() - 0.5f, random() - 0.5f, random() - 0.5f};
            const float along = off[0] * dir[0] + off[1] * dir[1] + off[2] * dir[2];
            float far2 = 0.0f;
            for (int k = 0; k < 3; ++k) {
                off[k] -= dir[k] * along;
                far2 += off[k] * off[k];
            }
            for (int k = 0; k < 3; ++k) {
                from[k] = at[k] + off[k] / std::max(std::sqrt(far2), 1e-6f) * at[3] * 1.4142f * random() - dir[k] * 300.0f * random();
            }
        }
        const float reach = 1000.0f;
        bool shows = false;
        for (const RtWalk::MirrorSprite& sprite : sprites) {
            float s[4];
            std::memcpy(s, sprite.words, sizeof(s));
            const float t = (s[0] - from[0]) * dir[0] + (s[1] - from[1]) * dir[1] + (s[2] - from[2]) * dir[2];
            float off2 = 0.0f;
            for (int k = 0; k < 3; ++k) {
                const float d = from[k] + dir[k] * t - s[k];
                off2 += d * d;
            }
            shows = shows || (t > 0.0f && t - s[3] < reach && off2 < 2.0f * s[3] * s[3]);  // in its square, however it is turned
        }
        const bool asked = meets(from, dir, reach, 0.0f);
        ++rays;
        seen += shows ? 1u : 0u;
        lost += shows && !asked ? 1u : 0u;
        lost_by_sides += shows && !meets(from, dir, reach, widest * (RtWalk::kSpriteCorner - 1.0f)) ? 1u : 0u;
        spared += asked ? 0u : 1u;
    }
    ok &= expect(seen > 5000u && lost == 0u, "a ray that a square shows in is never turned away");
    ok &= expect(spared > rays / 10u, "a ray clear of them all is");
    return ok && expect(lost_by_sides > 0u, "by the half sides alone some would be lost at a square's corner");
}

// The particles' quads (kParticlesKey) are placed in the scene by the camera's view under their own mask bit, which no
// draw's instance takes and no other bit shares; a frame without sprites places none.
bool the_particles_are_placed_under_their_own_bit() {
    bool ok = true;
    const std::uint32_t bits[] = {rt::kMaskOpaque, rt::kMaskBlended, rt::kMaskParticles, rt::kMaskSolid,
                                  rt::kMaskGlow,   rt::kMaskCutout,  rt::kMaskSky,       rt::kMaskWater};
    std::uint32_t seen = 0u;
    bool single = true;
    for (const std::uint32_t bit : bits) {
        single &= bit != 0u && (bit & (bit - 1u)) == 0u && (seen & bit) == 0u;
        seen |= bit;
    }
    ok &= expect(single && seen == 0xFFu, "eight mask bits, one each, none shared");
    ok &= expect((rt::kMaskParticles & (rt::kMaskOpaque | rt::kMaskBlended | rt::kMaskSolid | rt::kMaskCutout | rt::kMaskGlow |
                                         rt::kMaskSky | rt::kMaskWater)) == 0u &&
                     (rt::kMaskDraws & rt::kMaskParticles) == 0u,
                 "the particles' bit is none of the opaque, clear, water or sky bits");
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    const auto particle_instances = [&]() {
        std::size_t count = 0u;
        bool right = true;
        for (const rt::PlacedInstance& placed : walk.scene().placed()) {
            if ((placed.id_mask >> 24u) & rt::kMaskParticles) {
                ++count;
                right &= (placed.id_mask >> 24u) == rt::kMaskParticles && placed.from == rt::kPlaceFromView &&
                         (placed.id_mask & (rt::kItemsMost - 1u)) == 1u;
            }
        }
        return right ? count : std::size_t{99};
    };
    const std::vector<std::uint32_t> items(3u * kRtItemWords, 0u);  // the two meshes' and the quads' own (item 1 here)
    std::size_t placed_with = 0u;
    for (int frame = 0; frame < 2; ++frame) {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.items = items;
        walk.frame_sprites.clear();
        RtWalk::MirrorSprite sprite{};
        const float at[4] = {0.0f, 0.0f, -5.0f, 1.0f};
        std::memcpy(sprite.words, at, sizeof(at));
        walk.frame_sprites.push_back(sprite);
        walk.frame_particles_item = 1u;
        const RtFrameReport report = walk.frame(in);
        ok &= expect(report.particles == 1u, "the sprite is a live quad of the particles' structure");
        placed_with = particle_instances();
    }
    ok &= expect(placed_with == 1u, "the quads are one instance, under kMaskParticles alone, by the camera's view, as their item");
    // A storm of them: every one is in the structure, none past the first 128 dropped.
    ++world.frame_index;
    walk.frame_sprites.assign(5000u, RtWalk::MirrorSprite{});
    for (std::size_t n = 0; n < walk.frame_sprites.size(); ++n) {
        const float at[4] = {static_cast<float>(n) * 3.0f, 0.0f, -5.0f, 1.0f};
        std::memcpy(walk.frame_sprites[n].words, at, sizeof(at));
    }
    {
        RtFrameInput in = world.input();
        in.items = items;
        for (int c = 0; c < 12; ++c) {
            in.world_from_eye[c / 4][c % 4] = c % 5 == 0 ? 1.0f : 0.0f;
        }
        ok &= expect(walk.frame(in).particles == 5000u && walk.particle_quads().live() == 5000u, "every particle of a storm is in the structure");
        const std::span<const float> points = walk.particle_quads().positions();
        ok &= expect(points.size() >= 5000u * 18u && std::fabs(points[4999u * 18u + 3u] - points[4999u * 18u] - 2.0f * rt::kParticleReach) < 1e-2f,
                     "the last has its own body, as wide as its square turned");
    }
    ++world.frame_index;
    walk.frame_sprites.clear();
    walk.frame_particles_item = RtWalk::kNoParticlesItem;
    (void)walk.frame(world.input());
    ok &= expect(particle_instances() == 0u, "a frame without sprites places no particles' instance");
    ok &= expect(rt::fake::log().faults == 0u, "no fault in the back end's use");
    walk.stop();
    return ok;
}

// Bubbles are in every mirror one way or the other: a draw taken as spheres is met by the rays themselves, and one left as the game's
// sprites (no room for its corners) keeps its sprites in the mirrors' list. Those were
// left out of it with the spheres' own, so past 128 bubbles some stood in the picture and in no mirror.
bool bubbles_left_as_sprites_are_mirrored() {
    using Sprite = RtWalk::MirrorSprite;
    std::vector<Sprite> sprites(2u);  // dust's
    sprites[1].words[0] = 1u;
    std::vector<std::pair<std::uint32_t, Sprite>> bubbles;
    for (const std::uint32_t draw : {7u, 7u, 9u, 12u, 12u, 12u}) {
        Sprite sprite{};
        sprite.words[0] = draw * 10u + static_cast<std::uint32_t>(bubbles.size());
        bubbles.emplace_back(draw, sprite);
    }
    RtWalk::keep_left_sprites(sprites, bubbles, {{3u, 1u}, {9u, 2u}});  // draw 9 became spheres; 3 is a pane of glass
    bool ok = expect(sprites.size() == 7u, "the two draws left as sprites are mirrored, the spheres' is not");
    std::uint32_t whole = 0u;
    for (const std::uint32_t name : {70u, 71u, 123u, 124u, 125u}) {
        whole += std::any_of(sprites.begin(), sprites.end(), [name](const Sprite& s) { return s.words[0] == name; }) ? 1u : 0u;
    }
    ok &= expect(whole == 5u && sprites[1].words[0] == 1u, "each of their sprites once, after the ones that were there");
    RtWalk::keep_left_sprites(sprites, {}, {{9u, 2u}});
    ok &= expect(sprites.size() == 7u, "no bubbles: nothing joins");
    return ok;
}

// 2.4 / 11.7: a skinned draw with the cook's pose streams and its joints goes through the pose pass: posed into its slot of
// the posed buffer and its structure built; the next frame with the same joints held (no pose pass, no refit, still
// placed); joints that move posed into the other slot and refitted. Without streams it keeps the skin pass.
// A1.1: the pose pass takes a skinned draw's joints at the walk's moment, as the compose pass makes its raster rows: a body
// traced at the step while its draw is at t leaves its reflection, shadow and light a step behind the picture (three
// pictures in four at 240 Hz).
bool a_skinned_draws_joints_are_taken_at_the_walks_moment() {
    bool ok = true;
    const auto turn_y = [](float degrees, float x, float y, float z) {
        const float r = degrees * 3.14159265f / 180.0f;
        const float c = std::cos(r);
        const float s = std::sin(r);
        return Affine34{c, 0.0f, s, x, 0.0f, 1.0f, 0.0f, y, -s, 0.0f, c, z};
    };
    const auto near_rows = [](const float* got, const Affine34& want) {
        for (std::size_t i = 0; i < 12u; ++i) {
            if (!(std::fabs(got[i] - want[i]) <= 1e-4f)) {
                return false;
            }
        }
        return true;
    };
    const float t = 0.25f;
    const Affine34 camera_t = turn_y(5.0f, 0.0f, -1.0f, -45.0f);  // the walk's camera at t
    const std::vector<Affine34> cameras{camera_t};
    // Joint 0 turns 60 degrees and moves 8 across between the steps; joint 1 holds still.
    const Affine34 j0_a = turn_y(0.0f, 0.0f, 0.0f, 0.0f);
    const Affine34 j0_b = turn_y(60.0f, 8.0f, 0.0f, 4.0f);
    const Affine34 j1 = turn_y(30.0f, 1.0f, 2.0f, 3.0f);
    float joints_a[2][3][4];
    float joints_b[2][3][4];
    std::memcpy(joints_a[0], j0_a.data(), sizeof(joints_a[0]));
    std::memcpy(joints_a[1], j1.data(), sizeof(joints_a[1]));
    std::memcpy(joints_b[0], j0_b.data(), sizeof(joints_b[0]));
    std::memcpy(joints_b[1], j1.data(), sizeof(joints_b[1]));
    NebulaFrameBlock block_a{};
    NebulaFrameBlock block_b{};
    block_a.joints = &joints_a[0][0];
    block_b.joints = &joints_b[0][0];
    block_a.joint_count = block_b.joint_count = 2u;
    block_a.camera = block_b.camera = 0u;
    NebulaFrameList list_a{};
    NebulaFrameList list_b{};
    list_a.blocks = &block_a;
    list_b.blocks = &block_b;
    list_a.block_count = list_b.block_count = 1u;
    ListData before;
    before.list = &list_a;
    ListData now;
    now.list = &list_b;
    now.block_before = {0u};
    now.block_camera = {NEBULA_NONE32};
    now.camera_motion.resize(1u);
    AffineMotion m0;
    affine_motion(j0_a, j0_b, m0);
    now.motions = {m0};
    now.motion_first = {0u};
    now.joint_motion = {0u, NEBULA_NONE32};
    now.motion_ready = true;

    // Calc mode 0: the camera at t by each joint at t, after the frame's other draws' joints.
    std::vector<float> tables(5u, 0.0f);
    ok &= expect(rt_pose_joints_at(block_b, 0u, now, &before, true, cameras, t, tables) && tables.size() == 5u + 24u,
                 "a skinned block's joints follow the frame's other draws' in its tables");
    const Affine34 j0_t = affine_motion_at(m0, t);
    ok &= expect(j0_t[3] > 0.5f && j0_t[3] < 7.5f && j0_t[11] > 0.25f && j0_t[11] < 3.75f,
                 "the moving joint at t lies between its steps' places");
    ok &= expect(near_rows(tables.data() + 5u, affine_multiply(camera_t, j0_t)), "a moving joint is the camera at t by the joint at t");
    ok &= expect(!near_rows(tables.data() + 5u, affine_multiply(camera_t, j0_b)), "a moving joint is not the step's joint");
    ok &= expect(near_rows(tables.data() + 17u, affine_multiply(camera_t, j1)), "a joint of no motion is the step's under the camera at t");

    // A block not moving (no pair yet, a placed view's) and a skeleton read as a teleport take the step's joints.
    tables.clear();
    ok &= expect(rt_pose_joints_at(block_b, 0u, now, &before, false, cameras, t, tables) &&
                     near_rows(tables.data(), affine_multiply(camera_t, j0_b)),
                 "a block not moving takes the step's joints");
    now.motion_first = {NEBULA_NONE32};
    tables.clear();
    ok &= expect(rt_pose_joints_at(block_b, 0u, now, &before, true, cameras, t, tables) &&
                     near_rows(tables.data(), affine_multiply(camera_t, j0_b)),
                 "a teleported skeleton takes the step's joints");
    now.motion_first = {0u};

    // Calc mode 2: the camera at t by the base mixed to t (the compose pass's linear mix of the paired step's) by the joint.
    block_a.calc_mode = block_b.calc_mode = 2u;
    const Affine34 base_a = turn_y(0.0f, 0.0f, 0.0f, 0.0f);
    const Affine34 base_b = turn_y(0.0f, 0.0f, 0.0f, 12.0f);
    std::memcpy(block_a.base, base_a.data(), sizeof(block_a.base));
    std::memcpy(block_b.base, base_b.data(), sizeof(block_b.base));
    tables.clear();
    ok &= expect(rt_pose_joints_at(block_b, 0u, now, &before, true, cameras, t, tables), "a calc-mode-2 block is posed");
    const Affine34 base_t = turn_y(0.0f, 0.0f, 0.0f, 3.0f);
    ok &= expect(near_rows(tables.data(), affine_multiply(affine_multiply(camera_t, base_t), j0_t)),
                 "a calc-mode-2 block's base is mixed to t");
    block_a.calc_mode = block_b.calc_mode = 0u;

    // An eye-space block (calc mode 1): each joint at t as the compose pass takes it (eye_at), no camera over it.
    block_b.calc_mode = 1u;
    EyeMotion e0;
    EyeMotion e1;
    eye_motion(&j0_a, j0_b, CameraMotion{}, false, e0);
    eye_motion(&j1, j1, CameraMotion{}, false, e1);
    now.eye_motions = {e0, e1};
    now.joint_motion = {0u, 1u};
    tables.clear();
    ok &= expect(rt_pose_joints_at(block_b, 0u, now, &before, true, cameras, t, tables) &&
                     near_rows(tables.data(), eye_at(e0, CameraMotion{}, affine_identity(), t)) &&
                     !near_rows(tables.data(), j0_b) && near_rows(tables.data() + 12u, j1),
                 "an eye-space block's joints are taken at t");
    block_b.calc_mode = 0u;

    // A block whose camera the walk did not see is posed by its draw matrices: nothing appended.
    block_b.camera = 3u;
    tables.assign(2u, 0.0f);
    ok &= expect(!rt_pose_joints_at(block_b, 0u, now, &before, true, cameras, t, tables) && tables.size() == 2u,
                 "a block under a camera the walk did not see keeps its draw matrices");
    return ok;
}

bool a_skinned_draw_is_posed_by_its_palette() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh(0x10000u));
    // Mesh 9's streams: 300 vertices on joint 0, its table one joint's draw matrix.
    rt::PoseStreams streams;
    std::vector<std::uint8_t> weights(300u * 16u, 0u);
    for (std::size_t v = 0; v < 300u; ++v) {
        weights[v * 16u + 8u] = weights[v * 16u + 9u] = 0xFFu;
    }
    streams.weights = std::make_shared<const std::vector<std::uint8_t>>(weights);
    streams.tables.inverse_binds = std::make_shared<const std::vector<float>>(std::vector<float>{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
    streams.tables.draw_matrices = std::make_shared<const std::vector<NebulaModelDrawMatrix>>(std::vector<NebulaModelDrawMatrix>{{0u, 0u}});
    streams.tables.joint_count = 1u;
    streams.vertex_count = 300u;
    rt::pose_streams().put(9u, streams);
    RtSkinIn skin;
    skin.key = std::uint64_t{1} << 63u | 9u;
    skin.positions = 0x30000u;
    skin.matrices = 0x40000u;
    skin.attributes = 0x60000u;
    skin.indices = 0x50000u;
    skin.vertex_count = 300u;
    skin.index_count = 300u;
    skin.id = 3u;
    skin.mask = rt::kMaskOpaque;
    skin.mesh = 9u;
    skin.joints_at = 0u;
    skin.joint_count = 1u;
    const std::vector<RtSkinIn> skins{skin};
    const rt::fake::Log& log = rt::fake::log();
    const auto run = [&](float x) {
        ++world.frame_index;
        walk.frame_pose_tables = {1, 0, 0, x, 0, 1, 0, 0, 0, 0, 1, 0};
        RtFrameInput in = world.input();
        const Affine34 identity = affine_identity();
        std::memcpy(in.world_from_eye, identity.data(), sizeof(in.world_from_eye));
        in.skins = skins;
        return walk.frame(in);
    };
    const std::uint32_t pose_passes = log.shader_passes[static_cast<unsigned>(RtShader::Pose)];
    const std::uint32_t skin_passes = log.shader_passes[static_cast<unsigned>(RtShader::Skin)];
    const RtFrameReport first = run(0.0f);
    ok &= expect(first.pose_posed == 1u && first.skinned == 1u && walk.posed_buffer() != rt::kNoBuffer &&
                     log.shader_passes[static_cast<unsigned>(RtShader::Pose)] == pose_passes + 1u &&
                     log.shader_passes[static_cast<unsigned>(RtShader::Skin)] == skin_passes,
                 "a draw with pose streams is posed by the pose pass, not the skin pass");
    ok &= expect(first.instances == 2u && first.scene, "its structure is built and placed");
    const std::uint32_t refits = log.refits;
    const RtFrameReport held = run(0.0f);
    ok &= expect(held.pose_skipped == 1u && held.pose_posed == 0u && log.refits == refits &&
                     log.shader_passes[static_cast<unsigned>(RtShader::Pose)] == pose_passes + 1u && held.instances == 2u,
                 "the same joints: no pose pass, no refit, still placed");
    const RtFrameReport moved = run(1.0f);
    ok &= expect(moved.pose_posed == 1u && log.refits == refits + 1u && log.shader_passes[static_cast<unsigned>(RtShader::Pose)] == pose_passes + 2u,
                 "joints that move: posed again, refitted");
    rt::pose_streams().erase(9u);
    walk.forget(9u);
    RtSkinIn plain = skin;
    plain.key = std::uint64_t{1} << 63u | 11u;
    plain.mesh = ~0u;
    plain.joint_count = 0u;
    ++world.frame_index;
    RtFrameInput in = world.input();
    const std::vector<RtSkinIn> plains{plain};
    in.skins = plains;
    const RtFrameReport fallback = walk.frame(in);
    ok &= expect(fallback.skinned == 1u && fallback.pose_posed == 0u && log.shader_passes[static_cast<unsigned>(RtShader::Skin)] == skin_passes + 1u,
                 "a draw without streams keeps the skin pass");
    ok &= expect(log.faults == 0u, "no fault in the back end's use");
    walk.stop();
    return ok;
}

}  // namespace

// The pak's stage table: each row's numbers by the stage's name in any case, a cell out of its range held to it, an
// empty cell the default, a stage without a row the defaults.
bool the_stage_rows_are_read() {
    bool ok = true;
    RtStageTable table;
    const std::size_t rows = table.read(
        "# notes\r\nstage\tsun\tsun gain\tsun_size\tambient gain\twater clear\tair\tshadow sets\twave scale\tair colour\tnote\twater hue\tsky hue\twater\r\n"
        "LibraryRoom\tnone\t\t\t\t\t\t\ta closed room\r\n"
        "TestA\t0 2 0\t9\t0.01\t0.5\t250\t0.000001\tKEEP\t2\t2 0.8 -1\t\t-0.5\t0.25\tLagoon\r\n"
        "TestB\tkey\r\n"
        "TestC\t\t\t\t\t\t\t\t\t\t\t\t\tstill\r\n"
        "\tobject\r\n");
    ok &= expect(rows == 4u && table.size() == 4u, "three named rows are read (a row without a name is not)");
    const RtStage* library = table.find(rt_stage_hash("libraryroom"));
    ok &= expect(library != nullptr && library->sun == RtStage::Sun::None && library->sun_gain == 1.0f &&
                     library->water_clear == kRtStageDefaults.water_clear,
                 "a row is found by its name in any case; its empty cells keep the defaults");
    const RtStage* a = table.find(rt_stage_hash("TestA"));
    ok &= expect(a != nullptr && a->sun == RtStage::Sun::Fixed && a->direction[1] == 1.0f && a->direction[0] == 0.0f,
                 "a direction toward the sun is a fixed sun, unit length");
    ok &= expect(a != nullptr && a->sun_gain == 4.0f && a->sun_size == 0.01f && a->ambient_gain == 0.5f && a->water_clear == 250.0f && a->air == 0.000001f && a->shadow_sets_kept &&
                     a->wave_scale == 1.0f && a->air_colour[0] == 1.0f && a->air_colour[1] == 0.8f && a->air_colour[2] == 0.0f &&
                     a->water_hue == 0.0f && a->sky_hue == 0.25f && a->water_kind == water::WaterKind::Lagoon,
                 "a cell out of range is held to it; every column is read");
    const RtStage* b = table.find(rt_stage_hash("TestB"));
    ok &= expect(b != nullptr && b->sun == RtStage::Sun::Key && b->wave_scale == kRtStageDefaults.wave_scale && b->water_hue == 1.0f && b->sky_hue == 1.0f && b->water_kind == water::WaterKind::Sea &&
                     b->air_colour[0] == 1.0f &&
                     b->air_colour[1] == 1.0f && b->air_colour[2] == 1.0f,
                 "a short row keeps its cells' defaults");
    const RtStage* still = table.find(rt_stage_hash("TestC"));
    ok &= expect(still != nullptr && still->water_kind == water::WaterKind::Still && still->water_hue == 1.0f,
                 "a ball of still water takes its kind's whole hue without a water hue of its own");
    ok &= expect(table.find(rt_stage_hash("Nowhere")) == nullptr && &rt_stage_row(0u) == &kRtStageDefaults && rt_stage_hash("") == 0u,
                 "a stage without a row, and no stage, are the defaults");
    ok &= expect(table.read("") == 0u && table.find(rt_stage_hash("TestA")) == nullptr, "a pak without the table leaves no rows");
    return ok;
}

// The effects that are lights: found by the name the game's draws carry (MotionSignal::effectName: FNV-1a over
// "Effect", "/" and the name, lower case), a row of no light is none, a later row wins.
bool the_effect_rows_are_read() {
    bool ok = true;
    const auto game_hash = [](std::string_view name) {
        std::uint32_t h = 2166136261u;
        for (const std::string_view part : {std::string_view("Effect"), std::string_view("/"), name}) {
            for (const char c : part) {
                h = (h ^ static_cast<std::uint8_t>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c)) * 16777619u;
            }
        }
        return h != 0u ? h : 1u;
    };
    RtEffectTable table;
    const std::size_t rows = table.read(
        "# notes\r\neffect\tclass\tluminance\tbehaviour\r\n"
        "2PGlowActiveLoop00\tglow or lamp\t300\tsteady\r\n"
        "AppleHit00\tnot added to the picture\t0\tsteady\r\n"
        "Fire00\tfire or lava\t250000\tflicker\r\n"
        "Spark00\tstar sparkle\t40\town\r\n"
        "spark00\tstar sparkle\t0\town\r\n");
    ok &= expect(rows == 2u, "two effects give light (none, and one a later row puts out, do not)");
    const RtEffect* glow = table.find(game_hash("2PGlowActiveLoop00"));
    ok &= expect(glow != nullptr && glow->luminance == 300.0f && rt_effect_hash("2pglowactiveloop00") == game_hash("2PGlowActiveLoop00"),
                 "a row is found by the hash the game's draw carries");
    const RtEffect* fire = table.find(game_hash("Fire00"));
    ok &= expect(fire != nullptr && fire->luminance == 100000.0f, "a luminance out of range is held to it");
    ok &= expect(table.find(game_hash("AppleHit00")) == nullptr && table.find(game_hash("Spark00")) == nullptr,
                 "an effect of no light is no row");
    ok &= expect(rt_effect_hash("") == 0u && table.read("") == 0u, "no name, no table: none");
    // The shape column: a bubble of no light is a row (its particles are drawn as traced spheres), a lit one keeps its
    // light; a table without the column reads as before.
    const std::size_t shaped = table.read(
        "effect\tclass\tluminance\tbehaviour\tshape\r\n"
        "AirBubbleGeneratorShoot00\twater\t0\tsteady\tbubble\r\n"
        "Splash00\twater\t0\tsteady\t\r\n"
        "FireBubble00\tfire or lava\t500\tflicker\tbubble\r\n"
        "FountainB00\twater\t0\tsteady\tveil\r\n"
        "FountainB01\twater\t0\tsteady\tspray\r\n"
        "2PGlowActiveLoop00\tglow or lamp\t300\tsteady\tsprite\r\n");
    const RtEffect* air = table.find(game_hash("AirBubbleGeneratorShoot00"));
    const RtEffect* fire_bubble = table.find(game_hash("FireBubble00"));
    const RtEffect* sprite = table.find(game_hash("2PGlowActiveLoop00"));
    const RtEffect* splash = table.find(game_hash("Splash00"));
    const RtEffect *steam = table.find(game_hash("FountainB00")), *spray = table.find(game_hash("FountainB01"));
    ok &= expect(steam != nullptr && steam->white && !steam->falls && steam->mist == kRtMistVeil && spray != nullptr && spray->falls &&
                     spray->mist == kRtMistSpray && splash != nullptr && splash->mist == 0u,
                 "a spray is soft foam, the steam about a clear jet a thin veil, other water its own picture");
    ok &= expect(shaped == 6u && air != nullptr && air->bubble && !air->white && air->luminance == 0.0f, "a bubble of no light is a row");
    ok &= expect(splash != nullptr && splash->white && !splash->falls && !splash->bubble,
                 "water with no shape is water in air: lit as white water, ringing nothing");
    ok &= expect(fire_bubble != nullptr && fire_bubble->bubble && fire_bubble->luminance == 500.0f && sprite != nullptr && !sprite->bubble,
                 "a lit bubble keeps its light; another shape is the sprite's");
    return ok;
}

// The sphere a particle bubble is traced as (rt_sphere.h): 80 faces at one cut, every corner on the unit sphere, every
// face turned outward (a ray from without meets its front), its surface the sphere's within the facets' share.
bool the_bubble_sphere_is_closed_and_outward() {
    bool ok = true;
    const std::vector<std::array<float, 3>> corners = rt_sphere_corners(1u);
    ok &= expect(corners.size() == 240u && rt_sphere_corners(0u).size() == 60u, "one cut: 80 faces, 240 corners; none: the icosahedron's 20");
    const auto outward = [](const std::vector<std::array<float, 3>>& all, double& area, float& farthest_off) {
        std::size_t out = 0u;
        area = 0.0;
        farthest_off = 0.0f;
        for (std::size_t k = 0; k + 2u < all.size(); k += 3u) {
            const auto &a = all[k], &b = all[k + 1u], &c = all[k + 2u];
            const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
            out += n[0] * (a[0] + b[0] + c[0]) + n[1] * (a[1] + b[1] + c[1]) + n[2] * (a[2] + b[2] + c[2]) > 0.0f ? 1u : 0u;
            area += 0.5 * std::sqrt(double{n[0]} * n[0] + double{n[1]} * n[1] + double{n[2]} * n[2]);
            for (const auto* p : {&a, &b, &c}) {
                farthest_off = std::max(farthest_off, std::abs(std::sqrt((*p)[0] * (*p)[0] + (*p)[1] * (*p)[1] + (*p)[2] * (*p)[2]) - 1.0f));
            }
        }
        return out;
    };
    double area = 0.0;
    float off = 0.0f;
    ok &= expect(outward(corners, area, off) == 80u, "every face turned outward");
    ok &= expect(off < 1e-5f, "every corner on the unit sphere (its place its normal)");
    ok &= expect(area > 0.9 * 4.0 * 3.14159265 && area < 4.0 * 3.14159265, "its surface within a tenth under the sphere's");
    // A bubble is cut by its size on the screen: a far one the icosahedron, a near one twice over; each closed, outward, on the
    // sphere. Planted: the cuts the wrong way about.
    ok &= expect(rt_bubble_cuts(0.001f) == 0u && rt_bubble_cuts(0.01f) == 1u && rt_bubble_cuts(0.2f) == 2u, "cut by size");
    const std::vector<std::array<float, 3>> least = rt_sphere_corners(0u);
    ok &= expect(outward(least, area, off) == 20u && off < 1e-5f && area > 0.7 * 4.0 * 3.14159265, "the far one's sphere is closed and outward");
    const std::vector<std::array<float, 3>> fine = rt_sphere_corners(2u);
    ok &= expect(outward(fine, area, off) == 320u && off < 1e-5f && area > 0.97 * 4.0 * 3.14159265, "the finer sphere is closed, outward and rounder");
    // The big bubble's own triangles (rt_round_piece), here the coarse sphere's: four for one, the new corners on the
    // sphere where a straight edge's middle lies well inside it; the piece keeps its layout.
    std::vector<std::uint32_t> words(7u, 0u);  // another draw's words before it
    const auto n = static_cast<std::uint32_t>(corners.size());
    words.resize(7u + std::size_t{n} * 10u, 0xFFFFFFFFu);
    for (std::uint32_t c = 0; c < n; ++c) {
        std::memcpy(&words[7u + std::size_t{c} * 3u], corners[c].data(), 12u);
        std::memcpy(&words[7u + std::size_t{n} * 3u + std::size_t{c} * 6u], corners[c].data(), 12u);
    }
    const std::uint32_t made = rt_round_piece(words, 7u, n);
    ok &= expect(made == 4u * n && words.size() == 7u + std::size_t{made} * 10u && words.back() == made - 1u, "four triangles for one, the list after");
    std::vector<std::array<float, 3>> rounded(made);
    std::memcpy(rounded.data(), &words[7u], std::size_t{made} * 12u);
    ok &= expect(outward(rounded, area, off) == made / 3u && off < 5e-3f, "every new corner on the sphere within 0.5 % (a straight middle is 5 % inside), turned outward");
    // Planted: one face turned inward is found.
    std::vector<std::array<float, 3>> turned = corners;
    std::swap(turned[1], turned[2]);
    ok &= expect(outward(turned, area, off) == 79u, "a face turned inward is counted (planted)");
    return ok;
}

// A pixel of the clear layer names its triangle by number: the drawn piece's (the raster's vis word), read in the traced
// piece's structure. A piece made anew (cut, rounded) holds other triangles under those numbers, so the eye's ray must
// find it (rt_items_ray_found) and no raster word name it: named, the rounded big bubble was drawn as coloured shards.
bool a_renumbered_piece_is_never_named_by_the_raster() {
    bool ok = true;
    const std::vector<std::array<float, 3>> drawn = rt_sphere_corners(1u);
    const auto n = static_cast<std::uint32_t>(drawn.size());
    for (const bool round : {false, true}) {
        std::vector<std::uint32_t> words(std::size_t{n} * 10u, 0u);  // places, attributes (the normal first), the list
        for (std::uint32_t c = 0; c < n; ++c) {
            std::memcpy(&words[std::size_t{c} * 3u], drawn[c].data(), 12u);
            std::memcpy(&words[std::size_t{n} * 3u + std::size_t{c} * 6u], drawn[c].data(), 12u);
            words[std::size_t{n} * 9u + c] = c;
        }
        std::uint32_t corners = n;
        const bool renumbered = rt_make_piece(words, 0u, corners, round);
        std::uint32_t differ = 0u;  // the drawn triangles whose number names another in the structure
        for (std::uint32_t k = 0; k < n / 3u; ++k) {
            bool same = true;
            for (std::uint32_t j = 0; j < 3u; ++j) {
                const std::uint32_t index = words[std::size_t{corners} * 9u + k * 3u + j];
                same &= std::memcmp(&words[std::size_t{index} * 3u], drawn[std::size_t{k} * 3u + j].data(), 12u) == 0;
            }
            differ += same ? 0u : 1u;
        }
        std::vector<std::uint32_t> item(kRtItemWords, 0u);
        item[1] = rt_piece_flags(renumbered);
        ok &= expect(differ == 0u || rt_items_ray_found(item), "a piece whose numbers name other triangles is left to the eye's ray");
        ok &= expect(round ? differ == n / 3u && corners == 4u * n : differ == 0u && corners == n && !rt_items_ray_found(item),
                     "cut: every number names another triangle; whole: the drawn one, and the raster may name it");
    }
    return ok;
}

// A record as the cook writes it (rt_measure.rs record), read back as the item's words (rt_record.h): the fields the
// tracer had left unread (emission, glow, glow_source, tint keep) come through, and the game's change to a glow's row
// scales its light.
bool a_record_reads_back_whole() {
    bool ok = true;
    std::uint8_t record[kRtmtBytes]{};
    const auto put = [&](std::uint32_t at, float v) { std::memcpy(record + at, &v, sizeof(v)); };
    record[0] = kRtmtGlass;
    record[kRtmtGlowSourceAt] = 2u | kRtmtGlowName << 5u;  // register C1, lava by its name
    put(4u, 0.04f);                                        // roughness
    put(12u, 1.31f);                                       // ice
    put(20u, 0.5f), put(24u, 0.75f), put(28u, 1.0f);       // base
    put(kRtmtEmissionAt, 2.0f), put(kRtmtEmissionAt + 4u, 0.25f), put(kRtmtEmissionAt + 8u, 40.0f);
    put(kRtmtGlowAt, 1.0f), put(kRtmtGlowAt + 4u, 0.5f), put(kRtmtGlowAt + 8u, 0.25f), put(kRtmtGlowAt + 12u, -300.0f);
    put(68u, 40.0f);  // thickness
    record[kRtmtThroughAt] = 255u;
    put(kRtmtTintKeepAt, 0.6f);
    RtLook look;
    rt_look_of_record(record, look);
    ok &= expect(look.known && (look.look & 255u) == kRtmtGlass && (look.look >> 16u & 255u) == 10u, "its class and roughness");
    ok &= expect((look.index >> 12u & 255u) == 31u && (look.index & 255u) == 153u, "its index and its tint keep (0.6 x 255)");
    ok &= expect(look.through >> 26u == 63u, "the sun's share on its far side");
    // Air (ior 1.0, an air bubble's row) is index 1, never 0 (the class's own: glass 1.5); a record of no index keeps 0.
    RtLook air;
    put(12u, 1.0f);
    rt_look_of_record(record, air);
    ok &= expect((air.index >> 12u & 255u) == 1u, "air's index is 1.01, not the class's own");
    RtLook unset;
    put(12u, 0.0f);
    rt_look_of_record(record, unset);
    ok &= expect((unset.index >> 12u & 255u) == 0u, "no index: the class's own");
    // A metal's kind (metal_finish: ior 1 + kind / 100) in the same bits: gold 1, platinum 7, none (1.5) 0. Zeroed, every
    // metal took its art's hue and never its kind's conductor F0 (shade_metal_colour).
    record[0] = kRtmtMetal;
    RtLook gold, platinum, art;
    put(12u, 1.01f);
    rt_look_of_record(record, gold);
    put(12u, 1.07f);
    rt_look_of_record(record, platinum);
    put(12u, 1.5f);
    rt_look_of_record(record, art);
    ok &= expect((gold.index >> 12u & 255u) == 1u && (platinum.index >> 12u & 255u) == 7u, "a metal's kind: gold 1, platinum 7");
    ok &= expect((art.index >> 12u & 255u) == 0u, "a metal of no kind (1.5): 0, its art's colour");
    record[0] = kRtmtGlass;
    put(12u, 1.31f);
    const auto channel = [&](unsigned c) {
        const float root = static_cast<float>(look.through >> (8u * c) & 255u) / 255.0f;
        return root * root * kRtEmissionMost;
    };
    ok &= expect(std::fabs(channel(0) - 2.0f) < 0.02f && std::fabs(channel(1) - 0.25f) < 0.01f && channel(2) == kRtEmissionMost,
                 "its emission: a channel's square root over the most, held to it");
    // A hot body at its luminance over the stage's white, its colour converted once: lava's 500 cd/m2 at a white of 100
    // is a luminance of 5, its orange linear (green 0.171 of red, not the encoded 0.45); past what a channel holds (a white
    // of 20: red 74 of 16) it keeps its hue.
    const float lava[4] = {1.0f, 0.45f, 0.12f, -500.0f};
    const auto hot = [&](float white, unsigned c) {
        const float root = static_cast<float>(rt_hot_emission_bytes(lava, white) >> (8u * c) & 255u) / 255.0f;
        return root * root * kRtEmissionMost;
    };
    const auto shows = [&](float white) { return 0.2126f * hot(white, 0) + 0.7152f * hot(white, 1) + 0.0722f * hot(white, 2); };
    ok &= expect(std::fabs(shows(100.0f) - 5.0f) < 0.15f && std::fabs(hot(100.0f, 1) / hot(100.0f, 0) - 0.171f) < 0.01f,
                 "a hot body shows the luminance it lights with, over the stage's white, in its own linear hue");
    ok &= expect(hot(20.0f, 0) == kRtEmissionMost && std::fabs(hot(20.0f, 1) / hot(20.0f, 0) - 0.171f) < 0.01f,
                 "past a channel's most its hue stays");
    ok &= expect(look.glow[0] == 1.0f && look.glow[1] == 0.5f && look.glow[2] == 0.25f && look.glow[3] == -300.0f,
                 "its glow: colour, then a luminance");
    ok &= expect((look.glow_source & 31u) == 2u && look.glow_source >> 5u == kRtmtGlowName, "its glow's row and rule");
    ok &= expect(look.thickness == 40.0f, "its thickness");
    // The cook's clear default (0) and a record of none (below 0): the class's own; a record of 1: all of it.
    put(kRtmtTintKeepAt, 0.0f);
    rt_look_of_record(record, look);
    ok &= expect((look.index & 255u) == 0u, "a tint keep of 0 is the class's own");
    put(kRtmtTintKeepAt, -1.0f);
    rt_look_of_record(record, look);
    ok &= expect((look.index & 255u) == 0u, "a tint keep below 0 is the class's own");
    record[0] = 2u;  // metal: no tint keep, no index
    put(kRtmtTintKeepAt, 1.0f);
    rt_look_of_record(record, look);
    ok &= expect(look.index == 0u, "a tint keep is a clear thing's alone");
    // The row's colour in the program head's encoding (registers signed 16 bits in 1/255; constants a byte a channel).
    std::uint32_t values[14]{};
    values[2] = 255u | 128u << 16u;  // C1: r 1, g 128/255
    values[3] = 0x0000FFC0u;         // C1: b -64/255 (signed)
    values[6] = 0x00336699u;         // K0: 0x99 0x66 0x33
    float row[3];
    ok &= expect(rt_row_colour(values, 2u, row) && row[0] == 1.0f && std::fabs(row[1] - 128.0f / 255.0f) < 1e-6f &&
                     std::fabs(row[2] + 64.0f / 255.0f) < 1e-6f,
                 "a register's row");
    ok &= expect(rt_row_colour(values, 4u, row) && std::fabs(row[0] - 0x99 / 255.0f) < 1e-6f && std::fabs(row[2] - 0x33 / 255.0f) < 1e-6f,
                 "a constant's row");
    ok &= expect(!rt_row_colour(values, 16u, row) && !rt_row_colour(values, 0u, row), "the vertex colour, or none: no row");
    // The live glow: the game's row against the cooked one.
    look.glow_cooked_known = true;
    look.glow_cooked[0] = look.glow_cooked[1] = look.glow_cooked[2] = 0.5f;
    float colour[3];
    ok &= expect(rt_live_glow(look, nullptr, colour) == -300.0f && colour[1] == 0.5f, "no live row: the cooked glow");
    const float dimmed[3] = {0.25f, 0.25f, 0.25f};
    ok &= expect(std::fabs(rt_live_glow(look, dimmed, colour) + 150.0f) < 1e-3f && colour[0] == 1.0f && colour[1] == 0.5f,
                 "a row the game halves halves the light, its colour kept");
    const float tinted[3] = {0.0f, 0.5f, 0.5f};
    ok &= expect(std::fabs(rt_live_glow(look, tinted, colour) + 150.0f) < 1e-3f && colour[0] == 0.0f && colour[1] == 1.0f,
                 "a row the game tints, tints the light");
    const float off[3] = {0.0f, 0.0f, 0.0f};
    ok &= expect(rt_live_glow(look, off, colour) == 0.0f, "a row the game turns black turns the light off");
    // Rainbow Mario (rt_glow.tsv invinciblemario, his register C0 160 0 0 in the file): the hue the game has him at.
    RtLook rainbow;
    rainbow.glow[0] = 1.0f;
    rainbow.glow[1] = rainbow.glow[2] = 0.0f;
    rainbow.glow[3] = 600.0f;
    rainbow.glow_cooked_known = true;
    rainbow.glow_cooked[0] = 160.0f / 255.0f;
    rainbow.glow_cooked[1] = rainbow.glow_cooked[2] = 0.0f;
    const float file_red[3] = {160.0f / 255.0f, 0.0f, 0.0f};
    ok &= expect(std::fabs(rt_live_glow(rainbow, file_red, colour) - 600.0f) < 1e-2f && colour[0] == 1.0f && colour[1] == 0.0f && colour[2] == 0.0f,
                 "the file's red: the table's own light");
    const float green[3] = {0.0f, 180.0f / 255.0f, 0.0f};
    ok &= expect(std::fabs(rt_live_glow(rainbow, green, colour) - 675.0f) < 1.0f && colour[0] == 0.0f && colour[1] == 1.0f && colour[2] == 0.0f,
                 "his register turned green: a green light, no cyan");
    const float violet[3] = {20.0f / 255.0f, 20.0f / 255.0f, 200.0f / 255.0f};
    ok &= expect(rt_live_glow(rainbow, violet, colour) > 0.0f && colour[2] == 1.0f && std::fabs(colour[0] - 0.1f) < 1e-3f && std::fabs(colour[1] - 0.1f) < 1e-3f,
                 "blue: each channel by its own value");
    rainbow.glow_cooked[0] = 0.0f;
    ok &= expect(rt_live_glow(rainbow, file_red, colour) > 600.0f && colour[0] == 1.0f && colour[1] == 0.0f, "a row cooked black lights by its live value");
    // Flags 2 (byte 101): a back-face twin is hidden and a twin; the review's hidden alone is no twin; a lens is a lens.
    std::uint8_t flagged[kRtmtBytes]{};
    flagged[0] = kRtmtWater;
    flagged[kRtmtFlags2At] = kRtmtTwin2;
    RtLook twin;
    rt_look_of_record(flagged, twin);
    ok &= expect(twin.twin && twin.hidden && !twin.lens, "a back-face twin: hidden as a twin");
    flagged[kRtmtFlags2At] = kRtmtHidden2;
    rt_look_of_record(flagged, twin);
    ok &= expect(!twin.twin && twin.hidden, "the review's hidden: hidden, no twin");
    flagged[kRtmtFlags2At] = 0u;
    rt_look_of_record(flagged, twin);
    ok &= expect(!twin.twin && !twin.hidden && !twin.lens, "no flag: neither");
    flagged[kRtmtFlags2At] = kRtmtLens2 | kRtmtHidden2;
    rt_look_of_record(flagged, twin);
    ok &= expect(twin.lens && twin.hidden && !twin.twin, "a black hole's core: a lens, hidden");
    // Lit, its colour not rising with light (HIT2_COLOUR_UNLIT): read as such, and only by its bit.
    ok &= expect(!twin.colour_unlit, "no colour-unlit bit: lit as its ambient says");
    flagged[kRtmtFlags2At] = kRtmtColourUnlit2;
    rt_look_of_record(flagged, twin);
    ok &= expect(twin.colour_unlit && !twin.hidden && !twin.lens, "the colour-unlit bit: colour unlit, nothing else");
    ok &= expect(!twin.raster, "no raster bit: in the tracer's scene");
    flagged[kRtmtFlags2At] = kRtmtRaster2;
    rt_look_of_record(flagged, twin);
    ok &= expect(twin.raster && !twin.hidden && !twin.colour_unlit, "the raster bit: left to the game, not hidden");
    // A painted material shows itself unless the cook de-baked it (HIT2_PAINTED_LIT); no other class ever does.
    flagged[0] = kRtmtPainted;
    flagged[kRtmtFlags2At] = 0u;
    rt_look_of_record(flagged, twin);
    ok &= expect((twin.index & kRtLookShowsItself) != 0u, "painted, its light painted in: it shows itself");
    flagged[kRtmtFlags2At] = kRtmtPaintedLit2;
    rt_look_of_record(flagged, twin);
    ok &= expect((twin.index & kRtLookShowsItself) == 0u, "painted and de-baked: lit as any surface");
    ok &= expect(twin.painted_lit && !twin.colour_unlit, "painted and de-baked: shown whole, lit again");
    flagged[0] = 0u;  // a dielectric
    flagged[kRtmtFlags2At] = 0u;
    rt_look_of_record(flagged, twin);
    ok &= expect(twin.index == 0u, "a dielectric never shows itself");
    flagged[kRtmtFlags2At] = kRtmtPaintedLit2;
    rt_look_of_record(flagged, twin);
    ok &= expect(!twin.painted_lit, "a dielectric is never a de-baked painted one, whatever its bit");
    flagged[kRtmtFlags2At] = 0u;
    // Water's wave scale (byte 102) in word 15 bits 20-27, a water class's alone.
    flagged[0] = kRtmtWater;
    flagged[kRtmtWaveScaleAt] = 115u;
    rt_look_of_record(flagged, twin);
    ok &= expect((twin.index >> 20u & 255u) == 115u, "water's wave scale");
    ok &= expect(rt_look_body_water(twin), "a water sheet is a body's surface: the traced rings take its place");
    flagged[kRtmtWaveScaleAt] = 0u;
    rt_look_of_record(flagged, twin);
    ok &= expect(!rt_look_body_water(twin), "a water model's wall (wave scale 0) is none: it stays beside the rings");
    flagged[kRtmtWaveScaleAt] = 115u;
    flagged[0] = kRtmtGlass;
    rt_look_of_record(flagged, twin);
    ok &= expect((twin.index >> 20u & 255u) == 0u && !rt_look_body_water(twin), "glass has no waves");
    return ok;
}

// The quality presets as the parts' levels (rt_walk.h rt_parts_of_quality): each part's two bits, Ultra's second ray.
bool the_quality_presets_set_each_part() {
    bool ok = true;
    const auto level = [](std::uint32_t parts, unsigned part) { return parts >> (part * 2u) & 3u; };
    const std::uint32_t low = rt_parts_of_quality(0u), medium = rt_parts_of_quality(1u), high = rt_parts_of_quality(2u),
                        ultra = rt_parts_of_quality(3u);
    ok &= expect(level(low, 0u) == 2u && level(low, 2u) == 1u && level(low, 3u) == 1u && level(low, 5u) == 0u,
                 "Low: the sun at medium, the sky's light alone for the bounce, reflections low, no volume");
    bool all_medium = true, all_high = true;
    for (unsigned part = 0u; part < 6u; ++part) {
        all_medium &= level(medium, part) == 2u;
        all_high &= level(high, part) == 3u && level(ultra, part) == 3u;
    }
    ok &= expect(all_medium && all_high, "Medium every part at medium; High and Ultra every part at high");
    for (unsigned part = 0u; part < kRtPartCount; ++part) {
        ok &= expect(rt_part_level(ultra, part) == 4u && rt_part_level(high, part) == 3u, "Ultra every part at ultra, High none");
    }
    ok &= expect((ultra & kRtPartsTwoRays) != 0u && (high & kRtPartsTwoRays) == 0u, "Ultra alone traces two reflection rays");
    ok &= expect(rt_parts_of_quality(4u) == 0u && rt_parts_of_quality(9u) == 0u && RtFrameInput{}.parts == high,
                 "past Ultra is no preset: no part traced (never Ultra in silence); a frame's own is High");
    // The menu's levels: each preset's levels give the preset's own parts; Ultra every part's Ultra bit.
    for (unsigned quality = 0u; quality < 4u; ++quality) {
        unsigned levels[6]{};
        galaxy::render::RenderConfig::ray_tracing_preset_levels(quality, levels);
        ok &= expect(rt_parts_of_levels(levels) == rt_parts_of_quality(quality), "a preset's levels are its parts");
        // One part off (the clear layer while its passes are made, RTQA-051): that part 0, every other as it was.
        for (unsigned part = 0; part < kRtPartCount; ++part) {
            const std::uint32_t without = rt_parts_without(rt_parts_of_quality(quality), part);
            bool others = rt_part_level(without, part) == 0u && (part != 3u || (without & kRtPartsTwoRays) == 0u);
            for (unsigned other = 0; other < kRtPartCount; ++other) {
                others &= other == part || rt_part_level(without, other) == rt_part_level(rt_parts_of_quality(quality), other);
            }
            ok &= expect(others, "a part taken off is off, the rest as they were");
        }
    }
    ok &= expect((ultra & kRtPartsAllUltra) == kRtPartsAllUltra && (high & kRtPartsAllUltra) == 0u,
                 "Ultra sets every part's Ultra bit");
    {
        const unsigned custom[6] = {0u, 4u, 1u, 9u, 2u, 3u};
        const std::uint32_t parts = rt_parts_of_levels(custom);
        ok &= expect(level(parts, 0u) == 0u && level(parts, 1u) == 3u && level(parts, 2u) == 1u && level(parts, 3u) == 3u &&
                         level(parts, 4u) == 2u && level(parts, 5u) == 3u,
                     "custom levels: off, ultra at high, low, past ultra at high, medium, high");
        ok &= expect((parts & (1u << (kRtPartUltraShift + 1u))) != 0u && (parts & (1u << (kRtPartUltraShift + 3u))) != 0u &&
                         (parts & kRtPartsTwoRays) != 0u && (parts & (1u << (kRtPartUltraShift + 5u))) == 0u,
                     "an ultra part has its bit; the reflections at ultra trace two rays");
    }
    // The log's names read every part's level back from the word (rt_part_level), every level of every part.
    bool read_back = true;
    for (unsigned part = 0u; part < kRtPartCount; ++part) {
        for (unsigned set = 0u; set <= 4u; ++set) {
            unsigned levels[kRtPartCount] = {2u, 0u, 4u, 1u, 3u, 2u};
            levels[part] = set;
            const std::uint32_t parts = rt_parts_of_levels(levels);
            for (unsigned p = 0u; p < kRtPartCount; ++p) {
                read_back &= rt_part_level(parts, p) == levels[p];
            }
        }
    }
    ok &= expect(read_back && rt_part_level(ultra, 3u) == 4u && rt_part_level(high, 3u) == 3u && rt_part_level(low, 5u) == 0u,
                 "every part's level reads back from the parts word, ultra apart from high");
    return ok;
}

// Every one of the 5^6 = 15,625 vectors of the six parts' levels (0 off .. 4 ultra), as Custom asks for them
// (rt_parts_of_request): each part's level reads back from the word; a part's Ultra bit is set exactly at level 4; the
// second reflection ray exactly with the reflections at 4; no bit outside the parts' fields; each preset is its own
// vector's word, and a request no menu makes (a level past 4, a preset past Ultra) traces nothing and says so.
bool every_custom_vector_is_its_own_word() {
    bool ok = true;
    constexpr std::uint32_t kFields = 0xFFFu | kRtPartsTwoRays | kRtPartsAllUltra;
    unsigned bad_level = 0u, bad_ultra = 0u, bad_rays = 0u, bad_field = 0u, bad_valid = 0u, vectors = 0u;
    std::vector<std::uint32_t> words;
    words.reserve(15625u);
    unsigned levels[kRtPartCount]{};
    for (unsigned v = 0; v < 15625u; ++v) {
        for (unsigned p = 0, rest = v; p < kRtPartCount; ++p, rest /= 5u) {
            levels[p] = rest % 5u;
        }
        const RtPartsRequest request = rt_parts_of_request(true, 9u, levels);  // Custom: the preset is not read
        bad_valid += request.valid ? 0u : 1u;
        for (unsigned p = 0; p < kRtPartCount; ++p) {
            bad_level += rt_part_level(request.parts, p) == levels[p] ? 0u : 1u;
            bad_ultra += ((request.parts >> (kRtPartUltraShift + p) & 1u) != 0u) == (levels[p] == 4u) ? 0u : 1u;
        }
        bad_rays += ((request.parts & kRtPartsTwoRays) != 0u) == (levels[3] == 4u) ? 0u : 1u;
        bad_field += (request.parts & ~kFields) == 0u ? 0u : 1u;
        words.push_back(request.parts);
        ++vectors;
    }
    std::sort(words.begin(), words.end());
    const bool distinct = std::adjacent_find(words.begin(), words.end()) == words.end();
    ok &= expect(vectors == 15625u && bad_valid == 0u && bad_level == 0u && bad_ultra == 0u && bad_rays == 0u && bad_field == 0u && distinct,
                 "every one of the 15,625 custom vectors: its levels read back, Ultra bits and the second ray exactly at 4, "
                 "nothing outside the parts' fields, no two vectors one word");
    if (!ok) {
        std::fprintf(stderr, "  vectors %u: valid %u, level %u, ultra %u, rays %u, field %u, distinct %d\n", vectors, bad_valid,
                     bad_level, bad_ultra, bad_rays, bad_field, distinct ? 1 : 0);
    }
    for (unsigned quality = 0u; quality < kRtPresetCount; ++quality) {
        galaxy::render::RenderConfig::ray_tracing_preset_levels(quality, levels);
        const RtPartsRequest preset = rt_parts_of_request(false, quality, levels);
        ok &= expect(preset.valid && preset.parts == rt_parts_of_quality(quality) &&
                         rt_parts_of_request(true, 9u, levels).parts == preset.parts,
                     "a preset's request is its parts, and Custom set to its levels is the same word");
    }
    const unsigned past[kRtPartCount] = {3u, 3u, 5u, 3u, 3u, 3u};
    const RtPartsRequest refused_level = rt_parts_of_request(true, 2u, past);
    const RtPartsRequest refused_preset = rt_parts_of_request(false, 4u, levels);
    ok &= expect(!refused_level.valid && refused_level.parts == 0u && !refused_preset.valid && refused_preset.parts == 0u,
                 "a level past ultra, or preset 4 (no path-traced preset in v2): refused, no part traced");
    return ok;
}

// The readiness the settings show while ray tracing gets ready (rt_stages.h rt_readiness, one word): every field reads
// back, the passes left held at 65,535, and an empty readiness is ray tracing not asked for.
bool the_readiness_reads_back() {
    bool ok = true;
    rt::note_rt_readiness({true, false, rt::kRtWaitPasses | rt::kRtWaitForms, 36u});
    const rt::RtReadiness waiting = rt::rt_readiness();
    ok &= expect(waiting.requested && !waiting.active && waiting.waiting_for == (rt::kRtWaitPasses | rt::kRtWaitForms) &&
                     waiting.passes_left == 36u,
                 "a start waiting for its passes and for the forms: each field as noted");
    rt::note_rt_readiness({true, false, rt::kRtWaitPasses, 100000u});
    ok &= expect(rt::rt_readiness().passes_left == 0xFFFFu, "the passes left held at 65,535");
    rt::note_rt_readiness({true, true, 0u, 0u});
    const rt::RtReadiness on = rt::rt_readiness();
    ok &= expect(on.requested && on.active && on.waiting_for == 0u, "started: active, waiting for nothing");
    rt::note_rt_readiness({});
    const rt::RtReadiness off = rt::rt_readiness();
    ok &= expect(!off.requested && !off.active && off.waiting_for == 0u && off.passes_left == 0u, "off: nothing asked for");
    return ok;
}

// The presets and levels as a table for the settings (Agent 1's menu): rt_walk_tests --preset-map PATH writes it.
bool write_preset_map(const char* path) {
    std::string text;
    char line[1024];
    const auto put = [&](const char* format, auto... values) {
        std::snprintf(line, sizeof line, format, values...);
        text += line;
    };
    static constexpr const char* kPresetNames[] = {"low", "medium", "high", "ultra"};
    static constexpr const char* kPartNames[] = {"sun", "lights", "gi", "reflections", "clear", "volume"};
    static constexpr const char* kLevelNames[] = {"off", "low", "medium", "high", "ultra"};
    put("# rt-preset-map/1: made by galaxy_rt_walk_tests --preset-map (rt_walk.h rt_parts_of_request).\n"
                    "# A request is a preset (0..3) or Custom's six levels (0 off, 1 low, 2 medium, 3 high, 4 ultra) in this\n"
                    "# part order; the renderer traces the word. Every one of the 5^6 level vectors is valid and distinct; a\n"
                    "# preset past 3 or a level past 4 is refused (no part traced, one log line). v2 has no fifth preset.\n");
    put("kind\tname\tsun\tlights\tgi\treflections\tclear\tvolume\tword\n");
    unsigned levels[kRtPartCount]{};
    for (unsigned quality = 0u; quality < kRtPresetCount; ++quality) {
        galaxy::render::RenderConfig::ray_tracing_preset_levels(quality, levels);
        put("preset\t%s", kPresetNames[quality]);
        for (unsigned p = 0; p < kRtPartCount; ++p) {
            put("\t%u", levels[p]);
        }
        put("\t0x%05x\n", static_cast<unsigned>(rt_parts_of_quality(quality)));
    }
    for (unsigned p = 0; p < kRtPartCount; ++p) {
        for (unsigned level = 0u; level <= 4u; ++level) {
            unsigned one[kRtPartCount]{};
            one[p] = level;
            put("level\t%s=%s", kPartNames[p], kLevelNames[level]);
            for (unsigned q = 0; q < kRtPartCount; ++q) {
                put("\t%u", one[q]);
            }
            put("\t0x%05x\n", static_cast<unsigned>(rt_parts_of_levels(one)));
        }
    }
    std::ofstream out(path, std::ios::binary);
    out << text;
    return static_cast<bool>(out.flush());
}

// Every mix of the parts plans a graph whose passes each find their inputs written earlier in the frame (or a pair's
// frame before, or a read the pass may go without), and ends in the apply: no part needs another to run, and none
// reads an image no pass of its frame wrote (no black output, no unwritten read). With a part off its passes are not
// planned; the radiance cache and the shading frame run wherever a part that shades hits does.
bool every_mix_of_parts_plans_a_whole_graph() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    RtWalk started;
    ok &= expect(started.start(nullptr, nullptr), "the walk starts");
    for (unsigned mix = 0u; mix < 64u; ++mix) {
        RtPlanInput in = traced();
        in.sun = (mix & 1u) != 0u;
        in.lamps = (mix & 2u) != 0u;
        in.indirect = (mix & 4u) != 0u;
        in.reflect = (mix & 8u) != 0u;
        in.clear = (mix & 16u) != 0u;
        in.volume = (mix & 32u) != 0u;
        const RtPlan plan = rt_plan(in);
        std::array<bool, kRtResCount> written{};
        const std::uint32_t after = plan.cache ? 2u : 1u;  // (the cache's means, past every reader)
        bool whole = plan.count >= after && kRtNodes[plan.nodes[plan.count - after]].shader == RtShader::Apply;
        bool sun = false, lights = false, indirect = false, reflect = false, clear = false, volume = false, cache = false;
        bool quiet = true;
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            const RtNode& node = kRtNodes[plan.nodes[n]];
            for (const RtRes res : node.reads) {
                if (res != RtRes::None && rt_res_base(res) == res && !rt_optional_read(node, res) && !written[static_cast<std::size_t>(res)]) {
                    std::cerr << "  mix " << mix << ": " << node.name << " reads " << rt_res_info(res).name << " no pass wrote\n";
                    whole = false;
                }
            }
            for (const RtRes res : node.reads) {
                const bool held =
                    // (The radiance cache takes the sun and the lamps as traced: a cell is a mean of many frames.)
                    (res == RtRes::SunRaw || res == RtRes::LightsRaw) && node.shader == RtShader::SharcUpdate ? true
                    : res == RtRes::SunRaw ? node.shader == RtShader::Indirect || node.shader == RtShader::ReflectOut || node.shader == RtShader::Apply
                    : res == RtRes::LightsRaw || res == RtRes::LightsSpec || res == RtRes::IndirectRaw || res == RtRes::ReflectRaw
                        ? node.shader == RtShader::NrdPack || rt_shows_signal(node)
                    : res == RtRes::Clear ? node.shader == RtShader::ClearTime
                                          : true;
                if (!held) {
                    std::cerr << "  mix " << mix << ": " << node.name << " reads " << rt_res_info(res).name << " as traced\n";
                    quiet = false;
                }
            }
            for (const RtRes res : node.writes) {
                written[static_cast<std::size_t>(res)] = res != RtRes::None || written[static_cast<std::size_t>(res)];
            }
            sun = sun || (node.shader == RtShader::Sun && !node.clear);
            lights = lights || (node.shader == RtShader::Lights && !node.indirect);
            indirect = indirect || node.shader == RtShader::Indirect;
            reflect = reflect || node.shader == RtShader::Reflect;
            clear = clear || node.shader == RtShader::Transmit;
            volume = volume || node.shader == RtShader::Volume;
            cache = cache || node.shader == RtShader::SharcUpdate;
        }
        ok &= expect(whole, "a mix of parts plans a graph with every input written");
        ok &= expect(quiet, "in no mix of parts does a signal but the sun reach the picture past the denoiser");
        ok &= expect(sun == in.sun && lights == in.lamps && indirect == in.indirect && reflect == in.reflect && clear == in.clear &&
                         volume == in.volume && cache == (in.indirect || in.reflect || in.clear),
                     "each part's passes are planned with it alone; the cache with any part that reads it");
    }
    return ok;
}

// The real-time plan by levels (rt_schedule, RtWalk::frame): every node once; a node one level past each node it needs
// (rt_node_needs: what it reads, what it overwrites, the cache, the visibility buffers); none of a level needs another of
// it, so its passes share one batch of barriers; every input, optional ones too, written before it is read, as in the
// plan's own order; fewer levels than passes. Over every mix of the six parts, with and without the guides.
bool the_schedule_keeps_every_need_and_batches_levels() {
    bool ok = true;
    rt::fake::ScopedRtOn on;  // a plan needs a started tracer
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    int most_more = 0;  // levels a frame takes past its own at a wider plan's
    for (unsigned mix = 0u; mix < 128u; ++mix) {
        RtPlanInput in = traced();
        in.sun = (mix & 1u) != 0u;
        in.lamps = (mix & 2u) != 0u;
        in.indirect = (mix & 4u) != 0u;
        in.reflect = (mix & 8u) != 0u;
        in.clear = (mix & 16u) != 0u;
        in.volume = (mix & 32u) != 0u;
        in.guides = (mix & 64u) != 0u;
        const RtPlan plan = rt_plan(in);
        const RtSchedule schedule = rt_schedule(plan);
        bool once = plan.count > 2u && schedule.count == plan.count;
        std::array<int, kRtNodeCount> at{};
        at.fill(-1);
        for (std::uint32_t n = 0; n < schedule.count; ++n) {
            once = once && at[schedule.nodes[n]] < 0 && (n == 0u || schedule.level[n] >= schedule.level[n - 1u]);
            at[schedule.nodes[n]] = static_cast<int>(n);
        }
        bool needs_kept = true, level_free = true;
        for (std::uint32_t a = 0; a < plan.count; ++a) {
            for (std::uint32_t b = a + 1u; b < plan.count; ++b) {
                const RtNode& first = kRtNodes[plan.nodes[a]];
                const RtNode& second = kRtNodes[plan.nodes[b]];
                const int pa = at[plan.nodes[a]], pb = at[plan.nodes[b]];
                if (pa < 0 || pb < 0) {
                    continue;
                }
                if (rt_node_needs(second, first) && !(schedule.level[pb] > schedule.level[pa])) {
                    std::cerr << "  mix " << mix << ": " << second.name << " needs " << first.name << " but is not past its level\n";
                    needs_kept = false;
                }
                if (schedule.level[pa] == schedule.level[pb] && (rt_node_needs(second, first) || rt_node_needs(first, second))) {
                    level_free = false;
                }
            }
        }
        // The same nodes at the levels of a plan that has the clear layer, the air, the lamps and the lines too (RtWalk::layout_plan): each once, every need
        // kept, at the cost of a few levels more.
        RtPlanInput wide = in;
        wide.clear = wide.volume = wide.lamps = wide.lines = true;
        const RtSchedule within = rt_schedule_in(rt_plan(wide), plan);
        std::array<int, kRtNodeCount> level{};
        level.fill(-1);
        std::uint32_t own_levels = 0u, levels_within = 0u;
        for (std::uint32_t n = 0; n < within.count; ++n) {
            level[within.nodes[n]] = within.level[n];
            levels_within += n == 0u || within.level[n] != within.level[n - 1u] ? 1u : 0u;
        }
        for (std::uint32_t n = 0; n < schedule.count; ++n) {
            own_levels += n == 0u || schedule.level[n] != schedule.level[n - 1u] ? 1u : 0u;
        }
        bool within_kept = within.count == plan.count;
        for (std::uint32_t a = 0; a < plan.count; ++a) {
            within_kept = within_kept && level[plan.nodes[a]] >= 0;
            for (std::uint32_t b = a + 1u; b < plan.count; ++b) {
                within_kept = within_kept && (!rt_node_needs(kRtNodes[plan.nodes[b]], kRtNodes[plan.nodes[a]]) ||
                                              level[plan.nodes[b]] > level[plan.nodes[a]]);
            }
        }
        most_more = std::max(most_more, static_cast<int>(levels_within) - static_cast<int>(own_levels));
        ok &= expect(within_kept, "at a wider plan's levels, every node once and past what it needs");
        // In the scheduled order every read (optional ones too) of an image this plan writes comes after its write.
        std::array<bool, kRtResCount> writes{}, written{};
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            for (const RtRes res : kRtNodes[plan.nodes[n]].writes) {
                writes[static_cast<std::size_t>(res)] = res != RtRes::None || writes[static_cast<std::size_t>(res)];
            }
        }
        bool reads_written = true;
        for (std::uint32_t n = 0; n < schedule.count; ++n) {
            const RtNode& node = kRtNodes[schedule.nodes[n]];
            for (const RtRes res : node.reads) {
                if (res != RtRes::None && rt_res_base(res) == res && writes[static_cast<std::size_t>(res)] &&
                    !written[static_cast<std::size_t>(res)] && !(node.shader == RtShader::Sun && res == RtRes::SunOut)) {  // (the frame before's shadow)
                    std::cerr << "  mix " << mix << ": " << node.name << " reads " << rt_res_info(res).name << " before it is written\n";
                    reads_written = false;
                }
            }
            for (const RtRes res : node.writes) {
                written[static_cast<std::size_t>(res)] = res != RtRes::None || written[static_cast<std::size_t>(res)];
            }
        }
        // Read straight from the nodes' lists (not through rt_node_needs): two nodes of one level never touch one image
        // with a write (this frame's images; a history read is the frame before's).
        bool level_apart = true;
        for (std::uint32_t a = 0; a < schedule.count; ++a) {
            for (std::uint32_t b = a + 1u; b < schedule.count && schedule.level[b] == schedule.level[a]; ++b) {
                const RtNode& one = kRtNodes[schedule.nodes[a]];
                const RtNode& two = kRtNodes[schedule.nodes[b]];
                const auto touches = [](const RtNode& node, RtRes res, bool reads) {
                    for (const RtRes w : node.writes) {
                        if (w == res) {
                            return true;
                        }
                    }
                    for (const RtRes r : node.reads) {
                        if (reads && r == res && rt_res_base(r) == r) {
                            return true;
                        }
                    }
                    return false;
                };
                for (const RtRes w : one.writes) {
                    level_apart = level_apart && (w == RtRes::None || !touches(two, w, true));
                }
                for (const RtRes w : two.writes) {
                    level_apart = level_apart && (w == RtRes::None || !touches(one, w, true));
                }
            }
        }
        ok &= expect(level_apart, "no two nodes of a level write an image the other reads or writes");
        ok &= expect(once, "the schedule lists every planned node once, by level");
        ok &= expect(needs_kept, "a node is recorded a level past every node it needs");
        ok &= expect(level_free, "no node of a level needs another of the same level");
        ok &= expect(reads_written, "every image is written before a node of the schedule reads it");
        // (One part's rays, the denoiser's passes and the composite are a chain, each reading the one before: a second part runs beside the first.)
        const bool several = std::popcount(mix & 63u) >= 2;
        ok &= expect(!several || schedule.levels < plan.count, "a plan of several parts takes fewer levels than passes");
        if (mix == 127u) {
            std::cout << "a plan without water or air at the levels of one with them: at most " << most_more << " levels more\n";
            ok &= expect(most_more <= 4, "which are few");
        }
    }
    // The rules alone, on nodes made for it (today's real-time graph has no edge that is a write after a read alone, so
    // the graph cannot show that rule): a later writer of what an earlier node reads or writes waits for it; readers of
    // one image, and a reader of an image's history, do not wait for each other.
    {
        const RtNode reads_sun{RtShader::Indirect, "reads", {RtRes::SunRaw}, {RtRes::Motion}, RtCache::None, RtGrid::Tiles, 0u, 0u};
        const RtNode writes_sun{RtShader::Sun, "writes", {}, {RtRes::SunRaw}, RtCache::None, RtGrid::Pixels, 0u, 0u};
        const RtNode also_reads{RtShader::Indirect, "also", {RtRes::SunRaw}, {RtRes::Material}, RtCache::None, RtGrid::Tiles, 0u, 0u};
        const RtNode writes_tiles{RtShader::Surface, "tiles", {}, {RtRes::Motion}, RtCache::None, RtGrid::Tiles, 0u, 0u};
        ok &= expect(rt_node_needs(writes_sun, reads_sun), "a write after a read waits for the read");
        ok &= expect(rt_node_needs(writes_tiles, reads_sun), "a write after a write waits for it");
        ok &= expect(rt_node_needs(reads_sun, writes_sun), "a read after a write waits for the write");
        ok &= expect(!rt_node_needs(also_reads, reads_sun) && !rt_node_needs(reads_sun, also_reads), "two readers do not wait");
    }
    // The whole real-time graph: the sun and the glowing lines start side by side after the surfaces.
    RtPlanInput all = traced();
    all.lamps = all.lines = all.indirect = all.reflect = all.clear = all.volume = true;
    const RtPlan plan = rt_plan(all);
    const RtSchedule schedule = rt_schedule(plan);
    int sun_level = -1, lines_level = -1, lines_at = -1, reflect_at = -1, lights_level = -1, cache_level = -1, gather_level = -1, first_filter = -1;
    for (std::uint32_t n = 0; n < schedule.count; ++n) {
        const std::string_view name = kRtNodes[schedule.nodes[n]].name;
        sun_level = name == "sun-shade" ? static_cast<int>(schedule.level[n]) : sun_level;
        lines_level = name == "lines" ? static_cast<int>(schedule.level[n]) : lines_level;
        lines_at = name == "lines" ? static_cast<int>(n) : lines_at;
        reflect_at = name == "reflect-trace" ? static_cast<int>(n) : reflect_at;
        lights_level = name == "lights" ? static_cast<int>(schedule.level[n]) : lights_level;
        cache_level = name == "sharc-update" ? static_cast<int>(schedule.level[n]) : cache_level;
        gather_level = name == "indirect-trace" ? static_cast<int>(schedule.level[n]) : gather_level;
        first_filter = name == "nrd-pack" ? static_cast<int>(schedule.level[n]) : first_filter;
    }
    ok &= expect(gather_level >= 0 && gather_level <= lights_level && cache_level > lights_level && cache_level <= first_filter,
                 "the cache's paths begin on this frame's lamps no later than the pass that holds the signals, and neither the gather nor the reflections wait for them");
    ok &= expect(sun_level >= 0 && sun_level == lines_level, "the sun and the glowing lines share a level");
    ok &= expect(reflect_at >= 0 && reflect_at < lines_at, "in their level the reflections' rays come before the lines, which cast none");
    ok &= expect(schedule.levels * 2u <= schedule.count + 4u, "the whole graph runs in about half as many levels as passes");
    // The clear layer waits for none of this frame's lamps, bounce, mirrors and denoiser, whoever denoises: what stands behind it takes the frame
    // before's light. All it needs, and all that needs, is gone through. Planted: the light through glass from this frame's picture.
    for (const bool raw : {false, true}) {
        RtPlanInput with = all;
        with.guides = raw;
        const RtPlan of = rt_plan(with);
        const auto waits_for = [&of](const RtNode* swapped) {
            std::array<bool, kRtNodeCount> needed{};
            std::string found;
            for (std::uint32_t j = of.count; j-- != 0u;) {
                const RtNode& later = swapped != nullptr && kRtNodes[of.nodes[j]].shader == RtShader::Transmit ? *swapped : kRtNodes[of.nodes[j]];
                needed[j] = needed[j] || (later.clear && later.shader != RtShader::Apply);
                if (!needed[j]) {
                    continue;
                }
                if (later.shader == RtShader::Lights || later.shader == RtShader::RawHold || later.shader == RtShader::Reflect ||
                    (later.indirect && !rt_keeps_cache(later))) {
                    found = later.name;
                }
                for (std::uint32_t i = 0; i < j; ++i) {
                    needed[i] = needed[i] || rt_node_needs(later, kRtNodes[of.nodes[i]]);
                }
            }
            return found;
        };
        const std::string found = waits_for(nullptr);
        ok &= expect(found.empty(), ("the clear layer waits for no light of this frame's: " + found).c_str());
        const auto glass = std::ranges::find_if(kRtNodes, [&](const RtNode& node) { return node.shader == RtShader::Transmit; });
        ok &= expect(glass != std::end(kRtNodes), "the light through glass has a node");
        RtNode late = *glass;
        late.reads[7] = RtRes::LightSeen;
        ok &= expect(!waits_for(&late).empty(), "planted: glass lit by this frame's picture waits for it");
    }
    std::cout << "  the whole graph: " << schedule.count << " passes in " << schedule.levels << " levels\n";

    // The walk prepares each level of two passes or more in one batch, and records the same passes as before.
    rt::fake::reset_log();
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));
    ++world.frame_index;
    const RtFrameReport frame = walk.frame(world.input());
    ok &= expect(frame.recorded == real_time_nodes() && rt::fake::log().prepares != 0u &&
                     rt::fake::log().prepared_passes >= 2u * rt::fake::log().prepares,
                 "a frame's levels are prepared together and every pass is recorded");
    ok &= expect(walk.pass_times().walk_frames == 0u && rt_pass_times_line(walk.pass_times()).empty(),
                 "without rt-pass-times nothing is timed and no line is made");
    RtPassTimes times;
    times.width = 2560u;
    times.height = 1440u;
    times.parts = kRtPartsHigh;
    times.walk_ms = 9.0;
    times.walk_frames = 3u;
    times.passes = 20u;
    times.levels = 9u;
    times.ms[0] = 0.6;
    times.frames[0] = 3u;
    ok &= expect(rt_pass_times_line(times) == "2560x1440 parts 0xFFF, mean of 3 frames: walk 3.000 ms (20 passes in 9 levels); primary-vis 0.200",
                 "the pass times' line names the size, the parts, the walk's mean and each timed pass's");
    walk.stop();
    return ok;
}

// A normal-less clear mesh's smooth normals (rt_smooth_corner_normals): two strips meeting at a fold, the shared edge's
// vertices repeated in each (as a strip list keeps them), take one normal across the seam, the faces' area-weighted
// mean; a flat corner keeps its face's; a degenerate place none.
bool a_normal_less_clear_mesh_is_smooth_across_strips() {
    bool ok = true;
    const float corners[][3] = {
        {0, 0, 0}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}, {0, 0, 1}, {1, 0, 1},  // strip A: flat, up
        {1, 0, 0}, {1, 0, 1}, {2, 1, 0}, {2, 1, 0}, {1, 0, 1}, {2, 1, 1},  // strip B: tilted 45 degrees, its own copies of x = 1
        {5, 5, 5}, {5, 5, 5}, {6, 5, 5},                                    // a degenerate face alone
    };
    constexpr std::uint32_t n = 15u;
    std::uint32_t places[n * 3u];
    std::memcpy(places, corners, sizeof(places));
    float normals[n * 3u];
    rt_smooth_corner_normals(places, n, normals);
    const auto close_to = [&](std::uint32_t c, float x, float y, float z) {
        const float* v = normals + c * 3u;
        return std::fabs(v[0] - x) < 1e-5f && std::fabs(v[1] - y) < 1e-5f && std::fabs(v[2] - z) < 1e-5f;
    };
    const float s = 1.0f / std::sqrt(10.0f);  // at (1, 0, 0): (0, 1, 0) twice and (-1, 1, 0) once: (-1, 3, 0)
    ok &= expect(close_to(2u, -s, 3.0f * s, 0.0f) && close_to(3u, -s, 3.0f * s, 0.0f) && close_to(6u, -s, 3.0f * s, 0.0f),
                 "the shared place takes one normal in both strips, the faces' area-weighted mean");
    const float t = 1.0f / std::sqrt(13.0f);  // at (1, 0, 1): (0, 1, 0) once, (-1, 1, 0) twice: (-2, 3, 0)
    ok &= expect(close_to(5u, -2.0f * t, 3.0f * t, 0.0f) && close_to(7u, -2.0f * t, 3.0f * t, 0.0f) && close_to(10u, -2.0f * t, 3.0f * t, 0.0f),
                 "the seam's far corner too");
    ok &= expect(close_to(0u, 0.0f, 1.0f, 0.0f), "a flat corner keeps its face's normal");
    const float h = 1.0f / std::sqrt(2.0f);
    ok &= expect(close_to(8u, -h, h, 0.0f) && close_to(11u, -h, h, 0.0f), "the tilted strip's own corners its face's");
    ok &= expect(close_to(12u, 0.0f, 0.0f, 0.0f) && close_to(14u, 0.0f, 0.0f, 0.0f), "a degenerate place has none");
    return ok;
}

// Which model meshes take a spine (frame_core.h mesh_wants_spine): a long box or a thin surface whatever it is, and a
// glowing mesh wider than one lamp holds (Good Egg's capsule lamps, RTAAA-033); a plain wide one, or a small glowing
// one, none.
bool a_glowing_room_takes_a_spine() {
    bool ok = true;
    const float room[3] = {1800.0f, 1800.0f, 3250.0f}, lamp[3] = {100.0f, 200.0f, 300.0f}, rail[3] = {20.0f, 20.0f, 900.0f};
    const float wide_area = 0.9f * 3250.0f * 3250.0f;  // a solid surface: not thin
    ok &= expect(mesh_wants_spine(room, wide_area, true), "a glowing room wider than one lamp takes a spine");
    ok &= expect(!mesh_wants_spine(room, wide_area, false), "the same room unlit takes none");
    ok &= expect(!mesh_wants_spine(lamp, 0.9f * 300.0f * 300.0f, true), "a glowing lamp one lamp holds takes none");
    ok &= expect(mesh_wants_spine(rail, -1.0f, false), "a long box takes one, glowing or not");
    // The RingBeamer's ring (RTAAA-049): a blended glowing ring scaled past one lamp lights as a chain along its spine;
    // the same ring opaque keeps its area light; a long rail is a chain either way.
    const float ring[3] = {26.0f, 89.0f, 89.0f};
    const float ring_area = 1.313f * 89.0f * 89.0f;
    ok &= expect(!mesh_wants_spine(ring, ring_area, true), "the ring is neither long, thin nor room-wide");
    ok &= expect(glow_lights_as_chain(ring, ring_area, true), "a blended glowing ring lights as a chain");
    ok &= expect(!glow_lights_as_chain(ring, ring_area, false), "an opaque one keeps its area light");
    ok &= expect(glow_lights_as_chain(rail, -1.0f, false), "a long rail is a chain, blended or not");
    // A glow by luminance (Melty Molten's lava sea, -500 cd/m2) is an area light, room-wide or not; by candela (the
    // capsule room's fixtures, 450 cd) a chain; long, thin or blended a chain whatever its row.
    ok &= expect(glow_lights_by_surface(-500.0f, false, false), "a lava sea by its luminance is an area light");
    ok &= expect(!glow_lights_by_surface(450.0f, false, false), "a room's fixtures by their candela are not");
    ok &= expect(!glow_lights_by_surface(-500.0f, true, false), "a long or thin glow by luminance is a chain");
    ok &= expect(!glow_lights_by_surface(-500.0f, false, true), "a blended one, which has no area light, is a chain");
    return ok;
}

// The raster's visibility word (program.hlsli NATIVE_VIS, program_table.h kProgramVis). The program set's forms: the vis
// form is the stored set's sixth, its bound forms after it. The aux forms: 5 writes the motion and the word, 6 binds them
// unwritten, 7 the clear layer's first interface (the word alone); each binds the colour, the motion and the word. The
// walk's word is the draw's frame list item from 1, each instance the next; the tracer takes it to its own item through
// the list map it uploads after the water slots, refusing a pixel with no item, one past the map or one it holds none
// for, never another item's.
bool the_raster_names_list_items() {
    bool ok = true;
    ok &= expect(kProgramVis == 5u && kProgramVariants == 6u && kProgramBoundOffset == kProgramVariants &&
                     kProgramStored == 2u * kProgramVariants,
                 "the vis form is the sixth of the program set, its bound forms after it (NBPROG05: 12 stored)");
    ok &= expect(kAuxForms == 11u && kAuxFirstInterface == 7u && kAuxSharedMotion == 8u && kAuxSharedReactive == 9u && kAuxSharedColor == 10u,
                 "eleven aux forms, the first interface the eighth, the shared pass's three the last");
    bool motion = true, vis = true, targets = true;
    const bool motion_forms[kAuxForms] = {false, true, false, false, false, true, false, true, true, false, false};
    const bool vis_binds[kAuxForms] = {false, false, false, false, false, true, true, false, false, false, false};
    const bool vis_writes[kAuxForms] = {false, false, false, false, false, true, false, true, false, false, false};
    const unsigned target_counts[kAuxForms] = {1u, 2u, 2u, 4u, 2u, 3u, 3u, 3u, 3u, 3u, 3u};
    for (unsigned aux = 0; aux < kAuxForms; ++aux) {
        motion &= aux_motion_form(aux) == motion_forms[aux];
        vis &= aux_vis(aux) == vis_binds[aux] && aux_vis_form(aux) == vis_writes[aux];
        targets &= aux_targets(aux) == target_counts[aux];
    }
    ok &= expect(motion, "the motion form is drawn for aux 1, 5, 7 and 8 (aux_motion_form)");
    ok &= expect(vis, "aux 5 and 6 bind the word, 5 and 7 write it");
    ok &= expect(targets, "aux 5, 6 and 7 bind three targets: the colour, the motion and the word; 8 to 10 the colour, the motion and the mask");
    bool forms = true;
    const unsigned plain[kAuxForms] = {kProgramBase, kProgramMotion, kProgramReactive, kProgramLayer,
                                       kProgramBase, kProgramVis, kProgramBase, kProgramVis,
                                       kProgramMotion, kProgramReactive, kProgramBase};
    for (unsigned aux = 0; aux < kAuxForms; ++aux) {
        forms &= program_form(aux, false, true) == plain[aux];
        forms &= program_form(aux, false, false) == (plain[aux] == kProgramVis ? kProgramMotion : plain[aux]);
        forms &= program_form(aux, true, true) == (plain[aux] == kProgramBase ? kProgramSample : plain[aux]);
    }
    ok &= expect(forms, "aux 5 and 7 draw the vis form (the motion form for programs without one); 0, 4, 6 and 10 the base or sample");
    // The temporal scene's shared pass (Vulkan): each form a scene draw takes has one there that writes the same, and all
    // three are drawn in one set of targets, so no pass and no recorded chunk ends between a solid and a blended draw.
    bool shared_pass = true;
    for (const unsigned aux : {0u, 1u, 2u, 4u}) {
        const unsigned form = aux_with_shared(aux);
        shared_pass &= aux_shared(form) && program_form(form, false, true) == plain[aux] && aux_motion_form(form) == aux_motion_form(aux) &&
                  aux_bound(form) == kAuxSharedMotion && aux_bound(aux) == aux;
    }
    shared_pass &= aux_with_shared(3u) == kAuxSharedReactive;
    ok &= expect(shared_pass, "the shared pass's forms write what 0, 1, 2 and 4 write, in one set of targets");
    ok &= expect(aux_with_vis(1u) == 5u && aux_with_vis(4u) == 6u && aux_with_vis(0u) == 0u && aux_with_vis(2u) == 2u &&
                     aux_with_vis(3u) == 3u,
                 "a motion draw takes the word with it; a blended one keeps its reactive or layer targets");
    ok &= expect(vis_item_of(true, 0u) == 1u && vis_item_of(true, 41u) == 42u && vis_item_of(false, 41u) == 0u &&
                     vis_item_of(true, kVisListItemsMost - 1u) == kVisListItemsMost && vis_item_of(true, kVisListItemsMost) == 0u,
                 "a draw's word is its list item from 1; one that names none, or past the word's items, 0");
    // The draw root as the programs read it (program.hlsli cbuffer Draw): the item is its seventh word, the block two
    // whole registers, Direct3D 11's forms after it.
    ok &= expect(offsetof(gpu::DrawRoot, vis_item) == 24u && sizeof(gpu::DrawRoot) == 32u && gpu::kDrawRootWords == 8u,
                 "the draw's item is the root's seventh word, the root two registers");
    {
        const std::filesystem::path hlsli = std::filesystem::path(__FILE__).parent_path().parent_path() / "materials" / "program.hlsli";
        std::ifstream file(hlsli);
        std::stringstream text;
        text << file.rdbuf();
        const std::string source = text.str();
        const std::size_t block = source.find("cbuffer Draw : register(b3) {");
        const std::size_t close = source.find("#if NEBULA_VIEW_FORMS", block);
        std::vector<std::string> members;
        if (block != std::string::npos && close != std::string::npos) {
            std::istringstream lines(source.substr(block, close - block));
            std::string line;
            while (std::getline(lines, line)) {
                const std::size_t start = line.find_first_not_of(' ');
                if (start == std::string::npos || line.compare(start, 2, "//") == 0) {
                    continue;
                }
                if (line.compare(start, 5, "uint ") == 0 || line.compare(start, 6, "float ") == 0) {
                    const std::size_t name = line.find(' ', start) + 1u;
                    members.push_back(line.substr(name, line.find(';', name) - name));
                }
            }
        }
        ok &= expect(members.size() == gpu::kDrawRootWords && members.size() > 6u && members[6] == "draw_vis_item",
                     "program.hlsli's Draw block holds the root's words, draw_vis_item where DrawRoot::vis_item is");
        ok &= expect(source.find("uint2 vis : SV_Target2;") != std::string::npos &&
                         source.find("uint2(draw_vis_item + i.vis_instance, i.vis_primitive)") != std::string::npos,
                     "the vis form writes (the draw's item plus its instance, the triangle) to the third target");
        // A hand-written program's pixels name theirs too, or the raster's own colour stays on a surface the tracer holds
        // (rows 651 and 334): the triangle its pixel stage's own input, never a member of the structure both stages share.
        std::ifstream written_file(hlsli.parent_path() / "native_material.hlsli");
        std::stringstream written_text;
        written_text << written_file.rdbuf();
        const std::string written = written_text.str();
        const std::size_t shared = written.find("struct NativeVaryings {");
        ok &= expect(written.find("NativeOut native_ps(NativeVaryings i NATIVE_PS_VIS) {") != std::string::npos &&
                         written.find("#define NATIVE_PS_VIS , uint vis_primitive : SV_PrimitiveID") != std::string::npos &&
                         written.find("uint2(draw_vis_item + i.vis_instance, vis_primitive)") != std::string::npos,
                     "a hand-written program's pixel names its draw's item and its triangle");
        ok &= expect(shared != std::string::npos && written.find("SV_PrimitiveID;", shared) == std::string::npos,
                     "the structure both stages share holds no SV_PrimitiveID, which no vertex stage writes");
    }
    // The tracer's lookup through the list map.
    const std::uint32_t map[] = {0u, 5u, 1u, 9u};  // list item 0 holds no tracer item; 1 is item 4; 2 item 0; 3 item 8
    std::uint32_t item = 77u, primitive = 0u;
    ok &= expect(vis_list_lookup(rt::VisSample{vis_item_of(true, 1u), 12u}, map, item, primitive) && item == 4u && primitive == 12u,
                 "a word takes its list item to the tracer's item, its triangle kept");
    ok &= expect(!vis_list_lookup(rt::VisSample{vis_item_of(true, 0u), 3u}, map, item, primitive) && item == 0u &&
                     primitive == rt::kVisNoPrimitive,
                 "a list item the tracer holds none for names nothing");
    ok &= expect(!vis_list_lookup(rt::VisSample{}, map, item, primitive), "an undrawn pixel names nothing");
    ok &= expect(!vis_list_lookup(rt::VisSample{5u, 3u}, map, item, primitive), "a list item past the map names nothing");
    // A batched call (a mesh's instances, consecutive list items): instance k names list item first + k.
    bool batch = true;
    for (std::uint32_t k = 0; k < 3u; ++k) {
        const rt::VisSample word{vis_item_of(true, 1u) + k, 7u};
        batch &= vis_list_lookup(word, map, item, primitive) && item == map[1u + k] - 1u;
    }
    ok &= expect(batch, "each instance of a batched call names its own list item");
    // The table the shader reads: the items, the water slots and theirs, the list's count and map.
    const std::uint32_t water[] = {3u, 4u};
    ok &= expect(rt_vis_table_bytes(2u, 4u) == 9u * 4u, "the table: three counts, the slots' items and the map");
    std::array<std::uint32_t, 9> words{};
    rt_vis_table_write(7u, water, map, words.data());
    ok &= expect(words == std::array<std::uint32_t, 9>{7u, 2u, 3u, 4u, 4u, 0u, 5u, 1u, 9u},
                 "items, water count, water items, list count, then the list map");
    std::vector<std::uint32_t> long_list(kVisListMost + 10u, 1u);
    ok &= expect(rt_vis_list_map(long_list).size() == kVisListMost, "a list past the words' items is mapped to that many");
    return ok;
}

// The game's passes the traced picture stands for (rt_stands_for): its mirror view, its shadow capture and scene
// shadows, the player's wall shade; never its fill, nor a draw that only shares one of their marks.
bool the_game_passes_the_trace_stands_for_are_left_out() {
    bool ok = true;
    constexpr std::uint32_t kPlayer = NEBULA_CATEGORY_DRAW_PLAYER;
    // NEBULA_STATE_DEPTH(test, func, write): bit 10 the test, 11-13 its function, 14 the write.
    constexpr auto depth = [](bool test, std::uint32_t func, bool write) {
        return (test ? 1u << 10u | func << 11u : 0u) | (write ? 1u << 14u : 0u);
    };
    const auto draw = [](std::uint32_t layer, std::uint32_t category, std::uint32_t shader, std::uint32_t state) {
        RtRasterDraw d;
        d.layer = layer;
        d.target = layer == NEBULA_LAYER_TARGET;
        d.category = category;
        d.site_shader = shader;
        d.state = state;
        d.clear_traced = true;
        return d;
    };
    // GameScene::drawMirror: the mirror layer's draws into the capture, a draw under the mirror camera, a mirror object.
    ok &= expect(rt_stands_for(draw(NEBULA_LAYER_MIRROR, NEBULA_CATEGORY_DRAW + 9u, 0u, depth(true, NEBULA_COMPARE_LEQUAL, true))) ==
                     RtStandsFor::MirrorView,
                 "the mirror layer's second scene is left out while tracing (GameScene::drawMirror)");
    RtRasterDraw under_mirror = draw(NEBULA_LAYER_SCENE, NEBULA_CATEGORY_DRAW + 9u, 0u, depth(true, NEBULA_COMPARE_LEQUAL, true));
    under_mirror.mirror_camera = true;
    ok &= expect(rt_stands_for(under_mirror) == RtStandsFor::MirrorView, "a draw under the mirror camera is the mirror's view");
    ok &= expect(rt_stands_for(draw(NEBULA_LAYER_SCENE, NEBULA_CATEGORY_MIRROR_MAP_OBJ, 0u, 0u)) == RtStandsFor::MirrorView,
                 "a mirror object is the mirror's view");
    RtRasterDraw unclear = draw(NEBULA_LAYER_MIRROR, NEBULA_CATEGORY_DRAW + 9u, 0u, depth(true, NEBULA_COMPARE_LEQUAL, true));
    unclear.clear_traced = false;
    ok &= expect(rt_stands_for(unclear) == RtStandsFor::None,
                 "with the clear layer untraced the mirror's view stays: the clear class's silvered sheets read it again");
    // CollisionShadow::drawAndCaptureTex: the player drawn from the sun into his shadow texture, and its circle's fade.
    ok &= expect(rt_stands_for(draw(NEBULA_LAYER_TARGET, NEBULA_CATEGORY_GAME_SHADOW, 0u, 0u)) == RtStandsFor::ShadowCapture,
                 "the player's shadow capture into its texture is left out (its alpha shadow and TrampleStar's darkening read it)");
    RtRasterDraw capture_circle = draw(NEBULA_LAYER_SCREEN, NEBULA_CATEGORY_GAME_SHADOW, NEBULA_SHADER_VERTEX_COLOR, 0u);
    capture_circle.target = true;
    ok &= expect(rt_stands_for(capture_circle) == RtStandsFor::ShadowCapture, "a game shadow into any target is the capture's");
    // The scene's game shadows, but the fill.
    ok &= expect(rt_stands_for(draw(NEBULA_LAYER_SCENE, NEBULA_CATEGORY_GAME_SHADOW, 0u, 0u)) == RtStandsFor::GameShadow,
                 "a game shadow in the scene is left out");
    RtRasterDraw fill = draw(NEBULA_LAYER_SCENE, NEBULA_CATEGORY_GAME_SHADOW, 0u, 0u);
    fill.phase = kRtFillPhase;
    ok &= expect(rt_stands_for(fill) == RtStandsFor::None, "the fill stays: the player's shape where a surface hides him (L-SIL)");
    // MarioActor::drawWallShade: TEX_VERTEX_ALPHA, depth GREATER, unwritten, in the player's draws.
    ok &= expect(rt_stands_for(draw(NEBULA_LAYER_SCENE, kPlayer, NEBULA_SHADER_TEX_VERTEX_ALPHA, depth(true, NEBULA_COMPARE_GREATER, false))) ==
                     RtStandsFor::WallShade,
                 "the player's wall shade is left out while tracing (the traced wall darkens itself)");
    ok &= expect(rt_stands_for(draw(NEBULA_LAYER_SCENE, kPlayer, NEBULA_SHADER_TEX_VERTEX_ALPHA, depth(true, NEBULA_COMPARE_LEQUAL, false))) ==
                         RtStandsFor::None &&
                     rt_stands_for(draw(NEBULA_LAYER_SCENE, kPlayer, NEBULA_SHADER_TEX_VERTEX_ALPHA, depth(true, NEBULA_COMPARE_GREATER, true))) ==
                         RtStandsFor::None &&
                     rt_stands_for(draw(NEBULA_LAYER_SCENE, kPlayer, NEBULA_SHADER_TEX_VERTEX_ALPHA, depth(false, NEBULA_COMPARE_GREATER, false))) ==
                         RtStandsFor::None &&
                     rt_stands_for(draw(NEBULA_LAYER_SCENE, NEBULA_CATEGORY_DRAW + 9u, NEBULA_SHADER_TEX_VERTEX_ALPHA,
                                        depth(true, NEBULA_COMPARE_GREATER, false))) == RtStandsFor::None &&
                     rt_stands_for(draw(NEBULA_LAYER_SCENE, kPlayer, NEBULA_SHADER_VERTEX_COLOR, depth(true, NEBULA_COMPARE_GREATER, false))) ==
                         RtStandsFor::None,
                 "a draw sharing only some of the wall shade's marks stays (another test, a write, another category or program)");
    ok &= expect(rt_stands_for(draw(NEBULA_LAYER_SCENE, kPlayer, 0u, depth(true, NEBULA_COMPARE_LEQUAL, true))) == RtStandsFor::None &&
                     rt_stands_for(draw(NEBULA_LAYER_SCREEN, 0u, NEBULA_SHADER_TEX_VERTEX_ALPHA, 0u)) == RtStandsFor::None,
                 "the player's body and a screen draw stay");
    // OceanSphere::draw: a ball of water's face, drawn before the tracer's point. Kept, it stood as a flat film where the camera looks over the
    // traced waves of the ball it is by (Bonefin). Away from the water, with the clear layer off or before its rings are built, it is the game's.
    RtRasterDraw ball = draw(NEBULA_LAYER_SCENE, NEBULA_CATEGORY_DRAW + 9u, NEBULA_SHADER_OCEAN_SPHERE, depth(true, NEBULA_COMPARE_LEQUAL, false));
    ok &= expect(rt_stands_for(ball) == RtStandsFor::None, "a ball of water stays the game's with the camera away from it, and before its rings stood");
    ball.by_sea = true;
    ok &= expect(rt_stands_for(ball) == RtStandsFor::WaterBall, "with the camera by its face the traced ball stands for it");
    ball.clear_traced = false;
    ok &= expect(rt_stands_for(ball) == RtStandsFor::None, "with the clear layer untraced it stays the game's");
    RtRasterDraw bowl = draw(NEBULA_LAYER_SCENE, NEBULA_CATEGORY_DRAW + 9u, NEBULA_SHADER_OCEAN_BOWL, depth(true, NEBULA_COMPARE_LEQUAL, false));
    bowl.by_sea = true;
    ok &= expect(rt_stands_for(bowl) == RtStandsFor::None, "a sea drawn after the tracer's point is left out with the clear layer's draws, not here");
    // MarioActor::drawReflectModel, shadow mode 2: the depth pass and the added texture, both front faces culled.
    constexpr std::uint32_t kFront = std::uint32_t{NEBULA_CULL_FRONT} << 15u;
    constexpr std::uint32_t kAdded = NEBULA_BLEND_ADD | NEBULA_FACTOR_SRC_ALPHA << 2u | NEBULA_FACTOR_ONE << 6u | 1u << 17u;
    const std::uint32_t copy_depth = kFront | depth(true, NEBULA_COMPARE_ALWAYS, true);
    const std::uint32_t copy_added = kFront | kAdded | depth(true, NEBULA_COMPARE_LEQUAL, true);
    const std::uint32_t body = std::uint32_t{NEBULA_CULL_BACK} << 15u | 1u << 17u | depth(true, NEBULA_COMPARE_LEQUAL, true);
    ok &= expect(rt_floor_copy_draw(kRtCategoryPlayerIndirect, 0u, copy_depth) && rt_floor_copy_draw(kRtCategoryPlayerIndirect, 0u, copy_added) &&
                     !rt_floor_copy_draw(kRtCategoryPlayerIndirect, 0u, body) &&
                     !rt_floor_copy_draw(kRtCategoryPlayerIndirect, 0u, kFront | 1u << 17u | depth(true, NEBULA_COMPARE_LEQUAL, true)) &&
                     !rt_floor_copy_draw(kRtCategoryPlayerIndirect, 0u, kFront | depth(true, NEBULA_COMPARE_LEQUAL, true)) && !rt_floor_copy_draw(kPlayer, 0u, copy_added) &&
                     !rt_floor_copy_draw(kRtCategoryPlayerIndirect, 1u, copy_added),
                 "the floor copy (its depth pass and its added texture) is met by no ray; his body, the player's own draws and a site draw are met");
    RtRasterDraw copy_draw = draw(NEBULA_LAYER_SCENE, kRtCategoryPlayerIndirect, 0u, copy_added);
    RtRasterDraw copy_depth_draw = draw(NEBULA_LAYER_SCENE, kRtCategoryPlayerIndirect, 0u, copy_depth);
    copy_depth_draw.clear_traced = false;
    ok &= expect(rt_stands_for(copy_draw) == RtStandsFor::FloorCopy && rt_stands_for(copy_depth_draw) == RtStandsFor::FloorCopy,
                 "the floor copy's two passes are left out while tracing, whatever the parts (the traced floor's own reflection)");
    ok &= expect(rt_stands_for(draw(NEBULA_LAYER_SCENE, kRtCategoryPlayerIndirect, 0u, body)) == RtStandsFor::None,
                 "the player's indirect body stays");
    return ok;
}

// The eight code-drawn props (rt_site_prop): written into the depth before the tracer's point, each is a lit surface of
// the traced scene (Flag, Creeper, PlantStalk, SpaceCocoon, SwingRope, Trapeze by TEX_MODULATE, WaterPlant, SpiderThread);
// a thread in no depth, or a prop after the point, casts and reflects only.
bool the_code_drawn_props_are_lit_and_traced() {
    bool ok = true;
    for (const std::uint32_t shader : {std::uint32_t{NEBULA_SHADER_TEX_MODULATE}, std::uint32_t{NEBULA_SHADER_WATER_PLANT},
                                       std::uint32_t{NEBULA_SHADER_SPIDER_THREAD}, std::uint32_t{NEBULA_SHADER_WHIRLPOOL_ACCELERATOR}}) {
        ok &= expect(rt_site_prop(shader, true, true) == RtSiteProp::Lit,
                     "a prop written into the depth before the tracer's point is a lit traced surface, the eye's rays' too");
        ok &= expect(rt_site_prop(shader, true, false) == RtSiteProp::Shadow,
                     "a prop drawn after the tracer's point keeps its raster pixels and casts the traced shadow");
    }
    ok &= expect(rt_site_prop(NEBULA_SHADER_SPIDER_THREAD, false, true) == RtSiteProp::Shadow,
                 "a spider's thread drawn into no depth casts and reflects only");
    ok &= expect(rt_site_prop(NEBULA_SHADER_TEX_MODULATE, false, true) == RtSiteProp::None &&
                     rt_site_prop(NEBULA_SHADER_WATER_PLANT, false, false) == RtSiteProp::None,
                 "a blended sheet of the modulate programs drawn into no depth (a glow sheet, a beam) is no prop");
    ok &= expect(rt_site_prop(NEBULA_SHADER_TEX_VERTEX_ALPHA, true, true) == RtSiteProp::None &&
                     rt_site_prop(NEBULA_SHADER_NORMAL_MAP, true, true) == RtSiteProp::None,
                 "another program's mesh is no prop");
    // A snow floor's layers (row 651: Snow Cap's small planet had no snow while tracing): the layer's colour on the floor's
    // heights, the second map; the first, the raster's own field, is a target no ray reads.
    ok &= expect(rt_site_prop(NEBULA_SHADER_SNOW_SURFACE, true, true) == RtSiteProp::Lit, "a snow floor's layer is a lit traced surface");
    constexpr std::uint32_t kTarget = 1u << 31u;
    const std::uint32_t maps[] = {7u | kTarget, 0u, 9u, 0u};
    const float rows[2][4] = {{220.0f / 255.0f, 217.0f / 255.0f, 250.0f / 255.0f, 0.5f}, {41.0f, 0.3f, 0.5f, 1.0f}};
    const RtSnowLayer layer = rt_snow_layer(maps, 2u, rows, 2u, true, kTarget);
    ok &= expect(layer.there && layer.map == 9u && layer.colour == (220u | 217u << 8u | 250u << 16u), "its colour, and its heights' map");
    ok &= expect(layer.cutoff > 41.0f / 255.0f && layer.cutoff <= 42.0f / 255.0f, "a height at the threshold is no snow, the next one is");
    ok &= expect(!rt_snow_layer(maps, 1u, rows, 2u, true, kTarget).there && !rt_snow_layer(maps, 2u, nullptr, 0u, true, kTarget).there &&
                     !rt_snow_layer(maps, 2u, rows, 2u, false, kTarget).there,
                 "without its heights, its rows or a coordinate the layer is left out, never traced whole");
    const std::uint32_t both[] = {7u | kTarget, 0u, 9u | kTarget, 0u};
    ok &= expect(!rt_snow_layer(both, 2u, rows, 2u, true, kTarget).there, "a target is no map of the tracer's");
    return ok;
}

// Row 334: ropes, vines, stalks, webs and water plants are bands, whose corners stand in no mesh. The tracer places them as
// native_material.hlsli does, and takes the light painted on their faces off.
bool a_band_stands_where_the_raster_draws_it() {
    bool ok = true;
    const auto stands_at = [](const float (&a)[3], float x, float y, float z) {
        return std::fabs(a[0] - x) < 1e-4f && std::fabs(a[1] - y) < 1e-4f && std::fabs(a[2] - z) < 1e-4f;
    };
    // The view: right (0.6, 0, -0.8), up (0, 1, 0), its third axis (0.8, 0, 0.6).
    const float view[3][3] = {{0.6f, 0.0f, -0.8f}, {0.0f, 1.0f, 0.0f}, {0.8f, 0.0f, 0.6f}};
    float at[3];
    const float own[12] = {10.0f, 20.0f, 30.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 4.0f, -2.0f, 1.0f};
    rt_band_corner(own, view, at);
    ok &= expect(stands_at(at, 8.0f, 20.0f, 34.0f), "a rope's corner: its point, x along its side and y along its front");
    const float flat[12] = {10.0f, 20.0f, 30.0f, 9.0f, 9.0f, 9.0f, 0.0f, 0.0f, 0.0f, 20.0f, 0.0f, 0.0f};
    rt_band_corner(flat, view, at);
    ok &= expect(stands_at(at, 22.0f, 20.0f, 14.0f), "a water plant's corner: along the view's right, whatever its record's side");
    const float turned[12] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 3.0f, 0.0f, 0.0f, 5.0f, 2.0f};
    rt_band_corner(turned, view, at);
    ok &= expect(stands_at(at, -3.0f, 0.0f, 4.0f), "a trail's corner: a quarter turned about the view");
    const float flake[12] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 2.0f, 3.0f, 3.0f};
    rt_band_corner(flake, view, at);
    ok &= expect(stands_at(at, 1.2f, 3.0f, -1.6f), "a flake's corner: the view's right and up");
    std::uint32_t colour = 0u;
    for (const std::uint32_t corner : {0xFF646464u, 0xFFFFFFFFu, 0xFF969696u}) {
        rt_band_colour(corner, colour);
    }
    ok &= expect(colour == 0xFFFFFFFFu, "a stalk's painted sides are one white");
    colour = 0u;
    rt_band_colour(0xFFD7C8C8u, colour);
    ok &= expect(colour == 0xFFD7C8C8u, "a cocoon's one colour stays");
    // A whirlpool stream's corner: its record's last number counts its points, 25 degrees apart on a circle about the column, whatever
    // the view; the fourth point of a spiral turned by 15 degrees stands at 90 (whirlpool_accelerator.hlsl material_band_offset).
    const float spiral[4] = {0.25f, 0.5f, 15.0f, 30.0f};
    const float stream[12] = {10.0f, 20.0f, 30.0f, 0.0f, 0.0f, 100.0f, 200.0f, 0.0f, 0.0f, 0.5f, -1.0f, 3.0f};
    rt_spiral_corner(stream, spiral, at);
    ok &= expect(stands_at(at, 10.0f + 30.0f - 200.0f, 20.0f, 30.0f + 50.0f), "a stream's corner: its point's place on the spiral, then its sides");
    ok &= expect(rt_site_band(NEBULA_SHADER_WHIRLPOOL_ACCELERATOR) && !rt_site_band(NEBULA_SHADER_WHIRLPOOL), "a stream is a band the tracer takes");
    ok &= expect(rt_site_band(NEBULA_SHADER_TEX_MODULATE) && rt_site_band(NEBULA_SHADER_WATER_PLANT) && rt_site_band(NEBULA_SHADER_SPIDER_THREAD) &&
                     !rt_site_band(NEBULA_SHADER_NONE) && !rt_site_band(NEBULA_SHADER_SNOW_SURFACE),
                 "the bands the tracer takes");
    return ok;
}

// Loopdeeswoop's flags: one mesh holds the cloth, its corners grey by the wind's painted light, and the pole, one texel of
// the cloth's map times green corners. The tracer took no corner colour of a code-drawn prop, and the poles were blue.
bool a_code_drawn_props_painted_corners_stay_painted() {
    bool ok = true;
    ok &= expect(rt_prop_colour(0x0000C800u) == 0x00006400u, "a pole's green, halved against the tracer's mid grey");
    ok &= expect(rt_prop_colour(0xFFFFFFFFu) == 0xFF808080u && rt_prop_colour(0xFF5A5A5Au) == 0xFF808080u,
                 "a cloth's grey is the game's painted light: white to the traced one");
    ok &= expect(rt_prop_colour(0xFFD7C8C8u) == 0xFF6C6464u, "a cocoon's colour stays");
    ok &= expect(kRtLookVertexColour == 0x800u, "the look flag the material reads (rt_material.hlsli)");
    return ok;
}

// A mod's Mii head (rt_mii.h): its parts' meshes as the tracer's streams, what each part's constants say it is, its
// surface's colour and matter, and where in the drawn face's picture a ray reads.
bool a_mods_mii_head_is_a_solid_of_the_scene() {
    namespace pbr = galaxy::pbr;
    bool ok = true;
    // Two vertices as the game writes them: the places in one stream, then normal, white and coordinate.
    const float from[2][8] = {{1.0f, 2.0f, 3.0f, 0.0f, 1.0f, 0.0f, 0.25f, 0.75f}, {-4.0f, 5.0f, 6.0f, 0.0f, 0.0f, -1.0f, 1.5f, 2.0f}};
    std::array<std::byte, 2u * (kStandingPlaceBytes + kStandingAttributeBytes)> streams{};
    static_assert(sizeof(from) == 2u * kStandingStride);
    standing_streams(reinterpret_cast<const std::byte*>(from), 2u, streams.data());
    float places[6], normal[3], coordinate[2];
    std::uint32_t colour = 0u;
    std::memcpy(places, streams.data(), sizeof(places));
    std::memcpy(normal, streams.data() + 24u + 24u, sizeof(normal));
    std::memcpy(&colour, streams.data() + 24u + 24u + 12u, sizeof(colour));
    std::memcpy(coordinate, streams.data() + 24u + 24u + 16u, sizeof(coordinate));
    ok &= expect(places[0] == 1.0f && places[2] == 3.0f && places[3] == -4.0f && places[5] == 6.0f, "mii: the places stand alone, one after another");
    ok &= expect(normal[2] == -1.0f && colour == 0xFFFFFFFFu && coordinate[0] == 1.5f && coordinate[1] == 2.0f,
                 "mii: the second vertex's normal, white and coordinate follow the first's");

    const auto part_of = [](float form, float substance) {
        const float rows[5][4] = {{0.5f, 0.25f, 0.75f, 1.0f}, {form, 2.0f, 1.0f, substance}, {}, {}, {0.0f, 0.0f, 2.0f, 1.0f}};
        return rt_mii_part(rows, 5u);
    };
    ok &= expect(!rt_mii_part(nullptr, 5u).known && !part_of(6.0f, 0.0f).known && !part_of(-1.0f, 0.0f).known && !part_of(0.0f, 5.0f).known &&
                     !part_of(std::nanf(""), 0.0f).known,
                 "mii: constants that are no part's are none");
    const float short_rows[5][4]{};
    ok &= expect(rt_mii_part(short_rows, 5u).known && !rt_mii_part(short_rows, 4u).known, "mii: a part has five rows");
    unsigned cut = 0u, finished = 0u, painted = 0u;
    for (unsigned form = 0u; form < RtMiiPart::Forms; ++form) {
        const RtMiiPart part = part_of(static_cast<float>(form), 0.0f);
        cut |= part.cut() ? 1u << form : 0u;
        finished |= part.finished() ? 1u << form : 0u;
        painted |= part.painted() ? 1u << form : 0u;
    }
    ok &= expect(cut == 0b111000u && finished == 0b110100u, "mii: the drawn face, nose line and glasses are cut by their pictures; face, line and glasses have a finished one");
    ok &= expect(painted == 0b011000u, "mii: the drawn face and the nose line are paint, in no light's way; glasses are not");

    // Colours: a plain part its own, the cap half itself and half times its picture, a finished picture as it is.
    const auto near_to = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    constexpr std::uint32_t kMap = 77u | 1u << 23u | 2u << 25u;
    const pbr::SurfaceNumbers hair = pbr::unpack_surface(rt_mii_record(part_of(0.0f, 1.0f), pbr::kNoTexture));
    ok &= expect(near_to(hair.base.x, 0.5f) && near_to(hair.base.y, 0.25f) && near_to(hair.base.z, 0.75f) && near_to(hair.gain.x, 0.0f) && hair.fibre &&
                     (hair.texture[0] & pbr::kNoTexture) == pbr::kNoTexture,
                 "mii: hair is its colour, of strands");
    const pbr::SurfaceNumbers cap = pbr::unpack_surface(rt_mii_record(part_of(1.0f, 2.0f), kMap));
    ok &= expect(near_to(cap.base.x, 0.25f) && near_to(cap.gain.z, 0.375f) && (cap.texture[0] & 0x07FFFFFFu) == kMap && cap.roughness > 0.9f && cap.sheen.x > 0.05f,
                 "mii: the cap is half its colour and half times its picture, of cloth");
    const pbr::SurfaceNumbers face = pbr::unpack_surface(rt_mii_record(part_of(2.0f, 0.0f), kMap));
    ok &= expect(near_to(face.gain.x, 1.0f) && near_to(face.base.x, 0.0f) && near_to(face.roughness, 0.45f), "mii: the face shows its finished picture, of skin");
    const pbr::SurfaceNumbers bare = pbr::unpack_surface(rt_mii_record(part_of(2.0f, 0.0f), pbr::kNoTexture));
    ok &= expect(near_to(bare.base.y, 0.25f), "mii: a face with no picture is its skin's colour");
    const pbr::SurfaceNumbers lens = pbr::unpack_surface(rt_mii_record(part_of(5.0f, 4.0f), kMap));
    ok &= expect(lens.roughness < 0.2f && lens.two_sided, "mii: glasses are smooth, seen from both sides");

    // The drawn face's levels, by the same places as the game lays them (Game/Mii/MiiFaceLevels.hpp, mii_levels.hlsli).
    const auto place = [](const RtMiiRows& rows, float u, float v) {
        return std::array<float, 2>{rows[0][0] * u + rows[0][1] * v + rows[0][2] + rows[0][3], rows[1][0] * u + rows[1][1] * v + rows[1][2] + rows[1][3]};
    };
    const auto first = place(rt_mii_face_rows(1024u, 0u), 0.5f, 1.0f), third = place(rt_mii_face_rows(1024u, 2u), 0.0f, 0.0f),
               third_end = place(rt_mii_face_rows(1024u, 2u), 1.0f, 1.0f);
    ok &= expect(near_to(first[0], 0.5f) && near_to(first[1], 1024.0f / 1536.0f), "mii: the first level is the picture's top square");
    ok &= expect(near_to(third[0] * 1024.0f, 512.0f) && near_to(third[1] * 1536.0f, 1024.0f) && near_to(third_end[0] * 1024.0f, 768.0f) &&
                     near_to(third_end[1] * 1536.0f, 1280.0f),
                 "mii: the third is 256 texels at 512 of the strip under it");
    const float whole = kRtMiiFaceUnits / 1024.0f;  // a pixel of one texel
    ok &= expect(rt_mii_face_level(1024u, whole, 0.0f) == 0u && rt_mii_face_level(1024u, 0.1f * whole, 0.0f) == 0u, "mii: near by, the first level");
    ok &= expect(rt_mii_face_level(1024u, 4.0f * whole, 0.0f) == 2u && rt_mii_face_level(1024u, 4.0f * whole, -1.0f) == 1u, "mii: four texels a pixel, the third; under an upscaler a finer one");
    ok &= expect(rt_mii_face_level(1024u, 1.0e9f, 0.0f) == 7u && rt_mii_face_level(1024u, std::nanf(""), 0.0f) == 0u && rt_mii_face_level(8u, 1.0f, 0.0f) == 0u,
                 "mii: far off the smallest, and no level of what is no size");
    // svc.mii's look (rows 5 and 6): the record's gain and base as the program tints, its own light, and no faded part.
    const auto looked = [](float form, float alpha, float mix, float glow) {
        const float rows[7][4] = {{0.5f, 0.25f, 0.75f, 1.0f}, {form, 2.0f, 1.0f, 0.0f}, {}, {}, {0.0f, 0.0f, 2.0f, 1.0f},
                                  {0.5f, 1.0f, 0.25f, alpha}, {glow, 0.0f, 0.0f, mix}};
        return rt_mii_part(rows, 7u);
    };
    ok &= expect(looked(0.0f, 1.0f, 0.0f, 0.0f).known && !looked(0.0f, 0.35f, 0.0f, 0.0f).known && !looked(0.0f, 0.0f, 0.0f, 0.0f).known,
                 "mii: a faded part is not of the traced scene");
    const float plain_rows[7][4] = {{0.5f, 0.25f, 0.75f, 1.0f}, {1.0f, 2.0f, 1.0f, 2.0f}, {}, {}, {0.0f, 0.0f, 2.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {}};
    const pbr::SurfaceRecord record_a = rt_mii_record(rt_mii_part(plain_rows, 7u), kMap), record_b = rt_mii_record(part_of(1.0f, 2.0f), kMap);
    ok &= expect(std::memcmp(&record_a, &record_b, sizeof(record_a)) == 0,
                 "mii: no tint is the same record");
    const pbr::SurfaceNumbers tinted = pbr::unpack_surface(rt_mii_record(looked(1.0f, 1.0f, 0.6f, 0.0f), kMap));
    ok &= expect(near_to(tinted.gain.x, 0.25f * 0.5f * 0.4f) && near_to(tinted.base.x, 0.25f * 0.5f * 0.4f + 0.5f * 0.6f) &&
                     near_to(tinted.base.y, 0.125f * 0.4f + 0.6f) && tinted.emission.x == 0.0f,
                 "mii: a tinted cap's gain and base follow the program");
    // Light of 1.0 added to a lowish value (0.3) is linear(1.3) - linear(0.3) of white, 1.75; its own colour, not the part's.
    const pbr::SurfaceNumbers lit = pbr::unpack_surface(rt_mii_record(looked(0.0f, 1.0f, 0.0f, 1.0f), pbr::kNoTexture));
    ok &= expect(std::fabs(lit.emission.x - 175.0f) < 3.0f && lit.emission.y == 0.0f &&
                     (lit.texture[3] & pbr::kSlotBits) != (lit.texture[0] & pbr::kSlotBits) && (lit.texture[3] & pbr::kNoTexture) == pbr::kNoTexture &&
                     (hair.texture[3] & pbr::kSlotBits) == (hair.texture[0] & pbr::kSlotBits),
                 "mii: a part's own light is a share of white by what it adds to a lowish value, not times the part's colour");

    const auto finished_place = place(kRtMiiFinishedRows, 2.0f, 1.0f);
    ok &= expect(near_to(finished_place[0], 1.0f) && near_to(finished_place[1], 0.5f), "mii: a finished picture holds two whole coordinates");
    return ok;
}

// A normal-mapped object's maps (rt_normal_map_maps): its colour map (texture 2, through coordinate matrix 2) and its
// object-space relief (texture 0, the mesh's own coordinate) both reach the tracer.
// Fur (FurCtrl::drawFur): the shells' parts name their shape past the model's own meshes' numbers; the skin's own draw
// is the part numbered by the shape, so it alone of the model's draws is marked (kRtLookFur, a bit no record sets).
bool the_fur_shells_name_their_skin() {
    bool ok = true;
    std::uint32_t shape = 99u;
    ok &= expect(!rt_fur_shape(0u, shape) && !rt_fur_shape(kRtFurPartFirst - 1u, shape) && shape == 99u, "fur: a model's own part names no fur");
    ok &= expect(rt_fur_shape(kRtFurPartFirst, shape) && shape == 0u, "fur: the first shape's first layer");
    ok &= expect(rt_fur_shape(kRtFurPartFirst + 3u * kRtFurPartStep + 5u, shape) && shape == 3u, "fur: a later layer names its shape");
    ok &= expect(rt_fur_shape(kRtFurPartFirst + 4u * kRtFurPartStep - 1u, shape) && shape == 3u, "fur: the shape's last layer");
    ok &= expect(rt_fur_key(7u, 3u) != rt_fur_key(3u, 7u) && rt_fur_key(7u, 3u) == (std::uint64_t{7u} << 32u | 3u), "fur: a key per object and shape");
    ok &= expect((kRtLookFur & (kRtLookShowsItself | kRtLookHotHue | kRtLookEnvAdded | (255u << 12u) | (255u << 20u) | 255u)) == 0u,
                 "fur: its bit is none of word 15's others");
    // The shells are drawn before the tracer's point: not held, the traced picture covers them. The skin itself and any other
    // blended draw before the point is as it was.
    ok &= expect(rt_held_over(NEBULA_SHADER_FUR, true, true, true, false), "fur: its shells are laid over the traced picture");
    // Held, a shell multiplies the lit skin under it (materials/fur.hlsl writes half the factor): its own blend laid the
    // game's light over the tracer's, and Bee Mario's collar glowed in the dark.
    constexpr std::uint32_t kLaid = static_cast<std::uint32_t>(NEBULA_BLEND_ADD) | static_cast<std::uint32_t>(NEBULA_FACTOR_SRC_ALPHA) << 2u |
                                    static_cast<std::uint32_t>(NEBULA_FACTOR_INV_SRC_ALPHA) << 6u | 1u << 10u | 3u << 11u |
                                    static_cast<std::uint32_t>(NEBULA_STATE_COLOR_WRITE | NEBULA_STATE_ALPHA_WRITE);
    constexpr std::uint32_t kOver = rt_fur_over_state(kLaid);
    ok &= expect((kOver & 3u) == NEBULA_BLEND_ADD && (kOver >> 2u & 15u) == NEBULA_FACTOR_DST_COLOR && (kOver >> 6u & 15u) == NEBULA_FACTOR_SRC_COLOR,
                 "fur: a held shell multiplies what is under it");
    ok &= expect((kOver & ~0x3FFu) == (kLaid & ~(0x3FFu | static_cast<std::uint32_t>(NEBULA_STATE_ALPHA_WRITE))), "fur: its depth test and colour write stand");
    ok &= expect(!rt_held_over(NEBULA_SHADER_FUR, false, true, true, false) && !rt_held_over(NEBULA_SHADER_FUR, true, true, false, false) &&
                     !rt_held_over(NEBULA_SHADER_WATER_PLANT, true, true, true, false) && !rt_held_over(0u, true, true, true, false) &&
                     rt_held_over(0u, true, true, true, true),
                 "fur: nothing else is held for it, and an overlay left to the raster still is");
    return ok;
}

// A warp pod's beam: added before the tracer's point, the traced picture covered it wherever a surface stood behind (the
// Observatory's domes and floors). Held as the shells are, it is laid over it.
bool a_warp_pods_beam_lies_over_the_picture() {
    bool ok = true;
    constexpr std::uint32_t kBeam = NEBULA_SHADER_WARP_TUBE;
    ok &= expect(rt_held_over(kBeam, true, true, true, false), "a warp pod's beam is laid over the traced picture");
    ok &= expect(!rt_held_over(kBeam, false, true, true, false) && !rt_held_over(kBeam, true, false, true, false) && !rt_held_over(kBeam, true, true, false, false),
                 "a warp pod's beam: not drawn whole, not through a wall, not into the stencil alone");
    ok &= expect(!rt_held_over(NEBULA_SHADER_SPIN_DRIVER_PATH, true, true, true, false), "a launch star's path stays where the game draws it");
    ok &= expect(!rt_held_over(NEBULA_SHADER_VERTEX_COLOR, true, true, true, false) && !rt_held_over(NEBULA_SHADER_SHADOW_OVAL, true, true, true, false),
                 "no other code-drawn draw is held as a light");
    return ok;
}

bool a_normal_mapped_object_keeps_its_colour_and_relief() {
    bool ok = true;
    constexpr std::uint32_t kTarget = 0x80000000u;
    // Texture 0 the normal map (number 7), texture 1 the ramp (a target of the game's: 0x80000003), texture 2 the colour (9).
    const std::array<std::uint32_t, 6> pairs = {7u, 0u, kTarget | 3u, 0u, 9u, 0u};
    float rows[18][4]{};
    rows[16][0] = 2.0f;  // the colour map scaled twice across, moved a quarter down
    rows[16][3] = 0.0f;
    rows[17][1] = 1.0f;
    rows[17][3] = 0.25f;
    const RtNormalMapMaps maps = rt_normal_map_maps(pairs, 3u, rows, 18u, true, kTarget);
    ok &= expect(maps.relief == (kRtObjectRelief | 7u), "its normal map is the tracer's object-space relief (item word 16)");
    ok &= expect(maps.colour == 9u, "its colour map is texture 2 (item word 8), not the normal map");
    ok &= expect(maps.moved && maps.rows[0][0] == 2.0f && maps.rows[1][1] == 1.0f && maps.rows[1][3] == 0.25f,
                 "its colour map's coordinate is moved by coordinate matrix 2 (constant rows 16 and 17)");
    // A target where a map would be, too few maps, too few rows, no coordinate.
    const std::array<std::uint32_t, 6> targets = {kTarget | 7u, 0u, 3u, 0u, kTarget | 9u, 0u};
    const RtNormalMapMaps none = rt_normal_map_maps(targets, 3u, rows, 18u, true, kTarget);
    ok &= expect(none.relief == 0u && none.colour == 0xFFFFFFFFu && !none.moved, "a target is never read as a map");
    const RtNormalMapMaps short_ = rt_normal_map_maps(pairs, 2u, rows, 16u, true, kTarget);
    ok &= expect(short_.relief == (kRtObjectRelief | 7u) && short_.colour == 0xFFFFFFFFu && !short_.moved,
                 "a table of two maps has no colour map; its relief stays");
    const RtNormalMapMaps unrowed = rt_normal_map_maps(pairs, 3u, rows, 17u, true, kTarget);
    ok &= expect(unrowed.colour == 9u && !unrowed.moved, "with its matrix's rows missing the colour map reads the mesh's own coordinate");
    rows[17][2] = std::numeric_limits<float>::quiet_NaN();
    const RtNormalMapMaps unfinite = rt_normal_map_maps(pairs, 3u, rows, 18u, true, kTarget);
    ok &= expect(unfinite.colour == 9u && !unfinite.moved, "a matrix that is not finite moves nothing");
    const RtNormalMapMaps uncoordinated = rt_normal_map_maps(pairs, 3u, rows, 18u, false, kTarget);
    ok &= expect(uncoordinated.relief == 0u && uncoordinated.colour == 0xFFFFFFFFu, "with no coordinate in its vertices neither map is read");
    return ok;
}

// Every pass the walk times lands in a bucket of the benchmark's frame table (gpu_pass_times.h): its nodes, its builds,
// and the water's async submission. A name with none would end a traced benchmark with a fault.
// A mesh the game gives no normals: Drip Drop's round grass is a fan of wedges about its middle, and each wedge took its own
// flat normal and stood out in its own brightness. The made normals are shared by the wedges that meet; a crate's edges
// and a card with two sides keep the flat triangle's.
bool a_mesh_without_normals_is_round_where_its_faces_are() {
    using core::made_normals;
    bool ok = true;
    // The fan as the game stores it: every wedge with vertices of its own.
    std::vector<float> places;
    std::vector<std::uint16_t> corners;
    const auto corner = [&](float x, float y, float z) {
        corners.push_back(static_cast<std::uint16_t>(places.size() / 3u));
        places.insert(places.end(), {x, y, z});
    };
    constexpr std::uint32_t kWedges = 12u;
    const auto rim = [&](std::uint32_t k) {
        const float turn = 6.2831853f * static_cast<float>(k % kWedges) / static_cast<float>(kWedges);
        corner(1000.0f * std::cos(turn), 0.0f, 1000.0f * std::sin(turn));
    };
    for (std::uint32_t k = 0; k < kWedges; ++k) {
        corner(0.0f, 200.0f, 0.0f);
        rim(k + 1u);
        rim(k);
    }
    const auto made = [&] {
        return made_normals(reinterpret_cast<const std::byte*>(places.data()), static_cast<std::uint32_t>(places.size() / 3u),
                            [&](std::uint32_t n) { return std::uint32_t{corners[n]}; }, static_cast<std::uint32_t>(corners.size()));
    };
    const auto fan = made();
    const auto alike = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        return std::abs(a[0] - b[0]) < 1e-4f && std::abs(a[1] - b[1]) < 1e-4f && std::abs(a[2] - b[2]) < 1e-4f;
    };
    for (std::uint32_t k = 0; k < kWedges; ++k) {
        const std::uint32_t next = (k + 1u) % kWedges;
        ok &= expect(alike(fan[3u * k], {0.0f, 1.0f, 0.0f}), "the middle of a round fan looks straight up from every wedge");
        ok &= expect(alike(fan[3u * k + 1u], fan[3u * next + 2u]), "two wedges share the normal where they meet: no step between them");
        ok &= expect(fan[3u * k + 1u][1] > 0.9f, "the rim's normal is unit and looks up");
    }
    // A crate's corner: three faces a right angle apart.
    places.clear(), corners.clear();
    const auto side = [&](std::array<float, 3> a, std::array<float, 3> b, std::array<float, 3> c) {
        corner(a[0], a[1], a[2]), corner(b[0], b[1], b[2]), corner(c[0], c[1], c[2]);
    };
    side({0, 0, 0}, {1, 0, 0}, {0, 1, 0}), side({0, 0, 0}, {0, 1, 0}, {0, 0, 1}), side({0, 0, 0}, {0, 0, 1}, {1, 0, 0});
    const auto crate = made();
    ok &= expect(alike(crate[0], {0, 0, 0}) && alike(crate[3], {0, 0, 0}) && alike(crate[6], {0, 0, 0}), "a crate's corner stays sharp");
    // A card with two sides: its faces cancel.
    places.clear(), corners.clear();
    side({0, 0, 0}, {1, 0, 0}, {0, 1, 0}), side({0, 0, 0}, {0, 1, 0}, {1, 0, 0});
    const auto card = made();
    ok &= expect(alike(card[0], {0, 0, 0}) && alike(card[5], {0, 0, 0}), "a card with two sides keeps its flat faces");
    return ok;
}

// The eye is in water by where the picture's own camera is, not by the step's word (eye_in_water): a dive from 40 units over the
// surface to 20 under it in one step is in the air for the first two thirds of its pictures, and as long coming out.
bool the_eye_dives_where_the_surface_is(bool planted) {
    const float point[3] = {500.0f, 100.0f, -200.0f}, up[3] = {0.0f, 1.0f, 0.0f}, none[3] = {0.0f, 0.0f, 0.0f};
    const auto at = [&](bool was, bool is, float from, float to, float t, const float (&way)[3]) {
        const float eye[3] = {0.0f, from + (to - from) * t, 0.0f};
        return planted ? is : core::eye_in_water(core::eye_water(was, is, point, way, eye), t, 0.0f);
    };
    bool ok = true;
    for (int k = 0; k <= 10; ++k) {
        const float t = static_cast<float>(k) / 10.0f;
        ok &= at(false, true, 140.0f, 80.0f, t, up) == (t > 0.67f);
        ok &= at(true, false, 80.0f, 140.0f, t, up) == (t < 0.33f);
        ok &= at(true, true, 80.0f, 60.0f, t, up) && !at(false, false, 180.0f, 160.0f, t, up);
        ok &= at(false, true, 140.0f, 80.0f, t, none) == (t >= 0.5f);  // no plane given: the nearer step's
    }
    return ok;
}

// And by the surface as it is drawn (rt_water_raised), not by the plane it lies on at rest: Beach Bowl's camera on its way down, two units a
// picture, with the swell 12 units up there is under water from the first picture its eye is under that wave, and with a hollow 12 deep not
// before it is under that. By the still plane (the planted fault) the six pictures between were drawn from the wrong side.
bool the_eye_dives_where_the_wave_is(bool planted) {
    const float point[3] = {0.0f, -854.1f, 0.0f}, up[3] = {0.0f, 1.0f, 0.0f}, none[3] = {0.0f, 0.0f, 0.0f};
    bool ok = true;
    for (const float raised : {12.0f, -12.0f, 0.0f}) {
        for (int k = 0; k < 60; ++k) {
            const float eye[3] = {1500.0f, -794.0f - 2.0f * static_cast<float>(k), 2200.0f};
            const bool still = eye[1] < point[1];
            const core::EyeWater by = core::eye_water(still, still, point, up, eye);
            ok &= core::eye_in_water(by, 1.0f, planted ? 0.0f : raised) == (eye[1] < point[1] + raised);
        }
    }
    // No surface known: the step's word whatever the waves do. One the eye went by on another side than its steps say (an area's wall): theirs.
    const float eye[3] = {0.0f, -850.0f, 0.0f};
    ok &= core::eye_in_water(core::eye_water(true, true, point, none, eye), 0.5f, -30.0f) && core::eye_in_water(core::eye_water(true, true, point, up, eye), 0.5f, 0.0f);
    return ok;
}

// The picture is one of halves for as long as some look's beginning at the lens is on another side of the sea than another's, and at the first
// height where all are over it or under it the eye is on that side itself: no picture goes over as a whole. Planted: the eye as a point.
bool the_camera_goes_through_the_sea_by_halves(bool planted) {
    const float ray[4] = {2.0f / 1280.0f, -1.0f, -1.125f / 720.0f, 0.5625f}, viewport[4] = {0.0f, 0.0f, 1280.0f, 720.0f};
    bool ok = !rt_eye_halves({0.0f, 0.0f, 0.0f, 0.0f}, ray, viewport);
    for (const float pitch : {0.0f, 0.4f, -0.4f, 1.2f}) {
        const float up[3] = {0.0f, std::cos(pitch), std::sin(pitch)};
        const auto under = [&](float over, float x, float y) {  // whether the look through a pixel begins under the sea
            const float lens = planted ? 0.0f : kRtEyeLens;
            return over + lens * (up[0] * (x * ray[0] + ray[1]) + up[1] * (y * ray[2] + ray[3]) - up[2]) < 0.0f;
        };
        int before = 0;
        for (float over = 60.0f; over > -60.0f; over -= 0.5f) {
            int below = 0;
            for (int y = 0; y < 18; ++y) {
                for (int x = 0; x < 32; ++x) {
                    below += under(over, 40.0f * (static_cast<float>(x) + 0.5f), 40.0f * (static_cast<float>(y) + 0.5f)) ? 1 : 0;
                }
            }
            ok &= below - before <= 576 / 6;  // half a unit down brings no more than a sixth of the picture under
            before = below;
            ok &= (below == 0 || below == 576) || rt_eye_halves({up[0], up[1], up[2], over}, ray, viewport);
        }
        ok &= before == 576;
    }
    return ok;
}

// Level ground is lit as its planes (level_normals): the Terrace's lawn, flat to the lip of a trench, has at the lip the mean of the
// lawn and of the trench's wall for a normal, 45 degrees over, on triangles hundreds of units long. A rounded hill keeps its own.
bool level_ground_is_lit_as_its_plane(bool planted) {
    bool ok = true;
    const float lean = std::sqrt(0.5f);
    // The lawn's two long triangles and the wall's narrow ones under the lip (x = 0), which share the lip's vertices.
    std::vector<float> places = {0, 392, 0, 0, 392, 600, 900, 392, 0, 900, 392, 600, 0, 352, 0, 0, 352, 600};
    std::vector<std::array<float, 3>> own = {{-lean, lean, 0}, {-lean, lean, 0}, {0, 1, 0}, {0, 1, 0}, {-1, 0, 0}, {-1, 0, 0}};
    std::vector<std::uint16_t> corners = {0, 1, 2, 2, 1, 3, 0, 4, 1, 1, 4, 5};
    const auto level = [&] {
        return planted ? own
                       : core::level_normals(reinterpret_cast<const std::byte*>(places.data()), static_cast<std::uint32_t>(own.size()),
                                             [&](std::uint32_t n) { return std::uint32_t{corners[n]}; }, static_cast<std::uint32_t>(corners.size()),
                                             [&](std::uint32_t v) { return own[v]; });
    };
    const auto lawn = level();
    ok &= lawn[0][1] > 0.9999f && lawn[1][1] > 0.9999f && lawn[2] == own[2] && lawn[4][0] < -0.9999f;
    // Wound the other way round, the same: a face looks where its vertices do.
    std::swap(corners[1], corners[2]), std::swap(corners[4], corners[5]), std::swap(corners[7], corners[8]), std::swap(corners[10], corners[11]);
    ok &= level() == lawn;
    // The trench's floor meets the wall's foot, with vertices of its own: the wall between the two is lit with the lawn.
    places.insert(places.end(), {0, 352, 0, 0, 352, 600, -60, 352, 0, -60, 352, 600});
    own.insert(own.end(), {{0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}});
    corners.insert(corners.end(), {6, 8, 7, 7, 8, 9});
    for (const std::array<float, 3>& n : level()) {
        ok &= n[1] > 0.9999f;
    }
    // A hill's top, four slopes of one size: no plane holds most of it, and its own normal stays.
    places = {0, 100, 0, 300, 0, 300, 300, 0, -300, -300, 0, -300, -300, 0, 300};
    own.assign(5u, {0, 1, 0});
    corners = {0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 1};
    const auto hill = level();
    ok &= hill[0] == own[0];
    return ok;
}

// An object keeps its number while others before it in the list come, go and change places, and has it again when it comes
// back; blocks alike of one object keep theirs in order; a new stage's objects take none that was given before.
bool an_object_keeps_its_number_wherever_it_stands() {
    galaxy::render::core::RtBlockNumbers numbers;
    std::uint32_t serial = 0u;
    const auto are = [&](std::vector<std::uint32_t> slots, std::uint32_t stage, const std::vector<std::uint32_t>& all) {
        std::vector<NebulaFrameBlock> blocks(slots.size());
        for (std::size_t b = 0; b < slots.size(); ++b) {
            blocks[b].slot = slots[b];
            blocks[b].camera = NEBULA_NONE32;
        }
        NebulaFrameList list{};
        list.blocks = blocks.data();
        list.block_count = static_cast<std::uint32_t>(blocks.size());
        numbers.take(list, ++serial, stage);
        return numbers.of == all;
    };
    bool ok = are({7u, 8u, 9u, 9u}, 1u, {0u, 1u, 2u, 3u});
    ok &= are({5u, 9u, 8u, 9u}, 1u, {4u, 2u, 1u, 3u});  // one comes and one goes before them, two change places
    ok &= are({8u, 9u, 9u, 7u, 5u}, 1u, {1u, 2u, 3u, 0u, 4u});  // and comes back
    ok &= are({8u, 9u}, 2u, {5u, 6u});
    return expect(ok, "an object keeps its number wherever it stands in the list");
}

// The game's level bias under 0 stays in every look for a sky's hand-drawn levels alone (material_block.h game_lod_bias): a
// draw of any other category, water's among them, has none, whichever maps it reads and whatever else reads them.
bool only_a_sky_keeps_the_games_bias() {
    bool ok = true;
    const auto item_of = [](std::uint32_t category) {
        NebulaFrameItem item{};
        item.flags = NEBULA_ITEM_ONE_MATRIX | NEBULA_ITEM_INDEXED | category << NEBULA_ITEM_CATEGORY_SHIFT;
        return item;
    };
    const auto bias_of = [](const TextureTable& table) { return game_lod_bias(-1.0f, true, table.sky_only()); };
    for (std::uint32_t category = 0u; category <= NEBULA_ITEM_CATEGORY_MASK >> NEBULA_ITEM_CATEGORY_SHIFT; ++category) {
        TextureTable table;
        ok &= bias_of(table) == 0.0f;  // named by nobody yet
        table.name(item_of(category));
        const bool sky = category == NEBULA_CATEGORY_SKY || category == NEBULA_CATEGORY_AIR;
        ok &= bias_of(table) == (sky ? -1.0f : 0.0f);
        TextureTable shared;  // a sky's table that such a draw names too, before or after
        shared.name(item_of(NEBULA_CATEGORY_SKY));
        shared.name(item_of(category));
        shared.name(item_of(NEBULA_CATEGORY_SKY));
        ok &= bias_of(shared) == (sky ? -1.0f : 0.0f);
    }
    return expect(ok, "the game's level bias stays for a sky's own tables alone, never for water's or any other draw's");
}

// What is wrong with a schedule's passes for the async compute queue ("" nothing), read from the nodes' own lists: the levels beside them hold no
// node that touches an image one of them writes, writes one they read, or touches the radiance cache; what they need is made before, and what
// needs them comes after.
std::string aside_fault(const RtSchedule& schedule) {
    const auto name = [](RtRes res) { return res != RtRes::None && !rt_res_info(rt_res_base(res)).history ? rt_res_base(res) : res; };
    const auto touches = [&](const RtNode& node, RtRes res, bool write) {
        for (const RtRes w : node.writes) {
            if (w != RtRes::None && w == res) {
                return true;
            }
        }
        for (const RtRes r : node.reads) {
            if (!write && r != RtRes::None && name(r) == res) {
                return true;
            }
        }
        return false;
    };
    for (std::uint32_t a = 0; a < schedule.count; ++a) {
        const RtNode& one = kRtNodes[schedule.nodes[a]];
        if (schedule.aside[a] != (schedule.aside_to > schedule.aside_from && rt_runs_aside(one))) {
            return std::string(one.name) + " is on the wrong queue";
        }
        for (std::uint32_t b = 0; schedule.aside[a] && b < schedule.count; ++b) {
            const RtNode& two = kRtNodes[schedule.nodes[b]];
            if (schedule.aside[b]) {
                continue;
            }
            bool meets = two.shader == RtShader::PrimaryVis && !two.clear;  // t6: every pass reads the visibility buffer
            meets = meets || two.cache == RtCache::Write || (one.cache == RtCache::Write && two.cache != RtCache::None);
            for (const RtRes w : one.writes) {
                meets = meets || (w != RtRes::None && touches(two, w, false));
            }
            for (const RtRes r : one.reads) {
                meets = meets || (r != RtRes::None && touches(two, name(r), true));
            }
            if (meets && schedule.level[b] >= schedule.aside_from && schedule.level[b] < schedule.aside_to) {
                return std::string(two.name) + " runs beside " + one.name + ", whose images or cache it shares";
            }
        }
    }
    return {};
}

// The passes of the async compute queue (RtSchedule::aside, RtWalk::frame): over every mix of the parts nothing they share with the graphics
// queue's passes is touched beside them, and what they touch keeps its memory for as long. On the stand-in device with the queue: each frame one
// submission of theirs, after the graphics queue's work so far and waited for before what needs them, every pass recorded as without the queue,
// no race between the queues and no use of the raster's named in the other queue's commands. Without the queue, or with a renderer that cannot
// send its commands in the frame's middle, or that sends none just then: the same passes, all on the graphics queue.
bool the_passes_aside_run_beside_the_rest() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    const auto plan_of = [](unsigned mix) {
        RtPlanInput in = traced();
        in.sun = (mix & 1u) != 0u;
        in.lamps = in.lines = (mix & 2u) != 0u;
        in.indirect = (mix & 4u) != 0u;
        in.reflect = (mix & 8u) != 0u;
        in.clear = (mix & 16u) != 0u;
        in.volume = (mix & 32u) != 0u;
        in.guides = (mix & 64u) != 0u;
        in.bounce = (mix & 128u) == 0u;
        return rt_plan(in);
    };
    std::uint32_t with = 0u;
    for (unsigned mix = 0u; mix < 256u; ++mix) {
        const RtPlan plan = plan_of(mix);
        const RtSchedule schedule = rt_schedule(plan);
        const std::string fault = aside_fault(schedule);
        if (!fault.empty()) {
            std::cerr << "  mix " << mix << ": " << fault << '\n';
            ok = false;
        }
        const bool aside = schedule.aside_to > schedule.aside_from;
        with += aside ? 1u : 0u;
        ok &= expect(aside == plan.cache, "the cache's update is aside wherever there is one");
        ok &= expect(!aside || (schedule.aside_from >= 1u && schedule.aside_to <= schedule.levels), "beside levels the schedule has");
        const std::vector<RtImageLife> lives = rt_image_lives(plan);
        for (std::uint32_t n = 0; aside && n < schedule.count; ++n) {
            const RtNode& node = kRtNodes[schedule.nodes[n]];
            for (const RtImageLife& life : lives) {
                const bool touched = std::any_of(std::begin(node.reads), std::end(node.reads), [&](RtRes r) { return r != RtRes::None && rt_res_base(r) == life.res; }) ||
                                     std::any_of(std::begin(node.writes), std::end(node.writes), [&](RtRes w) { return w == life.res; });
                ok &= expect(!schedule.aside[n] || !touched || (life.first <= schedule.aside_from && life.last + 1u >= schedule.aside_to),
                             "an image of the async queue's passes keeps its memory over all the levels beside them");
            }
        }
        // A frame without some of a wider plan's nodes has the wider one's levels beside them, so its images' memory is theirs too.
        const RtPlan wide = plan_of(mix | 16u | 32u);
        const RtSchedule whole = rt_schedule(wide), within = rt_schedule_in(wide, plan);
        ok &= expect(within.aside_from == whole.aside_from && within.aside_to == whole.aside_to && aside_fault(within).empty(), "and so in a wider plan's layout");
    }
    ok &= expect(with == 224u, "every mix with rays that meet surfaces, and a cache");
    // The whole graph: the cache's update beside the clear layer and the composite, from past the lamps to the resolve.
    RtSchedule whole = rt_schedule(plan_of(63u));
    std::uint32_t beside = 0u, aside = 0u;
    int lamps_at = -1, resolve_at = -1;
    for (std::uint32_t n = 0; n < whole.count; ++n) {
        const RtNode& node = kRtNodes[whole.nodes[n]];
        aside += whole.aside[n] ? 1u : 0u;
        beside += !whole.aside[n] && whole.level[n] >= whole.aside_from && whole.level[n] < whole.aside_to ? 1u : 0u;
        lamps_at = node.shader == RtShader::Lights ? static_cast<int>(whole.level[n]) : lamps_at;
        resolve_at = node.shader == RtShader::SharcResolve ? static_cast<int>(whole.level[n]) : resolve_at;
    }
    std::cout << "  the whole graph: " << aside << " passes on the compute queue beside " << beside << " of the graphics queue's, levels " << whole.aside_from << " to "
              << whole.aside_to - 1u << '\n';
    ok &= expect(aside == 1u && beside >= 5u && static_cast<int>(whole.aside_from) == lamps_at + 1 && static_cast<int>(whole.aside_to) == resolve_at &&
                     whole.aside_to + 1u == whole.levels, "the cache's update, beside all that comes after the lamps");
    // Planted: the levels beside them one too early, one too late.
    RtSchedule wrong = whole;
    --wrong.aside_from;
    ok &= expect(!aside_fault(wrong).empty(), "planted: started before the lamps are lit");
    wrong = whole;
    ++wrong.aside_to;
    ok &= expect(!aside_fault(wrong).empty(), "planted: waited for after the resolve");

    // The frames.
    const rt::fake::Log& log = rt::fake::log();
    walk.want(1u, triangle_mesh(0x10000u));
    static int queue = 0, lists[4096] = {};
    std::uint32_t sent = 0u;
    bool sends = true;
    const auto frame = [&](bool can_send, bool clear, bool beams, std::uint32_t parts, bool guides = false) {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.clear = clear;
        in.beams = beams;
        in.parts = parts;
        in.guides = guides;
        in.graphics_queue = &queue;
        if (can_send) {
            in.submit_so_far = [&]() -> void* {
                rt::fake::log().sends += sends ? 1u : 0u;
                return sends ? &lists[sent++ % 4096u] : nullptr;
            };
        }
        return walk.frame(in);
    };
    (void)frame(true, true, true, kRtPartsHigh);  // the first clears the cache
    const RtFrameReport without = frame(true, true, true, kRtPartsHigh);
    ok &= expect(without.refused == 0u && without.aside == 0u && log.async_submits == 0u && sent == 0u, "a device without the queue: every pass on the graphics queue");
    rt::fake::log().async_queue = true;
    const RtFrameReport plain = frame(false, true, true, kRtPartsHigh);
    ok &= expect(plain.recorded == without.recorded && plain.aside == 0u && log.async_submits == 0u, "a renderer that cannot send in the middle: the same");
    sends = false;
    const RtFrameReport held = frame(true, true, true, kRtPartsHigh);
    ok &= expect(held.recorded == without.recorded && held.ran == without.ran && held.aside == 0u && log.async_submits == 0u && log.faults == 0u,
                 "one that sends nothing just then: the same passes, in the graphics queue's commands");
    sends = true;
    const RtFrameReport first = frame(true, true, true, kRtPartsHigh);
    ok &= expect(first.recorded == without.recorded && first.ran == without.ran && first.refused == 0u, "with the queue the same passes run");
    ok &= expect(first.aside == 1u && log.async_passes == 1u && log.async_walks == 1u && log.async_follows == 1u && log.async_waits == 1u && sent == 2u,
                 "the cache's update on it, after the graphics queue's work so far, waited for once");
    ok &= expect(log.async_races == 0u && log.async_raster_uses == 0u && log.alias_faults == 0u && log.faults == 0u, "and nothing of theirs is another pass's meanwhile");
    // Frame after frame, with the air, the water, the parts, the denoiser coming and going, and a new stage's cache to clear.
    std::uint32_t begun = log.ahead_begun;
    for (unsigned f = 0u; f < 96u; ++f) {
        std::uint32_t parts = (f / 32u) == 0u ? kRtPartsHigh : (f / 32u) == 1u ? kRtPartsMedium : kRtPartsLow;
        parts = (f & 8u) != 0u ? rt_parts_without(parts, (f >> 1u) % 6u) : parts;
        const RtFrameReport some = frame(f % 11u != 3u, (f & 1u) != 0u, (f & 2u) != 0u, parts, (f & 16u) != 0u);
        ok &= expect(some.refused == 0u && log.async_races == 0u && log.async_raster_uses == 0u && log.alias_faults == 0u && log.faults == 0u,
                     "frames of every kind: no race, no memory taken early");
    }
    ok &= expect(log.async_walks > 48u && log.async_waits == log.async_walks, "each submission is waited for once");
    // Changes begun ahead end by the use they were begun for.
    std::cout << "  changes begun ahead: " << log.ahead_begun << ", " << log.ahead_met << " ended by their use, " << log.ahead_closed << " where commands were sent or a walk ended, "
              << log.ahead_missed << " by another use\n";
    ok &= expect(log.ahead_begun > begun && log.ahead_missed == 0u && log.ahead_met + log.ahead_closed == log.ahead_begun && log.ahead_met * 3u > log.ahead_begun,
                 "every change begun ahead is ended, a third at the least by the pass it was begun for");
    // A pass of theirs refused by the device: the rest runs, and nothing waits for what was never sent.
    (void)frame(true, true, true, kRtPartsHigh);  // (the cache cleared after Low)
    rt::fake::log().refuse_shader = static_cast<unsigned>(RtShader::SharcUpdate);
    const RtFrameReport less = frame(true, true, true, kRtPartsHigh);
    ok &= expect(less.refused == 1u && less.aside == 0u && log.faults == 0u, "a refused pass aside stops none of the others");
    walk.stop();
    return ok;
}

// The changes of use begun ahead (rt_changes_ahead) against the schedule itself: each image's uses gone through level by level; a change is told
// where, and only where, the use changes with another level between, at the level right after the last use.
bool the_changes_begun_ahead_are_the_schedules() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    std::size_t most = 0u;
    std::vector<RtChangeAhead> told;
    // What `told` gets wrong of `schedule`, in changes missing, wrong or too many.
    const auto wrong = [](const RtSchedule& schedule, bool aside, const std::vector<RtChangeAhead>& list) {
        std::vector<std::uint32_t> levels;
        for (std::uint32_t n = 0; n < schedule.count; ++n) {
            if (levels.empty() || levels.back() != schedule.level[n]) {
                levels.push_back(schedule.level[n]);
            }
        }
        std::size_t faults = 0u, due = 0u;
        for (std::size_t r = 1; r < kRtResCount; ++r) {
            const RtRes res = static_cast<RtRes>(r);
            const RtRes base = rt_res_base(res);
            if (res == RtRes::BlueNoise || rt_res_read_after_walk(res) || (base != res && !rt_res_info(base).history)) {
                continue;
            }
            bool theirs = false;  // an image of the passes aside changes at the fork alone
            for (std::uint32_t n = 0; aside && n < schedule.count; ++n) {
                const RtNode& node = kRtNodes[schedule.nodes[n]];
                theirs = theirs || (schedule.aside[n] && (std::find(std::begin(node.reads), std::end(node.reads), res) != std::end(node.reads) ||
                                                          std::find(std::begin(node.writes), std::end(node.writes), res) != std::end(node.writes)));
            }
            int last = -1, last_write = 0;  // its last use: the level's place in `levels`, and how
            for (std::size_t l = 0; l < levels.size(); ++l) {
                int use = -1;
                for (std::uint32_t n = 0; n < schedule.count; ++n) {
                    if (schedule.level[n] != levels[l] || (aside && schedule.aside[n])) {
                        continue;
                    }
                    for (const RtRes read : kRtNodes[schedule.nodes[n]].reads) {
                        const RtRes of = read == RtRes::None || rt_res_info(rt_res_base(read)).history ? read : rt_res_base(read);
                        use = of == res ? 0 : use;
                    }
                    for (const RtRes write : kRtNodes[schedule.nodes[n]].writes) {
                        use = write == res ? 1 : use;
                    }
                }
                if (use < 0) {
                    continue;
                }
                if (last >= 0 && use != last_write && static_cast<int>(l) > last + 1 && !theirs) {
                    ++due;
                    const std::uint32_t at = levels[static_cast<std::size_t>(last) + 1u];
                    faults += std::count_if(list.begin(), list.end(), [&](const RtChangeAhead& c) { return c.res == res && c.write == (use == 1) && c.level == at; }) == 1 ? 0u : 1u;
                }
                last = static_cast<int>(l);
                last_write = use;
            }
        }
        return faults + (list.size() > due ? list.size() - due : 0u);
    };
    for (unsigned mix = 0u; mix < 128u; ++mix) {
        RtPlanInput in = traced();
        in.sun = (mix & 1u) != 0u;
        in.lamps = in.lines = (mix & 2u) != 0u;
        in.indirect = (mix & 4u) != 0u;
        in.reflect = (mix & 8u) != 0u;
        in.clear = (mix & 16u) != 0u;
        in.volume = (mix & 32u) != 0u;
        in.guides = (mix & 64u) != 0u;
        const RtSchedule schedule = rt_schedule(rt_plan(in));
        for (const bool aside : {false, true}) {
            rt_changes_ahead(schedule, aside, told);
            most = std::max(most, told.size());
            ok &= expect(wrong(schedule, aside, told) == 0u, "every change with a level between is begun ahead, and no other");
            for (std::uint32_t n = 0; aside && n < schedule.count; ++n) {
                const RtNode& node = kRtNodes[schedule.nodes[n]];
                ok &= expect(!schedule.aside[n] || std::none_of(told.begin(), told.end(), [&](const RtChangeAhead& c) {
                                 return std::find(std::begin(node.reads), std::end(node.reads), c.res) != std::end(node.reads) ||
                                        std::find(std::begin(node.writes), std::end(node.writes), c.res) != std::end(node.writes);
                             }),
                             "none of an image the other queue's passes have");
            }
            ok &= expect(std::is_sorted(told.begin(), told.end(), [](const RtChangeAhead& a, const RtChangeAhead& b) { return a.level < b.level; }), "in the order of the levels");
            if (!told.empty()) {  // planted
                std::vector<RtChangeAhead> bad = told;
                bad.back().write = !bad.back().write;
                ok &= expect(wrong(schedule, aside, bad) != 0u, "planted: a change to the use it had");
                bad = told;
                bad.pop_back();
                ok &= expect(wrong(schedule, aside, bad) != 0u, "planted: one left out");
                bad = told;
                --bad.front().level;
                ok &= expect(wrong(schedule, aside, bad) != 0u, "planted: one begun at the level that still uses the image");
            }
        }
    }
    std::cout << "  at most " << most << " changes of use begin ahead in a frame\n";
    ok &= expect(most >= 4u, "the graph has such changes");
    walk.stop();
    return ok;
}

bool every_timed_pass_has_a_bucket() {
    bool ok = true;
    for (const RtNode& node : kRtNodes) {
        ok &= expect(frame_bucket(node.name) != FrameBucket::Count, (std::string("a bucket for the walk's ") + node.name).c_str());
    }
    ok &= expect(frame_bucket(kRtBuildsName) == FrameBucket::AsyncSimulation, "a bucket for the structures' builds");
    ok &= expect(frame_bucket(kRtQueueNames[1]) == FrameBucket::AsyncSimulation, "a bucket for the water's async submission");
    ok &= expect(frame_bucket(kRtQueueNames[3]) == FrameBucket::WorldCache, "a bucket for the walk's own");
    return ok;
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--preset-map") {
        return write_preset_map(argv[2]) ? 0 : 1;
    }
    const rt::fake::ScopedNrd denoiser;  // the built-in denoiser's plug-in is there
    bool ok = true;
    ok &= an_object_keeps_its_number_wherever_it_stands();
    ok &= every_timed_pass_has_a_bucket();
    ok &= only_a_sky_keeps_the_games_bias();
    ok &= the_raster_names_list_items();
    ok &= the_particles_are_placed_under_their_own_bit();
    ok &= the_particles_box_holds_every_square();
    ok &= the_schedule_keeps_every_need_and_batches_levels();
    ok &= the_passes_aside_run_beside_the_rest();
    ok &= the_changes_begun_ahead_are_the_schedules();
    ok &= a_record_reads_back_whole();
    ok &= the_bubble_sphere_is_closed_and_outward();
    ok &= a_renumbered_piece_is_never_named_by_the_raster();
    ok &= a_normal_less_clear_mesh_is_smooth_across_strips();
    ok &= a_glowing_room_takes_a_spine();
    ok &= the_quality_presets_set_each_part();
    ok &= every_custom_vector_is_its_own_word();
    ok &= the_readiness_reads_back();
    ok &= every_mix_of_parts_plans_a_whole_graph();
    ok &= the_graph_is_in_order();
    ok &= inactive_schedules_nothing_and_allocates_nothing();
    ok &= active_runs_the_graph();
    ok &= the_transient_images_share_memory_by_their_lives();
    ok &= the_queues_spans_are_told_while_timed();
    ok &= the_timed_passes_tile_the_walk();
    ok &= the_first_traced_frame_finds_its_things_made();
    ok &= water_is_told_by_the_items();
    ok &= the_waters_box_holds_all_of_it();
    ok &= an_instance_is_asked_only_where_it_must_be();
    ok &= water_has_no_holes();
    ok &= each_layer_takes_its_own_build();
    ok &= the_water_rings_are_traced_under_their_draw();
    ok &= an_instance_waits_for_its_structure();
    ok &= a_skinned_draw_is_posed_on_the_gpu();
    ok &= a_skinned_draw_is_posed_by_its_palette();
    ok &= a_skinned_draws_joints_are_taken_at_the_walks_moment();
    ok &= the_reference_traces_every_sample();
    ok &= a_still_view_is_held_anywhere();
    ok &= the_frame_before_is_found_from_this_frames_eye();
    ok &= the_water_goes_by_the_stages_time();
    ok &= expect(the_sky_is_counted_about_one_axis(false), "what the sky gives is the sky's, wherever he stands");
    ok &= expect(!the_sky_is_counted_about_one_axis(true), "counted about his up as it stands: refused");
    ok &= the_skys_axis_is_the_stages_start();
    ok &= the_histories_hold_their_seconds_at_any_rate();
    ok &= the_clear_layer_is_checkered_below_ultra();
    ok &= the_presets_trace_from_fewer_pixels();
    ok &= what_a_ray_meets_is_lit_apart();
    ok &= a_left_out_pixel_is_no_light();
    ok &= silvered_glass_after_the_point_is_the_clear_layers();
    ok &= a_surface_blended_for_its_fade_alone_is_a_solid();
    ok &= a_whole_surface_is_drawn_before_the_tracers_point();
    ok &= a_marking_laid_over_a_surface_is_its_paint();
    ok &= the_paths_trace_once_a_frame();
    ok &= the_light_shown_is_read_from_the_frame_before_alone();
    ok &= the_skys_groups_are_left();
    ok &= each_denoiser_has_its_plan();
    ok &= the_guides_are_made_when_asked();
    ok &= the_open_sky_is_its_own_albedo();
    ok &= the_denoised_pictures_are_held_by_who_makes_them();
    ok &= bubbles_left_as_sprites_are_mirrored();
    ok &= nothing_is_shown_as_its_rays_leave_it();
    ok &= the_lamps_light_is_known_a_frame_on();
    ok &= the_signals_go_raw_only_with_the_guides();
    ok &= the_signals_are_measured_only_when_asked();
    ok &= a_landmark_lamp_reaches_past_the_small_caps();
    ok &= a_records_pictures_lie_where_it_says();
    ok &= the_record_round_trips();
    ok &= a_painted_reflection_takes_the_draws_registers();
    ok &= the_material_names_undo();
    ok &= the_cache_ages_only_while_the_view_moves();
    ok &= the_strongest_lamps_are_kept();
    ok &= what_changes_by_itself_is_told();
    ok &= the_lamps_plan_their_passes();
    ok &= the_indirect_light_plans_its_passes();
    ok &= the_air_plans_its_passes();
    ok &= the_light_grid_lists_each_emitter_where_it_reaches();
    ok &= the_emitters_are_finished_binned_and_linked();
    ok &= a_beam_keeps_its_way_share_and_reach();
    ok &= a_cone_of_light_is_measured_and_spreads();
    ok &= a_pictures_camera_is_logged_as_the_camera_step_takes_it();
    ok &= the_stage_rows_are_read();
    ok &= the_effect_rows_are_read();
    ok &= the_game_passes_the_trace_stands_for_are_left_out();
    ok &= the_code_drawn_props_are_lit_and_traced();
    ok &= a_mods_mii_head_is_a_solid_of_the_scene();
    ok &= a_band_stands_where_the_raster_draws_it();
    ok &= a_code_drawn_props_painted_corners_stay_painted();
    ok &= a_normal_mapped_object_keeps_its_colour_and_relief();
    ok &= the_fur_shells_name_their_skin();
    ok &= a_warp_pods_beam_lies_over_the_picture();
    ok &= a_mesh_without_normals_is_round_where_its_faces_are();
    ok &= expect(the_eye_dives_where_the_surface_is(false), "a picture between two steps is under water where its own eye is");
    ok &= expect(!the_eye_dives_where_the_surface_is(true), "planted: every picture of the step by the step's word");
    ok &= expect(the_eye_dives_where_the_wave_is(false), "the eye is under water where the wave over it is, not where the sea lies at rest");
    ok &= expect(!the_eye_dives_where_the_wave_is(true), "planted: the still plane, with the wave 12 units over it or under it");
    ok &= expect(each_denoiser_has_the_side_of_every_pixel(), "either denoiser's frame has each pixel's side of the sea");
    ok &= expect(the_camera_goes_through_the_sea_by_halves(false), "the picture goes under the sea by the wave's line across it, not whole");
    ok &= expect(!the_camera_goes_through_the_sea_by_halves(true), "planted: the eye as a point, the whole picture over in one frame");
    ok &= expect(level_ground_is_lit_as_its_plane(false), "level ground is lit as its plane up to its rim, and a hill keeps its own normals");
    ok &= expect(!level_ground_is_lit_as_its_plane(true), "planted: the lawn with the normals it came with");
    if (!ok) {
        std::cerr << "rt_walk_tests: FAILED\n";
        return 1;
    }
    std::cout << "rt_walk_tests: ok\n";
    return 0;
}
