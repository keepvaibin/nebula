// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The display's rate and its vblank clock (display_rate.h). The fault: 2.0.0 took the rate of the vblanks it timed for
// the display's own, so a 165 Hz monitor whose vblanks came at 75 a second at the start (a variable refresh display
// follows the pictures), or whose first two wakes were a vblank apart too many, stayed at that rate.
#include "galaxy/render/display_rate.h"

#include "vblank_clock_200.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace galaxy::render;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what.c_str());
        ++failures;
    }
}

constexpr std::int64_t kFrequency = OldVblankClock::kFrequency;
constexpr double kHz = static_cast<double>(kFrequency);
constexpr double kModes[]{24, 25, 30, 48, 50, 60, 72, 75, 85, 90, 100, 120, 144, 160, 165, 170, 175, 180, 200, 240, 280, 300, 360, 390, 480, 500, 540};

std::string at(double mode, double measured) { return std::to_string(measured) + " Hz of vblanks on a mode of " + std::to_string(mode); }

// Every common mode, whole and 1000/1001 of it, as Windows says it: the whole hertz cut off, or rounded.
void test_modes() {
    for (const double whole : kModes) {
        for (const double true_hz : {whole, whole / 1.001}) {
            for (const double said : {std::floor(true_hz), std::round(true_hz)}) {
                for (const double off : {-0.01, 0.0, 0.01}) {
                    const DisplayRate rate = display_rate(said, true_hz + off);
                    check(rate.grid && rate.hz == true_hz + off, at(said, true_hz + off) + " are the display's own");
                }
            }
            // Half of it, two thirds and three quarters are a display that follows the pictures, or missed vblanks.
            for (const double part : {1.0 / 3.0, 0.5, 2.0 / 3.0, 0.75, 0.9, 0.96, 1.05, 1.5, 2.0}) {
                const double said = std::floor(true_hz);
                if (true_hz < 48.0 && (part == 0.96 || part == 1.05)) continue;  // a hertz of a slow mode
                const DisplayRate rate = display_rate(said, true_hz * part);
                check(!rate.grid && rate.hz == said, at(said, true_hz * part) + " are not the display's");
            }
        }
    }
    // The user's case, and the two other rates a 165 Hz monitor stood at.
    for (const double measured : {30.0, 60.0, 74.0, 75.0, 80.0, 82.5, 120.0, 144.0, 158.0, 162.0}) {
        const DisplayRate rate = display_rate(165.0, measured);
        check(rate.hz == 165.0 && !rate.grid, at(165.0, measured) + ": the pictures stay at 165");
    }
    // What a benchmark's result says of the display (benchmark.cpp refresh_rate): the mode's rate where no vblanks are
    // timed too; 0, left out of the result, with nothing known.
    check(display_rate(165.0, 0.0).hz == 165.0 && !display_rate(165.0, 0.0).grid, "no vblanks timed: the mode's rate");
    check(display_rate(60.0, 60.0 / 1.001).hz == 60.0 / 1.001, "59.94 Hz stays exact");
    check(display_rate(0.0, 0.0).hz == 0.0 && !display_rate(0.0, 0.0).grid, "nothing known: 0");
    check(display_rate(0.0, 59.94).hz == 59.94, "a system that does not say its mode: the vblanks' rate");
    check(display_rate(165.0, 0.0).hz == 165.0 && !display_rate(165.0, 0.0).grid, "no vblanks timed: the mode's rate, no grid");
    check(display_rate(0.0, 143.9).hz == 143.9 && display_rate(0.0, 143.9).grid, "no mode known: the vblanks' own");
    check(display_rate(0.0, 0.0).hz == 0.0 && !display_rate(0.0, 0.0).grid, "nothing known");
    check(display_rate(165.0, std::numeric_limits<double>::quiet_NaN()).hz == 165.0, "a rate that is no number");
    check(timed_hz(kFrequency / 100, kFrequency) == 100.0 && timed_hz(0, kFrequency) == 0.0, "a period's rate");
}

// The clock's thread on one monitor (vblank_clock_win32.cpp): its wakes, and the mode read again on a doubt.
struct Thread {
    VblankFit fit{kFrequency};
    OldVblankClock old;
    double said_hz = 0.0;     // the mode's rate as Windows says it now
    double now = kHz;
    int doubts = 0;

    explicit Thread(double said) : said_hz(said) { fit.restart(said); }
    void wake(double at) {
        now = at;
        const auto tick = static_cast<std::int64_t>(std::llround(at));
        old.wake(tick);
        if (fit.wake(tick)) {
            ++doubts;
            if (said_hz != fit.mode_hz()) fit.restart(said_hz);
        }
    }
    [[nodiscard]] bool known() const {
        std::int64_t vblank = 0, period = 0;
        return fit.grid(vblank, period);
    }
    [[nodiscard]] double rate() const {
        std::int64_t vblank = 0, period = 0;
        return fit.grid(vblank, period) ? kHz / static_cast<double>(period) : 0.0;
    }
    // How far the grid is from the display's vblanks (`v0`, `period`), as a share of a period.
    [[nodiscard]] double phase(double v0, double period) const {
        std::int64_t vblank = 0, timed = 0;
        (void)fit.grid(vblank, timed);
        const double off = std::remainder(static_cast<double>(vblank) - v0, period);
        return std::abs(off) / period;
    }
};

double ms(double t) { return t * kHz / 1000.0; }

struct Wakes {
    std::mt19937 random;
    double late(double most) { return ms(most * std::uniform_real_distribution<double>(0.0, 1.0)(random)); }
    bool one_in(unsigned n) { return random() % n == 0u; }
};

// Every fixed monitor, with the wakes as a scheduler gives them: the grid is there within a few vblanks whatever the
// first ones were, never leaves, and says the display's rate.
void test_fixed_monitors() {
    for (const double whole : kModes) {
        for (const double true_hz : {whole, whole / 1.001}) {
            for (int start = 0; start < 5; ++start) {
                const double period = kHz / true_hz;
                Thread t(std::floor(true_hz + 1e-9));
                Wakes w{std::mt19937(static_cast<unsigned>(whole) * 10u + static_cast<unsigned>(start))};
                const double v0 = kHz;
                const std::string what = std::to_string(true_hz) + " Hz, start " + std::to_string(start);
                int since = -1;
                bool lost = false;
                double worst = 0.0;
                for (int k = 0; k < 2000; ++k) {
                    // 0: every wake; 1: the second missed; 2: the second and third; 3: the first half a vblank late;
                    // 4: every second one missed for the first forty (a start under load).
                    if (start == 1 && k == 1) continue;
                    if (start == 2 && (k == 1 || k == 2)) continue;
                    if (start == 4 && k < 40 && (k & 1) != 0) continue;
                    if (k > 60 && w.one_in(100)) continue;
                    double woken = v0 + k * period + w.late(0.06);
                    if (start == 3 && k == 0) woken += 0.5 * period;
                    if (k > 60 && w.one_in(100)) woken += w.late(std::min(1.5, 0.2 * 1000.0 / true_hz));
                    t.wake(woken);
                    if (t.known() && since < 0) since = k;
                    if (since >= 0 && !t.known()) lost = true;
                    if (k > 300) worst = std::max(worst, t.phase(v0, period));
                }
                check(since >= 0 && since <= (start == 4 ? 46 : 8), what + ": a grid after " + std::to_string(since) + " vblanks");
                check(!lost, what + ": the grid never went");
                check(std::abs(t.rate() - true_hz) <= true_hz * 2e-4, what + ": the vblanks say " + std::to_string(t.rate()));
                check(display_rate(t.fit.mode_hz(), t.rate()).grid, what + ": the clock's rate fits its mode");
                check(worst <= 0.06 * std::max(1.0, true_hz / 120.0), what + ": the grid is " + std::to_string(worst) + " of a period off");
            }
        }
    }
    // 2.0.0's clock on the same start, for the record: a 165 Hz monitor whose second wake was missed timed at 82.5 for good.
    OldVblankClock old;
    for (int k = 0; k < 5000; ++k) {
        if (k != 1) old.wake(static_cast<std::int64_t>(std::llround(kHz + k * kHz / 165.0)));
    }
    check(std::abs(kHz / static_cast<double>(old.period) - 82.5) < 0.1, "2.0.0's clock stayed at half the rate after one missed vblank");
}

// Where 2.0.0's clock had a good start the grid is the same one: a 60 Hz television at 59.94, and 60, 120, 144, 240.
void test_same_as_before() {
    for (const double true_hz : {60.0 / 1.001, 60.0, 120.0, 144.0, 240.0, 240.0 / 1.001}) {
        const double period = kHz / true_hz;
        Thread t(std::floor(true_hz + 1e-9));
        Wakes w{std::mt19937(7u)};
        double apart = 0.0, slower = 0.0;
        for (int k = 0; k < 6000; ++k) {
            t.wake(kHz + k * period + w.late(0.06));
            std::int64_t vblank = 0, timed = 0;
            if (k < 40) continue;
            check(t.fit.grid(vblank, timed), std::to_string(true_hz) + " Hz: a grid as in 2.0.0");
            apart = std::max(apart, std::abs(std::remainder(static_cast<double>(vblank - t.old.vblank), period)));
            slower = std::max(slower, std::abs(static_cast<double>(timed - t.old.period)));
        }
        check(apart <= ms(0.02) && slower <= ms(0.003),
              std::to_string(true_hz) + " Hz: the grid is 2.0.0's (" + std::to_string(apart / ms(1.0)) + " ms, period " + std::to_string(slower / ms(1.0)) + " ms apart)");
    }
}

// A variable refresh display: its vblanks come with the pictures. They are a grid only while they come at the mode's rate.
void test_variable_monitor() {
    for (const double pictures : {30.0, 45.0, 60.0, 70.0, 75.0, 80.0, 82.5, 100.0, 120.0, 144.0, 157.0}) {
        Thread t(165.0);
        Wakes w{std::mt19937(static_cast<unsigned>(pictures))};
        double v = kHz;
        int known = 0;
        for (int k = 0; k < 3000; ++k) {
            v += std::max(kHz / 165.0, kHz / pictures * (0.9 + 0.2 * w.late(1.0) / ms(1.0)));
            t.wake(v + w.late(0.06));
            known += t.known() ? 1 : 0;
            check(display_rate(165.0, t.rate()).hz >= 164.0, "165 Hz, variable, at " + std::to_string(pictures) + " pictures a second: the rate stays the mode's");
        }
        check(known <= 30, "165 Hz, variable, at " + std::to_string(pictures) + " pictures a second: no grid (" + std::to_string(known) + " of 3000)");
    }
    // Even pictures at exactly half or a third, which fit the mode's grid as missed vblanks do: no grid either.
    for (const int every : {2, 3, 4}) {
        Thread t(165.0);
        int known = 0;
        for (int k = 0; k < 2000; ++k) {
            t.wake(kHz + k * every * kHz / 165.0);
            known += t.known() ? 1 : 0;
        }
        check(known == 0, "165 Hz, variable, a picture every " + std::to_string(every) + " periods: no grid");
        // The pictures reach the mode's rate: a grid again.
        const double from = t.now;
        for (int k = 1; k < 400; ++k) t.wake(from + k * kHz / 165.0);
        check(t.known() && std::abs(t.rate() - 165.0) < 0.05, "165 Hz: a grid once the vblanks come at the mode's rate");
    }
}

// A real mode change is followed within a few vblanks, both ways and to a multiple, and so is a move to another monitor.
void test_mode_changes() {
    for (const double from : {60.0, 59.94, 120.0, 144.0, 165.0, 240.0}) {
        for (const double to : {60.0, 59.94, 120.0, 144.0, 165.0, 240.0}) {
            if (std::floor(from) == std::floor(to)) continue;
            Thread t(std::floor(from));
            for (int k = 0; k < 700; ++k) t.wake(kHz + k * kHz / from);
            t.said_hz = std::floor(to);
            const double at = t.now + ms(3.0);
            int after = -1;
            bool wrong = false;
            for (int k = 1; k < 700; ++k) {
                t.wake(at + k * kHz / to);
                const bool right = std::abs(t.rate() - to) < 1.1;
                if (after < 0 && right) after = k;
                if (after >= 0 && !right) wrong = true;
            }
            check(after > 0 && after <= 20 && !wrong, std::to_string(from) + " to " + std::to_string(to) + " Hz: followed after " + std::to_string(after) + " vblanks");
        }
    }
    // The display off for two seconds, and its vblanks at another phase after it.
    Thread t(165.0);
    for (int k = 0; k < 700; ++k) t.wake(kHz + k * kHz / 165.0);
    const double from = t.now + ms(2003.7);
    for (int k = 0; k < 40; ++k) t.wake(from + k * kHz / 165.0);
    check(t.known() && t.phase(from, kHz / 165.0) < 0.02, "the display was off: its vblanks' new phase");
    // The phase jumps with no pause.
    const double jumped = t.now + 1.5 * kHz / 165.0;
    for (int k = 0; k < 40; ++k) t.wake(jumped + k * kHz / 165.0);
    check(t.known() && t.phase(jumped, kHz / 165.0) < 0.02, "the vblanks' phase moved: followed");
}

// A display whose vblanks are its mode's at times only, about the edge of what fits: a virtual display on another PC says
// 60 Hz and gave 58.6 to 59.5 (timed on 26 December 2026; the pictures changed over between the two clocks every second
// or two). Each grid lost brings the next one later; once the display keeps its rate the grid is back for good.
void test_wandering_monitor() {
    Thread t(60.0);
    Wakes w{std::mt19937(5u)};
    double v = kHz;
    int losses = 0, late = 0;
    const auto run = [&](double seconds, auto rate_at) {
        const double from = v;
        while (v - from < seconds * kHz) {
            v += kHz / rate_at((v - from) / kHz);
            const bool before = t.known();
            t.wake(v + w.late(0.06));
            losses += before && !t.known() ? 1 : 0;
            late += before && !t.known() && v - from > 130.0 * kHz ? 1 : 0;
        }
    };
    run(600.0, [](double s) { return 59.45 + 0.35 * std::sin(s * 6.283185307 / 11.0); });
    check(losses >= 4 && losses <= 17, "60 Hz said, 59.1 to 59.8 given, ten minutes: the grid came and went " + std::to_string(losses) + " times");
    check(late <= 7, "after two minutes of it about once a minute (" + std::to_string(late) + " times in eight)");
    losses = 0;
    run(70.0, [](double) { return 60.0 / 1.001; });
    check(t.known() && std::abs(t.rate() - 60.0 / 1.001) < 0.02, "it keeps its rate again: a grid within the longest rest");
    run(70.0, [](double) { return 60.0 / 1.001; });
    check(losses == 0 && t.known(), "and it stays");
    // A grid kept a minute forgives the losses before it: the next one lost is back at once.
    const double jumped = v + 1.5 * kHz * 1.001 / 60.0;
    for (int k = 0; k < 40; ++k) t.wake(jumped + k * kHz * 1.001 / 60.0);
    check(t.known(), "a loss after a minute of a good grid: back at once");
}

// A system that does not say its mode: the vblanks alone, one missed first wake and all.
void test_no_mode() {
    for (const double true_hz : {59.94, 60.0, 120.0, 165.0, 240.0}) {
        Thread t(0.0);
        for (int k = 0; k < 600; ++k) {
            if (k != 1) t.wake(kHz + k * kHz / true_hz);
        }
        check(t.known() && std::abs(t.rate() - true_hz) < 0.05, std::to_string(true_hz) + " Hz with no mode known: " + std::to_string(t.rate()));
    }
}

}  // namespace

int main() {
    test_modes();
    test_fixed_monitors();
    test_same_as_before();
    test_variable_monitor();
    test_mode_changes();
    test_wandering_monitor();
    test_no_mode();
    if (failures == 0) std::printf("display rate: every check passed\n");
    return failures == 0 ? 0 : 1;
}
