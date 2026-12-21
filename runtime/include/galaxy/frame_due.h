// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The game's frame wait keeps its due moments on the runtime's own clock (platform_time.h qpc_now), in nanoseconds, from
// its first reading to its last. No std::chrono::steady_clock value ever enters it: on Apple steady_clock is
// CLOCK_MONOTONIC_RAW, which goes on counting while the Mac sleeps, and qpc_now() is CLOCK_UPTIME_RAW, which stops; a
// moment taken from one and read on the other is hours off on a Mac that has slept, and the frame wait slept that long
// (the 2.0.0 beta's Mac start that never reached its title). Where the clocks are the same (Windows, Linux, Android) it
// made no difference, which is why it was never seen there.
#pragma once

#include <algorithm>
#include <cstdint>

namespace galaxy {

class FrameDue {
public:
    // How far ahead a due moment may be, in the frame periods it lies ahead, and at least this long. The next frame is one
    // period ahead of the last (a display's phase correction adds less than a refresh), so a healthy wait is never more
    // than a period or two; 250 ms is a game at 4 frames a second. Anything further is a fault of the clock, not a wait.
    static constexpr std::int64_t kMostFrames = 8;
    static constexpr std::int64_t kMostNs = 250'000'000;
    // The shortest period a frame is waited for: a thousand frames a second. A period of 0 or less (a fault of the
    // caller's) would leave every frame due at once, the steps run back to back without end; it waits this long.
    static constexpr std::int64_t kLeastPeriodNs = 1'000'000;
    [[nodiscard]] static constexpr std::int64_t period_of(std::int64_t period_ns) noexcept {
        return period_ns > kLeastPeriodNs ? period_ns : kLeastPeriodNs;
    }

    // The moment the next frame is due, from `now_ns` (the runtime's clock in nanoseconds) and the period that holds now.
    // `cut` is set when the moment kept was further ahead than allowed: it is then replaced by one period from now, and
    // `ahead_ns` is how far ahead it was (for one log line).
    struct Due {
        std::int64_t ns = 0;
        bool cut = false;
        std::int64_t ahead_ns = 0;
    };

    [[nodiscard]] Due due(std::int64_t now_ns, std::int64_t period_ns) noexcept {
        period_ns = period_of(period_ns);
        if (!started_) {
            next_ns_ = now_ns + period_ns;
            started_ = true;
        }
        const std::int64_t ahead = next_ns_ - now_ns;
        if (ahead > std::max(kMostFrames * period_ns, kMostNs)) {
            next_ns_ = now_ns + period_ns;
            return {next_ns_, true, ahead};
        }
        return {next_ns_, false, ahead};
    }

    // How far behind its due moments the step clock may fall and still run the steps it missed, back to back: a quarter
    // second, 15 steps. A late wake-up within it keeps the due moments, so the game's time keeps to the wall clock's
    // (P-274). Further behind is a load or a stall: those steps are dropped and the clock starts again from now.
    static constexpr std::int64_t kCatchUpNs = 250'000'000;

    // How far behind the clock may fall and run what it missed back to back now: kCatchUpNs in play; one step while the
    // screen is covered or a scene loads (render/present_clock.h lead_covered() == 1, G10.13). There the picture holds
    // while the game waits (a load's slice, the new scene's first frame), and the steps it missed are dropped: the game
    // takes up from the moment its picture can show again, so no run of steps back to back follows the black.
    [[nodiscard]] static constexpr std::int64_t catch_up_limit(bool covered, std::int64_t period_ns) noexcept {
        return covered ? period_of(period_ns) : kCatchUpNs;
    }

    // The wait ended at `now_ns`: the next frame is one period after the one just due (catch_up). Returns the time
    // dropped, 0 when none.
    [[nodiscard]] std::int64_t waited(std::int64_t now_ns, std::int64_t period_ns,
                                      std::int64_t limit_ns = kCatchUpNs) noexcept {
        next_ns_ += period_of(period_ns);
        return catch_up(now_ns, period_ns, limit_ns);
    }

    // The next frame kept due at its moment, even past (the steps missed then run back to back), unless the clock is
    // more than `limit_ns` (catch_up_limit) behind `now_ns`: it is then one period from now. Returns the time dropped, 0
    // when none.
    [[nodiscard]] std::int64_t catch_up(std::int64_t now_ns, std::int64_t period_ns,
                                        std::int64_t limit_ns = kCatchUpNs) noexcept {
        const std::int64_t behind = now_ns - next_ns_;
        if (behind <= std::max<std::int64_t>(0, limit_ns)) return 0;
        next_ns_ = now_ns + period_of(period_ns);
        return behind;
    }

    // The next frame at a moment chosen by the caller (a display's own vsync, a phase correction): in the runtime's clock.
    void set_next(std::int64_t next_ns) noexcept {
        next_ns_ = next_ns;
        started_ = true;
    }

    // The moment now kept: one period after the wake-up from a suspension, or the display's frame.
    [[nodiscard]] std::int64_t next() const noexcept { return next_ns_; }

private:
    std::int64_t next_ns_ = 0;
    bool started_ = false;
};

}  // namespace galaxy
