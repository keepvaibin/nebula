// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The render thread's waits for the display, told apart from its work.
#include <atomic>
#include <cstdint>

#include "galaxy/platform_time.h"

namespace galaxy::render {

// The render thread's time asleep for the display (ticks since the start): its pacer, the swap chain's next image and the present, each held in
// a DisplayWait. No work of its own: the schedule's arbiter reads a picture's time without it (OwnWork). With a limit of 60 the present holds
// a picture that took 2 ms for the 14 that are left of its slot; counted as work, every picture looked close to its slot, the budget of the
// GPU's time fell to half of the slot within three seconds and far scenery, and dynamic resolution's size, with it.
inline std::atomic<std::uint64_t> g_display_wait_ticks{0u};

class DisplayWait {
public:
    DisplayWait() noexcept : from_(::galaxy::qpc_now()) {}
    ~DisplayWait() {
        const std::int64_t waited = ::galaxy::qpc_now() - from_;
        g_display_wait_ticks.fetch_add(waited > 0 ? static_cast<std::uint64_t>(waited) : 0u, std::memory_order_relaxed);
    }
    DisplayWait(const DisplayWait&) = delete;
    DisplayWait& operator=(const DisplayWait&) = delete;

private:
    std::int64_t from_;
};

// A picture's time on the render thread from here on, without its waits for the display.
class OwnWork {
public:
    OwnWork() noexcept : from_(::galaxy::qpc_now()), waited_(g_display_wait_ticks.load(std::memory_order_relaxed)) {}
    [[nodiscard]] std::uint64_t spent(std::int64_t now) const noexcept {
        const std::int64_t whole = now - from_;
        const auto waited = static_cast<std::int64_t>(g_display_wait_ticks.load(std::memory_order_relaxed) - waited_);
        return whole > waited ? static_cast<std::uint64_t>(whole - waited) : 0u;
    }

private:
    std::int64_t from_;
    std::uint64_t waited_;
};

}  // namespace galaxy::render
