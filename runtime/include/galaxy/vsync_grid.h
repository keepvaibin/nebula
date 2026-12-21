// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "galaxy/frame_due.h"
#include "galaxy/step_lock.h"

// The display's vsync grid as the game's frame clock, from the vsync callbacks a platform delivers (Android's
// Choreographer: platform/sdl/display_clock.cpp; Apple's display link: platform/apple/display_clock_apple.mm): the
// latest vsync, the interval between vsyncs, and the frame slots on that grid. Arithmetic on one monotonic nanosecond
// clock; the caller holds its own lock around it. Tested in runtime/src/vsync_grid_tests.cpp.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace galaxy {

struct VsyncGrid {
    std::int64_t vsync_ns = 0;     // the latest vsync; 0 before the first
    std::int64_t interval_ns = 0;  // between vsyncs; 0 until known

    // Bounds of a vsync interval: 500 Hz to 20 Hz. A gap past the longest is the display out of sight or asleep.
    static constexpr std::int64_t kShortest = 2000000;
    static constexpr std::int64_t kLongest = 50000000;

    // A vsync at `vsync`; `stated`: the display's period as the system gives it, or 0. The system's period stands when
    // it gives one. Else each gap is a whole number of intervals (callbacks the platform skipped are no new rate) and
    // the interval follows the gaps, an eighth of each difference; a gap that is no whole number of intervals is the
    // display's new rate, and so are three gaps in a row of the same whole number above one (the rate fell).
    void note(std::int64_t vsync, std::int64_t stated) noexcept {
        if (vsync_ns != 0 && vsync <= vsync_ns) {
            return;  // the same vsync again, or one out of order
        }
        const std::int64_t delta = vsync_ns != 0 ? vsync - vsync_ns : 0;
        vsync_ns = vsync;
        if (stated > 0) {
            interval_ns = stated;
            same_run_ = 0;
            return;
        }
        if (delta < kShortest) {
            return;  // the first vsync, or two callbacks of one vsync
        }
        if (interval_ns == 0) {
            if (delta <= kLongest) {
                interval_ns = delta;
            }
            return;
        }
        const std::int64_t whole = (delta + interval_ns / 2) / interval_ns;
        const std::int64_t error = delta - whole * interval_ns;
        if (whole >= 1 && std::llabs(error) <= interval_ns / 8) {
            if (whole == 1) {
                same_run_ = 0;
                interval_ns += error / 8;
                return;
            }
            same_run_ = whole == same_whole_ ? same_run_ + 1 : 1;
            same_whole_ = whole;
            if (same_run_ >= 3 && delta <= kLongest) {
                interval_ns = delta;
                same_run_ = 0;
                return;
            }
            interval_ns += error / whole / 8;
            return;
        }
        same_run_ = 0;
        if (delta <= kLongest) {
            interval_ns = delta;
        }
    }

    // The frame slot after `last` (0: none yet) for frames `period` apart, at `now`: the first vsync at least one frame
    // period (less half a vsync) after the last slot. A clock that fell behind keeps its slots, as the host's clock keeps
    // its due moments (FrameDue::catch_up, P-274): a slot already past is returned, so the frames it missed run back to
    // back; further behind than `catch_up_ns` (FrameDue::catch_up_limit: a quarter second, a step while the screen is
    // covered; a suspended app, a load) the slots start again from now, and `dropped`, when given, is set to the time
    // dropped. `frame_period`: the period in whole vsyncs. False, and the host's
    // own clock runs the frames, when there is no grid (no vsync yet, or none for a quarter second: out of sight, the
    // display asleep) or the step does not lock to it (galaxy/step_lock.h: `in_between`, in-between pictures on;
    // 59.94, 60, 120 or 240 Hz keep the game on the grid with them off; at 50, 61, 75 or 90 Hz the host's clock runs it;
    // `variable`, a display whose refreshes follow the pictures: never locked, I-007).
    [[nodiscard]] bool next_slot(std::int64_t period, std::int64_t last, std::int64_t now, bool in_between,
                                 bool variable, std::int64_t& slot, std::int64_t& frame_period,
                                 std::int64_t* dropped = nullptr,
                                 std::int64_t catch_up_ns = FrameDue::kCatchUpNs) const noexcept {
        if (vsync_ns == 0 || interval_ns == 0 || now - vsync_ns > 250000000) {
            return false;
        }
        const std::int64_t vsyncs = step_lock_refreshes(period, interval_ns, in_between, variable);
        if (vsyncs == 0) {
            return false;
        }
        std::int64_t earliest = last + period - interval_ns / 2;
        if (last == 0 || earliest < now - catch_up_ns) {
            if (last != 0 && dropped != nullptr) {
                *dropped = now - earliest;
            }
            earliest = now;
        }
        // The first vsync at or after `earliest`, before the latest one while the clock catches up.
        const std::int64_t from = earliest - vsync_ns;
        const std::int64_t steps = from >= 0 ? (from + interval_ns - 1) / interval_ns : -(-from / interval_ns);
        slot = vsync_ns + steps * interval_ns;
        frame_period = vsyncs * interval_ns;
        return true;
    }

private:
    std::int64_t same_whole_ = 0;  // the whole number of intervals the last gaps above one were
    std::int64_t same_run_ = 0;    // how many in a row
};

// The display clock's last slot after a step (the host's frame loop, native/host/host_main.cpp): the vsync the step
// waited for, or, where there was no grid and the host's own clock ran the step, that step's due moment. The grid's next
// slot is one frame period after it. Kept at the last vsync through steps the host's clock ran, a grid back within the
// catch-up limit (a quarter second) found that vsync's next slot already past and returned it at once, and steps the host's
// clock had run were run again: on Linux under X11, where present wait's stamps hold the grid only now and then, the
// game ran 61 to 62 steps a second at 240 Hz (P-363, a CachyOS laptop's panel, Intel's and NVIDIA's drivers).
[[nodiscard]] constexpr std::int64_t display_clock_last(bool on_vsync, std::int64_t vsync_slot, std::int64_t host_due) noexcept {
    return on_vsync ? vsync_slot : host_due;
}

// Whether the game's steps leave the vsync grid to the host's own clock (VsyncGrid::next_slot's `variable`): on a
// variable refresh display, and while the presents' proof holds the presents at its probe rate (`probe_hz` above 1:
// render/variable_refresh.h, galaxy::render::g_refresh_probe_hz), as Direct3D's schedule follows the pacer's clock then
// (RenderCore::ScheduleView::variable_refresh). Locked to a 60 Hz grid while the proof held presents at 48 a second,
// the steps fell behind the pictures and a quarter second of them was dropped in the seconds after each load (P-363,
// KDE Plasma's Wayland on a CachyOS laptop's panel at 60 Hz, Intel's and NVIDIA's drivers).
[[nodiscard]] constexpr bool steps_off_grid(bool variable, double probe_hz) noexcept {
    return variable || probe_hz > 1.0;
}

// A display's refreshes from when its presents completed (Linux, I-005: platform/sdl/display_clock.cpp): the stamps of
// presents the render thread saw complete (present wait) or present timing's own times, fitted to the display mode's
// period. Presents complete on refreshes but not on every one, and a stamp taken by a thread that woke comes after its
// refresh, never before. So each gap between stamps is a whole number of the mode's periods (1 to kMostRefreshes, within
// a quarter period; a stamp off that grid is a late wake and is left out, a longer gap a pause from which the grid
// starts again). The period is the least-squares slope of the last kPoints stamps against their refresh numbers, kept
// within 2 % of the mode's: a wake's delay on one stamp moves it by that delay over the refreshes the points span,
// where the median of single gaps moves by the delay over one. The latest refresh follows the stamps on that period,
// taken at once from a stamp earlier than predicted and an eighth of the way toward a later one (an exact time is
// taken as it is). Arithmetic on one monotonic nanosecond clock; the caller holds its own lock.
// Tested in runtime/src/vsync_grid_tests.cpp.
struct PresentStampFit {
    std::int64_t vsync_ns = 0;     // the latest refresh on the fitted grid; 0 before the first stamp
    std::int64_t interval_ns = 0;  // the fitted period; 0 until the mode's period is known

    static constexpr std::int64_t kMostRefreshes = 16;  // a longer gap: a pause (out of sight, a load)
    static constexpr std::size_t kPoints = 32;          // the stamps the period is fitted over

    // Whether the stamps sit on refreshes: of the last kJudged gaps judged, fewer than kOffMost off the grid; once not,
    // until the last kJudgedBack hold kOffFew or fewer. Stamps that only follow the presents spread over the whole
    // period, and half their gaps fall within a quarter period of the grid by chance: Intel's present wait under X11
    // (Xwayland, KDE Plasma 6.8.4, Mesa 26.3.1) returned anywhere in the 4.17 ms of a 240 Hz refresh (10th to 90th
    // percentile 0.75 to 3.5 ms after the earliest), 38 % of its gaps off the grid; the grid fitted to them moved by a
    // millisecond and more, the steps followed it and the game ran 59.6 to 59.8 steps a second (P-363). Stamps on
    // refreshes here: present timing's, none off; present wait's under Wayland at 60 Hz, none to 3 % off. Without the
    // grid the host's own clock runs the steps (display_clock.cpp).
    //
    // Present wait's stamps (not exact) are held to more. A gap more than an eighth of a period off whole refreshes is
    // loose, and its stamp is left out of the fit as an off one is (one late wake, one loose gap). They give a grid
    // only after kJudgedBack gaps in a row (no pause, no load among them) with kLooseFew or fewer loose, and only where
    // the mode's whole history of them holds no more than that share loose either. The kJudged gaps after the grid is
    // first given are a probation: kProbationLoose loose among them and it is lost. kOffMost loose of the last kJudged
    // and it is lost too, and once lost it is not given again on the mode. Intel's present wait under X11 at 239.94 Hz
    // (P-363, Xwayland) passed the quarter-period judgement now and then: a wait that returns at once gives no stamp,
    // so the stamps came in short runs between pauses, and some runs followed the presents' own cadence (60 a second,
    // their own grid four refreshes apart). Each time the grid came on the steps moved 1.2 to 1.5 ms later onto it and
    // the stamps went with them (every fourth gap off once the steps were on that grid: stamps of the presents, not of
    // the refreshes, which do not move with the steps); the game ran 59.92 to 59.98 steps a second in those windows.
    // Measured there, 90 % of present wait's gaps within: 0.12 to 0.14 ms under Wayland at 60 Hz, 0.33 ms under X11 at
    // 60 Hz (each on the grid from its 64th to 106th gap), 1.0 to 1.7 ms under X11 at 239.94 Hz (an eighth of its
    // period is 0.52 ms; a tenth to a third of the gaps loose over a run). With the first judgement alone some runs at
    // 239.94 Hz still took the grid for 14 to 65 steps late in a run; with the mode's history too, nine runs of 50 s
    // and two of 180 s took it never. Present timing's own times are the display's: taken from the first, and back
    // after a full judgement.
    static constexpr unsigned kJudged = 32u;
    static constexpr unsigned kOffMost = 8u;
    static constexpr unsigned kJudgedBack = 64u;
    static constexpr unsigned kOffFew = 1u;
    static constexpr unsigned kLooseFew = 1u;
    static constexpr unsigned kProbationLoose = 2u;
    [[nodiscard]] bool on_refreshes() const noexcept { return exact_seen_ ? on_refreshes_ : waits_on_; }

    // The display mode's period (0: not known). Another mode starts the fit again.
    void mode(std::int64_t mode_ns) noexcept {
        if (mode_ns == mode_ns_) {
            return;
        }
        *this = PresentStampFit{};
        mode_ns_ = mode_ns;
        interval_ns = mode_ns;
    }

    // A pause at `stamp`: the grid starts again from it, on the period fitted so far, and the gap before it is not
    // judged; present wait's first judgement starts again too (it is of gaps in a row). A gap longer than
    // kMostRefreshes is one, and so is present wait's stamp taken while the game's step clock is held (a load, a
    // covered screen: display_clock.cpp), whose presents come as the load lets them: Intel's present wait under X11 at
    // 60 Hz gave stamps on refreshes but for a load's (every stamp recorded, four runs), and one run judged with them
    // lost its grid for the whole run (P-363). A load's stamp sits anywhere in its refresh, so the gap from it to the next
    // stamp is not one between refreshes: the next stamp starts the grid again from itself, unjudged. Judged from the
    // load's last stamp, that gap was off the grid unless the stamp happened to sit near a refresh; an off stamp is left
    // out and the next gaps are read from the same load stamp, so up to four came off before a pause, and present wait's
    // history (a sixty-fourth loose at most) then held the grid back for some 256 gaps: in 1436 of 2000 random load
    // timings the grid was not back within 200 stamps (vsync_grid_tests.cpp; libc++'s draws on Apple's runner met it).
    void pause(std::int64_t stamp, bool exact) noexcept {
        if (mode_ns_ <= 0) {
            return;
        }
        pause_here(stamp, exact);
        if (!exact) {
            last_stamp_ = 0;  // note() starts again from the next stamp
        }
    }

    // A present completed at `stamp` (`exact`: the presentation engine's own time, else the stamp of a thread that saw
    // it complete). False when the stamp was not taken (no mode, the same refresh again, a gap off the grid).
    bool note(std::int64_t stamp, bool exact) noexcept {
        if (mode_ns_ <= 0) {
            return false;
        }
        exact_seen_ = exact_seen_ || exact;
        if (vsync_ns == 0 || last_stamp_ == 0) {
            restart(stamp);
            return true;
        }
        const std::int64_t raw = stamp - last_stamp_;
        const std::int64_t whole = (raw + interval_ns / 2) / interval_ns;
        if (whole < 1) {
            return false;  // the same refresh again, or a stamp out of order
        }
        if (whole > kMostRefreshes) {
            pause_here(stamp, exact);  // a present's own stamp after a long gap: the next gap is read from it
            return false;
        }
        const std::int64_t residual = std::llabs(raw - whole * interval_ns);
        const bool off = residual > interval_ns / 4;
        const bool loose = residual > interval_ns / 8;
        judge(off, loose, exact);
        if (off || (loose && !exact)) {
            return false;  // a late wake: left out, the next gap read from the stamp before it (one wake, one gap)
        }
        last_stamp_ = stamp;
        refresh_ += whole;
        add(stamp);
        if (count_ >= 4u) {
            // The slope of stamp on refresh number, both from the oldest point held (doubles: spans of seconds).
            const Point& oldest = points_[(next_ + kPoints - count_) % kPoints];
            double mean_x = 0.0, mean_y = 0.0;
            for (std::size_t i = 0; i < count_; ++i) {
                const Point& p = points_[(next_ + kPoints - count_ + i) % kPoints];
                mean_x += static_cast<double>(p.refresh - oldest.refresh);
                mean_y += static_cast<double>(p.stamp - oldest.stamp);
            }
            mean_x /= static_cast<double>(count_);
            mean_y /= static_cast<double>(count_);
            double xx = 0.0, xy = 0.0;
            for (std::size_t i = 0; i < count_; ++i) {
                const Point& p = points_[(next_ + kPoints - count_ + i) % kPoints];
                const double x = static_cast<double>(p.refresh - oldest.refresh) - mean_x;
                xx += x * x;
                xy += x * (static_cast<double>(p.stamp - oldest.stamp) - mean_y);
            }
            if (xx > 0.0) {
                interval_ns = std::clamp(static_cast<std::int64_t>(std::llround(xy / xx)), mode_ns_ - mode_ns_ / 50,
                                         mode_ns_ + mode_ns_ / 50);
            }
        }
        // The refresh the stamp belongs to, predicted on the fitted period from the latest.
        const std::int64_t from = stamp - vsync_ns;
        const std::int64_t predicted = vsync_ns + (from + interval_ns / 2) / interval_ns * interval_ns;
        vsync_ns = exact || stamp < predicted ? stamp : predicted + (stamp - predicted) / 8;
        return true;
    }

private:
    struct Point {
        std::int64_t refresh = 0;  // refreshes since the grid started
        std::int64_t stamp = 0;
    };
    void restart(std::int64_t stamp) noexcept {
        vsync_ns = stamp;
        last_stamp_ = stamp;
        refresh_ = 0;
        count_ = 0;
        add(stamp);
    }
    // A pause at `stamp`: the grid starts again from it; present wait's first judgement too (it is of gaps in a row).
    void pause_here(std::int64_t stamp, bool exact) noexcept {
        restart(stamp);
        if (!exact && !waits_on_) {
            judged_ = 0u;
            loose_ = 0u;
            judged_count_ = 0u;
        }
    }
    void judge(bool off, bool loose, bool exact) noexcept {
        judged_ = (judged_ << 1u) | (off ? 1u : 0u);
        loose_ = (loose_ << 1u) | (loose ? 1u : 0u);
        judged_count_ = std::min(judged_count_ + 1u, kJudgedBack);
        if (on_refreshes_ && static_cast<unsigned>(std::popcount(judged_ & 0xffffffffu)) >= kOffMost) {
            on_refreshes_ = false;
        } else if (!on_refreshes_ && judged_count_ == kJudgedBack &&
                   static_cast<unsigned>(std::popcount(judged_)) <= kOffFew) {
            on_refreshes_ = true;
        }
        if (exact) {
            return;
        }
        ++waits_judged_;
        waits_loose_ += loose ? 1u : 0u;
        if (probation_ > 0u) {
            --probation_;
            probation_loose_ += loose ? 1u : 0u;
        }
        if (static_cast<unsigned>(std::popcount(loose_ & 0xffffffffu)) >= kOffMost ||
            (waits_on_ && probation_loose_ >= kProbationLoose)) {
            waits_on_ = false;
            waits_lost_ = true;
        } else if (!waits_on_ && !waits_lost_ && judged_count_ == kJudgedBack &&
                   static_cast<unsigned>(std::popcount(loose_)) <= kLooseFew &&
                   waits_loose_ * kJudgedBack <= waits_judged_ * kLooseFew) {
            waits_on_ = true;
            probation_ = kJudged;
            probation_loose_ = 0u;
        }
    }
    void add(std::int64_t stamp) noexcept {
        points_[next_] = {refresh_, stamp};
        next_ = (next_ + 1u) % kPoints;
        count_ = std::min(count_ + 1u, kPoints);
    }
    std::int64_t mode_ns_ = 0;
    std::int64_t last_stamp_ = 0;
    std::uint64_t judged_ = 0u;  // the last kJudgedBack gaps judged, one bit each (1: off the grid)
    std::uint64_t loose_ = 0u;   // the same gaps, 1: more than an eighth of a period off
    unsigned judged_count_ = 0u;
    bool on_refreshes_ = true;
    bool waits_on_ = false;    // present wait's stamps judged on refreshes (their first judgement passed, not lost)
    bool waits_lost_ = false;  // present wait's stamps lost on this mode: not taken back
    std::uint64_t waits_judged_ = 0u;  // present wait's gaps judged on the mode (loads left out)
    std::uint64_t waits_loose_ = 0u;   // of them, loose
    unsigned probation_ = 0u;        // gaps left of the probation after the grid was first given
    unsigned probation_loose_ = 0u;  // loose gaps in it
    bool exact_seen_ = false;  // present timing's own times on this mode: judged by on_refreshes_
    std::int64_t refresh_ = 0;
    std::array<Point, kPoints> points_{};
    std::size_t next_ = 0;
    std::size_t count_ = 0;
};

}  // namespace galaxy
