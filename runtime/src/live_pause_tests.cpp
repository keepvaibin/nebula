// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// live_pause.h: off at start, held while any mod holds it, each mod's hold its own, a mod's hold gone with the mod, every
// hold gone at the title, and none taken during a benchmark (letting go is never refused).
#include "galaxy/live_pause.h"

#include <cstdio>

namespace {
namespace lp = galaxy::live_pause;

int s_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

bool g_benchmark = false;
bool benchmark_running() { return g_benchmark; }
}  // namespace

int main() {
    const int mod_a = 0, mod_b = 0;
    expect(!lp::active(), "off at start");
    expect(lp::set(&mod_a, false) == lp::Answer::Ok && !lp::active(), "letting go of none held: Ok, still off");

    expect(lp::set(&mod_a, true) == lp::Answer::Ok && lp::active() && lp::held_by(&mod_a), "a mod holds it");
    expect(lp::set(&mod_a, true) == lp::Answer::Ok && lp::active(), "held again: the same hold");
    expect(lp::set(&mod_b, true) == lp::Answer::Ok && lp::held_by(&mod_b), "a second mod holds it too");
    expect(lp::set(&mod_a, false) == lp::Answer::Ok && lp::active() && !lp::held_by(&mod_a),
           "one lets go: the other's hold keeps it on");
    expect(lp::set(&mod_b, false) == lp::Answer::Ok && !lp::active(), "the last lets go: off");

    // The mod gone (its stop, its crash, its take-out): its hold ends with it.
    (void)lp::set(&mod_a, true);
    (void)lp::set(&mod_b, true);
    lp::forget(&mod_a);
    expect(lp::active() && !lp::held_by(&mod_a) && lp::held_by(&mod_b), "a gone mod's hold ends, the other's stays");
    lp::forget(&mod_b);
    expect(!lp::active(), "both gone: off");

    // The title: every hold ends.
    (void)lp::set(&mod_a, true);
    (void)lp::set(&mod_b, true);
    expect(lp::end_all() && !lp::active() && !lp::held_by(&mod_a) && !lp::held_by(&mod_b), "the title ends every hold");
    expect(!lp::end_all(), "none left to end");

    // A benchmark: no hold taken; letting go still answered.
    lp::set_benchmark_check(benchmark_running);
    g_benchmark = true;
    expect(lp::set(&mod_a, true) == lp::Answer::Busy && !lp::active(), "busy during a benchmark: nothing held");
    g_benchmark = false;
    expect(lp::set(&mod_a, true) == lp::Answer::Ok && lp::active(), "held after it");
    g_benchmark = true;
    expect(lp::set(&mod_a, false) == lp::Answer::Ok && !lp::active(), "letting go is never refused");
    g_benchmark = false;
    lp::set_benchmark_check(nullptr);

    if (s_failures == 0) std::printf("live pause: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
