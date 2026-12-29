// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// How the Win32 game window is placed over a monitor, and when the shell is told it is full screen (GitHub #132).
// Pure decisions, under window_owner_tests.cpp; host_window_win32.cpp makes the calls.
//
// Windows' taskbar goes under a window that fills its monitor when the shell looks at the front window: as it is
// activated or moved. Nebula's window is shown and activated while it is cloaked, before its first picture, and the
// shell does not count a cloaked window, nor does Windows 10 look again when the cloak goes: the taskbar stayed over
// the game until Alt+Tab. So the window says it itself (ITaskbarList2::MarkFullscreenWindow) once it can be seen, after
// every switch between windowed and borderless, and when it comes to the front again. The mark acts only while the
// window is the active one, so the taskbar is back over it behind another program, and the window is never topmost.

#include "galaxy/windows_api.h"

namespace galaxy::render::host_window {

struct PlacedWindow {
    DWORD style;        // the window's style, without WS_VISIBLE
    HWND insert_after;  // SetWindowPos's order; ignored with SWP_NOZORDER
    UINT flags;         // SetWindowPos's flags
};

// SetWindowPos for a placement: borderless on top of the other windows that are not topmost (never HWND_TOPMOST: it
// would stay over the programs in front of it), windowed with its place in the order kept. Neither takes the focus.
[[nodiscard]] constexpr PlacedWindow placed_window(bool borderless) noexcept {
    return borderless ? PlacedWindow{WS_POPUP, HWND_TOP, SWP_FRAMECHANGED | SWP_NOACTIVATE}
                      : PlacedWindow{WS_OVERLAPPEDWINDOW, nullptr, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER};
}

enum class ShellMark { kKeep, kFullscreen, kNotFullscreen };

// What to tell the shell now. `marked`: the window was last told full screen. A window nobody can see (a hidden start,
// or still cloaked) is not told anything; it is told as its cloak goes.
[[nodiscard]] constexpr ShellMark shell_mark(bool borderless, bool hidden_start, bool cloaked, bool marked) noexcept {
    if (hidden_start || cloaked) return ShellMark::kKeep;
    if (borderless) return ShellMark::kFullscreen;
    return marked ? ShellMark::kNotFullscreen : ShellMark::kKeep;
}

}  // namespace galaxy::render::host_window
