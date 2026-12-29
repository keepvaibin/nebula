// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The game's Win32 window, shared by the renderers (host_window_win32.cpp): its window procedure (keys, mouse, the
// pointer, focus, size, placement), the settings overlay's and the HOME Menu's state, keys and drawing, and the state
// the renderer and the window thread share.

#include "galaxy/windows_api.h"

#include "galaxy/render/display_modes.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/window_owner.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace galaxy::render::host_window {

inline constexpr wchar_t kWindowClass[] = L"NebulaRuntimeWndR";
inline constexpr DWORD kWindowStyle = WS_OVERLAPPEDWINDOW;
// An overlay key from the controller (wParam: virtual-key code; lParam 1: a keyboard key, native_settings_post_keyboard_key).
inline constexpr UINT kSettingsKeyMessage = WM_USER + 0x43;
// Render-thread display change (lParam: const WindowPlacement*), sent and completed on the window thread.
inline constexpr UINT kPlaceWindowMessage = WM_USER + 0x44;
// resize_window_client: the client area resized to wParam x lParam, as a drag of the window's edge would.
inline constexpr UINT kResizeClientMessage = WM_USER + 0x45;
// A second start of the game asks the running one to come forward (show_existing_instance): the window restores itself if it is
// minimised and takes the foreground.
inline constexpr UINT kShowInstanceMessage = WM_USER + 0x46;
// The first picture is presented (show_window): the window, shown cloaked from its start, is drawn from now.
inline constexpr UINT kUncloakMessage = WM_USER + 0x47;
// The window came to the front: the shell told again whether it is full screen (posted, not told from inside WM_ACTIVATE).
inline constexpr UINT kShellMarkMessage = WM_USER + 0x48;
struct WindowPlacement {
    DWORD style = 0;
    RECT rect{};
    bool borderless = false;
};

// The game window, which the controller's overlay keys are posted to.
extern std::atomic<std::uintptr_t> settings_window;
// The window the pointer belongs to (from WM_CREATE to WM_DESTROY).
extern std::atomic<std::uintptr_t> pointer_hwnd;
// The desktop's monitors changed: a borderless window's bounds are out of date.
extern std::atomic<bool> display_changed;
// The window moved onto another monitor (its refresh rate may differ): the renderer measures the rate at once instead of at
// its next periodic check. Set by the window's thread; the renderer clears it.
extern std::atomic<bool> monitor_changed;
// Windows said a display's mode changed (WM_DISPLAYCHANGE): the mode the vblanks are timed against is read again
// (vblank_clock_win32.cpp).
void display_mode_changed() noexcept;
// The window is minimised, as the last message said.
[[nodiscard]] bool is_minimized() noexcept;
// Another program is in front (WM_ACTIVATEAPP said this one was deactivated). A dialog of this program's own does not count.
// The host's wake event is set when it changes.
[[nodiscard]] bool is_background() noexcept;

// One game per data folder. `key` names this process's folder: the window made afterwards carries it, and a second start finds
// the first's window by it (another folder's game is not disturbed). show_existing_instance waits up to `wait_ms` for the
// window to exist (the first start may still be opening it), lets that process take the foreground, and asks it to come
// forward (restoring a minimised window). `imports` (--import) are handed to it first, and it imports them as dropped
// files (WM_COPYDATA, kImportCopyData). False: no window carries the key.
void set_instance_key(std::uint64_t key) noexcept;
[[nodiscard]] bool show_existing_instance(std::uint64_t key, unsigned wait_ms,
                                          const std::vector<std::filesystem::path>& imports = {}) noexcept;
// WM_COPYDATA's dwData for show_existing_instance's files: UTF-16 paths, each ended by a 0.
inline constexpr ULONG_PTR kImportCopyData = 0x4E42494Du;  // "NBIM"

// The window's outer rect for a windowed client size on a monitor.
[[nodiscard]] RECT windowed_rect_on_monitor(const MonitorInfo& monitor, unsigned width, unsigned height);

// The window placed as the display settings say, the same for every renderer (P-110): run on the render thread at
// each frame's start. It places the window when the mode, the monitor or, windowed, the size chosen differ from the
// last placed, or when the desktop's displays changed. A windowed size and monitor the window already has (the player
// dragged it there: native_settings_window_resized, P-111) are taken as placed. True when it placed the window: the
// renderer follows the new client size.
bool reconcile_display_state(HWND window);

// The settings the D3D12 renderer reads (temporal upscaling and interpolation).
LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

}  // namespace galaxy::render::host_window
