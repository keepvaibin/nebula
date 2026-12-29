#pragma once

// The owner of the game window: a thread that creates it, runs its message loop and destroys it (Win32), or the
// window the SDL host lends the renderer.

#if !defined(_WIN32)
namespace galaxy::render {
// The game window's owner on SDL platforms: the host creates the window on its main thread (platform/sdl) and lends
// it to the renderer.
class WindowOwner {
public:
    void* window = nullptr;  // SDL_Window*
};
}  // namespace galaxy::render
#else

#include "galaxy/windows_api.h"
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

namespace galaxy::render {

struct WindowOwnerConfig {
    std::wstring class_name;
    std::wstring title;
    DWORD style{};
    DWORD extended_style{};
    int x{};
    int y{};
    int width{};
    int height{};
    bool show{};
    // Shown cloaked (DWMWA_CLOAK): the window has its place, the foreground and the focus, and DWM draws none of it until
    // it is uncloaked (kUncloakMessage).
    bool cloak{};
    // A test's visible run (--no-focus 1): the window is shown without activating it and none of the foreground, active or focus
    // calls is made. The caller adds WS_EX_NOACTIVATE to extended_style.
    bool no_focus{};
    // ST2: how long start waits for the window. A CreateWindowExW that has not returned by then (an overlay's hook or
    // a driver holding the creation) is no window: start throws WindowNotOpened, and the thread, left to itself,
    // destroys the window if it ever comes.
    std::chrono::milliseconds open_limit{10000};
};

// The window did not open within WindowOwnerConfig::open_limit. Its text begins "the window did not open", which the
// crash report reads as NEB-S07.
class WindowNotOpened : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// ITaskbarList2::MarkFullscreenWindow: the shell told whether `window` is a full screen window (window_fullscreen.h).
// Run on the window's thread. False when the shell has no taskbar list or refused.
bool mark_window_fullscreen(HWND window, bool fullscreen) noexcept;

// Creates the window on its own thread and runs its message loop there (native modal loops included), independent of
// the game and render threads; stop destroys it on that thread.
class WindowOwner {
public:
    WindowOwner() = default;
    ~WindowOwner();
    WindowOwner(const WindowOwner&) = delete;
    WindowOwner& operator=(const WindowOwner&) = delete;
    [[nodiscard]] HWND start(WindowOwnerConfig config);
    void stop();
    struct Opening;  // what start and the window's thread share while the window opens (window_owner.cpp)
private:
    std::thread thread_;
    DWORD thread_id_{};
    HWND window_{};
};

} // namespace galaxy::render

#endif
