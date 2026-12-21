// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The camera's hand-over between a closed opener and the next (galaxy/capture_handover.h, M-012 on Linux): the next open waits
// for a closed holder to let the device go, never for a holder still open, no longer than its bound or its own item's close;
// the wait and the claim are one step, so a thread still inside its open is waited for too.
#include "galaxy/capture_handover.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

namespace {

using galaxy::capture::DeviceHandover;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

bool expect(bool condition, const char* message) {
    if (!condition) std::cerr << "FAILED: " << message << '\n';
    return condition;
}

double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// The laptop's failure: a camera closed, the next open in the next frame. The old thread lets the device go 60 ms after its
// close (its SDL_CloseCamera); the new one must not open before that.
bool a_closed_holder_is_waited_for() {
    DeviceHandover handover;
    std::atomic<bool> old_stop{false};
    std::atomic<bool> new_stop{false};
    int old_item = 0;
    int new_item = 0;
    handover.hold(&old_item, &old_stop);
    bool ok = expect(!handover.closing(), "an open holder is not closing");
    old_stop.store(true);  // the mod's close
    ok &= expect(handover.closing(), "a closed holder that still holds the device is closing");
    std::atomic<bool> released{false};
    std::thread old_thread([&] {
        std::this_thread::sleep_for(milliseconds(60));
        released.store(true);
        handover.let_go(&old_item);
    });
    const auto start = Clock::now();
    const bool claimed = handover.claim(&new_item, new_stop, Clock::now() + std::chrono::seconds(2));
    const bool after_release = released.load();
    old_thread.join();
    ok &= expect(claimed && after_release, "the next open waits until the closed one let go");
    ok &= expect(ms_since(start) < 1000.0, "and no longer than that");
    ok &= expect(!handover.closing(), "nothing closing after the let-go (the new holder is open)");
    new_stop.store(true);
    ok &= expect(handover.closing(), "the claim holds: closing the new one makes it a closed holder");
    handover.let_go(&new_item);
    ok &= expect(!handover.closing(), "and its let-go ends it");
    return ok;
}

// The gap the claim closes: a thread that claimed and is still inside its open (SDL_OpenCamera, tens of milliseconds on a
// real camera) when its item is closed. The next claim must wait for that thread's let-go, which comes after its open.
bool a_holder_still_opening_is_waited_for() {
    DeviceHandover handover;
    std::atomic<bool> first_stop{false};
    std::atomic<bool> next_stop{false};
    int first = 0;
    int next = 0;
    bool ok = expect(handover.claim(&first, first_stop, Clock::now() + std::chrono::seconds(2)), "a free device: claimed at once");
    first_stop.store(true);  // closed while its thread is still opening
    std::atomic<bool> released{false};
    std::thread opener([&] {
        std::this_thread::sleep_for(milliseconds(50));  // the open returns, sees the close, closes the device
        released.store(true);
        handover.let_go(&first);
    });
    const bool claimed = handover.claim(&next, next_stop, Clock::now() + std::chrono::seconds(2));
    const bool after_release = released.load();
    opener.join();
    ok &= expect(claimed && after_release, "a holder closed during its open is waited for");
    handover.let_go(&next);
    return ok;
}

// An item closed before its thread's turn: it claims nothing and never opens, and the next claim does not wait for it.
bool a_closed_item_claims_nothing() {
    DeviceHandover handover;
    std::atomic<bool> closed{true};
    std::atomic<bool> next_stop{false};
    int item = 0;
    int next = 0;
    const auto start = Clock::now();
    bool ok = expect(!handover.claim(&item, closed, Clock::now() + std::chrono::seconds(2)) && ms_since(start) < 100.0,
                     "an item closed before its claim: refused at once");
    ok &= expect(!handover.closing(), "and it holds nothing");
    ok &= expect(handover.claim(&next, next_stop, Clock::now() + milliseconds(50)), "the next claims the device at once");
    handover.let_go(&next);
    return ok;
}

// Another mod's camera, still open: its device is busy, and the waiter's own open answers ABSENT at once, not after a wait.
bool an_open_holder_is_not_waited_for() {
    DeviceHandover handover;
    std::atomic<bool> other_stop{false};
    std::atomic<bool> mine{false};
    int other = 0;
    int me = 0;
    handover.hold(&other, &other_stop);
    const auto start = Clock::now();
    const bool claimed = handover.claim(&me, mine, Clock::now() + std::chrono::seconds(2));
    bool ok = expect(claimed && ms_since(start) < 100.0, "a holder still open is not waited for");
    handover.let_go(&me);  // its open failed (the device busy)
    handover.let_go(&other);
    ok &= expect(!handover.closing(), "both let go: nothing closing");
    return ok;
}

// A holder that never lets go (a stuck driver): the waiter gives up at its bound; and a waiter closed meanwhile gives up at once.
// Neither holds the device after.
bool the_wait_is_bounded() {
    DeviceHandover handover;
    std::atomic<bool> stuck_stop{true};
    std::atomic<bool> mine{false};
    int stuck = 0;
    int me = 0;
    handover.hold(&stuck, &stuck_stop);
    auto start = Clock::now();
    bool claimed = handover.claim(&me, mine, Clock::now() + milliseconds(80));
    bool ok = expect(!claimed && ms_since(start) >= 75.0 && ms_since(start) < 1000.0, "a holder that never lets go: the bound ends it");
    std::thread closer([&] {
        std::this_thread::sleep_for(milliseconds(30));
        mine.store(true);
    });
    start = Clock::now();
    claimed = handover.claim(&me, mine, Clock::now() + std::chrono::seconds(5));
    closer.join();
    ok &= expect(!claimed && ms_since(start) < 1000.0, "the waiter's own close ends its wait");
    handover.let_go(&stuck);
    ok &= expect(!handover.closing(), "let go: nothing closing (the refused waiter held nothing)");
    return ok;
}

// Closed and opened again in a row (the probe's --reopen-gap 0 loop), many rounds, the close coming at once, after 1 ms or
// after 5 ms: never two holding the device at once, however the threads are scheduled.
bool a_close_and_open_loop() {
    constexpr int kRounds = 40;
    constexpr int kThreads = 6;
    std::atomic<int> holding{0};
    std::atomic<int> most{0};
    for (int round = 0; round < kRounds; ++round) {
        DeviceHandover handover;
        std::atomic<bool> stops[kThreads];
        for (auto& s : stops) s.store(false);
        int items[kThreads] = {};
        std::thread threads[kThreads];
        for (int i = 0; i < kThreads; ++i) {
            threads[i] = std::thread([&, i] {
                if (!handover.claim(&items[i], stops[i], Clock::now() + std::chrono::seconds(2))) {
                    return;  // closed before or while it waited: it never opens (luma_capture.cpp camera_thread)
                }
                const int now = holding.fetch_add(1) + 1;
                int seen = most.load();
                while (now > seen && !most.compare_exchange_weak(seen, now)) {
                }
                while (!stops[i].load()) std::this_thread::sleep_for(milliseconds(1));
                std::this_thread::sleep_for(milliseconds(2));  // the driver's close
                holding.fetch_sub(1);
                handover.let_go(&items[i]);
            });
            const int gap = (round + i) % 3 == 0 ? 0 : (round + i) % 3 == 1 ? 1 : 5;  // the frames it is open
            if (gap > 0) std::this_thread::sleep_for(milliseconds(gap));
            stops[i].store(true);  // closed; the next opens at once
        }
        for (auto& t : threads) t.join();
    }
    return expect(most.load() == 1, "never two holding the device at once");
}

}  // namespace

int main() {
    bool ok = true;
    ok &= a_closed_holder_is_waited_for();
    ok &= a_holder_still_opening_is_waited_for();
    ok &= a_closed_item_claims_nothing();
    ok &= an_open_holder_is_not_waited_for();
    ok &= the_wait_is_bounded();
    ok &= a_close_and_open_loop();
    if (!ok) return 1;
    std::cout << "capture handover tests passed\n";
    return 0;
}
