// SPDX-License-Identifier: GPL-3.0-only
// The twelve-pass frame (rt_frame_graph.h): the timeline's order and its queues, every planted fault refused by name,
// the transient heap's plan at 1440p and 4K (the memory it saves is printed), and the plan made real on the stand-in
// back end, whose passes are refused where an image's memory was taken with no aliasing barrier.
#include "galaxy/render/rt/rt_frame_graph.h"
#include "render/rt/rt_backend_fake.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace galaxy::render;
using namespace galaxy::render::rt;

bool expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

bool has(const std::vector<std::string>& why, const char* words) {
    for (const std::string& w : why) {
        if (w.find(words) != std::string::npos) {
            return true;
        }
    }
    return false;
}

std::string joined(const std::vector<std::string>& why) {
    std::string out;
    for (const std::string& w : why) {
        out += "\n  " + w;
    }
    return out;
}

FgTimeline timeline(FgDenoiser denoiser, bool async = true, FgFaults faults = {}) {
    FgOptions o;
    o.denoiser = denoiser;
    o.async = async;
    o.frame_fence = 7u;
    o.faults = faults;
    return build_timeline(o);
}

bool the_sound_timelines_pass() {
    bool ok = true;
    for (const FgDenoiser d : {FgDenoiser::RayReconstruction, FgDenoiser::BuiltIn}) {
        for (const bool async : {true, false}) {
            const FgTimeline t = timeline(d, async);
            const std::vector<std::string> why = validate_timeline(t);
            ok &= expect(why.empty(), std::string("a sound timeline (") + (async ? "async" : "serial") + ") passes:" + joined(why));
        }
    }
    // 13.10's order, read back: Pass 2, the one wait, the top level, the seven traced passes, the denoiser, post.
    const FgTimeline rr = timeline(FgDenoiser::RayReconstruction);
    const FgPass want[] = {FgPass::Visibility, FgPass::AsyncWait, FgPass::Tlas, FgPass::Surface, FgPass::WorldCache, FgPass::RestirDirect,
                           FgPass::UnifiedPath, FgPass::WaterWalk, FgPass::Volume, FgPass::Finish16, FgPass::DlssRr, FgPass::Post};
    ok &= expect(rr.graphics.size() == std::size(want), "twelve graphics steps under Ray Reconstruction");
    for (std::size_t i = 0; i < std::size(want) && i < rr.graphics.size(); ++i) {
        ok &= expect(rr.graphics[i].pass == want[i], std::string("graphics step ") + std::to_string(i) + " is " + fg_pass_info(want[i]).name);
    }
    ok &= expect(rr.async_steps.size() == 6u && rr.fence_signal == 7u && rr.async_steps.back().fence == 7u && rr.graphics[1].fence == 7u,
                 "six compute steps; the last signals the frame's value and the wait waits for it");
    for (const FgStep& s : rr.async_steps) {
        ok &= expect(s.beside == 0u, std::string(fg_pass_info(s.pass).name) + " overlaps Pass 2");
    }
    const FgTimeline builtin = timeline(FgDenoiser::BuiltIn);
    ok &= expect(builtin.graphics.size() == 16u && builtin.graphics[10].pass == FgPass::DenoiseTemporal &&
                     builtin.graphics[11].pass == FgPass::DenoiseVariance && builtin.graphics[14].pass == FgPass::DenoiseAtrous2,
                 "the built-in denoiser: temporal, variance, three a-trous, then post");
    // The budgets: rows 1-10 are the worst scene's traced part, 2.96 ms.
    float traced = 0.0f;
    for (std::size_t i = 0; i < kFgPassCount; ++i) {
        const FgPassInfo& info = fg_pass_info(static_cast<FgPass>(i));
        traced += info.timeline >= 1u && info.timeline <= 10u ? info.budget_ms : 0.0f;
    }
    ok &= expect(std::fabs(traced - 2.96f) < 0.005f, "rows 1-10 sum to 13.10's 2.96 ms (" + std::to_string(traced) + ")");
    return ok;
}

// Planted fault 1: async beside the denoiser, beside rays, no wait before the top level, the wait after it, both denoisers.
bool the_planted_timeline_faults_are_refused() {
    bool ok = true;
    for (const FgDenoiser d : {FgDenoiser::RayReconstruction, FgDenoiser::BuiltIn}) {
        FgFaults f;
        f.async_beside_denoiser = true;
        ok &= expect(has(validate_timeline(timeline(d, true, f)), "beside the denoiser"), "the FFT beside the denoiser is refused");
        f = {};
        f.async_beside_rays = true;
        ok &= expect(has(validate_timeline(timeline(d, true, f)), "beside a ray pass"), "the splats beside the path ray are refused");
        f = {};
        f.drop_async_wait = true;
        ok &= expect(has(validate_timeline(timeline(d, true, f)), "does not wait once"), "no AsyncWait before the top level is refused");
        f = {};
        f.wait_after_tlas = true;
        ok &= expect(has(validate_timeline(timeline(d, true, f)), "after the top-level build"), "the wait after the top level is refused");
    }
    FgFaults f;
    f.both_denoisers = true;
    ok &= expect(has(validate_timeline(timeline(FgDenoiser::RayReconstruction, true, f)), "built-in filters still dispatched"),
                 "the built-in filters under Ray Reconstruction (R8) are refused");
    // A wait for another value than the compute queue signals.
    FgTimeline t = timeline(FgDenoiser::BuiltIn);
    t.graphics[1].fence = 6u;
    ok &= expect(has(validate_timeline(t), "waits for fence value 6"), "a wait for last frame's value is refused");
    // The compute queue out of dependency order: the refits before the displacement they refit.
    t = timeline(FgDenoiser::BuiltIn);
    std::swap(t.async_steps[3], t.async_steps[5]);
    ok &= expect(has(validate_timeline(t), "out of dependency order"), "refits before the displacement are refused");
    return ok;
}

struct Vram {
    std::uint64_t committed = 0u, heap = 0u, own = 0u, saved = 0u;
};

bool the_heap_plans_are_sound(Vram (&report)[2][2]) {
    bool ok = true;
    const std::uint32_t sizes[2][2] = {{2560u, 1440u}, {3840u, 2160u}};
    for (int r = 0; r < 2; ++r) {
        for (int d = 0; d < 2; ++d) {
            const FgDenoiser denoiser = d == 0 ? FgDenoiser::RayReconstruction : FgDenoiser::BuiltIn;
            const FgTimeline t = timeline(denoiser);
            const FgHeapPlan plan = plan_transient_heap(t, sizes[r][0], sizes[r][1]);
            const std::vector<std::string> why = validate_heap_plan(plan, t, sizes[r][0], sizes[r][1]);
            ok &= expect(why.empty(), "a sound heap plan passes:" + joined(why));
            ok &= expect(plan.heap_bytes < plan.committed_bytes - plan.own_bytes, "the heap is smaller than its images committed one by one");
            ok &= expect(!plan.barriers.empty(), "images share memory, each behind an aliasing barrier");
            report[r][d] = {plan.committed_bytes, plan.heap_bytes, plan.own_bytes, plan.saved_bytes()};
            // The serial frame's plan is sound too.
            const FgTimeline serial = timeline(denoiser, false);
            const FgHeapPlan serial_plan = plan_transient_heap(serial, sizes[r][0], sizes[r][1]);
            ok &= expect(validate_heap_plan(serial_plan, serial, sizes[r][0], sizes[r][1]).empty(), "the serial frame's heap plan passes");
        }
    }
    return ok;
}

// Planted fault 1 (heap): two targets of overlapping lives at one offset; an image reusing memory with no barrier.
bool the_planted_heap_faults_are_refused() {
    bool ok = true;
    for (const FgDenoiser d : {FgDenoiser::RayReconstruction, FgDenoiser::BuiltIn}) {
        const FgTimeline t = timeline(d);
        FgFaults f;
        f.alias_overlap = true;
        ok &= expect(has(validate_heap_plan(plan_transient_heap(t, 2560u, 1440u, fg_estimated_footprint, f), t, 2560u, 1440u),
                         "share memory while both are alive"),
                     "two overlapping targets aliased are refused");
        f = {};
        f.drop_alias_barrier = true;
        ok &= expect(has(validate_heap_plan(plan_transient_heap(t, 2560u, 1440u, fg_estimated_footprint, f), t, 2560u, 1440u),
                         "no aliasing barrier"),
                     "memory taken with no aliasing barrier is refused");
    }
    // History in the heap: the next frame would read what another image wrote.
    const FgTimeline t = timeline(FgDenoiser::BuiltIn);
    FgHeapPlan plan = plan_transient_heap(t, 1920u, 1080u);
    plan.placed.push_back(plan.own.front());
    plan.own.erase(plan.own.begin());
    ok &= expect(has(validate_heap_plan(plan, t, 1920u, 1080u), "is history and lies in the transient heap"), "history aliased is refused");
    return ok;
}

// The plan made real on the stand-in: each step's barriers, then passes that write the images born there and read the
// images alive. `faults` plants a fault in the plan; the stand-in counts passes over memory another image took.
std::uint32_t run_frames(FgDenoiser denoiser, FgFaults faults, std::uint32_t frames, bool& made) {
    const fake::ScopedRtOn on;
    Backend backend;
    made = backend.start(nullptr);
    const FgTimeline t = timeline(denoiser);
    const FgHeapPlan plan = plan_transient_heap(t, 640u, 360u, [&](ImageFormat f, std::uint32_t w, std::uint32_t h, std::uint32_t d) {
        const ImageFootprint size = backend.image_footprint(f, w, h, d);
        return FgFootprint{size.bytes, size.alignment};
    }, faults);
    FgTransientHeap heap;
    made = made && heap.make(backend, plan, 640u, 360u);
    if (!made) {
        return ~0u;
    }
    int marker = 0;
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        backend.frame(frame % 2u);
        backend.begin(&marker, frame % 2u, &marker);
        for (std::uint32_t step = 0; step < t.graphics.size(); ++step) {
            heap.begin_step(backend, step);
            PassBinds binds;
            unsigned writes = 0u, reads = 0u;
            for (const FgPlacement& p : plan.placed) {
                if (p.first == step && writes < kPassWrites) {
                    binds.writes[writes++] = heap.image(p.image);
                } else if (p.first < step && step <= p.last && reads < kPassReads) {
                    binds.reads[reads++] = heap.image(p.image);
                }
                if (writes == kPassWrites || reads == kPassReads) {
                    (void)backend.dispatch(RtShader::Surface, binds, 1u, 1u);
                    binds = PassBinds{};
                    writes = reads = 0u;
                }
            }
            (void)backend.dispatch(RtShader::Surface, binds, 1u, 1u);
        }
        backend.end();
    }
    const std::uint32_t faults_seen = fake::log().alias_faults;
    heap.free(backend);
    return faults_seen;
}

bool the_heap_runs_on_the_stand_in() {
    bool ok = true;
    for (const FgDenoiser d : {FgDenoiser::RayReconstruction, FgDenoiser::BuiltIn}) {
        bool made = false;
        const std::uint32_t sound = run_frames(d, {}, 3u, made);
        ok &= expect(made && sound == 0u, "three frames over the sound heap: every pass meets memory its image owns (" +
                                               std::to_string(sound) + " faults)");
        ok &= expect(fake::log().faults == 0u, "and the stand-in counts no fault of any kind");
        FgFaults f;
        f.drop_alias_barrier = true;
        const std::uint32_t planted = run_frames(d, f, 3u, made);
        ok &= expect(made && planted > 0u, "a dropped aliasing barrier: the stand-in refuses the pass over taken memory");
    }
    {
        const fake::ScopedRtOn on;
        Backend backend;
        ok &= expect(backend.start(nullptr), "the stand-in starts");
        const FgTimeline t = timeline(FgDenoiser::BuiltIn);
        const FgHeapPlan plan = plan_transient_heap(t, 640u, 360u);
        FgTransientHeap heap;
        ok &= expect(heap.make(backend, plan, 640u, 360u), "the heap is made");
        const Backend::Live live = backend.live();
        ok &= expect(live.heaps == 1u && live.heap_bytes == plan.heap_bytes, "one heap of the plan's size");
        ok &= expect(fake::log().placed_images == plan.placed.size(), "every transient placed in it");
        ok &= expect(fake::log().images == plan.placed.size() + plan.own.size(), "and the history images made on their own");
        heap.free(backend);
        ok &= expect(backend.live().heaps == 0u && fake::log().faults == 0u, "freed: images first, then the heap");
        fake::log().refuse_heap = true;
        ok &= expect(!heap.make(backend, plan, 640u, 360u) && heap.image(0) == kNoImage, "no memory for the heap: nothing kept");
        // A placed image past the heap's end or misaligned is refused.
        fake::log().refuse_heap = false;
        const std::uint32_t h = backend.make_heap(1u << 20, "test");
        ok &= expect(backend.make_placed_image(h, 1u << 20, ImageFormat::R8, 16u, 16u, "past") == kNoImage, "past the end is refused");
        ok &= expect(backend.make_placed_image(h, 4096u, ImageFormat::R8, 16u, 16u, "odd") == kNoImage, "a misaligned offset is refused");
        backend.free_heap(h);
    }
    // The estimate is the stand-in's footprint.
    {
        const fake::ScopedRtOn on;
        Backend backend;
        ok &= expect(backend.start(nullptr), "the stand-in starts");
        for (const FgImage& image : fg_images()) {
            std::uint32_t w = 0u, h = 0u, d = 1u;
            fg_image_extent(image, 1707u, 960u, w, h, d);
            const ImageFootprint real = backend.image_footprint(image.format, w, h, d);
            const FgFootprint estimate = fg_estimated_footprint(image.format, w, h, d);
            ok &= expect(real.bytes == estimate.bytes && real.alignment == estimate.alignment, std::string(image.name) + "'s footprint");
        }
    }
    return ok;
}

bool the_async_queue_waits_for_its_value() {
    const fake::ScopedRtOn on;
    Backend backend;
    bool ok = expect(backend.start(nullptr), "the stand-in starts");
    ok &= expect(!backend.async_compute() && backend.begin_async(0u) == nullptr, "no async queue: no async commands");
    fake::log().async_queue = true;
    ok &= expect(backend.async_compute() && backend.begin_async(0u) != nullptr, "an async queue: its commands");
    const std::uint64_t value = backend.end_async();
    ok &= expect(value == 1u && fake::log().async_submits == 1u, "submitted, it signals value 1");
    backend.wait_async(nullptr, value);
    ok &= expect(fake::log().async_wait == 1u && fake::log().faults == 0u, "the graphics queue waits for it");
    backend.wait_async(nullptr, value + 1u);
    ok &= expect(fake::log().faults == 1u, "a wait for a value not submitted is a fault");
    return ok;
}

}  // namespace

int main() {
    bool ok = true;
    ok &= the_sound_timelines_pass();
    ok &= the_planted_timeline_faults_are_refused();
    Vram report[2][2]{};
    ok &= the_heap_plans_are_sound(report);
    ok &= the_planted_heap_faults_are_refused();
    ok &= the_heap_runs_on_the_stand_in();
    ok &= the_async_queue_waits_for_its_value();
    const char* rows[2] = {"2560x1440", "3840x2160"};
    const char* denoisers[2] = {"ray-reconstruction", "built-in"};
    for (int r = 0; r < 2; ++r) {
        for (int d = 0; d < 2; ++d) {
            const Vram& v = report[r][d];
            std::printf("vram %s %s: committed %.1f MB, heap %.1f MB + history %.1f MB = %.1f MB, saved %.1f MB (%.0f%%)\n", rows[r],
                        denoisers[d], v.committed / 1048576.0, v.heap / 1048576.0, v.own / 1048576.0, (v.heap + v.own) / 1048576.0,
                        v.saved / 1048576.0, v.committed != 0u ? 100.0 * static_cast<double>(v.saved) / static_cast<double>(v.committed) : 0.0);
        }
    }
    std::cout << (ok ? "rt_frame_graph_tests: all passed\n" : "rt_frame_graph_tests: FAILED\n");
    return ok ? 0 : 1;
}
