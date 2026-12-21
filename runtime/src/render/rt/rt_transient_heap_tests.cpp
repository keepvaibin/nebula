// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The transient heap (rt_transient_heap.h) over a frame of images whose lives cross: the packing is sound at 1440p and 4K
// (the memory it saves is printed), each planted fault is refused by name, and the plan made real on the stand-in back
// end, whose passes are refused where an image's memory was taken with no aliasing barrier.
#include "galaxy/render/rt/rt_transient_heap.h"
#include "render/rt/rt_backend_fake.h"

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

// A frame of ten steps: what each image is, its size against the picture's, and the steps it lives over.
struct Life {
    const char* name;
    ImageFormat format;
    bool half;
    std::uint32_t first, last;
};
constexpr Life kFrame[] = {
    {"surface-albedo", ImageFormat::Rgba8, false, 1u, 4u},   {"surface-normal", ImageFormat::Rg16f, false, 1u, 6u},
    {"direct", ImageFormat::Rgba16f, false, 2u, 5u},         {"indirect", ImageFormat::Rgba16f, false, 3u, 7u},
    {"reservoirs", ImageFormat::Rgba32ui, true, 2u, 3u},     {"water-walk", ImageFormat::Rgba16f, false, 5u, 6u},
    {"volume-light", ImageFormat::Rgba16f, true, 6u, 8u},    {"finish", ImageFormat::Rgba16f, false, 7u, 9u},
    {"variance", ImageFormat::R16f, false, 8u, 9u},          {"filter-ping", ImageFormat::Rgba16f, false, 8u, 9u},
};
constexpr std::uint32_t kSteps = 10u;
constexpr Life kKept = {"history", ImageFormat::Rgba16f, false, 0u, kSteps - 1u};

void extent_of(const Life& life, std::uint32_t width, std::uint32_t height, std::uint32_t& w, std::uint32_t& h) {
    w = life.half ? (width + 1u) / 2u : width;
    h = life.half ? (height + 1u) / 2u : height;
}

template <class Footprint>
TransientHeapPlan plan_frame(std::uint32_t width, std::uint32_t height, Footprint footprint, const TransientHeapFaults& faults = {}) {
    std::vector<HeapPlacement> transients, own;
    for (std::uint32_t i = 0; i < std::size(kFrame); ++i) {
        std::uint32_t w = 0u, h = 0u;
        extent_of(kFrame[i], width, height, w, h);
        const ImageFootprint size = footprint(kFrame[i].format, w, h, 1u);
        transients.push_back({i, kFrame[i].first, kFrame[i].last, 0u, size.bytes, size.alignment});
    }
    const ImageFootprint kept = footprint(kKept.format, width, height, 1u);
    own.push_back({static_cast<std::uint32_t>(std::size(kFrame)), kKept.first, kKept.last, 0u, kept.bytes, kept.alignment});
    return pack_transient_heap(std::move(transients), std::move(own), faults);
}

TransientHeapPlan plan_frame(std::uint32_t width, std::uint32_t height, const TransientHeapFaults& faults = {}) {
    return plan_frame(width, height, estimated_footprint, faults);
}

struct Vram {
    std::uint64_t committed = 0u, heap = 0u, own = 0u, saved = 0u;
};

bool the_packings_are_sound(Vram (&report)[2]) {
    bool ok = true;
    const std::uint32_t sizes[2][2] = {{2560u, 1440u}, {3840u, 2160u}};
    for (int r = 0; r < 2; ++r) {
        const TransientHeapPlan plan = plan_frame(sizes[r][0], sizes[r][1]);
        const std::vector<std::string> why = validate_packing(plan);
        ok &= expect(why.empty(), "a sound packing passes:" + joined(why));
        ok &= expect(plan.placed.size() == std::size(kFrame) && plan.own.size() == 1u, "every transient placed, the kept image apart");
        ok &= expect(plan.heap_bytes < plan.committed_bytes - plan.own_bytes, "the heap is smaller than its images committed one by one");
        ok &= expect(!plan.barriers.empty(), "images share memory, each behind an aliasing barrier");
        for (std::size_t i = 1; i < plan.barriers.size(); ++i) {
            ok &= expect(plan.barriers[i - 1].step <= plan.barriers[i].step, "the barriers in step order");
        }
        report[r] = {plan.committed_bytes, plan.heap_bytes, plan.own_bytes, plan.saved_bytes()};
    }
    return ok;
}

// Planted faults: two images of overlapping lives at one offset; an image reusing memory with no barrier.
bool the_planted_faults_are_refused() {
    bool ok = true;
    TransientHeapFaults f;
    f.alias_overlap = true;
    ok &= expect(has(validate_packing(plan_frame(2560u, 1440u, f)), "share memory while both live"), "two living images at one offset are refused");
    f = {};
    f.drop_alias_barrier = true;
    ok &= expect(has(validate_packing(plan_frame(2560u, 1440u, f)), "no aliasing barrier"), "memory taken with no aliasing barrier is refused");
    // A placement moved past the heap's end, and one off its alignment.
    TransientHeapPlan plan = plan_frame(1920u, 1080u);
    plan.placed.front().offset = plan.heap_bytes;
    ok &= expect(has(validate_packing(plan), "not aligned or not inside the heap"), "an image past the heap's end is refused");
    plan = plan_frame(1920u, 1080u);
    plan.placed.front().offset += 256u;
    ok &= expect(has(validate_packing(plan), "not aligned or not inside the heap"), "a misaligned image is refused");
    return ok;
}

// The plan made real on the stand-in: each step's barriers, then passes that write the images born there and read the
// images alive. The stand-in counts passes over memory another image took.
std::uint32_t run_frames(const TransientHeapFaults& faults, std::uint32_t frames, bool& made) {
    const fake::ScopedRtOn on;
    Backend backend;
    made = backend.start(nullptr);
    constexpr std::uint32_t width = 640u, height = 360u;
    const TransientHeapPlan plan = plan_frame(width, height, [&](ImageFormat f, std::uint32_t w, std::uint32_t h, std::uint32_t d) {
        return backend.image_footprint(f, w, h, d);
    }, faults);
    const std::uint32_t heap = backend.make_heap(plan.heap_bytes, "test heap");
    std::vector<std::uint32_t> images(std::size(kFrame), kNoImage);
    made = made && heap != kNoHeap;
    for (const HeapPlacement& p : plan.placed) {
        std::uint32_t w = 0u, h = 0u;
        extent_of(kFrame[p.image], width, height, w, h);
        images[p.image] = made ? backend.make_placed_image(heap, p.offset, kFrame[p.image].format, w, h, kFrame[p.image].name) : kNoImage;
        made = made && images[p.image] != kNoImage;
    }
    if (!made) {
        return ~0u;
    }
    int marker = 0;
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        backend.frame(frame % 2u);
        backend.begin(&marker, frame % 2u, &marker);
        for (std::uint32_t step = 0; step < kSteps; ++step) {
            for (const AliasBarrier& b : plan.barriers) {
                if (b.step == step) {
                    backend.alias(images[b.image]);
                }
            }
            PassBinds binds;
            unsigned writes = 0u, reads = 0u;
            for (const HeapPlacement& p : plan.placed) {
                if (p.first == step && writes < kPassWrites) {
                    binds.writes[writes++] = images[p.image];
                } else if (p.first < step && step <= p.last && reads < kPassReads) {
                    binds.reads[reads++] = images[p.image];
                }
            }
            (void)backend.dispatch(RtShader::Surface, binds, 1u, 1u);
        }
        backend.end();
    }
    const std::uint32_t seen = fake::log().alias_faults;
    for (std::uint32_t image : images) {
        backend.free_image(image);
    }
    backend.free_heap(heap);
    return seen;
}

bool the_heap_runs_on_the_stand_in() {
    bool ok = true;
    bool made = false;
    const std::uint32_t sound = run_frames({}, 3u, made);
    ok &= expect(made && sound == 0u, "three frames over the sound heap: every pass meets memory its image owns (" + std::to_string(sound) + " faults)");
    ok &= expect(fake::log().faults == 0u, "and the stand-in counts no fault of any kind");
    TransientHeapFaults f;
    f.drop_alias_barrier = true;
    const std::uint32_t planted = run_frames(f, 3u, made);
    ok &= expect(made && planted > 0u, "a dropped aliasing barrier: the stand-in refuses the pass over taken memory");
    {
        // One image over the memory of two: both end, a third beside them keeps its own (what Direct3D 12 closes: alias).
        HeapHolders holders;
        ok &= expect(holders.take(1u, 0u, 0u, 64u).empty() && holders.take(2u, 0u, 64u, 64u).empty() && holders.take(3u, 0u, 256u, 64u).empty() &&
                         holders.take(4u, 1u, 0u, 256u).empty(),
                     "images over memory nobody holds end none, and another heap's end none of these");
        const std::vector<std::uint32_t> both = holders.take(5u, 0u, 32u, 64u);
        ok &= expect(both == std::vector<std::uint32_t>{1u, 2u}, "an image over two holders' memory ends both");
        ok &= expect(holders.take(1u, 0u, 0u, 64u) == std::vector<std::uint32_t>{5u}, "the next frame's first takes it back from the last holder");
        holders.forget(1u);
        ok &= expect(holders.take(2u, 0u, 0u, 128u).empty(), "a freed image holds nothing");
    }
    {
        const fake::ScopedRtOn on;
        Backend backend;
        ok &= expect(backend.start(nullptr), "the stand-in starts");
        const std::uint32_t h = backend.make_heap(1u << 20, "test");
        ok &= expect(backend.make_placed_image(h, 1u << 20, ImageFormat::R8, 16u, 16u, "past") == kNoImage, "past the end is refused");
        ok &= expect(backend.make_placed_image(h, 4096u, ImageFormat::R8, 16u, 16u, "odd") == kNoImage, "a misaligned offset is refused");
        backend.free_heap(h);
        fake::log().refuse_heap = true;
        ok &= expect(backend.make_heap(1u << 20, "refused") == kNoHeap, "no memory for the heap: none made");
    }
    // The estimate is the stand-in's footprint.
    {
        const fake::ScopedRtOn on;
        Backend backend;
        ok &= expect(backend.start(nullptr), "the stand-in starts");
        for (const Life& life : kFrame) {
            std::uint32_t w = 0u, h = 0u;
            extent_of(life, 1707u, 960u, w, h);
            const ImageFootprint real = backend.image_footprint(life.format, w, h, 1u);
            const ImageFootprint estimate = estimated_footprint(life.format, w, h, 1u);
            ok &= expect(real.bytes == estimate.bytes && real.alignment == estimate.alignment, std::string(life.name) + "'s footprint");
        }
    }
    return ok;
}

}  // namespace

int main() {
    bool ok = true;
    Vram report[2]{};
    ok &= the_packings_are_sound(report);
    ok &= the_planted_faults_are_refused();
    ok &= the_heap_runs_on_the_stand_in();
    const char* rows[2] = {"2560x1440", "3840x2160"};
    for (int r = 0; r < 2; ++r) {
        const Vram& v = report[r];
        std::printf("vram %s: committed %.1f MB, heap %.1f MB + kept %.1f MB = %.1f MB, saved %.1f MB (%.0f%%)\n", rows[r], v.committed / 1048576.0,
                    v.heap / 1048576.0, v.own / 1048576.0, (v.heap + v.own) / 1048576.0, v.saved / 1048576.0,
                    v.committed != 0u ? 100.0 * static_cast<double>(v.saved) / static_cast<double>(v.committed) : 0.0);
    }
    std::cout << (ok ? "rt_transient_heap_tests: all passed\n" : "rt_transient_heap_tests: FAILED\n");
    return ok ? 0 : 1;
}
