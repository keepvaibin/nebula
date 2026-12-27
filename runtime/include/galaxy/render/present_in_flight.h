// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

// How many pictures a FIFO swap chain has in flight where the render thread holds its presents by present wait
// (renderer_vk.cpp present): with a depth of n, the next picture is queued once the n-th last one queued is shown. One
// while that keeps each present within its period of the one before; more, up to kMost, while it does not.
//
// Present wait returns when a picture is shown, not when the compositor takes it (Direct3D's frame latency object).
// Where the compositor's deadline and the GPU's work put a picture on the display more than a refresh after its
// present, one in flight leaves a refresh empty between pictures: on KDE Plasma's Wayland at 60 Hz (Intel's and
// NVIDIA's drivers) each picture was shown 31 to 33 ms after its present, 30 pictures a second for 60 steps, and the
// display clock dropped the steps left behind: the game ran at half speed (P-363). At 240 Hz the same latency fits the
// 16.7 ms period. NVIDIA's pictures, carried to the Intel GPU's panel (PRIME) and scaled by the compositor to a 2560 x
// 1440 mode at 59.96 Hz, took about 40 ms: 45 a second with two in flight, 60 with three. Each picture more in flight
// holds the frame rate for a period's more latency.
//
// Judged by the pictures' cadence, not their latency (a picture queued deeper waits longer behind the ones before it,
// at any rate): a wait that blocked and still let the present come later than the present period after the one before
// it (an eighth of one's leeway; the period the pacer held it to, where longer) cost a refresh. kLate of the last
// kJudged such judgements and the depth goes up by one, judged again from there. A present that came late after a wait
// that did not block was late for its own work (the game's, the GPU's): no knowing. The depth is the swap chain's: a
// new one (a resize, another display mode) starts at one.
//
// A picture on the interpolation's slot clock waits for the one before the last (back). Such waits are judged as well,
// against waits as deep: where pictures take more than two refreshes to the display they held 165 pictures a second at
// 110, and nothing answered. And every wait is judged, one for a late frame shown at once (FIFO relaxed) too: where the
// system composes the window such a frame waits for its refresh like the others, so at half the rate every present was
// a late one, no wait was judged, and the rate stayed at half.
namespace galaxy::render {

class PresentsInFlight {
public:
    static constexpr unsigned kMost = 3u;
    static constexpr unsigned kJudged = 16u;
    static constexpr unsigned kLate = 8u;

    // How many presents back the next picture waits: depth(), and at least two for a picture on the slot clock where no
    // display model paces the queue (`queue`, RendererVk::present_queue: the pictures the display's reports keep queued).
    [[nodiscard]] unsigned back(bool slot_clock, unsigned queue) const noexcept {
        return std::max(depth_, slot_clock && queue == 0u ? 2u : 1u);
    }

    // A wait for the present `back` back (0: depth() back) that returned with it shown, `interval_ns` after the call of
    // the present before this one; `blocked`: the wait waited; `period_ns`: the present period; `work_ns`: the GPU's
    // time for a picture. Slower than the period, it is what a wait deeper than the depth held is judged against: more
    // in flight would not make those pictures come sooner, only older.
    void waited(std::int64_t interval_ns, std::int64_t period_ns, bool blocked, unsigned back = 0u,
                std::int64_t work_ns = 0) noexcept {
        back = std::max(back, depth_);
        if (back >= kMost || period_ns <= 0) {
            return;
        }
        if (back > depth_) {
            period_ns = std::max(period_ns, work_ns);
        }
        const bool late = interval_ns > period_ns + period_ns / 8;
        if (late && !blocked) {
            return;  // late for its own work: no knowing
        }
        std::uint32_t& history = history_[back - 1u];
        history = ((history << 1u) | (late ? 1u : 0u)) & ((1u << kJudged) - 1u);
        unsigned count = 0u;
        for (std::uint32_t bits = history; bits != 0u; bits &= bits - 1u) ++count;
        if (count >= kLate) {
            depth_ = back + 1u;
            history_ = {};
        }
    }

    // The pictures in flight: the next is queued once the depth()-th last one queued is shown.
    [[nodiscard]] unsigned depth() const noexcept { return depth_; }

    void reset() noexcept { *this = PresentsInFlight{}; }

private:
    // The last kJudged judged waits for the present one back and two back, one bit each (1: late).
    std::array<std::uint32_t, kMost - 1u> history_{};
    unsigned depth_ = 1u;
};

}  // namespace galaxy::render
