// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Nebula 2.0.0's vblank clock, for the tests only: display_rate_tests.cpp and present_pacing_tests.cpp run it beside
// today's (display_rate.h), to show the fault it had and that a monitor it served well is served the same.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

// The first interval between two wakes was the display's period, whatever it was.
struct OldVblankClock {
    static constexpr std::int64_t kFrequency = 10'000'000;
    std::int64_t vblank = 0, period = 0, last = 0;
    unsigned off_grid = 0;
    struct Wake {
        std::int64_t number = 0, at = 0;
    };
    std::array<Wake, 256> fit{};
    std::size_t count = 0, next = 0;
    std::int64_t number = 0;

    std::int64_t add(std::int64_t periods, std::int64_t at) {
        number += periods;
        fit[next] = {number, at};
        next = (next + 1u) % fit.size();
        count = std::min(count + 1u, fit.size());
        if (count < 32u) return 0;
        const Wake& base = fit[(next + fit.size() - 1u) % fit.size()];
        double sn = 0.0, st = 0.0, snn = 0.0, snt = 0.0;
        for (std::size_t i = 0; i < count; ++i) {
            sn += static_cast<double>(fit[i].number - base.number);
            st += static_cast<double>(fit[i].at - base.at);
        }
        const double n = static_cast<double>(count);
        for (std::size_t i = 0; i < count; ++i) {
            const double dn = static_cast<double>(fit[i].number - base.number) - sn / n;
            snn += dn * dn;
            snt += dn * (static_cast<double>(fit[i].at - base.at) - st / n);
        }
        return snn > 0.0 ? static_cast<std::int64_t>(std::llround(snt / snn)) : 0;
    }
    void start(std::int64_t now, std::int64_t delta) {
        period = delta;
        vblank = now;
        count = next = 0;
        number = 0;
        (void)add(0, now);
    }
    void wake(std::int64_t now) {
        const std::int64_t delta = last != 0 ? now - last : 0;
        last = now;
        if (delta < kFrequency / 1000 || delta > kFrequency / 20) return;
        if (period == 0) return start(now, delta);
        const std::int64_t periods = std::max<std::int64_t>(1, (now - vblank + period / 2) / period);
        const std::int64_t error = now - (vblank + periods * period);
        if (std::llabs(error) > period / 4) {
            if (++off_grid >= 3) {
                off_grid = 0;
                start(now, delta);
            }
            return;
        }
        off_grid = 0;
        vblank += periods * period + error / 8;
        if (const std::int64_t line = add(periods, now); line > 0) {
            period = line;
        } else {
            period += error / (64 * periods);
        }
    }
};
