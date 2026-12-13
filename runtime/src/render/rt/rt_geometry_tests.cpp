// SPDX-License-Identifier: GPL-3.0-only
// The tracer's bottom-level structures (rt_geometry.h) against a stand-in back end: ranges are taken best fit and
// merge when given back; a mesh is built once, named in the frame it is built, compacted when its size is known and
// released only when no frame can name it; a budget spreads builds over frames but never starves; a moving mesh is
// refitted, rebuilt now and then, and forgotten when no frame names it; and nothing a real back end would refuse is
// ever recorded. And the scene (rt_scene.h): its structure grows with its instances and the one it leaves goes only
// when no frame can read it. A skinned draw keeps its material's faces; and while the tracer runs, the raster's detail
// never drops the curved surfaces the structures hold.
#include "galaxy/render/detail_governor.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_omm_upload.h"
#include "render/core/rt_walk.h"
#include "render/rt/rt_backend_fake.h"
#include "render/rt/rt_geometry.h"
#include "render/rt/rt_scene.h"

#include <iostream>

namespace {

using namespace galaxy::render::rt;
using galaxy::render::kFramesInFlight;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

// A mesh of `triangles`, its vertices at a made-up address.
TriangleInput mesh(std::uint32_t triangles, std::uint64_t at = 0x1000u) {
    TriangleInput input;
    input.positions = at;
    input.vertex_count = triangles * 3u;
    input.indices = at + 0x800000u;
    input.index_count = triangles * 3u;
    return input;
}

struct Run {
    Backend backend;
    Geometry geometry{backend};
    std::uint64_t frame = 0u;
    Run() { (void)backend.start(nullptr); }
    void step(std::uint64_t budget = 0u) {
        ++frame;
        geometry.frame(nullptr, static_cast<unsigned>(frame % kFramesInFlight), frame, budget);
        geometry.refit();
    }
};

bool ranges_fit_and_merge() {
    RangePages pages;
    bool ok = expect(!pages.take(1000u), "no page, no range");
    pages.add_page(0u, 1u << 20u);
    const Range a = pages.take(1000u), b = pages.take(5000u), c = pages.take(300u);
    ok &= expect(a && b && c && a.size == 1024u && b.size == 5120u && c.size == 512u, "sizes are aligned to 256 bytes");
    ok &= expect(a.offset == 0u && b.offset == 1024u && c.offset == 6144u, "ranges follow one another");
    pages.give_back(b);
    const Range d = pages.take(4000u);
    ok &= expect(d.offset == 1024u, "a freed range is taken again before fresh memory (the smallest that fits)");
    pages.give_back(a);
    pages.give_back(d);
    pages.give_back(c);
    ok &= expect(pages.empty_page() == 0u && pages.used_bytes() == 0u, "everything given back leaves the page empty");
    const Range whole = pages.take(1u << 20u);
    ok &= expect(whole.size == (1u << 20u), "and its free ranges merged into one");
    pages.add_page(1u, 1u << 20u);
    pages.give_back(whole);
    const Range e = pages.take(2048u);
    const Range f = pages.take(2048u);
    ok &= expect(e.page == f.page, "the fuller page takes the next range, so the other can empty");
    return ok;
}

bool a_mesh_is_built_compacted_and_released() {
    Run run;
    const fake::Log& log = fake::log();
    run.geometry.want(1u, mesh(1000u, 0x1000u));
    run.geometry.want(2u, mesh(2000u, 0x2000u));
    run.geometry.want(2u, mesh(2000u, 0x2000u));
    bool ok = expect(run.geometry.name(1u) == 0u && run.geometry.stats().waiting == 2u, "a wanted mesh waits, once");
    run.step();
    ok &= expect(log.builds == 2u && log.barriers >= 1u && log.asks == 2u, "both are built and their sizes asked in one frame");
    const std::uint64_t first = run.geometry.name(1u);
    ok &= expect(first != 0u && run.geometry.name(2u) != 0u, "and can be named in that frame");
    const std::uint64_t built_bytes = run.geometry.stats().structure_bytes;
    for (unsigned i = 1; i < kFramesInFlight; ++i) {
        run.step();
    }
    ok &= expect(log.compactions == 0u, "no size is read before the GPU has written it");
    run.step();
    ok &= expect(log.compactions == 2u && run.geometry.name(1u) != first, "then each is copied into a smaller range and named there");
    ok &= expect(log.structures == 4u, "the built forms stay while a frame in flight may name them");
    for (std::uint64_t i = 0; i < kFramesToRelease; ++i) {
        run.step();
    }
    ok &= expect(log.structures == 2u && run.geometry.stats().structure_bytes < built_bytes / 2u, "and go after it, leaving the compacted ones");
    ok &= expect(run.geometry.stats().compacted == 2u && run.geometry.stats().triangles == 3000u, "the counts say so");
    run.geometry.forget(1u);
    ok &= expect(run.geometry.name(1u) == 0u && log.structures == 2u, "a forgotten mesh is not named again, and its structure waits");
    for (std::uint64_t i = 0; i < kFramesToRelease; ++i) {
        run.step();
    }
    ok &= expect(log.structures == 1u && run.geometry.stats().structures == 1u, "until no frame can name it");
    ok &= expect(log.builds == 2u && log.faults == 0u, "nothing was built twice, and nothing a back end refuses was recorded");
    return ok;
}

// A mesh wanted again with other vertices or indices before its build (its curved form after its plain one) is built
// from the last: the items name that form's triangles, and a structure of the first would answer with another's.
bool a_queued_mesh_is_built_from_its_last_form() {
    Run run;
    const fake::Log& log = fake::log();
    run.geometry.want(1u, mesh(1000u, 0x1000u));
    run.geometry.want(1u, mesh(1010u, 0x40000u));
    bool ok = expect(run.geometry.stats().waiting == 1u, "a mesh wanted twice before its build waits once");
    run.step();
    ok &= expect(log.builds == 1u && run.geometry.stats().built_triangles == 1010u, "and is built once, from the form wanted last");
    run.geometry.want(1u, mesh(1010u, 0x40000u));
    ok &= expect(run.geometry.stats().waiting == 0u, "the same form again builds nothing");
    run.geometry.want(1u, mesh(1000u, 0x1000u));
    run.step();
    ok &= expect(log.builds == 2u && run.geometry.stats().built_triangles == 1000u, "another form after the build is built again");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

bool a_budget_spreads_builds() {
    Run run;
    const fake::Log& log = fake::log();
    for (std::uint64_t key = 1u; key <= 10u; ++key) {
        run.geometry.want(key, mesh(1000u, key * 0x10000u));
    }
    run.geometry.want(11u, mesh(50000u, 0x900000u));
    run.step(2500u);
    bool ok = expect(log.builds == 2u, "a frame builds what its budget holds");
    run.geometry.forget(3u);
    unsigned frames = 1u;
    while (run.geometry.stats().waiting != 0u && frames < 100u) {
        run.step(2500u);
        ++frames;
    }
    // 9 small ones left at two a frame, then the large one alone.
    ok &= expect(log.builds == 10u && frames == 6u, "the rest follow, oldest first, a forgotten one never built");
    ok &= expect(run.geometry.name(11u) != 0u, "a mesh larger than the budget is still built, alone");
    ok &= expect(run.geometry.stats().most_built_triangles == 50000u, "and the most a frame built is known");
    Run all;
    for (std::uint64_t key = 1u; key <= 10u; ++key) {
        all.geometry.want(key, mesh(1000u, key * 0x10000u));
    }
    all.step(0u);
    ok &= expect(fake::log().builds == 10u, "with no budget everything is built at once");
    ok &= expect(fake::log().faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

bool what_is_drawn_is_built_first_the_nearest_first() {
    Run run;
    for (std::uint64_t key = 1u; key <= 6u; ++key) {
        run.geometry.want(key, mesh(1000u, key * 0x10000u));
    }
    run.geometry.drawn_at(5u, 100.0f);
    run.geometry.drawn_at(3u, 900.0f);
    run.geometry.drawn_at(5u, 400.0f);  // drawn twice: its nearer place counts
    run.geometry.drawn_at(42u, 1.0f);   // not waiting: no effect
    run.step(1500u);  // one a frame
    bool ok = expect(run.geometry.name(5u) != 0u && run.geometry.name(1u) == 0u, "the nearest drawn mesh is built first");
    run.step(1500u);
    ok &= expect(run.geometry.name(3u) != 0u && run.geometry.name(1u) == 0u, "then the next drawn one");
    run.step(1500u);
    run.step(1500u);
    ok &= expect(run.geometry.name(1u) != 0u && run.geometry.name(2u) != 0u && run.geometry.name(4u) == 0u,
                 "then the rest, oldest first");
    ok &= expect(fake::log().faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

bool scratch_is_used_again_only_after_a_barrier() {
    Run run;
    // Builds whose scratch together is several pages of it.
    for (std::uint64_t key = 1u; key <= 12u; ++key) {
        run.geometry.want(key, mesh(100000u, key * 0x1000000u));
    }
    run.step();
    bool ok = expect(fake::log().builds == 12u && fake::log().barriers > 1u, "builds past the scratch page are parted by barriers");
    ok &= expect(fake::log().faults == 0u, "so no two share scratch");
    return ok;
}

bool a_moving_mesh_is_refitted_and_forgotten() {
    Run run;
    const fake::Log& log = fake::log();
    for (unsigned i = 0; i < Geometry::kRefitsToRebuild + 2u; ++i) {
        // Named after the frame began, as the scene's walk does.
        ++run.frame;
        run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 1u);
        TriangleInput moved = mesh(500u, i * 0x100u);
        moved.own_buffer = 0u;  // vertices a pass wrote, at byte 0 on the first frame
        moved.indices = 0x800000u;  // over the same indices (an update moves vertices only)
        run.geometry.move(7u, moved);
        run.geometry.refit();
    }
    bool ok = expect(log.builds == 2u && log.refits == Geometry::kRefitsToRebuild, "built, refitted each frame, and rebuilt after its refits");
    ok &= expect(log.structures == 1u && log.asks == 0u, "in one structure, never compacted");
    const std::uint64_t name = run.geometry.name(7u);
    run.geometry.move(7u, mesh(800u, 0x9000u));
    run.step();
    ok &= expect(log.builds == 3u && run.geometry.name(7u) != 0u && run.geometry.name(7u) != name, "other triangles are a new structure");
    for (std::uint64_t i = 0; i <= Geometry::kFramesToForget + kFramesToRelease; ++i) {
        run.step();
    }
    ok &= expect(run.geometry.name(7u) == 0u && log.structures == 0u, "one no frame names is forgotten and released");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

// Moving meshes named first in one frame (a zone's actors) are rebuilt in different frames after it.
bool moving_meshes_that_arrive_together_are_rebuilt_apart() {
    Run run;
    std::uint32_t most = 0u;
    for (unsigned i = 0; i < 2u * Geometry::kRefitsToRebuild; ++i) {
        ++run.frame;
        run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 0u);
        for (std::uint64_t key = 1u; key <= 4u; ++key) {
            TriangleInput moved = mesh(100u, key * 0x100000u + i * 0x100u);
            moved.own_buffer = 0u;
            moved.indices = key * 0x1000000u;
            run.geometry.move(key, moved);
        }
        run.geometry.refit();
        if (i != 0u && run.geometry.stats().rebuilds > most) {
            most = run.geometry.stats().rebuilds;
        }
    }
    bool ok = expect(most == 1u, "after their first builds, no two are rebuilt in one frame");
    ok &= expect(fake::log().builds == 4u + 8u && fake::log().faults == 0u, "each rebuilt every cycle, and nothing a back end refuses was recorded");
    return ok;
}

// Moving meshes met in one frame (a zone's actors) are first built within the frame's budget, the oldest named first
// and one a frame at least, after the standing meshes; one not built yet is not named.
bool moving_meshes_are_first_built_within_the_budget() {
    Run run;
    run.geometry.want(9u, mesh(1000u, 0x9000000u));  // a standing mesh that takes the whole budget
    bool ok = true;
    for (unsigned i = 0; i < 5u; ++i) {
        ++run.frame;
        run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 250u);
        for (std::uint64_t key = 1u; key <= 4u; ++key) {
            TriangleInput moved = mesh(100u, key * 0x100000u + i * 0x100u);
            moved.own_buffer = 0u;
            moved.indices = key * 0x1000000u;
            run.geometry.move(key, moved);
        }
        run.geometry.refit();
        if (i == 0u) {
            ok &= expect(run.geometry.name(9u) != 0u && run.geometry.name(1u) != 0u && run.geometry.name(2u) == 0u &&
                             run.geometry.stats().moving_waiting == 3u,
                         "a frame whose budget the standing meshes took still builds one moving mesh, the oldest");
        } else if (i == 1u) {
            ok &= expect(run.geometry.name(2u) != 0u && run.geometry.name(3u) != 0u && run.geometry.name(4u) == 0u &&
                             run.geometry.stats().moving_waiting == 1u && run.geometry.stats().refits == 1u,
                         "then as many as the budget holds, in the order they were named, the built one refitted");
        }
    }
    ok &= expect(run.geometry.name(4u) != 0u && run.geometry.stats().moving_waiting == 0u, "none waits past the ones before it");
    ok &= expect(fake::log().builds == 1u + 4u && fake::log().faults == 0u, "each built once, and nothing a back end refuses was recorded");
    return ok;
}

// A key that names a standing mesh, then a moving one, then a standing one again: each time the structure it had goes
// and it is in one list only (a standing key left among the moving was never taken out, and the frame's forgetting
// loop met it for ever).
bool a_key_that_changes_kind_is_in_one_list() {
    Run run;
    run.geometry.want(5u, mesh(100u));
    run.step();
    const std::uint64_t standing = run.geometry.name(5u);
    TriangleInput moved = mesh(100u, 0x5000u);
    moved.own_buffer = 0u;
    run.geometry.move(5u, moved);
    run.step();
    const std::uint64_t moving = run.geometry.name(5u);
    bool ok = expect(standing != 0u && moving != 0u && moving != standing, "a moving mesh gets a structure of its own");
    run.geometry.want(5u, mesh(100u));
    for (std::uint64_t i = 0; i <= Geometry::kFramesToForget + kFramesToRelease; ++i) {
        run.step();
    }
    ok &= expect(run.geometry.name(5u) != 0u && fake::log().structures == 1u && fake::log().builds == 3u,
                 "standing again, it is built again and not forgotten as a moving one");
    ok &= expect(fake::log().faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

// A device with no memory for a build's scratch: no structure is made for a build that cannot be recorded, so none is
// named before it is built.
bool no_structure_is_named_before_it_is_built() {
    Run run;
    fake::Log& log = fake::log();
    run.geometry.want(1u, mesh(1000u));
    log.refuse_scratch = true;
    run.step();
    bool ok = expect(run.geometry.name(1u) == 0u && log.builds == 0u && log.structures == 0u && run.geometry.stats().waiting == 1u,
                     "with no scratch nothing is made, and the mesh waits");
    log.refuse_scratch = false;
    run.step();
    ok &= expect(run.geometry.name(1u) != 0u && log.builds == 1u && log.structures == 1u, "it is built when there is");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

bool an_answer_waits_for_its_frame_slot() {
    Run run;
    run.geometry.want(1u, mesh(1000u));
    run.step();
    // Frames without the tracer, then one in the other frame slot: the answer is not this slot's to read.
    run.frame += kFramesInFlight;
    run.step();
    bool ok = expect(fake::log().compactions == 0u && fake::log().asks == 1u, "a size is read only in the frame slot it was asked in");
    for (unsigned i = 1; i < kFramesInFlight; ++i) {
        run.step();
    }
    ok &= expect(fake::log().compactions == 1u && fake::log().asks == 1u && fake::log().faults == 0u,
                 "and the structure is compacted when that slot comes round, never asked twice");
    return ok;
}

bool a_scene_is_built_over_its_instances() {
    Run run;
    const fake::Log& log = fake::log();
    Scene scene{run.backend};
    const float rows[3][4] = {{1.0f, 0.0f, 0.0f, 5.0f}, {0.0f, 1.0f, 0.0f, 6.0f}, {0.0f, 0.0f, 1.0f, 7.0f}};
    scene.begin();
    bool ok = expect(!scene.build(0x4000u, 1u) && scene.name() == 0u && log.scenes == 0u, "no instance, no scene");
    scene.add(rows, 7u, kMaskOpaque, 0x1234u);
    scene.also(0u, kMaskBlended);
    const Instance& instance = scene.instances()[0];
    ok &= expect(instance.id_mask == (7u | 3u << 24u) && instance.structure == 0x1234u && instance.transform[1][3] == 6.0f,
                 "an instance carries its place, its id and what it is to a ray");
    // Faces: a draw's front is clockwise on screen, a ray's is the side its triangle's normal points to.
    const float mirrored[3][4] = {{-1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    scene.add(rows, 8u, kMaskOpaque, 0x1234u, Faces::Front);
    scene.add(rows, 9u, kMaskOpaque, 0x1234u, Faces::Back);
    scene.add(mirrored, 10u, kMaskOpaque, 0x1234u, Faces::Front);
    scene.add(mirrored, 11u, kMaskOpaque, 0x1234u, Faces::Both);
    ok &= expect(scene.instances()[0].flags == (kInstanceNoCull | kInstanceFlip) << 24u,
                 "a draw of both faces is met from both sides, its front the draw's front");
    ok &= expect(scene.instances()[4].flags == kInstanceNoCull << 24u, "and mirrored, its front the other way");
    ok &= expect(scene.instances()[1].flags == kInstanceFlip << 24u && scene.instances()[2].flags == 0u,
                 "a draw of its front faces turns the ray's facing over, one of its back faces does not");
    ok &= expect(scene.instances()[3].flags == 0u, "and a mirrored instance's facing is the other way");
    ok &= expect(scene.build(0x4000u, 1u) && scene.name() != 0u && log.scenes == 1u && log.scene_instances == 5u,
                 "the instances are built into a scene");
    ok &= expect(scene.capacity() == Scene::kLeastCapacity, "with room for the scenes after it");
    const std::uint64_t first = scene.name();
    scene.begin();
    ok &= expect(scene.name() == 0u, "a new frame has no scene until it is built");
    for (std::uint32_t i = 0; i < 300u; ++i) {
        scene.add(rows, i, kMaskOpaque, 0x1234u);
    }
    ok &= expect(scene.build(0x4000u, 2u) && scene.capacity() == 512u && scene.name() != first && log.scene_instances == 300u,
                 "more instances than its room take a larger structure");
    ok &= expect(log.structures == 2u && log.pages == 4u, "the one it leaves stays while a frame in flight may read it");
    scene.begin();
    scene.add(rows, 1u, kMaskOpaque, 0x1234u);
    ok &= expect(scene.build(0x4000u, 2u + kFramesToRelease) && log.structures == 1u && log.pages == 2u && scene.capacity() == 512u,
                 "and goes after, the larger one kept");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
    scene.clear();
    ok &= expect(log.structures == 0u && log.pages == 0u && scene.name() == 0u, "cleared, it holds nothing");
    return ok;
}

// A skinned draw (posed into the world's space, placed from the view: rt_walk.cpp) shows the faces its material's cull
// mode leaves, as a placed draw does: a one-sided skinned leaf traced from both sides put both faces of fluffleaf's 80
// coplanar card pairs in every ray's way (101410, the leaf speckle). Planted fault: place_in_view ignoring its faces
// (Faces::Both, as before) fails the front and back cases.
bool a_skinned_draw_keeps_its_material_faces() {
    Run run;
    Scene scene{run.backend};
    scene.begin();
    bool ok = expect(faces_of_cull(1u, false) == Faces::Front && faces_of_cull(2u, false) == Faces::Back &&
                         faces_of_cull(0u, false) == Faces::Both && faces_of_cull(3u, false) == Faces::Both,
                     "a material's cull mode names the faces its draw shows (back culled: the front)");
    ok &= expect(faces_of_cull(1u, true) == Faces::Both && faces_of_cull(2u, true) == Faces::Both,
                 "a clear interface (water, glass) is met from both sides whatever it culls");
    scene.place_in_view(1u, kMaskOpaque, 0x1234u, faces_of_cull(1u, false));
    scene.place_in_view(2u, kMaskOpaque, 0x1234u, faces_of_cull(2u, false));
    scene.place_in_view(3u, kMaskOpaque, 0x1234u, faces_of_cull(0u, false));
    scene.place_in_view(4u, kMaskBlended, 0x1234u, faces_of_cull(1u, true), kKindCard);
    const std::span<const PlacedInstance> placed = scene.placed();
    ok &= expect(placed.size() == 4u, "every skinned draw is placed");
    ok &= expect(placed[0].from == kPlaceFromView && placed[0].faces == 1u,
                 "a skinned draw whose material culls its back faces is placed with its front alone, never both");
    ok &= expect(placed[1].faces == 2u, "one that culls its front is placed with its back alone");
    ok &= expect(placed[2].faces == 0u && placed[3].faces == 0u, "a two-sided one and a clear interface show both");
    // The pass (rt_instances.hlsl) takes kInstanceNoCull off a one-sided placement: it must stand until then.
    ok &= expect((placed[0].flags >> 24u & kInstanceNoCull) != 0u && (placed[3].flags >> 24u & kInstanceNotOpaque) != 0u,
                 "its flags are a placed draw's until the pass turns them by the view");
    return ok;
}

// While the tracer runs its structures hold every curved mesh refined (rt_geometry.cpp), and the raster may not stand
// on a different surface: detail_deepest_level stops the governor at level 4, where the refined triangles are still
// drawn, however long the GPU is over its budget (100329 / 100358 / 101205: the black diamonds and neon grass of a
// raster dropped to plain triangles under curved structures). The resolution answers for the rest (lowest() at level
// 4). Off, every level is reached as before. Planted fault: set_deepest ignored, or the traced limit set to the last
// level, fails the first expectation.
bool traced_detail_stops_at_level_four() {
    using galaxy::render::DetailGovernor;
    using galaxy::render::detail_deepest_level;
    using galaxy::render::kDetailLevelCount;
    const auto overloaded = [](DetailGovernor& detail, unsigned pictures) {
        unsigned deepest = 0u;
        for (unsigned i = 0; i < pictures; ++i) {
            const unsigned level = detail.update(30.0, 16.6, 16.6, true);  // twice the budget, every picture
            deepest = level > deepest ? level : deepest;
        }
        return deepest;
    };
    Backend backend;
    bool ok = expect(backend.start(nullptr) && rt_active(), "the tracer runs");
    DetailGovernor detail;
    detail.set_deepest(detail_deepest_level(rt_active()));
    ok &= expect(detail.deepest() == 4u, "while it runs the deepest level is 4");
    ok &= expect(overloaded(detail, 2000u) == 4u && detail.level() == 4u && detail.lowest(),
                 "far over budget the detail stops at level 4, and the resolution takes over there");
    detail.set_level(kDetailLevelCount - 1u);
    ok &= expect(detail.level() == 4u, "a test's level past it is held at it");
    backend.stop();
    ok &= expect(!rt_active(), "the tracer stopped");
    detail.set_deepest(detail_deepest_level(rt_active()));
    ok &= expect(overloaded(detail, 2000u) == kDetailLevelCount - 1u && detail.lowest(),
                 "without it every level is reached, the last drawing the console's lists");
    ok &= expect(backend.start(nullptr) && rt_active(), "the tracer starts again");
    detail.set_deepest(detail_deepest_level(rt_active()));
    ok &= expect(detail.level() == 4u, "and the level past the limit is left at once, without the settle wait");
    backend.stop();
    return ok;
}

// Past the ceiling the static structures no frame named for longest go; one named each frame stays, and a
// released mesh is built again when wanted again.
bool a_ceiling_releases_the_least_recently_named() {
    Run run;
    fake::Log& log = fake::log();
    log.memory_budget = fake::structure_bytes(1000u) * Geometry::kBudgetShare;  // a ceiling of one mesh's structure
    for (std::uint64_t key = 1u; key <= 5u; ++key) {
        run.geometry.want(key, mesh(1000u, key * 0x10000u));
    }
    for (unsigned i = 0; i < 12u; ++i) {
        run.step();
        (void)run.geometry.name(5u);
    }
    bool ok = expect(run.geometry.stats().released >= 3u && run.geometry.name(1u) == 0u && run.geometry.name(5u) != 0u,
                     "past the ceiling the least recently named go, the one named each frame stays");
    const std::uint32_t builds = log.builds;
    run.geometry.want(1u, mesh(1000u, 0x10000u));
    run.step();
    ok &= expect(log.builds == builds + 1u && run.geometry.name(1u) != 0u, "a released mesh is built again when wanted");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

// 5.3 G-4: the ceiling is a share of the device's budget, never above kStructureCeiling, which it is while no budget is
// known; a budget that moves is followed in the next frame; and the structures the scene names stay past it.
bool the_ceiling_is_a_share_of_the_budget() {
    Run run;
    fake::Log& log = fake::log();
    constexpr std::uint64_t kMB = 1ull << 20u;
    run.step();
    bool ok = expect(run.geometry.stats().ceiling == Geometry::kStructureCeiling, "no budget known: the fixed ceiling");
    log.memory_budget = 4096u * kMB;
    run.step();
    ok &= expect(run.geometry.stats().ceiling == 4096u * kMB / Geometry::kBudgetShare, "a 4 GB budget: its share");
    log.memory_budget = 32768u * kMB;
    run.step();
    ok &= expect(run.geometry.stats().ceiling == Geometry::kStructureCeiling, "a large budget: no more than the fixed ceiling");
    // A ceiling of one mesh's structure: four meshes named every frame all stay built.
    log.memory_budget = fake::structure_bytes(1000u) * Geometry::kBudgetShare;
    for (std::uint64_t key = 1u; key <= 4u; ++key) {
        run.geometry.want(key, mesh(1000u, key * 0x10000u));
    }
    for (unsigned i = 0; i < 12u; ++i) {
        run.step();
        for (std::uint64_t key = 1u; key <= 4u; ++key) {
            (void)run.geometry.name(key);
        }
    }
    ok &= expect(run.geometry.stats().ceiling == fake::structure_bytes(1000u) && run.geometry.stats().released == 0u &&
                     run.geometry.stats().structures == 4u,
                 "past the ceiling, what the scene names stays");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

// A cooked micromap (the model's RTOM section, omm_bake.rs) read for one mesh is a micromap input give_micromap takes
// as it is; a record that does not hold together is refused before any buffer is made of it.
// A section as omm_bake.rs rtom_section writes it for one mesh: its record padded to 256, then its plain triangles'
// micromap (`plain` of them) and its refined triangles' (`refined`, 0: none), each laid out as micromap_bytes lays one.
std::vector<std::uint8_t> cooked_section(std::uint32_t plain, std::uint32_t refined) {
    std::vector<std::uint8_t> out(256u, 0u);
    const auto put = [&out](std::size_t where, std::uint32_t v) {
        for (unsigned k = 0; k < 4u; ++k) {
            out[where + k] = static_cast<std::uint8_t>(v >> (8u * k));
        }
    };
    const auto place = [&](std::uint32_t triangles, std::size_t record) {
        if (triangles == 0u) {
            return;
        }
        const std::uint32_t triangles_at = (triangles * 64u + 255u) / 256u * 256u;
        const std::uint32_t indices_at = (triangles_at + triangles * 8u + 255u) / 256u * 256u;
        const auto at = static_cast<std::uint32_t>((out.size() + 255u) / 256u * 256u);
        out.resize(std::size_t{at} + indices_at + triangles * 4u, 0u);
        for (std::uint32_t t = 0; t < triangles; ++t) {
            out[at + t * 64u] = static_cast<std::uint8_t>(t * 7u + record);  // states told apart by form
            put(at + triangles_at + t * 8u, t * 64u);
            put(at + triangles_at + t * 8u + 4u, NEBULA_MODEL_RTOM_LEVEL | NEBULA_MODEL_RTOM_FORMAT << 16u);
            put(at + indices_at + t * 4u, t);
        }
        put(record, at);
        put(record + 4u, indices_at + triangles * 4u);
        put(record + 8u, triangles_at);
        put(record + 12u, indices_at);
    };
    place(plain, 0u);
    place(refined, 16u);
    return out;
}

CookedMicromapSource cooked_source(std::uint32_t plain, std::uint32_t refined, std::vector<std::uint64_t> maps) {
    CookedMicromapSource source;
    source.section = std::make_shared<const std::vector<std::uint8_t>>(cooked_section(plain, refined));
    source.maps = std::make_shared<const std::vector<std::uint64_t>>(std::move(maps));
    source.mesh = 0u;
    source.mesh_count = 1u;
    return source;
}

// A frame of the micromap uploads after the geometry's: within the frame's commands, as RtWalk::frame records them.
void upload_step(Run& run, MicromapUploads& uploads) {
    run.step();
    run.backend.begin(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), nullptr);
    uploads.frame();
    run.backend.end();
}

// The cook's micromap of a mesh chosen by its structure's triangle count: the record of that count (the form's asked
// first), refused for any other count, for a device without micromaps, and whenever a texture pack replaces any of the
// model's maps.
bool a_cooked_micromap_is_chosen_by_its_triangles() {
    const std::uint64_t kBase = 0xA1u, kCutout = 0xB2u;
    const CookedMicromapSource source = cooked_source(100u, 400u, {kBase, kCutout});
    const auto none = [](std::uint64_t) { return false; };
    const CookedMicromapChoice plain = choose_cooked_micromap(&source, false, 100u, true, none);
    bool ok = expect(plain.plan == CookedMicromapPlan::Give && plain.input.triangles == 100u && plain.input.level == 4u &&
                         plain.input.triangles_at == 6400u && plain.input.indices_at == 7424u &&
                         plain.bytes.size() == 7424u + 400u && plain.bytes.data() == source.section->data() + 256u,
                     "the plain form's micromap: its bytes and offsets as the cook laid them");
    const CookedMicromapChoice refined = choose_cooked_micromap(&source, true, 400u, true, none);
    ok &= expect(refined.plan == CookedMicromapPlan::Give && refined.input.triangles == 400u && refined.bytes.data() > plain.bytes.data() &&
                     refined.bytes[64u] == static_cast<std::uint8_t>(7u + 16u) && refined.tag != plain.tag,
                 "the refined form's, after it, of another tag");
    const CookedMicromapChoice by_count = choose_cooked_micromap(&source, true, 100u, true, none);
    ok &= expect(by_count.plan == CookedMicromapPlan::Give && by_count.bytes.data() == plain.bytes.data() && by_count.tag == plain.tag,
                 "a curved form of the plain form's count takes the record of that count");
    ok &= expect(choose_cooked_micromap(&source, false, 101u, true, none).plan == CookedMicromapPlan::Bad &&
                     choose_cooked_micromap(&source, true, 399u, true, none).plan == CookedMicromapPlan::Bad,
                 "a structure of another triangle count takes none (said)");
    ok &= expect(choose_cooked_micromap(&source, false, 100u, false, none).plan == CookedMicromapPlan::NoDevice,
                 "a device without micromaps takes none");
    ok &= expect(choose_cooked_micromap(nullptr, false, 100u, true, none).plan == CookedMicromapPlan::None &&
                     choose_cooked_micromap(&source, false, 0u, true, none).plan == CookedMicromapPlan::None,
                 "a mesh without a section, or without triangles, has none");
    const CookedMicromapSource plain_only = cooked_source(100u, 0u, {kBase});
    ok &= expect(choose_cooked_micromap(&plain_only, true, 400u, true, none).plan == CookedMicromapPlan::None,
                 "a curved form the cook gave none has none");
    // A pack replacing the cutout map (or any map of the model: a texture-pattern clip may show any on the mesh).
    const auto cutout_replaced = [kCutout](std::uint64_t name) { return name == kCutout; };
    const auto other_replaced = [](std::uint64_t name) { return name == 0xC3u; };
    ok &= expect(choose_cooked_micromap(&source, false, 100u, true, cutout_replaced).plan == CookedMicromapPlan::MapReplaced &&
                     choose_cooked_micromap(&source, true, 400u, true, cutout_replaced).plan == CookedMicromapPlan::MapReplaced,
                 "a pack that replaces the model's cutout map: no cooked micromap, either form");
    ok &= expect(choose_cooked_micromap(&source, false, 100u, true, other_replaced).plan == CookedMicromapPlan::Give,
                 "a pack that replaces another model's map leaves it");
    const CookedMicromapSource other_maps = cooked_source(100u, 400u, {kBase, 0xD4u});
    ok &= expect(choose_cooked_micromap(&other_maps, false, 100u, true, none).tag != plain.tag, "the tag follows the maps it was made from");
    return ok;
}

// The chosen micromap uploaded into a buffer of the tracer's and given once the mesh's structure is built; never one a
// pack refused, nor one of another form; every one taken back when packs turn on.
bool cooked_micromaps_reach_the_structures() {
    const fake::Log& log = fake::log();
    const CookedMicromapSource source = cooked_source(100u, 400u, {0xA1u, 0xB2u});
    const auto none = [](std::uint64_t) { return false; };
    const auto pack = [](std::uint64_t name) { return name == 0xB2u; };
    Run run;
    MicromapUploads uploads(run.backend, run.geometry);
    // Queued before its mesh is built: it waits.
    run.geometry.want(1u, mesh(100u));
    const CookedMicromapChoice plain = choose_cooked_micromap(&source, false, 100u, run.backend.micromaps(), none);
    uploads.queue(1u, plain);
    bool ok = expect(uploads.decided(1u) && uploads.queued(1u), "a chosen micromap is queued");
    run.backend.begin(nullptr, 0u, nullptr);
    uploads.frame();
    run.backend.end();
    ok &= expect(log.filled_buffers == 0u && uploads.queued(1u), "and waits while its mesh is not built");
    upload_step(run, uploads);
    ok &= expect(log.filled_buffers == 1u && log.filled_bytes == plain.bytes.size() &&
                     log.last_filled == std::vector<std::uint8_t>(plain.bytes.begin(), plain.bytes.end()) && !uploads.queued(1u) &&
                     uploads.stats().given == 1u,
                 "once built, its bytes are copied into a buffer of the tracer's and given");
    upload_step(run, uploads);
    ok &= expect(log.micromap_builds == 1u && run.geometry.micromap_tag(1u) == plain.tag, "the micromap is built under the structure");
    // A pack replacing its cutout map: decided as none, nothing uploaded, the structure stays without.
    run.geometry.want(2u, mesh(100u, 0x9000000u));
    uploads.queue(2u, choose_cooked_micromap(&source, false, 100u, run.backend.micromaps(), pack));
    upload_step(run, uploads);
    upload_step(run, uploads);
    ok &= expect(uploads.decided(2u) && !uploads.queued(2u) && log.filled_buffers == 1u && run.geometry.micromap_tag(2u) == 0u &&
                     uploads.stats().declined == 1u,
                 "a pack that replaces the cutout map: give_micromap is never reached");
    // Its structure wanted in another form since it was chosen: dropped, no buffer made.
    run.geometry.want(3u, mesh(100u, 0xA000000u));
    upload_step(run, uploads);
    uploads.queue(3u, plain);
    run.geometry.want(3u, mesh(400u, 0xA000000u));
    upload_step(run, uploads);
    upload_step(run, uploads);
    ok &= expect(log.filled_buffers == 1u && run.geometry.micromap_tag(3u) == 0u && uploads.stats().refused == 1u,
                 "a micromap of another form's triangles is dropped before a buffer is made");
    // Packs turn on: the given micromap is taken back and its structure built again without it.
    const std::uint64_t before = run.geometry.name(1u);
    ok &= expect(uploads.drop_all() == 1u && !uploads.decided(1u) && !uploads.decided(2u), "every micromap and decision goes");
    upload_step(run, uploads);
    ok &= expect(run.geometry.micromap_tag(1u) == 0u && run.geometry.name(1u) != 0u && run.geometry.name(1u) != before,
                 "the structure is built again, without it");
    for (std::uint64_t i = 0; i < kFramesToRelease + kFramesInFlight + 2u; ++i) {
        upload_step(run, uploads);
    }
    ok &= expect(log.micromaps == 0u && log.faults == 0u && run.geometry.takes_micromap(1u), "the micromap is freed; it can take one again");
    // A device budget: at most one past the frame's bytes, the rest in the next frames.
    run.geometry.want(4u, mesh(100u, 0xB000000u));
    run.geometry.want(5u, mesh(100u, 0xC000000u));
    upload_step(run, uploads);
    const std::uint32_t filled = log.filled_buffers;
    uploads.queue(4u, plain);
    uploads.queue(5u, plain);
    run.backend.begin(nullptr, 0u, nullptr);
    uploads.frame(1u);
    run.backend.end();
    ok &= expect(log.filled_buffers == filled + 1u && uploads.stats().waiting == 1u, "a frame's byte budget uploads one, at least");
    upload_step(run, uploads);
    ok &= expect(log.filled_buffers == filled + 2u && uploads.stats().waiting == 0u, "the next the other");
    uploads.clear();
    return ok;
}

// 5.3 G-2: a cutout mesh's micromap and the structure built again over it.
bool a_mesh_takes_a_micromap() {
    Run run;
    const fake::Log& log = fake::log();
    run.geometry.want(1u, mesh(100u));
    MicromapInput omm;
    omm.buffer = 3u;
    omm.triangles = 100u;
    omm.triangles_at = 6400u;
    omm.indices_at = 7424u;
    bool ok = expect(!run.geometry.give_micromap(1u, omm, 77u), "a mesh not built yet takes none");
    run.step();
    const std::uint64_t first = run.geometry.name(1u);
    ok &= expect(run.geometry.micromap_tag(1u) == 0u && run.geometry.give_micromap(1u, omm, 77u), "a built mesh takes a micromap's input");
    ok &= expect(!run.geometry.give_micromap(1u, omm, 77u) && !run.geometry.takes_micromap(1u), "once");
    ok &= expect(run.geometry.name(1u) == first && run.geometry.micromap_tag(1u) == 0u, "its structure stays named until the new one is built");
    run.step();
    ok &= expect(log.micromap_builds == 1u && log.micromaps == 1u && run.geometry.micromap_tag(1u) == 77u, "the micromap is built");
    ok &= expect(run.geometry.name(1u) != 0u && run.geometry.name(1u) != first && log.builds == 2u, "and the structure over it named in that frame");
    for (std::uint64_t i = 0; i < kFramesToRelease + kFramesInFlight + 2u; ++i) {
        run.step();
    }
    ok &= expect(log.micromaps == 1u && run.geometry.micromap_tag(1u) == 77u && run.geometry.stats().compacted == 1u,
                 "the structure is compacted and the micromap stays under it");
    ok &= expect(log.structures == 1u && run.geometry.stats().micromaps == 1u, "the old forms are gone");
    run.geometry.forget(1u);
    for (std::uint64_t i = 0; i < kFramesToRelease + 1u; ++i) {
        run.step();
    }
    ok &= expect(log.micromaps == 0u && log.structures == 0u && run.geometry.stats().micromaps == 0u, "a forgotten mesh's micromap goes with it");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

}  // namespace

int main() {
    // A back end starts only for a device that can trace, with the setting on (rt_active.h): the stand-in's start asks too.
    const fake::ScopedRtOn on;
    bool ok = ranges_fit_and_merge();
    ok &= a_ceiling_releases_the_least_recently_named();
    ok &= the_ceiling_is_a_share_of_the_budget();
    ok &= a_mesh_is_built_compacted_and_released();
    ok &= a_queued_mesh_is_built_from_its_last_form();
    ok &= a_budget_spreads_builds();
    ok &= what_is_drawn_is_built_first_the_nearest_first();
    ok &= scratch_is_used_again_only_after_a_barrier();
    ok &= a_moving_mesh_is_refitted_and_forgotten();
    ok &= moving_meshes_that_arrive_together_are_rebuilt_apart();
    ok &= moving_meshes_are_first_built_within_the_budget();
    ok &= a_key_that_changes_kind_is_in_one_list();
    ok &= no_structure_is_named_before_it_is_built();
    ok &= an_answer_waits_for_its_frame_slot();
    ok &= a_scene_is_built_over_its_instances();
    ok &= a_mesh_takes_a_micromap();
    ok &= a_cooked_micromap_is_chosen_by_its_triangles();
    ok &= cooked_micromaps_reach_the_structures();
    ok &= a_skinned_draw_keeps_its_material_faces();
    ok &= traced_detail_stops_at_level_four();
    if (ok) {
        std::cout << "rt geometry tests passed\n";
    }
    return ok ? 0 : 1;
}
