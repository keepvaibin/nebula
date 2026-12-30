// The host's controls as the game's input (runtime/src/input/host_input.cpp): pointer sources, window keys,
// binding capture, controllers attached, button icons, vibration.
#pragma once

#include "galaxy/controller_roster.h"
#include "galaxy/host_pointer_events.h"
#include "galaxy/input_bindings.h"
#include "galaxy/native_input.h"
#include "galaxy/input/window_keys.h"
#include "galaxy/wiimote_speaker.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <set>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace galaxy::host {

struct HostPointerState {
    bool window_focused = false;
    bool inside_client = false;
    bool absolute_valid = false;
    bool left_button = false;
    bool right_button = false;
    int client_x = 0;
    int client_y = 0;
    int client_width = 0;
    int client_height = 0;
    std::uint64_t absolute_sequence = 0;
    // The game window (HWND), to tell whether a click lands on it.
    std::uintptr_t debug_window = 0;
    float fraction_x = 0.0f;  // a pen's place past the whole pixel (host_pointer_events.h)
    float fraction_y = 0.0f;
};

using HostPointerProvider = HostPointerState (*)() noexcept;
using HostPointerTransitionProvider = HostPointerTransitionPoll (*)(
    std::uint64_t after_sequence) noexcept;
using NativeKeyboardCaptureProvider = bool (*)() noexcept;
using NativeSettingsVisibleProvider = bool (*)() noexcept;
using NativeSettingsKeySink = void (*)(std::uintptr_t virtual_key) noexcept;

void install_host_pointer_provider(HostPointerProvider provider) noexcept;
void install_host_pointer_transition_provider(
    HostPointerTransitionProvider provider) noexcept;
// The settings overlay owns window-key navigation; while it is visible,
// polled keyboard state is not forwarded to the game. Null disables capture.
void install_native_keyboard_capture_provider(
    NativeKeyboardCaptureProvider provider) noexcept;
[[nodiscard]] bool native_keyboard_capture_active() noexcept;
// Controller access to the settings overlay (galaxy/native_settings_pad.h):
// the overlay's visibility and a sink that delivers its keys to the window
// thread. Null disables the controller chord.
void install_native_settings_pad_hooks(
    NativeSettingsVisibleProvider visible,
    NativeSettingsKeySink sink) noexcept;
void publish_native_window_key_press(std::uint32_t key) noexcept;
void clear_native_window_key_presses() noexcept;
// Window-thread key level (down on WM_KEYDOWN, up on WM_KEYUP); cleared with
// the press latch.
void publish_native_window_key_state(std::uint32_t key, bool down) noexcept;
// One window key event, including its native scan identity. Call before discarding the message payload.
void publish_native_window_key_event(std::uint32_t key, std::uintptr_t message_bits,
                                    bool down, bool repeat, bool injected);
// Whether the window message for `key` / the latest mouse move or button came
// from SendInput (a controller mapper such as Steam's desktop layout) instead
// of a device. In auto input mode with a controller attached such input is
// ignored so the controller is not read twice.
void publish_native_window_input_origin(std::uint32_t key, bool injected) noexcept;
void publish_native_pointer_input_origin(bool button, bool injected) noexcept;
[[nodiscard]] bool native_window_key_injected(std::uint32_t key) noexcept;
[[nodiscard]] bool native_pointer_input_injected(bool button) noexcept;

// Binding capture for the overlay's CONTROLS page. While armed, the controller
// of `scheme` (and `slot`, kKeyboardSlot: any of the family) is read in every input
// mode, never reaches the overlay's pad navigation, and the first new press
// (button, stick direction past 0.6, trigger past 0.5) is stored; the overlay
// is told through its key sink with kBindingCaptureKey and collects it with
// take_controller_binding_capture.
inline constexpr std::uintptr_t kBindingCaptureKey = 0xE8u;
void arm_controller_binding_capture(input::ControlScheme scheme, std::uint32_t slot = input::kKeyboardSlot) noexcept;
void cancel_controller_binding_capture() noexcept;
[[nodiscard]] std::optional<input::InputSource> take_controller_binding_capture() noexcept;

// The controllers attached now by model name: XInput pads and HID controllers
// (Switch, PlayStation, Steam). The input polls keep it current while
// controllers are polled; otherwise XInput is probed at most once a second.
std::size_t connected_controllers(std::span<input::ControllerInfo> out) noexcept;
// The device that last gave input, a controller or the keyboard and mouse.
[[nodiscard]] std::optional<input::DeviceKey> last_input_device() noexcept;
// The game's button icons now (ButtonIcons setting, the controller last used and its bindings); `menu`: a menu shows.
[[nodiscard]] input::ButtonIconSpec button_icons(bool menu) noexcept;
// The style the Auto setting shows now (the controller in use; the game's before it first asks).
[[nodiscard]] input::ButtonIconStyle button_icons_auto_style() noexcept;
// A3.4: the controller in use makes the Wii Remote's gestures (a shake to spin; in a tilt section, a tilt to steer) by
// its own motion (controls/live_controls_engine.h LiveControlsResult::gestures_by_motion), so the game's pictures of
// those gestures teach what this player does (NebulaButtonIcons::wii_remote). Written by the host's input poll with each
// sample, read by the game's icons.
inline std::atomic<bool> g_gestures_by_motion{false};
// A person typed or clicked (overlay keys included).
void note_keyboard_input() noexcept;
// The key (virtual-key code) is one the keyboard's bindings give the game's HOME (its letter places read on the
// keyboard in use): the HOME Menu closes with the key that opened it.
[[nodiscard]] bool key_opens_home(std::uintptr_t virtual_key) noexcept;
// What the keyboard in use prints on the key a Key or KeyPosition binding names (input::printed_key_name writes it for a
// menu): the layout's character for a letter or punctuation key, 0 for a key with a name of its own or where the host
// cannot ask the layout (iOS).
[[nodiscard]] char16_t key_character(input::InputSource source) noexcept;
// The system lists a keyboard or a mouse.
[[nodiscard]] bool keyboard_or_mouse_attached() noexcept;
// The system lists a mouse (a keyboard alone is none).
[[nodiscard]] bool mouse_attached() noexcept;
// The phone's on-screen controls: the editor where they are arranged (the settings menu shows its words and answers
// while touch_arranging() is true: from arrange_touch_controls until it is saved, cancelled or the phone's Back cancels
// it), and what the input mode says of them.
void arrange_touch_controls() noexcept;
[[nodiscard]] bool touch_arranging() noexcept;
void finish_arranging_touch_controls(bool save) noexcept;
void reset_arranged_touch_controls() noexcept;
void input_mode_changed() noexcept;
// The on-screen controls' settings for the screen as it is now (each size and turn of a screen has its own size). size: in
// percent, 0: what the game gives this screen.
struct TouchControlsSettings {
    unsigned size = 0;
    unsigned opacity = 60;
    bool vibration = true;
};
[[nodiscard]] bool touch_controls_present() noexcept;
[[nodiscard]] TouchControlsSettings touch_controls_settings() noexcept;
void set_touch_controls_settings(const TouchControlsSettings& settings) noexcept;
void reset_touch_controls_places() noexcept;
// The window's width in density-independent units (96 to the inch on a desktop, 160 on a phone), for what must stay
// readable by its real size.
[[nodiscard]] unsigned window_width_dp() noexcept;
// NEBULA_OPTION_TOUCH_POINTER and NEBULA_CONTEXT_TOUCH_TARGET.
[[nodiscard]] unsigned touch_pointer_state() noexcept;
void note_touch_target(std::uint32_t circle) noexcept;
// A finger landing at x, y (window pixels) lands on something the pointer grabs.
[[nodiscard]] bool touch_target_at(float x, float y) noexcept;
// The finger on a touch screen as Nebula's menus take it (NebulaMenuFinger): the picture from -1 to 1 each way, left
// and top -1, as the pointer's. `touch` counts the touches (a new value: a finger came down); `moved`: it went past the
// display's touch slop since then (a drag, never a tap). x, y where it is or was lifted; vx, vy its speed as it was
// lifted, in the same units a second. False while a mouse moved last or no finger has touched.
struct MenuFinger {
    std::uint32_t touch = 0;
    bool down = false;
    bool moved = false;
    float x = 0.0f;
    float y = 0.0f;
    float land_x = 0.0f;
    float land_y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
};
[[nodiscard]] bool menu_finger(MenuFinger& out) noexcept;
// For the pointer drawn at the picture's moment (G2.6): the window's cursor now as the pointer (-1..1 across the picture),
// false when it is off the picture or the window; and the gyro turns the controllers have reported since the controls
// last took them, in the pointer's units as they reach it (live_controls_engine.cpp adds them as it would).
[[nodiscard]] bool present_cursor(float& x, float& y) noexcept;
[[nodiscard]] bool present_gyro(float& x, float& y) noexcept;
// NEBULA_CONTEXT_CORNER_BUTTONS: the game's own buttons in the screen's top corners reach `foot` (0..4095) down the
// picture this frame. corner_buttons_foot: their lowest edge in window pixels, -1 while there are none.
void note_corner_buttons(std::uint32_t foot) noexcept;
[[nodiscard]] float corner_buttons_foot() noexcept;
// The chosen input mode has nothing to play with (input_missing): the game shows its message, and Enter opens the
// settings menu as F1 does.
void set_input_missing_shown(bool shown) noexcept;
[[nodiscard]] bool input_missing_shown() noexcept;
// SDL hosts: the player took up a real Wii Remote, or let it go. A phone's on-screen controls step aside for it, as
// for a controller.
void real_wiimote_taken(bool taken) noexcept;
// A real Wii Remote as the settings show it (wiimote_hid.cpp; never connected where a host has none).
struct WiiRemoteState {
    bool connected = false;
    bool nunchuk = false;
    bool has_motion_plus = false;
    bool motion_plus = false;  // on: the motion pointer mode points with it
};
[[nodiscard]] WiiRemoteState wii_remote_state() noexcept;

// The live controls (bindings, keyboard and mouse, controllers, the scripted and replayed test input) as player 1's
// input at game frame `current_frame`. `star_pointer_mode` (-1 none) and `tilt_section` (0 none, 1 Star Ball, 2 Ray) come
// from the game: the control mapping's menu or play context and the tilt steering.
[[nodiscard]] galaxy::input::PlayerInput native_game_input(
    std::uint64_t current_frame,
    std::int32_t star_pointer_mode,
    std::uint8_t tilt_section);
// Player 2 (co-star mode, input/co_star.h), as of the last native_game_input: who plays it, and its input while somebody
// does (`input` is left alone with Nobody).
enum class PlayerTwo : std::uint8_t { Nobody, Controller, Mouse };
[[nodiscard]] PlayerTwo native_game_co_star(galaxy::input::PlayerInput* input) noexcept;
// Nobody plays player 2 from now: player 1 is a real Wii Remote, whose samples read no controls.
void rest_native_game_co_star() noexcept;
// The game's rumble strength (0-255) to the controller in use, held off in menus (the HOME Menu, pause, error). Renew it with every
// input sample: a motor whose state goes stale stops.
void native_game_rumble(std::uint8_t strength, std::int32_t star_pointer_mode) noexcept;

}  // namespace galaxy::host
