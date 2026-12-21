// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Linux display clock's refresh grid (present_grid_sdl.h), which the frame phase's step slots come from: present
// timing's stamps give it at once, present wait's only after a run of gaps on refreshes, a load's present wait stamps
// never move it, stamps that only follow the presents give none, and with no present for a quarter second it lapses.
#include "present_grid_sdl.h"

#include <cstdint>
#include <cstdio>

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++g_failures;
    }
}

constexpr std::int64_t kMode = 16'666'667;  // 60 Hz
constexpr std::int64_t kStart = 5'000'000'000;

// `count` presents shown on consecutive refreshes from refresh `first`, each `late_ns` after its refresh.
void feed(galaxy::sdl::PresentGrid& grid, int first, int count, bool exact, bool held, std::int64_t late_ns = 0) {
    for (int i = first; i < first + count; ++i) {
        grid.shown(kStart + static_cast<std::int64_t>(i) * kMode + late_ns, kMode, exact, held);
    }
}

std::int64_t at(int refresh) {
    return kStart + static_cast<std::int64_t>(refresh) * kMode;
}

}  // namespace

int main() {
    std::int64_t vsync = 0;
    std::int64_t interval = 0;

    // Present timing's own times: the display's, a grid from the first gaps.
    {
        galaxy::sdl::PresentGrid grid;
        check(!grid.known(at(0), vsync, interval), "no grid before any present");
        feed(grid, 0, 4, true, false);
        check(grid.known(at(3), vsync, interval), "present timing's stamps give the grid at once");
        check(vsync == at(3), "the latest refresh is the latest present's");
        check(interval > kMode - kMode / 50 && interval < kMode + kMode / 50, "the period is the mode's");
        // The step clock held (a load): present timing's times still move the grid.
        feed(grid, 4, 2, true, true);
        check(grid.known(at(5), vsync, interval) && vsync == at(5), "a load's present timing still counts");
        // A quarter second with no present: lapsed; just inside it, still there.
        check(grid.known(at(5) + galaxy::sdl::PresentGrid::kStaleNs, vsync, interval), "kept to a quarter second");
        check(!grid.known(at(5) + galaxy::sdl::PresentGrid::kStaleNs + 1, vsync, interval),
              "no present for past a quarter second: the host's clock runs the steps");
    }

    // Present wait's stamps (a thread that woke): on refreshes, a grid only after a run of judged gaps.
    {
        galaxy::sdl::PresentGrid grid;
        feed(grid, 0, 20, false, false, 120'000);
        check(!grid.known(at(19), vsync, interval), "twenty present waits are not yet a grid");
        feed(grid, 20, 100, false, false, 120'000);
        check(grid.known(at(119) + 120'000, vsync, interval), "a long run of present waits on refreshes gives the grid");
        const std::int64_t before = grid.grid().vsync_ns;
        // A load (the step clock held): present wait's stamps are a pause, even ones close enough to their refresh that
        // the fit would take them.
        for (int i = 120; i < 130; ++i) {
            grid.shown(at(i) + 1'500'000, kMode, false, true);
        }
        check(grid.grid().vsync_ns == before, "a load's present wait stamps never move the grid");
    }

    // Stamps that only follow the presents (spread over the whole refresh, P-363): never a grid.
    {
        galaxy::sdl::PresentGrid grid;
        std::uint32_t seed = 12345u;
        for (int i = 0; i < 400; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const std::int64_t late = static_cast<std::int64_t>(seed >> 8) % kMode;
            grid.shown(at(i) + late, kMode, false, false);
        }
        check(!grid.known(at(399) + kMode, vsync, interval), "stamps anywhere in their refresh give no grid");
    }

    // No mode known: nothing.
    {
        galaxy::sdl::PresentGrid grid;
        for (int i = 0; i < 10; ++i) grid.shown(at(i), 0, true, false);
        check(!grid.known(at(9), vsync, interval), "with no display mode no grid");
    }

    if (g_failures == 0) std::puts("present_grid_sdl: all passed");
    return g_failures == 0 ? 0 : 1;
}
