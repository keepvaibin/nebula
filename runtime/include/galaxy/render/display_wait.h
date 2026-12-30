// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The render thread's waits for the display, told apart from its work.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "galaxy/platform_time.h"

namespace galaxy::render {

// The render thread's time asleep for the display (ticks since the start): its pacer, the low latency's sleep, the swap chain's next image and
// the present, each held in a DisplayWait. No work of its own: the schedule's arbiter reads a picture's time without it (OwnWork). With a limit of 60 the present holds
// a picture that took 2 ms for the 14 that are left of its slot; counted as work, every picture looked close to its slot, the budget of the
// GPU's time fell to half of the slot within three seconds and far scenery, and dynamic resolution's size, with it.
inline std::atomic<std::uint64_t> g_display_wait_ticks{0u};

// A thread's last waits, each by its moments: a step's work begins on the game's thread while this one may still wait for the picture before,
// so the part of a wait inside the step has to be told from the part before it.
class DisplayWaits {
public:
    static constexpr std::size_t kKept = 32u;  // several pictures' of four waits each
    void add(std::int64_t from, std::int64_t to) noexcept {
        if (to > from) spans_[next_++ % kKept] = Span{from, to};
    }
    // The ticks of [from, to] that were waits. A wait holds no other, so none counts twice.
    [[nodiscard]] std::int64_t within(std::int64_t from, std::int64_t to) const noexcept {
        std::int64_t sum = 0;
        for (const Span& span : spans_) {
            sum += std::max<std::int64_t>(0, std::min(to, span.to) - std::max(from, span.from));
        }
        return sum;
    }

private:
    struct Span {
        std::int64_t from = 0;
        std::int64_t to = 0;
    };
    std::array<Span, kKept> spans_{};
    std::size_t next_ = 0u;
};
inline thread_local DisplayWaits t_display_waits;

class DisplayWait {
public:
    DisplayWait() noexcept : from_(::galaxy::qpc_now()) {}
    ~DisplayWait() {
        const std::int64_t now = ::galaxy::qpc_now();
        g_display_wait_ticks.fetch_add(now > from_ ? static_cast<std::uint64_t>(now - from_) : 0u, std::memory_order_relaxed);
        t_display_waits.add(from_, now);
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
