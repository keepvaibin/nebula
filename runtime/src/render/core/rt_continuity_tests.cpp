// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the tracer keeps from picture to picture, over the stand-in back end: a picture the machine missed is no reason to
// start a history again, and neither is a step of the dynamic resolution; the histories' two images swap with the walks
// that ran, not with the frames that passed; a walk that traced nothing leaves no history; a new effect's lamp shines in
// the very picture that shows it; with raw signals none of the walk's own filters runs; and the mirror's copy of a skinned
// body takes no turn in the numbering that names the bodies (rt_glue.cpp, read as text).
#include "galaxy/benchmark.h"
#include "render/core/rt_walk.h"
#include "render/rt/rt_backend_fake.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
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

struct World {
    std::deque<std::vector<std::uint8_t>> blocks;
    int depth = 0;
    std::vector<RtInstanceIn> instances;
    std::uint64_t frame_index = 0u;

    World() {
        RtInstanceIn one{};
        one.key = 1u;
        one.id = 1u;
        one.rows_at = 96u;
        one.mask = rt::kMaskOpaque;
        instances.push_back(one);
    }
    RtFrameInput input() {
        RtFrameInput in;
        in.commands = &depth;
        in.descriptors = &depth;
        in.frame_slot = static_cast<unsigned>(frame_index % kFramesInFlight);
        in.frame_index = frame_index;
        in.width = 640u;
        in.height = 360u;
        in.depth.texture = &depth;
        in.mesh[rt::kPassMeshArenas] = {0x40000000u, 1u << 20};
        in.allocate = [this](std::size_t bytes, std::size_t alignment) {
            blocks.emplace_back(bytes + alignment, std::uint8_t{0});
            const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(blocks.back().data());
            const std::uintptr_t at = (base + alignment - 1u) & ~(std::uintptr_t{alignment} - 1u);
            return RtUpload{reinterpret_cast<void*>(at), static_cast<gpu::Address>(at)};
        };
        in.instances = instances;
        in.sun[2] = 1.0f;
        return in;
    }
};

rt::TriangleInput triangle_mesh() {
    rt::TriangleInput input;
    input.positions = 0x10000u;
    input.vertex_count = 3000u;
    input.indices = 0x110000u;
    input.index_count = 3000u;
    return input;
}

// The frame constants the last surface pass was given.
RtFrameConstants constants() {
    RtFrameConstants out{};
    const std::uint64_t at = rt::fake::log().shader_constants[static_cast<unsigned>(RtShader::Surface)];
    if (at != 0u) {
        std::memcpy(&out, reinterpret_cast<const void*>(static_cast<std::uintptr_t>(at)), sizeof(out));
    }
    return out;
}

bool missed_pictures_keep_the_history() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh());
    ++world.frame_index;
    ok &= expect(walk.frame(world.input()).recorded != 0u && constants().kept[2] == 0u, "the first walk has no history");
    std::uint32_t count = constants().more[1];
    std::uint32_t guide = walk.image(RtRes::Guide);
    // One, two and three pictures missed: by the frame's number a gap of two leaves the parity where it was, and the walk
    // then wrote over the history it was reading.
    for (const std::uint64_t gap : {1u, 2u, 3u, 4u, 2u, 1u}) {
        world.frame_index += gap;
        ok &= expect(walk.frame(world.input()).recorded != 0u, "a walk after missed pictures traces");
        const RtFrameConstants now = constants();
        ok &= expect(now.kept[2] == 1u, "missed pictures: the history is kept");
        ok &= expect(now.more[1] == count + 1u, "the noise's step is the walk's, one on from the last");
        ok &= expect(walk.image(RtRes::Guide) != guide, "each walk writes the pair's other image");
        guide = walk.image(RtRes::Guide);
        count = now.more[1];
    }
    ++world.frame_index;
    RtFrameInput cut = world.input();
    cut.cut = true;
    ok &= expect(walk.frame(cut).recorded != 0u && constants().kept[2] == 0u, "a cut starts the history again");
    ++world.frame_index;
    ok &= expect(walk.frame(world.input()).recorded != 0u && constants().kept[2] == 1u, "and the walk after it has one");
    world.frame_index += kRtMostFramesApart + 1u;
    ok &= expect(walk.frame(world.input()).recorded != 0u && constants().kept[2] == 0u, "the tracer off for longer than a few pictures: a new history");
    // A walk that traced nothing: no upload memory. The eye's view before has moved on, so the next has no history.
    ++world.frame_index;
    RtFrameInput full = world.input();
    full.allocate = [](std::size_t, std::size_t) { return RtUpload{}; };
    ok &= expect(walk.frame(full).recorded == 0u, "no memory: nothing traced");
    const std::uint32_t still = constants().more[1];
    ++world.frame_index;
    ok &= expect(walk.frame(world.input()).recorded != 0u && constants().kept[2] == 0u, "a walk after a failed one has no history");
    ok &= expect(constants().more[1] == still + 1u, "and the failed one was not counted");
    return ok;
}

bool a_resolution_step_keeps_images_and_history() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh());
    const auto at = [&](unsigned width, unsigned height) {
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.width = width;
        in.height = height;
        in.image_width = 1280u;
        in.image_height = 720u;
        return walk.frame(in).recorded != 0u;
    };
    ok &= expect(at(1280u, 720u) && at(1280u, 720u), "two walks at the whole size");
    const std::uint32_t a = walk.image(RtRes::Guide), made = rt::fake::log().images;
    ok &= expect(at(1120u, 630u), "a smaller step");
    const std::uint32_t b = walk.image(RtRes::Guide);
    ok &= expect(constants().kept[2] == 1u && rt::fake::log().images == made, "a step down makes no image and keeps the history");
    ok &= expect(at(960u, 540u) && walk.image(RtRes::Guide) == a && constants().kept[2] == 1u, "the next step reads the pair it had");
    ok &= expect(at(1280u, 720u) && walk.image(RtRes::Guide) == b && constants().kept[2] == 1u && rt::fake::log().images == made,
                 "back up: the same images, the history kept");
    ++world.frame_index;
    RtFrameInput grown = world.input();
    grown.width = grown.image_width = 1600u;
    grown.height = grown.image_height = 900u;
    ok &= expect(walk.frame(grown).recorded != 0u && constants().kept[2] == 0u && rt::fake::log().images != made,
                 "another size of the scene's targets makes them anew");
    return ok;
}

bool raw_signals_plan_no_filter() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    RtWalk started;
    ok &= expect(started.start(nullptr, nullptr), "the walk starts");
    RtPlanInput in{true, true, true};
    in.lamps = in.indirect = in.reflect = in.clear = in.volume = true;
    const std::uint32_t filtered = rt_plan(in).count;
    in.guides = true;
    for (const bool apart : {false, true}) {
        in.clear_apart = apart;
        const RtPlan plan = rt_plan(in);
        std::vector<bool> written(kRtResCount, false);
        std::uint32_t composites = 0u, suns = 0u, clear_times = 0u, apart_rays = 0u;
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            const RtNode& node = kRtNodes[plan.nodes[n]];
            apart_rays += node.shader == RtShader::ReflectTrace || node.shader == RtShader::IndirectTrace || node.shader == RtShader::HitOrder ? 1u : 0u;
            ok &= expect(node.shader != RtShader::SunTiles && node.shader != RtShader::SunTime && node.shader != RtShader::SunBlur &&
                             !rt_denoises(node),
                         "raw signals: no filter over the sun, and none of the denoiser's own");
            for (const RtRes read : node.reads) {
                if (read != RtRes::None && rt_res_base(read) == read && !rt_optional_read(node, read)) {
                    ok &= expect(written[static_cast<std::size_t>(read)], "raw signals: every read was written before it");
                }
            }
            for (const RtRes write : node.writes) {
                if (write != RtRes::None) {
                    written[static_cast<std::size_t>(write)] = true;
                }
            }
            composites += node.shader == RtShader::ReflectOut ? 1u : 0u;
            suns += node.shader == RtShader::Sun && !node.clear ? 1u : 0u;
            clear_times += node.shader == RtShader::ClearTime ? 1u : 0u;
        }
        std::cout << "  raw signals: " << plan.count << " passes (" << filtered << " with the filters)\n";
        ok &= expect(plan.raw && composites == 1u && suns == 1u, "raw signals: one sun pass and one specular picture");
        ok &= expect(clear_times == (apart ? 1u : 0u), "the clear layer's own filter only where the denoiser leaves that layer alone");
        // The guides' pass and the cache's clear (a new stage's alone) counted, the clear layer's own filter apart; the mirrors and the bounce one each, as
        // they were before their rays and the order of what those met had passes of their own (rt_hit_record.hlsli).
        ok &= expect(apart_rays == 4u && plan.count - apart_rays - (apart ? 1u : 0u) <= 24u, "raw signals: at most 24 passes");
        for (const RtRes made : {RtRes::SunOut, RtRes::LightsRaw, RtRes::LightsSpec, RtRes::IndirectRaw, RtRes::ReflectRaw, RtRes::ReflectHitInfo,
                                 RtRes::Mirror}) {
            ok &= expect(written[static_cast<std::size_t>(made)], "raw signals: what the composite reads is made");
        }
    }
    in.signals = true;
    const RtPlan measured = rt_plan(in);
    bool raw_alone = measured.raw;
    for (std::uint32_t n = 0; n < measured.count; ++n) {
        raw_alone = raw_alone && !rt_takes_denoised(kRtNodes[measured.nodes[n]]);
    }
    ok &= expect(raw_alone, "raw signals measured: only those that no filter makes");
    // What the guides and the mask read outside their own reads keeps its memory to the frame's end (t8, t11).
    in.signals = false;
    bool kept = false;
    for (const RtImageLife& life : rt_image_lives(rt_plan(in))) {
        kept = kept || (life.res == RtRes::ReflectHitInfo && life.last == rt_schedule(rt_plan(in)).levels);
    }
    ok &= expect(kept, "what the reflections' rays met is kept for the guides and the mask");
    return ok;
}

// The mask's pass runs on every frame with raw signals, whatever else ran: a frame with no lamp and no reflection too.
bool the_mask_is_made_for_every_raw_frame() {
    bool ok = true;
    for (const bool guides : {false, true}) {
        rt::fake::ScopedRtOn on;
        rt::fake::reset_log();
        World world;
        RtWalk walk;
        ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
        walk.want(1u, triangle_mesh());
        ++world.frame_index;
        RtFrameInput in = world.input();
        in.guides = guides;
        in.parts = 0x3u;  // the sun alone
        ok &= expect(walk.frame(in).recorded != 0u, "the walk traces");
        int mask = 0;
        RtReactiveInput out;
        out.commands = &mask;
        out.descriptors = &mask;
        out.frame_slot = in.frame_slot;
        out.frame_index = in.frame_index;
        out.mask.texture = &mask;
        out.allocate = in.allocate;
        ok &= expect(walk.reactive(out) == guides, guides ? "raw signals: the mask is made though no signal changed it"
                                                          : "with the filters, a frame that changed nothing leaves the mask alone");
    }
    return ok;
}

// The radiance cache's two tables: the update reads one and writes the other, the resolve the other way about, and what the
// resolve wrote the next frame's bounce reads, which runs before the update; the next frame's update reads what this one's wrote. A resolve that did not run leaves
// them where they are. A new stage clears both.
bool no_pass_reads_the_cache_it_writes() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    walk.want(1u, triangle_mesh());
    const rt::fake::Log& log = rt::fake::log();
    const auto cache = [&](RtShader shader) { return log.shader_cache[static_cast<unsigned>(shader)]; };
    const auto passes = [&](RtShader shader) { return log.shader_passes[static_cast<unsigned>(shader)]; };
    std::uint32_t added_to = rt::kNoBuffer, resolved[2] = {rt::kNoBuffer, rt::kNoBuffer};
    for (std::uint32_t n = 0u; n < 4u; ++n) {
        ++world.frame_index;
        ok &= expect(walk.frame(world.input()).recorded != 0u && passes(RtShader::SharcUpdate) == n + 1u && passes(RtShader::SharcResolve) == n + 1u,
                     "the cache's update and resolve run");
        const std::uint32_t* update = cache(RtShader::SharcUpdate);
        const std::uint32_t* resolve = cache(RtShader::SharcResolve);
        const std::uint32_t* bounce = cache(RtShader::Indirect);
        for (std::uint32_t half = 0u; half < 2u; ++half) {  // the keys, the cells
            ok &= expect(update[half] != rt::kNoBuffer && update[2u + half] != rt::kNoBuffer && update[half] != update[2u + half],
                         "the update reads the one table and adds to the other");
            ok &= expect(resolve[half] == update[2u + half] && resolve[2u + half] == update[half], "the resolve reads what the update added to and writes the other");
            ok &= expect((n == 0u || bounce[half] == resolved[half]) && bounce[half] == update[2u + half] && bounce[2u + half] == rt::kNoBuffer,
                         "the bounce reads what the frame before's resolve wrote, before the update adds to it");
            resolved[half] = resolve[2u + half];
        }
        ok &= expect(n == 0u || update[0] == added_to, "each update reads the table the last one added to");
        added_to = update[2];
    }
    ok &= expect(passes(RtShader::SharcClear) == 2u, "both tables are cleared, once");
    rt::fake::log().refuse_shader = static_cast<unsigned>(RtShader::SharcResolve);
    ++world.frame_index;
    ok &= expect(walk.frame(world.input()).recorded != 0u, "a frame whose resolve was refused");
    const std::uint32_t reads = cache(RtShader::SharcUpdate)[0];
    rt::fake::log().refuse_shader = ~0u;
    ++world.frame_index;
    ok &= expect(walk.frame(world.input()).recorded != 0u && cache(RtShader::SharcUpdate)[0] == reads, "no resolve: the tables stay where they are");
    ok &= expect(log.faults == 0u, "no pass reads a table in write use, or writes one in read use");
    return ok;
}

bool a_new_effect_shines_in_its_first_picture() {
    bool ok = true;
    RtLamp lamp;
    lamp.id = 5u;
    lamp.candela = 100.0f;
    std::vector<RtSteadyLamp> steady;
    std::vector<RtLamp> lamps{lamp};
    (void)rt_steady_lamps(lamps, steady, 0u);
    ok &= expect(lamps.size() == 1u && lamps[0].candela > 0.0f, "met between two steps, an effect's lamp is listed at once");
    const float first = lamps.empty() ? 0.0f : lamps[0].candela;
    lamps.assign(1u, lamp);
    (void)rt_steady_lamps(lamps, steady, 0u);
    ok &= expect(lamps.size() == 1u && std::fabs(lamps[0].candela - first) < 1e-3f, "another picture of that step: the same light");
    lamps.assign(1u, lamp);
    (void)rt_steady_lamps(lamps, steady, 1u);
    ok &= expect(lamps.size() == 1u && lamps[0].candela > first && lamps[0].candela < 100.0f, "and it rises with the next step");
    return ok;
}

struct Spans {
    std::size_t most = 0u;
};
Spans g_spans;
void see_spans(const char* const*, const double*, const double*, const bool*, std::size_t count) {
    g_spans.most = std::max(g_spans.most, count);
}
void see_frame(const char* const*, const double*, std::size_t, double) {}

// With no async work a frame tells the tracer's span alone, whether its first draw was marked or not.
bool a_marked_first_draw_is_no_span_without_async_work() {
    bool ok = true;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    World world;
    RtWalk walk;
    ok &= expect(walk.start(nullptr, nullptr), "the walk starts");
    rt::fake::log().tick_ms = 0.001;
    walk.want(1u, triangle_mesh());
    ::galaxy::bench::g_tracer_frame_hook.store(see_frame);
    ::galaxy::bench::g_queue_spans_hook.store(see_spans);
    for (unsigned f = 0; f < 6u; ++f) {
        ++world.frame_index;
        const RtFrameInput in = world.input();
        walk.mark_first_draw(in.commands, in.frame_slot, in.descriptors, in.frame_index);
        (void)walk.frame(in);
    }
    ::galaxy::bench::g_tracer_frame_hook.store(nullptr);
    ::galaxy::bench::g_queue_spans_hook.store(nullptr);
    return ok && expect(g_spans.most == 1u, "no async work: the tracer's span alone");
}

bool the_mirrors_copy_takes_no_turn() {
    std::ifstream file(GALAXY_RT_GLUE_CPP, std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const std::size_t skipped = source.find("if (skinned && mirror_view) {"), counted = source.find("frame_skin_draws[item.mesh]++");
    bool ok = expect(!source.empty() && counted != std::string::npos, "rt_glue.cpp read");
    ok &= expect(skipped != std::string::npos && skipped < counted, "a mirror's copy of a skinned body is passed by before the bodies are numbered");
    ok &= expect(source.find("rt::kSkinKeyBit |") != std::string::npos, "a skinned body's key says so (Geometry::refit builds it at once)");
    return ok;
}

}  // namespace

int main() {
    bool ok = missed_pictures_keep_the_history();
    ok &= a_resolution_step_keeps_images_and_history();
    ok &= raw_signals_plan_no_filter();
    ok &= the_mask_is_made_for_every_raw_frame();
    ok &= no_pass_reads_the_cache_it_writes();
    ok &= a_new_effect_shines_in_its_first_picture();
    ok &= a_marked_first_draw_is_no_span_without_async_work();
    ok &= the_mirrors_copy_takes_no_turn();
    std::cout << (ok ? "rt continuity: all passed\n" : "rt continuity: FAILED\n");
    return ok ? 0 : 1;
}
