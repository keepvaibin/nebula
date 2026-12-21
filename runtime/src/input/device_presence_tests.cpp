// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// When the attached controllers are read again (galaxy/input/device_presence.h): at once on a controller's arrival or
// loss and on a change of the device in use, else once a second; never twice for one change.
#include "galaxy/input/device_presence.h"
#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error Device presence policy must not include Windows.h
#endif
#include <cstdio>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}
}  // namespace

int main() {
    using namespace galaxy::input;
    PresenceWatch watch;
    check(presence_stale(watch, 7u, false, 5000u), "the first read lists the controllers");
    check(!presence_stale(watch, 7u, false, 5001u), "nothing changed: the list stands");
    check(presence_stale(watch, 8u, false, 5002u), "a controller plugged in is listed in the next frame");
    check(!presence_stale(watch, 8u, false, 5003u), "one arrival is listed once");
    check(presence_stale(watch, 9u, false, 5003u), "a controller let go in the same millisecond is listed too");
    check(presence_stale(watch, 9u, true, 5004u), "a new device in use lists the controllers");
    check(!presence_stale(watch, 9u, false, 5004u + kPresenceRecheckMs - 1u), "within a second nothing else lists");
    check(presence_stale(watch, 9u, false, 5004u + kPresenceRecheckMs), "a second on, the list is read again");
    PresenceWatch wrapped;
    wrapped.primed = true;
    wrapped.generation = 0xffffffffu;
    wrapped.checked_ms = 1u;
    check(presence_stale(wrapped, 0u, false, 2u), "the count wrapping round is still a change");
    if (failures == 0) std::printf("device presence: arrival, loss, device change and the once-a-second read pass\n");
    return failures == 0 ? 0 : 1;
}
