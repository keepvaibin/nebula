// WindowOwner: the window is created and destroyed on its own thread, also when stop() ends a modal loop; a window made with
// no_focus (--no-focus 1, a test's visible run) is shown without being activated.
#include "galaxy/render/window_fullscreen.h"
#include "galaxy/render/window_owner.h"
#include "galaxy/test_wait.h"
#include "galaxy/windows_power.h"
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
// The owner thread's events are waited for themselves; the deadline only reports that one never came (N-1073).
constexpr DWORD kEventWaitMs = 60000u;
constexpr UINT kBlock = WM_APP + 1;
constexpr UINT kNested = WM_APP + 2;
HANDLE entered{};
HANDLE release_owner{};
std::atomic<DWORD> created_on{};
std::atomic<DWORD> destroyed_on{};
std::atomic<unsigned> destroyed_count{};
std::atomic<unsigned> activations{};  // WM_ACTIVATE to active, WM_ACTIVATEAPP to active, WM_SETFOCUS: any of them is a window that asked for the focus
std::atomic<ULONG> guarantee_on_owner{};  // the window thread's stack guarantee, read in its WM_CREATE
// ST2: a creation that holds the window thread (an overlay's hook) until released.
HANDLE slow_entered{};
HANDLE slow_release{};
std::atomic<HWND> slow_destroyed{};
std::atomic<DWORD> slow_destroyed_on{};
std::atomic<DWORD> slow_created_on{};

LRESULT CALLBACK slow_proc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_NCCREATE) {
        slow_created_on.store(GetCurrentThreadId());
        SetEvent(slow_entered);
        (void)WaitForSingleObject(slow_release, kEventWaitMs);
    }
    if (message == WM_DESTROY) {
        slow_destroyed_on.store(GetCurrentThreadId());
        slow_destroyed.store(window);
    }
    return DefWindowProcW(window, message, wp, lp);
}

LRESULT CALLBACK test_proc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_CREATE) {
        created_on.store(GetCurrentThreadId());
        ULONG current = 0;
        guarantee_on_owner.store(SetThreadStackGuarantee(&current) != FALSE ? current : 0u);
    }
    if (message == kBlock) {
        SetEvent(entered);
        (void)WaitForSingleObject(release_owner, kEventWaitMs);
        return 0;
    }
    if (message == kNested) {
        SetEvent(entered);
        MSG next{};
        while (GetMessageW(&next, nullptr, 0, 0) > 0) {
            TranslateMessage(&next);
            DispatchMessageW(&next);
        }
        // A native modal loop propagates WM_QUIT to its enclosing owner loop.
        PostQuitMessage(static_cast<int>(next.wParam));
        return 0;
    }
    if ((message == WM_ACTIVATE && LOWORD(wp) != WA_INACTIVE) || (message == WM_ACTIVATEAPP && wp != FALSE) ||
        message == WM_SETFOCUS) {
        activations.fetch_add(1);
    }
    if (message == WM_DESTROY) {
        destroyed_on.store(GetCurrentThreadId());
        destroyed_count.fetch_add(1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wp, lp);
}

bool expect(bool condition, const char* description) {
    if (!condition) std::cerr << "FAIL: " << description << '\n';
    return condition;
}
}

int main() {
    entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    release_owner = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!entered || !release_owner) return 1;
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = test_proc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"GalaxyWindowOwnerRegression";
    if (!RegisterClassW(&window_class)) return 1;
    galaxy::render::WindowOwnerConfig config{
        window_class.lpszClassName, L"Hidden ownership test", WS_OVERLAPPEDWINDOW,
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, 0, 0, 160, 120, false};
    bool okay = true;
    const DWORD consumer_thread = GetCurrentThreadId();
    {
        galaxy::render::WindowOwner owner;
        HWND window = owner.start(config);
        okay &= expect(window != nullptr, "hidden window created");
        okay &= expect(created_on.load() != consumer_thread,
                       "HWND belongs to an independent thread");
        // ST4: the window's thread keeps its stack guarantee back for its own stack overflow's report.
        okay &= expect(guarantee_on_owner.load() >= galaxy::host::kThreadStackGuarantee,
                       "the window thread keeps 64 KiB of its stack back");
        bool duplicate_rejected = false;
        try { (void)owner.start(config); }
        catch (const std::logic_error&) { duplicate_rejected = true; }
        okay &= expect(duplicate_rejected, "duplicate start rejected");

        okay &= expect(PostMessageW(window, kBlock, 0, 0) != FALSE,
                       "blocking UI work submitted");
        okay &= expect(WaitForSingleObject(entered, kEventWaitMs) == WAIT_OBJECT_0,
                       "owner entered blocked handler");
        // This thread does work while the owner's handler is blocked: a count of steps, not a time.
        volatile unsigned consumer_steps = 0;
        while (consumer_steps < 1'000'000u) ++consumer_steps;
        okay &= expect(consumer_steps > 100 && destroyed_count.load() == 0,
                       "consumer progresses while UI owner is blocked");
        SetEvent(release_owner);
        owner.stop();
        okay &= expect(!IsWindow(window) && destroyed_count.load() == 1 &&
                           destroyed_on.load() == created_on.load(),
                       "stop destroys HWND on its creating thread");
        owner.stop();

        ResetEvent(entered);
        window = owner.start(config);
        okay &= expect(window != nullptr, "owner can restart after stop");
        okay &= expect(PostMessageW(window, kNested, 0, 0) != FALSE &&
                           WaitForSingleObject(entered, kEventWaitMs) == WAIT_OBJECT_0,
                       "owner entered nested message loop");
        owner.stop();
        okay &= expect(!IsWindow(window) && destroyed_count.load() == 2 &&
                           destroyed_on.load() == created_on.load(),
                       "stop escapes nested loop and destroys on owner");

        config.class_name = L"GalaxyWindowOwnerMissingClass";
        okay &= expect(owner.start(config) == nullptr,
                       "creation failure returns without retaining a thread");
        config.class_name = window_class.lpszClassName;
        window = owner.start(config);
        okay &= expect(window != nullptr, "restart after creation failure");
    }
    okay &= expect(destroyed_count.load() == 3,
                   "destructor joins and destroys remaining HWND");
    // A visible window made with no_focus: shown, never the foreground window, with the no-activate style, and no message of
    // an activation or of the focus ever reaches it (the three calls and SW_SHOWNORMAL are not made).
    {
        galaxy::render::WindowOwnerConfig visible{
            window_class.lpszClassName, L"No focus test", WS_OVERLAPPEDWINDOW, WS_EX_APPWINDOW | WS_EX_NOACTIVATE, 0, 0, 160, 120,
            true, false, true};
        activations.store(0);
        galaxy::render::WindowOwner owner;
        HWND window = owner.start(visible);
        okay &= expect(window != nullptr, "the no-focus window is created");
        if (window != nullptr) {
            // A round trip through the owner's queue: what the owner did before it is all delivered.
            (void)SendMessageW(window, WM_NULL, 0, 0);
            okay &= expect(galaxy::test_wait([&] { return IsWindowVisible(window) != FALSE; }), "the no-focus window is visible");
            okay &= expect(GetForegroundWindow() != window, "the no-focus window is not the foreground window");
            okay &= expect((GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0, "it has the no-activate style");
            okay &= expect(activations.load() == 0, "it received no activation and no focus message");
        }
        owner.stop();
    }
    // ST2: a creation that does not return within the limit is no window: start throws WindowNotOpened (its text read
    // as NEB-S07) instead of waiting for ever; the thread, left to itself, destroys the late window on its own thread.
    {
        slow_entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        slow_release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        WNDCLASSW slow_class{};
        slow_class.lpfnWndProc = slow_proc;
        slow_class.hInstance = GetModuleHandleW(nullptr);
        slow_class.lpszClassName = L"GalaxyWindowOwnerSlowCreate";
        okay &= expect(slow_entered != nullptr && slow_release != nullptr && RegisterClassW(&slow_class) != 0,
                       "the slow window's class");
        galaxy::render::WindowOwnerConfig slow{
            slow_class.lpszClassName, L"Slow window test", WS_OVERLAPPEDWINDOW, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, 0, 0, 160, 120,
            false};
        slow.open_limit = std::chrono::milliseconds(200);
        bool refused = false;
        std::string why;
        {
            galaxy::render::WindowOwner owner;
            try {
                (void)owner.start(slow);
            } catch (const galaxy::render::WindowNotOpened& error) {
                refused = true;
                why = error.what();
            }
            okay &= expect(refused && why.starts_with("the window did not open in 200 ms"),
                           "a creation held past the limit is WindowNotOpened, named");
            okay &= expect(WaitForSingleObject(slow_entered, 0) == WAIT_OBJECT_0, "the creation was under way when start gave up");
            // The owner is let go with the creation still held: its destructor does not wait for the thread.
        }
        SetEvent(slow_release);
        // WM_DESTROY comes while the window still exists (IsWindow stays true until DestroyWindow returns): waited for
        // until it is gone, not only told it is going.
        okay &= expect(galaxy::test_wait([] {
                           const HWND destroyed = slow_destroyed.load();
                           return destroyed != nullptr && !IsWindow(destroyed);
                       }),
                       "the late window is destroyed by its thread once it comes");
        okay &= expect(slow_destroyed_on.load() == slow_created_on.load(), "on the thread that made it");
        // The same owner class opens a window in time after one that did not.
        ResetEvent(slow_entered);
        galaxy::render::WindowOwner again;
        slow.open_limit = std::chrono::milliseconds(10000);
        const HWND window = again.start(slow);
        okay &= expect(window != nullptr, "a creation that returns in time is a window");
        again.stop();
        UnregisterClassW(slow_class.lpszClassName, slow_class.hInstance);
        CloseHandle(slow_entered);
        CloseHandle(slow_release);
    }
    // GitHub #132: a borderless window over its monitor, and what the shell is told, decided without a window.
    {
        using namespace galaxy::render::host_window;
        const PlacedWindow full = placed_window(true);
        okay &= expect(full.style == WS_POPUP, "borderless is a popup window");
        okay &= expect(full.insert_after == HWND_TOP && (full.flags & SWP_NOZORDER) == 0u, "it goes on top, never topmost");
        okay &= expect((full.flags & SWP_NOACTIVATE) != 0u && (full.flags & SWP_FRAMECHANGED) != 0u,
                       "placing it takes no focus and the new frame counts");
        const PlacedWindow framed = placed_window(false);
        okay &= expect(framed.style == WS_OVERLAPPEDWINDOW && (framed.flags & SWP_NOZORDER) != 0u &&
                           (framed.flags & SWP_NOACTIVATE) != 0u,
                       "windowed keeps its place in the order and takes no focus");
        okay &= expect(shell_mark(true, false, true, false) == ShellMark::kKeep, "a cloaked window is not told of");
        okay &= expect(shell_mark(true, false, false, false) == ShellMark::kFullscreen,
                       "borderless is full screen as its cloak goes, at the start");
        okay &= expect(shell_mark(true, false, false, true) == ShellMark::kFullscreen, "and again when it comes to the front");
        okay &= expect(shell_mark(false, false, false, true) == ShellMark::kNotFullscreen, "windowed again, the mark is taken back");
        okay &= expect(shell_mark(false, false, false, false) == ShellMark::kKeep, "a window never full screen is not told of");
        okay &= expect(shell_mark(true, true, false, false) == ShellMark::kKeep, "a hidden start is never told of");
    }
    // The real calls, on a window that is never shown: it covers nothing and takes no focus.
    {
        using namespace galaxy::render::host_window;
        galaxy::render::WindowOwner owner;
        const HWND window = owner.start(config);
        okay &= expect(window != nullptr, "a hidden window for the shell calls");
        if (window != nullptr) {
            (void)SendMessageW(window, WM_NULL, 0, 0);
            const PlacedWindow full = placed_window(true);
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            okay &= expect(GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info) != FALSE, "a monitor");
            const RECT& r = info.rcMonitor;
            (void)SetWindowLongPtrW(window, GWL_STYLE, static_cast<LONG_PTR>(full.style));
            okay &= expect(SetWindowPos(window, full.insert_after, r.left, r.top, r.right - r.left, r.bottom - r.top, full.flags) != FALSE,
                           "placed over the monitor");
            RECT outer{};
            okay &= expect(GetWindowRect(window, &outer) != FALSE && EqualRect(&outer, &r), "it covers the whole monitor");
            okay &= expect((GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0, "not topmost");
            okay &= expect(!IsWindowVisible(window) && GetForegroundWindow() != window, "never shown, never in front");
            // Where a taskbar runs (a desktop session), the shell takes the mark and gives it back.
            if (FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr) {
                okay &= expect(galaxy::render::mark_window_fullscreen(window, true), "the shell took the full screen mark");
                okay &= expect(galaxy::render::mark_window_fullscreen(window, false), "the shell took the mark back");
            } else {
                std::cout << "no taskbar here: the shell calls are not tried\n";
            }
        }
        owner.stop();
    }
    UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
    CloseHandle(entered);
    CloseHandle(release_owner);
    if (okay) std::cout << "Window owner lifecycle and consumer progress PASS\n";
    return okay ? 0 : 1;
}
