// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The refresh rate the pictures are paced to, from the display mode's own rate and the vblanks timed on it, and the
// clock those vblanks are timed with (vblank_clock_win32.cpp). Pure arithmetic, under display_rate_tests.cpp.
//
// The mode is the authority; the timed vblanks only make it exact (239.76 for a mode that says 239). On a variable
// refresh display (G-Sync, FreeSync) the vblanks follow the game's own presents, and at a busy start a wake can be
// missed: a rate taken from them unchecked was the rate the game then paced itself to, which kept the vblanks at it. A
// 165 Hz monitor whose start ran at 75 pictures a second stayed at about 75 on some starts, in menus, play and the
// benchmark, on every Windows renderer.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace galaxy::render {

// Whether timed vblanks of `measured_hz` are those of a mode that says `mode_hz`. Windows gives a mode's rate in whole
// hertz, cut off (23 for 23.976, 59 for 59.94, 119 for 119.88) or rounded (60 for 59.94, 144 for 143.86): the true rate
// is from half a hertz under it (at 300 Hz and more the 0.1 % that 540 / 1.001 is under 540) to one hertz above.
[[nodiscard]] constexpr bool vblanks_fit_mode(double mode_hz, double measured_hz) noexcept {
    const double under = std::max(0.5, mode_hz * 0.0015);
    constexpr double kReading = 0.02;  // the timed rate's own noise
    return measured_hz > 1.0 && measured_hz >= mode_hz - under - kReading && measured_hz <= mode_hz + 1.0 + kReading;
}

// The rate of vblanks `period` ticks apart, to a hundredth of a hertz (0: not timed).
[[nodiscard]] inline double timed_hz(std::int64_t period, std::int64_t frequency) noexcept {
    return period > 0 ? std::round(static_cast<double>(frequency) / static_cast<double>(period) * 100.0) / 100.0 : 0.0;
}

struct DisplayRate {
    double hz = 0.0;    // the display's rate (0: not known)
    bool grid = false;  // the timed vblanks are the display's own refreshes: a grid to place pictures on
};

// The one rule every Windows renderer and the vblank clock follow. `mode_hz`: the mode's own rate, 0 when the system
// does not say; `measured_hz`: the timed vblanks', 0 when not timed. Vblanks that do not fit the mode are never the
// display's rate nor a grid: the pictures then run on the pacer's own clock at the mode's rate, which is what a variable
// refresh display follows and what brings the vblanks of a fixed one back to it.
[[nodiscard]] constexpr DisplayRate display_rate(double mode_hz, double measured_hz) noexcept {
    if (!(mode_hz > 1.0)) {
        return {measured_hz > 1.0 ? measured_hz : 0.0, measured_hz > 1.0};
    }
    const bool fits = vblanks_fit_mode(mode_hz, measured_hz);
    return {fits ? measured_hz : mode_hz, fits};
}

// The vblank grid of one display from a thread's wakes at its vblanks (IDXGIOutput::WaitForVBlank). It knows the mode's
// period from the start: a wake after two periods is a vblank missed, not a display of half the rate, and a late first
// wake moves the grid, not its period. Wakes come a scheduling delay after the vblank: the grid follows them through a
// filter, and its period is a least-squares line through the last kFitWakes of them. There is a grid once two vblanks
// in a row came a period apart, and none while the wakes do not fit the mode (a variable refresh display following the
// pictures): each such doubt asks for the mode to be read again, so a mode change is followed within a few vblanks. A
// display whose vblanks are the mode's at times only (one that wanders about the edge of what fits) keeps no grid for
// long: each one lost again brings the next later, so the pictures do not change over between two clocks for ever.
class VblankFit {
public:
    explicit VblankFit(std::int64_t frequency) noexcept : frequency_(frequency) {}

    // Another display or another mode: `mode_hz`, the mode's own rate (0: not known, learnt from the wakes).
    void restart(double mode_hz) noexcept {
        *this = VblankFit{frequency_};
        mode_hz_ = mode_hz > 1.0 ? mode_hz : 0.0;
        period_ = nominal_ = mode_hz_ > 1.0 ? static_cast<std::int64_t>(std::llround(static_cast<double>(frequency_) / mode_hz_)) : 0;
    }
    [[nodiscard]] double mode_hz() const noexcept { return mode_hz_; }

    // A wake at `now`. Returns whether the wakes leave a doubt about the mode: read it again (restart where it changed).
    bool wake(std::int64_t now) noexcept {
        const std::int64_t delta = last_ != 0 ? now - last_ : 0;
        last_ = now;
        if (delta < frequency_ / 3000 || delta > frequency_ / 20) {
            // The first wake; else two wakes of one vblank, or a pause (nobody asked, the display was off): the wakes after
            // it say whether the grid still holds.
            if (vblank_ == 0) {
                anchor(now);
            }
            return false;
        }
        if (nominal_ == 0) {
            learn(now, delta);
            return false;
        }
        quick_ = 4 * delta < 3 * period_ ? quick_ + 1u : 0u;
        const std::int64_t periods = std::max<std::int64_t>(1, (now - vblank_ + period_ / 2) / period_);
        const std::int64_t error = now - (vblank_ + periods * period_);
        if (4 * std::llabs(error) > period_) {
            single_ = 0u;
            off_ += 2u;
            if (off_ < kOff && quick_ < kQuick) {
                return false;
            }
            // Off the grid: the display's phase moved, its rate, or it follows the pictures. A grid again once two
            // vblanks fit; where that comes again and again, once a whole line of them does.
            anchor(now);
            lose(now);
            doubts_ = std::min(doubts_ + 1u, 2u);
            return true;
        }
        off_ -= std::min(off_, 1u);
        single_ = periods == 1 ? single_ + 1u : 0u;
        missed_ = periods == 1 ? 0u : missed_ + 1u;
        vblank_ += periods * period_ + error / (fitted_ ? 8 : 2);
        if (const std::int64_t line = fit_add(periods, now); line > 0 && (fits(line) || fit_count_ >= kFitJudged)) {
            if (!fits(line)) {
                anchor(now);
                lose(now);
                doubts_ = 2u;
                return true;
            }
            period_ = line;
            fitted_ = true;
            doubts_ = 0u;
        }
        if (missed_ >= kMissed) {
            // No two vblanks a period apart any more: a slower mode, or a display that follows the pictures.
            missed_ = 0u;
            lose(now);
            return true;
        }
        if (!known_ && single_ >= 2u && doubts_ < 2u && now >= rest_until_) {
            known_ = true;
            known_since_ = now;
        } else if (known_ && now - known_since_ >= kForgiven * frequency_) {
            losses_ = 0u;
        }
        return false;
    }

    // The latest vblank and the period between them, in the clock's ticks; false while there is no grid.
    [[nodiscard]] bool grid(std::int64_t& vblank, std::int64_t& period) const noexcept {
        vblank = vblank_;
        period = known_ ? period_ : 0;
        return known_;
    }

private:
    static constexpr std::size_t kFitWakes = 256u;
    static constexpr std::size_t kFitLeast = 8u;    // under it the mode's period stands
    static constexpr std::size_t kFitJudged = 32u;  // a line of as many that does not fit the mode is no chance
    // A wake off the grid counts two and one on it takes one back: three off in a row, or every second one for a while
    // (a 120 Hz display's wakes against a grid of 165).
    static constexpr unsigned kOff = 6u;
    static constexpr unsigned kQuick = 4u;         // wakes in a row under three quarters of a period apart: a faster mode
    static constexpr unsigned kMissed = 8u;        // wakes in a row two periods or more apart
    static constexpr std::size_t kLearn = 5u;
    // A grid lost: the next may come at once twice, then after 1, 2, 4 ... 64 seconds. One kept a minute is a good one.
    static constexpr unsigned kLosses = 3u;
    static constexpr unsigned kLongestRest = 6u;  // 2^6 seconds
    static constexpr std::int64_t kForgiven = 60;  // seconds
    struct FitWake {
        std::int64_t number = 0;  // vblanks since the fit began
        std::int64_t at = 0;
    };

    void lose(std::int64_t now) noexcept {
        if (!known_) {
            return;
        }
        known_ = false;
        losses_ = std::min(losses_ + 1u, kLosses + kLongestRest);
        rest_until_ = losses_ < kLosses ? now : now + (std::int64_t{1} << (losses_ - kLosses)) * frequency_;
    }

    void anchor(std::int64_t now) noexcept {
        vblank_ = now;
        off_ = quick_ = single_ = missed_ = 0u;
        fit_count_ = fit_next_ = 0u;
        fit_number_ = 0;
        fitted_ = false;
        period_ = known_ ? period_ : nominal_;
        if (nominal_ != 0) {
            (void)fit_add(0, now);
        }
    }

    [[nodiscard]] bool fits(std::int64_t period) const noexcept {
        if (mode_hz_ > 1.0) {
            return vblanks_fit_mode(mode_hz_, static_cast<double>(frequency_) / static_cast<double>(period));
        }
        return std::llabs(period - nominal_) * 50 <= nominal_;
    }

    // No mode to go by: the middle one of a few intervals.
    void learn(std::int64_t now, std::int64_t delta) noexcept {
        learnt_[learn_count_++] = delta;
        if (learn_count_ < kLearn) {
            return;
        }
        std::sort(learnt_.begin(), learnt_.end());
        nominal_ = period_ = learnt_[kLearn / 2u];
        learn_count_ = 0u;
        anchor(now);
    }

    // The wake `periods` vblanks after the one before; the line's period, or 0 while there are too few wakes.
    std::int64_t fit_add(std::int64_t periods, std::int64_t at) noexcept {
        fit_number_ += periods;
        fit_[fit_next_] = {fit_number_, at};
        fit_next_ = (fit_next_ + 1u) % kFitWakes;
        fit_count_ = std::min(fit_count_ + 1u, kFitWakes);
        if (fit_count_ < kFitLeast) {
            return 0;
        }
        // Relative to the newest wake, in doubles: the clock's values are too large to square.
        const FitWake& base = fit_[(fit_next_ + kFitWakes - 1u) % kFitWakes];
        double sn = 0.0, st = 0.0;
        for (std::size_t i = 0; i < fit_count_; ++i) {
            sn += static_cast<double>(fit_[i].number - base.number);
            st += static_cast<double>(fit_[i].at - base.at);
        }
        const double n = static_cast<double>(fit_count_);
        const double mn = sn / n, mt = st / n;
        double snn = 0.0, snt = 0.0;
        for (std::size_t i = 0; i < fit_count_; ++i) {
            const double dn = static_cast<double>(fit_[i].number - base.number) - mn;
            snn += dn * dn;
            snt += dn * (static_cast<double>(fit_[i].at - base.at) - mt);
        }
        return snn > 0.0 ? static_cast<std::int64_t>(std::llround(snt / snn)) : 0;
    }

    std::int64_t frequency_;
    double mode_hz_ = 0.0;
    std::int64_t nominal_ = 0;  // the mode's period
    std::int64_t period_ = 0;
    std::int64_t vblank_ = 0;
    std::int64_t last_ = 0;     // the last wake
    bool known_ = false;
    bool fitted_ = false;
    unsigned off_ = 0u;
    unsigned quick_ = 0u;
    unsigned single_ = 0u;
    unsigned missed_ = 0u;
    unsigned doubts_ = 0u;  // times the wakes left the grid since a line of them fitted the mode
    unsigned losses_ = 0u;  // grids lost again (lose)
    std::int64_t rest_until_ = 0;
    std::int64_t known_since_ = 0;
    std::array<FitWake, kFitWakes> fit_{};
    std::size_t fit_count_ = 0u;
    std::size_t fit_next_ = 0u;
    std::int64_t fit_number_ = 0;
    std::array<std::int64_t, kLearn> learnt_{};
    std::size_t learn_count_ = 0u;
};

}  // namespace galaxy::render
