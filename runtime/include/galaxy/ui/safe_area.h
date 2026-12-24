// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The display's safe area (notches, rounded corners, system bars) as the game's picture sees it: a picture of another shape
// than the window is fitted into its middle, and the bars beside it keep some or all of an inset clear already. Header only:
// safe_area_tests.cpp.

#include <algorithm>
#include <cstdint>
#include <span>

namespace galaxy::ui {

struct SafeInsets {
    std::uint32_t left = 0u, top = 0u, right = 0u, bottom = 0u;
};

// A camera hole or a notch, in the window's pixels.
struct Cutout {
    std::uint32_t left = 0u, top = 0u, right = 0u, bottom = 0u;
};

// What the game's corner displays keep clear of, in the window's pixels: nothing but a cutout that stands in a corner itself. They sit as
// far from the edges as the game draws them at 16:9, on every screen. The strips a system keeps for its gestures (a phone's back swipe) take
// no room from them, nor does a hole in the middle of an edge: moved in for those, the counters and buttons left their corners on both
// sides of every phone. A cutout in a corner moves the display there by the shorter of the two ways that clear it.
[[nodiscard]] inline SafeInsets corner_insets(std::uint32_t width, std::uint32_t height, std::span<const Cutout> cutouts) noexcept {
    const std::uint32_t reach = std::min(width, height) * 3u / 8u;  // the tallest corner display (LIFE) ends there
    SafeInsets out;
    for (const Cutout& c : cutouts) {
        if (c.right <= c.left || c.bottom <= c.top || c.right > width || c.bottom > height) continue;
        const bool left = c.left < reach, right = c.right > width - reach, top = c.top < reach, bottom = c.bottom > height - reach;
        if ((!left && !right) || (!top && !bottom)) continue;
        const std::uint32_t across = left ? c.right : width - c.left;
        const std::uint32_t down = top ? c.bottom : height - c.top;
        std::uint32_t& side = across <= down ? (left ? out.left : out.right) : (top ? out.top : out.bottom);
        side = std::max(side, std::min(across, down));
    }
    return out;
}

// `window`'s insets in pixels as thousandths of the fitted picture's width (left, right) and height (top, bottom).
// `aspect`: the picture's width over its height; 0 or less: it fills the window.
[[nodiscard]] inline SafeInsets picture_insets(std::uint32_t width, std::uint32_t height, SafeInsets window, double aspect) noexcept {
    if (width == 0u || height == 0u) return {};
    double shown_width = width;
    double shown_height = height;
    if (aspect > 0.0) {
        shown_width = std::min(shown_width, height * aspect);
        shown_height = std::min(shown_height, width / aspect);
    }
    const double beside = (width - shown_width) * 0.5;
    const double above = (height - shown_height) * 0.5;
    const auto share = [](double inset, double bar, double size) {
        return static_cast<std::uint32_t>(std::clamp(std::max(inset - bar, 0.0) / size * 1000.0 + 0.5, 0.0, 1000.0));
    };
    return {share(window.left, beside, shown_width), share(window.top, above, shown_height), share(window.right, beside, shown_width),
            share(window.bottom, above, shown_height)};
}

// Two of them in a word, as NEBULA_OPTION_PICTURE_SAFE_* carry them: `down` (top or bottom) in the low 16 bits, `across`
// (left or right) in the high.
[[nodiscard]] constexpr std::uint32_t pack_insets(std::uint32_t down, std::uint32_t across) noexcept {
    return (down & 0xFFFFu) | (across & 0xFFFFu) << 16u;
}

}  // namespace galaxy::ui
