// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's side of LumaCore's input services (docs/modding/reference/services/input.md): the providers of `input`, `input.inject` and
// `input.dev`, which every host registers (services-registry 1), and what the host feeds them. A host that samples no
// controls (the headless host) leaves every action up and every player's device NONE.
#pragma once

#include <luma_service_provider.h>
#include <nebula_game_api.h>

#include <array>
#include <cstdint>
#include <span>

namespace galaxy::luma_input {

// The providers, for luma_services::provide_all (game thread, once, before the first mod). `log` says what goes
// wrong outside any mod's call (an action left out when they are declared).
[[nodiscard]] std::span<const LumaServiceProvider* const> providers(void (*log)(const char*)) noexcept;

// Game thread, at each of the game's reads of `player`'s controller (svc_input_read), the sample made: recorded for
// `game` and `game_raw`, replaced by a mod's injection, held at rest while a text request is open. `device` is the
// player's LUMA_INPUT_DEVICE_*, `motor` whether the host drives a motor for it. No mod: one atomic load.
void game_read(std::uint32_t player, NebulaInputSample* sample, std::uint32_t device, bool motor) noexcept;
// Game thread, at the same read: the strongest rumble the mods ask on `player` now, 0 to 255 (0: none). The host
// drives the stronger of it and the game's.
[[nodiscard]] std::uint8_t mod_rumble(std::uint32_t player) noexcept;
// Game thread, as each game frame begins (svc_frame_begun): the look starts the frame from none, the rumbles count it.
void frame_begun() noexcept;

// ---- input 1.6: what a host with controllers publishes each game frame (input/co_star.h publish_players) -------

// A player's controller, as the host sees it.
struct Hardware {
    bool present = false;       // a controller: the fields below describe it
    char model[64] = {};        // UTF-8, ends in 0
    std::uint32_t icons = 0;    // LUMA_INPUT_ICONS_*
    std::uint32_t capabilities = 0;  // LUMA_INPUT_CAN_*
    std::int32_t battery = -1;  // percent; -1: unknown
    bool charging = false;
    bool wireless = false;
    bool gyro_valid = false, accel_valid = false, touch_surface = false, touch_down = false;
    float gyro[3] = {};         // rad/s
    float accel[3] = {};        // g
    float touch_x = 0.0f, touch_y = 0.0f;
};
// True once a mod asked for hardware or keys: a host publishes nothing before.
[[nodiscard]] bool hardware_wanted() noexcept;
// How many players have a controller of their own (input.seats): 1 to 4.
[[nodiscard]] std::uint32_t seats_wanted() noexcept;
void publish_hardware(std::uint32_t player, const Hardware& hardware) noexcept;
// The keys held, a bit each by virtual key; `heard` false (a menu, text, not in front) reads every key up.
void publish_keys(const std::array<std::uint64_t, 4>& keys, bool heard) noexcept;
// Nobody plays `player` any more (a seat without its controller): its reads end.
void player_gone(std::uint32_t player) noexcept;
struct LightChoice {
    bool set = false;
    std::uint8_t red = 0, green = 0, blue = 0;
};
[[nodiscard]] LightChoice light_choice(std::uint32_t player) noexcept;
struct SplitRumble {
    std::uint8_t low = 0, high = 0;       // 0..255, both 0: none
    float low_hz = 0.0f, high_hz = 0.0f;  // 0: the motor's own
};
[[nodiscard]] SplitRumble split_rumble(std::uint32_t player) noexcept;
// Game thread, at the mods' start (mod_plugins start_plugins), once the session's mods are recorded: every action of
// the mods it started with (their key options) is declared, so the CONTROLS page lists them whether or not a mod with
// code is on (MODQA-060). A later call does nothing. `log` says an action left out.
void declare_actions(void (*log)(const char*)) noexcept;
// The mouse for input 1.5 (mouse_state, mouse_wheel, capture_game_input), from the host at each game frame's start
// (game thread): the cursor in the picture's pixels and the picture's size (0: none known), the LUMA_INPUT_MOUSE_* held,
// whether the cursor is over the picture, the wheel's turn since the last frame in notches, whether the device has a
// mouse (once true it stays), whether Settings or the HOME menu is open (the buttons and wheel read 0, a capture lets go).
struct MouseFrame {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    std::uint32_t buttons = 0u;
    bool over = false;
    float wheel = 0.0f;
    bool present = false;
    bool menu_open = false;
};
void mouse_frame(const MouseFrame& frame) noexcept;

// What aims the main player's pointer (input 1.2 pointer_source), for the live controls at each sample (any thread):
// `source` a galaxy::input::PointerSource (None: the player's controls choose), `gyro_scale` the gyro's turn.
struct PointerChoice {
    std::uint8_t source = 0;
    float gyro_scale = 1.0f;
};
[[nodiscard]] PointerChoice pointer_choice() noexcept;
// The live controls, at each sample: what could aim the main player's pointer now (bits 1 << PointerSource).
void set_pointer_sources(std::uint32_t bits) noexcept;
// A mod's first-person look (input 1.4 look_mode), for the live controls at each sample: whether one is on.
struct LookChoice {
    bool on = false;
};
[[nodiscard]] LookChoice look_choice() noexcept;
// The live controls, at each sample while a look is on: the view's turn since the last sample (radians, yaw right and
// pitch up; the mod's scale is the service's), the LUMA_INPUT_DEVICE_* that turned it (0: none), whether the look holds
// the controls now (in play, the window in front, no menu). The game's next read of player 1's controller takes it.
void look_sample(float yaw, float pitch, std::uint32_t device, bool holding) noexcept;
// The live controls, while a look is on: an extension's turn for game frame `frame` (radians, yaw right and pitch up;
// a test's "look" step). The frame's reads take it once, on top of the devices' turn, whether the look holds the
// controls or not, and the mod's scale is not applied: the view turns by what the step says.
void script_look(std::uint64_t frame, float yaw, float pitch) noexcept;

// Text entry. The host that has it says so once (a window host at its window's creation); without it text_request
// answers LUMA_E_ABSENT. The rest from the window's thread (any thread): text_open while a request is open, then each
// typed code point (the input method's results included) and each editing key; a lost keyboard focus cancels.
void set_text_entry_available(bool available) noexcept;
[[nodiscard]] bool text_open() noexcept;
void text_char(char32_t point) noexcept;
// A host that gets typed text as UTF-8 (SDL's text input): each code point of it, as text_char; text that is not UTF-8
// is dropped whole.
void text_utf8(const char* text) noexcept;
enum class TextKey : std::uint8_t { Enter, Escape, Backspace, Delete, Left, Right, Home, End };
void text_key(TextKey key) noexcept;
void text_focus_lost() noexcept;

}  // namespace galaxy::luma_input
