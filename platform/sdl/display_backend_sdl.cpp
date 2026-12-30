// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// svc.display's windows and second screens on Linux, on SDL3 (X11 and Wayland). Every SDL call is made on SDL's thread:
// the game's and the render thread's requests are queued there (SDL_RunOnMainThread) and nothing waits for a window.
// An output window's mouse, touch and pen go to the display manager alone (display_outputs.h), never to the game's input.

#include "display_backend_sdl.h"

#include "galaxy/launch_args.h"
#include "galaxy/render/display_outputs.h"
#include "luma_display.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace galaxy::display {
namespace {

struct Window {
    SDL_Window* window = nullptr;
    SDL_WindowID id = 0;
    std::uint64_t serial = 0;
    bool second = false;
    std::uint64_t screen = 0u;  // a second screen's: the one it fills
    bool away = false;          // that screen is unplugged, or the game's window is on it
    // SDL's finger ids in the slots the game numbers them by (0: none).
    std::array<SDL_FingerID, LUMA_DISPLAY_TOUCHES_MOST> fingers{};
    std::array<bool, LUMA_DISPLAY_TOUCHES_MOST> finger_down{};
    bool pen_down = false;
    float pen_pressure = 0.0f;
    bool pen_eraser = false;
    float mouse_x = 0.0f, mouse_y = 0.0f;  // where it was last, 0 to 1
};

[[nodiscard]] std::uint32_t orientation_of(SDL_DisplayOrientation orientation) noexcept {
    switch (orientation) {
    case SDL_ORIENTATION_PORTRAIT: return LUMA_DISPLAY_PORTRAIT;
    case SDL_ORIENTATION_LANDSCAPE_FLIPPED: return LUMA_DISPLAY_LANDSCAPE_FLIPPED;
    case SDL_ORIENTATION_PORTRAIT_FLIPPED: return LUMA_DISPLAY_PORTRAIT_FLIPPED;
    default: return LUMA_DISPLAY_LANDSCAPE;
    }
}

[[nodiscard]] bool direct_touch() noexcept {
    int count = 0;
    SDL_TouchID* const devices = SDL_GetTouchDevices(&count);
    bool direct = false;
    for (int i = 0; devices != nullptr && i < count; ++i) {
        direct = direct || SDL_GetTouchDeviceType(devices[i]) == SDL_TOUCH_DEVICE_DIRECT;
    }
    SDL_free(devices);
    return direct;
}

// A screen's lasting number: SDL gives a screen that comes back a new id, so it is made of the screen's name, and of its
// place among screens of the same name.
[[nodiscard]] std::uint64_t screen_key(const char* name, std::uint32_t same_before) noexcept {
    std::uint64_t key = 0xcbf29ce484222325ull;
    for (const char* c = name; c != nullptr && *c != '\0'; ++c) {
        key = (key ^ static_cast<unsigned char>(*c)) * 0x100000001b3ull;
    }
    key = (key ^ same_before) * 0x100000001b3ull;
    return key != 0u ? key : 1u;
}

struct Connected {
    SDL_DisplayID id = 0;
    std::uint64_t key = 0u;
};

// The screens there are, each with its lasting number.
[[nodiscard]] std::vector<Connected> connected() {
    std::vector<Connected> all;
    int count = 0;
    SDL_DisplayID* const ids = SDL_GetDisplays(&count);
    for (int i = 0; ids != nullptr && i < count; ++i) {
        const char* const name = SDL_GetDisplayName(ids[i]);
        std::uint32_t same = 0u;
        for (int j = 0; j < i; ++j) {
            const char* const other = SDL_GetDisplayName(ids[j]);
            same += name != nullptr && other != nullptr && SDL_strcmp(name, other) == 0 ? 1u : 0u;
        }
        all.push_back({ids[i], screen_key(name, same)});
    }
    SDL_free(ids);
    return all;
}

[[nodiscard]] SDL_DisplayID display_with(std::uint64_t key) {
    for (const Connected& screen : connected()) {
        if (screen.key == key) {
            return screen.id;
        }
    }
    return 0;
}

// One screen as the interface names it; false: SDL cannot say its size.
[[nodiscard]] bool describe(const Connected& screen, bool primary, bool touch, NebulaOutputScreen& out) noexcept {
    const SDL_DisplayID id = screen.id;
    const SDL_DisplayMode* const mode = SDL_GetCurrentDisplayMode(id);
    if (mode == nullptr || mode->w <= 0 || mode->h <= 0) {
        return false;
    }
    const float density = mode->pixel_density > 0.0f ? mode->pixel_density : 1.0f;
    out = NebulaOutputScreen{};
    out.id = screen.key;
    out.width = static_cast<std::uint32_t>(std::lround(static_cast<float>(mode->w) * density));
    out.height = static_cast<std::uint32_t>(std::lround(static_cast<float>(mode->h) * density));
    out.hz = mode->refresh_rate;
    const float scale = SDL_GetDisplayContentScale(id);
    out.dpi_scale = scale > 0.0f ? scale : 1.0f;
    out.orientation = orientation_of(SDL_GetCurrentDisplayOrientation(id));
    out.primary = primary ? 1u : 0u;
    out.touch = touch ? 1u : 0u;
    const char* const name = SDL_GetDisplayName(id);
    std::snprintf(out.name, sizeof(out.name), "%s", name != nullptr ? name : "");
    return true;
}

class SdlBackend final : public Backend {
public:
    SdlBackend() {
        if (SDL_IsMainThread()) {
            refresh();
        }
    }

    std::vector<NebulaOutputScreen> screens(bool watch) override {
        if (watch) {
            watch_.store(true, std::memory_order_release);
        }
        {
            const std::lock_guard<std::mutex> lock(lock_);
            if (!screens_.empty()) {
                return screens_;
            }
        }
        // Not read yet (the backend was made off SDL's thread): that thread's answer, waited for this once.
        (void)SDL_RunOnMainThread([](void* self) { static_cast<SdlBackend*>(self)->refresh(); }, this, true);
        const std::lock_guard<std::mutex> lock(lock_);
        return screens_;
    }

    [[nodiscard]] bool has_windows() const noexcept override { return true; }

    void open(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc,
              const NebulaOutputScreen& screen) override {
        run(std::make_unique<Request>(Request{this, output, serial, desc, screen}), [](Request& r) { r.backend->make(r); });
    }

    void change(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc) override {
        run(std::make_unique<Request>(Request{this, output, serial, desc, {}}), [](Request& r) { r.backend->alter(r); });
    }

    void destroy(std::uint32_t output, std::uint64_t serial) override {
        run(std::make_unique<Request>(Request{this, output, serial, {}, {}}), [](Request& r) { r.backend->remove(r); });
    }

    // SDL's thread, from the pump.
    [[nodiscard]] bool event(const SDL_Event& event, SDL_Window* game) noexcept {
        game_ = game;
        if (event.type >= SDL_EVENT_DISPLAY_FIRST && event.type <= SDL_EVENT_DISPLAY_LAST) {
            screens_again();
            return false;
        }
        const SDL_WindowID id = window_of(event);
        if (id == 0u || game == nullptr) {
            return false;
        }
        if (id == SDL_GetWindowID(game)) {
            if (event.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED) {
                screens_again();  // the primary screen is the game window's
            }
            // The focus moved to an output window: the game window stays in front for the game.
            return event.type == SDL_EVENT_WINDOW_FOCUS_LOST && ours(SDL_GetKeyboardFocus()) != nullptr;
        }
        switch (event.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
        case SDL_EVENT_TEXT_INPUT:
        case SDL_EVENT_TEXT_EDITING:
        case SDL_EVENT_DROP_FILE:
            return false;
        default:
            break;
        }
        Manager& manager = outputs();
        std::uint32_t output = 0u;
        Window* const w = find(id, output);
        if (w == nullptr) {
            return true;  // a window that has gone: what still waits of it is nobody's
        }
        switch (event.type) {
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            manager.resized(output, w->serial, static_cast<std::uint32_t>(std::max(event.window.data1, 0)),
                            static_cast<std::uint32_t>(std::max(event.window.data2, 0)));
            break;
        case SDL_EVENT_WINDOW_MINIMIZED:
            manager.hidden(output, w->serial, true);
            break;
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_MAXIMIZED:
            manager.hidden(output, w->serial, false);
            break;
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: {
            NebulaOutputScreen screen{};
            if (screen_of(w->window, screen)) {
                manager.moved(output, w->serial, screen);
            }
            break;
        }
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            manager.closed_by_player(output, w->serial);
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            manager.focus(output, w->serial, true);
            if (SDL_TextInputActive(game)) {
                SDL_StartTextInput(w->window);
            }
            return false;  // the game window's handling: the game has the focus
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            manager.focus(output, w->serial, false);
            SDL_StopTextInput(w->window);
            // To another program (no window of ours has it): the game window's handling lets go of what is held.
            return SDL_GetKeyboardFocus() != nullptr;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE: {
            NebulaOutputEvent out{};
            out.kind = NEBULA_OUTPUT_EVENT_MOUSE_MOVE;
            out.x = w->mouse_x;
            out.y = w->mouse_y;
            manager.pointer(output, w->serial, out);
            break;
        }
        case SDL_EVENT_MOUSE_MOTION:
            if (event.motion.which != SDL_TOUCH_MOUSEID && event.motion.which != SDL_PEN_MOUSEID) {
                NebulaOutputEvent e = placed(*w, NEBULA_OUTPUT_EVENT_MOUSE_MOVE, event.motion.x, event.motion.y);
                e.flags = NEBULA_OUTPUT_POINTER_INSIDE;
                w->mouse_x = e.x;
                w->mouse_y = e.y;
                manager.pointer(output, w->serial, e);
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.which != SDL_TOUCH_MOUSEID && event.button.which != SDL_PEN_MOUSEID) {
                const std::uint32_t button = event.button.button == SDL_BUTTON_LEFT ? LUMA_DISPLAY_BUTTON_PRIMARY
                    : event.button.button == SDL_BUTTON_RIGHT ? LUMA_DISPLAY_BUTTON_SECONDARY
                    : event.button.button == SDL_BUTTON_MIDDLE ? LUMA_DISPLAY_BUTTON_MIDDLE
                    : event.button.button == SDL_BUTTON_X1 ? LUMA_DISPLAY_BUTTON_BACK : LUMA_DISPLAY_BUTTON_FORWARD;
                NebulaOutputEvent e = placed(*w, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? LUMA_DISPLAY_EVENT_MOUSE_DOWN
                                                                                          : LUMA_DISPLAY_EVENT_MOUSE_UP,
                                             event.button.x, event.button.y);
                e.value = button;
                e.flags = NEBULA_OUTPUT_POINTER_INSIDE;
                manager.pointer(output, w->serial, e);
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            if (event.wheel.which != SDL_TOUCH_MOUSEID && event.wheel.which != SDL_PEN_MOUSEID) {
                NebulaOutputEvent e = placed(*w, LUMA_DISPLAY_EVENT_MOUSE_WHEEL, event.wheel.mouse_x, event.wheel.mouse_y);
                e.flags = NEBULA_OUTPUT_POINTER_INSIDE;
                e.wheel_x = event.wheel.x;
                e.wheel_y = event.wheel.y;
                manager.pointer(output, w->serial, e);
            }
            break;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED:
            finger(*w, output, event.tfinger);
            break;
        case SDL_EVENT_PEN_PROXIMITY_OUT: {
            NebulaOutputEvent e{};
            e.kind = NEBULA_OUTPUT_EVENT_PEN_HOVER;
            manager.pointer(output, w->serial, e);
            break;
        }
        case SDL_EVENT_PEN_MOTION:
            pen(*w, output, event.pmotion.x, event.pmotion.y, event.pmotion.pen_state);
            break;
        case SDL_EVENT_PEN_DOWN:
        case SDL_EVENT_PEN_UP:
            w->pen_eraser = event.ptouch.eraser;
            pen(*w, output, event.ptouch.x, event.ptouch.y,
                event.type == SDL_EVENT_PEN_DOWN ? event.ptouch.pen_state | SDL_PEN_INPUT_DOWN
                                                 : event.ptouch.pen_state & ~SDL_PEN_INPUT_DOWN);
            break;
        case SDL_EVENT_PEN_BUTTON_DOWN:
        case SDL_EVENT_PEN_BUTTON_UP:
            pen(*w, output, event.pbutton.x, event.pbutton.y, event.pbutton.pen_state);
            break;
        case SDL_EVENT_PEN_AXIS:
            if (event.paxis.axis == SDL_PEN_AXIS_PRESSURE) {
                w->pen_pressure = event.paxis.value;
            }
            break;
        default:
            break;
        }
        return true;
    }

private:
    struct Request {
        SdlBackend* backend;
        std::uint32_t output;
        std::uint64_t serial;
        NebulaOutputDesc desc;
        NebulaOutputScreen screen;
        void (*act)(Request&) = nullptr;
    };

    // Onto SDL's thread, in the order asked (at once when this is that thread).
    static void run(std::unique_ptr<Request> request, void (*act)(Request&)) {
        request->act = act;
        Request* const raw = request.release();
        const auto call = [](void* data) {
            const std::unique_ptr<Request> owned(static_cast<Request*>(data));
            owned->act(*owned);
        };
        if (!SDL_RunOnMainThread(call, raw, false)) {
            std::fprintf(stderr, "[display] SDL_RunOnMainThread: %s\n", SDL_GetError());
            delete raw;
        }
    }

    static SDL_WindowID window_of(const SDL_Event& event) noexcept {
        if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) {
            return event.window.windowID;
        }
        switch (event.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: return event.key.windowID;
        case SDL_EVENT_TEXT_INPUT: return event.text.windowID;
        case SDL_EVENT_TEXT_EDITING: return event.edit.windowID;
        case SDL_EVENT_MOUSE_MOTION: return event.motion.windowID;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: return event.button.windowID;
        case SDL_EVENT_MOUSE_WHEEL: return event.wheel.windowID;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: return event.tfinger.windowID;
        case SDL_EVENT_PEN_PROXIMITY_IN:
        case SDL_EVENT_PEN_PROXIMITY_OUT: return event.pproximity.windowID;
        case SDL_EVENT_PEN_MOTION: return event.pmotion.windowID;
        case SDL_EVENT_PEN_DOWN:
        case SDL_EVENT_PEN_UP: return event.ptouch.windowID;
        case SDL_EVENT_PEN_BUTTON_DOWN:
        case SDL_EVENT_PEN_BUTTON_UP: return event.pbutton.windowID;
        case SDL_EVENT_PEN_AXIS: return event.paxis.windowID;
        case SDL_EVENT_DROP_FILE: return event.drop.windowID;
        default: return 0u;
        }
    }

    [[nodiscard]] Window* find(SDL_WindowID id, std::uint32_t& output) noexcept {
        for (std::uint32_t i = 0; i < windows_.size(); ++i) {
            if (windows_[i].window != nullptr && windows_[i].id == id) {
                output = i;
                return &windows_[i];
            }
        }
        return nullptr;
    }

    [[nodiscard]] Window* ours(SDL_Window* window) noexcept {
        std::uint32_t output = 0u;
        return window != nullptr ? find(SDL_GetWindowID(window), output) : nullptr;
    }

    [[nodiscard]] bool screen_of(SDL_Window* window, NebulaOutputScreen& out) {
        const SDL_DisplayID id = SDL_GetDisplayForWindow(window);
        const bool primary = game_ != nullptr && id == SDL_GetDisplayForWindow(game_);
        for (const Connected& screen : connected()) {
            if (screen.id == id) {
                return describe(screen, primary, direct_touch(), out);
            }
        }
        return false;
    }

    // The screens now, the game window's own first.
    void refresh() {
        std::vector<NebulaOutputScreen> now;
        const SDL_DisplayID home = game_ != nullptr ? SDL_GetDisplayForWindow(game_) : SDL_GetPrimaryDisplay();
        const bool touch = direct_touch();
        for (const Connected& one : connected()) {
            NebulaOutputScreen screen{};
            if (describe(one, one.id == home, touch, screen)) {
                now.insert(screen.primary != 0u ? now.begin() : now.end(), screen);
            }
        }
        const std::lock_guard<std::mutex> lock(lock_);
        screens_ = std::move(now);
    }

    void screens_again() {
        refresh();
        std::vector<NebulaOutputScreen> now;
        {
            const std::lock_guard<std::mutex> lock(lock_);
            now = screens_;
        }
        if (watch_.load(std::memory_order_acquire)) {
            outputs().screens_changed(now);
        }
        for (std::uint32_t i = 0; i < windows_.size(); ++i) {
            Window& w = windows_[i];
            if (w.window == nullptr) {
                continue;
            }
            if (!w.second) {
                NebulaOutputScreen screen{};
                if (screen_of(w.window, screen)) {
                    outputs().moved(i, w.serial, screen);
                }
                continue;
            }
            const auto at = std::find_if(now.begin(), now.end(), [&w](const NebulaOutputScreen& s) { return s.id == w.screen; });
            // Unplugged, or the game's window went there: it shows nothing and stays open. The system would put the
            // window on another screen, over the game, so it is hidden until its own screen is free again.
            if (at == now.end() || at->primary != 0u) {
                if (!w.away) {
                    w.away = true;
                    w.finger_down = {};
                    w.pen_down = false;
                    (void)SDL_HideWindow(w.window);
                    outputs().surface_lost(i, w.serial, 0u);
                }
                continue;
            }
            if (w.away) {
                w.away = false;
                const SDL_DisplayID id = display_with(w.screen);
                (void)SDL_SetWindowFullscreen(w.window, false);
                (void)SDL_SetWindowPosition(w.window, static_cast<int>(SDL_WINDOWPOS_CENTERED_DISPLAY(id)),
                                            static_cast<int>(SDL_WINDOWPOS_CENTERED_DISPLAY(id)));
                if (!::galaxy::launch_args().started_hidden) {
                    (void)SDL_SetWindowFullscreen(w.window, true);
                    show_unfocused(w.window);
                }
                ready(i, w, *at);
            } else {
                outputs().moved(i, w.serial, *at);
            }
        }
    }

    static void show_unfocused(SDL_Window* window) noexcept {
        const char* const activate = SDL_GetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN);
        const std::string before = activate != nullptr ? activate : "";
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
        (void)SDL_ShowWindow(window);
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, activate != nullptr ? before.c_str() : nullptr);
    }

    // The window's surface as it is now, to the manager.
    void ready(std::uint32_t output, const Window& w, const NebulaOutputScreen& screen) {
        int wide = 0;
        int high = 0;
        (void)SDL_GetWindowSizeInPixels(w.window, &wide, &high);
        outputs().surface_ready(output, w.serial,
                                Surface{w.window, static_cast<std::uint32_t>(std::max(wide, 0)),
                                        static_cast<std::uint32_t>(std::max(high, 0))},
                                screen);
    }

    void make(const Request& r) {
        Window& w = windows_[r.output];
        if (w.window != nullptr) {
            SDL_DestroyWindow(w.window);
        }
        w = Window{};
        const bool second = r.desc.kind == NEBULA_OUTPUT_SECONDARY;
        const bool hidden = ::galaxy::launch_args().started_hidden;
        const SDL_DisplayID screen = display_with(r.screen.id);
        const SDL_DisplayMode* const mode = SDL_GetCurrentDisplayMode(screen);
        SDL_Rect bounds{};
        if (mode == nullptr || !SDL_GetDisplayBounds(screen, &bounds)) {
            outputs().failed(r.output, r.serial);
            return;
        }
        // A hidden test window has its pixels as points, as the game's own does (host_window_sdl.cpp).
        const float density = !hidden && mode->pixel_density > 0.0f ? mode->pixel_density : 1.0f;
        const int width = second ? bounds.w
                                 : std::max(1, static_cast<int>(std::lround(static_cast<float>(r.desc.width) / density)));
        const int height = second ? bounds.h
                                  : std::max(1, static_cast<int>(std::lround(static_cast<float>(r.desc.height) / density)));
        const SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetStringProperty(p, SDL_PROP_WINDOW_CREATE_TITLE_STRING, r.desc.title[0] != '\0' ? r.desc.title : "Nebula");
        SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_X_NUMBER, SDL_WINDOWPOS_CENTERED_DISPLAY(screen));
        SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_Y_NUMBER, SDL_WINDOWPOS_CENTERED_DISPLAY(screen));
        SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, width);
        SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, height);
        SDL_SetBooleanProperty(p, SDL_PROP_WINDOW_CREATE_VULKAN_BOOLEAN, true);
        SDL_SetBooleanProperty(p, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, !hidden);
        SDL_SetBooleanProperty(p, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, true);
        SDL_SetBooleanProperty(p, SDL_PROP_WINDOW_CREATE_FULLSCREEN_BOOLEAN, second && !hidden);
        SDL_SetBooleanProperty(p, SDL_PROP_WINDOW_CREATE_BORDERLESS_BOOLEAN,
                               second || (r.desc.flags & NEBULA_OUTPUT_BORDERLESS) != 0u);
        SDL_SetBooleanProperty(p, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN,
                               !second && (r.desc.flags & NEBULA_OUTPUT_RESIZABLE) != 0u);
        SDL_SetBooleanProperty(p, SDL_PROP_WINDOW_CREATE_ALWAYS_ON_TOP_BOOLEAN,
                               (r.desc.flags & NEBULA_OUTPUT_ON_TOP) != 0u);
        w.window = SDL_CreateWindowWithProperties(p);
        SDL_DestroyProperties(p);
        if (w.window == nullptr) {
            std::fprintf(stderr, "[display] SDL_CreateWindowWithProperties: %s\n", SDL_GetError());
            outputs().failed(r.output, r.serial);
            return;
        }
        w.id = SDL_GetWindowID(w.window);
        w.serial = r.serial;
        w.second = second;
        if (!second) {
            (void)SDL_SetWindowMinimumSize(w.window, static_cast<int>(LUMA_DISPLAY_SIDE_LEAST / density),
                                           static_cast<int>(LUMA_DISPLAY_SIDE_LEAST / density));
        }
        // It comes up beside the game, which keeps the focus; a test run's is never shown.
        if (!hidden) {
            show_unfocused(w.window);
        }
        w.screen = r.screen.id;
        NebulaOutputScreen on = r.screen;
        (void)screen_of(w.window, on);
        ready(r.output, w, second ? r.screen : on);
    }

    void alter(const Request& r) {
        Window& w = windows_[r.output];
        if (w.window == nullptr || w.serial != r.serial || w.second) {
            return;
        }
        (void)SDL_SetWindowTitle(w.window, r.desc.title[0] != '\0' ? r.desc.title : "Nebula");
        (void)SDL_SetWindowBordered(w.window, (r.desc.flags & NEBULA_OUTPUT_BORDERLESS) == 0u);
        (void)SDL_SetWindowResizable(w.window, (r.desc.flags & NEBULA_OUTPUT_RESIZABLE) != 0u);
        (void)SDL_SetWindowAlwaysOnTop(w.window, (r.desc.flags & NEBULA_OUTPUT_ON_TOP) != 0u);
        if (r.desc.width != 0u && r.desc.height != 0u) {
            const float density = std::max(SDL_GetWindowPixelDensity(w.window), 1.0f);
            (void)SDL_SetWindowSize(w.window, static_cast<int>(std::lround(static_cast<float>(r.desc.width) / density)),
                                    static_cast<int>(std::lround(static_cast<float>(r.desc.height) / density)));
        }
    }

    void remove(const Request& r) {
        Window& w = windows_[r.output];
        if (w.window != nullptr && w.serial == r.serial) {
            SDL_DestroyWindow(w.window);
            w = Window{};
        }
    }

    // A place in the window (its points) as 0 to 1 of the picture.
    [[nodiscard]] static NebulaOutputEvent placed(const Window& w, std::uint32_t kind, float x, float y) noexcept {
        int width = 0;
        int height = 0;
        (void)SDL_GetWindowSize(w.window, &width, &height);
        NebulaOutputEvent event{};
        event.kind = kind;
        event.x = width > 0 ? std::clamp(x / static_cast<float>(width), 0.0f, 1.0f) : 0.0f;
        event.y = height > 0 ? std::clamp(y / static_cast<float>(height), 0.0f, 1.0f) : 0.0f;
        event.pressure = 1.0f;
        return event;
    }

    void finger(Window& w, std::uint32_t output, const SDL_TouchFingerEvent& t) noexcept {
        std::uint32_t slot = 0u;
        while (slot < w.fingers.size() && !(w.finger_down[slot] && w.fingers[slot] == t.fingerID)) {
            ++slot;
        }
        NebulaOutputEvent e{};
        if (t.type == SDL_EVENT_FINGER_DOWN) {
            if (slot == w.fingers.size()) {
                for (slot = 0u; slot < w.fingers.size() && w.finger_down[slot]; ++slot) {
                }
            }
            if (slot == w.fingers.size()) {
                return;  // an eleventh finger
            }
            w.fingers[slot] = t.fingerID;
            w.finger_down[slot] = true;
            e.kind = LUMA_DISPLAY_EVENT_TOUCH_DOWN;
        } else {
            if (slot == w.fingers.size()) {
                return;
            }
            if (t.type == SDL_EVENT_FINGER_MOTION) {
                e.kind = LUMA_DISPLAY_EVENT_TOUCH_MOVE;
            } else {
                e.kind = LUMA_DISPLAY_EVENT_TOUCH_UP;
                e.flags = t.type == SDL_EVENT_FINGER_CANCELED ? NEBULA_OUTPUT_POINTER_CANCELLED : 0u;
                w.finger_down[slot] = false;
            }
        }
        e.finger = slot;
        e.x = std::clamp(t.x, 0.0f, 1.0f);
        e.y = std::clamp(t.y, 0.0f, 1.0f);
        e.pressure = t.pressure > 0.0f ? std::min(t.pressure, 1.0f) : 1.0f;
        outputs().pointer(output, w.serial, e);
    }

    void pen(Window& w, std::uint32_t output, float x, float y, SDL_PenInputFlags state) noexcept {
        const bool down = (state & SDL_PEN_INPUT_DOWN) != 0u;
        const std::uint32_t kind = down ? (w.pen_down ? LUMA_DISPLAY_EVENT_PEN_MOVE : LUMA_DISPLAY_EVENT_PEN_DOWN)
                                        : (w.pen_down ? LUMA_DISPLAY_EVENT_PEN_UP : NEBULA_OUTPUT_EVENT_PEN_HOVER);
        w.pen_down = down;
        NebulaOutputEvent e = placed(w, kind, x, y);
        e.pressure = down ? (w.pen_pressure > 0.0f ? std::min(w.pen_pressure, 1.0f) : 1.0f) : 0.0f;
        e.flags = NEBULA_OUTPUT_POINTER_INSIDE | (down ? NEBULA_OUTPUT_POINTER_DOWN : 0u) |
                  ((state & SDL_PEN_INPUT_ERASER_TIP) != 0u || w.pen_eraser ? NEBULA_OUTPUT_POINTER_ERASER : 0u);
        e.buttons = ((state & SDL_PEN_INPUT_BUTTON_1) != 0u ? LUMA_DISPLAY_BUTTON_SECONDARY : 0u) |
                    ((state & SDL_PEN_INPUT_BUTTON_2) != 0u ? LUMA_DISPLAY_BUTTON_MIDDLE : 0u);
        outputs().pointer(output, w.serial, e);
    }

    std::mutex lock_;
    std::vector<NebulaOutputScreen> screens_;  // under lock_
    std::atomic<bool> watch_{false};
    // SDL's thread alone.
    std::array<Window, kOutputs> windows_{};
    SDL_Window* game_ = nullptr;
};

std::atomic<SdlBackend*> g_backend{nullptr};

}  // namespace

Backend* system_backend() {
    static SdlBackend backend;
    g_backend.store(&backend, std::memory_order_release);
    return &backend;
}

}  // namespace galaxy::display

namespace galaxy::sdl {

bool display_event(const SDL_Event& event, SDL_Window* game) noexcept {
    auto* const backend = galaxy::display::g_backend.load(std::memory_order_acquire);
    return backend != nullptr && backend->event(event, game);
}

}  // namespace galaxy::sdl
