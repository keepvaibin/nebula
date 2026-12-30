// svc.display's windows on Windows, for all three renderers (display_outputs.h says the rules). The windows belong to
// the thread of the game's own window (window_owner.h): the Manager's calls, from the game and render threads, are put
// in a queue and that window is told to run them (kDisplayMessage). A display's window takes its own mouse, touch and
// pen; keys go on to the game's window, so the game is played on with a display in front.
#include "galaxy/render/display_outputs.h"
#include "galaxy/render/display_windows_win32.h"
#include "galaxy/render/display_modes.h"
#include "galaxy/render/host_window_win32.h"

#include "galaxy/input/window_keys.h"
#include "galaxy/launch_args.h"
#include "galaxy/windows_later.h"

#include <windowsx.h>

#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace galaxy::display {
namespace {

using render::host_window::pointer_hwnd;
using render::host_window::settings_window;

constexpr wchar_t kDisplayClass[] = L"NebulaDisplayWnd";

[[nodiscard]] HWND game_window() noexcept {
    return reinterpret_cast<HWND>(pointer_hwnd.load(std::memory_order_acquire));
}

// ---- The screens ----

[[nodiscard]] bool screen_has_touch(HMONITOR monitor) noexcept {
    using Fn = BOOL(WINAPI*)(UINT32*, POINTER_DEVICE_INFO*);
    static const Fn devices = win::system_function<Fn>(L"user32.dll", "GetPointerDevices");
    UINT32 count = 0u;
    if (devices == nullptr || !devices(&count, nullptr) || count == 0u) {
        return false;
    }
    std::vector<POINTER_DEVICE_INFO> all(count);
    if (!devices(&count, all.data())) {
        return false;
    }
    all.resize(std::min<std::size_t>(count, all.size()));
    return std::any_of(all.begin(), all.end(), [monitor](const POINTER_DEVICE_INFO& device) {
        return device.pointerDeviceType == POINTER_DEVICE_TYPE_TOUCH && device.monitor == monitor;
    });
}

struct Screen {
    NebulaOutputScreen of{};
    HMONITOR monitor = nullptr;
    RECT bounds{}, work{};
    UINT dpi = 96u;
};

[[nodiscard]] UINT screen_dpi(HMONITOR monitor) noexcept {
    using Fn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const Fn call = win::system_function<Fn>(L"shcore.dll", "GetDpiForMonitor");
    UINT x = 0u, y = 0u;
    if (call == nullptr || FAILED(call(monitor, 0, &x, &y)) || x == 0u) {
        x = win::dpi_for_system();
    }
    return x;
}

// The game's own first.
[[nodiscard]] std::vector<Screen> list_screens() {
    const HWND main = game_window();
    const HMONITOR own = main != nullptr ? MonitorFromWindow(main, MONITOR_DEFAULTTOPRIMARY)
                                         : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    std::vector<Screen> out;
    for (const render::MonitorInfo& monitor : render::enumerate_monitors()) {
        Screen screen;
        screen.bounds = monitor.bounds;
        screen.work = monitor.work_area;
        screen.monitor = MonitorFromRect(&monitor.bounds, MONITOR_DEFAULTTONEAREST);
        screen.dpi = screen_dpi(screen.monitor);
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        unsigned turns = 0u;
        if (EnumDisplaySettingsExW(monitor.device.c_str(), ENUM_CURRENT_SETTINGS, &mode, 0u)) {
            turns = mode.dmDisplayOrientation;
        }
        DISPLAY_DEVICEW device{};
        device.cb = sizeof(device);
        const bool named = EnumDisplayDevicesW(monitor.device.c_str(), 0u, &device, EDD_GET_DEVICE_INTERFACE_NAME) != FALSE &&
                           device.DeviceID[0] != L'\0';
        NebulaOutputScreen& of = screen.of;
        of.id = screen_id(named ? std::wstring_view(device.DeviceID) : std::wstring_view(monitor.device));
        of.width = static_cast<std::uint32_t>(monitor.bounds.right - monitor.bounds.left);
        of.height = static_cast<std::uint32_t>(monitor.bounds.bottom - monitor.bounds.top);
        of.hz = static_cast<float>(monitor.current.refresh_hz);
        of.dpi_scale = static_cast<float>(screen.dpi) / 96.0f;
        of.orientation = orientation_of(static_cast<long>(of.width), static_cast<long>(of.height), turns);
        of.primary = screen.monitor == own ? 1u : 0u;
        of.touch = screen_has_touch(screen.monitor) ? 1u : 0u;
        const std::string name = !monitor.name.empty() ? monitor.name : render::narrow_utf8(monitor.device);
        name.copy(of.name, sizeof(of.name) - 1u);
        out.push_back(screen);
    }
    std::stable_partition(out.begin(), out.end(), [](const Screen& s) { return s.of.primary != 0u; });
    return out;
}

// ---- The windows ----

struct Command {
    enum class Kind { Open, Change, Destroy } kind = Kind::Open;
    std::uint32_t output = 0u;
    std::uint64_t serial = 0u;
    NebulaOutputDesc desc{};
    NebulaOutputScreen screen{};
};

// One output's window: the window thread's alone.
struct Window {
    HWND window = nullptr;
    std::uint64_t serial = 0u;
    NebulaOutputDesc desc{};
    std::uint64_t screen = 0u;  // a second screen's: the one it fills
    bool ready = false;         // the Manager has its surface
    bool away = false;          // its screen is unplugged
    bool minimized = false;
    std::uint32_t buttons = 0u;
    bool tracking = false;
    std::vector<NebulaOutputEvent> pointers;  // the fingers and the pen touching
};

std::mutex s_queue_lock;
std::deque<Command> s_queue;
std::array<Window, NEBULA_OUTPUTS_MOST> s_windows;
std::atomic<bool> s_watching{false};

LRESULT CALLBACK display_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);

[[nodiscard]] bool register_display_class() noexcept {
    static const bool registered = [] {
        WNDCLASSEXW c{};
        c.cbSize = sizeof(c);
        c.lpfnWndProc = display_proc;
        c.hInstance = GetModuleHandleW(nullptr);
        c.hCursor = LoadCursorA(nullptr, IDC_ARROW);
        c.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        // The game's own icon.
        c.hIcon = static_cast<HICON>(LoadImageW(c.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                                GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
        c.hIconSm = static_cast<HICON>(LoadImageW(c.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                                  GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
        c.lpszClassName = kDisplayClass;
        return RegisterClassExW(&c) != 0u;
    }();
    return registered;
}

[[nodiscard]] bool hidden_run() noexcept { return launch_args().started_hidden; }

[[nodiscard]] Size client_of(HWND window) noexcept {
    RECT client{};
    if (!GetClientRect(window, &client)) {
        return {};
    }
    return {client.right - client.left, client.bottom - client.top};
}

// The window's outer rectangle for a picture of `wanted` pixels, fitted into the screen's work area and centred on
// `around` (the work area's middle at first).
[[nodiscard]] RECT outer_rect(const Screen& screen, Size wanted, WindowStyle style, const POINT* around) noexcept {
    RECT frame{0, 0, 0, 0};
    (void)win::adjust_window_rect_for_dpi(&frame, style.style, FALSE, style.extended, screen.dpi);
    const Size frame_size{frame.right - frame.left, frame.bottom - frame.top};
    const Size room{screen.work.right - screen.work.left, screen.work.bottom - screen.work.top};
    // A hidden window is nobody's to reach: it has the size a test asks for.
    const Size client = hidden_run() ? fit_picture(wanted, {static_cast<long>(LUMA_DISPLAY_SIDE_MOST),
                                                            static_cast<long>(LUMA_DISPLAY_SIDE_MOST)})
                                     : fit_picture(wanted, {room.width - frame_size.width, room.height - frame_size.height});
    const long width = client.width + frame_size.width, height = client.height + frame_size.height;
    const long middle_x = around != nullptr ? around->x : screen.work.left + room.width / 2;
    const long middle_y = around != nullptr ? around->y : screen.work.top + room.height / 2;
    const long left = std::max<long>(screen.work.left, std::min<long>(middle_x - width / 2, screen.work.right - width));
    const long top = std::max<long>(screen.work.top, std::min<long>(middle_y - height / 2, screen.work.bottom - height));
    return {left, top, left + width, top + height};
}

[[nodiscard]] const Screen* screen_with(const std::vector<Screen>& screens, std::uint64_t id) noexcept {
    const auto found = std::find_if(screens.begin(), screens.end(), [id](const Screen& s) { return s.of.id == id; });
    return found != screens.end() ? &*found : nullptr;
}

[[nodiscard]] const Screen* screen_under(const std::vector<Screen>& screens, HWND window) noexcept {
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    const auto found = std::find_if(screens.begin(), screens.end(), [monitor](const Screen& s) { return s.monitor == monitor; });
    return found != screens.end() ? &*found : screens.empty() ? nullptr : &screens.front();
}

void show(const Window& w) noexcept {
    if (hidden_run()) {
        return;
    }
    // Without taking the focus: the player goes on playing until they click it.
    ShowWindow(w.window, SW_SHOWNOACTIVATE);
    if (w.desc.kind == NEBULA_OUTPUT_SECONDARY) {
        (void)render::mark_window_fullscreen(w.window, true);
    }
}

void surface_of(std::uint32_t output, Window& w, const Screen& screen) {
    const Size client = client_of(w.window);
    w.ready = true;
    outputs().surface_ready(output, w.serial,
                            {w.window, static_cast<std::uint32_t>(client.width), static_cast<std::uint32_t>(client.height)},
                            screen.of);
}

void destroy_window(std::uint32_t output) noexcept {
    Window& w = s_windows[output];
    if (w.window != nullptr) {
        g_display_windows[output].store(nullptr, std::memory_order_relaxed);
        g_display_window_count.fetch_sub(1u, std::memory_order_release);
        const HWND window = std::exchange(w.window, nullptr);
        const HWND main = game_window();
        // A display in front hands the game back its focus.
        if (main != nullptr && GetForegroundWindow() == window && !hidden_run()) {
            (void)SetForegroundWindow(main);
        }
        DestroyWindow(window);
    }
    w = Window{};
}

void open_window(const Command& command) {
    destroy_window(command.output);  // a place used again before its old window's end came
    const std::vector<Screen> screens = list_screens();
    const Screen* screen = screen_with(screens, command.screen.id);
    if (screen == nullptr || !register_display_class()) {
        outputs().failed(command.output, command.serial);
        return;
    }
    Window& w = s_windows[command.output];
    w.serial = command.serial;
    w.desc = command.desc;
    w.screen = screen->of.id;
    const bool second = command.desc.kind == NEBULA_OUTPUT_SECONDARY;
    const WindowStyle style = window_style(command.desc.kind, command.desc.flags, hidden_run(), launch_args().no_focus);
    const RECT rect = second ? screen->bounds
                             : outer_rect(*screen, {static_cast<long>(command.desc.width), static_cast<long>(command.desc.height)},
                                          style, nullptr);
    const std::wstring title = render::widen_utf8(command.desc.title);
    w.window = CreateWindowExW(style.extended, kDisplayClass, title.c_str(), style.style, rect.left, rect.top,
                               rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (w.window == nullptr) {
        std::fprintf(stderr, "[display] output %u: no window (%lu)\n", command.output, GetLastError());
        w = Window{};
        outputs().failed(command.output, command.serial);
        return;
    }
    g_display_windows[command.output].store(w.window, std::memory_order_relaxed);
    g_display_window_count.fetch_add(1u, std::memory_order_release);
    // Made on a screen of another scale, Windows may have sized it for the first one's: set again.
    (void)SetWindowPos(w.window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                       SWP_NOZORDER | SWP_NOACTIVATE);
    show(w);
    surface_of(command.output, w, *screen);
}

void change_window(const Command& command) {
    Window& w = s_windows[command.output];
    if (w.window == nullptr || w.serial != command.serial || w.desc.kind != NEBULA_OUTPUT_WINDOW) {
        return;
    }
    const std::vector<Screen> screens = list_screens();
    const Screen* screen = screen_under(screens, w.window);
    if (screen == nullptr) {
        return;
    }
    const bool restyled = command.desc.flags != w.desc.flags;
    const bool resized = command.desc.width != 0u && command.desc.height != 0u &&
                         (command.desc.width != w.desc.width || command.desc.height != w.desc.height);
    const Size now = client_of(w.window);
    w.desc = command.desc;
    const std::wstring title = render::widen_utf8(command.desc.title);
    (void)SetWindowTextW(w.window, title.c_str());
    if (!restyled && !resized) {
        return;
    }
    const WindowStyle style = window_style(w.desc.kind, w.desc.flags, hidden_run(), launch_args().no_focus);
    if (IsZoomed(w.window) || IsIconic(w.window)) {
        ShowWindow(w.window, SW_SHOWNOACTIVATE);
    }
    const LONG_PTR visible = GetWindowLongPtrW(w.window, GWL_STYLE) & WS_VISIBLE;
    (void)SetWindowLongPtrW(w.window, GWL_STYLE, static_cast<LONG_PTR>(style.style) | visible);
    RECT old{};
    (void)GetWindowRect(w.window, &old);
    const POINT middle{(old.left + old.right) / 2, (old.top + old.bottom) / 2};
    const Size wanted = resized ? Size{static_cast<long>(w.desc.width), static_cast<long>(w.desc.height)} : now;
    const RECT rect = outer_rect(*screen, wanted, style, &middle);
    const HWND order = (w.desc.flags & NEBULA_OUTPUT_ON_TOP) != 0u && !hidden_run() ? HWND_TOPMOST : HWND_NOTOPMOST;
    (void)SetWindowPos(w.window, order, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                       SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

// ---- A display window's messages ----

[[nodiscard]] std::uint32_t output_of_window(HWND window) noexcept {
    for (std::uint32_t i = 0; i < NEBULA_OUTPUTS_MOST; ++i) {
        if (s_windows[i].window == window) {
            return i;
        }
    }
    return NEBULA_OUTPUTS_MOST;
}

void say(std::uint32_t output, Window& w, const NebulaOutputEvent& event) { outputs().pointer(output, w.serial, event); }

[[nodiscard]] Place mouse_place(HWND window, LPARAM lp) noexcept {
    return place_of(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)), client_of(window));
}

// Every finger, pen and button down is let go, as taken away.
void let_go(std::uint32_t output, Window& w) {
    for (NebulaOutputEvent event : std::exchange(w.pointers, {})) {
        event.kind = event.kind == LUMA_DISPLAY_EVENT_PEN_DOWN || event.kind == LUMA_DISPLAY_EVENT_PEN_MOVE
                         ? LUMA_DISPLAY_EVENT_PEN_UP
                         : LUMA_DISPLAY_EVENT_TOUCH_UP;
        event.flags = NEBULA_OUTPUT_POINTER_CANCELLED;
        event.pressure = 0.0f;
        say(output, w, event);
    }
    for (std::uint32_t button = 1u; button <= LUMA_DISPLAY_BUTTON_FORWARD; button <<= 1u) {
        if ((w.buttons & button) != 0u) {
            w.buttons &= ~button;
            NebulaOutputEvent up{};
            up.kind = LUMA_DISPLAY_EVENT_MOUSE_UP;
            up.value = button;
            up.flags = NEBULA_OUTPUT_POINTER_CANCELLED;
            say(output, w, up);
        }
    }
}

// A finger's or a pen's WM_POINTER message. False: not one of those (Windows makes its mouse messages as ever).
[[nodiscard]] bool pointer_message(std::uint32_t output, Window& w, UINT message, WPARAM wp) {
    const UINT32 id = GET_POINTERID_WPARAM(wp);
    POINTER_INPUT_TYPE type = PT_POINTER;
    if (!win::pointer_type(id, &type) || (type != PT_TOUCH && type != PT_PEN)) {
        return false;
    }
    const auto held = std::find_if(w.pointers.begin(), w.pointers.end(),
                                   [id](const NebulaOutputEvent& e) { return e.finger == id; });
    const bool was_down = held != w.pointers.end();
    PointerReport report;
    report.pen = type == PT_PEN;
    report.id = id;
    POINTER_INFO info{};
    if (report.pen) {
        POINTER_PEN_INFO pen{};
        if (!win::pointer_pen_info(id, &pen)) {
            return true;
        }
        info = pen.pointerInfo;
        report.secondary = (pen.penFlags & PEN_FLAG_BARREL) != 0u || (info.pointerFlags & POINTER_FLAG_SECONDBUTTON) != 0u;
        report.middle = (info.pointerFlags & POINTER_FLAG_THIRDBUTTON) != 0u;
        report.eraser = (pen.penFlags & (PEN_FLAG_ERASER | PEN_FLAG_INVERTED)) != 0u;
        report.pressure = (pen.penMask & PEN_MASK_PRESSURE) != 0u ? static_cast<float>(pen.pressure) / 1024.0f : 1.0f;
    } else {
        using Fn = BOOL(WINAPI*)(UINT32, POINTER_TOUCH_INFO*);
        static const Fn read = win::system_function<Fn>(L"user32.dll", "GetPointerTouchInfo");
        POINTER_TOUCH_INFO touch{};
        if (read == nullptr || !read(id, &touch)) {
            return true;
        }
        info = touch.pointerInfo;
        report.pressure = (touch.touchMask & TOUCH_MASK_PRESSURE) != 0u ? static_cast<float>(touch.pressure) / 1024.0f : 1.0f;
    }
    POINT at = info.ptPixelLocation;
    (void)ScreenToClient(w.window, &at);
    report.at = place_of(static_cast<float>(at.x), static_cast<float>(at.y), client_of(w.window));
    report.contact = message != WM_POINTERLEAVE && message != WM_POINTERCAPTURECHANGED &&
                     (info.pointerFlags & POINTER_FLAG_INCONTACT) != 0u;
    report.cancelled = message == WM_POINTERCAPTURECHANGED || (info.pointerFlags & POINTER_FLAG_CANCELED) != 0u;
    report.in_reach = message != WM_POINTERLEAVE && report.at.inside;
    NebulaOutputEvent event{};
    if (!pointer_report_event(report, was_down, event)) {
        return true;
    }
    if (report.contact && !report.cancelled) {
        if (was_down) {
            *held = event;
        } else {
            w.pointers.push_back(event);
        }
    } else if (was_down) {
        w.pointers.erase(held);
    }
    say(output, w, event);
    return true;
}

LRESULT CALLBACK display_proc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    const std::uint32_t output = output_of_window(window);
    if (message == WM_GETMINMAXINFO) {
        const LRESULT held = DefWindowProcW(window, message, wp, lp);
        auto* const sizes = reinterpret_cast<MINMAXINFO*>(lp);
        if (hidden_run()) {
            sizes->ptMaxTrackSize = {32767, 32767};
        }
        sizes->ptMinTrackSize = {static_cast<LONG>(LUMA_DISPLAY_SIDE_LEAST), static_cast<LONG>(LUMA_DISPLAY_SIDE_LEAST)};
        return held;
    }
    if (output == NEBULA_OUTPUTS_MOST) {
        return DefWindowProcW(window, message, wp, lp);  // being made, or going
    }
    Window& w = s_windows[output];
    const HWND main = game_window();
    switch (message) {
    case WM_CLOSE:
        // The window goes when the renderer has let go of it (Backend::destroy).
        outputs().closed_by_player(output, w.serial);
        return 0;
    case WM_ERASEBKGND:
        if (w.ready) {
            return 1;
        }
        break;
    case WM_SIZE:
        if (w.ready) {
            const bool minimized = wp == SIZE_MINIMIZED;
            if (minimized != w.minimized) {
                w.minimized = minimized;
                outputs().hidden(output, w.serial, minimized);
            }
            if (!minimized) {
                outputs().resized(output, w.serial, LOWORD(lp), HIWORD(lp));
            }
        }
        return 0;
    case WM_WINDOWPOSCHANGED:
        if (w.ready && !IsIconic(window)) {
            static HMONITOR last[NEBULA_OUTPUTS_MOST]{};
            const HMONITOR now = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
            if (std::exchange(last[output], now) != now) {
                const std::vector<Screen> screens = list_screens();
                if (const Screen* screen = screen_under(screens, window)) {
                    outputs().moved(output, w.serial, screen->of);
                }
            }
        }
        break;  // DefWindowProc sends WM_SIZE and WM_MOVE from it
    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lp);
        if (suggested != nullptr && w.desc.kind == NEBULA_OUTPUT_WINDOW) {
            (void)SetWindowPos(window, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                               suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (w.ready) {
            const std::vector<Screen> screens = list_screens();
            if (const Screen* screen = screen_under(screens, window)) {
                outputs().moved(output, w.serial, screen->of);
            }
        }
        return 0;
    }
    case WM_NCHITTEST:
        if (w.desc.kind == NEBULA_OUTPUT_WINDOW && (w.desc.flags & NEBULA_OUTPUT_BORDERLESS) != 0u &&
            (w.desc.flags & NEBULA_OUTPUT_RESIZABLE) != 0u) {
            POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            (void)ScreenToClient(window, &at);
            const Size client = client_of(window);
            if (at.x >= 0 && at.y >= 0 && at.x < client.width && at.y < client.height) {
                return edge_hit(at.x, at.y, client, MulDiv(6, static_cast<int>(win::dpi_for_window(window)), 96));
            }
        }
        break;
    case WM_SETFOCUS: {
        outputs().focus(output, w.serial, true);
        const HWND from = reinterpret_cast<HWND>(wp);
        // Back from another program by a click on a display: the game's window hears it is in front again.
        if (main != nullptr && from != main && !is_display_window(from)) {
            (void)render::host_window::wnd_proc(main, WM_SETFOCUS, wp, 0);
        }
        return 0;
    }
    case WM_KILLFOCUS: {
        outputs().focus(output, w.serial, false);
        const HWND to = reinterpret_cast<HWND>(wp);
        if (main != nullptr && to != main && !is_display_window(to)) {
            (void)render::host_window::wnd_proc(main, WM_KILLFOCUS, wp, 0);
        }
        return 0;
    }
    case WM_MOUSEACTIVATE:
        break;
    case WM_SYSCOMMAND:
        if (input::window_keeps_key_menu(static_cast<std::uintptr_t>(wp), static_cast<std::intptr_t>(lp))) {
            return 0;
        }
        break;
    case WM_SYSKEYDOWN:
        if (wp == VK_F4 || wp == VK_SPACE) {
            break;  // this window's own close and system menu
        }
        [[fallthrough]];
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
    case WM_CHAR:
        // The keyboard is the game's, as if its window had the focus.
        return main != nullptr ? render::host_window::wnd_proc(main, message, wp, lp) : 0;
    case WM_SYSCHAR:
        if (wp == VK_SPACE) {
            break;
        }
        return 0;  // no menu to search, and no beep
    case WM_MOUSEMOVE: {
        const Place at = mouse_place(window, lp);
        if (!w.tracking && at.inside) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
            w.tracking = TrackMouseEvent(&track) != FALSE;
        }
        say(output, w, pointer_event(NEBULA_OUTPUT_EVENT_MOUSE_MOVE, at));
        return 0;
    }
    case WM_MOUSELEAVE:
        w.tracking = false;
        say(output, w, pointer_event(NEBULA_OUTPUT_EVENT_MOUSE_MOVE, {}));
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP: {
        const ButtonChange change = button_of(message, wp);
        NebulaOutputEvent event =
            pointer_event(change.down ? LUMA_DISPLAY_EVENT_MOUSE_DOWN : LUMA_DISPLAY_EVENT_MOUSE_UP, mouse_place(window, lp));
        event.value = change.button;
        if (change.down) {
            w.buttons |= change.button;
            say(output, w, event);
            SetCapture(window);  // its release comes here wherever the mouse then is
        } else if ((w.buttons & change.button) != 0u) {
            w.buttons &= ~change.button;
            say(output, w, event);
            if (w.buttons == 0u && GetCapture() == window) {
                ReleaseCapture();
            }
        }
        return message == WM_XBUTTONDOWN || message == WM_XBUTTONUP ? TRUE : 0;
    }
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
        POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        (void)ScreenToClient(window, &at);
        say(output, w,
            wheel_event(message, wp, place_of(static_cast<float>(at.x), static_cast<float>(at.y), client_of(window))));
        return 0;
    }
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        if (message == WM_CANCELMODE || reinterpret_cast<HWND>(lp) != window) {
            if (w.buttons != 0u) {
                let_go(output, w);
            }
        }
        break;
    case WM_POINTERENTER:
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
    case WM_POINTERLEAVE:
    case WM_POINTERCAPTURECHANGED:
        if (pointer_message(output, w, message, wp)) {
            return 0;
        }
        break;
    case 0x02CC:  // WM_TABLET_QUERYSYSTEMGESTURESTATUS: no press-and-hold ring and no flicks over a display
        return 0x1 | 0x8 | 0x10 | 0x10000;
    case WM_ENTERSIZEMOVE:
    case WM_ENTERMENULOOP:
        let_go(output, w);
        break;
    default:
        break;
    }
    return DefWindowProcW(window, message, wp, lp);
}

// ---- The backend ----

class Win32Backend final : public Backend {
public:
    std::vector<NebulaOutputScreen> screens(bool watch) override {
        if (watch) {
            s_watching.store(true, std::memory_order_release);
        }
        std::vector<NebulaOutputScreen> out;
        for (const Screen& screen : list_screens()) {
            out.push_back(screen.of);
        }
        return out;
    }
    [[nodiscard]] bool has_windows() const noexcept override { return true; }
    void open(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc, const NebulaOutputScreen& screen) override {
        if (!post({Command::Kind::Open, output, serial, desc, screen})) {
            outputs().failed(output, serial);
        }
    }
    void change(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc) override {
        (void)post({Command::Kind::Change, output, serial, desc, {}});
    }
    void destroy(std::uint32_t output, std::uint64_t serial) override {
        (void)post({Command::Kind::Destroy, output, serial, {}, {}});
    }

private:
    // False: the game has no window to make one beside.
    [[nodiscard]] static bool post(const Command& command) {
        const HWND main = game_window();
        if (main == nullptr) {
            return false;
        }
        {
            const std::lock_guard<std::mutex> lock(s_queue_lock);
            s_queue.push_back(command);
        }
        return PostMessageW(main, kDisplayMessage, 0, 0) != FALSE;
    }
};

}  // namespace

void run_window_commands(HWND) noexcept {
    for (;;) {
        Command command;
        {
            const std::lock_guard<std::mutex> lock(s_queue_lock);
            if (s_queue.empty()) {
                return;
            }
            command = s_queue.front();
            s_queue.pop_front();
        }
        try {
            switch (command.kind) {
            case Command::Kind::Open:
                open_window(command);
                break;
            case Command::Kind::Change:
                change_window(command);
                break;
            case Command::Kind::Destroy:
                if (s_windows[command.output].serial == command.serial) {
                    destroy_window(command.output);
                }
                break;
            }
        } catch (const std::exception& error) {
            std::fprintf(stderr, "[display] output %u: %s\n", command.output, error.what());
            outputs().failed(command.output, command.serial);
        }
    }
}

void main_screens_changed(HWND) noexcept {
    if (!s_watching.load(std::memory_order_acquire)) {
        return;
    }
    try {
        const std::vector<Screen> screens = list_screens();
        std::vector<NebulaOutputScreen> now;
        for (const Screen& screen : screens) {
            now.push_back(screen.of);
        }
        outputs().screens_changed(std::move(now));
        for (std::uint32_t output = 0; output < NEBULA_OUTPUTS_MOST; ++output) {
            Window& w = s_windows[output];
            if (w.window == nullptr) {
                continue;
            }
            if (w.desc.kind != NEBULA_OUTPUT_SECONDARY) {
                if (const Screen* screen = screen_under(screens, w.window)) {
                    outputs().moved(output, w.serial, screen->of);
                }
                continue;
            }
            const Screen* screen = screen_with(screens, w.screen);
            // Unplugged: it shows nothing and stays open. Back, or set up anew: it fills its screen again.
            if (screen == nullptr || screen->of.primary != 0u) {
                if (!w.away) {
                    w.away = true;
                    let_go(output, w);
                    w.ready = false;
                    ShowWindow(w.window, SW_HIDE);
                    outputs().surface_lost(output, w.serial, 0u);
                }
                continue;
            }
            const RECT& bounds = screen->bounds;
            (void)SetWindowPos(w.window, nullptr, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                               SWP_NOZORDER | SWP_NOACTIVATE);
            if (w.away) {
                w.away = false;
                show(w);
                surface_of(output, w, *screen);
            } else {
                outputs().moved(output, w.serial, screen->of);
            }
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[display] the screens could not be read: %s\n", error.what());
    }
}

Backend* system_backend() {
    static Win32Backend backend;
    return &backend;
}

}  // namespace galaxy::display
