// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Which of the frame's things change by themselves: a lamp whose colour the game pulses, a picture that runs over its surface, a pattern whose picture is
// put in the place of another. A mirror's ray that meets one brings another light in every frame, and no test of a pixel's averages tells that from noise in
// time: the item says so (word kRtItemChangesWord), the ray tells it on (rt_reflect.hlsl ReflectHitInfo), and the denoiser holds what it shows for fewer frames
// (rt_history.hlsli kRtChangingFrames).
// Told by what the game gives the draw: the values of its colour program, its pictures, and the rows its pictures lie by. Against what they were at most half a
// second before, the denoiser's whole memory: a drift too slow to be seen within it is none, and what the walk rounds between two steps is none either.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <unordered_map>

namespace galaxy::render::core {

inline constexpr std::size_t kRtItemChangesWord = 25u;     // of an item's row (rt_frame.hlsli kItemChangesAt)
inline constexpr std::uint32_t kRtItemChanges = 1u;        // that word's bit where the thing changes (rt_frame.hlsli kItemChanges)
inline constexpr std::uint32_t kRtItemLine = 2u;           // and where it is a glowing line of the lamps' list (kItemLine)
inline constexpr std::uint32_t kRtChangeSteps = 30u;       // the game's steps a change is remembered, and looked for: half a second
inline constexpr std::uint32_t kRtChangeFrames = 512u;     // and the most pictures, for a game that stands (a pause)
inline constexpr int kRtChangeColour = 8;                  // of 255: a thirtieth of white
inline constexpr float kRtChangeRow = 1.0f / 64.0f;        // of a picture's width

// What a draw shows that the game may change.
struct RtItemLook {
    std::array<std::uint32_t, 15> values{};    // its colour program's (rt_glue.cpp rt_program_live): the mask, six words of two signed halves, eight of four bytes
    std::array<std::uint32_t, 2> pictures{};   // its colour's
    std::array<float, 32> rows{};              // the 2 x 4 rows its pictures lie by: its colour map's, its warp's two, its other coordinate's
};

[[nodiscard]] inline bool rt_look_changed(const RtItemLook& a, const RtItemLook& b) noexcept {
    if (a.pictures != b.pictures || a.values[0] != b.values[0]) {
        return true;
    }
    for (std::size_t n = 1u; n < a.values.size(); ++n) {
        const std::uint32_t wide = n < 7u ? 16u : 8u;
        for (std::uint32_t bit = 0u; bit < 32u; bit += wide) {
            const auto of = [&](std::uint32_t word) {
                return wide == 16u ? int{static_cast<std::int16_t>(word >> bit & 0xFFFFu)} : static_cast<int>(word >> bit & 0xFFu);
            };
            if (std::abs(of(a.values[n]) - of(b.values[n])) >= kRtChangeColour) {
                return true;
            }
        }
    }
    for (std::size_t n = 0; n < a.rows.size(); ++n) {
        const float by = a.rows[n] - b.rows[n];
        // Its last two are where the picture begins: a whole picture on is the same one.
        if (!(std::fabs(n % 4u < 2u ? by : std::remainder(by, 1.0f)) < kRtChangeRow)) {
            return true;
        }
    }
    return false;
}

class RtItemChanges {
public:
    void clear() noexcept { seen_.clear(); }  // a new stage
    // A frame begins: `step` the game's. What no frame of a while has drawn is let go.
    void begin(std::uint32_t step) {
        step_ = step;
        if (++frame_ % kRtChangeFrames == 0u) {
            for (auto at = seen_.begin(); at != seen_.end();) {
                at = frame_ - at->second.told > kRtChangeFrames ? seen_.erase(at) : std::next(at);
            }
        }
    }
    // Whether the draw `key` names changes by itself. Seen for the first time it does not. Two of one name in a frame: the first's answer.
    [[nodiscard]] bool told(std::uint64_t key, const RtItemLook& look) {
        const auto [at, first] = seen_.try_emplace(key, Seen{look, step_, frame_, frame_, false});
        Seen& seen = at->second;
        if (!first && seen.told != frame_) {
            seen.told = frame_;
            const bool changed = rt_look_changed(seen.look, look);
            // The look it is held against is never older than kRtChangeSteps.
            if (changed || step_ - seen.step >= kRtChangeSteps || frame_ - seen.frame >= kRtChangeFrames) {
                seen = {look, step_, frame_, frame_, changed};
            }
        }
        return seen.changes;
    }

private:
    struct Seen {
        RtItemLook look;                 // as it was at `step`
        std::uint32_t step, frame, told;  // told: the last frame that drew it
        bool changes;                    // it was another before `step`
    };
    std::unordered_map<std::uint64_t, Seen> seen_;
    std::uint32_t step_ = 0u, frame_ = 0u;
};

}  // namespace galaxy::render::core
