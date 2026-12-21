// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// How many workers compile the pipelines (Pipelines::initialize), and how a build that failed for lack of memory is
// handled: the one place for the rules and their numbers.

#include <algorithm>
#include <cstdint>

namespace galaxy::render::core {

// The game's and the render thread's cores. The workers run at the lowest priority, so those two threads take these
// cores from them anyway: a worker for each would add a compile in flight and no compile throughput.
inline constexpr unsigned kPipelineReservedCores = 2u;
// The memory one compile in flight is taken to hold at its peak. The drivers' compilers are closed, so this is a stated
// bound, not a measurement: the forms' DXIL averages about 8 KB (56 MB for 6,706 forms), and an
// optimising compiler's working set for one program is that many times over, tens of MB.
inline constexpr std::uint64_t kPipelineCompileBytes = 64ull << 20u;
// The share of the physical memory free at the start (read once) that the compiles in flight may hold together: the
// game, its textures and the driver's own pools keep the rest.
inline constexpr unsigned kPipelineMemoryShare = 4u;  // a quarter

// Workers for `cores` logical processors and `available` bytes of free physical memory (0: unknown, no memory bound).
// 32 cores with 2 GB free: 8. 32 cores with 8 GB or more free: 30. 4 cores: 2. 2 cores or fewer: 1.
[[nodiscard]] constexpr unsigned pipeline_worker_count(unsigned cores, std::uint64_t available) noexcept {
    std::uint64_t count = cores > kPipelineReservedCores ? cores - kPipelineReservedCores : 1u;
    if (available != 0u) {
        count = std::min<std::uint64_t>(count, available / kPipelineMemoryShare / kPipelineCompileBytes);
    }
    return static_cast<unsigned>(std::max<std::uint64_t>(count, 1u));
}

// A build the driver refused for lack of memory (E_OUTOFMEMORY, VK_ERROR_OUT_OF_HOST/DEVICE_MEMORY, a Metal state
// with no error or ENOMEM) is not refused for the session: no worker starts a build for kPipelineMemoryWaitMs after it
// (the next ones would meet the same memory), and the form is asked again, by a worker after the wait and by a draw
// that needs it once the wait is over, up to kPipelineMemoryTries builds in all. Then it is refused like any other.
inline constexpr unsigned kPipelineMemoryWaitMs = 500u;
inline constexpr unsigned kPipelineMemoryTries = 4u;

// A visibility form (program_table.h aux 5 to 7) is drawn by the tracer's motion pass alone. Whether a worker may only load
// it from the pipeline cache, never compile it (Direct3D 12, where a creation holds every Present: present_gate.h):
//  - with ray tracing not asked for (`wanted` false): the forms kept ready for it (Pipelines::set_vis_spare) are some
//    17,000; compiled on a cold driver cache they held a start with ray tracing off for over 10 s (NEB-N05);
//  - for a start in play (`start_waits`, `in_play`) whose form was not left for a load yet (`left`): the ones the cache
//    lacks are left for the next scene's load, as the tracer's own passes are, and the raster draws until then.
// A draw that waits for its form (`urgent`) is never left without it.
[[nodiscard]] constexpr bool vis_form_from_cache_only(bool vis_form, bool urgent, bool left, bool wanted, bool start_waits,
                                                      bool in_play) noexcept {
    return vis_form && !urgent && (!wanted || (!left && start_waits && in_play));
}

// Whether play begins at this picture: the first with a scene in it, and on a device made after a loss (`restored`) not before
// its set is made (`set_made`). No load waits for that set, and from play on a draw that misses its pipeline is left out: a
// draw that came into the view 0.3 s after a restore was missing from the picture while its pipeline stood in the queue.
// Until then it waits for its own pipeline, put at the queue's front.
[[nodiscard]] constexpr bool play_begins(bool scene_drawn, bool restored, bool set_made) noexcept {
    return scene_drawn && (!restored || set_made);
}

// So few left that a start in play makes them at once, beside the frames, instead of waiting for a load: a millisecond or
// two each, and a Present waits only for the ones in flight. A cache that lacks more holds the start for the next load.
inline constexpr std::uint32_t kVisFormsInPlayMost = 64u;

}  // namespace galaxy::render::core
