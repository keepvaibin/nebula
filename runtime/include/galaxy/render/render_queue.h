// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The game thread's place in the render queue (RenderCore::render_frame). The game runs a bounded number of frames
// ahead of the render thread: up to `depth` lists while the render thread keeps up, and up to `stalled_depth` while one
// piece of its work (a frame's list, an interpolation step, a present) has run for `stall_ns`: a burst of first-use
// textures or pipelines, or a mod's draw.native function that holds the thread. Past that the game waits for a place,
// where its audio thread keeps running. The work clock covers every piece of render-thread work, so the game never
// waits on a thread held outside a frame's list.

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace galaxy::render {

// The steady clock in nanoseconds (the render thread's work clocks).
inline std::uint64_t steady_now_ns() noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct QueuePlace {
    bool take = false;          // a place now
    std::uint64_t until_ns = 0; // otherwise: look again at this moment (steady clock); 0: when woken
};

// `work_started_ns`: when the render thread's current piece of work began (steady clock), 0 between pieces. Between
// pieces the render thread takes the next list soon and wakes the producer; the producer looks again after `stall_ns`
// in case it began a piece that holds it instead.
[[nodiscard]] constexpr QueuePlace queue_place(std::size_t queued, std::size_t depth, std::size_t stalled_depth,
                                               std::uint64_t work_started_ns, std::uint64_t now_ns,
                                               std::uint64_t stall_ns) noexcept {
    if (queued < depth) {
        return {true, 0};
    }
    if (queued >= stalled_depth) {
        return {false, 0};
    }
    if (work_started_ns == 0) {
        return {false, now_ns + stall_ns};
    }
    const std::uint64_t stalled_at = work_started_ns + stall_ns;
    if (now_ns >= stalled_at) {
        return {true, 0};
    }
    return {false, stalled_at};
}

// A chunk queued behind the one the render thread holds, as the newest picture's rule below reads it.
struct QueuedPresent {
    bool present = false;      // it presents: a list whose present was asked, or a present alone
    bool black = false;        // its present shows black, not the newest picture
    bool lost_device = false;  // made for a card that was lost: released, never presented
};

// The newest picture's rule (desktop Linux, P-363): a picture whose present would come before another present already
// queued behind it is not presented; its list is walked all the same (its operations, the pictures' history), and the
// present behind it shows the newest picture made (display_pictures_.latest()): this one or a newer. Each present waits
// for the one as many back as are in flight to be shown (present_in_flight.h), so while a compositor shows fewer
// pictures than the steps make every queued picture took its own wait, and the steps, which wait for the render thread
// to take their lists (queue_place), followed: KWin showed an NVIDIA (PRIME) laptop's pictures 30 a second for 1 to
// 2 s after a scene began on a 59.96 Hz mode, every present wait blocked 33 ms, the steps fell 16.7 ms further behind
// each and a quarter second was dropped, 0 to 5 times a run; once, under X11, 45 steps a second for 12 s. With it the
// steps run on and the pictures shown are the newest. Not with in-between pictures (a sequence presents the newest list
// itself and a step's present feeds its cadence only) nor frame generation (whose presents are the library's), nor
// for a black present (which shows no picture of a list). `presents`, `black`: the held chunk's own present; `queued`:
// the chunks behind it, each read into a QueuedPresent by `read`.
#if defined(__linux__) && !defined(__ANDROID__)
inline constexpr bool kPresentNewestOnly = true;
#else
inline constexpr bool kPresentNewestOnly = false;
#endif

template <typename Range, typename Read>
[[nodiscard]] constexpr bool present_left_for_newer(bool presents, bool black, bool in_between, const Range& queued,
                                                    Read read) noexcept {
    if (!presents || black || in_between) {
        return false;
    }
    for (const auto& chunk : queued) {
        const QueuedPresent behind = read(chunk);
        if (behind.present && !behind.black && !behind.lost_device) {
            return true;
        }
    }
    return false;
}

}  // namespace galaxy::render
