// The Win32 game window's own thread (window_owner.h).
#include "galaxy/render/window_owner.h"
#include "galaxy/windows_power.h"
#include <dwmapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace galaxy::render {

// Shared by start and the window's thread: the window and its thread once made, and whether start stopped waiting.
struct WindowOwner::Opening {
    std::mutex lock;
    std::condition_variable made;
    bool done = false;
    bool abandoned = false;
    HWND window = nullptr;
    DWORD thread = 0;
};

bool mark_window_fullscreen(HWND window, bool fullscreen) noexcept {
    // The window's thread has no COM of its own: entered for this call. RPC_E_CHANGED_MODE: entered already, another way.
    const HRESULT entered = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(entered) && entered != RPC_E_CHANGED_MODE) return false;
    bool done = false;
    ITaskbarList2* shell = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskbarList2,
                                   reinterpret_cast<void**>(&shell))) && shell != nullptr) {
        done = SUCCEEDED(shell->HrInit()) && SUCCEEDED(shell->MarkFullscreenWindow(window, fullscreen ? TRUE : FALSE));
        shell->Release();
    }
    if (SUCCEEDED(entered)) CoUninitialize();
    return done;
}

WindowOwner::~WindowOwner() { stop(); }

HWND WindowOwner::start(WindowOwnerConfig config) {
    if (thread_.joinable()) {
        throw std::logic_error("Win32 window owner already started");
    }
    const auto opening = std::make_shared<Opening>();
    const std::chrono::milliseconds limit = config.open_limit;
    thread_ = std::thread([config = std::move(config), opening]() mutable {
        galaxy::host::name_current_thread(L"Nebula Window");  // also its stack guarantee (ST4)
        HWND window = CreateWindowExW(
            config.extended_style, config.class_name.c_str(), config.title.c_str(),
            config.style, config.x, config.y, config.width, config.height,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (window != nullptr && config.show) {
            if (config.cloak) {
                const BOOL cloak = TRUE;
                (void)DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof(cloak));
            }
            if (config.no_focus) {
                ShowWindow(window, SW_SHOWNOACTIVATE);
                UpdateWindow(window);
            } else {
                ShowWindow(window, SW_SHOWNORMAL);
                UpdateWindow(window);
                SetForegroundWindow(window);
                SetActiveWindow(window);
                SetFocus(window);
            }
        }
        {
            std::lock_guard<std::mutex> guard(opening->lock);
            if (opening->abandoned) {
                // start stopped waiting (WindowNotOpened): nobody owns this window. Destroyed here, on its thread.
                if (window != nullptr) DestroyWindow(window);
                return;
            }
            opening->window = window;
            opening->thread = GetCurrentThreadId();
            opening->done = true;
        }
        opening->made.notify_all();
        if (window == nullptr) return;
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        // DestroyWindow must run on the creating thread, also when stop() ends a modal loop.
        if (IsWindow(window)) DestroyWindow(window);
    });
    std::unique_lock<std::mutex> guard(opening->lock);
    if (!opening->made.wait_for(guard, limit, [&] { return opening->done; })) {
        opening->abandoned = true;
        guard.unlock();
        thread_.detach();  // it ends by itself: its window, if it comes, is destroyed there
        char text[160];
        std::snprintf(text, sizeof(text),
                      "the window did not open in %lld ms: the system's window creation did not return (an overlay or a "
                      "driver may hold it)",
                      static_cast<long long>(limit.count()));
        throw WindowNotOpened(text);
    }
    thread_id_ = opening->thread;
    window_ = opening->window;
    guard.unlock();
    if (window_ == nullptr) stop();
    return opening->window;
}

void WindowOwner::stop() {
    if (!thread_.joinable()) return;
    if (GetCurrentThreadId() == thread_id_) {
        throw std::logic_error("Win32 window owner cannot join itself");
    }
    // Nested native loops also dispatch window messages, so the window gets WM_CLOSE before the outer loop ends.
    if (window_ != nullptr) (void)PostMessageW(window_, WM_CLOSE, 0, 0);
    // WM_QUIT also ends Win32's nested move/size/menu loops; the outer loop then destroys the window on its thread.
    (void)PostThreadMessageW(thread_id_, WM_QUIT, 0, 0);
    thread_.join();
    thread_id_ = 0;
    window_ = nullptr;
}

} // namespace galaxy::render
