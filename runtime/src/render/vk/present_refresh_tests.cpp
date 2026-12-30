// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The refresh period the pacing recorder judges presents by (galaxy/render/vk/present_refresh.h): the swap chain's own, else the
// window system's rate where present timing says "not known" (NVIDIA 620.85.02 on KDE's Wayland, a 240 Hz panel), never under a
// variable refresh.
#include "galaxy/render/vk/present_refresh.h"

#include <iostream>

namespace {

using galaxy::render::vk::pacing_refresh_qpc;

bool expect(bool condition, const char* message) {
    if (!condition) std::cerr << "FAILED: " << message << '\n';
    return condition;
}

}  // namespace

int main() {
    bool ok = true;
    constexpr std::int64_t kNs = 1'000'000'000;  // a clock of nanoseconds (Linux's runtime clock)
    ok &= expect(pacing_refresh_qpc(0, false, 240.0, kNs) == 4'166'667,
                 "present timing's refreshDuration 0 (not known) on a 240 Hz display: the display's 4.167 ms, not 0");
    ok &= expect(pacing_refresh_qpc(8'333'333, false, 240.0, kNs) == 8'333'333, "the swap chain's own duration comes first");
    ok &= expect(pacing_refresh_qpc(0, true, 240.0, kNs) == 0 && pacing_refresh_qpc(4'166'667, true, 240.0, kNs) == 0,
                 "a variable refresh is each present's own: 0");
    ok &= expect(pacing_refresh_qpc(0, false, 0.0, kNs) == 0 && pacing_refresh_qpc(0, false, 1.0, kNs) == 0,
                 "no rate from the window system: 0, as before");
    ok &= expect(pacing_refresh_qpc(0, false, 75.0, kNs) == 13'333'333, "75 Hz: 13.333 ms (P-363's own example)");
    ok &= expect(pacing_refresh_qpc(0, false, 59.94, 10'000'000) == 166'834, "59.94 Hz on a clock of 10 MHz (Windows' QPC)");
    ok &= expect(pacing_refresh_qpc(0, false, 240.0, 0) == 0, "a clock of no frequency: 0");
    // A 240 Hz LTPO panel's driver says its base tick (4.166667 ms) while the panel refreshes at 120 or 60 Hz.
    using galaxy::render::vk::display_refresh_qpc;
    ok &= expect(display_refresh_qpc(4'166'667, 16'666'667) == 16'666'667 && display_refresh_qpc(4'166'667, 8'333'333) == 8'333'333,
                 "a base tick under the system's period: the system's period is the interval");
    ok &= expect(display_refresh_qpc(33'333'333, 8'333'333) == 33'333'333 && display_refresh_qpc(8'333'333, 8'334'000) == 8'333'333,
                 "a driver's figure at or above the system's stands (choosing the system's is the caller's)");
    ok &= expect(display_refresh_qpc(11'111'111, 16'666'667) == 11'111'111, "no whole number of ticks: the driver's");
    ok &= expect(display_refresh_qpc(0, 16'666'667) == 16'666'667 && display_refresh_qpc(4'166'667, 0) == 4'166'667,
                 "one figure alone: that one");
    if (!ok) return 1;
    std::cout << "present refresh tests passed\n";
    return 0;
}
