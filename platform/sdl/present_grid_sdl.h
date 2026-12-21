// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Linux display clock's refresh grid (display_clock.cpp, I-005). No vsync callback reaches an application on Linux,
// so the grid comes from the presents the Vulkan renderer saw complete: present wait's return, or present timing's own
// time (`exact`). PresentStampFit fits them to the display mode's period and the grid takes the fit with its period
// stated, so the step slots come as on Android, and the step's start is held into its slot (SlotPhase, host_main.cpp):
// the frame phase. A present wait's stamp taken while the step clock is held (a load, a covered screen) is a pause, not
// judged; present timing's times are the display's even then. Stamps that do not sit on refreshes give no grid, and
// with no present seen for kStaleNs the grid has lapsed: the host's own clock runs the steps. The caller holds its own
// lock.
#pragma once

#include "galaxy/vsync_grid.h"

#include <cstdint>

namespace galaxy::sdl {

class PresentGrid {
public:
    // No present seen for this long (out of sight, a renderer without present wait or present timing): no grid.
    static constexpr std::int64_t kStaleNs = 250'000'000;

    // A present seen shown at `stamp_ns`, the display mode's period `mode_period_ns` (0: not known), `held`: the game's
    // step clock is held.
    void shown(std::int64_t stamp_ns, std::int64_t mode_period_ns, bool exact, bool held) noexcept {
        fit_.mode(mode_period_ns);
        if (!exact && held) {
            fit_.pause(stamp_ns, exact);
            return;
        }
        if (fit_.note(stamp_ns, exact) && fit_.interval_ns > 0 && fit_.on_refreshes()) {
            grid_.note(fit_.vsync_ns, fit_.interval_ns);
        }
    }

    // The grid the step slots are taken from (VsyncGrid::next_slot).
    [[nodiscard]] const galaxy::VsyncGrid& grid() const noexcept { return grid_; }

    // The latest refresh and the period, while the presents keep coming (the latest within kStaleNs of `now_ns`).
    [[nodiscard]] bool known(std::int64_t now_ns, std::int64_t& vsync_ns, std::int64_t& interval_ns) const noexcept {
        vsync_ns = grid_.vsync_ns;
        interval_ns = grid_.interval_ns;
        return vsync_ns != 0 && interval_ns != 0 && now_ns - vsync_ns <= kStaleNs;
    }

private:
    galaxy::PresentStampFit fit_;
    galaxy::VsyncGrid grid_;
};

}  // namespace galaxy::sdl
