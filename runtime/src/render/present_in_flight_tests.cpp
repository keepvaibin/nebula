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

    // How far back the next picture waits. A picture with no slot (a menu, a benchmark's own frames: moment == 0), or one
    // the display's reports pace (present_queue() != 0): the one before it, as many as are in flight. On the slot clock
    // alone: two.
    PresentsInFlight fresh;
    check(fresh.back(false, 1u) == 1u && fresh.back(false, 0u) == 1u && fresh.back(true, 1u) == 1u, "165 Hz, present_queue() != 0 or moment == 0: one back");
    check(fresh.back(true, 0u) == 2u, "on the slot clock with no reports: two back");

    // 165 Hz in a window the system composes, one back: each wait holds the next present to every second refresh. Two in
    // flight after eight of them, whatever called for the wait: it never stays at half the rate.
    constexpr std::int64_t k165 = 1'000'000'000 / 165;
    PresentsInFlight half;
    for (int i = 0; i < 8; ++i) half.waited(2 * k165, k165, true, half.back(false, 1u), kMs);
    check(half.depth() == 2u && half.back(false, 1u) == 2u, "165 Hz held at 82 by its waits, present_queue() != 0 and moment == 0: two in flight");

    // Two back on the slot clock, and still two refreshes too late for it: three, though the depth held was one.
    PresentsInFlight deep;
    for (int i = 0; i < 8; ++i) deep.waited(3 * k165 / 2, k165, true, deep.back(true, 0u), kMs);
    check(deep.depth() == 3u, "waits two back that hold the pictures at 110 of 165: three in flight");
    // Its late waits and the ones one back are counted apart.
    PresentsInFlight mixed;
    for (int i = 0; i < 7; ++i) mixed.waited(2 * k165, k165, true, 2u, kMs);
    for (int i = 0; i < 7; ++i) mixed.waited(2 * k165, k165, true, 1u, kMs);
    check(mixed.depth() == 1u, "seven late two back and seven one back: neither is eight");

    // The GPU needs longer than a refresh for a picture: more in flight would only make them older.
    PresentsInFlight heavy;
    for (int i = 0; i < 64; ++i) heavy.waited(3 * k165 / 2, k165, true, 2u, 3 * k165 / 2);
    check(heavy.depth() == 1u, "pictures as slow as the GPU makes them, two back: no more in flight");

    if (failures == 0) {
        std::printf("presents in flight tests: all pass\n");
    }
    return failures == 0 ? 0 : 1;
}
