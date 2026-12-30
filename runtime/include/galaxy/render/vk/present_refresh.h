// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The refresh period the pacing recorder judges a timed swap chain's presents by (pacing_recorder.h displayed): present
// timing's refreshDuration (VK_EXT_present_timing), else the display's rate the window system gives. NVIDIA's Linux driver
// 620.85.02 on KDE's Wayland (a 240 Hz panel) reports every present's time with refreshDuration 0 and refreshInterval 0,
// "not known": its [pace] lines said refresh_ms=0.000 on_time=0, and missed and doubled were never counted. A refresh
// that varies (VRR: present timing's own word, or the presents' proof) is each present's own: 0. Taken out of
// renderer_vk.cpp so a test can run it.
#pragma once

#include <cmath>
#include <cstdint>

namespace galaxy::render::vk {

// `swapchain_qpc`: the swap chain's refresh duration in the runtime's ticks (0: variable or not known); `variable`: the
// display varies its refresh; `display_hz`: the window system's rate for the window's display (0 or less: none);
// `frequency`: the runtime's ticks a second.
[[nodiscard]] inline std::int64_t pacing_refresh_qpc(std::int64_t swapchain_qpc, bool variable, double display_hz,
                                                     std::int64_t frequency) noexcept {
    if (variable) return 0;
    if (swapchain_qpc > 0) return swapchain_qpc;
    if (display_hz <= 1.0 || frequency <= 0) return 0;
    return static_cast<std::int64_t>(std::llround(static_cast<double>(frequency) / display_hz));
}

// The display's refresh interval, from the driver's figure and the period the system states for its vsyncs (Android's
// Choreographer; 0: not known), in the runtime's ticks. A variable-refresh panel's driver may give its base tick instead
// of the interval in use: a 240 Hz LTPO panel says 4.167 ms while it refreshes every 8.333 or 16.667 ms. Where the
// system's period is a whole multiple (two or more) of the driver's, the system's is the interval.
[[nodiscard]] constexpr std::int64_t display_refresh_qpc(std::int64_t driver_qpc, std::int64_t system_qpc) noexcept {
    if (system_qpc <= 0) return driver_qpc;
    if (driver_qpc <= 0) return system_qpc;
    const std::int64_t ticks = (system_qpc + driver_qpc / 2) / driver_qpc;
    const std::int64_t off = system_qpc - ticks * driver_qpc;
    return ticks >= 2 && (off < 0 ? -off : off) <= driver_qpc / 8 ? system_qpc : driver_qpc;
}

}  // namespace galaxy::render::vk
