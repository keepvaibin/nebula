// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The vsync grid (galaxy/vsync_grid.h) the Android and Apple display clocks run the game's frames on: the interval
// through jitter, callbacks the platform skipped, rate changes up and down, a long gap and the system's stated period;
// and the frame slots: on the grid, a whole number of vsyncs apart, from now after a stall, none on a stale grid or one
// whose vsyncs do not divide the frame period.
#include "galaxy/vsync_grid.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

constexpr std::int64_t kHz60 = 16666667;   // one vsync at 60 Hz
constexpr std::int64_t kHz120 = 8333333;
constexpr std::int64_t kHz90 = 11111111;
constexpr std::int64_t kHz5994 = 16683350;  // 59.94 Hz
constexpr std::int64_t kGamePeriod = 16666667;

bool near(std::int64_t a, std::int64_t b, std::int64_t tolerance) {
    return std::llabs(a - b) <= tolerance;
}

// Vsyncs `interval` apart from `start`, `count` of them, each delivered with a timestamp off by up to `jitter` ns
// (a fixed pattern); `skip`: every skip-th callback is not delivered (0: none skipped). Returns the last vsync's time.
std::int64_t feed(galaxy::VsyncGrid& grid, std::int64_t start, std::int64_t interval, int count, std::int64_t jitter,
                  int skip, std::int64_t stated = 0) {
    static const int pattern[] = {0, 3, -2, 5, -4, 1, -5, 2};
    std::int64_t t = start;
    for (int i = 0; i < count; ++i) {
        t = start + static_cast<std::int64_t>(i) * interval;
        if (skip != 0 && i % skip == skip - 1) {
            continue;
        }
        grid.note(t + jitter * pattern[i % 8] / 5, stated);
    }
    return t;
}

void test_steady() {
    galaxy::VsyncGrid grid;
    feed(grid, 1000000000, kHz60, 120, 200000, 0);
    check(near(grid.interval_ns, kHz60, kHz60 / 1000), "steady 60 Hz with 0.2 ms jitter: the interval within 0.1%");
}

void test_skipped_callbacks() {
    // Callbacks the platform did not deliver: every 7th. The interval stays the display's; the slots stay on.
    galaxy::VsyncGrid grid;
    const std::int64_t last = feed(grid, 1000000000, kHz60, 200, 100000, 7);
    check(near(grid.interval_ns, kHz60, kHz60 / 200), "skipped callbacks are not a new rate (within 0.5%)");
    std::int64_t slot = 0, frame_period = 0;
    check(grid.next_slot(kGamePeriod, 0, last + 1000, false, false, slot, frame_period), "the grid holds through skipped callbacks");

    // One skipped callback right after a steady run: the very next slot is still on the grid.
    galaxy::VsyncGrid one;
    const std::int64_t end = feed(one, 1000000000, kHz60, 60, 0, 0);
    one.note(end + 2 * kHz60, 0);
    check(near(one.interval_ns, kHz60, kHz60 / 200), "one skipped callback moves the interval under 0.5%");
    check(one.next_slot(kGamePeriod, end + kHz60, end + 2 * kHz60 + 1000, false, false, slot, frame_period),
          "the frame after one skipped callback is on the grid");
}

void test_rate_changes() {
    std::int64_t slot = 0, frame_period = 0;
    // 60 to 120 Hz, no stated period: the new rate at its first gap.
    galaxy::VsyncGrid up;
    const std::int64_t end = feed(up, 1000000000, kHz60, 60, 0, 0);
    up.note(end + kHz120, 0);
    check(near(up.interval_ns, kHz120, 1000), "a faster display is its new rate at once");
    // 120 to 60 Hz: every gap two of the old intervals; three in a row are the new rate.
    galaxy::VsyncGrid down;
    const std::int64_t fast = feed(down, 1000000000, kHz120, 120, 0, 0);
    for (int i = 1; i <= 3; ++i) {
        down.note(fast + i * kHz60, 0);
    }
    check(near(down.interval_ns, kHz60, 1000), "a display that fell to half its rate is its new rate after three gaps");
    // 60 to 90 Hz: the game's frames go to the host's clock.
    galaxy::VsyncGrid ninety;
    const std::int64_t at = feed(ninety, 1000000000, kHz60, 60, 0, 0);
    const std::int64_t last = feed(ninety, at + kHz90, kHz90, 30, 0, 0);
    check(near(ninety.interval_ns, kHz90, 1000), "90 Hz is taken");
    check(!ninety.next_slot(kGamePeriod, 0, last + 1000, false, false, slot, frame_period), "90 Hz does not divide a 60 Hz frame");
}

void test_stated_and_gaps() {
    std::int64_t slot = 0, frame_period = 0;
    // The system's stated period stands over measured gaps.
    galaxy::VsyncGrid stated;
    feed(stated, 1000000000, kHz60 + 50000, 30, 300000, 0, kHz60);
    check(stated.interval_ns == kHz60, "the stated period stands");
    // A long gap (out of sight): the interval kept; no slots while stale; slots again when vsyncs come back.
    galaxy::VsyncGrid gap;
    const std::int64_t end = feed(gap, 1000000000, kHz60, 60, 0, 0);
    gap.note(end + 2000000000, 0);
    check(near(gap.interval_ns, kHz60, 1000), "a two-second gap keeps the interval");
    check(!gap.next_slot(kGamePeriod, end, end + 2000000000 + 300000000, false, false, slot, frame_period), "no slot on a stale grid");
    // Out of order and repeated vsyncs change nothing.
    const std::int64_t before = gap.interval_ns;
    gap.note(end, 0);
    gap.note(end + 2000000000, 0);
    check(gap.interval_ns == before && gap.vsync_ns == end + 2000000000, "an old or repeated vsync is ignored");
}

void test_slots() {
    std::int64_t slot = 0, frame_period = 0;
    // 60 Hz frames on 120 Hz: two vsyncs apart, each on the grid.
    galaxy::VsyncGrid grid;
    const std::int64_t last_vsync = feed(grid, 1000000000, kHz120, 240, 0, 0);
    std::int64_t last = 0;
    bool on_grid = true, spaced = true;
    std::int64_t now = last_vsync + 1000;
    for (int i = 0; i < 20; ++i) {
        // The vsyncs up to now, as the platform delivers them while the frames run.
        while (grid.vsync_ns + kHz120 <= now) {
            grid.note(grid.vsync_ns + kHz120, 0);
        }
        std::int64_t next = 0;
        if (!grid.next_slot(kGamePeriod, last, now, false, false, next, frame_period)) {
            on_grid = false;
            break;
        }
        on_grid = on_grid && (next - 1000000000) % kHz120 == 0;
        spaced = spaced && (last == 0 || next - last == 2 * grid.interval_ns);
        last = next;
        now = next + 1000;
    }
    check(on_grid, "slots lie on the vsync grid");
    check(spaced, "60 Hz frames on 120 Hz are two vsyncs apart");
    check(frame_period == 2 * grid.interval_ns, "the frame period is two vsyncs");
    // P-274: after a stall of 90 ms the slots are kept: the next is the one after the last, though past, and the frames
    // it missed run back to back, each on its own slot of the grid, until they are on time again.
    {
        galaxy::VsyncGrid stalled = grid;
        std::int64_t at = last;
        std::int64_t later = last + 90000000;
        while (stalled.vsync_ns + kHz120 <= later) {
            stalled.note(stalled.vsync_ns + kHz120, 0);
        }
        std::int64_t dropped = 0;
        int behind = 0;
        bool kept = true;
        for (;;) {
            if (!stalled.next_slot(kGamePeriod, at, later, false, false, slot, frame_period, &dropped)) {
                kept = false;
                break;
            }
            kept = kept && slot == at + 2 * kHz120 && (slot - 1000000000) % kHz120 == 0;
            if (slot >= later) {
                break;
            }
            ++behind;
            at = slot;
            later += 200000;  // each frame's work, 0.2 ms
        }
        check(kept && dropped == 0, "after a 90 ms stall every slot is kept, two vsyncs after the one before");
        check(behind == 5, "the five frames a 90 ms stall missed run back to back");
    }
    // Further behind than the bound (FrameDue::kCatchUpNs): from now, the first vsync from now, and the time dropped said.
    {
        galaxy::VsyncGrid stalled = grid;
        const std::int64_t later = last + 300000000;
        while (stalled.vsync_ns + kHz120 <= later) {
            stalled.note(stalled.vsync_ns + kHz120, 0);
        }
        std::int64_t dropped = 0;
        check(stalled.next_slot(kGamePeriod, last, later, false, false, slot, frame_period, &dropped) && slot >= later &&
                  slot - later < stalled.interval_ns && dropped > galaxy::FrameDue::kCatchUpNs,
              "after a 300 ms stall the next slot is the first vsync from now, the time dropped said");
    }
    // G10.13: with the screen covered (FrameDue::catch_up_limit) a 90 ms stall is dropped, not run back to back: the next
    // slot is the first vsync from now; a stall within a step is kept.
    {
        galaxy::VsyncGrid stalled = grid;
        const std::int64_t later = last + 90000000;
        while (stalled.vsync_ns + kHz120 <= later) {
            stalled.note(stalled.vsync_ns + kHz120, 0);
        }
        std::int64_t dropped = 0;
        check(stalled.next_slot(kGamePeriod, last, later, false, false, slot, frame_period, &dropped,
                                galaxy::FrameDue::catch_up_limit(true, kGamePeriod)) &&
                  slot >= later && slot - later < stalled.interval_ns && dropped > kGamePeriod,
              "covered, a 90 ms stall starts from the first vsync from now, the time dropped said");
        dropped = 0;
        const std::int64_t near = last + kGamePeriod + 5000000;  // the slot after the last, 5 ms late
        check(stalled.next_slot(kGamePeriod, last, near, false, false, slot, frame_period, &dropped,
                                galaxy::FrameDue::catch_up_limit(true, kGamePeriod)) &&
                  slot == last + 2 * kHz120 && dropped == 0,
              "covered, a slot 5 ms past is kept");
        check(galaxy::FrameDue::catch_up_limit(false, kGamePeriod) == galaxy::FrameDue::kCatchUpNs,
              "in play the bound is the quarter second");
    }
    // The first slot, with no last: the first vsync from now.
    check(grid.next_slot(kGamePeriod, 0, grid.vsync_ns + 5000000, false, false, slot, frame_period) && slot == grid.vsync_ns + kHz120,
          "the first slot is the next vsync");
    // 59.94 Hz runs a 60 Hz game on its grid (within 0.2%, in-between pictures off).
    galaxy::VsyncGrid ntsc;
    const std::int64_t end = feed(ntsc, 1000000000, kHz5994, 60, 0, 0);
    check(ntsc.next_slot(kGamePeriod, 0, end + 1000, false, false, slot, frame_period) && frame_period == ntsc.interval_ns,
          "59.94 Hz carries a 60 Hz game, one vsync a frame");
    // A 61 Hz panel (1.7% off) does not set the game's speed: the host's clock runs it (it did within 3%).
    galaxy::VsyncGrid fast;
    const std::int64_t fast_end = feed(fast, 1000000000, 16393443, 60, 0, 0);
    check(!fast.next_slot(kGamePeriod, 0, fast_end + 1000, false, false, slot, frame_period), "61 Hz does not carry the game");
    // In-between pictures on: 59.94 Hz keeps the game at exactly 60; 120 Hz carries it.
    check(!ntsc.next_slot(kGamePeriod, 0, end + 1000, true, false, slot, frame_period),
          "59.94 Hz with in-between pictures keeps exactly 60");
    check(grid.next_slot(kGamePeriod, 0, grid.vsync_ns + 1000, true, false, slot, frame_period) && frame_period == 2 * grid.interval_ns,
          "120 Hz with in-between pictures carries the game, two vsyncs a frame");
    // No grid before the first interval.
    galaxy::VsyncGrid none;
    none.note(1000000000, 0);
    check(!none.next_slot(kGamePeriod, 0, 1000000000, false, false, slot, frame_period), "one vsync is no grid");
}

// G2.1 proof 7: the Android and Apple step-wait decision (wait_display_frame's next_slot) at every sample rate of the
// native plan's "Any refresh rate" paragraph, with in-between pictures on and off. At 60, 120, 180, 240, 360 and 480 Hz
// (59.94 and 119.88 Hz with them off) the step follows the grid at 1, 2, 3, 4, 6 and 8 vsyncs and each slot is a
// vsync; at every other rate, whole or not, there is no slot and the host's own clock runs the game at exactly 60. A
// random rate within 0.5 % of a multiple of 60 is left out (the lock rule's own tolerance decides it).
void test_every_rate() {
    std::vector<double> rates{40.0, 48.0, 50.0, 59.94, 60.0, 72.0, 75.0, 82.37, 90.0, 100.0, 119.88, 120.0,
                              144.0, 165.0, 180.0, 200.0, 240.0, 360.0, 480.0, 500.0};
    std::mt19937 random(20261124u);
    std::uniform_real_distribution<double> any(40.0, 500.0);
    for (int i = 0; i < 300; ++i) rates.push_back(any(random));
    unsigned wrong = 0;
    for (const bool in_between : {false, true}) {
        for (const double rate : rates) {
            int expected = 0;
            for (const int n : {1, 2, 3, 4, 6, 8}) {
                if (rate == 60.0 * n) expected = n;
            }
            if (rate == 59.94) expected = in_between ? 0 : 1;
            if (rate == 119.88) expected = in_between ? 0 : 2;
            const double multiple = std::round(rate / 60.0);
            if (expected == 0 && rate != 59.94 && rate != 119.88 && multiple >= 1.0 &&
                std::abs(rate / 60.0 - multiple) / multiple < 0.005) {
                continue;
            }
            const std::int64_t interval = std::llround(1e9 / rate);
            galaxy::VsyncGrid grid;
            const std::int64_t last_vsync = feed(grid, 1000000000, interval, 120, 0, 0);
            std::int64_t slot = 0, frame_period = 0;
            std::int64_t last = 0;
            bool ok = true;
            std::int64_t now = last_vsync + 1000;
            for (int i = 0; i < 20; ++i) {
                while (grid.vsync_ns + interval <= now) {
                    grid.note(grid.vsync_ns + interval, 0);
                }
                const bool locked = grid.next_slot(kGamePeriod, last, now, in_between, false, slot, frame_period);
                if (locked != (expected != 0)) {
                    ok = false;
                    break;
                }
                if (!locked) break;
                ok = ok && (slot - 1000000000) % interval == 0 && frame_period == expected * interval &&
                     (last == 0 || slot - last == expected * interval);
                last = slot;
                now = slot + 1000;
            }
            if (!ok && wrong++ < 10u) {
                std::printf("  %.3f Hz, in-between pictures %s: expected %d vsyncs a step\n", rate,
                            in_between ? "on" : "off", expected);
            }
        }
    }
    check(wrong == 0u, "every sample rate: the step follows the grid at the multiples only, each slot a vsync");
}

// G2.3.3 proof 1 (I-005): Linux's display clock, fitted from when presents completed (PresentStampFit), at every sample
// rate of the "Any refresh rate" paragraph. The mode states a period 0.1 % off the display's own (59.94 against 60);
// presents complete on most refreshes, a refresh missed now and then (two and three apart), each stamp taken up to a
// quarter millisecond after its refresh by a thread that woke, one in 40 a third of a period late (a slow wake), and a
// pause of half a second. After the first 200 stamps the fitted period is within 1 % of the display's and its latest
// refresh within the wake's jitter of a real one; fed to the VsyncGrid with the fitted period stated, the slots it
// gives at a locked rate are a whole number of the display's refreshes apart and each is a refresh. Present timing's
// exact times are taken as they are.
void test_present_stamps() {
    std::vector<double> rates{40.0, 48.0, 50.0, 59.94, 60.0, 72.0, 75.0, 82.37, 90.0, 100.0, 119.88, 120.0,
                              144.0, 165.0, 180.0, 200.0, 240.0, 360.0, 480.0, 500.0};
    std::mt19937 random(20261124u);
    std::uniform_real_distribution<double> any(40.0, 500.0);
    for (int i = 0; i < 300; ++i) rates.push_back(any(random));
    std::uniform_int_distribution<std::int64_t> wake(0, 250000);
    unsigned wrong = 0;
    for (const double rate : rates) for (const bool probed : {false, true}) {
        const double period = 1e9 / rate;
        const auto vblank = [&](std::int64_t n) { return 1000000000 + std::llround(static_cast<double>(n) * period); };
        // Probed (renderer_vk.cpp: a picture paced by the clock is waited for once no present was seen reach the
        // display for eight refreshes or 100 ms): a stamp every that many refreshes, or one more.
        const std::int64_t apart = std::clamp<std::int64_t>(static_cast<std::int64_t>(std::ceil(0.1 * rate)), 1, 8);
        galaxy::PresentStampFit fit;
        fit.mode(std::llround(period * 1.001));
        std::int64_t n = 0;
        bool ok = true;
        double worst_interval = 0.0;
        std::int64_t worst_phase = 0;
        for (int i = 0; i < 600; ++i) {
            n += probed ? apart + (i % 3 == 0 ? 1 : 0) + (i % 17 == 5 ? 1 : 0) : i % 17 == 5 ? 2 : i % 29 == 11 ? 3 : 1;
            if (i == 300) n += static_cast<std::int64_t>(0.5 * rate);  // half a second out of sight
            const std::int64_t late = i % 40 == 7 ? std::llround(period / 3.0) : 0;
            (void)fit.note(vblank(n) + wake(random) + late, false);
            if (i < 200 || (i >= 300 && i < 360)) continue;
            const double interval_error = std::abs(static_cast<double>(fit.interval_ns) - period) / period;
            // The latest refresh against the nearest real one.
            const double at = static_cast<double>(fit.vsync_ns - 1000000000) / period;
            const std::int64_t phase = fit.vsync_ns - vblank(std::llround(at));
            worst_interval = std::max(worst_interval, interval_error);
            worst_phase = std::max<std::int64_t>(worst_phase, std::llabs(phase));  // llabs gives long long; int64_t is long on Linux
            ok = ok && interval_error <= std::max(0.01, 60000.0 / period) && std::llabs(phase) <= 300000;
        }
        // The fit as the display clock's grid (display_clock.cpp: each stamp noted, the fitted period stated): at a
        // locked rate each slot is a refresh, about a frame period after the one before.
        galaxy::VsyncGrid grid;
        std::int64_t slot = 0, frame_period = 0, last = 0;
        for (int i = 0; i < 30; ++i) {
            const std::int64_t now = vblank(n) + 1000;
            grid.note(fit.vsync_ns, fit.interval_ns);
            if (!grid.next_slot(kGamePeriod, last, now, false, false, slot, frame_period)) {
                break;  // a rate the step does not lock to
            }
            const double at = static_cast<double>(slot - 1000000000) / period;
            const std::int64_t quarter = std::llround(period / 4.0);
            ok = ok && std::llabs(slot - vblank(std::llround(at))) <= quarter &&
                 (last == 0 || std::llabs(slot - last - frame_period) <= quarter);
            last = slot;
            // The refreshes up to that slot, each present completing on one.
            while (vblank(n) < slot) {
                ++n;
                (void)fit.note(vblank(n) + wake(random), false);
            }
        }
        if (!ok && wrong++ < 10u) {
            std::printf("  %.3f Hz%s: period off by %.3f %%, latest refresh off by %.3f ms\n", rate,
                        probed ? " (probed)" : "", worst_interval * 100.0, static_cast<double>(worst_phase) / 1e6);
        }
    }
    check(wrong == 0u, "every sample rate: the presents' stamps fit the display's period and refreshes");

    // Present timing's times are exact; no mode, no fit; another mode starts again.
    galaxy::PresentStampFit exact;
    check(!exact.note(1000000000, true), "no mode: no stamp taken");
    exact.mode(kHz120);
    for (int i = 0; i < 10; ++i) (void)exact.note(1000000000 + i * kHz120, true);
    check(exact.vsync_ns == 1000000000 + 9 * kHz120 && exact.interval_ns == kHz120, "exact times: the grid as given");
    check(!exact.note(1000000000 + 9 * kHz120 + 1000, true), "the same refresh again is not a stamp");
    exact.mode(kHz60);
    check(exact.vsync_ns == 0 && exact.interval_ns == kHz60, "another mode starts the fit again");
}

}  // namespace

// G2.3.5 proof 3: Android's grid at rates no device of ours shows (75, 82.37, 100, 144 Hz and 200 random ones from 40 to
// 500 Hz, none within 0.5 % of a multiple of 60), fed by Choreographer vsyncs with every seventh callback missed, up to
// 0.5 ms of jitter (an eighth of the period at the fastest rates) and the period Android states (on_refresh_rate): the
// interval is that period and the latest vsync within the jitter of a real one; next_slot answers the host's clock (the
// step is not locked), with in-between pictures on and off. At 60, 120 and 240 Hz the same grid locks the step under a
// fixed display and never under a variable one (I-007, point 4).
void test_android_any_rate() {
    std::vector<double> rates{75.0, 82.37, 100.0, 144.0};
    std::mt19937 random(20261125u);
    std::uniform_real_distribution<double> any(40.0, 500.0);
    while (rates.size() < 204u) {
        const double rate = any(random);
        const double multiple = std::round(rate / 60.0);
        if (multiple >= 1.0 && std::abs(rate / 60.0 - multiple) / multiple < 0.005) continue;
        rates.push_back(rate);
    }
    unsigned wrong = 0;
    for (const double rate : rates) {
        const std::int64_t interval = std::llround(1e9 / rate);
        // With the period Android states (on_refresh_rate: the app's minimum, API 31, has the callback).
        const std::int64_t jitter = std::min<std::int64_t>(500000, interval / 8);
        galaxy::VsyncGrid grid;
        const std::int64_t last = feed(grid, 1000000000, interval, 600, jitter, 7, interval);
        const std::int64_t phase = (grid.vsync_ns - 1000000000) % interval;
        const bool settled = grid.interval_ns == interval && (phase <= jitter || interval - phase <= jitter);
        std::int64_t slot = 0, frame_period = 0;
        bool host_clock = true;
        for (const bool in_between : {false, true}) {
            host_clock &= !grid.next_slot(kGamePeriod, 0, last + 1000, in_between, false, slot, frame_period);
        }
        if ((!settled || !host_clock) && wrong++ < 10u) {
            std::printf("  %.3f Hz: interval %lld (expected %lld), host clock %d\n", rate,
                        static_cast<long long>(grid.interval_ns), static_cast<long long>(interval), host_clock ? 1 : 0);
        }
    }
    check(wrong == 0u, "Android at rates that are not multiples of 60: the grid settles, the step keeps the host's clock");
    for (const std::int64_t interval : {kHz60, kHz120, std::int64_t{4166667}}) {
        galaxy::VsyncGrid grid;
        const std::int64_t last = feed(grid, 1000000000, interval, 600, 500000, 7, interval);
        std::int64_t slot = 0, frame_period = 0;
        check(grid.next_slot(kGamePeriod, 0, last + 1000, false, false, slot, frame_period),
              "a multiple of 60, fixed: the step follows the grid");
        check(!grid.next_slot(kGamePeriod, 0, last + 1000, false, true, slot, frame_period) &&
                  !grid.next_slot(kGamePeriod, 0, last + 1000, true, true, slot, frame_period),
              "a multiple of 60, variable: never locked");
    }
}

// The host's frame loop (native/host/host_main.cpp) over ten seconds at 240 Hz (Xwayland's 239.94), its grid there for
// `on` steps and gone for `off` (present wait's stamps under X11 hold it only now and then): a step on the grid sleeps to
// its slot, one off it to the host clock's due moment (FrameDue), each step 1 ms of work. `handover`: the display
// clock's last slot after a host step is that step's due moment (display_clock_last), else the last vsync (the old
// loop). Returns the steps run.
int steps_with_flickering_grid(int on, int off, bool handover) {
    constexpr std::int64_t interval = 4167709;
    constexpr std::int64_t start = 1000000000;
    constexpr std::int64_t end = start + 10 * std::int64_t{1000000000};
    galaxy::VsyncGrid grid;
    grid.note(start - interval, interval);
    galaxy::FrameDue due;
    std::int64_t now = start, last = 0;
    int steps = 0;
    for (int i = 0; now < end; ++i) {
        const bool grid_there = i % (on + off) < on;
        if (grid_there) {
            grid.note(start + (now - start) / interval * interval, interval);  // the latest refresh, as the stamps give it
        }
        const galaxy::FrameDue::Due kept = due.due(now, kGamePeriod);
        std::int64_t slot = 0, frame_period = 0, dropped = 0;
        if (grid_there && grid.next_slot(kGamePeriod, last, now, false, false, slot, frame_period, &dropped)) {
            now = std::max(now, slot);
            last = slot;
            due.set_next(now + kGamePeriod);
        } else {
            now = std::max(now, kept.ns);
            (void)due.waited(now, kGamePeriod);
            if (handover) {
                last = galaxy::display_clock_last(false, last, kept.ns);
            }
        }
        ++steps;
        now += 1000000;  // the step's work
    }
    return steps;
}

void test_grid_that_comes_and_goes() {
    for (const int on : {1, 2, 5, 10}) {
        for (const int off : {1, 2, 5}) {
            const int steps = steps_with_flickering_grid(on, off, true);
            check(steps >= 598 && steps <= 601, "a grid that comes and goes: 60 steps a second (the host's step hands over)");
        }
    }
    check(steps_with_flickering_grid(1, 1, false) > 610, "the old loop ran steps again where the grid came back (the test sees it)");
}

// Stamps that follow the presents and not the refreshes (Intel's present wait under X11: anywhere in a 240 Hz refresh)
// give no grid; stamps on refreshes keep it, a late wake now and then among them too (P-363).
void test_stamps_off_refreshes() {
    constexpr std::int64_t period = 4166667;  // 240 Hz
    constexpr int first = static_cast<int>(galaxy::PresentStampFit::kJudgedBack) + 1;  // the stamp of the 64th gap
    std::mt19937 random(20261207u);
    std::uniform_int_distribution<std::int64_t> anywhere(0, period - 1);
    std::uniform_int_distribution<std::int64_t> wake(0, 250000);
    // Present wait's stamps on refreshes: one present in four refreshes, a wake of up to 0.25 ms, every 100th a third
    // of a period late (present wait's at 60 Hz, Wayland and X11: none to 2 loose gaps in their first 64). A grid from
    // the first full judgement on, and kept.
    galaxy::PresentStampFit on;
    on.mode(period);
    int on_from = -1;
    bool kept = true;
    for (int i = 1; i <= 2000; ++i) {
        (void)on.note(1000000000 + 4 * i * period + wake(random) + (i % 100 == 3 ? period / 3 : 0), false);
        if (on.on_refreshes() && on_from < 0) on_from = i;
        if (on_from > 0) kept = kept && on.on_refreshes();
    }
    check(on_from == first, "present wait's stamps on refreshes: a grid from their 64th gap");
    check(kept, "present wait's stamps on refreshes with late wakes among them: kept on refreshes");
    // Anywhere in the refresh: one present in four refreshes, each stamp at a random point of its refresh. No grid.
    galaxy::PresentStampFit spread;
    spread.mode(period);
    int on_count = 0;
    for (int i = 1; i <= 2000; ++i) {
        (void)spread.note(1000000000 + 4 * i * period + anywhere(random), false);
        on_count += spread.on_refreshes() ? 1 : 0;
    }
    check(on_count == 0, "present wait's stamps anywhere in their refresh: no grid from them");
    // Loose: within a quarter period of whole refreshes (the old judgement's bar), but up to 1.4 ms off at 240 Hz, as
    // Intel's present wait under X11 at 239.94 Hz (90 % of gaps within 1.0 to 1.7 ms, P-363). No grid.
    galaxy::PresentStampFit loose;
    loose.mode(period);
    std::uniform_int_distribution<std::int64_t> late(0, 1400000);
    int loose_on = 0;
    for (int i = 1; i <= 2000; ++i) {
        (void)loose.note(1000000000 + 4 * i * period + late(random), false);
        loose_on += loose.on_refreshes() ? 1 : 0;
    }
    check(loose_on == 0, "present wait's stamps loose within a quarter period: no grid from them");
    // Tight stamps with every 30th 0.8 ms late (each a loose gap: two or three in 64): no grid. Three loose allowed in
    // the first judgement, one run in five at 239.94 Hz took the grid for 20 to 36 steps.
    galaxy::PresentStampFit few;
    few.mode(period);
    int few_on = 0;
    for (int i = 1; i <= 2000; ++i) {
        (void)few.note(1000000000 + 4 * i * period + wake(random) / 4 + (i % 30 == 7 ? 800000 : 0), false);
        few_on += few.on_refreshes() ? 1 : 0;
    }
    check(few_on == 0, "present wait's stamps with two or three loose gaps in 64: no grid from them");
    // Tight stamps in short runs between pauses (a wait that returns at once gives no stamp): no run is a judgement.
    galaxy::PresentStampFit runs;
    runs.mode(period);
    int runs_on = 0;
    std::int64_t t = 1000000000;
    for (int run = 0; run < 40; ++run) {
        for (int i = 0; i < 40; ++i) {
            t += 4 * period;
            (void)runs.note(t + wake(random) / 4, false);
            runs_on += runs.on_refreshes() ? 1 : 0;
        }
        t += 30 * period;  // a pause: longer than kMostRefreshes
    }
    check(runs_on == 0, "present wait's tight stamps in runs of 40 between pauses: no grid from them");
    // A load's stamps anywhere in their refresh, each a pause (the step clock held), then stamps on refreshes: the load
    // costs no grid (Intel's under X11 at 60 Hz lost it for a whole run to a load's stamps).
    galaxy::PresentStampFit load;
    load.mode(period);
    for (int i = 1; i <= 100; ++i) {
        load.pause(1000000000 + 4 * i * period + anywhere(random), false);
    }
    int after_load = -1;
    for (int i = 101; i <= 300; ++i) {
        (void)load.note(1000000000 + 4 * i * period + wake(random), false);
        if (load.on_refreshes() && after_load < 0) after_load = i - 100;
    }
    check(after_load == first, "a load's stamps are pauses: a grid from the 64th gap after the first stamp past it");
    // Whatever the load's last stamp's place in its refresh (the draws above differ between standard libraries): the
    // gap from it is never judged.
    for (const std::int64_t at : {std::int64_t{0}, period / 8 + 1, period / 4 + 1, period / 2, period - 1}) {
        galaxy::PresentStampFit placed;
        placed.mode(period);
        for (int i = 1; i <= 10; ++i) {
            placed.pause(1000000000 + 4 * i * period + at, false);
        }
        int after = -1;
        for (int i = 11; i <= 200; ++i) {
            (void)placed.note(1000000000 + 4 * i * period + wake(random), false);
            if (placed.on_refreshes() && after < 0) after = i - 10;
        }
        check(after == first, "a load's last stamp anywhere in its refresh: the grid from the 64th gap after it");
    }
    // A mode whose stamps were loose (a tenth of the gaps, as Intel's under X11 at 239.94 Hz), then tight for 200 gaps
    // in a row: its history holds them back, no grid; only once the tight gaps outweigh the loose 64 to 1.
    galaxy::PresentStampFit history;
    history.mode(period);
    for (int i = 1; i <= 300; ++i) {
        (void)history.note(1000000000 + 4 * i * period + wake(random) / 4 + (i % 10 == 0 ? 800000 : 0), false);
    }
    int history_on = 0;
    for (int i = 301; i <= 500; ++i) {
        (void)history.note(1000000000 + 4 * i * period + wake(random) / 4, false);
        history_on += history.on_refreshes() ? 1 : 0;
    }
    check(history_on == 0, "loose stamps before a tight run: no grid from the run");
    int history_from = -1;
    for (int i = 501; i <= 3000 && history_from < 0; ++i) {
        (void)history.note(1000000000 + 4 * i * period + wake(random) / 4, false);
        if (history.on_refreshes()) history_from = i;
    }
    check(history_from > 1800 && history_from < 2100, "a grid once the tight gaps outweigh the loose 64 to 1");
    // Probation: tight stamps earn the grid, then go loose every fourth gap as the steps follow them (the presents' own
    // stamps, P-363): lost within the probation, by its second loose gap, and not taken back.
    galaxy::PresentStampFit follows;
    follows.mode(period);
    int follows_from = -1;
    for (int i = 1; i <= 200; ++i) {
        const bool on_grid = follows_from > 0;
        const std::int64_t moved = on_grid && i % 4 == 0 ? 700000 : 0;
        (void)follows.note(1000000000 + 4 * i * period + wake(random) / 4 + moved, false);
        if (follows.on_refreshes() && follows_from < 0) follows_from = i;
        if (on_grid && !follows.on_refreshes()) {
            check(i - follows_from <= 10, "stamps that go loose as the steps follow them: lost within 10 stamps");
            break;
        }
    }
    check(follows_from == first && !follows.on_refreshes(), "they earned the grid, then lost it");
    // One loose gap in the probation (a late wake) keeps it.
    galaxy::PresentStampFit one_late;
    one_late.mode(period);
    int one_late_on = 0;
    for (int i = 1; i <= 300; ++i) {
        (void)one_late.note(1000000000 + 4 * i * period + wake(random) / 4 + (i == first + 5 ? 1000000 : 0), false);
        one_late_on += i > first && one_late.on_refreshes() ? 1 : 0;
    }
    check(one_late_on == 300 - first, "one late wake in the probation: the grid kept");
    // A grid lost is not taken back on the mode: present wait's stamps after it on a grid of their own, the presents'
    // own cadence (60 a second against the mode's 239.94 Hz) 3.3 ms after the present, tight, give none.
    constexpr std::int64_t mode_x11 = 4167709;  // 239.94 Hz
    galaxy::PresentStampFit echo;
    echo.mode(mode_x11);
    for (int i = 1; i <= 200; ++i) {
        (void)echo.note(1000000000 + 4 * i * mode_x11 + wake(random) / 4, false);
    }
    check(echo.on_refreshes(), "present wait's stamps on the mode's refreshes: a grid");
    for (int i = 201; i <= 300; ++i) {
        (void)echo.note(1000000000 + 4 * i * mode_x11 + anywhere(random), false);
    }
    check(!echo.on_refreshes(), "then anywhere in the refresh: the grid lost");
    int echo_on = 0;
    for (int i = 1; i <= 2000; ++i) {
        (void)echo.note(5000000000 + i * kHz60 + 3300000, false);
        echo_on += echo.on_refreshes() ? 1 : 0;
    }
    check(echo_on == 0, "then the presents' own cadence: the grid not taken back on the mode");
    // Present timing's own times: a grid from the first; off the refreshes, none; on them again, back after a full
    // judgement.
    galaxy::PresentStampFit timed;
    timed.mode(period);
    (void)timed.note(1000000000, true);
    (void)timed.note(1000000000 + 4 * period, true);
    check(timed.on_refreshes(), "present timing's own times: on refreshes from the first");
    for (int i = 2; i <= 200; ++i) {
        (void)timed.note(1000000000 + 4 * i * period + anywhere(random), true);
    }
    check(!timed.on_refreshes(), "present timing's times anywhere in the refresh: no grid");
    int back = -1;
    for (int i = 201; i <= 400; ++i) {
        (void)timed.note(1000000000 + 4 * i * period, true);
        if (timed.on_refreshes() && back < 0) back = i - 200;
    }
    check(back >= 1 && back <= 70, "present timing's times on refreshes again: on refreshes within 70 stamps");
    // Another mode starts the judgement again: present wait's stamps on its refreshes give a grid.
    echo.mode(period);
    int fresh_from = -1;
    for (int i = 1; i <= 200; ++i) {
        (void)echo.note(9000000000 + 4 * i * period + wake(random), false);
        if (echo.on_refreshes() && fresh_from < 0) fresh_from = i;
    }
    check(fresh_from == first, "another mode: present wait's stamps on refreshes give a grid again");
}

// While the presents' proof holds presents at its probe rate, the steps leave the grid for the host's clock (P-363).
void test_steps_off_grid_while_probing() {
    using galaxy::VsyncGrid;
    VsyncGrid grid;
    const std::int64_t last = 10 * kHz60;
    grid.note(last, kHz60);
    std::int64_t slot = 0;
    std::int64_t frame_period = 0;
    check(galaxy::steps_off_grid(false, 48.0), "a probe at 48 Hz takes the steps off the grid");
    check(galaxy::steps_off_grid(true, 0.0), "a variable refresh display takes them off the grid");
    check(!galaxy::steps_off_grid(false, 0.0), "no probe, a fixed display: the steps keep the grid");
    check(!galaxy::steps_off_grid(false, 0.5), "no probe below 1 Hz");
    check(!grid.next_slot(kGamePeriod, 0, last + 1000, false, galaxy::steps_off_grid(false, 48.0), slot, frame_period),
          "while probing, no slot: the host's clock runs the step");
    check(grid.next_slot(kGamePeriod, 0, last + 1000, false, galaxy::steps_off_grid(false, 0.0), slot, frame_period),
          "once the proof is done, the grid's slots again");
}

int main() {
    test_steady();
    test_skipped_callbacks();
    test_rate_changes();
    test_stated_and_gaps();
    test_slots();
    test_every_rate();
    test_present_stamps();
    test_android_any_rate();
    test_grid_that_comes_and_goes();
    test_steps_off_grid_while_probing();
    test_stamps_off_refreshes();
    if (failures == 0) {
        std::printf("vsync grid tests: all pass\n");
    }
    return failures == 0 ? 0 : 1;
}
