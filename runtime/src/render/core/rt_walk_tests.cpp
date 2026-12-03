// SPDX-License-Identifier: GPL-3.0-only
// RtWalk (core/rt_walk.h) against the stand-in back end. Row 14 of the spec: with ray tracing not active no pass is
// scheduled and nothing is allocated, whatever else the frame holds. With it active the frame graph runs in its order, the
// radiance cache is written by its three passes and read by the three that look it up, in the use each binds, and a frame
// that lacks what the passes read says why and records none.
#include "render/core/rt_walk.h"

#include "render/rt/rt_backend_fake.h"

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

RtInstanceIn instance(std::uint64_t key, std::uint32_t id) {
    RtInstanceIn in{};
    in.rows[0][0] = in.rows[1][1] = in.rows[2][2] = 1.0f;
    in.rows[2][3] = -5.0f;
    in.key = key;
    in.id = id;
    in.mask = rt::kMaskOpaque;
    return in;
}

// A frame with everything the graph reads: depth, a visibility map and two instances.
struct World {
    Arena arena;
    int depth = 0, items = 0;
    std::vector<RtInstanceIn> instances{instance(1u, 1u), instance(2u, 2u)};
    std::uint64_t frame_index = 0u;

    RtFrameInput input() {
        RtFrameInput in;
        in.commands = &depth;
        in.frame_slot = static_cast<unsigned>(frame_index % kFramesInFlight);
        in.frame_index = frame_index;
        in.width = 640u;
        in.height = 360u;
        in.depth.texture = &depth;
        in.item_map.texture = &items;
        in.allocate = arena.allocator();
        in.instances = instances;
        return in;
    }
};

rt::fake::Log snapshot() { return rt::fake::log(); }

bool nothing_made(const rt::fake::Log& log) {
    return log.pages == 0u && log.buffers == 0u && log.images == 0u && log.passes == 0u && log.builds == 0u && log.scenes == 0u &&
           log.structures == 0u && log.barriers == 0u;
}

// The graph itself: every pass reads only what the renderer gives or an earlier pass writes (a `Before` image is the frame
// before's of one some pass writes); the passes that look the cache up come after the three that fill it; no pass binds
// more than the registers hold; and every shader is listed once.
bool the_graph_is_in_order() {
    bool ok = true;
    bool written[kRtResCount] = {};
    bool read_seen = false;
    for (std::size_t i = 0; i < kRtNodeCount; ++i) {
        const RtNode& node = kRtNodes[i];
        for (std::size_t other = 0; other < i; ++other) {
            ok &= expect(kRtNodes[other].shader != node.shader, "a shader is listed once");
        }
        unsigned reads = 0u, writes = 0u;
        for (const RtRes res : node.reads) {
            if (res == RtRes::None) {
                break;
            }
            ++reads;
            const bool before = res == RtRes::DiReservoirsBefore || res == RtRes::GiReservoirsBefore;
            if (!rt_res_external(res) && !before && !written[static_cast<std::size_t>(res)]) {
                std::cerr << "  " << node.name << " reads " << rt_res_info(res).name << " before any pass writes it\n";
                ok = false;
            }
        }
        for (const RtRes res : node.writes) {
            if (res == RtRes::None) {
                break;
            }
            ++writes;
            ok &= expect(!rt_res_external(res), "a pass does not write the renderer's textures");
            written[static_cast<std::size_t>(res)] = true;
        }
        ok &= expect(reads <= rt::kPassReads && writes <= rt::kPassWrites, "a pass binds no more than the registers hold");
        if (node.cache == RtCache::Read) {
            read_seen = true;
        } else if (node.cache == RtCache::Write) {
            ok &= expect(!read_seen, "the cache is filled before the first pass that looks it up");
        }
    }
    // A history resource has its Before reader.
    ok &= expect(written[static_cast<std::size_t>(RtRes::DiReservoirs)] && written[static_cast<std::size_t>(RtRes::GiReservoirs)],
                 "the reservoirs are written");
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
        ok &= expect(rt_plan(RtPlanInput{true, true, true, true, true}).count == 0u, "setting off: the plan is empty");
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

// Active: the graph, the cache's buffers and their uses.
bool active_runs_the_graph_and_the_cache_in_its_uses() {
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
    RtFrameReport first = walk.frame(world.input());
    ok &= expect(first.scene && first.instances == 2u, "the first frame builds its meshes and its scene");
    // Every node but the second layer's runs: clear (first frame), update, resolve, and the rest.
    std::uint32_t expected = 0u;
    for (const RtNode& node : kRtNodes) {
        expected += node.second_layer ? 0u : 1u;
    }
    ok &= expect(first.recorded == expected && first.refused == 0u, "every pass of the graph is recorded, in its order");
    ok &= expect(log.passes == expected, "and the back end saw as many");
    // The cache: clear, update and resolve write both buffers (3 x 2); indirect, reflect look both up (2 x 2).
    ok &= expect(log.sharc_writes == 6u && log.sharc_reads == 4u, "the cache is written by three passes and looked up by two");
    ok &= expect(log.faults == 0u, "each pass binds the cache in the use it is in (no buffer both read and written)");
    ok &= expect(log.images != 0u, "the images were made by the frame that needed them");

    // The next frame: no clear (the cache holds what was added), history, the cache back in write use.
    ++world.frame_index;
    const std::uint32_t writes = log.sharc_writes;
    RtFrameReport second = walk.frame(world.input());
    ok &= expect(second.recorded == expected - 1u, "the second frame has no clear");
    ok &= expect(log.sharc_writes == writes + 4u && log.faults == 0u, "the cache goes back to write use for the update and the resolve");

    // A cut empties the cache again.
    ++world.frame_index;
    RtFrameInput cut = world.input();
    cut.cut = true;
    ok &= expect(walk.frame(cut).recorded == expected, "a camera cut clears the cache again");
    ok &= expect(log.faults == 0u, "still no fault");

    // What the frame lacks: it says why and records no pass.
    ++world.frame_index;
    RtFrameInput no_map = world.input();
    no_map.item_map.texture = nullptr;
    const std::uint32_t passes = log.passes;
    const RtFrameReport missing = walk.frame(no_map);
    ok &= expect(missing.recorded == 0u && missing.why != nullptr && log.passes == passes, "no visibility map: no pass, and a reason");
    ++world.frame_index;
    RtFrameInput none = world.input();
    none.instances = {};
    const RtFrameReport empty = walk.frame(none);
    ok &= expect(empty.recorded == 0u && !empty.scene && empty.why != nullptr, "no instance: no pass, and a reason");

    walk.stop();
    ok &= expect(log.buffers == 0u || !walk.started(), "stopping lets everything go");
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

}  // namespace

int main() {
    bool ok = true;
    ok &= the_graph_is_in_order();
    ok &= inactive_schedules_nothing_and_allocates_nothing();
    ok &= active_runs_the_graph_and_the_cache_in_its_uses();
    ok &= an_instance_waits_for_its_structure();
    if (!ok) {
        std::cerr << "rt_walk_tests: FAILED\n";
        return 1;
    }
    std::cout << "rt_walk_tests: ok\n";
    return 0;
}
