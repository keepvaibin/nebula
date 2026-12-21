// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The planted pacing fault of --diagnostics pace-fault, for the pace checks' own proof (tools/gate/pace.py): one render
// thread sleep every kPaceFaultEverySeconds seconds, kPaceFaultRefreshes refreshes of the display long at the rate the
// display runs at when it fires (G10.5m: 66.7 ms at 60 Hz, 33.3 ms at 120 Hz), so a firing is longer than the queue
// holds at either rate. This is when it fires and for how long; render_core.cpp sleeps and logs it.
#pragma once

#include <cmath>
#include <cstdint>

namespace galaxy {

inline constexpr int kPaceFaultEverySeconds = 2;
inline constexpr int kPaceFaultRefreshes = 4;
inline constexpr double kPaceFaultUnknownHz = 60.0;  // a display whose rate nothing tells

struct PaceFaultFiring {
    std::uint32_t number = 0;       // 1 for the run's first; 0: nothing is due
    double refresh_hz = 0.0;        // the rate the sleep is scaled to
    std::int64_t sleep_ns = 0;
};

class PaceFaultPlant {
public:
    // The firing due at `now` (a clock of `frequency` ticks a second) on a display of `refresh_hz` Hz; number 0 when
    // none is. The first call arms it: the first firing is kPaceFaultEverySeconds later, each next one that long after the
    // one before was taken.
    PaceFaultFiring take(std::int64_t now, std::int64_t frequency, double refresh_hz) noexcept {
        if (due_ == 0) {
            due_ = now + kPaceFaultEverySeconds * frequency;
            return {};
        }
        if (now < due_) {
            return {};
        }
        due_ = now + kPaceFaultEverySeconds * frequency;
        const double hz = refresh_hz > 1.0 ? refresh_hz : kPaceFaultUnknownHz;
        return {++fired_, hz, std::llround(kPaceFaultRefreshes * 1e9 / hz)};
    }

    std::uint32_t fired() const noexcept { return fired_; }

private:
    std::int64_t due_ = 0;
    std::uint32_t fired_ = 0;
};

}  // namespace galaxy
