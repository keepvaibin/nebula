// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The tracer's transient images in one placed heap (rt_transient_heap.h).
#include "galaxy/render/rt/rt_transient_heap.h"

#include <algorithm>
#include <string>

namespace galaxy::render::rt {

namespace {

std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) noexcept {
    return alignment == 0u ? value : (value + alignment - 1u) / alignment * alignment;
}

bool lives_meet(const HeapPlacement& a, const HeapPlacement& b) noexcept { return !(a.last < b.first || b.last < a.first); }
bool bytes_meet(const HeapPlacement& a, const HeapPlacement& b) noexcept {
    return a.offset < b.offset + b.bytes && b.offset < a.offset + a.bytes;
}

}  // namespace

std::uint32_t texel_bytes(ImageFormat format) noexcept {
    switch (format) {
    case ImageFormat::R8: return 1u;
    case ImageFormat::R16f:
    case ImageFormat::R16ui: return 2u;
    case ImageFormat::Rgba8:
    case ImageFormat::Rg16f:
    case ImageFormat::Rgb10a2:
    case ImageFormat::R32ui: return 4u;
    case ImageFormat::Rgba16f:
    case ImageFormat::Rg32ui:
    case ImageFormat::Rg32f: return 8u;
    case ImageFormat::Rgba32f:
    case ImageFormat::Rgba32ui: return 16u;
    }
    return 4u;
}

ImageFootprint estimated_footprint(ImageFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t depth) noexcept {
    constexpr std::uint64_t kPlacement = 65536u;  // D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT; Vulkan's is at most this
    const std::uint64_t bytes = std::uint64_t{texel_bytes(format)} * width * height * (depth > 1u ? depth : 1u);
    return {align_up(bytes, kPlacement), kPlacement};
}

TransientHeapPlan pack_transient_heap(std::vector<HeapPlacement> transients, std::vector<HeapPlacement> own, const TransientHeapFaults& faults) {
    TransientHeapPlan plan;
    for (const HeapPlacement& p : transients) {
        plan.committed_bytes += align_up(p.bytes, p.alignment);
    }
    for (const HeapPlacement& p : own) {
        plan.committed_bytes += align_up(p.bytes, p.alignment);
        plan.own_bytes += align_up(p.bytes, p.alignment);
    }
    plan.own = std::move(own);
    // Largest first; each at the lowest aligned offset clear of every placed image whose life meets its own.
    std::stable_sort(transients.begin(), transients.end(), [](const HeapPlacement& a, const HeapPlacement& b) { return a.bytes > b.bytes; });
    for (HeapPlacement& p : transients) {
        std::vector<const HeapPlacement*> busy;
        for (const HeapPlacement& q : plan.placed) {
            if (lives_meet(p, q)) {
                busy.push_back(&q);
            }
        }
        std::sort(busy.begin(), busy.end(), [](const HeapPlacement* a, const HeapPlacement* b) { return a->offset < b->offset; });
        std::uint64_t offset = 0u;
        for (const HeapPlacement* q : busy) {
            if (align_up(offset, p.alignment) + p.bytes <= q->offset) {
                break;
            }
            offset = std::max(offset, q->offset + q->bytes);
        }
        p.offset = align_up(offset, p.alignment);
        plan.placed.push_back(p);
        plan.heap_bytes = std::max(plan.heap_bytes, p.offset + p.bytes);
    }
    if (faults.alias_overlap) {
        for (std::size_t a = 0; a < plan.placed.size(); ++a) {
            for (std::size_t b = a + 1u; b < plan.placed.size(); ++b) {
                if (lives_meet(plan.placed[a], plan.placed[b]) && !bytes_meet(plan.placed[a], plan.placed[b])) {
                    plan.placed[b].offset = plan.placed[a].offset;
                    a = b = plan.placed.size();
                }
            }
        }
    }
    // An aliasing barrier before the first step of each image that shares its memory (another held it this frame, or at
    // the frame's start the previous frame's last holders do).
    for (const HeapPlacement& p : plan.placed) {
        if (std::any_of(plan.placed.begin(), plan.placed.end(), [&](const HeapPlacement& q) { return q.image != p.image && bytes_meet(p, q); })) {
            plan.barriers.push_back({p.first, p.image});
        }
    }
    std::stable_sort(plan.barriers.begin(), plan.barriers.end(), [](const AliasBarrier& a, const AliasBarrier& b) { return a.step < b.step; });
    if (faults.drop_alias_barrier && !plan.barriers.empty()) {
        plan.barriers.erase(plan.barriers.begin());
    }
    return plan;
}

std::vector<std::string> validate_packing(const TransientHeapPlan& plan) {
    std::vector<std::string> why;
    const auto say = [&](std::string reason) { why.push_back(std::move(reason)); };
    for (std::size_t a = 0; a < plan.placed.size(); ++a) {
        const HeapPlacement& p = plan.placed[a];
        if (p.alignment == 0u || p.offset % p.alignment != 0u || p.offset + p.bytes > plan.heap_bytes) {
            say("image " + std::to_string(p.image) + " is not aligned or not inside the heap");
        }
        bool shared = false, barrier = false;
        for (std::size_t b = 0; b < plan.placed.size(); ++b) {
            if (a == b || !bytes_meet(p, plan.placed[b])) {
                continue;
            }
            shared = true;
            if (b > a && lives_meet(p, plan.placed[b])) {
                say("images " + std::to_string(p.image) + " and " + std::to_string(plan.placed[b].image) + " share memory while both live");
            }
        }
        for (const AliasBarrier& x : plan.barriers) {
            barrier = barrier || (x.image == p.image && x.step == p.first);
        }
        if (shared && !barrier) {
            say("image " + std::to_string(p.image) + " takes memory another image held with no aliasing barrier before its first step");
        }
    }
    return why;
}

const std::vector<std::uint32_t>& HeapHolders::take(std::uint32_t image, std::uint32_t heap, std::uint64_t offset, std::uint64_t bytes) {
    ended_.clear();
    std::erase_if(held_, [&](const Held& held) {
        if (held.image == image) {
            return true;
        }
        if (held.heap != heap || held.offset >= offset + bytes || offset >= held.offset + held.bytes) {
            return false;
        }
        ended_.push_back(held.image);
        return true;
    });
    held_.push_back({image, heap, offset, bytes});
    return ended_;
}

void HeapHolders::forget(std::uint32_t image) noexcept {
    std::erase_if(held_, [image](const Held& held) { return held.image == image; });
}

}  // namespace galaxy::render::rt
