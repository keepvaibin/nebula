// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Tests of the presentation times (present_slots.h) with simulated displays: interpolated pictures at refresh rates
// that are and are not multiples of 60, one and two vsyncs apart, and the game's own frames, under steady, varying and
// spiking GPU loads. The motion is even when the time from each picture's moment to when it was shown matches the
// picture before it's; it may change only where the pipeline depth does, and around a hitch.
#include "galaxy/render/present_slots.h"

#include "galaxy/game_step.h"
#include "galaxy/launch_args.h"
#include "galaxy/math/latency_policy.h"
#include "galaxy/math/slot_phase.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace galaxy::render;

namespace {

int failures = 0;

// A fixed-seed generator: the same run every time.
struct Random {
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    double next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<double>(state >> 11) / static_cast<double>(1ull << 53);
    }
};

enum class Load { Steady, Varying, Spikes };
const char* load_name(Load load) {
    return load == Load::Steady ? "steady" : load == Load::Varying ? "varying" : "spikes";
}

// The compositor latches a picture this long before the vsync it is shown at.
constexpr std::int64_t kLatchNs = 2'000'000;
// The CPU's part of each picture before the GPU starts it.
constexpr std::int64_t kCpuNs = 1'000'000;
// The past presentation times come back this many presents later.
constexpr std::size_t kFeedbackLag = 3u;
constexpr double kSeconds = 60.0;

// What VK_GOOGLE_display_timing tells of a present as Android's loader works it out (swapchain.cpp TimingInfo::calculate):
// the margin from the picture being ready to the compositor's latch of the refresh that showed it, and the earliest
// refresh, moved back a refresh at a time (the refresh taken off the margin each time) while the margin is over a refresh
// and that refresh is still after the latch.
struct Told {
    std::int64_t earliest, margin;
};
Told told(std::int64_t actual, std::int64_t ready, std::int64_t latch, std::int64_t vsync) {
    const std::int64_t latched = actual - latch;
    std::int64_t margin = latched - ready;
    std::int64_t early = actual;
    while (margin > vsync && early - vsync > latched) {
        early -= vsync;
        margin -= vsync;
    }
    return {early, margin};
}

struct Result {
    unsigned uneven = 0;          // after the first 5 s: pictures shown a different time after their moment than the
                                  // picture before, with the same depth
    unsigned uneven_hitch = 0;    // of them, those within a few pictures of a hitch
    unsigned changes_late = 0;    // depth changes in the last 30 s
    unsigned skips = 0;           // slots the renderer skipped for a lower depth
    std::int64_t depth_most = 0;
    std::int64_t latency_last = 0;  // the last picture's time from its moment to when it was shown
};

// Interpolated pictures `slot_vsyncs` vsyncs apart on an `hz` display. The render thread renders each at its slot's
// moment (skipping a slot when the presentation times ask), the CPU takes 1 ms and the GPU a share of the present
// period, one picture at a time. The compositor shows a picture at the first vsync at or after the one it asked for
// that it was latched for, and after the picture before it.
Result run(double hz, unsigned slot_vsyncs, Load load) {
    const std::int64_t vsync = std::llround(1e9 / hz);
    const std::int64_t step = vsync * slot_vsyncs;
    const std::int64_t grid = 1'000'000'000;  // a vblank
    auto vsync_at_or_after = [&](std::int64_t t) { return grid + (t - grid + vsync - 1) / vsync * vsync; };
    PresentSlots slots;
    Random random;
    struct Pending {
        std::int64_t requested, earliest, actual, need;
    };
    std::deque<Pending> feedback;
    struct Shown {
        std::int64_t latency, depth;
        bool hitch;
    };
    std::vector<Shown> shown;
    std::int64_t gpu_free = 0;
    std::int64_t last_actual = 0;
    unsigned hitch_left = 0;
    Result result;
    const std::int64_t end = grid + static_cast<std::int64_t>(kSeconds * 1e9);
    unsigned i = 0;
    for (std::int64_t moment = grid; moment < end; moment += step, ++i) {
        while (feedback.size() > kFeedbackLag) {
            const Pending& p = feedback.front();
            slots.observe(p.requested, p.earliest, p.actual, p.need, step, vsync / 2);
            feedback.pop_front();
        }
        PresentClock clock;
        clock.by_moment = true;
        clock.moment = moment;
        clock.grid = grid;
        clock.vsync = vsync;
        clock.step = step;
        const std::int64_t slot = slots.place(clock);
        if (slots.take_skip()) {
            moment += step;
            ++result.skips;
        }
        double share = 0.6;
        bool hitch = false;
        if (load == Load::Varying) {
            share = 0.35 + 0.5 * random.next();
        } else if (load == Load::Spikes) {
            share = 0.4 + 0.2 * random.next();
            if (i % 700u == 350u) {
                share = 2.5;  // a shader compiled, a stage loading
                hitch = true;
            }
        }
        hitch_left = hitch ? 4u : (hitch_left > 0u ? hitch_left - 1u : 0u);
        const std::int64_t ready = std::max(clock.moment + kCpuNs, gpu_free) + std::llround(share * static_cast<double>(step));
        gpu_free = ready;
        std::int64_t earliest = vsync_at_or_after(ready + kLatchNs);
        if (last_actual != 0) earliest = std::max(earliest, last_actual + vsync);
        const std::int64_t actual = std::max(earliest, vsync_at_or_after(slot - vsync / 2));
        last_actual = actual;
        const Told t = told(actual, ready, kLatchNs, vsync);
        feedback.push_back({slot, earliest, actual, PresentSlots::need_of(t.earliest, t.margin, clock.moment)});
        shown.push_back({actual - clock.moment, slots.depth_used(), hitch_left > 0u});
        result.depth_most = std::max(result.depth_most, slots.depth_used());
    }
    const auto per_second = static_cast<std::size_t>(1e9 / static_cast<double>(step));
    for (std::size_t k = std::max<std::size_t>(5u * per_second, 1u); k < shown.size(); ++k) {
        if (shown[k].depth != shown[k - 1].depth) {
            if (k >= shown.size() - 30u * per_second) ++result.changes_late;
            continue;
        }
        if (std::llabs(shown[k].latency - shown[k - 1].latency) > vsync / 2) {
            ++result.uneven;
            if (shown[k].hitch || shown[k - 1].hitch) ++result.uneven_hitch;
        }
    }
    result.latency_last = shown.back().latency;
    return result;
}

void check_rate(double hz, unsigned slot_vsyncs) {
    const std::int64_t vsync = std::llround(1e9 / hz);
    const std::int64_t step = vsync * slot_vsyncs;
    for (Load load : {Load::Steady, Load::Varying, Load::Spikes}) {
        const Result r = run(hz, slot_vsyncs, load);
        auto fail = [&](const char* what) {
            std::printf("FAIL: %s (%.2f Hz, a picture every %u vsyncs, %s load): uneven %u (at a hitch %u), depth "
                        "changes in the last 30 s %u, skips %u, depth at most %.2f ms, latency at the end %.2f ms\n",
                        what, hz, slot_vsyncs, load_name(load), r.uneven, r.uneven_hitch, r.changes_late, r.skips,
                        r.depth_most / 1e6, r.latency_last / 1e6);
            ++failures;
        };
        if (r.uneven != r.uneven_hitch) fail("a picture shown unevenly away from a hitch");
        if (load != Load::Spikes && r.uneven != 0u) fail("a picture shown unevenly under a load the GPU keeps up with");
        if (load != Load::Spikes && r.changes_late != 0u) fail("the depth still changing after 30 s");
        if (r.depth_most > 4 * galaxy::kGameStepNs + vsync) fail("a depth over four frames");
        if (load == Load::Steady) {
            // What the GPU's work asks (a game that does not tell its moments: the depth moves at every window): the
            // least whole vsync at or above the time from the moment to the latch the picture was ready for, with the
            // 1 ms guard, and never under the least.
            const std::int64_t least = (PresentSlots::kLeastDepthNs + vsync - 1) / vsync * vsync;
            const std::int64_t need = kCpuNs + std::llround(0.6 * static_cast<double>(step)) + kLatchNs;
            const std::int64_t asked = (need + PresentDepth::kGuardNs + vsync - 1) / vsync * vsync;
            if (r.latency_last != std::max(least, asked)) fail("the depth not what the GPU's work asks");
        }
    }
}

// The game's own frames on a display whose rate is a multiple of 60: each a frame period after the one before.
void check_frames(double hz) {
    const std::int64_t vsync = std::llround(1e9 / hz);
    const std::int64_t period = galaxy::kGameStepNs / vsync * vsync;
    PresentSlots slots;
    std::int64_t last = 0;
    unsigned uneven = 0;
    for (unsigned i = 0; i < 600u; ++i) {
        PresentClock clock;
        clock.frame_start = 1'000'000'000 + static_cast<std::int64_t>(i) * period;
        clock.period = period;
        clock.vsync = vsync;
        clock.step = period;
        const std::int64_t slot = slots.place(clock);
        if (i > 0u && slot - last != period) ++uneven;
        last = slot;
    }
    if (uneven != 0u) {
        std::printf("FAIL: game frames not a frame period apart (%.2f Hz): %u\n", hz, uneven);
        ++failures;
    }
}

// A queue that keeps the newest picture alone (MAILBOX; Android's async BufferQueue): a picture waits until the first
// refresh it was ready 2 ms before and its asked-for time has come, and a present replaces the one waiting. Pictures one
// refresh apart at 120 Hz, each ready up to 60 % of a refresh late. Untimed, nearly every one is shown; held for a slot two
// refreshes ahead (the least depth at 120 Hz), each is replaced by the next before its slot: the rule presents_timed keeps.
unsigned shown_by_newest_picture_queue(bool timed) {
    const std::int64_t vsync = std::llround(1e9 / 120.0);
    const std::int64_t grid = 1'000'000'000;
    Random random;
    struct Waiting {
        std::int64_t ready, wanted;
    };
    bool waiting = false;
    Waiting picture{};
    unsigned shown = 0;
    std::int64_t refresh = grid;
    for (unsigned i = 0; i < 1200u; ++i) {
        const std::int64_t ready = grid + static_cast<std::int64_t>(i) * vsync +
                                   static_cast<std::int64_t>(random.next() * 0.6 * static_cast<double>(vsync));
        // The refreshes before this present latch what waits.
        for (; refresh < ready; refresh += vsync) {
            if (waiting && picture.ready <= refresh - kLatchNs && picture.wanted <= refresh) {
                ++shown;
                waiting = false;
            }
        }
        picture = {ready, timed ? ready + 2 * vsync : 0};
        waiting = true;  // in place of any picture still waiting
    }
    return shown;
}

void check_swap_queues() {
    static_assert(presents_timed(SwapQueue::EveryPicture) && !presents_timed(SwapQueue::NewestPicture) &&
                  !presents_timed(SwapQueue::Tearing));
    static_assert(pictures_on_refreshes(SwapQueue::EveryPicture) && pictures_on_refreshes(SwapQueue::NewestPicture) &&
                  !pictures_on_refreshes(SwapQueue::Tearing));
    const unsigned untimed = shown_by_newest_picture_queue(false);
    const unsigned timed = shown_by_newest_picture_queue(true);
    if (untimed < 1080u || timed * 2u >= untimed) {
        std::printf("FAIL: a newest-picture queue showed %u of 1200 untimed and %u timed\n", untimed, timed);
        ++failures;
    }
}

}  // namespace

// After a second of late presents, calm ones, in a game that does not tell its moments (the depth moves at every window):
// the time until the depth comes down again is the same at every rate (windows are seconds of shown times, not counts of
// presents: at 240 Hz a count would be a quarter of the time at 60).
std::int64_t ms_to_step_down(double hz) {
    const std::int64_t vsync = std::llround(1e9 / hz);
    const std::int64_t grid = 1'000'000'000;
    PresentSlots slots;
    std::int64_t raised = 0;
    for (std::int64_t moment = grid;; moment += vsync) {
        PresentClock clock;
        clock.by_moment = true;
        clock.moment = moment;
        clock.grid = grid;
        clock.vsync = vsync;
        clock.step = vsync;
        const std::int64_t slot = slots.place(clock);
        const std::int64_t depth = slots.depth_used();
        raised = std::max(raised, depth);
        if (slots.take_skip()) {
            moment += vsync;  // a picture fewer: the depth comes down a vsync
        }
        if (moment - grid < 1'500'000'000) {
            // Late by a vsync (missed by less than two frame periods: the device's pace): it needed a vsync more.
            slots.observe(slot, slot + vsync, slot + vsync, depth + vsync, vsync, vsync / 2);
        } else {
            slots.observe(slot, slot, slot, 5'000'000, vsync, vsync / 2);
            if (depth < raised) {
                return (moment - grid) / 1'000'000;
            }
        }
        if (moment - grid > 120'000'000'000) {
            return -1;
        }
    }
}

void check_windows_by_time() {
    const std::int64_t at60 = ms_to_step_down(60.0);
    for (double hz : {120.0, 144.0, 240.0, 360.0}) {
        const std::int64_t ms = ms_to_step_down(hz);
        // One window (a second) of difference at most: windows start at different presents.
        if (at60 < 0 || ms < 0 || std::llabs(ms - at60) > 1100) {
            std::printf("FAIL: the depth comes down after %lld ms at %.0f Hz, %lld ms at 60 Hz\n",
                        static_cast<long long>(ms), hz, static_cast<long long>(at60));
            ++failures;
        }
    }
}

// The depth's moments (brief AD, G10.5m): in play it holds but for a lasting spell, one step a spell: up after three late
// windows of four, down after eight clean windows whose needs ask less; where it may move (a closed wipe, a scene loading)
// it goes to what the needs ask, down as well as up; a load's worst is kept for the next four loads while they load, and a
// load's end takes play's needs again; a stall's need sizes nothing; a game that does not tell moves at every window.
// Depths in refreshes of 240 Hz.
void check_moments() {
    const std::int64_t vsync = 4'166'667;
    const auto refreshes = [vsync](std::int64_t ns) { return static_cast<long long>((ns + vsync / 2) / vsync); };
    const auto fail = [&](const char* what, std::int64_t got, long long wanted) {
        std::printf("FAIL: depth moments: %s: %lld refreshes, %lld wanted\n", what, refreshes(got), wanted);
        ++failures;
    };
    std::int64_t t = 1'000'000'000;
    // Presents a vsync apart for `ns`, each needing `need` and shown `late` after its slot.
    const auto run = [&](PresentDepth& depth, std::int64_t ns, std::int64_t need, std::int64_t late) {
        for (const std::int64_t end = t + ns; t < end; t += vsync) {
            (void)depth.depth(3 * vsync, vsync, 8 * vsync, vsync);
            depth.observe(t, t + late, t + late, need, vsync, vsync / 2);
        }
        return depth.depth(3 * vsync, vsync, 8 * vsync, vsync);
    };
    PresentDepth depth;
    depth.allow(false, false);  // play
    if (const auto d = run(depth, 9'000'000'000, vsync, 0); refreshes(d) != 2) fail("a clean spell in play lowers it a step", d, 2);
    if (const unsigned steps = depth.take_steps_in_play(); steps != 1u) fail("the step down is one event", steps * vsync, 1);
    depth.allow(true, true);  // a closed wipe
    // 4.17 ms and the 1 ms guard: two refreshes.
    if (const auto d = run(depth, 1'500'000'000, vsync, 0); refreshes(d) != 2) fail("a wipe takes it to the needs", d, 2);
    depth.allow(false, false);
    // In play late by two refreshes (needing 3.5): two late windows are no lasting spell; the third is, one step up. (Shown
    // two refreshes late, the windows close two presents sooner: 2 s holds two windows, 2.5 s three.)
    if (const auto d = run(depth, 2'000'000'000, 7 * vsync / 2, 2 * vsync); refreshes(d) != 2) fail("two late windows hold it", d, 2);
    if (const auto d = run(depth, 1'000'000'000, 7 * vsync / 2, 2 * vsync); refreshes(d) != 3) fail("one step up in play", d, 3);
    if (const unsigned steps = depth.take_steps_in_play(); steps != 1u) fail("one step up is one event", steps * vsync, 1);
    depth.allow(true, true);
    // The next wipe: the play's needs within the last 8 s (3.5 refreshes and the guard: 4).
    if (const auto d = run(depth, 1'500'000'000, vsync, 0); refreshes(d) != 4) fail("the wipe after holds play's needs", d, 4);
    depth.allow(false, false);

    // A stall's need (more than two game steps above the depth) sizes nothing where the depth may move.
    PresentDepth stalled;
    stalled.allow(true, true);
    run(stalled, 1'500'000'000, vsync, 0);
    if (const auto d = run(stalled, 1'500'000'000, 3 * vsync + 3 * galaxy::kGameStepNs, 0); refreshes(d) != 2)
        fail("a stall's need left out", d, 2);

    // A load's worst is kept for the next four loads: a load needing 5 refreshes, then loads needing 1.
    PresentDepth loads;
    loads.allow(true, true);
    if (const auto d = run(loads, 2'000'000'000, 5 * vsync, 0); refreshes(d) != 6) fail("a load's need", d, 6);
    for (int load = 1; load <= 5; ++load) {
        loads.allow(false, false);
        run(loads, 9'000'000'000, vsync, 0);
        loads.allow(true, true);
        const std::int64_t d = run(loads, 1'500'000'000, vsync, 0);
        if (refreshes(d) != (load <= 4 ? 6 : 2)) fail(load <= 4 ? "the load kept for four loads" : "the fifth load after it forgets it", d,
                                                      load <= 4 ? 6 : 2);
    }

    // Not told: at every window to the needs, at once.
    PresentDepth untold;
    if (const auto d = run(untold, 1'500'000'000, 7 * vsync / 2, 2 * vsync); refreshes(d) != 4) fail("not told: to the needs at once", d, 4);
    if (const unsigned steps = untold.take_steps_in_play(); steps != 0u) fail("not told: no step in play", steps * vsync, 0);
}

// R-010: a load's end with no window of play yet is at play's depth before any need, in whole units of the period read then.
// Main's Vulkan run on the PC (R3.2a's landing, 240 Hz, a queue of one: `initial` the least, one refresh): the first call read
// the refresh as 4167.3 us, the boot load's end as 4166.8 us; the first call's `initial` rounded up in the shorter unit was two
// refreshes. The lead rose a refresh at the load's end (covered=0), carried into play, and came down there about 25 s later
// (the clean windows' step), a 4.17 ms jump. Here: the boot and the title in play (a stage load's quiet: no need counted), the
// galaxy's load with late windows asking two refreshes (the load's target), the period read 500 ns shorter by then; the load's
// end is at one refresh, and play's clean windows hold it, no step.
void check_load_end_play_depth() {
    const std::int64_t vsync = 4'166'667;
    const auto refreshes = [vsync](std::int64_t ns) { return static_cast<long long>((ns + vsync / 2) / vsync); };
    std::int64_t t = 1'000'000'000;
    PresentDepth depth;
    // Presents a refresh apart; the depth asked as the display model does with a queue of one: `initial` and the least one
    // unit (the period read as `unit`), the most two.
    const auto run = [&](std::int64_t ns, std::int64_t need, std::int64_t late, std::int64_t unit, bool move, bool load) {
        for (const std::int64_t end = t + ns; t < end; t += vsync) {
            depth.allow(move, load);
            depth.observe(t, t + late, t + late, need, vsync, vsync / 2);
            (void)depth.depth(unit, unit, 2 * unit, unit);
        }
        return depth.depth(unit, unit, 2 * unit, unit);
    };
    depth.quiet(t);  // a stage load: the boot and the title in play, no need counted
    run(1'500'000'000, 2'900'000, 0, 4'167'300, false, false);
    depth.quiet(t);
    const std::int64_t loaded = run(3'500'000'000, 3 * vsync / 2, vsync, 4'166'800, true, true);  // the load's late windows
    const std::int64_t ended = run(vsync, 2'900'000, 0, 4'166'800, false, false);
    const std::int64_t played = run(10'000'000'000, 2'900'000, 0, 4'166'800, false, false);
    const unsigned steps = depth.take_steps_in_play();
    if (refreshes(loaded) != 2 || refreshes(ended) != 1 || refreshes(played) != 1 || steps != 0u) {
        std::printf("FAIL: a load's end takes play's depth: in the load %lld refreshes (2 wanted), at its end %lld (1), after 10 s of "
                    "play %lld (1), %u steps in play (0)\n", refreshes(loaded), refreshes(ended), refreshes(played), steps);
        ++failures;
    }
}

// G10.14, lever 1: the tight figure is the GPU's time against the room the depth leaves it. At 60 Hz and two refreshes, a
// need of 30 ms of which 8 ms is the GPU's is not tight (8 of 11.3 ms), though it is 0.9 of the depth (tight against the
// whole depth, --diagnostics tight-whole); 11 ms of GPU in a need of 33 is (11 of 11.3).
void check_tight_gpu_room() {
    const std::int64_t vsync = 16'666'667;
    const auto share = [vsync](std::uint64_t diagnostics, std::int64_t gpu) {
        galaxy::g_launch_args.diagnostics = diagnostics;
        PresentDepth depth;
        depth.allow(false, false);
        for (std::int64_t t = 1'000'000'000; t < 3'500'000'000; t += vsync) {
            (void)depth.depth(2 * vsync, vsync, 4 * vsync, vsync);
            depth.gpu(gpu);
            depth.observe(t, t, t, 22'000'000 + gpu, vsync, vsync / 2);
        }
        galaxy::g_launch_args.diagnostics = 0u;
        return depth.ready_tight();
    };
    if (share(0u, 8'000'000) != 0.0 || share(galaxy::kDiagnoseTightWhole, 8'000'000) != 1.0 || share(0u, 11'000'000) != 1.0) {
        std::printf("FAIL: the tight figure against the GPU's room: %.2f (0 wanted), whole depth %.2f (1), at 11 ms %.2f (1)\n",
                    share(0u, 8'000'000), share(galaxy::kDiagnoseTightWhole, 8'000'000), share(0u, 11'000'000));
        ++failures;
    }
}

// The need is the same however late a present was shown (a refresh or two after the earliest it could have been: the
// depth plant, --diagnostics pace-depth, asks one later): Android tells the margin against the earliest refresh, and from
// the refresh that showed it the need would be the depth asked.
void check_need_of() {
    const std::int64_t vsync = std::llround(1e9 / 60.0);
    const std::int64_t latch = vsync + 2'000'000;
    const std::int64_t moment = 1'000'000'000;
    const std::int64_t ready = moment + 12'000'000;
    const std::int64_t wanted = ready + latch - moment;
    const std::int64_t earliest = moment + 2 * vsync;  // the first refresh latched after `ready`
    for (std::int64_t later = 0; later <= 2; ++later) {
        const Told t = told(earliest + later * vsync, ready, latch, vsync);
        const std::int64_t need = PresentSlots::need_of(t.earliest, t.margin, moment);
        const std::int64_t by_shown = PresentSlots::need_of(earliest + later * vsync, t.margin, moment);
        if (need != wanted || (later > 0 && by_shown == wanted)) {
            std::printf("FAIL: the need of a present shown %lld refreshes late: %.2f ms (by the shown refresh %.2f), %.2f wanted\n",
                        static_cast<long long>(later), need / 1e6, by_shown / 1e6, wanted / 1e6);
            ++failures;
        }
    }
}

// G10.6: the ready-time figure the arbiter reads. In play at two refreshes, a window of needs at half the depth leaves
// none past three quarters of it; a window with one need in five at nine tenths of it gives about a fifth, past the
// arbiter's tenth; the depth itself holds (no picture was late).
void check_ready_tight() {
    const std::int64_t vsync = std::llround(1e9 / 60.0);
    PresentDepth depth;
    depth.allow(false, false);
    const std::int64_t d = depth.depth(2 * vsync, PresentSlots::kLeastDepthNs, 4 * vsync, vsync);
    std::int64_t at = 1'000'000'000;
    const auto feed = [&](int n, int tight_every) {
        for (int i = 0; i < n; ++i) {
            const std::int64_t need = tight_every != 0 && i % tight_every == 0 ? d * 9 / 10 : d / 2;
            depth.observe(at, at, at, need, vsync, vsync / 2);
            at += vsync;
        }
    };
    const bool none_before = depth.ready_tight() == 0.0;
    feed(61, 0);
    const double calm = depth.ready_tight();
    feed(60, 5);
    const double tight = depth.ready_tight();
    const std::int64_t after = depth.depth(2 * vsync, PresentSlots::kLeastDepthNs, 4 * vsync, vsync);
    if (!none_before || calm != 0.0 || tight < 0.15 || tight > 0.25 || after != d) {
        std::printf("FAIL: the ready-time figure: before %d, calm %.3f, one in five tight %.3f (0.15 to 0.25), depth %.2f ms of %.2f\n",
                    none_before ? 1 : 0, calm, tight, after / 1e6, d / 1e6);
        ++failures;
    }
}

// G10.5's proof 1 on a simulated display that latches a picture a refresh and 2 ms before the refresh it shows (the
// compositor latches at the vsync before), pictures a vsync apart each ready a set time after its moment, the presentation
// times back three presents later, and two pictures due at one refresh: the newer shown (the queue drops the older).
struct Stage {
    explicit Stage(double hz) : vsync(std::llround(1e9 / hz)), latch(vsync + 2'000'000) {}
    std::int64_t vsync, latch;
    std::int64_t grid = 1'000'000'000;
    std::int64_t moment = 1'000'000'000;
    PresentSlots slots;
    struct Pending {
        std::int64_t requested, earliest, actual, need;
    };
    std::deque<Pending> feedback;
    unsigned late = 0;
    unsigned steps = 0;
    unsigned quiet_late = 0;
    std::int64_t deep_ns = 0;
    unsigned images = 0u;               // the swap chain's images (0: as many as the depth asks)
    bool told_images = true;            // the clock is told them (PresentClock::images; false: the depth before)
    std::deque<std::int64_t> shown_at;  // the latest presents' shown times, the newest last
    unsigned lost = 0u;                 // slots no picture was drawn for: the render thread waited for an image past them
    // `covered`: 1 a closed wipe or a scene loading, 0 play, -1 a game that does not tell (lead_covered).
    void play(std::int64_t ns, std::int64_t ready_ns, int covered) {
        for (const std::int64_t end = moment + ns; moment < end; moment += vsync) {
            slots.allow(covered != 0, covered == 1);
            while (feedback.size() > kFeedbackLag) {
                const Pending& p = feedback.front();
                slots.observe(p.requested, p.earliest, p.actual, p.need, vsync, vsync / 2);
                feedback.pop_front();
            }
            steps += slots.take_steps_in_play();
            quiet_late += slots.take_quiet_late();
            deep_ns += slots.take_deep_ns();
            PresentClock clock;
            clock.by_moment = true;
            clock.moment = moment;
            clock.grid = grid;
            clock.vsync = vsync;
            clock.step = vsync;
            clock.images = told_images ? images : 0u;
            const std::int64_t slot = slots.place(clock);
            const std::int64_t reference = slots.reference();
            if (slots.take_skip()) moment += vsync;
            // An image to draw into: one is free once the picture presented images - 1 ago is on the display (the one
            // before it let go, the ones after it waiting for their slots). The wait is in the picture's ready time.
            std::int64_t start = clock.moment;
            if (images > 1u && shown_at.size() >= images - 1u) {
                start = std::max(start, shown_at[shown_at.size() - (images - 1u)]);
            }
            const std::int64_t ready = start + ready_ns;
            const std::int64_t earliest = grid + (ready + latch - grid + vsync - 1) / vsync * vsync;
            const std::int64_t actual = std::max(earliest, slot);
            if (actual > slot + vsync / 2) ++late;
            const Told t = told(actual, ready, latch, vsync);
            feedback.push_back({slot, t.earliest, actual, PresentSlots::need_of(t.earliest, t.margin, reference)});
            shown_at.push_back(actual);
            if (shown_at.size() > 16u) shown_at.pop_front();
            // The next picture is drawn for a slot after the wait: the slots it passed have none.
            for (; moment + vsync < start; moment += vsync) ++lost;
        }
    }
    [[nodiscard]] long long refreshes() const { return (slots.depth_used() + vsync / 2) / vsync; }
};

void check_ready_time_proofs() {
    constexpr std::int64_t s = 1'000'000'000;
    const auto fail = [](const char* what, long long got, long long wanted) {
        std::printf("FAIL: G10.5 proof 1: %s: %lld, %lld wanted\n", what, got, wanted);
        ++failures;
    };
    // (a) A ready time of 12 ms at 60 Hz: two refreshes (12 + 18.67 + the 1 ms guard). Play starts at its depth before any
    // need, one period (A2.1): its first windows, a lasting late spell, step it up once to two. A burst of 30 ms in play,
    // another spell, steps it up once to three; the clean spell after it, eight windows past the burst, takes it back to
    // two in play (one step down, the third event); the wipe after holds two. The margin rule before G10.5 held three for good
    // here: Android's margin is under a refresh (its loader takes whole refreshes off it), never the refresh and 2 ms the
    // rule stepped down at.
    {
        Stage st(60.0);
        st.play(3 * s, 12'000'000, 1);  // the boot's load
        if (st.refreshes() != 2) fail("(a) after the boot's load, refreshes", st.refreshes(), 2);
        st.play(5 * s, 12'000'000, 0);
        st.play(5 * s, 30'000'000, 0);
        if (st.refreshes() != 3 || st.steps != 2u) fail("(a) the burst in play: refreshes (one step up)", st.refreshes() * 10 + st.steps, 32);
        st.play(10 * s, 12'000'000, 0);
        if (st.refreshes() != 2 || st.steps != 3u) fail("(a) 10 s of play after the burst: refreshes (one step down)", st.refreshes() * 10 + st.steps, 23);
        st.play(s + s / 2, 12'000'000, 1);  // a scene change under a closed wipe
        if (st.refreshes() != 2) fail("(a) the wipe after the burst: refreshes", st.refreshes(), 2);
        const unsigned late = st.late;
        st.play(5 * s, 12'000'000, 0);
        if (st.late != late || st.steps != 3u) fail("(a) play after: late pictures", st.late - late, 0);
        // A game that does not tell: the depth follows the needs and is back within 10 s too.
        Stage untold(60.0);
        untold.play(3 * s, 12'000'000, -1);
        untold.play(5 * s, 30'000'000, -1);
        if (untold.refreshes() != 3) fail("(a) not told, the burst: refreshes", untold.refreshes(), 3);
        untold.play(10 * s, 12'000'000, -1);
        if (untold.refreshes() != 2) fail("(a) not told, 10 s after the burst: refreshes", untold.refreshes(), 2);
    }
    // (b) A ready time of 20 ms at 60 Hz: three refreshes (20 + 18.67 + 1 = 39.67 ms), above two game steps: the fault
    // state. The boot's load ends at play's depth before any (one period, A2.1; the slots come down to it a vsync a
    // picture): its late windows in play, two lasting spells, step it up twice to three (each miss of two refreshes from
    // one counts: a depth can cover it), held then with no picture late, every second of it counted (the [present-timing]
    // line names it).
    {
        Stage st(60.0);
        st.play(3 * s, 20'000'000, 1);
        // Two pictures in play: the load has ended (allow); the second is placed at the lower depth (the first's slot comes
        // a vsync after the last one's, PresentSlots::place, and skips one).
        st.play(3 * st.vsync, 20'000'000, 0);
        if (st.refreshes() != 2) fail("(b) the boot load's end: play's depth before any need, refreshes", st.refreshes(), 2);
        st.play(8 * s - 3 * st.vsync, 20'000'000, 0);
        if (st.refreshes() != 3 || st.steps != 2u) fail("(b) the late spells: refreshes (two steps up)", st.refreshes() * 10 + st.steps, 32);
        const unsigned late = st.late;
        const std::int64_t deep = st.deep_ns;
        st.play(10 * s, 20'000'000, 0);
        if (st.refreshes() != 3 || st.steps != 2u) fail("(b) refreshes held", st.refreshes(), 3);
        if (st.deep_ns - deep < 9 * s) fail("(b) seconds counted above two steps", (st.deep_ns - deep) / s, 10);
        if (st.late != late) fail("(b) late pictures at three refreshes", st.late - late, 0);
    }
    // (c) A mode change and a stage load do not deepen: late pictures in the 2 s after either neither step it up nor size
    // the next moment's depth; they are counted. Past the 2 s late pictures step it up again. (Play's first windows step it
    // from one period to two first, as in (a).)
    {
        Stage st(60.0);
        st.play(3 * s, 12'000'000, 1);
        st.play(5 * s, 12'000'000, 0);
        if (st.refreshes() != 2 || st.steps != 1u) fail("(c) play's first spell: refreshes (one step up)", st.refreshes() * 10 + st.steps, 21);
        st.steps = 0u;
        for (const char* what : {"a mode change", "a stage load"}) {
            st.slots.quiet(st.moment);
            const unsigned counted = st.quiet_late;
            st.play(s + s / 2, 30'000'000, 0);
            st.play(3 * s, 12'000'000, 0);
            if (st.refreshes() != 2 || st.steps != 0u || st.quiet_late == counted) {
                std::printf("FAIL: G10.5 proof 1 (c): after %s: %lld refreshes, %u steps, %u late counted\n", what, st.refreshes(),
                            st.steps, st.quiet_late - counted);
                ++failures;
            }
        }
        st.play(s + s / 2, 12'000'000, 1);
        if (st.refreshes() != 2) fail("(c) the wipe after: refreshes", st.refreshes(), 2);
        st.play(3 * s, 12'000'000, 0);
        st.play(4 * s, 30'000'000, 0);
        if (st.refreshes() != 3 || st.steps != 1u) fail("(c) a burst past the 2 s: refreshes (one step up)", st.refreshes() * 10 + st.steps, 31);
    }
    // (d) The depth is at most what the swap chain's images hold (PresentClock::images): 120 Hz, 5 images, a picture each
    // refresh, ready 9 ms after its moment (three refreshes with the latch and the guard), a game that does not tell (the
    // depth moves at every window). Hitches of 45 ms ask seven refreshes. Not told the images (the depth before), a picture
    // at seven waits three refreshes for an image, slots pass with no picture drawn, and the wait in its need asks six or
    // more again: G10.5's tablet run at 120 Hz, six refreshes for its last minute and a fifth of the pictures never shown.
    // Told them, four refreshes at the most, and after the hitches no picture waits or is late.
    for (const bool told_images : {false, true}) {
        Stage st(120.0);
        st.images = 5u;
        st.told_images = told_images;
        st.play(3 * s, 9'000'000, -1);
        st.play(2 * s, 45'000'000, -1);
        st.play(2 * s, 9'000'000, -1);
        const unsigned late = st.late, lost = st.lost;
        st.play(10 * s, 9'000'000, -1);
        const long long refreshes = st.refreshes();
        const unsigned lost_in_play = st.lost - lost, late_in_play = st.late - late;
        if (!told_images && (refreshes < 6 || lost_in_play == 0u)) {
            std::printf("FAIL: G10.5 proof 1 (d): not told the images: %lld refreshes, %u slots lost (6 or more and some "
                        "wanted: the fault this proof is about)\n", refreshes, lost_in_play);
            ++failures;
        }
        if (told_images && (refreshes > 4 || lost_in_play != 0u || late_in_play != 0u || st.steps != 0u)) {
            std::printf("FAIL: G10.5 proof 1 (d): told 5 images: %lld refreshes (4 at most), %u slots lost, %u late, %u steps "
                        "in play (none wanted)\n", refreshes, lost_in_play, late_in_play, st.steps);
            ++failures;
        }
    }
}

// G10.7 (queue-two): the next refresh on a grid, and the queue the asked slots hold. A game that runs ahead of the display
// (each picture ready at once, each asking the refresh after the one before) fills the queue without the bound, and holds
// it to kQueueBound with it; a game at 60 on a 120 Hz display at two refreshes' depth never waits.
void check_queue() {
    const std::int64_t vsync = std::llround(1e9 / 120.0);
    const std::int64_t vblank = 1'000'000'000;
    if (PresentSlots::next_refresh(vblank, vblank, vsync) != vblank ||
        PresentSlots::next_refresh(vblank + 1, vblank, vsync) != vblank + vsync ||
        PresentSlots::next_refresh(vblank - 1, vblank, vsync) != vblank ||
        PresentSlots::next_refresh(vblank - vsync - 1, vblank, vsync) != vblank - vsync ||
        PresentSlots::next_refresh(vblank + 5, vblank, 0) != vblank + 5) {
        std::printf("FAIL: the next refresh on the grid\n");
        ++failures;
    }
    constexpr std::size_t kRing = 64;
    for (const bool bound : {false, true}) {
        std::array<std::int64_t, kRing> slots{};
        std::array<std::uint32_t, kRing> ids{};
        std::int64_t now = vblank;
        std::int64_t last_slot = vblank;
        unsigned most = 0u;
        for (std::uint32_t id = 1; id <= 40; ++id) {
            std::int64_t first = 0;
            const std::int64_t slot = last_slot + vsync;  // the refresh after the one before
            while (bound && PresentSlots::queued(slots.data(), ids.data(), kRing, id,
                                                 PresentSlots::next_refresh(now, vblank, vsync), first) >=
                                PresentSlots::kQueueBound) {
                now = first + 1;  // the wait: until the first waiting picture's refresh has come
            }
            slots[id % kRing] = slot;
            ids[id % kRing] = id;
            last_slot = slot;
            most = std::max(most, PresentSlots::queued(slots.data(), ids.data(), kRing, 0u,
                                                       PresentSlots::next_refresh(now, vblank, vsync), first));
        }
        if (bound ? most > PresentSlots::kQueueBound : most < 20u) {
            std::printf("FAIL: a game ahead of the display, %s: %u pictures waiting at most\n",
                        bound ? "the queue held" : "no bound", most);
            ++failures;
        }
    }
    // 60 on 120 Hz, two refreshes deep: each picture presented at its step's start asks the refresh two later.
    {
        std::array<std::int64_t, kRing> slots{};
        std::array<std::uint32_t, kRing> ids{};
        unsigned waits = 0u;
        for (std::uint32_t id = 1; id <= 120; ++id) {
            const std::int64_t now = vblank + static_cast<std::int64_t>(id) * 2 * vsync + 3'000'000;
            std::int64_t first = 0;
            if (PresentSlots::queued(slots.data(), ids.data(), kRing, id, PresentSlots::next_refresh(now, vblank, vsync),
                                     first) >= PresentSlots::kQueueBound) {
                ++waits;
            }
            slots[id % kRing] = vblank + (static_cast<std::int64_t>(id) + 1) * 2 * vsync;
            ids[id % kRing] = id;
        }
        if (waits != 0u) {
            std::printf("FAIL: 60 on 120 Hz at two refreshes' depth waited %u times\n", waits);
            ++failures;
        }
    }
}

// A2.1: a fresh run starts one game period deep (at least kLeastDepthNs), not two: at 240 Hz the first picture timed by
// its moment asks for the vsync a period after it.
void check_initial_depth() {
    for (const double hz : {120.0, 144.0, 240.0, 360.0}) {
        const auto vsync = static_cast<std::int64_t>(std::llround(1e9 / hz));
        PresentSlots slots;
        PresentClock clock;
        clock.by_moment = true;
        clock.moment = 100 * vsync;
        clock.grid = 0;
        clock.vsync = vsync;
        clock.step = galaxy::kGameStepNs / vsync * vsync;
        (void)slots.place(clock);
        const std::int64_t wanted = std::max<std::int64_t>(galaxy::kGameStepNs, PresentSlots::kLeastDepthNs);
        if (slots.depth_used() > wanted + vsync || slots.depth_used() < PresentSlots::kLeastDepthNs) {
            std::printf("FAIL: %.0f Hz starts %lld ns deep, not one period (%lld ns)\n", hz,
                        static_cast<long long>(slots.depth_used()), static_cast<long long>(wanted));
            ++failures;
        }
    }
}

// A2.4: a step woken at its vsync slot (Linux, Android, Apple) starts as late as its work and the compositor's latch
// allow: its input read that much nearer the refresh its picture shows at, and never so late the picture misses it.
void check_slot_phase() {
    using galaxy::math::SlotPhase;
    const auto failed = [](const char* what, long long got) {
        std::printf("FAIL: slot phase: %s (%lld)\n", what, got);
        ++failures;
    };
    const std::int64_t period = galaxy::kGameStepNs;
    for (const double hz : {60.0, 90.0, 120.0, 144.0}) {
        const auto refresh = static_cast<std::int64_t>(std::llround(1e9 / hz));
        const std::int64_t lead = SlotPhase::least_lead(period, PresentSlots::kLeastDepthNs, refresh);
        if (lead < std::max(period, PresentSlots::kLeastDepthNs) || lead % refresh != 0) failed("the lead is the least depth in refreshes", lead);
        // Steady play: 2 to 4 ms of work, a 9 ms step every 1500 (a shader compiled; each stops the hold for 600). The picture is asked for at the
        // slot plus the lead; a step done later than the latch before it misses it.
        SlotPhase phase;
        Random random;
        std::int64_t slot = 1'000'000'000, hold = 0, last_work = 0, held_sum = 0;
        unsigned missed = 0, spikes = 0, held_steps = 0;
        for (unsigned i = 0; i < 3000u; ++i) {
            hold = phase.hold(last_work, lead, period, false);
            const bool spike = i % 1500u == 750u;
            spikes += spike ? 1u : 0u;
            const std::int64_t work = spike ? 9'000'000 : 2'000'000 + std::llround(2'000'000.0 * random.next());
            const std::int64_t done = slot + hold + work;
            if (done + SlotPhase::kLatchNs > slot + lead) ++missed;
            if (!spike && done > slot + period) failed("a held step ran into the next slot", done - slot - period);
            if (hold > 0) {
                ++held_steps;
                held_sum += hold;
            }
            last_work = work;
            slot += period;
        }
        if (missed > spikes) failed("held steps missed their pictures beyond the long ones", missed);
        // The steady steps are held: input read on average at least 5 ms nearer its picture than at the slot.
        if (held_steps < 1500u) failed("most steps are held", held_steps);
        if (held_steps != 0u && held_sum / held_steps < 5'000'000) failed("the hold is the room the work leaves", held_sum / held_steps);
    }
    // In-between pictures keep their display lead: no hold. A stage's load (a step past its period): none until it settles.
    SlotPhase between;
    (void)between.hold(3'000'000, period, period, true);
    if (between.hold(3'000'000, period, period, true) != 0) failed("in-between pictures: no hold", 1);
    SlotPhase load;
    (void)load.hold(3'000'000, period, period, false);
    if (load.hold(3'000'000, period, period, false) <= 0) failed("play is held", 0);
    if (load.hold(40'000'000, period, period, false) != 0 || !load.plain()) failed("a load's step: no hold", 1);
    SlotPhase unknown;
    if (unknown.hold(0, period, period, false) != 0) failed("no work told: no hold", 1);
}

// A2.1: low latency follows the player's mode on any vendor, apart from frame generation (which only raises Off to On),
// and every frame calls the vendor in one order: mode, sleep, simulation start, input, stages, present end.
void check_latency_pacer() {
    using namespace galaxy::math;
    const auto failed = [](const char* what) {
        std::printf("FAIL: latency: %s\n", what);
        ++failures;
    };
    struct Mock {
        std::string calls;
        bool refuse = false;
        static bool set_mode(void* self, LatencyMode mode) {
            auto* m = static_cast<Mock*>(self);
            m->calls += mode == LatencyMode::Off ? "M0 " : mode == LatencyMode::On ? "M1 " : "M2 ";
            return !m->refuse;
        }
        static void sleep(void* self, std::uint64_t frame) { static_cast<Mock*>(self)->calls += "S" + std::to_string(frame) + " "; }
        static void mark(void* self, std::uint64_t frame, LatencyStage stage) {
            static_cast<Mock*>(self)->calls += "K" + std::to_string(static_cast<int>(stage)) + ":" + std::to_string(frame) + " ";
        }
    };
    if (latency_mode(LatencyMode::Off, false) != LatencyMode::Off || latency_mode(LatencyMode::Boost, false) != LatencyMode::Boost ||
        latency_mode(LatencyMode::On, true) != LatencyMode::On) {
        failed("the chosen mode runs as chosen");
    }
    if (latency_mode(LatencyMode::Off, true) != LatencyMode::On || latency_mode(LatencyMode::Boost, true) != LatencyMode::Boost) {
        failed("frame generation raises Off to On and nothing else");
    }
    // Each adapter takes its own vendor's, and only when installed; with frame generation off, Reflex still runs.
    if (latency_vendor(kPciNvidia, true, true, true) != LatencyVendor::Reflex ||
        latency_vendor(kPciAmd, true, true, true) != LatencyVendor::AntiLag2 ||
        latency_vendor(kPciIntel, true, true, true) != LatencyVendor::XeLL) {
        failed("each adapter takes its own vendor's low latency");
    }
    if (latency_vendor(kPciAmd, true, false, true) != LatencyVendor::None || latency_vendor(kPciNvidia, false, true, true) != LatencyVendor::None ||
        latency_vendor(0x5143u, true, true, true) != LatencyVendor::None) {
        failed("another vendor's never drives an adapter");
    }
    for (const LatencyVendor vendor : {LatencyVendor::Reflex, LatencyVendor::AntiLag2, LatencyVendor::XeLL}) {
        Mock mock;
        LatencyPacer pacer;
        pacer.bind(vendor, LatencyBackend{&mock, &Mock::set_mode, &Mock::sleep, &Mock::mark});
        if (pacer.vendor() != vendor) failed("a complete table binds");
        // Frame 0, On, not generating: the mode once, the sleep before the simulation's start, the input once.
        pacer.begin_frame(LatencyMode::On, false);
        pacer.begin_frame(LatencyMode::On, false);
        pacer.input_sampled();
        pacer.input_sampled();
        for (const LatencyStage s : {LatencyStage::SimulationEnd, LatencyStage::RenderSubmitStart, LatencyStage::RenderSubmitEnd,
                                     LatencyStage::PresentStart, LatencyStage::PresentEnd}) {
            pacer.stage(s);
        }
        if (mock.calls != "M1 S0 K0:0 K6:0 K1:0 K2:0 K3:0 K4:0 K5:0 ") {
            failed("frame 0: mode, sleep, simulation start, input once, stages in order");
            std::printf("  got %s\n", mock.calls.c_str());
        }
        // Frame 1, the mode unchanged: no second set; Off chosen without generation: no sleep, markers still.
        mock.calls.clear();
        pacer.begin_frame(LatencyMode::On, false);
        pacer.stage(LatencyStage::PresentEnd);
        pacer.begin_frame(LatencyMode::Off, false);
        pacer.stage(LatencyStage::PresentEnd);
        if (mock.calls != "S1 K0:1 K5:1 M0 K0:2 K5:2 ") {
            failed("an unchanged mode is set once; Off sleeps never and marks still");
            std::printf("  got %s\n", mock.calls.c_str());
        }
        // Off chosen while generating: On (and its sleep); Boost: Boost.
        mock.calls.clear();
        pacer.begin_frame(LatencyMode::Off, true);
        pacer.stage(LatencyStage::PresentEnd);
        pacer.begin_frame(LatencyMode::Boost, true);
        if (mock.calls != "M1 S3 K0:3 K5:3 M2 S4 K0:4 ") {
            failed("frame generation's Off sleeps as On; Boost as Boost");
            std::printf("  got %s\n", mock.calls.c_str());
        }
        // A refused mode is asked again next frame, and nothing sleeps under a mode never applied.
        Mock refusing;
        refusing.refuse = true;
        LatencyPacer fresh;
        fresh.bind(vendor, LatencyBackend{&refusing, &Mock::set_mode, &Mock::sleep, &Mock::mark});
        fresh.begin_frame(LatencyMode::On, false);
        fresh.stage(LatencyStage::PresentEnd);
        fresh.begin_frame(LatencyMode::On, false);
        if (refusing.calls != "M1 K0:0 K5:0 M1 K0:1 ") {
            failed("a refused mode is asked again, and no sleep runs without it");
            std::printf("  got %s\n", refusing.calls.c_str());
        }
        // Markers outside an open frame, and stages before begin, call nothing.
        Mock idle;
        LatencyPacer closed;
        closed.bind(vendor, LatencyBackend{&idle, &Mock::set_mode, &Mock::sleep, &Mock::mark});
        closed.input_sampled();
        closed.stage(LatencyStage::PresentEnd);
        if (!idle.calls.empty() || closed.frame() != 0u) failed("no frame open: nothing is marked or counted");
    }
    // Every vendor's sleep runs with the pacer's lock let go: the game's thread marks its input read meanwhile without a
    // wait, and that mark is made right after the simulation's start. No sleep where the step clock holds the frame.
    for (const LatencyVendor vendor : {LatencyVendor::Reflex, LatencyVendor::AntiLag2, LatencyVendor::XeLL}) {
        struct Apart {
            std::mutex lock;
            LatencyPacer pacer;
            Mock mock;
            bool free = false;
        } apart;
        apart.pacer.bind(vendor, LatencyBackend{&apart, [](void* self, LatencyMode mode) { return Mock::set_mode(&static_cast<Apart*>(self)->mock, mode); },
                                                [](void* self, std::uint64_t frame) {
                                                    auto* a = static_cast<Apart*>(self);
                                                    Mock::sleep(&a->mock, frame);
                                                    std::thread([a] {
                                                        a->free = a->lock.try_lock();
                                                        if (!a->free) return;
                                                        a->pacer.input_sampled();
                                                        a->lock.unlock();
                                                    }).join();
                                                },
                                                [](void* self, std::uint64_t frame, LatencyStage stage) { Mock::mark(&static_cast<Apart*>(self)->mock, frame, stage); }});
        if (!begin_frame_apart(apart.lock, apart.pacer, LatencyMode::On, false, true) || !apart.free) {
            failed("the vendor's sleep holds the lock the game's thread needs");
        }
        apart.pacer.input_sampled();
        apart.pacer.stage(LatencyStage::PresentEnd);
        (void)begin_frame_apart(apart.lock, apart.pacer, LatencyMode::On, false, false);
        if (apart.mock.calls != "M1 S0 K0:0 K6:0 K5:0 K0:1 ") {
            failed("an input read during the sleep is marked once after the start; a frame the step clock holds has no sleep");
            std::printf("  got %s\n", apart.mock.calls.c_str());
        }
    }
    {
        std::mutex lock;
        LatencyPacer unbound;
        if (begin_frame_apart(lock, unbound, LatencyMode::On, false, true)) failed("no vendor bound: the caller asks the next");
    }
    // The sleep's rule: off only on a fixed display with VSync whose step clock holds the frames, and never under generation.
    if (latency_sleeps(1u, false, false, true) || latency_sleeps(2u, false, false, true) || !latency_sleeps(0u, false, false, true) ||
        !latency_sleeps(1u, true, false, true) || !latency_sleeps(1u, false, true, true) || !latency_sleeps(1u, false, false, false)) {
        failed("the low latency sleeps wherever the step clock does not hold the frames on a fixed display with VSync");
    }
    // An incomplete table or no vendor drives nothing.
    Mock none;
    LatencyPacer pacer;
    pacer.bind(LatencyVendor::XeLL, LatencyBackend{&none, &Mock::set_mode, nullptr, &Mock::mark});
    pacer.begin_frame(LatencyMode::On, false);
    pacer.bind(LatencyVendor::None, LatencyBackend{&none, &Mock::set_mode, &Mock::sleep, &Mock::mark});
    pacer.begin_frame(LatencyMode::On, false);
    if (!none.calls.empty() || pacer.bound()) failed("an incomplete table or no vendor drives nothing");
}

// Slots no present reached any more (PresentDepth::unreached), at 165 Hz with pictures ready in half a refresh: two a second
// step the depth up once in play; it comes down after eight clean seconds, as after a spell of hitches, and raised a second
// time it stays until the screen is covered (the ready times ask for less: it went down and up every eleven seconds). One
// a second, a stall's, moves nothing.
void check_unreached() {
    constexpr std::int64_t unit = 1'000'000'000 / 165;
    PresentDepth depth;
    std::int64_t at = 1'000'000'000;
    unsigned steps = 0u;
    const auto play = [&](unsigned seconds, unsigned unreached, bool covered) {
        for (unsigned n = 0u; n < seconds * 165u; ++n, at += unit) {
            depth.allow(covered, false);
            if (n % 165u < unreached) depth.unreached();
            depth.observe(at, at, at, unit / 2, unit, unit / 2);
            steps += depth.take_steps_in_play();
        }
        return (depth.depth(unit, unit, 2 * unit, unit) + unit / 2) / unit;
    };
    const auto check = [&](const char* what, std::int64_t refreshes, std::int64_t wanted, unsigned stepped) {
        if (refreshes == wanted && steps == stepped) return;
        std::printf("FAIL: slots not reached: %s: %lld refreshes, %u steps in play; %lld and %u wanted\n", what,
                    static_cast<long long>(refreshes), steps, static_cast<long long>(wanted), stepped);
        ++failures;
    };
    (void)depth.depth(unit, unit, 2 * unit, unit);
    check("the start", play(3, 0, true), 1, 0u);
    check("one a second", play(20, 1, false), 1, 0u);
    check("two a second", play(6, 2, false), 2, 1u);
    check("ten seconds with none", play(10, 0, false), 1, 2u);
    check("two a second again", play(6, 2, false), 2, 3u);
    check("a minute with none", play(60, 0, false), 2, 3u);
    check("the screen covered", play(3, 0, true), 1, 3u);
    check("play after it", play(20, 0, false), 1, 3u);
}

namespace {

// Android, VSync off (its default) at the game's own 60 a second, as a phone's log had it: each step starts on a vsync,
// its render thread wakes 3 to 6 ms late and the GPU takes 8.4 to 13 ms, so a picture is ready 13 to 20 ms after its
// step. The panel refreshes at 60 Hz, at 120 Hz, or goes between the two every second. The swap chain is the one
// queues_own_frames chooses: FIFO with each picture asking its slot, else MAILBOX, which asks none. The times between
// the pictures shown, after ten seconds, are what a player sees.
struct OwnPlay {
    double low_fps = 0.0;    // the 1 % low of the pictures shown: the slowest hundredth's average
    double delay_ms = 0.0;   // a step's start to its picture shown, on average
    double asked_off = 0.0;  // the furthest two asked times in a row were from a game step apart, ms
};

enum class Panel { Sixty, OneTwenty, Flipping };

OwnPlay play_own_frames(Panel panel, bool queued) {
    constexpr std::int64_t kBase = 1'000'000'000;
    constexpr std::int64_t kFine = 8'333'333;  // the 120 Hz grid; 60 Hz is every second vsync of it
    constexpr std::int64_t kStep = 2 * kFine;
    const auto vsync_at = [&](std::int64_t t) {
        if (panel == Panel::Sixty) return kStep;
        if (panel == Panel::OneTwenty) return kFine;
        return ((t - kBase) / 1'000'000'000) % 2 == 0 ? kFine : kStep;
    };
    // The first refresh at or after `t`.
    const auto refresh_from = [&](std::int64_t t) {
        std::int64_t v = kBase + (t - kBase + kFine - 1) / kFine * kFine;
        while ((v - kBase) % vsync_at(v) != 0) v += kFine;
        return v;
    };
    struct Present {
        std::int64_t start, requested, ready, actual, reference, vsync;
    };
    Random random;
    PresentSlots slots;
    std::vector<Present> made;
    std::int64_t shown_last = 0, asked_last = 0;
    OwnPlay out;
    constexpr unsigned kSteps = 60u * 60u;
    for (unsigned i = 0; i < kSteps; ++i) {
        const std::int64_t start = kBase + static_cast<std::int64_t>(i) * kStep;
        const auto wake = static_cast<std::int64_t>(3e6 + random.next() * 3e6);
        const auto gpu = static_cast<std::int64_t>(8.4e6 + random.next() * 4.6e6);
        Present p{start, 0, start + wake + kCpuNs + gpu, 0, 0, vsync_at(start)};
        if (queued) {
            PresentClock clock;
            clock.frame_start = start;
            clock.period = kStep;
            clock.step = kStep;
            clock.vsync = p.vsync;
            clock.images = 4u;
            p.requested = slots.place(clock);
            p.reference = slots.reference();
            const std::int64_t desired = PresentSlots::asked_time(p.requested, p.vsync);
            if (asked_last != 0 && i > 600u) {
                out.asked_off = std::max(out.asked_off, std::abs(static_cast<double>(desired - asked_last - kStep)) / 1e6);
            }
            asked_last = desired;
            // In order, from its asked time, once ready by the latch, a refresh each.
            p.actual = refresh_from(std::max({desired, p.ready + kLatchNs, shown_last + 1}));
            shown_last = p.actual;
        } else {
            p.actual = refresh_from(p.ready + kLatchNs);
        }
        made.push_back(p);
        // The past presentation times, a few presents late, as display timing gives them.
        if (queued && made.size() > kFeedbackLag) {
            const Present& q = made[made.size() - 1u - kFeedbackLag];
            const Told t = told(q.actual, q.ready, kLatchNs, q.vsync);
            slots.allow(i < 120u, false);  // a load, then play: the depth holds
            slots.observe(q.requested, t.earliest, q.actual, PresentSlots::need_of(t.earliest, t.margin, q.reference), kStep,
                          q.vsync / 2);
        }
    }
    // MAILBOX shows the newest picture ready at each refresh: a picture the next one replaces in time is never seen.
    std::vector<double> gaps;
    double delay = 0.0;
    std::int64_t last = 0;
    for (std::size_t i = 600u; i < made.size(); ++i) {
        if (!queued && i + 1u < made.size() && made[i + 1u].actual == made[i].actual) continue;
        if (last != 0) gaps.push_back(static_cast<double>(made[i].actual - last) / 1e6);
        last = made[i].actual;
        delay += static_cast<double>(made[i].actual - made[i].start) / 1e6;
    }
    std::sort(gaps.begin(), gaps.end(), [](double a, double b) { return a > b; });
    const std::size_t slow = std::max<std::size_t>(1u, gaps.size() / 100u);
    double sum = 0.0;
    for (std::size_t i = 0; i < slow; ++i) sum += gaps[i];
    out.low_fps = 1000.0 / (sum / static_cast<double>(slow));
    out.delay_ms = delay / static_cast<double>(gaps.size() + 1u);
    return out;
}

void check_own_frames_android() {
    static_assert(queues_own_frames(false, 60.0, true, 120.0) && queues_own_frames(false, 30.0, true, 60.0) &&
                  queues_own_frames(false, 60.0, true, 0.0) && queues_own_frames(false, 60.0, true, 59.0));
    static_assert(!queues_own_frames(true, 60.0, true, 120.0), "VSync on is FIFO already");
    static_assert(!queues_own_frames(false, 120.0, true, 120.0) && !queues_own_frames(false, 0.0, true, 120.0),
                  "in-between pictures keep MAILBOX's newest");
    static_assert(!queues_own_frames(false, 60.0, false, 120.0), "no present's time to ask: as before");
    static_assert(!queues_own_frames(false, 60.0, true, 48.0), "a display slower than the game never queues it");
    const Panel panels[] = {Panel::Sixty, Panel::OneTwenty, Panel::Flipping};
    const char* const names[] = {"60 Hz", "120 Hz", "60 and 120 Hz by turns"};
    for (std::size_t i = 0; i < 3u; ++i) {
        const double hz = panels[i] == Panel::Sixty ? 60.0 : 120.0;
        const OwnPlay chosen = play_own_frames(panels[i], queues_own_frames(false, 60.0, true, hz));
        const OwnPlay newest = play_own_frames(panels[i], false);
        std::printf("own frames, %s: 1%% low %.1f FPS, delay %.1f ms (MAILBOX: %.1f FPS, %.1f ms); asked times off a step by "
                    "%.2f ms at most\n",
                    names[i], chosen.low_fps, chosen.delay_ms, newest.low_fps, newest.delay_ms, chosen.asked_off);
        if (chosen.low_fps < 58.0) {
            std::printf("FAIL: the game's own frames under 58 FPS at the 1 %% low on %s: %.1f\n", names[i], chosen.low_fps);
            ++failures;
        }
        if (chosen.asked_off > 0.01) {
            std::printf("FAIL: the asked times not a game step apart on %s: off by %.2f ms\n", names[i], chosen.asked_off);
            ++failures;
        }
        if (newest.low_fps >= 58.0) {
            std::printf("FAIL: this load does not show MAILBOX's unevenness on %s: %.1f FPS\n", names[i], newest.low_fps);
            ++failures;
        }
    }
}

}  // namespace

int main() {
    check_own_frames_android();
    check_unreached();
    check_latency_pacer();
    check_slot_phase();
    check_initial_depth();
    check_queue();
    check_swap_queues();
    check_windows_by_time();
    check_moments();
    check_load_end_play_depth();
    check_tight_gpu_room();
    check_need_of();
    check_ready_tight();
    check_ready_time_proofs();
    // Refresh rates that are and are not multiples of 60, fractional ones, and pictures one and two vsyncs apart.
    const double rates[] = {59.94, 60.0, 72.0, 75.0, 90.0, 100.0, 119.88, 120.0, 143.98, 144.0, 165.0, 170.0, 180.0,
                            185.0, 200.0, 240.0, 360.0};
    for (double hz : rates) {
        check_rate(hz, 1u);
        if (hz / 2.0 > 61.0) check_rate(hz, 2u);
    }
    for (double hz : {60.0, 120.0, 180.0, 240.0}) check_frames(hz);
    if (failures != 0) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("present slots: all passed\n");
    return 0;
}
