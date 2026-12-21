// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A held spin button as the presses the game reads.
#include "galaxy/input/spin_hold.h"

#include <cstdio>
#include <initializer_list>

namespace {
int failures = 0;
void expect(bool ok, const char* what, double value = 0.0) {
    if (!ok) {
        ++failures;
        std::printf("FAILED: %s (%g)\n", what, value);
    }
}
}  // namespace

int main() {
    using galaxy::input::SpinHold;
    for (const double rate : {60.0, 144.0, 1000.0}) {
        SpinHold off, on;
        unsigned offs = 0u, ons = 0u;
        for (unsigned i = 0; i < static_cast<unsigned>(rate * 2.0); ++i) {
            const double now = 10.0 + i / rate;
            offs += off.update(true, false, now);
            ons += on.update(true, true, now);
        }
        expect(offs == 1u, "held, one press", offs);
        // Two seconds: the first and one each kAgain, each a frame late at most.
        const double most = 2.0 / SpinHold::kAgain + 1.0;
        expect(ons <= most && ons >= 2.0 / (SpinHold::kAgain + 1.0 / rate) - 1.0, "held to spin, one each eighth of a second", ons);
        expect(on.update(false, true, 20.0) == 0u, "let go, none");
        expect(on.update(true, true, 20.001) == 1u, "pressed again, at once");
    }
    // A press counts as a swing for six frames at 60 a second, and the next needs one between.
    expect(SpinHold::kAgain > 7.0 / 60.0, "two presses are never one swing", SpinHold::kAgain);
    if (failures == 0) std::printf("spin hold: all passed\n");
    return failures == 0 ? 0 : 1;
}
