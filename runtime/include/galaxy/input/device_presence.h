// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// When a reader of the attached controllers (the button icons, the settings' device list) reads the list again: at once
// when a controller comes or goes (the presence thread and the controller worker count every change the system's device
// notifications bring, controllers_generation), when the last input's device changes, and otherwise once a
// kPresenceRecheckMs (XInput's slots are asked every kXInputProbeMs, Microsoft's guidance for empty slots; a change
// that brings no notification is still seen). The icons of a controller plugged in follow it in the next frame, not up
// to a second later.
#include <cstdint>

namespace galaxy::input {

inline constexpr std::uint64_t kPresenceRecheckMs = 1000u;

// One more for every controller attached or let go, as the presence thread and the worker see it. Windows (the
// controller worker, controller_hid.cpp).
[[nodiscard]] std::uint32_t controllers_generation() noexcept;

struct PresenceWatch {
    bool primed = false;
    std::uint32_t generation = 0u;
    std::uint64_t checked_ms = 0u;
};

// True (and the watch moved on) when the list is to be read again now.
[[nodiscard]] inline bool presence_stale(PresenceWatch& watch, std::uint32_t generation, bool device_changed,
                                         std::uint64_t now_ms) noexcept {
    const bool stale = !watch.primed || device_changed || generation != watch.generation ||
                       now_ms - watch.checked_ms >= kPresenceRecheckMs;
    if (stale) {
        watch.primed = true;
        watch.generation = generation;
        watch.checked_ms = now_ms;
    }
    return stale;
}

}  // namespace galaxy::input
