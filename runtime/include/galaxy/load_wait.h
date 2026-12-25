// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// How long a loaded scene waits for its pipelines (host_main.cpp pipelines_wait), under host_wait_tests.cpp. The
// wait goes on while pipelines are being made, however long they take together: a cold driver cache has taken 57 to 88 s
// for the tracer's passes. It is given up only when none has been made for kLoadStillMost, a driver that never returns
// (the slowest pass alone takes some 20 s; rt_shaders.h kRtStartStillMost is the same rule for a hidden start's hold).
// It was 60 s in all: held to one processor, the first ray traced load ended with passes still compiling. A scene that
// begins beside thousands of compiles drops game time until they are done.
#pragma once

#include <chrono>
#include <cstdint>

namespace galaxy {

inline constexpr std::chrono::milliseconds kLoadStillMost{60000};

class LoadWait {
public:
    using Clock = std::chrono::steady_clock;
    // Asked each step of the load: `left` pipelines still to make, `made` so far in this process (it only grows). True:
    // the load waits. False: it goes on, and the next call begins another load's wait.
    [[nodiscard]] bool waits(std::uint32_t left, std::uint32_t made, Clock::time_point now) noexcept {
        if (!waiting_) {
            waiting_ = true;
            began_ = moved_ = now;
            made_ = made;
        } else if (made != made_) {
            made_ = made;
            moved_ = now;
        }
        waited_ = std::chrono::duration_cast<std::chrono::milliseconds>(now - began_);
        waiting_ = left != 0u && now - moved_ < kLoadStillMost;
        return waiting_;
    }
    // The wait so far, and the whole of it once waits() was false.
    [[nodiscard]] std::chrono::milliseconds waited() const noexcept { return waited_; }

private:
    bool waiting_ = false;
    std::uint32_t made_ = 0u;
    Clock::time_point began_{}, moved_{};
    std::chrono::milliseconds waited_{0};
};

// A start that compiles (its settings' first, or the first after an update or a new driver) shows its preparing screen at once.
// One with everything in the driver's cache only loads it, and so may one whose cache is the system's own, which tells nothing
// (Metal, Direct3D 11): the tracer's passes alone take a fast PC 0.6 s, so the screen flashed by at every start. Its screen
// comes when the loading takes longer than this.
inline constexpr std::chrono::milliseconds kStartLoadQuiet{3000};

// NEBULA_OPTION_PREPARATION while the start waits: 2 with the screen, 1 without it.
[[nodiscard]] constexpr std::uint32_t start_wait_phase(bool compiles, std::chrono::milliseconds waited) noexcept {
    return compiles || waited >= kStartLoadQuiet ? 2u : 1u;
}

}  // namespace galaxy
