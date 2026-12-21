// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// render_queue.h: the game thread's place in the render queue while the render thread is held in any piece of work.
#include "galaxy/render/render_queue.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

using galaxy::render::LateLists;
using galaxy::render::NewestPictureHold;
using galaxy::render::present_left_for_newer;
using galaxy::render::queue_place;
using galaxy::render::QueuedPresent;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what.c_str());
        ++failures;
    }
}

// The newest picture's rule over `frames` pictures, a newer present always queued behind each (a render thread behind
// the steps): each walk takes `walk` microseconds, each present holds the thread `held`. The pictures presented, and the
// most left in a row.
struct Shown {
    int presented = 0;
    int most_in_a_row = 0;
};
Shown shown_of(std::int64_t walk, std::int64_t held, int frames) {
    constexpr std::int64_t kStep = 16'667;
    NewestPictureHold hold;
    Shown out;
    std::int64_t now = 1'000'000;
    int in_a_row = 0;
    for (int i = 0; i < frames; ++i) {
        now += walk;
        if (hold.may_leave(now, kStep)) {
            out.most_in_a_row = ++in_a_row > out.most_in_a_row ? in_a_row : out.most_in_a_row;
            continue;
        }
        in_a_row = 0;
        const std::int64_t handed = now;
        now += held;
        hold.presented(handed, now, kStep);
        ++out.presented;
    }
    return out;
}

constexpr std::size_t kDepth = 2;
constexpr std::size_t kStalled = 8;
constexpr std::uint64_t kStall = 20'000'000u;

// Ten seconds of 60 steps over a card that takes `picture` us a picture: steps due every 16.7 ms, each 4 ms of the game
// thread, waiting for a place in the queue (queue_place); the render thread takes the oldest list, waits for one of two pictures in
// flight to end and hands its own over, or leaves the list (`leaves`).
struct Paced {
    int steps = 0, pictures = 0;
    std::int64_t latest_us = 0;  // the oldest step a picture showed as its drawing began, after the first second
};
Paced paced_by(std::int64_t picture, bool leaves) {
    constexpr std::int64_t kStep = 16'667, kEnd = 10'000'000;
    LateLists late;
    Paced out;
    std::int64_t taken_until = 0;
    std::vector<std::int64_t> queue;  // each waiting list's due moment
    std::int64_t step_done = 4'000, card_free = 0, earlier = 0, began = 0;
    for (std::int64_t now = 1; now < kEnd; now += 100) {
        // The render thread's piece of work: the walk and the wait for its slot, until both are past.
        const bool working = now < taken_until || now < earlier;
        if (now >= step_done && queue_place(queue.size(), kDepth, kStalled, working ? static_cast<std::uint64_t>(began) * 1'000u : 0u,
                                            static_cast<std::uint64_t>(now) * 1'000u, kStall).take) {
            queue.push_back(std::int64_t{out.steps} * kStep + 1);
            ++out.steps;
            step_done = std::max(now, std::int64_t{out.steps} * kStep) + 4'000;
        }
        if (working || queue.empty()) {
            continue;
        }
        began = now;
        const std::int64_t due = queue.front();
        queue.erase(queue.begin());
        if (leaves && late.may_leave(!queue.empty(), due, now, kStep)) {
            taken_until = now + 300;
            continue;
        }
        out.latest_us = now > 1'000'000 ? std::max(out.latest_us, now - due) : 0;
        taken_until = now + 2'000;  // the walk
        earlier = card_free;        // the picture before ends: its slot is this thread's next
        card_free = std::max(card_free, now + 2'000) + picture;
        ++out.pictures;
    }
    return out;
}

// The producer's loop over a render thread whose work began at `started` (0: between pieces) and does not end: the
// lists it queues by `until` (the moment it gives up looking), starting from `queued`.
std::size_t queued_by(std::size_t queued, std::uint64_t started, std::uint64_t now, std::uint64_t until) {
    for (int looks = 0; looks < 1000 && now <= until; ++looks) {
        const auto place = queue_place(queued, kDepth, kStalled, started, now, kStall);
        if (place.take) {
            ++queued;
            continue;
        }
        if (place.until_ns == 0) {
            break;  // woken only by the render thread, which is held
        }
        now = place.until_ns;
        // A thread between pieces of work that does not take the next list began a piece: the work clock shows it.
        if (started == 0) {
            started = now - 1;
        }
    }
    return queued;
}

}  // namespace

int main() {
    // Places under the depth are taken at once, whatever the render thread does.
    check(queue_place(0, kDepth, kStalled, 0, 5, kStall).take, "an empty queue takes a list");
    check(queue_place(1, kDepth, kStalled, 123, 124, kStall).take, "a queue under its depth takes a list");
    // At the depth: a place once the current work has run the stall time, not before.
    const std::uint64_t t0 = 1'000'000'000u;
    const auto early = queue_place(kDepth, kDepth, kStalled, t0, t0 + 1'000'000u, kStall);
    check(!early.take && early.until_ns == t0 + kStall, "a short piece of work: wait until it has run the stall time");
    check(queue_place(kDepth, kDepth, kStalled, t0, t0 + kStall, kStall).take, "a held piece of work: a place");
    // Between pieces of work: no wait without a limit (the render thread may begin a piece that holds it, such as an
    // interpolation step whose draw.native PRESENT call holds the thread; the clock was once kept for lists alone).
    const auto between = queue_place(kDepth, kDepth, kStalled, 0, t0, kStall);
    check(!between.take && between.until_ns == t0 + kStall, "between pieces: look again after the stall time");
    // At the stalled depth: wait to be woken.
    const auto full = queue_place(kStalled, kDepth, kStalled, t0, t0 + 10 * kStall, kStall);
    check(!full.take && full.until_ns == 0, "the stalled depth: wait to be woken");
    // A render thread held for 1.7 s from inside a list, and from between lists (an interpolation step): the game
    // queues to the stalled depth both ways within two stall times, and no further.
    check(queued_by(kDepth, t0, t0, t0 + 2 * kStall) == kStalled, "held inside a list: the game runs ahead");
    check(queued_by(kDepth, 0, t0, t0 + 2 * kStall) == kStalled, "held outside a list: the game runs ahead");
    check(queued_by(kDepth, 0, t0, t0 + 1'700'000'000u) == kStalled, "held 1.7 s: the stalled depth, no more");
    // The newest picture's rule: a picture is left for a present queued behind it that shows the newest picture.
    const auto same = [](const QueuedPresent& queued) { return queued; };
    const QueuedPresent list_present{true, false, false};
    const QueuedPresent list_alone{false, false, false};  // a list whose present is not asked (yet)
    const QueuedPresent black{true, true, false};
    const QueuedPresent lost{true, false, true};
    const std::initializer_list<QueuedPresent> none{};
    const std::initializer_list<QueuedPresent> newer{list_alone, list_present};
    const std::initializer_list<QueuedPresent> lists_alone{list_alone, list_alone};
    const std::initializer_list<QueuedPresent> black_only{black};
    const std::initializer_list<QueuedPresent> lost_only{lost};
    const std::initializer_list<QueuedPresent> behind_others{black, lost, list_present};
    check(present_left_for_newer(true, false, false, newer, same),
          "a present queued behind: the picture is left for it");
    check(!present_left_for_newer(true, false, false, none, same), "nothing queued behind: the picture is presented");
    check(!present_left_for_newer(true, false, false, lists_alone, same),
          "lists queued behind with no present asked: the picture is presented");
    check(!present_left_for_newer(true, false, false, black_only, same),
          "a black present queued behind shows no picture: this one is presented");
    check(!present_left_for_newer(true, false, false, lost_only, same),
          "a present made for a lost card is never presented: this one is");
    check(present_left_for_newer(true, false, false, behind_others, same),
          "a picture's present behind the black and the lost ones: left for it");
    check(!present_left_for_newer(true, false, true, newer, same),
          "with in-between pictures (or frame generation) every present is the sequence's: presented");
    check(!present_left_for_newer(true, true, false, newer, same), "a black present is never left");
    check(!present_left_for_newer(false, false, false, newer, same), "a chunk that presents nothing: nothing left");
    // Its bound: a render thread slower than the steps, whose presents hold it no time, presents every picture (with
    // none, a newer present queued behind each left them all: the window kept one picture).
    check(shown_of(66'000, 200, 120).presented == 120, "a traced walk of 66 ms: every picture presented");
    check(shown_of(20'000, 1'000, 120).presented == 120, "a walk of 20 ms: every picture presented");
    check(shown_of(5'000, 11'000, 120).presented == 120, "presents held under a step and a half (vsync): none left");
    check(shown_of(5'000, 24'000, 120).presented == 120, "presents held just under a step and a half: none left");
    check(shown_of(66'000, 66'000, 120).presented == 120,
          "a 66 ms walk whose present waits four refreshes: the next comes past two steps, presented");
    const Shown thirty = shown_of(3'000, 33'333, 120);
    check(thirty.presented == 60 && thirty.most_in_a_row == 1,
          "presents held two steps (a compositor showing 30 a second): every other picture left, never two in a row");
    const Shown twenty = shown_of(3'000, 50'000, 120);
    check(twenty.presented == 40 && twenty.most_in_a_row == 2, "presents held three steps: two left after each");
    check(shown_of(3'000, 1'000'000, 120).most_in_a_row == 3, "a present held a second: three left at most");
    NewestPictureHold fresh;
    check(!fresh.may_leave(1'000'000, 16'667), "no present yet: nothing left");
    NewestPictureHold late;
    late.presented(0, 33'333, 16'667);
    check(late.allowance() == 1u && !late.may_leave(33'333 + 2 * 16'667, 16'667) && late.allowance() == 1u,
          "two steps past the present's return: presented, the allowance kept");
    // A card slower than the steps: the steps keep their 60 a second, the pictures come at the card's rate.
    for (const std::int64_t picture : {5'000, 15'000, 22'000, 30'000, 45'000, 70'000}) {
        const Paced paced = paced_by(picture, true);
        const std::int64_t card = 1'000'000 / picture;
        std::printf("pictures of %d us: %d steps, %d pictures, the oldest step shown %d us late\n", static_cast<int>(picture), paced.steps,
                    paced.pictures, static_cast<int>(paced.latest_us));
        check(paced.steps >= 598, "the steps keep 60 a second with pictures of " + std::to_string(picture) + " us");
        check(paced.pictures >= (card < 60 ? card * 10 * 9 / 10 : 598), "and the pictures the card's rate");
        check(paced.latest_us <= 3 * 16'667 + 2 * picture, "and no picture shows a step much older than the card makes it");
    }
    check(paced_by(30'000, false).steps < 350, "with every list drawn the same card slows the game to its pictures");
#if defined(__linux__) && !defined(__ANDROID__)
    check(galaxy::render::kPresentNewestOnly, "desktop Linux follows the newest picture's rule");
#else
    check(!galaxy::render::kPresentNewestOnly, "only desktop Linux follows the newest picture's rule");
#endif
    if (failures != 0) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("render queue: all passed\n");
    return 0;
}
