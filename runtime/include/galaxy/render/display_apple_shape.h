// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What svc.display's Metal pictures and Apple windows work out without a screen (renderer_mtl_display.mm,
// display_backend_mac.mm, display_backend_ios.mm): where a picture sits, its sizes, the drawables that are free, and what
// a window's events mean. Plain C++, so it is tested on any machine (display_apple_shape_tests.cpp).
#pragma once

#include "luma_display.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace galaxy::display::apple {

struct Size {
    std::uint32_t width = 0u, height = 0u;
    bool operator==(const Size&) const = default;
};

struct Placed {
    std::int32_t left = 0, top = 0;
    std::uint32_t width = 0u, height = 0u;
    bool operator==(const Placed&) const = default;
};

// `shape`'s proportions fitted whole and centred into `surface`; no shape (0): the surface.
[[nodiscard]] inline Placed fit_picture(Size surface, Size shape) noexcept {
    if (surface.width == 0u || surface.height == 0u || shape.width == 0u || shape.height == 0u) {
        return {0, 0, surface.width, surface.height};
    }
    Placed out{0, 0, surface.width, surface.height};
    const std::uint64_t wide = std::uint64_t{surface.width} * shape.height;
    const std::uint64_t tall = std::uint64_t{surface.height} * shape.width;
    if (wide > tall) {  // the surface is wider than the picture: bars at the sides
        out.width = static_cast<std::uint32_t>(std::max<std::uint64_t>((tall + shape.height / 2u) / shape.height, 1u));
    } else if (tall > wide) {
        out.height = static_cast<std::uint32_t>(std::max<std::uint64_t>((wide + shape.width / 2u) / shape.width, 1u));
    }
    out.left = static_cast<std::int32_t>((surface.width - out.width) / 2u);
    out.top = static_cast<std::int32_t>((surface.height - out.height) / 2u);
    return out;
}

// The 3-D scene's pixels: `fitted` times `scale`, made smaller in the same shape where either side passes `most`.
[[nodiscard]] inline Size scene_size(Size fitted, float scale, std::uint32_t most) noexcept {
    double factor = scale > 0.0f ? std::clamp(static_cast<double>(scale), static_cast<double>(LUMA_DISPLAY_SCALE_LEAST),
                                              static_cast<double>(LUMA_DISPLAY_SCALE_MOST))
                                 : 1.0;
    const double longest = static_cast<double>(std::max(fitted.width, fitted.height)) * factor;
    if (most != 0u && longest > static_cast<double>(most)) {
        factor *= static_cast<double>(most) / longest;
    }
    const auto side = [&](std::uint32_t v) {
        const auto made = static_cast<std::uint32_t>(std::lround(static_cast<double>(v) * factor));
        return std::clamp(made, 1u, most != 0u ? most : ~0u);
    };
    return {side(fitted.width), side(fitted.height)};
}

// The pictures of one layer that are not finished: a layer of three drawables has one free while fewer than two are, so
// nextDrawable is called only then and returns at once. A picture is finished when its drawable was presented (or
// dropped), and, where the system never says (a window that is never shown, the Simulator), kSilentMs after the card was
// done with it. Any thread.
class DrawableGate {
public:
    static constexpr unsigned kUnfinishedMost = 2u;
    static constexpr std::uint64_t kSilentMs = 250u;

    [[nodiscard]] bool free(std::uint64_t now_ms) noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        return unfinished(now_ms) < kUnfinishedMost;
    }
    // A drawable is taken: the picture's number for presented and done; 0: none was free.
    [[nodiscard]] std::uint64_t take(std::uint64_t now_ms) noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (unfinished(now_ms) >= kUnfinishedMost) {
            return 0u;
        }
        for (Picture& picture : pictures_) {
            if (picture.number == 0u) {
                picture = {++taken_, 0u, false};
                return picture.number;
            }
        }
        return 0u;
    }
    // The drawable was not had after all, or it was shown, or dropped.
    void presented(std::uint64_t number) noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (Picture* const picture = find(number)) {
            *picture = {};
        }
    }
    void done(std::uint64_t number, std::uint64_t now_ms) noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (Picture* const picture = find(number)) {
            picture->done = true;
            picture->done_ms = now_ms;
        }
    }

private:
    struct Picture {
        std::uint64_t number = 0u;
        std::uint64_t done_ms = 0u;
        bool done = false;
    };
    [[nodiscard]] unsigned unfinished(std::uint64_t now_ms) noexcept {
        unsigned count = 0u;
        for (Picture& picture : pictures_) {
            if (picture.number != 0u && picture.done && now_ms - picture.done_ms >= kSilentMs) {
                picture = {};
            }
            count += picture.number != 0u ? 1u : 0u;
        }
        return count;
    }
    [[nodiscard]] Picture* find(std::uint64_t number) noexcept {
        for (Picture& picture : pictures_) {
            if (number != 0u && picture.number == number) {
                return &picture;
            }
        }
        return nullptr;
    }

    std::mutex mutex_;
    std::array<Picture, kUnfinishedMost> pictures_{};
    std::uint64_t taken_ = 0u;
};

// A window's content in points for a picture of `pixels` at `scale` pixels a point, made smaller in the same shape where
// the screen has not the room (`room`, points).
struct Points {
    double width = 0.0, height = 0.0;
};
[[nodiscard]] inline Points window_points(Size pixels, double scale, Points room) noexcept {
    const double per_point = scale > 0.0 ? scale : 1.0;
    Points out{pixels.width / per_point, pixels.height / per_point};
    double fit = 1.0;
    if (room.width > 0.0 && out.width > room.width) {
        fit = room.width / out.width;
    }
    if (room.height > 0.0 && out.height * fit > room.height) {
        fit = room.height / out.height;
    }
    return {std::floor(out.width * fit), std::floor(out.height * fit)};
}

[[nodiscard]] inline Size pixels_of(Points points, double scale) noexcept {
    const double per_point = scale > 0.0 ? scale : 1.0;
    const auto side = [per_point](double v) { return static_cast<std::uint32_t>(std::lround(std::max(v, 0.0) * per_point)); };
    return {side(points.width), side(points.height)};
}

// A pointer's place in a view: 0 to 1 across and down (from the top), also outside it.
struct Place {
    float x = 0.0f, y = 0.0f;
    bool inside = false;
};
[[nodiscard]] inline Place pointer_place(double x, double y_from_top, Points view) noexcept {
    Place out;
    if (view.width <= 0.0 || view.height <= 0.0) {
        return out;
    }
    out.x = static_cast<float>(x / view.width);
    out.y = static_cast<float>(y_from_top / view.height);
    out.inside = x >= 0.0 && y_from_top >= 0.0 && x < view.width && y_from_top < view.height;
    return out;
}

// NSEvent.buttonNumber (0 left, 1 right, 2 middle, 3 back, 4 forward); 0: a button the service has none for.
[[nodiscard]] inline std::uint32_t mouse_button(long number) noexcept {
    switch (number) {
    case 0: return LUMA_DISPLAY_BUTTON_PRIMARY;
    case 1: return LUMA_DISPLAY_BUTTON_SECONDARY;
    case 2: return LUMA_DISPLAY_BUTTON_MIDDLE;
    case 3: return LUMA_DISPLAY_BUTTON_BACK;
    case 4: return LUMA_DISPLAY_BUTTON_FORWARD;
    default: return 0u;
    }
}

// A pen's side buttons from NSEvent.buttonMask (NSEventButtonMaskPenLowerSide 2, PenUpperSide 4).
[[nodiscard]] inline std::uint32_t pen_buttons(std::uint32_t mask) noexcept {
    return ((mask & 2u) != 0u ? LUMA_DISPLAY_BUTTON_SECONDARY : 0u) | ((mask & 4u) != 0u ? LUMA_DISPLAY_BUTTON_MIDDLE : 0u);
}

// NSEvent.scrollingDeltaX and Y in notches, right and up more (AppKit's x counts to the left): a wheel's lines, or a
// trackpad's points at ten to a notch, as the main window counts them.
struct Wheel {
    float x = 0.0f, y = 0.0f;
};
[[nodiscard]] inline Wheel wheel_notches(double delta_x, double delta_y, bool precise) noexcept {
    const double per_notch = precise ? 10.0 : 1.0;
    return {static_cast<float>(-delta_x / per_notch), static_cast<float>(delta_y / per_notch)};
}

// A screen's orientation from its pixels as turned and the degrees the system turned it by.
[[nodiscard]] inline std::uint32_t orientation(std::uint32_t width, std::uint32_t height, double degrees) noexcept {
    const int quarter = ((static_cast<int>(std::lround(degrees / 90.0)) % 4) + 4) % 4;
    if (width >= height) {
        return quarter >= 2 ? LUMA_DISPLAY_LANDSCAPE_FLIPPED : LUMA_DISPLAY_LANDSCAPE;
    }
    return quarter >= 2 ? LUMA_DISPLAY_PORTRAIT_FLIPPED : LUMA_DISPLAY_PORTRAIT;
}

// A screen's id from its UUID's bytes (FNV-1a): the same each time it is connected, never 0.
[[nodiscard]] inline std::uint64_t screen_id(const std::uint8_t* bytes, std::size_t count) noexcept {
    std::uint64_t hash = 1469598103934665603ull;
    for (std::size_t i = 0; i < count; ++i) {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash != 0u ? hash : 1u;
}

}  // namespace galaxy::display::apple
