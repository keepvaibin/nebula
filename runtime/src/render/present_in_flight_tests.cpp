// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pictures in flight on a FIFO swap chain held by present wait (galaxy/render/present_in_flight.h): one while the
// presents keep their period, more while a wait for one shown costs a refresh (KWin at 60 Hz: a present every 33 ms at
// a 16.7 ms period; NVIDIA's pictures scaled to a 59.96 Hz mode on another GPU's panel: every 22 ms at two; P-363),
// three at most, judged by the presents' cadence, not by how long each took to be shown.
#include "galaxy/render/present_in_flight.h"

#include <cstdint>
#include <cstdio>

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

constexpr std::int64_t kPeriod = 16666667;  // 60 pictures a second
constexpr std::int64_t kMs = 1000000;

// `count` waits at the depth held, each ending `interval` after the call of the present before.
void feed(galaxy::render::PresentsInFlight& in_flight, int count, std::int64_t interval, bool blocked = true,
          std::int64_t period = kPeriod) {
    for (int i = 0; i < count; ++i) in_flight.waited(interval, period, blocked);
}

}  // namespace

int main() {
    using galaxy::render::PresentsInFlight;

    // KWin's Wayland at 60 Hz: with one in flight each wait held the next present two refreshes after the last.
    PresentsInFlight kwin60;
    feed(kwin60, 8, 33 * kMs);
    check(kwin60.depth() == 2u, "a blocked wait holding presents 33 ms apart at a 16.7 ms period: two in flight");
    // At two they keep their period, though each is shown two refreshes after its call (queued behind the one before).
    feed(kwin60, 200, kPeriod + kMs / 2);
    check(kwin60.depth() == 2u, "two that keeps the period stays two");

    // Scaled on another GPU's panel: still 22 ms apart at two.
    PresentsInFlight scaled;
    feed(scaled, 8, 33 * kMs);
    check(scaled.depth() == 2u, "two after eight late waits at one");
    feed(scaled, 7, 22 * kMs);
    check(scaled.depth() == 2u, "judged again at two: seven late is not yet eight");
    feed(scaled, 1, 22 * kMs);
    check(scaled.depth() == 3u, "three, once eight waits at two held the presents 22 ms apart");
    feed(scaled, 200, 50 * kMs);
    check(scaled.depth() == PresentsInFlight::kMost, "never more than three");

    // 240 Hz under the same compositor: one keeps the period.
    PresentsInFlight fast;
    for (int i = 0; i < 200; ++i) fast.waited(kPeriod - kMs + (i % 3) * kMs, kPeriod, true);
    check(fast.depth() == 1u, "presents that keep their period: one in flight");

    // A few slow presents (a hitch, a load) among ones that keep the period: still one.
    PresentsInFlight hitch;
    for (int i = 0; i < 200; ++i) hitch.waited(i % 10 == 0 ? 40 * kMs : kPeriod, kPeriod, true);
    check(hitch.depth() == 1u, "a late present now and then: one in flight");

    // Late but within the leeway (an eighth of the period): on time.
    PresentsInFlight edge;
    feed(edge, 64, kPeriod + kPeriod / 10);
    check(edge.depth() == 1u, "a tenth past the period is within its leeway");

    // The pacer holding presents at the proof's rate (1.25 periods of a 60 Hz mode): judged against that period.
    PresentsInFlight proof;
    feed(proof, 64, 20833333 + kMs, true, 20833333);
    check(proof.depth() == 1u, "a present held by the pacer is judged against the period it was held to");

    // Late after a wait that did not block: late for the game's or the GPU's own work, not the wait's.
    PresentsInFlight slow_work;
    feed(slow_work, 64, 33 * kMs, false);
    check(slow_work.depth() == 1u, "a late present whose wait did not block proves nothing of the depth");

    // The depth holds for the swap chain; a new one starts at one.
    feed(kwin60, 64, kPeriod / 2);
    check(kwin60.depth() == 2u, "the depth stays for the swap chain");
    kwin60.reset();
    check(kwin60.depth() == 1u, "a new swap chain starts at one");

    // No present period known (an unlimited rate): nothing judged.
    PresentsInFlight unlimited;
    feed(unlimited, 64, 33 * kMs, true, 0);
    check(unlimited.depth() == 1u, "no period, no judgement");

    if (failures == 0) {
        std::printf("presents in flight tests: all pass\n");
    }
    return failures == 0 ? 0 : 1;
}
