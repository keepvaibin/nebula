// SPDX-FileCopyrightText: 2026 keepvaibin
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
#include "galaxy/render/rt/height_displace.h"
#include "galaxy/render/rt/rt_offset.h"
#include "galaxy/render/rt/vis_buffer.h"
#include "render/core/rt_walk.h"
#include "render/rt/rt_backend_fake.h"
#include "render/rt/rt_geometry.h"
#include "render/rt/rt_pose_pass.h"
#include "render/rt/rt_scene.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <iostream>

namespace {

using namespace galaxy::render::rt;
using galaxy::render::Affine34;
using galaxy::render::affine_inverse;
using galaxy::render::affine_multiply;
using galaxy::render::detail_fade;
using galaxy::render::detail_share;
using galaxy::render::eased_detail_share;
using galaxy::render::kDetailFarPixels;
using galaxy::render::kDetailLevelCount;
using galaxy::render::kDetailRefinePixels;
using galaxy::render::kFadeSteps;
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

// Hundreds of small meshes fit one frame's triangles and held the processor 73 to 95 ms (F-025): a frame's time ends its builds too,
// after one at least.
bool a_frames_time_spreads_builds() {
    Run run;
    const fake::Log& log = fake::log();
    for (std::uint64_t key = 1u; key <= 200u; ++key) {
        run.geometry.want(key, mesh(10u, key * 0x10000u));
    }
    const auto over = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    ++run.frame;
    run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 32000u, &over);
    bool ok = expect(log.builds == 1u && run.geometry.stats().waiting == 199u, "a frame with no time left builds one");
    const auto later = std::chrono::steady_clock::now() + std::chrono::hours(1);
    ++run.frame;
    run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 32000u, &later);
    ok &= expect(log.builds == 200u && run.geometry.stats().waiting == 0u, "one with time builds what its triangles allow");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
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

// 2.4 / 11.7: the rebuilds of moving meshes that arrive in one frame are spread by key over the cycle (60 meshes: two a
// frame, none held back), and a frame rebuilds at most kMostRebuildsPerFrame however many fall due in it (120 told to
// rebuild at once: three a frame, the rest refitted until their turn).
bool moving_rebuilds_are_staggered_and_capped() {
    Run run;
    const auto name_all = [&](std::uint64_t keys, unsigned i, bool rebuild) {
        for (std::uint64_t key = 1u; key <= keys; ++key) {
            TriangleInput moved = mesh(10u, key * 0x100000u + i * 0x100u);
            moved.own_buffer = 0u;
            moved.indices = key * 0x1000000u;
            run.geometry.move(key, moved, rebuild);
        }
    };
    std::uint32_t most = 0u, held = 0u, total = 0u;
    for (unsigned i = 0; i < 3u * Geometry::kRefitsToRebuild; ++i) {
        ++run.frame;
        run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 0u);
        name_all(60u, i, false);
        run.geometry.refit();
        if (i != 0u) {
            most = std::max(most, run.geometry.stats().rebuilds);
            held += run.geometry.stats().rebuilds_held;
            total += run.geometry.stats().rebuilds;
        }
    }
    bool ok = expect(most == 2u && held == 0u, "60 meshes that arrived together: at most two rebuilt a frame, none held back");
    ok &= expect(total >= 2u * 60u, "each rebuilt every cycle");
    for (std::uint64_t key = 1u; key <= 60u; ++key) {
        run.geometry.forget(key);
    }
    // 120 told to rebuild in one frame.
    ++run.frame;
    run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 0u);
    name_all(120u, 0u, false);
    run.geometry.refit();  // their first builds
    ++run.frame;
    run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 0u);
    name_all(120u, 1u, true);
    run.geometry.refit();
    ok &= expect(run.geometry.stats().rebuilds == Geometry::kMostRebuildsPerFrame &&
                     run.geometry.stats().rebuilds_held == 120u - Geometry::kMostRebuildsPerFrame &&
                     run.geometry.stats().refits == 120u - Geometry::kMostRebuildsPerFrame,
                 "120 due at once: three rebuilt, the rest refitted and held");
    std::uint32_t frames = 1u, rebuilt = run.geometry.stats().rebuilds;
    std::uint32_t worst = rebuilt;
    while (rebuilt < 120u && frames < 100u) {
        ++run.frame;
        ++frames;
        run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 0u);
        name_all(120u, frames, false);
        run.geometry.refit();
        rebuilt += run.geometry.stats().rebuilds;
        worst = std::max(worst, run.geometry.stats().rebuilds);
    }
    ok &= expect(rebuilt >= 120u && worst <= Geometry::kMostRebuildsPerFrame && frames == 40u,
                 "and the rest three a frame until each was rebuilt (40 frames)");
    ok &= expect(fake::log().faults == 0u, "nothing a back end refuses was recorded");
    return ok;
}

// A moving mesh whose pose did not change is held: named, kept past kFramesToForget, neither refitted nor rebuilt.
bool a_held_moving_mesh_stays_without_refits() {
    Run run;
    const fake::Log& log = fake::log();
    TriangleInput moved = mesh(50u, 0x100u);
    moved.own_buffer = 0u;
    ++run.frame;
    run.geometry.frame(nullptr, 0u, run.frame, 0u);
    run.geometry.move(9u, moved);
    run.geometry.refit();
    const std::uint64_t name = run.geometry.name(9u);
    const std::uint32_t builds = log.builds, refits = log.refits;
    for (std::uint64_t i = 0; i < 3u * Geometry::kFramesToForget; ++i) {
        ++run.frame;
        run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 0u);
        run.geometry.hold(9u);
        run.geometry.refit();
    }
    bool ok = expect(name != 0u && run.geometry.name(9u) == name, "held, it stays named past the frames that forget a moving mesh");
    ok &= expect(log.builds == builds && log.refits == refits && run.geometry.stats().held == 1u, "and is neither refitted nor rebuilt");
    run.geometry.hold(12345u);  // not a key it knows
    ok &= expect(run.geometry.name(12345u) == 0u, "a key it does not know stays unknown");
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

// A skinned body (kSkinKeyBit) is built in the frame that first draws it, whatever the budget holds: waiting, Mario stood
// in no mirror and cast no shadow for his first pictures in a zone.
bool skinned_bodies_never_wait_for_the_budget() {
    Run run;
    run.geometry.want(9u, mesh(1000u, 0x9000000u));
    ++run.frame;
    run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 250u);
    for (std::uint64_t key = 1u; key <= 8u; ++key) {
        TriangleInput moved = mesh(100u, key * 0x100000u);
        moved.own_buffer = 0u;
        moved.indices = key * 0x1000000u;
        run.geometry.move(key > 4u ? kSkinKeyBit | key : key, moved);
    }
    run.geometry.refit();
    bool ok = true;
    for (std::uint64_t key = 5u; key <= 8u; ++key) {
        ok &= expect(run.geometry.name(kSkinKeyBit | key) != 0u, "a skinned body is built in its first frame");
    }
    return ok & expect(run.geometry.stats().moving_waiting != 0u && fake::log().faults == 0u, "the others still wait their turn");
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
    bool ok = expect(run.geometry.name(1u) == 0u && log.builds == 0u && log.structures == 0u && run.geometry.stats().refused_waiting == 1u,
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

// While the tracer runs the raster draws all of the far scenery whole (detail_deepest_level 0): a level thins it by a stipple, which
// stood in the traced picture for as long as the GPU was over its budget. The resolution answers for the budget at once
// (lowest() from the first picture). Off, every level is reached as before. Planted fault: set_deepest ignored, or
// the traced limit back at level 4, fails the first expectation.
bool traced_scenery_is_never_thinned() {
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
    ok &= expect(detail.lowest(), "the resolution answers from the first picture");
    ok &= expect(overloaded(detail, 2000u) == 0u && detail.lowest(), "far over budget it is still drawn whole");
    bool whole = true;
    for (float span = 0.25f; span < 200.0f; span *= 1.1f) {
        whole &= detail_fade(eased_detail_share(kDetailFarPixels, span, static_cast<float>(detail.deepest()))) == kFadeSteps;
    }
    ok &= expect(whole, "no far object of any size is left out or stippled at the deepest level it has");
    detail.set_level(kDetailLevelCount - 1u);
    ok &= expect(detail.level() == 0u, "a test's level past it is held at it");
    backend.stop();
    ok &= expect(!rt_active(), "the tracer stopped");
    detail.set_deepest(detail_deepest_level(rt_active()));
    ok &= expect(overloaded(detail, 2000u) == kDetailLevelCount - 1u && detail.lowest(),
                 "without it every level is reached, the last drawing the console's lists");
    ok &= expect(backend.start(nullptr) && rt_active(), "the tracer starts again");
    detail.set_deepest(detail_deepest_level(rt_active()));
    ok &= expect(detail.level() == 0u, "and the level past the limit is left at once, without the settle wait");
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

// A structure released past the ceiling is asked for by nobody but the draw that meets it gone (a mesh is wanted once, when it
// arrives): the draw has it built again, in the next frame. Freezeflame on a Mac: 311 of 604 things in no reflection, shadow or
// bounced light for the rest of the stage.
bool a_draw_brings_a_released_structure_back() {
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
    bool ok = expect(run.geometry.stats().released >= 3u && run.geometry.name(1u) == 0u && run.geometry.stats().waiting == 0u,
                     "a mesh nothing drew was released, and waits for nothing");
    const std::uint32_t builds = log.builds;
    run.step();
    ok &= expect(log.builds == builds, "undrawn, it stays gone");
    run.geometry.drawn_at(1u, 0.0f);
    run.geometry.drawn_at(1u, 0.0f);  // two draws of it in one frame
    run.step();
    ok &= expect(log.builds == builds + 1u && run.geometry.name(1u) != 0u && run.geometry.stats().wanted_again == 1u,
                 "drawn, it is built again in the next frame, once");
    run.geometry.forget(2u);
    run.geometry.drawn_at(2u, 0.0f);
    run.step();
    ok &= expect(run.geometry.name(2u) == 0u && log.builds == builds + 1u, "a mesh that is gone is not brought back by a late draw");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

// The ceiling counts what can go: a stage's moving meshes (its water's rings), however large, send no standing mesh away.
bool moving_meshes_send_no_standing_one_away() {
    Run run;
    fake::Log& log = fake::log();
    log.memory_budget = fake::structure_bytes(1000u) * 3u * Geometry::kBudgetShare;  // a ceiling of three meshes' structures
    run.geometry.want(1u, mesh(1000u, 0x10000u));
    run.geometry.want(2u, mesh(1000u, 0x20000u));
    for (unsigned i = 0; i < 12u; ++i) {
        for (std::uint64_t key = 101u; key <= 104u; ++key) {
            run.geometry.move_refitted(key, mesh(4000u, key * 0x10000u));
        }
        run.step();
    }
    bool ok = expect(run.geometry.stats().structure_bytes > 4u * run.geometry.stats().ceiling, "the moving meshes alone are past the ceiling");
    ok &= expect(run.geometry.stats().released == 0u && run.geometry.name(1u) != 0u && run.geometry.name(2u) != 0u,
                 "and the standing ones, under it, stay though nothing named them");
    ok &= expect(log.faults == 0u, "and nothing a back end refuses was recorded");
    return ok;
}

// A build the device refuses holds up no other: those behind it are built in the same frame, it is tried again after 1, 2, 4
// frames and so on, and it is built once the device gives it.
bool a_refused_build_holds_up_no_other() {
    Run run;
    fake::Log& log = fake::log();
    log.refuse_triangles = 3000u;
    run.geometry.want(1u, mesh(3000u, 0x10000u));
    run.geometry.want(2u, mesh(1000u, 0x20000u));
    run.geometry.want(3u, mesh(1000u, 0x30000u));
    run.step();
    bool ok = expect(run.geometry.name(1u) == 0u && run.geometry.name(2u) != 0u && run.geometry.name(3u) != 0u,
                     "the meshes behind a refused one are built in the same frame");
    ok &= expect(run.geometry.stats().waiting == 0u && run.geometry.stats().refused_waiting == 1u, "it alone still waits, told apart");
    for (unsigned i = 1u; i < 32u; ++i) {
        run.step();
    }
    ok &= expect(log.refused_structures == 6u && run.geometry.stats().refused == 6u, "in 32 frames it is tried six times: in the 1st, 2nd, 4th, 8th, 16th, 32nd");
    log.refuse_triangles = 0u;
    for (unsigned i = 0; i < 32u; ++i) {
        run.step();
    }
    ok &= expect(run.geometry.name(1u) != 0u && run.geometry.stats().refused_waiting == 0u && run.geometry.stats().waiting == 0u && log.structures == 3u,
                 "and it is built once the device gives it");
    // A device that gives no page at all: a few are met in a frame, not every waiting mesh.
    log.refuse_pages = true;
    const std::uint32_t before = log.refused_structures;
    for (std::uint64_t key = 10u; key < 30u; ++key) {
        run.geometry.want(key, mesh(200000u, key * 0x10000u));
    }
    run.step();
    ok &= expect(log.refused_structures == before + Geometry::kMostRefusals, "a full device is asked a few times a frame");
    log.refuse_pages = false;
    for (unsigned i = 0; i < 8u; ++i) {
        run.step();
    }
    ok &= expect(run.geometry.stats().structures == 23u && run.geometry.stats().refused_waiting == 0u, "and all are built when it has room again");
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
// 2.4: the pose pass's palette and draw table as rt_pose.hlsl takes them. A rigid vertex (stored in its joint's own space)
// lands where its joint's matrix puts it, as the raster's row (camera by joint) does; an envelope's (stored in bind space)
// where the weighted joints' world_from_bind put it; its normal turned by the same matrix's inverse transpose.
bool the_pose_palette_places_vertices_as_the_joints_do() {
    // Two joints: a turn of 90 degrees about z and a move of (10, 0, 0); a stretch of 2 in x and a move of (0, 5, 0).
    const float joint0[12] = {0, -1, 0, 10, 1, 0, 0, 0, 0, 0, 1, 0};
    const float joint1[12] = {2, 0, 0, 0, 0, 1, 0, 5, 0, 0, 1, 0};
    // Their inverse binds: joint 0 bound at (1, 2, 3), joint 1 at the origin.
    const float bind0[12] = {1, 0, 0, -1, 0, 1, 0, -2, 0, 0, 1, -3};
    const float bind1[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::vector<float> joints(joint0, joint0 + 12), inverse(bind0, bind0 + 12);
    joints.insert(joints.end(), joint1, joint1 + 12);
    inverse.insert(inverse.end(), bind1, bind1 + 12);
    const Affine34 tracer = {1, 0, 0, 100, 0, 1, 0, 0, 0, 0, 1, 0};  // the tracer's world 100 along x from the eye's
    std::vector<float> palette, binds;
    bool ok = expect(pose_palette(joints, inverse, tracer, palette) && palette.size() == 24u, "a palette entry a joint");
    const NebulaModelDrawMatrix draws[2] = {{0u, 0u}, {1u, 0u}};  // joint 0's draw matrix, an envelope's
    ok &= expect(pose_bind_table(draws, inverse, binds) && binds.size() == 24u, "a draw-table entry a draw matrix");
    const auto close_to = [](const float a[3], float x, float y, float z) {
        return std::abs(a[0] - x) < 1e-4f && std::abs(a[1] - y) < 1e-4f && std::abs(a[2] - z) < 1e-4f;
    };
    // Rigid: (1, 0, 0) in joint 0's space; the joint turns it to (0, 1, 0) and moves it to (10, 1, 0); the tracer's +100.
    std::uint8_t rigid[16]{};
    rigid[8] = rigid[9] = 0xFF;  // joint 0 at 65535
    const float p[3] = {1, 0, 0}, n[3] = {1, 0, 0};
    float placed[3], normal[3];
    ok &= expect(pose_vertex(p, n, 0u, rigid, palette, binds, placed, normal) && close_to(placed, 110.0f, 1.0f, 0.0f) && close_to(normal, 0.0f, 1.0f, 0.0f),
                 "a rigid vertex lands where its joint's matrix puts it, its normal turned with it");
    // An envelope's vertex in bind space at (2, 0, 0), half joint 0 and half joint 1.
    std::uint8_t half[16]{};
    half[2] = 1u;  // joint 1 in the second place
    const std::uint16_t w[2] = {32768u, 32767u};
    std::memcpy(half + 8, w, 4u);
    const float q[3] = {2, 0, 0}, up[3] = {0, 0, 1};
    // joint 0: world_from_bind (2,0,0) = J0 * (1,-2,-3) = (12, 1, -3); joint 1: (4, 5, 0). Blended by 32768/65535 and 32767/65535.
    const float a = 32768.0f / 65535.0f, b = 32767.0f / 65535.0f;
    ok &= expect(pose_vertex(q, up, 1u, half, palette, binds, placed, normal) &&
                     close_to(placed, 100.0f + 12.0f * a + 4.0f * b, 1.0f * a + 5.0f * b, -3.0f * a) && close_to(normal, 0.0f, 0.0f, 1.0f),
                 "an envelope's vertex: the weighted joints' world_from_bind");
    // What the shader places at the origin: a joint or draw matrix past its table, a value that is not a number.
    std::uint8_t past[16]{};
    past[0] = 7u;
    past[8] = past[9] = 0xFF;
    ok &= expect(!pose_vertex(p, n, 0u, past, palette, binds, placed, normal) && close_to(placed, 0.0f, 0.0f, 0.0f), "a joint past the palette");
    ok &= expect(!pose_vertex(p, n, 2u, rigid, palette, binds, placed, normal), "a draw matrix past the table");
    const float nan[3] = {std::numeric_limits<float>::quiet_NaN(), 0, 0};
    ok &= expect(!pose_vertex(nan, n, 0u, rigid, palette, binds, placed, normal), "a position that is not a number");
    // A1.2: two rigid joints half a turn apart about x (a forearm's twist), the vertex at (0, 1, 0) half on each. The
    // linear blend collapses it onto the axis (the candy wrapper); the dual quaternions turn it a quarter: radius 1.
    {
        const float twist_palette[24] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0};
        const float twist_binds[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        const float rim[3] = {0, 1, 0};
        float twisted[3], twisted_normal[3];
        ok &= expect(pose_vertex(rim, rim, 0u, half, twist_palette, twist_binds, twisted, twisted_normal), "a twisted vertex places");
        const float radius = std::sqrt(twisted[1] * twisted[1] + twisted[2] * twisted[2]);
        ok &= expect(std::abs(radius - 1.0f) < 1e-3f && std::abs(twisted[0]) < 1e-5f,
                     "a half-turn twist keeps the limb's radius (dual quaternions, not the linear blend's collapse)");
        const float nlen = std::sqrt(twisted_normal[0] * twisted_normal[0] + twisted_normal[1] * twisted_normal[1] +
                                     twisted_normal[2] * twisted_normal[2]);
        ok &= expect(std::abs(nlen - 1.0f) < 1e-4f && std::abs(twisted_normal[0] * 0.0f + twisted_normal[1] * twisted[1] +
                                                                twisted_normal[2] * twisted[2] - radius) < 1e-3f,
                     "its normal turns with it (still pointing out of the limb)");
    }
    const NebulaModelDrawMatrix bad[1] = {{0u, 5u}};
    ok &= expect(!pose_bind_table(bad, inverse, binds) && binds.empty(), "a draw matrix naming a joint past the table is refused");
    ok &= expect(!pose_palette(std::span<const float>(joints.data(), 12u), inverse, tracer, palette), "joints and binds of other counts are refused");
    // A joint that is not a number goes with the last good one before it, the first ones with the first good one: the
    // vertex stays on the body, where it went to the tracer's origin. Of good joints nothing changes; with none good none is made up.
    std::vector<float> whole;
    ok &= expect(pose_bind_table(draws, inverse, binds), "the draw table again, which the refused one emptied");
    ok &= expect(pose_palette(joints, inverse, tracer, whole), "both joints good");
    const auto entry_is = [&](std::size_t j, std::size_t of) {
        return std::equal(palette.begin() + static_cast<std::ptrdiff_t>(j * 12u), palette.begin() + static_cast<std::ptrdiff_t>(j * 12u + 12u),
                          whole.begin() + static_cast<std::ptrdiff_t>(of * 12u));
    };
    std::vector<float> broken = joints;
    broken[12u + 5u] = std::numeric_limits<float>::quiet_NaN();
    ok &= expect(pose_palette(broken, inverse, tracer, palette) && entry_is(0u, 0u) && entry_is(1u, 0u), "a broken joint goes with the one before it");
    ok &= expect(pose_vertex(q, up, 1u, half, palette, binds, placed, normal) && close_to(placed, 112.0f, 1.0f, -3.0f),
                 ("a vertex half on a broken joint stands where the good one puts it: " + std::to_string(placed[0]) + " " + std::to_string(placed[1]) + " " +
                  std::to_string(placed[2])).c_str());
    broken = joints;
    broken[3] = std::numeric_limits<float>::infinity();
    ok &= expect(pose_palette(broken, inverse, tracer, palette) && entry_is(0u, 1u) && entry_is(1u, 1u), "a broken first joint goes with the first good one");
    broken[12u] = std::numeric_limits<float>::quiet_NaN();
    ok &= expect(pose_palette(broken, inverse, tracer, palette) && palette.size() == 24u && !pose_vertex(q, up, 1u, half, palette, binds, placed, normal),
                 "with no good joint the vertex has no place, as before");
    return ok;
}

// RB-15: a standing actor seen by a moving camera keeps its pose identity. The game gives its joints in eye space; the
// tracer's palette is world_from_eye * eye_from_joint * joint_from_bind, rounded otherwise each frame: 240 frames of a
// camera circling at 900 units a second about an actor 40000 units out hold the first identity (no pose after frame 1),
// where the palette's bits changed. A joint moved by 0.1 unit, or turned by a thousandth of a radian, is posed again.
bool a_standing_actor_holds_its_pose_while_the_camera_moves() {
    const Affine34 world_from_joint = {0.8f, -0.6f, 0.0f, 40000.25f, 0.6f, 0.8f, 0.0f, 900.5f, 0.0f, 0.0f, 1.0f, -39999.75f};
    const Affine34 joint_from_bind = {1.0f, 0.0f, 0.0f, -3.0f, 0.0f, 1.0f, 0.0f, -80.0f, 0.0f, 0.0f, 1.0f, 2.0f};
    const std::vector<float> inverse(joint_from_bind.begin(), joint_from_bind.end());
    const auto palette_for = [&](float frame, const Affine34& joint_world) {
        // The camera 600 units off, circling: its world_from_eye, and the game's eye_from_joint through its inverse.
        const float a = frame * 1.5f / 600.0f, c = std::cos(a), s = std::sin(a);
        const Affine34 world_from_eye = {c, 0.0f, s, 40000.0f + 600.0f * s, 0.0f, 1.0f, 0.0f, 1000.0f, -s, 0.0f, c, -40000.0f + 600.0f * c};
        Affine34 eye_from_world{};
        (void)affine_inverse(world_from_eye, eye_from_world);
        const Affine34 eye_from_joint = affine_multiply(eye_from_world, joint_world);
        std::vector<float> out;
        (void)pose_palette(std::span<const float>(eye_from_joint.data(), 12u), inverse, world_from_eye, out);
        return out;
    };
    PoseHold hold;
    const std::vector<float> first = palette_for(0.0f, world_from_joint);
    const std::uint64_t id = hold.identity(9u, first, 1u);
    bool held = true, bits_changed = false;
    for (std::uint64_t f = 1u; f < 240u; ++f) {
        const std::vector<float> p = palette_for(static_cast<float>(f), world_from_joint);
        bits_changed |= pose_hash(p) != pose_hash(first);
        held &= hold.identity(9u, p, f + 1u) == id;
    }
    bool ok = expect(bits_changed, "a moving camera changes the palette's bits (the rounding the hold is for)");
    ok &= expect(held, "a standing actor keeps its pose identity through 240 frames of a moving camera");
    Affine34 moved = world_from_joint;
    moved[3] += 0.1f;
    ok &= expect(hold.identity(9u, palette_for(240.0f, moved), 241u) != id, "planted: a joint moved by 0.1 unit is posed again");
    Affine34 turned = world_from_joint;
    turned[1] -= 0.001f;
    turned[4] += 0.001f;
    PoseHold fresh;
    const std::uint64_t before = fresh.identity(3u, first, 1u);
    ok &= expect(fresh.identity(3u, palette_for(0.0f, turned), 2u) != before,
                 "planted: a joint turned by a thousandth of a radian is posed again");
    hold.forget_unseen(500u, 120u);
    ok &= expect(hold.size() == 0u, "draws unseen for 120 frames are forgotten");
    return ok;
}

// 11.7: a draw whose palette (and the transform into the tracer's world, inside it) hashes as last posed is held: no
// dispatch, no refit, its vertices where they were, no motion; a changed one is posed into its other slot, the last
// slot its previous position. Its slots go once no frame names it.
bool the_pose_schedule_skips_unchanged_palettes() {
    PoseSchedule schedule(1u << 20u);
    std::vector<float> palette(24u, 0.0f);
    palette[3] = 1.0f;
    const std::uint64_t still = pose_hash(palette);
    palette[3] = 2.0f;
    const std::uint64_t moved = pose_hash(palette);
    bool ok = expect(still != moved && still != 0u, "a changed palette hashes otherwise");
    PoseStep step;
    ok &= expect(schedule.name(5u, 100u, still, 1u, step) && step.pose && step.first && step.prev_at == step.write_at,
                 "a draw first named is posed, with no earlier pose");
    const std::uint64_t first = step.write_at;
    ok &= expect(schedule.name(5u, 100u, still, 2u, step) && !step.pose && step.write_at == first && step.prev_at == first &&
                     schedule.skipped() == 1u && schedule.posed() == 0u,
                 "an unchanged palette is skipped: its vertices stay, and did not move");
    ok &= expect(schedule.name(5u, 100u, moved, 3u, step) && step.pose && !step.first && step.prev_at == first && step.write_at != first &&
                     step.write_at - first == PoseSchedule::slot_bytes(100u) / 2u,
                 "a changed palette is posed into its other slot; the last slot is its previous position");
    const std::uint64_t second = step.write_at;
    ok &= expect(schedule.name(5u, 100u, still, 4u, step) && step.pose && step.write_at == first && step.prev_at == second,
                 "and back: the slots alternate");
    ok &= expect(schedule.name(6u, 100u, still, 4u, step) && step.pose && step.write_at >= first + PoseSchedule::slot_bytes(100u),
                 "another draw takes slots of its own");
    ok &= expect(schedule.name(6u, 50u, still, 5u, step) && step.pose && step.first, "a draw of another vertex count is placed anew");
    // A pose named and then not recorded (the upload memory full, the dispatch refused): the draw is as before it, so the
    // next frame's same palette is posed, over the last vertices that were written.
    {
        PoseSchedule refused(1u << 20u);
        ok &= expect(refused.name(7u, 100u, still, 1u, step) && step.pose, "a draw is posed");
        refused.not_posed(7u);
        ok &= expect(refused.posed() == 0u && refused.name(7u, 100u, still, 2u, step) && step.pose && step.first,
                     "its first pose not recorded: the same palette is posed the next frame, with no earlier pose");
        const std::uint64_t good = step.write_at;
        ok &= expect(refused.name(7u, 100u, moved, 3u, step) && step.pose && step.prev_at == good, "a later pose");
        refused.not_posed(7u);
        ok &= expect(refused.name(7u, 100u, moved, 4u, step) && step.pose && !step.first && step.prev_at == good && step.write_at != good,
                     "not recorded: posed the next frame, its previous position the last pose written");
        refused.not_posed(7u);
        ok &= expect(refused.name(7u, 100u, still, 5u, step) && !step.pose && step.write_at == good, "back to the last pose written: held there");
    }
    for (std::uint64_t frame = 5u; frame < 5u + Geometry::kFramesToForget + kFramesToRelease + 2u; ++frame) {
        schedule.name(6u, 50u, still, frame, step);
        schedule.end_frame(frame);
    }
    ok &= expect(schedule.draws() == 1u, "a draw no frame names goes");
    // Paused: every frame the same palette; nothing posed after the first.
    PoseSchedule paused(1u << 20u);
    std::uint32_t posed = 0u;
    for (std::uint64_t frame = 1u; frame <= 60u; ++frame) {
        for (std::uint64_t key = 1u; key <= 8u; ++key) {
            paused.name(key, 64u, still ^ key, frame, step);
        }
        paused.end_frame(frame);
        posed += paused.posed();
    }
    ok &= expect(posed == 8u, "a paused game poses each draw once, then none");
    PoseSchedule tiny(PoseSchedule::slot_bytes(100u));
    ok &= expect(tiny.name(1u, 100u, still, 1u, step) && !tiny.name(2u, 100u, still, 1u, step), "a full buffer says so (the walk grows it)");
    return ok;
}

// The particles' bodies: every live one in place, however many; every other slot collapsed onto its own first point (its
// triangles v0 == v1 == v2); the room doubles for a storm and halves long after it; a ray leaves each body by one face,
// the one rt_mirror_sprites.hlsli counts; the structure is built anew each frame.
bool particle_quads_hold_every_particle() {
    ParticleQuads quads(16u);
    const auto quad = [](float x, float r) {
        ParticleQuad q;
        for (unsigned p = 0; p < 6u; ++p) {
            q.points[p][0] = x;
            q.points[p][1] = 1.0f;
            q.points[p][p / 2u] += ((p & 1u) != 0u ? r : -r) * kParticleReach;
        }
        return q;
    };
    std::vector<ParticleQuad> live;
    for (unsigned i = 0; i < 10u; ++i) {
        live.push_back(quad(static_cast<float>(i) * 30.0f, 1.0f));
    }
    quads.update(live);
    bool ok = expect(quads.live() == 10u && quads.positions().size() == 16u * 18u && quads.indices().size() == 16u * 24u, "ten live of sixteen");
    bool live_whole = true, rest_collapsed = true;
    for (std::uint32_t q = 0; q < 16u; ++q) {
        (q < 10u ? live_whole : rest_collapsed) &= q < 10u ? !quads.collapsed(q) : quads.collapsed(q);
    }
    ok &= expect(live_whole && rest_collapsed, "the live particles whole, every unused one a point");
    live.resize(3u);
    quads.update(live);
    const float* fourth = quads.positions().data() + 3u * 18u;
    ok &= expect(quads.live() == 3u && quads.collapsed(3u) && std::fabs(fourth[0] - (90.0f - kParticleReach)) < 1e-3f && fourth[1] == 1.0f,
                 "a particle that goes is collapsed in place, onto its own first point");
    // A storm of 20,000: all of them, the room doubled to hold them; calm again, it halves step by step, never under 16.
    live.clear();
    for (unsigned i = 0; i < 20000u; ++i) {
        live.push_back(quad(static_cast<float>(i), 1.0f));
    }
    quads.update(live);
    ok &= expect(quads.live() == 20000u && quads.capacity() == 32768u && quads.positions()[19999u * 18u + 1u] == 1.0f &&
                     quads.positions()[19999u * 18u + 6u] == 19999.0f,
                 "a storm's last particle is there as its first is");
    ok &= expect(quads.indices().size() == 32768u * 24u && quads.indices()[19999u * 24u] == 19999u * 6u, "and so are its faces");
    live.resize(2u);
    for (unsigned frame = 0; frame < ParticleQuads::kFramesToShrink; ++frame) {
        quads.update(live);
    }
    ok &= expect(quads.capacity() == 16384u && quads.live() == 2u && !quads.collapsed(1u), "long after a storm its room is given back");
    for (unsigned frame = 0; frame < ParticleQuads::kFramesToShrink * 10u; ++frame) {
        quads.update(live);
    }
    ok &= expect(quads.capacity() == 16u, "down to the room it starts with");

    // Rays at one body from every side, within the square and past its corners: one way out each, and none that meets the
    // square misses the body.
    live.assign(1u, quad(0.0f, 2.0f));
    quads.update(live);
    const std::span<const float> points = quads.positions();
    const std::span<const std::uint32_t> indices = quads.indices();
    const auto cross3 = [](const float* a, const float* b, float* o) {
        o[0] = a[1] * b[2] - a[2] * b[1];
        o[1] = a[2] * b[0] - a[0] * b[2];
        o[2] = a[0] * b[1] - a[1] * b[0];
    };
    const auto dot3 = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    bool one_way_out = true, held = true;
    unsigned rays = 0u;
    std::uint32_t seed = 1u;
    const auto next = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 8u) / 16777216.0f;
    };
    for (unsigned n = 0; n < 20000u; ++n) {
        const float z = 2.0f * next() - 1.0f, turn = 6.2831853f * next(), flat = std::sqrt(1.0f - z * z);
        const float dir[3] = {flat * std::cos(turn), flat * std::sin(turn), z};
        const float off = 5.0f * next(), round = 6.2831853f * next();
        const float hint[3] = {std::fabs(dir[1]) < 0.9f ? 0.0f : 1.0f, std::fabs(dir[1]) < 0.9f ? 1.0f : 0.0f, 0.0f};
        float across[3], up[3], from[3];
        cross3(hint, dir, across);
        const float length = std::sqrt(dot3(across, across));
        for (float& c : across) c /= length;
        cross3(dir, across, up);
        const float qx = off * std::cos(round), qy = off * std::sin(round);
        const float back = (n & 1u) != 0u ? 50.0f : 0.0f;  // from well before it, or from beside its middle
        for (int c = 0; c < 3; ++c) from[c] = (c == 1 ? 1.0f : 0.0f) + across[c] * qx + up[c] * qy - dir[c] * back;
        unsigned ways_out = 0u;
        for (std::uint32_t f = 0; f < kParticleFaces; ++f) {
            const float* v[3];
            for (unsigned c = 0; c < 3u; ++c) v[c] = points.data() + std::size_t{indices[f * 3u + c]} * 3u;
            const float e1[3] = {v[1][0] - v[0][0], v[1][1] - v[0][1], v[1][2] - v[0][2]}, e2[3] = {v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2]};
            const float s[3] = {from[0] - v[0][0], from[1] - v[0][1], from[2] - v[0][2]};
            float p[3], q[3];
            cross3(dir, e2, p);
            cross3(s, e1, q);
            const float det = dot3(e1, p);
            if (std::fabs(det) < 1e-9f) continue;
            const float u = dot3(s, p) / det, w = dot3(dir, q) / det, t = dot3(e2, q) / det;
            const float way[3] = {(f & 1u) != 0u ? 1.0f : -1.0f, (f & 2u) != 0u ? 1.0f : -1.0f, (f & 4u) != 0u ? 1.0f : -1.0f};
            ways_out += u >= 0.0f && w >= 0.0f && u + w <= 1.0f && t > 0.0f && dot3(way, dir) > 0.0f ? 1u : 0u;
        }
        one_way_out &= ways_out <= 1u;
        if (std::fabs(qx) < 2.0f && std::fabs(qy) < 2.0f) {
            ++rays;
            held &= ways_out == 1u;
        }
    }
    ok &= expect(one_way_out, "a ray leaves a particle's body by one face at most");
    ok &= expect(held && rays > 2000u, "every ray that meets the square leaves the body");

    // Over the geometry: 60 frames of a changing number of particles: built anew each frame, outside the moving meshes'
    // cycle; only a change of room makes another structure.
    Run run;
    const fake::Log& log = fake::log();
    for (unsigned frame = 0; frame < 60u; ++frame) {
        live.assign(frame % 17u, quad(static_cast<float>(frame), 1.0f));
        quads.update(live);
        ++run.frame;
        run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 0u);
        run.geometry.move_remade(77u, quads.input(0x100000u + frame * 0x1000u, 0x900000u));
        run.geometry.refit();
    }
    ok &= expect(log.builds == 60u && log.refits == 0u, "the particles' structure is built anew each frame, never refitted");
    ok &= expect(quads.input(1u, 1u).once, "a ray names each of its triangles once");
    ok &= expect(run.geometry.name(77u) != 0u && log.faults == 0u, "named, and nothing a back end refuses was recorded");
    // The other way a moving mesh is named, its triangles the same ones each frame (a water ring's): built once, then
    // refitted for good.
    const auto [builds, refits] = std::pair{log.builds, log.refits};
    for (std::uint32_t frame = 0; frame < 60u; ++frame) {
        ++run.frame;
        run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 0u);
        run.geometry.move_refitted(78u, quads.input(0x100000u + frame * 0x1000u, 0x900000u));
        run.geometry.refit();
    }
    ok &= expect(log.builds == builds + 1u && log.refits == refits + 59u && log.faults == 0u,
                 "a mesh of the same triangles is built once and refitted every frame after");
    // Rings whose triangles change under the same shape (RtWalk::refit_water): however many do in one frame, past what the moving meshes may,
    // each is built anew in it, in the room it has: with no memory left for another page as well. And refitted from there.
    const auto ring_frame = [&](bool anew, std::uint32_t frame, std::uint64_t indices) {
        ++run.frame;
        run.geometry.frame(nullptr, static_cast<unsigned>(run.frame % kFramesInFlight), run.frame, 0u);
        for (std::uint64_t key = 80u; key < 88u; ++key) {
            TriangleInput ring = quads.input(0x100000u + frame * 0x1000u, indices);
            anew ? run.geometry.move_remade(key, ring) : run.geometry.move_refitted(key, ring);
        }
        run.geometry.refit();
    };
    static_assert(Geometry::kMostRebuildsPerFrame < 8u);
    ring_frame(false, 0u, 0x900000u);
    fake::log().refuse_scratch = true;
    std::uint32_t was_built = log.builds, was_refitted = log.refits;
    ring_frame(true, 1u, 0x900000u);
    ok &= expect(log.builds == was_built + 8u && log.refits == was_refitted, "eight rings change in one frame: eight built anew, none refitted or put off, no memory asked");
    ring_frame(false, 2u, 0x900000u);
    ok &= expect(log.builds == was_built + 8u && log.refits == was_refitted + 8u, "and refitted from there");
    fake::log().refuse_scratch = false;
    // Other indices need no word of it: an update may move vertices only.
    was_built = log.builds;
    ring_frame(false, 3u, 0xA00000u);
    ok &= expect(log.builds == was_built + 8u, "a ring of other indices is built anew, told or not");
    bool named = true;
    for (std::uint64_t key = 80u; key < 88u; ++key) {
        named = named && run.geometry.name(key) != 0u;
    }
    ok &= expect(named && log.faults == 0u, "each is named, and nothing a back end refuses was recorded");
    // Everything let go (the device is lost): what was built is no more, and a ring named again is built.
    run.geometry.clear();
    was_built = log.builds;
    ring_frame(false, 4u, 0xA00000u);
    ok &= expect(log.builds == was_built + 8u && log.faults == 0u, "after everything went, a ring is built first");
    return ok;
}

// 2.5: the visibility buffer's words. The opaque one round-trips every item and triangle; the clear layer's first
// interface (R32UI) round-trips every slot and triangle its bits hold and refuses one past them, never wrapping onto
// another surface's number; the lookup names exactly what the raster drew and refuses an item past the table.
bool the_visibility_words_round_trip() {
    bool ok = true;
    const std::uint32_t items[] = {0u, 1u, 77u, kItemsMost - 1u};
    const std::uint32_t primitives[] = {0u, 1u, 65535u, 0x7FFFFFFFu, 0xFFFFFFFEu};
    bool round = true;
    for (const std::uint32_t item : items) {
        for (const std::uint32_t primitive : primitives) {
            std::uint32_t i = 0u, p = 0u;
            round &= vis_unpack(vis_pack(item, primitive), i, p) && i == item && p == primitive;
        }
    }
    ok &= expect(round, "every item and triangle comes back from the opaque visibility word");
    std::uint32_t i = 0u, p = 0u;
    ok &= expect(!vis_unpack(VisSample{}, i, p) && p == kVisNoPrimitive, "a pixel drawn on by nothing names nothing");
    ok &= expect(!vis_unpack(VisSample{kItemsMost + 1u, 3u}, i, p), "an item past the table is refused");
    bool water = true;
    const std::uint32_t slots[] = {0u, 1u, 1000u, kWaterSlotsMost - 1u};
    const std::uint32_t triangles[] = {0u, 1u, 12345u, kWaterPrimitivesMost - 1u};
    std::uint32_t words_seen = 0u;
    for (const std::uint32_t slot : slots) {
        for (const std::uint32_t triangle : triangles) {
            std::uint32_t word = 0u, s = 0u, t = 0u;
            water &= water_vis_pack(slot, triangle, word) && word != 0u && water_vis_unpack(word, s, t) && s == slot && t == triangle;
            words_seen ^= word;
        }
    }
    ok &= expect(water, "every water slot and triangle within its bits comes back from the R32UI word");
    std::uint32_t word = 1u, s = 0u, t = 0u;
    ok &= expect(!water_vis_pack(0u, kWaterPrimitivesMost, word) && word == 0u, "a triangle past its bits is refused, not wrapped");
    ok &= expect(!water_vis_pack(kWaterSlotsMost, 0u, word) && word == 0u, "a slot past its bits is refused");
    ok &= expect(!water_vis_unpack(0u, s, t), "an R32UI word of 0: no water there");
    // Two surfaces never share a word: the last slot's last triangle and the first slot's first are apart.
    std::uint32_t a = 0u, b = 0u;
    ok &= expect(water_vis_pack(kWaterSlotsMost - 1u, kWaterPrimitivesMost - 1u, a) && water_vis_pack(0u, 0u, b) && a != b && a != 0u,
                 "distinct surfaces, distinct words");
    WaterSlots slots_table;
    std::uint32_t slot = 0u;
    ok &= expect(slots_table.add(40u, slot) && slot == 0u && slots_table.add(9u, slot) && slot == 1u && slots_table.add(40u, slot) && slot == 0u,
                 "the frame's water items take slots in order, one each");
    std::uint32_t item = 0u;
    ok &= expect(slots_table.item_of(1u, item) && item == 9u && !slots_table.item_of(2u, item), "a slot names its item; past them, none");
    // The lookup: no slack, no depth: what the raster wrote.
    const std::vector<std::uint8_t> has_mesh = {1u, 0u, 1u};
    ok &= expect(vis_lookup(vis_pack(2u, 99u), has_mesh, i, p) == VisLookup::Named && i == 2u && p == 99u, "the raster's surface is named");
    ok &= expect(vis_lookup(vis_pack(1u, 5u), has_mesh, i, p) == VisLookup::NoMesh, "an item without a readable mesh keeps the frame's light");
    ok &= expect(vis_lookup(vis_pack(3u, 5u), has_mesh, i, p) == VisLookup::PastItems && i == 0u, "an item past the frame's table is refused");
    ok &= expect(vis_lookup(VisSample{}, has_mesh, i, p) == VisLookup::Undrawn, "an undrawn pixel names nothing");
    return ok;
}

// 2.5: the exact hit and its gradients. On a curved mesh's refined triangle, tilted and seen in perspective, the
// barycentrics are the hit's, and their closed-form screen derivatives match the hit of the next pixel's ray (to the
// second order's rounding), so the texture gradients are exact; a ray parallel to the plane or a hit behind the eye has
// none.
bool the_visibility_resolve_is_exact() {
    bool ok = true;
    VisTriangle tri;
    const float corners[3][3] = {{-3.0f, -1.0f, -10.0f}, {4.0f, -2.0f, -14.0f}, {0.5f, 5.0f, -12.0f}};
    const float uvs[3][2] = {{0.0f, 0.0f}, {8.0f, 0.5f}, {1.0f, 6.0f}};
    std::memcpy(tri.p, corners, sizeof(corners));
    std::memcpy(tri.uv, uvs, sizeof(uvs));
    // A pinhole: 1920 wide, 60 degrees across; the ray of pixel (x, y) is (x - cx) s, -(y - cy) s, -1.
    const float s = std::tan(0.5236f) / 960.0f;
    const auto ray_of = [&](float x, float y) {
        VisRay r;
        r.direction[0] = (x - 960.0f) * s;
        r.direction[1] = -(y - 540.0f) * s;
        r.direction[2] = -1.0f;
        r.ddx[0] = s;
        r.ddy[1] = -s;
        return r;
    };
    VisResolved at{}, right{}, down{};
    const float x = 1010.0f, y = 520.0f, h = 0.01f;
    ok &= expect(vis_resolve(tri, ray_of(x, y), at) && at.inside && at.t > 0.0f, "the pixel's ray meets the triangle");
    // The hit is the triangle's point at those barycentrics.
    float point[3], from_bary[3];
    const VisRay r = ray_of(x, y);
    bool on = true;
    for (unsigned c = 0; c < 3u; ++c) {
        point[c] = r.direction[c] * at.t;
        from_bary[c] = corners[0][c] * (1.0f - at.b1 - at.b2) + corners[1][c] * at.b1 + corners[2][c] * at.b2;
        on &= std::abs(point[c] - from_bary[c]) < 1e-4f;
    }
    ok &= expect(on, "the hit is the triangle's point at its barycentrics");
    ok &= expect(vis_resolve(tri, ray_of(x + h, y), right) && vis_resolve(tri, ray_of(x, y + h), down), "the next rays meet it too");
    const auto close = [](float analytic, float differenced) { return std::abs(analytic - differenced) <= 1e-3f * std::max(1.0f, std::abs(analytic)); };
    bool exact = true;
    for (unsigned c = 0; c < 2u; ++c) {
        exact &= close(at.duv_dx[c], (right.uv[c] - at.uv[c]) / h) && close(at.duv_dy[c], (down.uv[c] - at.uv[c]) / h);
    }
    exact &= close(at.db_dx[0], (right.b1 - at.b1) / h) && close(at.db_dy[1], (down.b2 - at.b2) / h);
    for (unsigned c = 0; c < 3u; ++c) {
        const float px = (right.t * ray_of(x + h, y).direction[c] - at.t * r.direction[c]) / h;
        exact &= close(at.dpdx[c], px);
    }
    ok &= expect(exact, "the closed-form gradients are the next pixel's hit's");
    ok &= expect(std::abs(at.duv_dx[0]) > 1e-4f && std::abs(at.duv_dy[1]) > 1e-4f, "and not nothing");
    VisResolved none{};
    VisRay parallel = ray_of(x, y);
    // A ray in the triangle's plane: along an edge's direction.
    for (unsigned c = 0; c < 3u; ++c) {
        parallel.direction[c] = corners[1][c] - corners[0][c];
    }
    ok &= expect(!vis_resolve(tri, parallel, none), "a ray parallel to the plane has no hit");
    VisRay behind = ray_of(x, y);
    behind.direction[2] = 1.0f;
    ok &= expect(!vis_resolve(tri, behind, none), "a hit behind the eye is none");
    VisResolved outside{};
    ok &= expect(vis_resolve(tri, ray_of(10.0f, 10.0f), outside) && !outside.inside, "a ray past the triangle's edges is not on it");
    // Motion: a point that moved 4 pixels right and 2 up on a 1920x1080 target.
    const float now[4] = {0.5f * 2.0f, 0.0f, 0.5f, 2.0f};
    const float before[4] = {(0.5f - 8.0f / 1920.0f) * 2.0f, (-4.0f / 1080.0f) * 2.0f, 0.5f, 2.0f};
    float motion[2];
    ok &= expect(vis_motion(now, before, 1920u, 1080u, motion) && std::abs(motion[0] - 4.0f) < 1e-3f && std::abs(motion[1] + 2.0f) < 1e-3f,
                 "the motion in pixels, y down");
    const float behind_eye[4] = {0.0f, 0.0f, 0.5f, -1.0f};
    ok &= expect(!vis_motion(now, behind_eye, 1920u, 1080u, motion), "no motion for a position behind the eye");
    return ok;
}

// 2.7: no detail level drops a curved surface's refined triangles: the share every level keeps of every bow is all of
// it, eased or not, while far scenery still goes level by level.
bool no_detail_level_drops_curved_geometry() {
    bool whole = true;
    const float bows[] = {0.0f, 0.1f, 0.5f, 3.0f, 100.0f, std::numeric_limits<float>::infinity()};
    for (unsigned level = 0; level < kDetailLevelCount; ++level) {
        for (const float bow : bows) {
            whole &= detail_share(kDetailRefinePixels, bow, level) == 1.0f && detail_fade(detail_share(kDetailRefinePixels, bow, level)) == kFadeSteps;
            whole &= eased_detail_share(kDetailRefinePixels, bow, static_cast<float>(level) + 0.5f) == 1.0f;
        }
    }
    bool ok = expect(whole, "every level refines every curved surface whole");
    ok &= expect(detail_share(kDetailFarPixels, 2.0f, 2u) == 0.0f && detail_share(kDetailFarPixels, 100.0f, 2u) == 1.0f,
                 "far scenery is still the levels' to leave out");
    return ok;
}

// 4.3: Wachter-Binder offsets. A ray that leaves a triangle's hit (computed in floats, so off the plane by its rounding)
// from offset_ray along the geometric normal turned to the ray's side never meets its own triangle again, for
// reflection and transmission alike, at every magnitude from the eye's neighbourhood to far scenery.
float own_triangle_t(const OffsetVec p[3], OffsetVec o, OffsetVec d) {
    // Moller-Trumbore in floats, as the hardware's test: the t of a hit with t > 0 inside, else -1.
    const OffsetVec e1{p[1].x - p[0].x, p[1].y - p[0].y, p[1].z - p[0].z}, e2{p[2].x - p[0].x, p[2].y - p[0].y, p[2].z - p[0].z};
    const OffsetVec q{d.y * e2.z - d.z * e2.y, d.z * e2.x - d.x * e2.z, d.x * e2.y - d.y * e2.x};
    const float det = e1.x * q.x + e1.y * q.y + e1.z * q.z;
    if (det == 0.0f) {
        return -1.0f;
    }
    const OffsetVec s{o.x - p[0].x, o.y - p[0].y, o.z - p[0].z};
    const float u = (s.x * q.x + s.y * q.y + s.z * q.z) / det;
    const OffsetVec r{s.y * e1.z - s.z * e1.y, s.z * e1.x - s.x * e1.z, s.x * e1.y - s.y * e1.x};
    const float v = (d.x * r.x + d.y * r.y + d.z * r.z) / det;
    const float t = (e2.x * r.x + e2.y * r.y + e2.z * r.z) / det;
    return u >= 0.0f && v >= 0.0f && u + v <= 1.0f && t > 0.0f ? t : -1.0f;
}

bool offset_rays_never_meet_their_own_triangle() {
    std::uint32_t own_hits = 0u, rays = 0u;
    std::uint32_t seed = 12345u;
    const auto next = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 8u) / 16777216.0f;
    };
    const float magnitudes[] = {0.01f, 1.0f, 100.0f, 10000.0f, 200000.0f};
    for (const float magnitude : magnitudes) {
        for (unsigned trial = 0; trial < 400u; ++trial) {
            OffsetVec p[3];
            for (auto& corner : p) {
                corner = {magnitude * (next() * 2.0f - 1.0f), magnitude * (next() * 2.0f - 1.0f), magnitude * (next() * 2.0f - 1.0f)};
            }
            const OffsetVec e1{p[1].x - p[0].x, p[1].y - p[0].y, p[1].z - p[0].z}, e2{p[2].x - p[0].x, p[2].y - p[0].y, p[2].z - p[0].z};
            OffsetVec ng{e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x};
            const float len = std::sqrt(ng.x * ng.x + ng.y * ng.y + ng.z * ng.z);
            if (!(len > 1e-6f * magnitude * magnitude)) {
                continue;
            }
            ng = {ng.x / len, ng.y / len, ng.z / len};
            // The hit: a point inside, in floats.
            float b1 = next(), b2 = next();
            if (b1 + b2 > 1.0f) {
                b1 = 1.0f - b1;
                b2 = 1.0f - b2;
            }
            const OffsetVec hit{p[0].x + b1 * e1.x + b2 * e2.x, p[0].y + b1 * e1.y + b2 * e2.y, p[0].z + b1 * e1.z + b2 * e2.z};
            // A new ray each way: a reflection (ng's side) and a transmission (the other side), at a grazing angle too.
            for (unsigned k = 0; k < 4u; ++k) {
                OffsetVec dir{next() * 2.0f - 1.0f, next() * 2.0f - 1.0f, next() * 2.0f - 1.0f};
                const float along = dir.x * ng.x + dir.y * ng.y + dir.z * ng.z;
                const float want = (k & 1u) != 0u ? -1.0f : 1.0f;     // reflection, transmission
                const float lean = (k & 2u) != 0u ? 0.02f : 0.5f;     // grazing, steep
                const float shift = want * lean - along;
                dir = {dir.x + shift * ng.x, dir.y + shift * ng.y, dir.z + shift * ng.z};
                const OffsetVec origin = offset_ray(hit, offset_side(ng, dir));
                own_hits += own_triangle_t(p, origin, dir) > 0.0f ? 1u : 0u;
                ++rays;
            }
        }
    }
    bool ok = expect(rays > 6000u && own_hits == 0u, "a ray offset to its own side never meets its own triangle (reflection and transmission)");
    // Near the origin the move is a fixed small one; far away it is a number of float steps.
    const OffsetVec up{0.0f, 0.0f, 1.0f};
    const OffsetVec near_origin = offset_ray({0.001f, 0.0f, 0.0f}, up), far_off = offset_ray({0.0f, 0.0f, 100000.0f}, up);
    ok &= expect(near_origin.z == kOffsetFloatScale && far_off.z == std::bit_cast<float>(std::bit_cast<std::int32_t>(100000.0f) + 256),
                 "the move scales with the coordinate: a fixed move at the origin, 256 float steps away from it");
    return ok;
}

// A ship's plank: one face 600 wide whose corners' normals lean 40 degrees out over its round edges, Mario's leg (40 high) on it, the sun 45
// degrees up behind him. The whole lift starts the plank's ray over the leg, so he threw no shadow on what he stood on; the part a ray toward
// that sun takes meets the leg. A ray along the face or behind it keeps the whole (the round edge's soft shade).
bool a_ray_meets_what_stands_on_a_round_things_face() {
    const OffsetVec a[3] = {{-300.0f, 0.0f, 0.0f}, {300.0f, 0.0f, 0.0f}, {0.0f, 900.0f, 0.0f}};
    const float lean = std::sin(0.7f), up = std::cos(0.7f);
    const OffsetVec n[3] = {{-lean, 0.0f, up}, {lean, 0.0f, up}, {0.0f, lean, up}};
    const float b[3] = {0.4f, 0.4f, 0.2f};
    const OffsetVec p{0.0f, 180.0f, 0.0f};
    const float lift = terminator_lift(p, a, n, b).z;
    const auto meets_leg = [](float start) {  // the leg 20 units on, 40 high, by a ray at 45 degrees
        const float height = start + 20.0f;
        return height >= 0.0f && height <= 40.0f;
    };
    const float facing = std::sqrt(0.5f);
    bool ok = expect(lift > 40.0f && !meets_leg(lift), "the plank's whole lift passes over the leg (what the shadow lost)");
    ok &= expect(meets_leg(lift_toward(lift, facing, 900.0f)), "a ray toward the sun meets the leg that stands on its own plank");
    ok &= expect(lift_toward(lift, 0.0f, 900.0f) == lift && lift_toward(lift, -0.5f, 900.0f) == lift, "along the face and behind it the whole lift");
    ok &= expect(lift_toward(1.5f, 1.0f, 900.0f) == 1.5f && lift_toward(-0.25f, 1.0f, 900.0f) == -0.25f,
                 "what a place is not known to is kept for every ray");
    float last = lift;
    bool falls = true;
    for (int i = 0; i <= 40; ++i) {
        const float now = lift_toward(lift, 0.01f * static_cast<float>(i), 900.0f);
        falls &= now <= last + 1e-4f && last - now < 0.08f * lift;
        last = now;
    }
    return ok & expect(falls, "between them it falls in small steps: no edge in a shadow");
}

// 4.3: Hanika's lift only lifts outward and is nothing where the vertex normals are the facet's (a crease: no leak);
// Chiang's factor is 1 where the normals agree and fades smoothly to 0 at the geometric terminator; THIN comes from
// the cooked record's transport, never from the cull state.
bool the_terminator_lift_and_factor_hold() {
    const OffsetVec a[3] = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
    const OffsetVec flat[3] = {{0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}};
    const float b[3] = {0.3f, 0.3f, 0.4f};
    const OffsetVec p{0.3f, 0.4f, 0.0f};
    const OffsetVec same = terminator_lift(p, a, flat, b);
    bool ok = expect(same.x == p.x && same.y == p.y && same.z == p.z, "a flat face (or a crease's own normals) is not lifted");
    // A rounded patch: the corners' normals lean outward as a sphere's do.
    const float k = 0.3f;
    const auto unit = [](float x, float y, float z) {
        const float l = std::sqrt(x * x + y * y + z * z);
        return OffsetVec{x / l, y / l, z / l};
    };
    const OffsetVec round[3] = {unit(-k, -k, 1.0f), unit(1.0f * k, -k, 1.0f), unit(-k, 1.0f * k, 1.0f)};
    const OffsetVec lifted = terminator_lift(p, a, round, b);
    ok &= expect(lifted.z > 0.0f && lifted.z < 0.5f && std::abs(lifted.x - p.x) < 0.2f && std::abs(lifted.y - p.y) < 0.2f,
                 "a rounded patch's start is lifted outward, within the patch's own bow");
    const OffsetVec in_round[3] = {unit(k, k, 1.0f), unit(-k, k, 1.0f), unit(k, -k, 1.0f)};
    const OffsetVec dish = terminator_lift(p, a, in_round, b);
    ok &= expect(dish.z >= 0.0f, "never lifted inward");
    const OffsetVec ng{0.0f, 0.0f, 1.0f};
    ok &= expect(chiang_factor(ng, ng, unit(0.3f, 0.0f, 1.0f)) == 1.0f, "the factor is 1 where the normals agree");
    const OffsetVec ns = unit(0.4f, 0.0f, 1.0f);
    float last = 2.0f;
    bool falls = true;
    for (int i = 0; i <= 20; ++i) {
        const float angle = 1.2f + 0.02f * static_cast<float>(i);  // toward the geometric terminator at pi / 2
        const float f = chiang_factor(ng, ns, unit(std::sin(angle), 0.0f, std::cos(angle)));
        falls &= f <= last + 1e-6f && f >= 0.0f && f <= 1.0f;
        last = f;
    }
    ok &= expect(falls && chiang_factor(ng, ns, unit(1.0f, 0.0f, -0.01f)) == 0.0f, "it falls smoothly to 0 behind the geometric surface");
    ok &= expect(record_is_thin(1u << 30u) && !record_is_thin(0u) && !record_is_thin(2u << 30u), "THIN is the record's transport");
    return ok;
}

// 11.4 tier 2: parallax occlusion. Without a height nothing is sampled (the zero-cost rule); over a flat field at depth
// D the hit is exact at any angle, grazing too (the secant is exact on a plane): the coordinates shift away from the eye
// by D over the view's cosine, never toward it, and never by the inverted depth; the self-shadow sees a wall.
bool parallax_occlusion_is_exact_and_free_without_height() {
    HeightParams none;
    PomInput in;
    in.uv[0] = 0.25f;
    in.uv[1] = 0.5f;
    in.uv_per_depth = 0.1f;
    in.fade_near = 100.0f;
    in.fade_far = 200.0f;
    std::uint32_t samples = 0u;
    const auto count = [&samples](float, float) {
        ++samples;
        return 0.5f;
    };
    const PomResult free = pom_trace(in, none, count);
    bool ok = expect(free.steps == 0u && samples == 0u && free.uv[0] == 0.25f && free.uv[1] == 0.5f, "no height: no step, no sample, no shift");
    std::uint32_t shadow_steps = 0u;
    const float light[3] = {0.0f, 0.0f, 1.0f};
    ok &= expect(pom_shadow(free, light, 0.1f, none, count, &shadow_steps) == 1.0f && shadow_steps == 0u, "and no shadow march");
    HeightParams height;
    height.slot = 3u;
    height.scale = 1.0f;
    const float depth = 0.3f;
    const auto flat = [depth](float, float) { return 1.0f - depth; };
    bool exact = true;
    for (const float cos_view : {1.0f, 0.7f, 0.3f, 0.1f, 0.06f}) {
        const float sin_view = std::sqrt(1.0f - cos_view * cos_view);
        in.view[0] = sin_view;
        in.view[1] = 0.0f;
        in.view[2] = cos_view;
        const PomResult hit = pom_trace(in, height, flat);
        const float expected = 0.25f - sin_view * in.uv_per_depth / cos_view * depth;
        exact &= std::abs(hit.depth - depth) < 1e-4f && std::abs(hit.uv[0] - expected) < 1e-4f && hit.uv[0] <= 0.25f &&
                 hit.steps >= kPomMinSteps / 4u && hit.steps <= kPomMaxSteps + 1u;
    }
    ok &= expect(exact, "a flat field's hit is exact at every angle, grazing too, shifted away from the eye");
    in.distance = 300.0f;
    const PomResult faded = pom_trace(in, height, flat);
    ok &= expect(faded.steps == 0u && faded.uv[0] == 0.25f, "past the fade: no step");
    in.distance = 150.0f;
    const PomResult half = pom_trace(in, height, flat);
    ok &= expect(half.strength > 0.0f && half.strength < 1.0f, "within the fade: part strength");
    in.distance = 0.0f;
    // A wall: the field rises to the top past u = 0.3 (toward the light at +u); a hit in the pit at u < 0.3 is shadowed.
    const auto wall = [](float u, float) { return u > 0.3f ? 1.0f : 0.2f; };
    in.view[0] = 0.0f;
    in.view[2] = 1.0f;
    in.uv[0] = 0.28f;
    const PomResult pit = pom_trace(in, height, wall);
    const float toward[3] = {0.8f, 0.0f, 0.6f};
    const float away[3] = {-0.8f, 0.0f, 0.6f};
    ok &= expect(std::abs(pit.depth - 0.8f) < 1e-3f && pom_shadow(pit, toward, 0.1f, height, wall) < 0.5f &&
                     pom_shadow(pit, away, 0.1f, height, wall) == 1.0f,
                 "the wall shadows the pit toward it, not away from it");
    return ok;
}

// 11.4 tier 1: the tiers by mode and range; an edge's level a function of the edge alone; the displaced vertices on the
// field and the normal turned by its slope along the tangent frame; nothing made without a height.
bool height_geometry_tier_holds() {
    HeightParams p;
    bool ok = expect(height_tier(p, 1.0f, 100.0f, 1.0f, 0.1f) == HeightTier::None, "no height: no tier");
    p.slot = 1u;
    p.scale = 2.0f;
    ok &= expect(height_tier(p, 1.0f, 100.0f, 1.0f, 0.1f) == HeightTier::Geometry && height_tier(p, 500.0f, 100.0f, 1.0f, 0.1f) == HeightTier::Parallax,
                 "auto: geometry near, parallax far");
    p.mode = HeightModeRt::Parallax;
    ok &= expect(height_tier(p, 1.0f, 100.0f, 1.0f, 0.1f) == HeightTier::Parallax, "parallax mode: parallax");
    p.mode = HeightModeRt::Auto;
    p.scale = 0.01f;
    ok &= expect(height_tier(p, 1.0f, 100.0f, 1.0f, 0.1f) == HeightTier::Parallax, "too small an amplitude for geometry: parallax");
    const std::uint32_t word = 7u | 255u << 16u | 63u << 24u | 1u << 30u;
    const HeightParams read = height_params(word);
    ok &= expect(read.slot == 7u && std::abs(read.scale - 64.0f) < 1e-3f && read.mid == 1.0f && read.mode == HeightModeRt::Geometry, "word 15 read");
    // An edge over a straight ramp needs no level; over a bump it needs some; the same edge read from either face agrees.
    const auto ramp = [](float s) { return s; };
    const auto bump = [](float s) { return std::sin(3.14159265f * s); };
    const auto bump_back = [](float s) { return std::sin(3.14159265f * (1.0f - s)); };
    ok &= expect(edge_level(ramp, 1.0f, 0.01f) == 0u && edge_level(bump, 1.0f, 0.01f) > 1u && edge_level(bump, 1.0f, 0.01f) == edge_level(bump_back, 1.0f, 0.01f),
                 "an edge's level is the edge's alone");
    // A triangle in z = 0 over a ramp h = u: every vertex lies at scale (u - mid), its normal tilted by the slope.
    HeightVertex corners[3];
    const float cp[3][2] = {{0.0f, 0.0f}, {4.0f, 0.0f}, {0.0f, 4.0f}};
    for (unsigned c = 0; c < 3u; ++c) {
        corners[c].p[0] = cp[c][0];
        corners[c].p[1] = cp[c][1];
        corners[c].n[2] = 1.0f;
        corners[c].uv[0] = cp[c][0] / 4.0f;
        corners[c].uv[1] = cp[c][1] / 4.0f;
    }
    HeightParams g;
    g.slot = 2u;
    g.scale = 1.0f;
    g.mid = 0.0f;
    const float t[3] = {1.0f, 0.0f, 0.0f};
    std::vector<HeightVertex> vertices;
    std::vector<std::uint32_t> indices;
    subdivide_displace(corners, t, 1.0f, 2u, g, [](float u, float) { return u; }, 1.0f / 256.0f, vertices, indices);
    bool on = vertices.size() == 15u && indices.size() == 16u * 3u;
    // Slope: one unit of u spans 4 model units, so dz/dx = 1/4; the normal is (-1/4, 0, 1) normalised.
    const float nx = -0.25f / std::sqrt(1.0f + 0.0625f), nz = 1.0f / std::sqrt(1.0f + 0.0625f);
    for (const HeightVertex& v : vertices) {
        on &= std::abs(v.p[2] - v.uv[0]) < 1e-5f && std::abs(v.n[0] - nx) < 1e-3f && std::abs(v.n[2] - nz) < 1e-3f;
    }
    std::uint32_t most = 0u;
    for (const std::uint32_t i : indices) {
        most = std::max(most, i);
    }
    ok &= expect(on && most == 14u, "the subdivided vertices lie on the field, their normals turned by its slope");
    subdivide_displace(corners, t, 1.0f, 2u, HeightParams{}, [](float u, float) { return u; }, 1.0f / 256.0f, vertices, indices);
    ok &= expect(vertices.empty() && indices.empty(), "no height: nothing made");
    return ok;
}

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
    ok &= a_draw_brings_a_released_structure_back();
    ok &= moving_meshes_send_no_standing_one_away();
    ok &= a_refused_build_holds_up_no_other();
    ok &= the_ceiling_is_a_share_of_the_budget();
    ok &= a_mesh_is_built_compacted_and_released();
    ok &= a_queued_mesh_is_built_from_its_last_form();
    ok &= a_budget_spreads_builds();
    ok &= skinned_bodies_never_wait_for_the_budget();
    ok &= what_is_drawn_is_built_first_the_nearest_first();
    ok &= a_frames_time_spreads_builds();
    ok &= scratch_is_used_again_only_after_a_barrier();
    ok &= a_moving_mesh_is_refitted_and_forgotten();
    ok &= moving_meshes_that_arrive_together_are_rebuilt_apart();
    ok &= moving_meshes_are_first_built_within_the_budget();
    ok &= a_key_that_changes_kind_is_in_one_list();
    ok &= no_structure_is_named_before_it_is_built();
    ok &= an_answer_waits_for_its_frame_slot();
    ok &= a_scene_is_built_over_its_instances();
    ok &= a_mesh_takes_a_micromap();
    ok &= offset_rays_never_meet_their_own_triangle();
    ok &= the_terminator_lift_and_factor_hold();
    ok &= a_ray_meets_what_stands_on_a_round_things_face();
    ok &= parallax_occlusion_is_exact_and_free_without_height();
    ok &= height_geometry_tier_holds();
    ok &= the_visibility_words_round_trip();
    ok &= the_visibility_resolve_is_exact();
    ok &= no_detail_level_drops_curved_geometry();
    ok &= the_pose_palette_places_vertices_as_the_joints_do();
    ok &= the_pose_schedule_skips_unchanged_palettes();
    ok &= a_standing_actor_holds_its_pose_while_the_camera_moves();
    ok &= particle_quads_hold_every_particle();
    ok &= moving_rebuilds_are_staggered_and_capped();
    ok &= a_held_moving_mesh_stays_without_refits();
    ok &= a_cooked_micromap_is_chosen_by_its_triangles();
    ok &= cooked_micromaps_reach_the_structures();
    ok &= a_skinned_draw_keeps_its_material_faces();
    ok &= traced_scenery_is_never_thinned();
    if (ok) {
        std::cout << "rt geometry tests passed\n";
    }
    return ok ? 0 : 1;
}
