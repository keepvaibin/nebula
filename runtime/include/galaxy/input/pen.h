// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A tablet's pen as the pointer: its place is the Star Pointer's, its tip is the left mouse button, its barrel button the
// right one, and leaving the tablet's range lets both go. Shared by the Windows window (WM_POINTER) and SDL's pen events.
#pragma once

#include "galaxy/input_bindings.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace galaxy::input {

struct PenButtonChange {
    MouseButton button = MouseButton::Left;
    bool down = false;
    friend bool operator==(PenButtonChange, PenButtonChange) = default;
};
struct PenChanges {
    std::array<PenButtonChange, 2> at{};
    std::size_t count = 0;
    [[nodiscard]] const PenButtonChange* begin() const noexcept { return at.data(); }
    [[nodiscard]] const PenButtonChange* end() const noexcept { return at.data() + count; }
};

// What the pen holds down, and what each report of it changes.
class PenTracker {
public:
    // A report: the tip on the tablet, the barrel button held.
    PenChanges report(bool tip, bool barrel) noexcept {
        in_range_ = true;
        return set(tip, barrel);
    }
    // Out of range, or taken from the window.
    PenChanges leave() noexcept {
        in_range_ = false;
        return set(false, false);
    }
    [[nodiscard]] bool in_range() const noexcept { return in_range_; }
    [[nodiscard]] bool tip() const noexcept { return tip_; }
    [[nodiscard]] bool barrel() const noexcept { return barrel_; }

private:
    PenChanges set(bool tip, bool barrel) noexcept {
        PenChanges changes;
        if (barrel != barrel_) changes.at[changes.count++] = {MouseButton::Right, barrel};
        if (tip != tip_) changes.at[changes.count++] = {MouseButton::Left, tip};
        tip_ = tip;
        barrel_ = barrel;
        return changes;
    }
    bool in_range_ = false, tip_ = false, barrel_ = false;
};

// Windows' POINTER_FLAG_INCONTACT and PEN_FLAG_BARREL (winuser.h).
inline constexpr std::uint32_t kWindowsPointerInContact = 0x4u;
inline constexpr std::uint32_t kWindowsPenBarrel = 0x1u;

// One axis of a Windows pen's place in screen pixels, with its fraction: the place on the tablet (himetric, `device_low`
// to `device_high`) on the display's pixels. Windows' own whole pixel where the rectangles are empty or disagree with it.
[[nodiscard]] inline float windows_pen_axis(long himetric, long device_low, long device_high, long display_low, long display_high,
                                            long pixel) noexcept {
    if (device_high <= device_low || display_high <= display_low) return static_cast<float>(pixel);
    const double at = static_cast<double>(display_low) + static_cast<double>(himetric - device_low) *
                      static_cast<double>(display_high - display_low) / static_cast<double>(device_high - device_low);
    return std::fabs(at - static_cast<double>(pixel)) <= 2.0 ? static_cast<float>(at) : static_cast<float>(pixel);
}

// The pen's place in the window's pixels while it is in range, for the pointer drawn at the picture's moment (the
// system's cursor has whole pixels); kNoPen otherwise.
inline constexpr std::uint64_t kNoPen = ~std::uint64_t{0};
inline std::atomic<std::uint64_t> g_pen_place{kNoPen};

}  // namespace galaxy::input
