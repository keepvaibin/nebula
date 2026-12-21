// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The display's safe area (notches, rounded corners, system bars) as the game's picture sees it: a picture of another shape
// than the window is fitted into its middle, and the bars beside it keep some or all of an inset clear already. Header only:
// safe_area_tests.cpp.

#include <algorithm>
#include <cstdint>

namespace galaxy::ui {

struct SafeInsets {
    std::uint32_t left = 0u, top = 0u, right = 0u, bottom = 0u;
};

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
