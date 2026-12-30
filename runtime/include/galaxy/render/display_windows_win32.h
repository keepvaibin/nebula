#pragma once

// svc.display on Windows (display_backend_win32.cpp): which windows are a mod's displays, what the game's own window
// and its input ask of them, and the arithmetic of their places, styles and events.

#include "galaxy/windows_api.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <string_view>

#include "luma_display.h"
#include "nebula_game_api.h"

namespace galaxy::display {

// ---- Which windows are displays ----

inline std::array<std::atomic<HWND>, NEBULA_OUTPUTS_MOST> g_display_windows{};
inline std::atomic<unsigned> g_display_window_count{0u};

[[nodiscard]] inline bool is_display_window(HWND window) noexcept {
    if (window == nullptr || g_display_window_count.load(std::memory_order_acquire) == 0u) {
        return false;
    }
    return std::any_of(g_display_windows.begin(), g_display_windows.end(),
                       [window](const std::atomic<HWND>& of) { return of.load(std::memory_order_relaxed) == window; });
}

// The mouse is over a display's window: the game's own pointer is not there, even where the two windows overlap.
[[nodiscard]] inline bool cursor_on_display() noexcept {
    if (g_display_window_count.load(std::memory_order_acquire) == 0u) {
        return false;
    }
    POINT at{};
    if (!GetCursorPos(&at)) {
        return false;
    }
    const HWND under = WindowFromPoint(at);
    return under != nullptr && is_display_window(GetAncestor(under, GA_ROOT));
}

// ---- What the game's window passes on (host_window_win32.cpp), on its own thread ----

// Posted to the game's window: the backend has windows to make, change or destroy.
inline constexpr UINT kDisplayMessage = WM_USER + 0x49;
void run_window_commands(HWND main) noexcept;
// The screens changed, or the game's window went to another one.
void main_screens_changed(HWND main) noexcept;

// ---- Arithmetic ----

struct Size {
    long width = 0, height = 0;
};

// A window's picture of the size asked for, made smaller in its own shape where the room is not enough.
[[nodiscard]] inline Size fit_picture(Size wanted, Size room) noexcept {
    constexpr long kLeast = static_cast<long>(LUMA_DISPLAY_SIDE_LEAST);
    constexpr long kMost = static_cast<long>(LUMA_DISPLAY_SIDE_MOST);
    wanted.width = std::clamp(wanted.width, kLeast, kMost);
    wanted.height = std::clamp(wanted.height, kLeast, kMost);
    room.width = std::max(room.width, kLeast);
    room.height = std::max(room.height, kLeast);
    if (wanted.width <= room.width && wanted.height <= room.height) {
        return wanted;
    }
    const double scale = std::min(static_cast<double>(room.width) / static_cast<double>(wanted.width),
                                  static_cast<double>(room.height) / static_cast<double>(wanted.height));
    const auto side = [scale](long of, long most) {
        return std::clamp(static_cast<long>(static_cast<double>(of) * scale + 0.5), kLeast, most);
    };
    return {side(wanted.width, room.width), side(wanted.height, room.height)};
}

// `quarter_turns`: DEVMODE's dmDisplayOrientation (0, 90, 180, 270 degrees as 0 to 3).
[[nodiscard]] inline std::uint32_t orientation_of(long width, long height, unsigned quarter_turns) noexcept {
    const bool flipped = quarter_turns == 2u || quarter_turns == 3u;
    if (height > width) {
        return flipped ? LUMA_DISPLAY_PORTRAIT_FLIPPED : LUMA_DISPLAY_PORTRAIT;
    }
    return flipped ? LUMA_DISPLAY_LANDSCAPE_FLIPPED : LUMA_DISPLAY_LANDSCAPE;
}

// A screen's id from its device path: the same while the monitor stays in its connector, never 0.
[[nodiscard]] inline std::uint64_t screen_id(std::wstring_view path) noexcept {
    std::uint64_t hash = 14695981039346656037ull;
    for (wchar_t c : path) {
        if (c >= L'a' && c <= L'z') {
            c = static_cast<wchar_t>(c - L'a' + L'A');  // Windows gives a path in either case
        }
        hash = (hash ^ static_cast<std::uint64_t>(c)) * 1099511628211ull;
    }
    return hash != 0u ? hash : 1u;
}

struct WindowStyle {
    DWORD style = 0u, extended = 0u;
};

[[nodiscard]] inline WindowStyle window_style(std::uint32_t kind, std::uint32_t flags, bool hidden, bool no_focus) noexcept {
    WindowStyle out;
    if (kind == NEBULA_OUTPUT_SECONDARY) {
        out.style = WS_POPUP;
    } else if ((flags & NEBULA_OUTPUT_BORDERLESS) != 0u) {
        out.style = WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX;  // its taskbar button minimizes and closes it
    } else if ((flags & NEBULA_OUTPUT_RESIZABLE) != 0u) {
        out.style = WS_OVERLAPPEDWINDOW;
    } else {
        out.style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    }
    out.style |= WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    if (hidden) {
        out.extended = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        return out;
    }
    out.extended = WS_EX_APPWINDOW | (no_focus ? WS_EX_NOACTIVATE : 0u);
    if ((flags & NEBULA_OUTPUT_ON_TOP) != 0u) {
        out.extended |= WS_EX_TOPMOST;
    }
    return out;
}

// WM_NCHITTEST of a borderless resizable window: the edge the mouse is in, `edge` pixels wide, or HTCLIENT.
[[nodiscard]] inline LRESULT edge_hit(long x, long y, Size client, long edge) noexcept {
    const bool left = x < edge, right = x >= client.width - edge;
    const bool top = y < edge, bottom = y >= client.height - edge;
    if (top) {
        return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
    }
    if (bottom) {
        return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
    }
    return left ? HTLEFT : right ? HTRIGHT : HTCLIENT;
}

// A pointer's place, 0 to 1 across the picture; inside: within it.
struct Place {
    float x = 0.0f, y = 0.0f;
    bool inside = false;
};

[[nodiscard]] inline Place place_of(float x, float y, Size client) noexcept {
    if (client.width <= 0 || client.height <= 0) {
        return {};
    }
    const float width = static_cast<float>(client.width), height = static_cast<float>(client.height);
    return {std::clamp(x / width, 0.0f, 1.0f), std::clamp(y / height, 0.0f, 1.0f),
            x >= 0.0f && y >= 0.0f && x < width && y < height};
}

[[nodiscard]] inline NebulaOutputEvent pointer_event(std::uint32_t kind, Place at) noexcept {
    NebulaOutputEvent event{};
    event.kind = kind;
    event.x = at.x;
    event.y = at.y;
    event.flags = at.inside ? std::uint32_t{NEBULA_OUTPUT_POINTER_INSIDE} : 0u;
    return event;
}

// The mouse message's button (LUMA_DISPLAY_BUTTON_*; 0: not a button message) and whether it went down.
struct ButtonChange {
    std::uint32_t button = 0u;
    bool down = false;
};

[[nodiscard]] inline ButtonChange button_of(UINT message, WPARAM wp) noexcept {
    const std::uint32_t side = HIWORD(wp) == XBUTTON1 ? LUMA_DISPLAY_BUTTON_BACK : LUMA_DISPLAY_BUTTON_FORWARD;
    switch (message) {
    case WM_LBUTTONDOWN: return {LUMA_DISPLAY_BUTTON_PRIMARY, true};
    case WM_LBUTTONUP: return {LUMA_DISPLAY_BUTTON_PRIMARY, false};
    case WM_RBUTTONDOWN: return {LUMA_DISPLAY_BUTTON_SECONDARY, true};
    case WM_RBUTTONUP: return {LUMA_DISPLAY_BUTTON_SECONDARY, false};
    case WM_MBUTTONDOWN: return {LUMA_DISPLAY_BUTTON_MIDDLE, true};
    case WM_MBUTTONUP: return {LUMA_DISPLAY_BUTTON_MIDDLE, false};
    case WM_XBUTTONDOWN: return {side, true};
    case WM_XBUTTONUP: return {side, false};
    default: return {};
    }
}

// A wheel message's turn in notches, right and up positive.
[[nodiscard]] inline NebulaOutputEvent wheel_event(UINT message, WPARAM wp, Place at) noexcept {
    NebulaOutputEvent event = pointer_event(LUMA_DISPLAY_EVENT_MOUSE_WHEEL, at);
    const float notches = static_cast<float>(static_cast<short>(HIWORD(wp))) / static_cast<float>(WHEEL_DELTA);
    (message == WM_MOUSEHWHEEL ? event.wheel_x : event.wheel_y) = notches;
    return event;
}

// One WM_POINTER report of a finger or a pen, as the event it is. `was_down`: it touched at its last report.
struct PointerReport {
    bool pen = false;
    bool contact = false;
    bool cancelled = false;
    bool in_reach = false;  // a pen over the window
    bool secondary = false, middle = false, eraser = false;
    std::uint32_t id = 0u;
    float pressure = 0.0f;  // 0 to 1
    Place at;
};

// False: nothing to say (a finger that neither touches nor did).
[[nodiscard]] inline bool pointer_report_event(const PointerReport& report, bool was_down, NebulaOutputEvent& out) noexcept {
    std::uint32_t kind = 0u;
    const bool contact = report.contact && !report.cancelled;
    if (contact) {
        kind = was_down ? (report.pen ? LUMA_DISPLAY_EVENT_PEN_MOVE : LUMA_DISPLAY_EVENT_TOUCH_MOVE)
                        : (report.pen ? LUMA_DISPLAY_EVENT_PEN_DOWN : LUMA_DISPLAY_EVENT_TOUCH_DOWN);
    } else if (was_down) {
        kind = report.pen ? LUMA_DISPLAY_EVENT_PEN_UP : LUMA_DISPLAY_EVENT_TOUCH_UP;
    } else if (report.pen) {
        kind = NEBULA_OUTPUT_EVENT_PEN_HOVER;
    } else {
        return false;
    }
    out = pointer_event(kind, report.at);
    out.finger = report.id;
    out.pressure = contact ? std::clamp(report.pressure, 0.0f, 1.0f) : 0.0f;
    if (kind == NEBULA_OUTPUT_EVENT_PEN_HOVER) {
        out.flags = report.in_reach ? std::uint32_t{NEBULA_OUTPUT_POINTER_INSIDE} : 0u;
    }
    if (contact) {
        out.flags |= NEBULA_OUTPUT_POINTER_DOWN;
    }
    if (report.pen) {
        out.buttons = (report.secondary ? LUMA_DISPLAY_BUTTON_SECONDARY : 0u) | (report.middle ? LUMA_DISPLAY_BUTTON_MIDDLE : 0u);
        if (report.eraser) {
            out.flags |= NEBULA_OUTPUT_POINTER_ERASER;
        }
    }
    if (report.cancelled) {
        out.flags |= NEBULA_OUTPUT_POINTER_CANCELLED;
    }
    return true;
}

}  // namespace galaxy::display
