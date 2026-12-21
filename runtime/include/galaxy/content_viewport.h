// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>

namespace galaxy {

// One integer-pixel content rectangle shared by presentation and host input.
// Keeping the fit here prevents render and pointer paths from disagreeing by a
// rounded pixel at letterbox or pillarbox edges.
struct ContentViewport {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
};

inline constexpr double kDesignContentAspect = 16.0 / 9.0;
// The narrowest and widest shapes the game draws for (nebula_game_api.h's NEBULA_DISPLAY_*_ASPECT): a phone held
// upright, and three 32:9 panels side by side. An output beyond them shows the nearest, fitted by the presentation.
inline constexpr double kNarrowestContentAspect = 9.0 / 21.0;
inline constexpr double kWidestContentAspect = 96.0 / 9.0;

// One rule for every output: the picture keeps the gameplay aspect, and a movie is
// fitted inside it by its frames' own aspect, with black around it, by the game
// (MoviePlayerSimple::draw), as at any other screen.
[[nodiscard]] inline double presentation_content_aspect(double gameplay_aspect, bool /*prerecorded_movie*/) noexcept {
    return gameplay_aspect;
}

struct PresentationContentSnapshot {
    ContentViewport viewport{};
    int surface_width{}, surface_height{};
    std::uint64_t generation{};
};

// The rectangle of the final blit, published by the render thread (the one
// writer) as sequence-locked atomic words. Input readers retry a bounded
// number of times and reject a snapshot of another surface size.
class PresentationContentPublication {
    std::atomic<std::uint64_t> version_{0}, extent_{0}, rectangle_{0};

public:
    bool publish(int width, int height, ContentViewport rect) noexcept {
        if (width <= 1 || height <= 1 || width > 65535 || height > 65535 || rect.left < 0 || rect.top < 0 ||
            rect.width <= 1 || rect.height <= 1 || rect.left > width - rect.width || rect.top > height - rect.height) {
            return false;
        }
        const auto extent = (static_cast<std::uint64_t>(width) << 32u) | static_cast<unsigned>(height);
        const auto rectangle = (static_cast<std::uint64_t>(rect.left) << 48u) |
                               (static_cast<std::uint64_t>(rect.top) << 32u) |
                               (static_cast<std::uint64_t>(rect.width) << 16u) | static_cast<unsigned>(rect.height);
        if (extent_.load() == extent && rectangle_.load() == rectangle && version_.load() != 0u) {
            return true;
        }
        const auto previous = version_.load();
        version_.store(previous + 1u);
        extent_.store(extent);
        rectangle_.store(rectangle);
        version_.store(previous + 2u);
        return true;
    }
    [[nodiscard]] std::optional<PresentationContentSnapshot> read() const noexcept {
        for (unsigned attempt = 0; attempt < 3u; ++attempt) {
            const auto before = version_.load();
            if (!before || (before & 1u)) {
                continue;
            }
            const auto extent = extent_.load(), rect = rectangle_.load();
            if (before != version_.load()) {
                continue;
            }
            return PresentationContentSnapshot{
                {static_cast<int>(rect >> 48u), static_cast<int>((rect >> 32u) & 65535u),
                 static_cast<int>((rect >> 16u) & 65535u), static_cast<int>(rect & 65535u)},
                static_cast<int>(extent >> 32u),
                static_cast<int>(extent & 0xffffffffu),
                before / 2u};
        }
        return {};
    }
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
inline PresentationContentPublication g_presentation_content;

// Center-fit an aspect ratio into a client/surface in physical pixels. The
// result uses half-open bounds [left,left+width) x [top,top+height), matching
// both D3D scissor rectangles and host pointer hit testing.
[[nodiscard]] inline ContentViewport fit_content_viewport(int surface_width, int surface_height,
                                                          double content_aspect = kDesignContentAspect) noexcept {
    if (surface_width <= 1 || surface_height <= 1 || !std::isfinite(content_aspect) || content_aspect <= 0.0) {
        return {};
    }

    ContentViewport viewport{0, 0, surface_width, surface_height};
    const double surface_aspect = static_cast<double>(surface_width) / static_cast<double>(surface_height);
    if (surface_aspect > content_aspect) {
        const double fitted_width =
            std::clamp(static_cast<double>(surface_height) * content_aspect, 2.0, static_cast<double>(surface_width));
        viewport.width = static_cast<int>(std::lround(fitted_width));
        viewport.left = (surface_width - viewport.width) / 2;
    } else if (surface_aspect < content_aspect) {
        const double fitted_height =
            std::clamp(static_cast<double>(surface_width) / content_aspect, 2.0, static_cast<double>(surface_height));
        viewport.height = static_cast<int>(std::lround(fitted_height));
        viewport.top = (surface_height - viewport.height) / 2;
    }
    return viewport;
}

}  // namespace galaxy
