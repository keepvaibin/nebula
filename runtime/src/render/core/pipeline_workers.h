// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// How many workers compile the pipelines (Pipelines::initialize), and how a build that failed for lack of memory is
// handled: the one place for the rules and their numbers.

#include <algorithm>
#include <chrono>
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

// On a phone in play at most this many workers build (the first ones, at the lowest priority): more of them heat the two
// fast cores and take them from the game. All of them while loading, warming up, or while a draw or the tracer's start
// waits; and any of them takes a job a draw has missed (urgent), so that one waits no longer than before.
#if defined(__ANDROID__)
inline constexpr bool kPipelinePhone = true;
#else
inline constexpr bool kPipelinePhone = false;
#endif
inline constexpr unsigned kPipelinePlayWorkers = 2u;
[[nodiscard]] constexpr bool pipeline_worker_may_take(bool phone, unsigned worker, bool in_play, bool urgent_next) noexcept {
    return !phone || !in_play || urgent_next || worker < kPipelinePlayWorkers;
}

// A build the driver refused for lack of memory (E_OUTOFMEMORY, VK_ERROR_OUT_OF_HOST/DEVICE_MEMORY, a Metal state
// with no error or ENOMEM) is not refused for the session: no worker starts a build for kPipelineMemoryWaitMs after it
// (the next ones would meet the same memory), and the form is asked again, by a worker after the wait and by a draw
// that needs it once the wait is over, up to kPipelineMemoryTries builds in all. Then it is refused like any other.
inline constexpr unsigned kPipelineMemoryWaitMs = 500u;
inline constexpr unsigned kPipelineMemoryTries = 4u;

// The driver's cache goes to its file while the run goes on: a phone's system, a crash or a cut run ends a game without an exit, and all
// it had compiled was lost. A write is the whole cache (58 MB with ray tracing) and `took` as long as that: a tenth of the time at most.
// On a phone in play it waits longer: a write stalls slow flash in the middle of a stage, and it is also made at a load's
// end, a menu's opening and before the background (request_pipeline_save), and soon when many are unsaved.
inline constexpr std::chrono::seconds kPipelineSaveEvery{2};
inline constexpr std::chrono::seconds kPipelineSaveEveryPhonePlay{45};
inline constexpr std::uint64_t kPipelineSaveMany = 64u;
[[nodiscard]] constexpr bool pipeline_save_due(bool phone, bool in_play, std::uint64_t unsaved, std::chrono::steady_clock::duration since,
                                               std::chrono::steady_clock::duration took) noexcept {
    const std::chrono::steady_clock::duration every =
        phone && in_play && unsaved < kPipelineSaveMany ? kPipelineSaveEveryPhonePlay : kPipelineSaveEvery;
    return unsaved != 0u && since >= std::max(every, took * 10);
}

// Whether play begins at this picture: the first with a scene in it, and on a device made after a loss (`restored`) not before
// its set is made (`set_made`). No load waits for that set, and from play on a draw that misses its pipeline is left out: a
// draw that came into the view 0.3 s after a restore was missing from the picture while its pipeline stood in the queue.
// Until then it waits for its own pipeline, put at the queue's front.
[[nodiscard]] constexpr bool play_begins(bool scene_drawn, bool restored, bool set_made) noexcept {
    return scene_drawn && (!restored || set_made);
}

}  // namespace galaxy::render::core
