// SPDX-FileCopyrightText: 2026 keepvaibin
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

// The newest picture's rule holds a picture back only after a present that held the render thread (the case above: each
// present waited 33 ms, two steps). A present that held it k steps' time (rounded) lets the rule leave at most k - 1
// pictures (three at most) before the next present, each within two steps of that present's return; one that held it
// under a step and a half lets none. So a render thread slower than the steps (a traced frame of 60 ms, a slow card)
// presents every picture it makes: with no such bound a newer present was queued behind each picture whenever the walk
// took longer than a step, and none was presented again (the window kept its first picture on an Arc laptop's Mesa
// while tracing, and the load's black from the first stage on with an RTX 4070 laptop's). Ticks of any one clock.
class NewestPictureHold {
public:
    // A present handed over at `handed` returned at `returned`; `step`: a game step's time.
    constexpr void presented(std::int64_t handed, std::int64_t returned, std::int64_t step) noexcept {
        returned_ = returned;
        const std::int64_t held = returned - handed;
        const std::int64_t steps = step > 0 && held > 0 ? (held + step / 2) / step : 0;
        leaves_ = steps > 1 ? static_cast<std::uint32_t>(steps - 1 < kMostLeft ? steps - 1 : kMostLeft) : 0u;
    }
    // Whether a picture with a newer present queued behind it (present_left_for_newer) is left at `now`: each picture
    // left takes one from the last present's allowance.
    [[nodiscard]] constexpr bool may_leave(std::int64_t now, std::int64_t step) noexcept {
        if (leaves_ == 0u || step <= 0 || now - returned_ >= 2 * step) {
            return false;
        }
        --leaves_;
        return true;
    }
    [[nodiscard]] constexpr std::uint32_t allowance() const noexcept { return leaves_; }

private:
    static constexpr std::int64_t kMostLeft = 3;
    std::int64_t returned_ = 0;
    std::uint32_t leaves_ = 0u;
};

// A card slower than the steps: the game keeps its 60 steps a second and the pictures come at the card's rate. Were
// every list drawn, the steps would wait for the pictures (queue_place) and the game would run in slow motion, a quarter
// second behind and then short of the steps it drops. A list goes undrawn when a newer one that shows waits behind it
// and its own step is over two steps past due, which a render thread that keeps up never is. Whatever made it late
// (the card, the walk, a hitch), the next list drawn is then the newest, not the oldest. At least one list in kMostLeft
// + 1 is drawn, so a card that draws no list in time still shows pictures.
class LateLists {
public:
    // `newer`: a newer list that shows waits; `due`: the moment this list's step was due, 0: not known; `step`: a game
    // step's time. Ticks of any one clock.
    [[nodiscard]] constexpr bool may_leave(bool newer, std::int64_t due, std::int64_t now, std::int64_t step) noexcept {
        if (!newer || due == 0 || step <= 0 || now - due <= kLateSteps * step || left_ >= kMostLeft) {
            left_ = 0u;
            return false;
        }
        ++left_;
        return true;
    }

private:
    static constexpr std::int64_t kLateSteps = 2;
    static constexpr std::uint32_t kMostLeft = 5u;  // ten pictures a second at the game's 60 steps
    std::uint32_t left_ = 0u;
};

// A picture that missed its refresh, on a display of a fixed refresh the steps are locked to with VSync: the next is handed
// over while it still waits, and as each step makes one picture and each refresh takes one, the queue never empties again.
// Every picture is then shown a refresh late for good, its present waiting for the refresh before. A step clock that moves
// its steps earlier across a refresh leaves one the same way. Once kHeldSteps steps in a row waited so, the next step's
// picture is left undrawn: the display shows the waiting one in its place, and the pictures after it have an empty queue.
// kTries at most while the steps stay at their place: a display or a driver that waits at every present loses no more. One
// more every kAgainSteps steps once kClearSteps steps in a row waited for nothing, and all of them after kClearSteps steps
// that were not at their place (a load, the phase lost or on its way): what waits then is another picture. The render
// thread's.
class LockedBacklog {
public:
    // A picture was presented with `waited` of the time from its step to its hand-over asleep for the display (the end of
    // the wait for the picture before). Ticks of any one clock. Only of a step at its place.
    constexpr void presented(std::int64_t waited, std::int64_t step) noexcept {
        away_ = 0u;
        if (waited * kLeastPart < step) {
            held_ = 0u;
            helped_ = helped_ || ++clear_ >= kClearSteps;
        } else {
            clear_ = 0u;
            ++held_;
        }
        if (tries_ < kTries && helped_ && ++since_ >= kAgainSteps) {
            since_ = 0u;
            ++tries_;
        }
    }
    // A step that is not locked to the display, not at its place yet, or a load's: its waits say nothing.
    constexpr void unlocked() noexcept {
        held_ = 0u;
        clear_ = 0u;
        if (away_ < kClearSteps && ++away_ == kClearSteps) {
            tries_ = kTries;
            since_ = 0u;
        }
    }
    [[nodiscard]] constexpr bool may_leave() noexcept {
        if (tries_ == 0u || held_ < kHeldSteps) return false;
        --tries_;
        held_ = 0u;
        clear_ = 0u;
        helped_ = false;
        return true;
    }

private:
    // 1.4 ms of a step at 60: under FramePhase::kMarginNs, which a step whose picture waits for the one before always sleeps
    // up to the refresh, and well over a step's that waits for nothing.
    static constexpr std::int64_t kLeastPart = 12;
    static constexpr std::uint32_t kHeldSteps = 8u;
    static constexpr std::uint32_t kClearSteps = 8u;
    static constexpr std::uint32_t kTries = 4u;
    static constexpr std::uint32_t kAgainSteps = 120u;
    std::uint32_t held_ = 0u;
    std::uint32_t clear_ = 0u;
    std::uint32_t away_ = 0u;
    std::uint32_t since_ = 0u;
    std::uint32_t tries_ = kTries;
    bool helped_ = false;
};

}  // namespace galaxy::render
