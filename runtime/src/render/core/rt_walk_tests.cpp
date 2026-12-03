// SPDX-License-Identifier: GPL-3.0-only
// RtWalk (core/rt_walk.h) against the stand-in back end. Row 14 of the spec: with ray tracing not active no pass is
// scheduled and nothing is allocated, whatever else the frame holds. With it active the GPU places the instances, the scene
// is built over them and the frame graph runs in its order; a frame that lacks what the passes read says why and records
// none.
#include "render/core/rt_walk.h"

#include "render/rt/rt_backend_fake.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iostream>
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

// Upload memory that outlives the frame: every allocation its own block, 256-byte aligned by padding.
class Arena {
public:
    RtAllocate allocator() {
        return [this](std::size_t bytes, std::size_t alignment) {
            blocks_.emplace_back(bytes + alignment, std::uint8_t{0});
            const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(blocks_.back().data());
            const std::uintptr_t at = (base + alignment - 1u) & ~(std::uintptr_t{alignment} - 1u);
            return RtUpload{reinterpret_cast<void*>(at), static_cast<gpu::Address>(at)};
        };
    }

private:
    std::deque<std::vector<std::uint8_t>> blocks_;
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

// The graph itself: every pass reads only what an earlier pass writes, the frame before's image of one some pass writes,
// or nothing; the visibility pass comes first; no pass binds more than the registers hold; and the last pass writes the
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
            if (!before && !written[static_cast<std::size_t>(res)]) {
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
    // has none of the filter's passes, the real-time one none of the reference's.
    rt::fake::ScopedRtOn on;
    RtWalk started;  // active needs a started tracer
    ok &= expect(started.start(nullptr, nullptr), "the walk starts");
    for (const bool reference : {false, true}) {
        RtPlanInput in{true, true, true};
        in.reference = reference;
        const RtPlan plan = rt_plan(in);
        if (!expect(plan.count > 2u && plan.reference == reference, "a plan with everything it needs has its passes")) {
            ok = false;
            continue;
        }
        ok &= expect(kRtNodes[plan.nodes[0]].shader == RtShader::PrimaryVis && kRtNodes[plan.nodes[plan.count - 1u]].shader == RtShader::Apply,
                     "each plan starts with the visibility buffer and ends with the factor");
        bool filter = false, own = false;
        for (std::uint32_t n = 0; n < plan.count; ++n) {
            const RtShader shader = kRtNodes[plan.nodes[n]].shader;
            filter = filter || shader == RtShader::SunTime || shader == RtShader::SunBlur || shader == RtShader::SunTiles;
            own = own || kRtNodes[plan.nodes[n]].reference;
        }
        ok &= expect(reference ? !filter && own && plan.count == 7u : filter && !own,
                     reference ? "the reference: the sun and its mean, no filter" : "the real-time plan: the filter, none of the reference's");
    }
    return ok;
}

// The real-time graph's node count.
std::uint32_t real_time_nodes() {
    std::uint32_t count = 0u;
    for (const RtNode& node : kRtNodes) {
        count += node.reference ? 0u : 1u;
    }
    return count;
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
    ok &= expect(log.buffers == 2u && walk.sharc_hash() != rt::kNoBuffer && walk.sharc_data() != rt::kNoBuffer,
                 "the cache's two buffers are made at the start");
    ok &= expect(log.images == 0u && log.passes == 0u, "and no image or pass until a frame has something to trace");
    walk.want(1u, triangle_mesh(0x10000u));
    walk.want(2u, triangle_mesh(0x20000u));

    ++world.frame_index;
    const RtFrameReport first = walk.frame(world.input());
    ok &= expect(first.scene && first.instances == 2u && log.scene_instances == 2u, "the first frame builds its meshes and its scene");
    ok &= expect(walk.instance_buffer() != rt::kNoBuffer && log.buffers == 3u, "the instances are written into a buffer of the tracer's");
    // The instances, the noise (once), and every node.
    const std::uint32_t nodes = real_time_nodes();
    ok &= expect(first.recorded == nodes && first.refused == 0u && first.factor, "every pass of the graph is recorded and the factor written");
    ok &= expect(log.passes == nodes + 2u, "and the back end saw them with the instances' pass and the noise's");
    ok &= expect(log.faults == 0u, "no buffer is both read and written");
    ok &= expect(log.images != 0u, "the images were made by the frame that needed them");
    const std::uint32_t images = log.images;

    ++world.frame_index;
    const std::uint32_t passes = log.passes;
    const RtFrameReport second = walk.frame(world.input());
    ok &= expect(second.recorded == nodes && log.passes == passes + nodes + 1u, "the next frame fills no noise again");
    ok &= expect(log.images == images, "and makes no image at the same size");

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
    const RtFrameReport reference = walk.frame(in);
    ok &= expect(reference.recorded == 2u + 2u * kRtReferenceSamples + 1u && reference.refused == 0u && reference.factor,
                 "the visibility buffer, the surfaces, the sun and its mean for every sample, and the factor");
    ok &= expect(walk.image(RtRes::MeanA) != rt::kNoImage && walk.image(RtRes::MeanB) != rt::kNoImage &&
                     rt::fake::log().images > images,
                 "the reference's means are made when it is asked for");
    ok &= expect(reference.ran[static_cast<std::size_t>(std::find_if(std::begin(kRtNodes), std::end(kRtNodes), [](const RtNode& node) {
                                    return node.shader == RtShader::SunTime;
                                }) - std::begin(kRtNodes))] == 0u,
                 "and the real-time filter does not run");
    ++world.frame_index;
    const RtFrameReport back = walk.frame(world.input());
    ok &= expect(back.factor && walk.image(RtRes::MeanA) == rt::kNoImage, "back to real time, the means go");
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
    ok &= expect(log.passes == passes + real_time_nodes() + 3u, "one skin pass besides the instances', the noise's and the graph's");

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

}  // namespace

int main() {
    bool ok = true;
    ok &= the_graph_is_in_order();
    ok &= inactive_schedules_nothing_and_allocates_nothing();
    ok &= active_runs_the_graph();
    ok &= an_instance_waits_for_its_structure();
    ok &= a_skinned_draw_is_posed_on_the_gpu();
    ok &= the_reference_traces_every_sample();
    if (!ok) {
        std::cerr << "rt_walk_tests: FAILED\n";
        return 1;
    }
    std::cout << "rt_walk_tests: ok\n";
    return 0;
}
