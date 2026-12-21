// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The screen's ambient occlusion not drawn in a frame that asked for it (its pipeline, its targets or its upload memory
// not to be had). The game leaves out the player's wall shade while the screen's occlusion runs (render_core.cpp
// begin_walk_frame, picture_takes), so a frame whose occlusion was not drawn has neither: before the gold6 playtest every
// renderer let the miss go unsaid. Each renderer notes each frame's outcome here; after kMissesInRow misses in a row its
// ambient_occlusion_ready() says no for kHoldFrames frames (the game draws its own shade meanwhile), then it tries again.
// Said in a line: the first kLines holds, then every kLines-th.
#include <cstdint>
#include <cstdio>

namespace galaxy::render::core {

class AoMisses {
public:
    static constexpr unsigned kMissesInRow = 3u;
    static constexpr std::uint64_t kHoldFrames = 120u;
    static constexpr unsigned kLines = 8u;

    // This frame's outcome: drawn, or not and why (a few words, for the line).
    void note(bool drawn, std::uint64_t frame, const char* renderer, const char* why) noexcept {
        if (drawn) {
            in_row_ = 0u;
            return;
        }
        ++missed_;
        if (++in_row_ < kMissesInRow) return;
        in_row_ = 0u;
        held_until_ = frame + kHoldFrames;
        if (const unsigned held = holds_++; held < kLines || held % kLines == 0u) {
            std::fprintf(stderr,
                         "[ao] %s: the screen's occlusion was not drawn %u frames in a row (frame %llu: %s): off for %llu frames, "
                         "the game's own shade drawn meanwhile (hold %u, %llu frames missed in all)\n",
                         renderer, kMissesInRow, static_cast<unsigned long long>(frame), why != nullptr ? why : "-",
                         static_cast<unsigned long long>(kHoldFrames), held + 1u, static_cast<unsigned long long>(missed_));
        }
    }
    // Whether the renderer holds its occlusion off at `frame`.
    [[nodiscard]] bool holds(std::uint64_t frame) const noexcept { return frame < held_until_; }
    [[nodiscard]] std::uint64_t missed() const noexcept { return missed_; }

private:
    unsigned in_row_ = 0u;
    unsigned holds_ = 0u;
    std::uint64_t missed_ = 0u;
    std::uint64_t held_until_ = 0u;
};

}  // namespace galaxy::render::core
