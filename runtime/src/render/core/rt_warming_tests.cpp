// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The rules of ray tracing's warming (rt_warming.h), on work and a clock of the test's own: the work is spread under its share,
// done once nothing is left in one whole frame, started over for another stage or size, and never without an end.
#include "rt_warming.h"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace galaxy::render::core;

namespace {

RtWarmClock::time_point g_now{};
RtWarmClock::time_point test_now() { return g_now; }
void pass_ms(double ms) { g_now += std::chrono::duration_cast<RtWarmClock::duration>(std::chrono::duration<double, std::milli>(ms)); }

bool expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
    }
    return ok;
}

constexpr std::size_t at(RtWarmStep step) { return static_cast<std::size_t>(step); }

// Work in units of so many milliseconds each. `heeds` false: a step that does all of it whatever the time (the old first frame).
struct Work final : RtWarmWork {
    unsigned left[5] = {3u, 12u, 5u, 8u, 60u};
    double unit_ms[5] = {2.0, 2.5, 1.0, 3.0, 1.5};
    bool heeds = true;
    bool refuse_water = false;
    bool endless = false;
    std::vector<RtWarmStep> asked;

    RtWarmResult warm(RtWarmStep step, const RtWarmUntil& until) override {
        asked.push_back(step);
        if (refuse_water && step == RtWarmStep::Water) {
            return RtWarmResult::Refused;
        }
        unsigned& units = left[at(step)];
        bool made = false;
        while (units != 0u && (!made || !heeds || !until.over())) {
            pass_ms(unit_ms[at(step)]);
            units -= endless ? 0u : 1u;
            made = true;
            if (endless) {
                return RtWarmResult::More;
            }
        }
        return units != 0u ? RtWarmResult::More : RtWarmResult::Done;
    }
    [[nodiscard]] bool done() const { return left[0] + left[1] + left[2] + left[3] + left[4] == 0u; }
};

RtWarmKey key_of(std::uint64_t stage = 1u, std::uint32_t width = 3840u) {
    RtWarmKey key;
    key.device = 1u;
    key.stage = stage;
    key.width = width;
    key.height = 2160u;
    key.parts = 0xFFFu;
    return key;
}

// The frames of a warming; the longest of them in ms.
double run(RtWarming& warming, Work& work, const RtWarmKey& key, unsigned most = 2000u) {
    double longest = 0.0;
    for (unsigned f = 0; f < most && warming.running(); ++f) {
        const auto from = g_now;
        (void)warming.frame(key, kRtWarmMsMost, work, test_now);
        longest = std::max(longest, std::chrono::duration<double, std::milli>(g_now - from).count());
    }
    return longest;
}

bool the_work_is_spread() {
    bool ok = true;
    RtWarming warming;
    Work work;
    ok &= expect(!warming.frame(key_of(), kRtWarmMsMost, work, test_now) && work.asked.empty(), "not begun: no work");
    warming.begin();
    const double longest = run(warming, work, key_of());
    ok &= expect(warming.state() == RtWarming::State::Finished && work.done() && !warming.gave_up(), "all of it is made, then it is finished");
    ok &= expect(longest <= kRtWarmMsMost + 3.0, "no frame holds more than its share and the one thing it had begun");
    ok &= expect(warming.frames() > 20u && warming.longest_ms() == longest, "150 ms of work over many frames, the longest told");
    ok &= expect(warming.step_ms(warming.longest_step()) > 0.0, "and the step that took the most of it");
    // The last frame asked each step once, in order, and found nothing.
    const std::vector<RtWarmStep> last(work.asked.end() - 5, work.asked.end());
    ok &= expect(last == std::vector<RtWarmStep>{RtWarmStep::Programs, RtWarmStep::Images, RtWarmStep::Denoiser, RtWarmStep::Water, RtWarmStep::Structures},
                 "finished only on a frame that asked every step and found nothing left");
    // A step does not begin late in a frame's share: a ring of 3 ms after 1.5 ms of images would hold the frame 4.5.
    {
        RtWarming late;
        Work mixed;
        mixed.left[0] = 0u;
        mixed.left[1] = 1u;
        mixed.unit_ms[1] = 1.5;
        mixed.left[2] = 5u;
        mixed.left[3] = 7u;
        late.begin();
        const double held = run(late, mixed, key_of());
        ok &= expect(mixed.done() && !late.gave_up() && held <= kRtWarmMsCeiling, "a ring begun after another step's work waits for the next frame");
    }
    // With no time to spare in any frame it still ends, and in the same work.
    RtWarming slow;
    Work poor;
    slow.begin();
    for (unsigned f = 0; f < 2000u && slow.running(); ++f) {
        (void)slow.frame(key_of(), 0.0, poor, test_now);
    }
    ok &= expect(poor.done() && !slow.gave_up(), "frames with no time to spare: one thing a frame, and an end");
    // The fault it mends: steps that do not heed the time hold one frame for all of it, and this test sees that.
    RtWarming whole;
    Work heedless;
    heedless.heeds = false;
    whole.begin();
    ok &= expect(run(whole, heedless, key_of()) > 33.0, "a step that does all its work at once is seen as a long frame");
    return ok;
}

bool work_that_comes_back_is_done_too() {
    bool ok = true;
    RtWarming warming;
    Work work;
    warming.begin();
    unsigned guard = 0u;
    while (!work.done() && guard++ < 2000u) {
        (void)warming.frame(key_of(), kRtWarmMsMost, work, test_now);
    }
    ok &= expect(warming.running(), "the frame that made the last of it is not the one that finishes");
    work.left[at(RtWarmStep::Structures)] = 9u;  // meshes placed since
    (void)run(warming, work, key_of());
    ok &= expect(warming.state() == RtWarming::State::Finished && work.done(), "meshes placed meanwhile are made before it finishes");
    return ok;
}

bool another_key_starts_over() {
    bool ok = true;
    RtWarming warming;
    Work work;
    warming.begin();
    while (work.left[at(RtWarmStep::Images)] > 4u) {
        (void)warming.frame(key_of(), kRtWarmMsMost, work, test_now);
    }
    work.left[at(RtWarmStep::Programs)] = 0u;
    work.left[at(RtWarmStep::Images)] = 12u;  // the images of another size
    work.asked.clear();
    (void)warming.frame(key_of(1u, 2560u), kRtWarmMsMost, work, test_now);
    ok &= expect(warming.restarts() == 1u && work.asked.front() == RtWarmStep::Programs, "another size: from the first step again");
    (void)run(warming, work, key_of(1u, 2560u));
    ok &= expect(work.done() && warming.restarts() == 1u, "and finished for that size");
    // A finished one is not reopened by a key: the tracer runs, and its own frame follows the stage.
    ok &= expect(warming.frame(key_of(2u), kRtWarmMsMost, work, test_now) && warming.state() == RtWarming::State::Finished, "finished stays finished");
    return ok;
}

bool it_always_ends() {
    bool ok = true;
    {
        RtWarming warming;
        Work work;
        warming.begin();
        (void)warming.frame(key_of(), kRtWarmMsMost, work, test_now);
        work.asked.clear();
        warming.cancel();
        ok &= expect(!warming.frame(key_of(), kRtWarmMsMost, work, test_now) && work.asked.empty() && warming.state() == RtWarming::State::Off,
                     "cancelled: no more work, and not finished");
        warming.begin();
        (void)run(warming, work, key_of());
        ok &= expect(warming.state() == RtWarming::State::Finished && warming.restarts() == 0u, "begun again after a cancel: whole");
    }
    {
        RtWarming warming;
        Work work;
        work.refuse_water = true;
        warming.begin();
        (void)run(warming, work, key_of());
        ok &= expect(warming.state() == RtWarming::State::Finished && !warming.gave_up(), "a refused step does not hold the start");
    }
    {
        RtWarming warming;
        Work work;
        work.endless = true;
        warming.begin();
        (void)run(warming, work, key_of());
        ok &= expect(warming.gave_up() && warming.frames() == kRtWarmFramesMost, "work without an end: the tracer starts all the same");
    }
    return ok;
}

bool the_share_follows_the_frame() {
    bool ok = true;
    ok &= expect(rt_warm_share(16.667, 4.0) == kRtWarmMsMost, "a short frame at 60: the most");
    ok &= expect(std::abs(rt_warm_share(16.667, 12.667) - 2.0) < 1e-9, "half of what is left");
    ok &= expect(rt_warm_share(8.333, 9.0) == kRtWarmMsLeast, "no time to spare: the least, never none");
    return ok;
}

}  // namespace

int main() {
    bool ok = the_work_is_spread();
    ok &= work_that_comes_back_is_done_too();
    ok &= another_key_starts_over();
    ok &= it_always_ends();
    ok &= the_share_follows_the_frame();
    std::printf(ok ? "rt warming tests passed\n" : "rt warming tests FAILED\n");
    return ok ? 0 : 1;
}
