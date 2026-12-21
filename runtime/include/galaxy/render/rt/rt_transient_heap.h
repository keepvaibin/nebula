// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The tracer's transient images in one placed heap (audit 05 section 8): core/rt_walk.cpp names each image's life in its
// own pass steps and its footprint, and pack_transient_heap gives each an offset such that two images whose lives meet
// never share a byte. Where an image takes memory another held earlier, an aliasing barrier before its first step ends
// the first and begins the second. Images read again next frame are kept apart: they keep memory of their own.

#include "galaxy/render/rt/rt_backend.h"

#include <cstdint>
#include <string>
#include <vector>

namespace galaxy::render::rt {

struct HeapPlacement {
    std::uint32_t image = 0u;       // the caller's index
    std::uint32_t first = 0u;       // its life, in the caller's steps (inclusive)
    std::uint32_t last = 0u;
    std::uint64_t offset = 0u;      // in the heap
    std::uint64_t bytes = 0u;
    std::uint64_t alignment = 0u;
};
// Before step `step`, `image` takes memory other images held, earlier in the frame or at the end of the last one
// (Backend::alias).
struct AliasBarrier {
    std::uint32_t step = 0u;
    std::uint32_t image = 0u;
};

// Who holds a heap's memory while the frame is recorded: an image taking its part ends every image that held any of it.
class HeapHolders {
public:
    // The images ended, valid until the next call.
    [[nodiscard]] const std::vector<std::uint32_t>& take(std::uint32_t image, std::uint32_t heap, std::uint64_t offset, std::uint64_t bytes);
    void forget(std::uint32_t image) noexcept;  // freed

private:
    struct Held {
        std::uint32_t image = 0u, heap = 0u;
        std::uint64_t offset = 0u, bytes = 0u;
    };
    std::vector<Held> held_;
    std::vector<std::uint32_t> ended_;
};
struct TransientHeapPlan {
    std::uint64_t heap_bytes = 0u;            // the one placed heap
    std::vector<HeapPlacement> placed;        // the transients in it
    std::vector<HeapPlacement> own;           // the kept images, committed each on its own
    std::vector<AliasBarrier> barriers;       // in step order
    std::uint64_t committed_bytes = 0u;       // what the same images take committed one by one
    std::uint64_t own_bytes = 0u;             // the kept images' memory
    [[nodiscard]] std::uint64_t total_bytes() const noexcept { return heap_bytes + own_bytes; }
    [[nodiscard]] std::uint64_t saved_bytes() const noexcept { return committed_bytes - total_bytes(); }
};

// Planted faults for the tests (never set in the engine).
struct TransientHeapFaults {
    bool alias_overlap = false;        // two images of overlapping lives at one offset
    bool drop_alias_barrier = false;   // an image reuses memory with no aliasing barrier
};

// Offsets by size, largest first, each at the lowest aligned offset that overlaps no placed image whose life meets its
// own; an aliasing barrier before each image's first step from the image that held its memory last (this frame's, or the
// previous frame's last holder at the frame's start). `own` is kept apart.
[[nodiscard]] TransientHeapPlan pack_transient_heap(std::vector<HeapPlacement> transients, std::vector<HeapPlacement> own,
                                                    const TransientHeapFaults& faults = {});
// The packing's invariants (empty: sound): every placed image inside the heap and aligned; no two whose lives meet share a
// byte; every image whose memory another holds too has an aliasing barrier at its first step.
[[nodiscard]] std::vector<std::string> validate_packing(const TransientHeapPlan& plan);

// The portable estimate both APIs meet or beat for UAV textures: texel bytes rounded up to 64 KiB, aligned to 64 KiB.
[[nodiscard]] ImageFootprint estimated_footprint(ImageFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t depth) noexcept;
[[nodiscard]] std::uint32_t texel_bytes(ImageFormat format) noexcept;

}  // namespace galaxy::render::rt
