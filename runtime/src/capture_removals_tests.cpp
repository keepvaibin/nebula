// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The devices the system took away (galaxy/capture_removals.h): an unplugged camera SDL still lists while it is open is
// known as removed on the camera's thread once the event thread marked it; another camera is not.
#include "galaxy/capture_removals.h"

#include <iostream>
#include <thread>

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) std::cerr << "FAILED: " << message << '\n';
    return condition;
}

}  // namespace

int main() {
    bool ok = true;
    galaxy::capture::RemovedDevices removed;
    ok &= expect(!removed.removed(7u), "nothing marked: no camera removed");
    std::thread events([&] { removed.mark(7u); });  // SDL's event watch, on the thread that pumps
    events.join();
    ok &= expect(removed.removed(7u), "a camera marked on the event thread is removed on the camera's thread");
    ok &= expect(!removed.removed(8u), "another camera (one plugged in again: a new id) is not removed");
    removed.mark(7u);
    removed.mark(0u);
    ok &= expect(!removed.removed(0u), "no id (0) is never marked");
    for (std::uint32_t id = 100u; id < 300u; ++id) removed.mark(id);
    ok &= expect(removed.removed(299u), "the newest marks are kept past the store's size");
    ok &= expect(!removed.removed(7u), "the oldest are let go past the store's size");
    if (!ok) return 1;
    std::cout << "capture removals tests passed\n";
    return 0;
}
