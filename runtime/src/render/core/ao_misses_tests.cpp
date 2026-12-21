// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The screen's occlusion not drawn (core/ao_misses.h): a renderer holds it off after a few misses in a row, so the game's own
// shade is drawn, and tries again after the hold; one miss among drawn frames holds nothing.
#include "ao_misses.h"

#include <cstdio>

namespace {
bool expect(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    return ok;
}
}  // namespace

int main() {
    using galaxy::render::core::AoMisses;
    bool ok = true;
    AoMisses m;
    std::uint64_t frame = 10u;
    m.note(false, frame++, "test", "one");
    m.note(true, frame++, "test", nullptr);
    m.note(false, frame++, "test", "two");
    ok &= expect(!m.holds(frame) && m.missed() == 2u, "misses among drawn frames hold nothing");
    m.note(true, frame++, "test", nullptr);  // the row starts again
    for (unsigned i = 0; i < AoMisses::kMissesInRow; ++i) m.note(false, frame++, "test", "pipeline");
    ok &= expect(m.holds(frame), "misses in a row hold the occlusion off");
    ok &= expect(m.holds(frame - 1u + AoMisses::kHoldFrames - 1u) && !m.holds(frame - 1u + AoMisses::kHoldFrames),
                 "for kHoldFrames frames, then it is tried again");
    return ok ? 0 : 1;
}
