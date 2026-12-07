// SPDX-License-Identifier: GPL-3.0-only
// The camera's hand-over between a closed opener and the next (galaxy/capture_handover.h, M-012 on Linux): the next open waits
// for a closed holder to let the device go, never for a holder still open, no longer than its bound or its own item's close.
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
    const bool free = handover.wait_for_closing(new_stop, Clock::now() + std::chrono::seconds(2));
    const bool after_release = released.load();
    old_thread.join();
    ok &= expect(free && after_release, "the next open waits until the closed one let go");
    ok &= expect(ms_since(start) < 1000.0, "and no longer than that");
    ok &= expect(!handover.closing(), "nothing closing after the let-go");
    return ok;
}

// Another mod's camera, still open: its device is busy, and the waiter's own open answers ABSENT at once, not after a wait.
bool an_open_holder_is_not_waited_for() {
    DeviceHandover handover;
    std::atomic<bool> other_stop{false};
    std::atomic<bool> mine{false};
    int other = 0;
    handover.hold(&other, &other_stop);
    const auto start = Clock::now();
    const bool free = handover.wait_for_closing(mine, Clock::now() + std::chrono::seconds(2));
    bool ok = expect(free && ms_since(start) < 100.0, "a holder still open is not waited for");
    handover.let_go(&other);
    return ok;
}

// A holder that never lets go (a stuck driver): the waiter gives up at its bound; and a waiter closed meanwhile gives up at once.
bool the_wait_is_bounded() {
    DeviceHandover handover;
    std::atomic<bool> stuck_stop{true};
    std::atomic<bool> mine{false};
    int stuck = 0;
    handover.hold(&stuck, &stuck_stop);
    auto start = Clock::now();
    bool free = handover.wait_for_closing(mine, Clock::now() + milliseconds(80));
    bool ok = expect(!free && ms_since(start) >= 75.0 && ms_since(start) < 1000.0, "a holder that never lets go: the bound ends it");
    std::thread closer([&] {
        std::this_thread::sleep_for(milliseconds(30));
        mine.store(true);
    });
    start = Clock::now();
    free = handover.wait_for_closing(mine, Clock::now() + std::chrono::seconds(5));
    closer.join();
    ok &= expect(!free && ms_since(start) < 1000.0, "the waiter's own close ends its wait");
    handover.let_go(&stuck);
    ok &= expect(!handover.closing(), "let go: nothing closing");
    return ok;
}

// Several closed and reopened in a row (the probe's --reopen-gap 0 loop): each waits for the one before.
bool a_close_and_open_loop() {
    DeviceHandover handover;
    bool ok = true;
    std::atomic<bool> stops[6];
    for (auto& s : stops) s.store(false);
    int items[6] = {};
    std::atomic<int> holding{0};
    std::atomic<int> most{0};
    std::thread threads[6];
    for (int i = 0; i < 6; ++i) {
        threads[i] = std::thread([&, i] {
            if (!handover.wait_for_closing(stops[i], Clock::now() + std::chrono::seconds(2)) && stops[i].load()) {
                return;  // closed while it waited: it never opens (luma_capture.cpp camera_thread)
            }
            const int now = holding.fetch_add(1) + 1;
            int seen = most.load();
            while (now > seen && !most.compare_exchange_weak(seen, now)) {
            }
            handover.hold(&items[i], &stops[i]);
            while (!stops[i].load()) std::this_thread::sleep_for(milliseconds(1));
            std::this_thread::sleep_for(milliseconds(20));  // the driver's close
            holding.fetch_sub(1);
            handover.let_go(&items[i]);
        });
        std::this_thread::sleep_for(milliseconds(15));  // the frames it is open
        stops[i].store(true);                           // closed; the next opens at once
    }
    for (auto& t : threads) t.join();
    ok &= expect(most.load() == 1, "never two holding the device at once");
    return ok;
}

}  // namespace

int main() {
    bool ok = true;
    ok &= a_closed_holder_is_waited_for();
    ok &= an_open_holder_is_not_waited_for();
    ok &= the_wait_is_bounded();
    ok &= a_close_and_open_loop();
    if (!ok) return 1;
    std::cout << "capture handover tests passed\n";
    return 0;
}
