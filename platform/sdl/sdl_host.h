// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The SDL host's platform layer (platform/sdl): SDL started before the renderer, its events pumped by the host's main
// loop, and the input it gathers (touch controls, the finger on the picture, keys, gamepads) for the virtual Wii
// Remote (native_game_host_sdl.cpp).

#include "galaxy/controller_roster.h"
#include "galaxy/input_bindings.h"
#include "galaxy/menu_pads.h"
#include "galaxy/render/variable_refresh.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace galaxy::sdl {

// SDL's video, audio, gamepad and sensor subsystems, and logs to the platform's log (Android: logcat, and
// <data>/logs/game.log, the previous run's kept as game.previous.log); false when SDL cannot start.
bool start() noexcept;
// A fatal error, for the player: a message box, and <data>/last_error.txt for the app's launcher.
void show_fatal(const char* message) noexcept;
// A question for the player in a message box with two answers: 1 `yes`, 0 `no`; -1 when none can be shown (a box is
// SDL's thread's, AppKit's main thread's on a Mac).
[[nodiscard]] int ask(const char* title, const char* text, const char* yes, const char* no) noexcept;
// Window, touch, key and gamepad events, waiting up to `timeout_ms` for the first or for a request another thread
// leaves (menu keys, rumble, the activity's calls), whichever comes first.
void pump_events(int timeout_ms) noexcept;
// The app is out of sight (Android: the activity stopped); the host stops the game's clocks meanwhile.
[[nodiscard]] bool in_background() noexcept;
// The system asked for memory since the last call: SDL_EVENT_LOW_MEMORY (Android's onTrimMemory, any level), macOS's
// memory pressure warning or critical level.
[[nodiscard]] bool take_low_memory() noexcept;

// The display's vsync as the game's frame clock (Android: Choreographer's vsync times, display_clock.cpp): sleeps
// until the vsync one frame period after `last_ns` (CLOCK_MONOTONIC nanoseconds; updated) on the grid the latest
// vsync times predict, so every frame stays on screen for the same number of vsyncs. False, at once, when there are
// no recent vsyncs (out of sight, not yet shown), the display's rate does not divide the period, or the platform has
// no display clock: the host's own clock times the frame then.
bool wait_display_frame(std::int64_t period_ns, std::int64_t& last_ns, bool in_between) noexcept;
// Linux (no vsync callbacks): a present completed at `stamp_ns` (CLOCK_MONOTONIC; `exact`: present timing's own time,
// else when the render thread saw it complete), on a display mode `mode_period_ns` apart (0: not known). The display
// clock's grid is fitted from these (galaxy/vsync_grid.h PresentStampFit). Any thread; called on Linux only
// (host_window_sdl.cpp note_present_shown).
void note_present_shown(std::int64_t stamp_ns, std::int64_t mode_period_ns, bool exact) noexcept;
// The app out of sight: the display clock asks for no vsyncs (Android's Choreographer callbacks, Apple's display link)
// until it is let go, so no thread wakes at the display's rate for a game that waits. Any thread.
void set_display_clock_held(bool held) noexcept;
// The frame grid (CLOCK_MONOTONIC nanoseconds): the latest frame slot, the frame period, the display's vsync
// interval and now; false while frames follow the host's clock.
[[nodiscard]] bool display_grid(std::int64_t& slot_ns, std::int64_t& period_ns, std::int64_t& vsync_ns,
                                std::int64_t& now_ns) noexcept;
// The latest vsync and the interval between vsyncs (the stated period when known; CLOCK_MONOTONIC nanoseconds);
// false while not known.
[[nodiscard]] bool vsync_grid(std::int64_t& vsync_ns, std::int64_t& interval_ns) noexcept;
// The display's refresh rate: the vsync period the system states, else as its vsyncs measure it (0: not known).
[[nodiscard]] double display_refresh_hz() noexcept;
#if defined(__APPLE__)
// Apple's Metal display link (CAMetalDisplayLink, macOS 14 and iOS 17; display_clock_apple.mm). The layer (a
// CAMetalLayer*; null: none) whose drawables the link gives and whose refreshes it times, in place of the older link;
// nothing where the system has no such link. Any thread.
void metal_link_layer(void* layer) noexcept;
// The link's latest drawable not yet taken (retained: the caller releases it) and the time it will be shown
// (CACurrentMediaTime's seconds), waiting up to `wait_ns` for one (not again after a wait ran out, until the link
// gives an update). False where no link gives drawables or none came: the caller asks the layer itself.
[[nodiscard]] bool metal_link_drawable(void*& drawable, double& shown_at, std::int64_t wait_ns) noexcept;
// A drawable metal_link_drawable gave (retained; the call takes it) handed back unused: it waits for the next picture
// unless the link gave a newer one meanwhile.
void metal_link_give_back(void* drawable, double shown_at) noexcept;
// The link gives the drawables, each shown at its update's time (false: none placed, or let go of). Any thread.
[[nodiscard]] bool metal_link_runs() noexcept;
// In-between pictures fill the display's fastest rate: the links ask it, else 60 with a range up to it (P-034).
void set_display_fills(bool fills) noexcept;
// The start check's look at the clock's hold (P-034): vsyncs counted for 0.5 s, held for 1 s (none expected), let
// go (some again). Prints its counts; 0 when the hold holds or no vsyncs come on this machine, 6 when it does not.
[[nodiscard]] int check_display_clock_hold() noexcept;
// What the system says of the screen the window is on (G2.3.5): a Mac's through NSScreen's minimum and maximum refresh
// intervals (macOS 12; read on the main thread as the clock follows the window), iOS fixed. `shortest_s` (may be null):
// the screen's shortest interval where read (seconds; 0 otherwise). Any thread.
[[nodiscard]] galaxy::render::RefreshKind apple_refresh_kind(double* shortest_s) noexcept;
#endif
// Android, when `adb shell setprop debug.nebula.profile <seconds>` asks: that many seconds on, the render, host-main and
// game threads' instruction pointers are sampled for 2 s each and the busiest places logged (thread_sampler.cpp).
void start_thread_sampler() noexcept;
// Linux and Android: a fatal signal (a bad access, an abort) is reported in the log before the system's own handler runs
// (crash_log.cpp): the signal, the thread and the stack as library + offset. `fd` is the log file (-1: stderr).
void install_crash_log(int fd) noexcept;
// Linux, Android and the Mac: SIGTERM, SIGINT and SIGHUP end the process again, as the system would without SDL (whose
// handlers make them a quit event). For a fatal error's message box: the box reads no events, so with SDL's handlers
// a stop asked from outside (systemd, a session's end, a launcher's kill) was never heard and only SIGKILL ended the
// game.
void end_on_stop_signals() noexcept;

// The on-screen controls (Android: the activity's overlay, through JNI).
enum TouchButton : std::uint32_t {
    kTouchA = 1u << 0,
    kTouchB = 1u << 1,
    kTouchZ = 1u << 2,
    kTouchC = 1u << 3,
    kTouchShake = 1u << 4,
    kTouchMinus = 1u << 5,
    kTouchPlus = 1u << 6,
    kTouchHome = 1u << 7,
    kTouchOne = 1u << 8,
    kTouchTwo = 1u << 9,
    kTouchUp = 1u << 10,
    kTouchDown = 1u << 11,
    kTouchLeft = 1u << 12,
    kTouchRight = 1u << 13,
};

// The pads the host keeps state for: the controllers the other hosts' sources can report at once (galaxy::input::kMaxControllers).
inline constexpr std::size_t kMaxPads = galaxy::input::kMaxControllers;

// One coherent copy of everything the input poll reads.
// A pad's sensors and touch surface.
struct PadMotion {
    // What the pad has, as the settings show it: motion sensors (SDL's, or the controller's own through Android) and a
    // touch surface.
    bool has_gyro = false;
    bool has_accel = false;
    bool has_touch = false;
    bool own_gyro = false;  // has_gyro by the pad's own sensors, not the device's
    bool imu_live = false;
    bool touch_live = false;
    bool gravity_valid = false;
    float gyro_x = 0.0f;
    float gyro_y = 0.0f;  // up positive; picture widths turned
    float touch_dx = 0.0f;
    float touch_dy = 0.0f;  // the surface's width and height 1 each
    std::array<float, 3> gravity{0.0f, 1.0f, 0.0f};
    std::uint64_t shake_until_us = 0u;
    // For mods (the input service's motion and touch): the last report as the controller gave it, and the finger on its
    // touch surface.
    bool raw = false;                     // gyro_rad and accel_g hold one (the gyroscope's all zero with has_gyro false)
    std::array<float, 3> gyro_rad{};      // rad/s: about right, up, toward the player
    std::array<float, 3> accel_g{};       // g, the same axes
    bool touch_held = false;
    std::array<float, 2> touch_at{};      // 0..1 from the left and the top
};

// What a pad has beyond them, as the system says.
struct PadHardware {
    bool light = false;     // a light whose colour can be set
    bool motors = false;
    bool wireless = false;
    std::array<char, 64> name{};  // as the system tells it: UTF-8, ended by a 0

    // Past the room it is cut between two characters.
    void call(const char* text) noexcept {
        name = {};
        std::size_t length = 0;
        while (text != nullptr && text[length] != '\0' && length < name.size()) {
            ++length;
        }
        if (length == name.size()) {
            --length;
            while (length > 0 && (static_cast<unsigned char>(text[length]) & 0xC0u) == 0x80u) {
                --length;
            }
        }
        std::copy_n(text, length, name.begin());
    }
};

struct InputState {
    std::uint64_t recentre_until_us = 0u;  // the on-screen Recentre button was pressed
    // On-screen controls.
    std::uint32_t touch_buttons = 0;
    float touch_stick_x = 0.0f;  // -1..1
    float touch_stick_y = 0.0f;  // up positive
    // The finger on the picture (the pointer): window pixels, while down.
    bool finger_down = false;
    float finger_x = 0.0f;
    float finger_y = 0.0f;
    // Completed taps (a short touch that barely moved), counted; where the last one was and when it touched down
    // (steady milliseconds).
    std::uint64_t taps = 0;
    float tap_x = 0.0f;
    float tap_y = 0.0f;
    // When the finger last touched or moved (steady milliseconds; 0: never).
    std::uint64_t finger_ms = 0;
    // Where the pointer's finger last came down, and when.
    std::uint64_t finger_land_ms = 0;
    float finger_land_x = 0.0f;
    float finger_land_y = 0.0f;
    // Since it came down, the finger has gone past the system's touch slop (a still fingertip's tremor stays inside).
    bool finger_moved = false;
    // For Nebula's menus (menu_finger): the pointer's touches counted (one more each time its finger comes down), the
    // furthest the finger has gone from where it came down (window pixels), and its speed as it was lifted (window pixels
    // a second; 0 when it held still before lifting). The display's touch slop in window pixels (0: none given).
    std::uint32_t finger_touches = 0;
    float finger_travel_px = 0.0f;
    float finger_vx = 0.0f;
    float finger_vy = 0.0f;
    float touch_slop_px = 0.0f;
    // The pointer's place (finger_x, finger_y) came from a mouse: it points wherever it is over the window, as on
    // Windows, with none of a finger's rules (shown only while it touches and a moment after; a menu's pointer only
    // from a tap). `mouse_inside`: the mouse is over the window.
    bool mouse_pointer = false;
    bool mouse_inside = false;
    // The mouse's own motion while the window holds it for a mod's first-person look (set_mouse_look), since the game
    // last took it (take_input_state): x right, y down.
    float mouse_dx = 0.0f;
    float mouse_dy = 0.0f;
    int window_width = 0;
    int window_height = 0;
    bool window_focused = true;
    // Keys (Windows virtual-key numbering, virtual_keys.h) and mouse buttons.
    galaxy::input::KeyboardMouseLevels keys{};
    // Gamepads, in the unified layout (input_bindings.h).
    std::array<galaxy::input::PadSample, kMaxPads> pads{};
    // What of them is Nebula's menu's and not the game's (menu_pads.h).
    galaxy::input::MenuPadHold pad_hold{};
    std::array<std::uint32_t, kMaxPads> pad_ids{};
    // Each pad's button icon model: the DualShock 3's and the GameCube pad's own buttons, else the family's.
    std::array<galaxy::input::ButtonIconModel, kMaxPads> pad_icons{};
    // Each pad's battery, read about once a second.
    std::array<galaxy::input::PadBattery, kMaxPads> pad_batteries{};
    // Each pad's motion and touch surface since the game last took them (take_pad_motion).
    std::array<PadMotion, kMaxPads> motion{};
    // Each pad's light, motors and link, read when it is opened.
    std::array<PadHardware, kMaxPads> hardware{};
    // The device's own sensors (a phone), when it has them.
    PadMotion device_motion{};
};

[[nodiscard]] InputState input_state() noexcept;
// input_state with each pad's turn and touch travel, which then start again from nothing: the game's thread, once a frame.
[[nodiscard]] InputState take_input_state() noexcept;
// The game is on a pointer screen (menus, the file select): the on-screen controls leave the picture to the pointer.
void set_menu_context(bool menu) noexcept;
// The game shows its title: a tap anywhere starts it.
void set_title_screen(bool title) noexcept;
// Nebula's menu is open: a finger is its mouse (native_game_input), so a swipe is no wheel.
void set_direct_touch(bool direct) noexcept;
// A mod's first-person look holds the mouse (any thread; the window's thread applies it at its next pump): the cursor
// hidden and kept still, its moves into InputState::mouse_dx/dy. Given up while the window is not in front.
void set_mouse_look(bool hold) noexcept;
// Player `player`'s rumble (0 to 3; 1: co-star mode's) on the gamepad with this SDL id (0: none), its heavy and its light
// motor at 0..1. Any thread: SDL's thread applies it. A gamepad more players name runs at the strongest.
void rumble(std::size_t player, std::uint32_t pad_id, float low, float high) noexcept;
// The light a mod chose for player `player`'s gamepad with this SDL id; 0: none, and the gamepad's own light comes back.
// Any thread, as rumble.
void pad_light(std::size_t player, std::uint32_t pad_id, const std::array<std::uint8_t, 3>& rgb) noexcept;


}  // namespace galaxy::sdl
