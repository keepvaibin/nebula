#include "galaxy/frame_phase.h"
#include "galaxy/render/present_clock.h"
#include "galaxy/step_lock.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>

namespace {

using galaxy::host::FramePhase;
using galaxy::host::DisplayRefresh;

int g_failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

constexpr std::int64_t kFrame = 1'000'000'000 / 60;

// The time from a frame's present to the next refresh after it.
std::int64_t to_refresh(std::int64_t present, const DisplayRefresh& display) {
    std::int64_t left = (display.vblank_ns - present) % display.period_ns;
    return left < 0 ? left + display.period_ns : left;
}

// Frames of `work` on this display: the last frame's distance from its present to a refresh, the longest and shortest
// start-to-start times once settled.
struct Result {
    std::int64_t last_gap = 0;
    std::int64_t shortest = INT64_MAX;
    std::int64_t longest = 0;
};
Result run(const DisplayRefresh& display, std::int64_t work, std::int64_t frame = kFrame, int frames = 2000) {
    FramePhase phase;
    std::int64_t start = 12'345'678;
    Result result;
    for (int i = 0; i < frames; ++i) {
        const std::int64_t next = phase.next_start(start, work, frame, display, false);
        if (i > frames / 2) {
            result.shortest = std::min(result.shortest, next - start);
            result.longest = std::max(result.longest, next - start);
        }
        start = next;
    }
    result.last_gap = to_refresh(start + work, display);
    return result;
}

void test_counts() {
    const auto refreshes_per_frame = [](std::int64_t period, std::int64_t refresh) {
        return galaxy::step_lock_refreshes(period, refresh, false, false);
    };
    expect(refreshes_per_frame(kFrame, 1'000'000'000 / 60) == 1, "60 Hz: one refresh a frame");
    expect(refreshes_per_frame(kFrame, 16'683'350) == 1, "59.94 Hz: one refresh a frame");
    expect(refreshes_per_frame(kFrame, 1'000'000'000 / 120) == 2, "120 Hz: two");
    expect(refreshes_per_frame(kFrame, 1'000'000'000 / 240) == 4, "240 Hz: four");
    expect(refreshes_per_frame(kFrame, 1'000'000'000 / 144) == 0, "144 Hz: none fits");
    expect(refreshes_per_frame(kFrame, 1'000'000'000 / 75) == 0, "75 Hz: none fits");
    expect(refreshes_per_frame(kFrame, 0) == 0, "no display");
}

void test_settles() {
    for (const std::int64_t refresh : {std::int64_t{1'000'000'000 / 60}, std::int64_t{16'683'350}, std::int64_t{1'000'000'000 / 120}}) {
        const DisplayRefresh display{987'654, refresh};
        for (const std::int64_t work : {std::int64_t{1'000'000}, std::int64_t{3'000'000}, std::int64_t{5'000'000}}) {
            const Result r = run(display, work);
            expect(r.last_gap >= FramePhase::kMarginNs - 100'000 && r.last_gap <= FramePhase::kMarginNs + 2'000'000,
                   "a settled present lands just before a refresh");
            const std::int64_t step = galaxy::step_lock_refreshes(kFrame, refresh, false, false) * refresh;
            expect(std::llabs(r.shortest - step) <= 1'000 && std::llabs(r.longest - step) <= 1'000, "settled frames keep the display's period");
        }
    }
}

void test_free_running() {
    FramePhase phase;
    expect(phase.next_start(1000, 3'000'000, kFrame, std::nullopt, false) == 1000 + kFrame, "no display clock: the frame's period");
    expect(phase.next_start(1000, 3'000'000, kFrame, DisplayRefresh{0, 1'000'000'000 / 144}, false) == 1000 + kFrame, "144 Hz: the frame's period");
}

void test_budget() {
    FramePhase phase;
    const DisplayRefresh display{0, kFrame};
    std::int64_t start = 0;
    for (int i = 0; i < 4000; ++i) start = phase.next_start(start, 2'000'000, kFrame, display, false);
    expect(std::llabs(phase.budget_ns() - (2'000'000 + FramePhase::kMarginNs)) < 50'000, "the budget falls to the work and the margin");
    start = phase.next_start(start, 9'000'000, kFrame, display, false);
    expect(phase.budget_ns() == 9'000'000 + FramePhase::kMarginNs, "a longer frame raises it at once");
    const std::int64_t after = phase.budget_ns();
    start = phase.next_start(start, 500'000'000, kFrame, display, false);
    expect(phase.budget_ns() == after, "a stage's load says nothing");
    start = phase.next_start(start, kFrame - 1, kFrame, display, false);
    expect(phase.budget_ns() == kFrame - FramePhase::kMarginNs, "never more than a frame");
    (void)start;
    // One frame's move is bounded.
    FramePhase slow;
    const std::int64_t first = slow.next_start(0, 1'000'000, kFrame, DisplayRefresh{5'000'000, kFrame}, false);
    expect(std::llabs(first - kFrame) <= FramePhase::kSlewNs, "a start moves a little at a time");
}

void test_falls_back() {
    const DisplayRefresh display{0, kFrame};
    FramePhase phase;
    std::int64_t start = 1'000'000;
    for (int i = 0; i < 1000; ++i) start = phase.next_start(start, 3'000'000, kFrame, display, false);
    expect(!phase.plain(), "steady work keeps the phase");
    expect(phase.locked(), "and is locked to the display");
    // One missed frame (a hitch, a late present) keeps the phase and moves the next start by a slew at most; ten seconds on
    // another does too.
    for (int again = 0; again < 3; ++again) {
        const std::int64_t late = phase.next_start(start, phase.budget_ns() + 1'000'000, kFrame, display, false);
        expect(!phase.plain() && phase.locked() && std::llabs(late - (start + kFrame)) <= FramePhase::kSlewNs,
               "one missed frame keeps the phase");
        start = late;
        for (int i = 0; i < 600; ++i) start = phase.next_start(start, 3'000'000, kFrame, display, false);
    }
    // Missed again and again: plain pacing.
    std::int64_t missed = start;
    int misses = 0;
    while (!phase.plain() && misses < 20) {
        start = missed;
        missed = phase.next_start(start, kFrame - 1, kFrame, display, false);
        if (!phase.plain() && phase.budget_ns() >= kFrame - 1) break;
        ++misses;
        if (!phase.plain()) missed = phase.next_start(missed, 3'000'000, kFrame, display, false);
    }
    expect(phase.plain() && !phase.locked() && missed == start + kFrame && misses == FramePhase::kMissesKept + 1,
           "missed again and again: plain pacing at once");
    start = missed;
    for (int i = 0; i < FramePhase::kCalmFrames - 1; ++i) {
        const std::int64_t next = phase.next_start(start, 3'000'000, kFrame, display, false);
        expect(next == start + kFrame, "plain frames keep the plain period");
        start = next;
    }
    expect(phase.plain(), "plain until enough frames in a row stayed within the budget");
    start = phase.next_start(start, 3'000'000, kFrame, display, false);
    expect(!phase.plain() && phase.locked(), "the phase comes back once the work is calm again");
    // Work whose length is not known says nothing: the whole pause.
    FramePhase unknown;
    std::int64_t at_unknown = 1'000'000;
    for (int i = 0; i < 400 && !unknown.plain(); ++i) {
        at_unknown = unknown.next_start(at_unknown, i < 200 ? 3'000'000 : 3'500'000 + (i - 200) * 1'600'000, kFrame, display, false);
    }
    expect(unknown.plain(), "missed again and again");
    int pause = 0;
    for (; pause < 2 * FramePhase::kPlainFrames && unknown.plain(); ++pause) {
        at_unknown = unknown.next_start(at_unknown, 0, kFrame, display, false);
    }
    expect(pause == FramePhase::kPlainFrames, "with no work known the pause is the whole one");

    // R-008: with in-between pictures a step past its budget misses no refresh (its pictures start later, the display
    // lead takes it): the phase stays, the budget rises to it.
    FramePhase between;
    std::int64_t at = 1'000'000;
    for (int i = 0; i < 1000; ++i) at = between.next_start(at, 3'000'000, kFrame, display, true);
    const std::int64_t budget = between.budget_ns();
    const std::int64_t past = between.next_start(at, budget + 1'000'000, kFrame, display, true);
    expect(!between.plain() && between.budget_ns() > budget && std::llabs(past - (at + kFrame)) <= FramePhase::kSlewNs,
           "in-between pictures: a step past its budget keeps the phase");

    // Work near the frame's length leaves nothing to gain.
    FramePhase weak;
    std::int64_t weak_start = 0;
    for (int i = 0; i < 700; ++i) {
        const std::int64_t next = weak.next_start(weak_start, 13'000'000, kFrame, display, false);
        if (i > 2) expect(next == weak_start + kFrame, "a weak machine: plain pacing");
        weak_start = next;
    }
}

void test_in_step() {
    using galaxy::host::refreshes_in_step;
    const DisplayRefresh now{1'000'000'000, kFrame};
    expect(refreshes_in_step(1'000'000'000 - 30 * kFrame, now), "a fixed display's refreshes");
    expect(refreshes_in_step(1'000'000'000 - 30 * kFrame - 50'000, now), "rounding is in step");
    expect(!refreshes_in_step(1'000'000'000 - 30 * kFrame - kFrame / 3, now), "refreshes that follow something else are not");
    expect(!refreshes_in_step(0, DisplayRefresh{0, 0}), "no display");
}

// The lock rule (galaxy/step_lock.h): 0.2% with in-between pictures off, an exact multiple with them on. It was 1%
// here (and 3% on Android and Apple), so a 60.5 Hz panel set the game's speed, and with in-between pictures on a
// 59.94 Hz display ran the game 0.1% slow.
void test_lock_rule() {
    using galaxy::step_lock_refreshes;
    expect(step_lock_refreshes(kFrame, 16'683'350, false, false) == 1, "59.94 Hz, in-between pictures off: locked");
    expect(step_lock_refreshes(kFrame, 16'683'350, true, false) == 0, "59.94 Hz, in-between pictures on: exactly 60");
    expect(step_lock_refreshes(kFrame, 16'528'926, false, false) == 0, "60.5 Hz (0.8% off): exactly 60");
    expect(step_lock_refreshes(kFrame, 16'260'163, false, false) == 0, "61.5 Hz (2.5% off): exactly 60");
    expect(step_lock_refreshes(kFrame, 1'000'000'000 / 240, true, false) == 4, "240 Hz, in-between pictures on: locked");
    expect(step_lock_refreshes(kFrame, 1'000'000'000 / 120, true, false) == 2, "120 Hz, in-between pictures on: locked");
    expect(step_lock_refreshes(kFrame, 4'170'837, true, false) == 0, "239.76 Hz, in-between pictures on: exactly 60");
    // The frame phase: in-between pictures on a 59.94 Hz display keep the game's own period.
    FramePhase phase;
    const DisplayRefresh ntsc{987'654, 16'683'350};
    std::int64_t start = 0;
    bool own = true;
    for (int i = 0; i < 600; ++i) {
        const std::int64_t next = phase.next_start(start, 3'000'000, kFrame, ntsc, true);
        own = own && next - start == kFrame;
        start = next;
    }
    expect(own, "in-between pictures on at 59.94 Hz: every step exactly 60 Hz");
}

// I-013: a step's work is its own, from its moment to when the render thread had its list done (present_clock.h
// StepWork), not the time of the last real picture, which with in-between pictures is the arrival delay or nothing.
void test_step_work() {
    constexpr std::int64_t kMs = 1'000'000;
    galaxy::render::StepWork log;
    const std::int64_t step = 1'000'000'000;
    log.record(step, step + 5 * kMs);
    // Its real picture is shown at +30 ms, two steps on: the measure before (that picture's time less the step's
    // moment) gave 30 ms, or 0 when the real picture was never shown.
    const std::int64_t own_work = log.work(step);
    expect(own_work == 5 * kMs, "a step done at +5 ms whose real picture shows at +30 ms: work 5 ms");
    expect(log.work(step + kFrame) == 0, "a step not done yet: no work known");
    expect(log.work(0) == 0, "no step moment: no work");
    log.record(0, step);
    expect(log.work(0) == 0, "a list with no step moment is not kept");
    // The last eight steps are kept, each read by its own moment.
    for (int i = 0; i < 20; ++i) {
        const std::int64_t at = step + i * kFrame;
        log.record(at, at + (i + 1) * 100'000);
    }
    expect(log.work(step + 19 * kFrame) == 20 * 100'000, "the newest step's own work");
    expect(log.work(step + 12 * kFrame) == 13 * 100'000, "the eighth newest still kept");
    expect(log.work(step + 11 * kFrame) == 0, "older ones written over");
    // The phase from it: 5 ms of work lowers the budget to the work and the margin, where 30 ms (past the step) said
    // nothing and left it as it was.
    FramePhase own;
    FramePhase before;
    const DisplayRefresh display{0, 1'000'000'000 / 120};
    std::int64_t start_own = 0;
    std::int64_t start_before = 0;
    for (int i = 0; i < 4000; ++i) {
        start_own = own.next_start(start_own, own_work, kFrame, display, true);
        start_before = before.next_start(start_before, 30 * kMs, kFrame, display, true);
    }
    expect(std::llabs(own.budget_ns() - (5 * kMs + FramePhase::kMarginNs)) < 50'000,
           "the step's own 5 ms: the budget is the work and the margin");
    expect(before.budget_ns() != own.budget_ns(), "the real picture's 30 ms gave another budget");
}

// The fast boot's steps of 2 ms teach the phase nothing: play starts with the first budget, not one cut to half a
// millisecond, and is locked at once. A load's long steps in a closed wipe leave it locked, its budget as it was; in play
// the same steps are refreshes missed.
void test_boot_and_loads() {
    constexpr std::int64_t kMs = 1'000'000;
    const DisplayRefresh display{0, kFrame};
    FramePhase phase;
    std::int64_t start = 0;
    for (int i = 0; i < 1200; ++i) start = phase.next_start(start, i % 7 * kMs, 2 * kMs, display, false);
    expect(!phase.locked() && phase.state() == FramePhase::State::Starting, "a boot step follows its own period");
    start = phase.next_start(start, 2 * kMs, kFrame, display, false);
    expect(phase.locked() && phase.budget_ns() > 3 * kMs, "play after the fast boot is locked at once, with room");
    for (int i = 0; i < 400; ++i) start = phase.next_start(start, 2 * kMs, kFrame, display, false);
    const std::int64_t room = phase.budget_ns();
    expect(!phase.slewing(), "after a second the steps are at their place");
    for (const bool loading : {true, false}) {
        FramePhase now = phase;
        std::int64_t at = start;
        for (int i = 0; i < 12; ++i) at = now.next_start(at, (i % 2 != 0 ? 40 : 12) * kMs, kFrame, display, false, loading);
        expect(now.locked() == loading, "a load's long steps keep the lock, the same in play do not");
        if (loading) expect(now.budget_ns() == room, "a load's long steps leave the room as it was");
    }
}

// Steps that start 0.4 ms before a refresh, each done 0.9 ms after the next step's start (its present returned after that
// refresh): their 2 ms of work reach the phase a step later, so its budget comes down from a long start's and it locks.
void test_late_step_work() {
    constexpr std::int64_t kMs = 1'000'000;
    const DisplayRefresh display{0, kFrame};
    for (const bool again : {true, false}) {
        galaxy::render::StepWork log;
        galaxy::render::StepWorkReader reader;
        FramePhase phase;
        std::int64_t start = kFrame - 400'000;
        // The start's long steps: the budget past three quarters of a step.
        for (int i = 0; i < 10; ++i) start = phase.next_start(start, 15 * kMs, kFrame, display, false);
        std::int64_t before = 0;
        std::int64_t unrecorded = 0;
        for (int i = 0; i < 3000; ++i) {
            // Asked at `start`: the step before is not done yet, the one before that is.
            if (unrecorded != 0) log.record(unrecorded, unrecorded + 2 * kMs);
            const std::int64_t work = again ? reader.next(log, before) : log.work(before);
            unrecorded = before;
            before = start;
            start = phase.next_start(start, work, kFrame, display, false);
        }
        expect(phase.locked() == again, "a step's work known a step late still locks the phase");
    }
}

// The sample rates of the native plan's "Any refresh rate" paragraph (05-NATIVE-LANE-G.md): the named ones and 300
// random ones between 40 and 500 Hz from a fixed seed.
std::vector<double> sample_rates() {
    std::vector<double> rates{40.0, 48.0, 50.0, 59.94, 60.0, 72.0, 75.0, 82.37, 90.0, 100.0, 119.88, 120.0,
                              144.0, 165.0, 180.0, 200.0, 240.0, 360.0, 480.0, 500.0};
    std::mt19937 random(20261124u);
    std::uniform_real_distribution<double> any(40.0, 500.0);
    for (int i = 0; i < 300; ++i) rates.push_back(any(random));
    return rates;
}

// The refreshes a step must follow at `rate`, from the rate alone: 60, 120, 180, 240, 360 and 480 Hz take 1, 2, 3, 4, 6
// and 8; 59.94 and 119.88 Hz 1 and 2 with in-between pictures off. -1: a rate near a multiple of 60 that is not one of
// these (a random one within 0.5 % of it), which the test leaves out; 0: the host's own clock at exactly 60.
int expected_refreshes(double rate, bool in_between) {
    for (const int n : {1, 2, 3, 4, 6, 8}) {
        if (rate == 60.0 * n) return n;
    }
    if (rate == 59.94) return in_between ? 0 : 1;
    if (rate == 119.88) return in_between ? 0 : 2;
    const double multiple = std::round(rate / 60.0);
    if (multiple >= 1.0 && std::abs(rate / 60.0 - multiple) / multiple < 0.005) return -1;
    return 0;
}

// G2.1 proof 7: the step's decision at every sample rate, with in-between pictures on and off: the lock rule
// (step_lock_refreshes) and the frame phase (FramePhase::next_start). At a whole multiple the steps follow the grid at its
// refreshes and a settled present lands just before a refresh; at every other rate every step is exactly 60 Hz.
void test_every_rate() {
    unsigned wrong = 0;
    unsigned checked = 0;
    for (const bool in_between : {false, true}) {
        for (const double rate : sample_rates()) {
            const int expected = expected_refreshes(rate, in_between);
            if (expected < 0) continue;
            ++checked;
            const std::int64_t refresh = std::llround(1e9 / rate);
            bool ok = galaxy::step_lock_refreshes(kFrame, refresh, in_between, false) == expected;
            FramePhase phase;
            const DisplayRefresh display{987'654, refresh};
            std::int64_t start = 12'345'678;
            const std::int64_t first = start;
            int other = 0;  // locked steps a refresh shorter or longer: the game's clock kept (R-008)
            for (int i = 0; i < 1200; ++i) {
                const std::int64_t next = phase.next_start(start, 3'000'000, kFrame, display, in_between);
                if (i > 600) {
                    const std::int64_t d = next - start;
                    const bool whole = std::llabs(d - expected * refresh) <= 1'000;
                    other += !whole ? 1 : 0;
                    ok = ok && (expected == 0 ? d == kFrame
                                              : whole || std::llabs(std::llabs(d - expected * refresh) - refresh) <= 1'000);
                }
                start = next;
            }
            // With in-between pictures, two refreshes a step or more: 60 steps a second on the game's clock, within a
            // refresh and a half of it after 20 s, a step of another length only where the refreshes drifted half a
            // refresh from it. Else every locked step the display's whole refreshes.
            const bool clock = in_between && expected >= 2;
            ok = ok && (!clock || std::llabs(start - first - 1200 * kFrame) <= refresh * 3 / 2) && (clock || expected == 0 || other == 0) &&
                 other <= 1 + static_cast<int>(600 * std::llabs(expected * refresh - kFrame) / std::max<std::int64_t>(1, refresh / 2));
            if (expected != 0) {
                const std::int64_t gap = to_refresh(start + 3'000'000, display);
                ok = ok && gap >= FramePhase::kMarginNs - 100'000 && gap <= FramePhase::kMarginNs + 2'000'000;
            }
            if (!ok && wrong++ < 10u) {
                std::printf("  %.3f Hz, in-between pictures %s: expected %d refreshes a step\n", rate,
                            in_between ? "on" : "off", expected);
            }
        }
    }
    expect(checked > 600u, "most sample rates checked");
    expect(wrong == 0u, "every sample rate: the step locks at the multiples only, else exactly 60 Hz");
}

// R-008: a display a little off 240 Hz (239.966 Hz, the pace measures' monitor), in-between pictures on: locked, the
// steps keep 60 a second within 0.01 % over two minutes, each step four refreshes but the few that keep the game's
// clock (three or five), and every start at the same place before its refresh but for the slew after those.
void test_game_clock() {
    const std::int64_t refresh = std::llround(1e9 / 239.966);
    const DisplayRefresh display{0, refresh};
    FramePhase phase;
    std::int64_t start = 5'000'000;
    for (int i = 0; i < 600; ++i) start = phase.next_start(start, 2'000'000, kFrame, display, true);
    const std::int64_t first = start;
    int others = 0;
    bool spacing = true;
    constexpr int kSteps = 7200;
    for (int i = 0; i < kSteps; ++i) {
        const std::int64_t next = phase.next_start(start, 2'000'000, kFrame, display, true);
        const std::int64_t d = next - start;
        if (std::llabs(d - 4 * refresh) > 1'000) {
            ++others;
            spacing = spacing && std::llabs(std::llabs(d - 4 * refresh) - refresh) <= FramePhase::kSlewNs;
        }
        start = next;
    }
    const double rate = 1e9 * kSteps / static_cast<double>(start - first);
    std::printf("  239.966 Hz: %.4f steps a second, %d steps of other lengths\n", rate, others);
    expect(std::abs(rate - 60.0) <= 60.0 * 0.0001 && spacing && others >= 1 && others <= 8,
           "a display a little off 240 Hz: 60 steps a second, a refresh more or less now and then");

    // R-009: the step's work rising and falling (its start moving towards its place) never takes the step a refresh
    // back and forth: at 239.99 Hz, the pace measures' monitor, a step of another length at most once in 20 s.
    const std::int64_t near = std::llround(1e9 / 239.99);
    const DisplayRefresh pc{0, near};
    FramePhase moving;
    std::int64_t at = 5'000'000;
    std::uint32_t seed = 20261125u;
    int last_other = -100'000;
    int closest = 100'000;
    int moved = 0;
    for (int i = 0; i < 4 * kSteps; ++i) {
        seed = seed * 1'664'525u + 1'013'904'223u;
        // Work of 1 to 2 ms, a spike to 4.5 ms in one step of 64.
        const std::int64_t work = (seed >> 26) == 0u ? 4'500'000 : 1'000'000 + static_cast<std::int64_t>(seed >> 12) % 1'000'000;
        const std::int64_t next = moving.next_start(at, work, kFrame, pc, true);
        if (i >= 600 && std::llabs(next - at - 4 * near) > near / 2) {
            ++moved;
            closest = std::min(closest, i - last_other);
            last_other = i;
        }
        at = next;
    }
    std::printf("  239.99 Hz, the work moving: %d steps of other lengths, the closest %d steps apart\n", moved, closest);
    expect(closest >= 1200, "the work moving: no step a refresh back and forth");
}

// In-between pictures off at 240 Hz, work of 1.0 to 1.4 ms and a step of 2.4 ms in every 97 (R-009): once the long one
// is known, every present lands at least a millisecond before its refresh, and the step's place against the refreshes
// (which is when its picture shows after it) stays within a quarter of a millisecond.
void test_held_budget() {
    const DisplayRefresh display{0, 1'000'000'000 / 240};
    FramePhase phase;
    std::int64_t at = 3'210'000;
    std::uint32_t seed = 20261125u;
    std::vector<std::int64_t> places;
    std::int64_t closest = INT64_MAX;
    for (int i = 0; i < 7200; ++i) {
        seed = seed * 1'664'525u + 1'013'904'223u;
        const std::int64_t work = i % 97 == 0 ? 2'400'000 : 1'000'000 + static_cast<std::int64_t>(seed >> 12) % 400'000;
        const std::int64_t next = phase.next_start(at, work, kFrame, display, false);
        if (i >= 200) {
            closest = std::min(closest, to_refresh(at + work, display));
            places.push_back(to_refresh(at, display));
        }
        at = next;
    }
    std::vector<std::int64_t> sorted = places;
    std::sort(sorted.begin(), sorted.end());
    const std::int64_t median = sorted[sorted.size() / 2];
    int off = 0;
    for (const std::int64_t place : places) off += std::llabs(place - median) > 250'000 ? 1 : 0;
    std::printf("  240 Hz, in-between pictures off: closest present %.2f ms before its refresh, %d of %zu steps off "
                "their place\n", static_cast<double>(closest) / 1e6, off, places.size());
    expect(closest >= 1'000'000, "in-between pictures off: every present a millisecond before its refresh");
    expect(off == 0, "in-between pictures off: the step keeps its place against the refreshes");

    // Then a stage's transition: four steps of 3.8 ms within two seconds, within the budget (a step past it starts
    // plain pacing, which keeps the place anyway). The steps after each keep their place within a millisecond of where
    // they were: such steps are not held for the next 5 to 10 seconds.
    int moved = 0;
    for (int i = 0; i < 1200; ++i) {
        seed = seed * 1'664'525u + 1'013'904'223u;
        const bool burst = i >= 100 && i < 220 && i % 30 == 10;
        const std::int64_t work = burst                  ? 3'800'000
                                  : (7200 + i) % 97 == 0 ? 2'400'000
                                                         : 1'000'000 + static_cast<std::int64_t>(seed >> 12) % 400'000;
        const std::int64_t next = phase.next_start(at, work, kFrame, display, false);
        const bool after_burst = i >= 100 && !burst && (i - 10) % 30 > 3;
        if (after_burst && std::llabs(to_refresh(at, display) - median) > 1'000'000) ++moved;
        at = next;
    }
    std::printf("  240 Hz, in-between pictures off, four steps of 3.8 ms: %d steps after them moved over 1 ms\n", moved);
    expect(moved == 0, "in-between pictures off: a stage's few long steps leave the step's place");
}

}  // namespace

// A period of 0 or less, or a refresh of 0 or less (a caller's fault): every next start is after the last by the shortest
// period at least (never at or before it: frames due at once without end), and the budget never goes below 0, so frames
// with a sound period after it are paced as before.
void test_bad_period() {
    FramePhase phase;
    std::int64_t start = 1'000'000'000;
    bool after = true;
    for (int i = 0; i < 100; ++i) {
        const std::int64_t next = phase.next_start(start, 2'000'000, i % 2 == 0 ? 0 : -kFrame, std::nullopt, false);
        after &= next - start >= FramePhase::kLeastPeriodNs;
        start = next;
    }
    expect(after, "a period of 0 or less: each start the shortest period after the last at least");
    expect(phase.budget_ns() >= 0, "the budget never below 0");
    const DisplayRefresh none{start, 0, false};
    const std::int64_t next = phase.next_start(start, 2'000'000, kFrame, none, false);
    expect(next == start + kFrame, "a refresh period of 0 is no refresh: plain pacing at the frame period");
    expect(phase.budget_ns() == 2'000'000 + FramePhase::kMarginNs, "a sound period: the budget is the work's again");
    const DisplayRefresh display{0, kFrame, false};
    const Result r = run(display, 4'000'000);
    expect(r.shortest >= kFrame - FramePhase::kSlewNs && r.longest <= kFrame + FramePhase::kSlewNs,
           "a sound period after it is paced on the display as ever");
}

int main() {
    test_counts();
    test_lock_rule();
    test_settles();
    test_free_running();
    test_budget();
    test_falls_back();
    test_in_step();
    test_step_work();
    test_late_step_work();
    test_boot_and_loads();
    test_every_rate();
    test_game_clock();
    test_held_budget();
    test_bad_period();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "frame phase tests passed\n";
    return 0;
}
