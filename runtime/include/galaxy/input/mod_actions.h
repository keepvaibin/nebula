// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Mods' input actions (docs/modding/reference/services/input.md): each `key` option of a running mod's luma.json is an action. It
// has its defaults until the player binds it in Controls: a key or mouse button on the keyboard, and a game control or
// a chord of game controls held together on any device (either or both). Its own bindings, per scheme, are kept in
// runtime_settings.ini as `modbind.<scheme>.<mod id>/<action id>=<sources>` lines (the same source text as `bind.`),
// read and written whole with the rest of the settings, kept while the mod is off or gone.
//
// Threads: `declare` runs on the game thread before the first mod starts; `sample` on the thread that samples the
// controls, once a game frame (the game's own read of its pad, native_game_input); `read` on the game thread.

#include "galaxy/input_bindings.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::input::mod_actions {

// The most actions one mod has (luma_input.h LUMA_INPUT_ACTIONS_MOST) and in all.
inline constexpr std::size_t kPerModMost = 64u;
inline constexpr std::size_t kMost = 1024u;

struct Declared {
    std::string mod_id;
    std::string id;           // the key option's key
    std::string name;         // what Controls shows, in the player's language as the Mods page reads it
    GameInput follows{};      // its first default game control (A when it has none): the binding rules of its target
    std::uint32_t chord = 0u; // its default game controls (GameInput bits), down while all are held; 0: none
    InputSource key{};        // its keyboard default (a key or mouse button); empty: none
    std::vector<GameInput> chord_order;  // the chord's controls in the order luma.json gives them ("minus+plus")
};

// A key option's keyboard default, `key:<key>` or `mouse:<button>` in luma.json's names (the validator's DESKTOP_KEYS,
// f1 to f12, a to z, 0 to 9; left, right, middle, x1, x2). A letter is the key at its place on a US keyboard (Z on a
// French one for `key:w`), as the game's own W A S D. Empty optional: no such name.
[[nodiscard]] std::optional<InputSource> parse_key_default(std::string_view text);
// A key option's game-control default: one control or 2 to 3 joined by '+', each once. Its GameInput bits, with the
// first in `first` and all in their order in `order`; 0: not one.
[[nodiscard]] std::uint32_t parse_chord(std::string_view text, GameInput* first, std::vector<GameInput>* order = nullptr);
// A chord's controls as shown: in `order` when that names exactly the chord's controls, else in GameInput order.
[[nodiscard]] std::vector<GameInput> chord_controls(std::uint32_t chord, const std::vector<GameInput>& order);
// A control's name in a chord: Plus and Minus by name (MODQA-007: their signs, "+" and "-", read as the chord's
// joiner: "Minus+Plus" was "++-"), the others as game_input_label names them.
[[nodiscard]] const char* chord_control_name(GameInput control) noexcept;

// The session's actions, in the Mods list's order; replaces what was declared. Past kPerModMost for one mod or kMost
// in all, the rest are left out and named in the log (the validator keeps a mod to 64 options).
void declare(std::vector<Declared> actions, void (*log)(const char*));

// What Controls lists: every declared action, and its bindings for `scheme`.
struct Listed {
    std::string mod_id;
    std::string id;
    std::string name;
    GameInput follows{};
    TargetBindings bindings{};  // empty: its defaults on this scheme
    std::uint32_t chord = 0u;
    InputSource key{};
    std::vector<GameInput> chord_order;
};
[[nodiscard]] std::vector<Listed> list(ControlScheme scheme);

// A mod's action as the player presses it on `scheme` (a panel's keycap, ui's action: items): its binding there, else its
// default there (the keyboard's key, a pad's chord as "Minus+Plus", in the order luma.json gives). An action with nothing on that scheme (a keyboard
// key only, while a pad is in use) gives its keyboard binding or key. Empty: the action is unknown, or has no input at
// all (MODQA-023).
[[nodiscard]] std::string shown_keys(ControlScheme scheme, std::string_view mod_id, std::string_view id);
// Sets one action's bindings for a scheme (empty: back to its game control). False: no such action, or a source
// binding_source_allowed refuses for its default's target.
bool bind(ControlScheme scheme, std::string_view mod_id, std::string_view id, const TargetBindings& bindings);

// runtime_settings.ini: true when `key` is a `modbind.` line (then taken, whatever the value); the lines to write.
bool apply_setting(std::string_view key, std::string_view value);
[[nodiscard]] std::string format_settings();

// One controls sample: the keyboard (when the game reads it), the connected pads, and the game controls as the
// player's bindings and the extensions' input made them (`game_held`: GameInput bits).
struct PadLevels {
    ControlScheme scheme{};
    PadSample sample{};
};
// True when any action is declared (the sampler's one check with no mod).
[[nodiscard]] bool any() noexcept;
// What the game gets of the game controls the actions' chords use (MODQA-053: Minus+Left for the Warper also paused
// the game). Only chords in effect count (an action the player has bound on no device). Minus, Plus and HOME, which the
// game acts on once when pressed (its menus), are modifiers when a chord uses them: hidden from the game while held,
// and if no chord was made while they were, given to the game as a press when let go (kTapSamples samples down, then
// up). A chord's other controls are hidden from the game from the sample the chord is made until each is let go.
// `hide`: GameInput bits the game does not get this sample; `tap`: those it gets down although they are up.
struct GameGate {
    std::uint32_t hide = 0u;
    std::uint32_t tap = 0u;
};
inline constexpr std::uint8_t kTapSamples = 2u;
[[nodiscard]] constexpr std::uint32_t modifier_controls() noexcept {
    return game_input_bit(GameInput::Plus) | game_input_bit(GameInput::Minus) | game_input_bit(GameInput::Home);
}
// `host_menu`: a menu of the host is open, and every action reads up (its presses wait for the menu to close); the
// game gets its controls as they are. Returns what the game gets of them (GameGate).
GameGate sample(bool host_menu, bool keyboard, const KeyboardMouseLevels& levels,
                std::span<const PadLevels> pads, std::uint32_t game_held);

// The game thread's view. `index` is the action's place in the declared list (luma_input.cpp's handle).
struct State {
    bool down = false;
    bool pressed = false;
    bool released = false;
    bool bound = false;
    float value = 0.0f;
    std::uint64_t frames = 0;
};
// The action of `mod_id` named `id`: its index, or -1.
[[nodiscard]] std::int32_t find(std::string_view mod_id, std::string_view id);
[[nodiscard]] std::string_view owner(std::int32_t index);
// This game frame's state of action `index`. The first read after a new sample takes it for every action (its presses
// and releases since the last take), so every read until the next sample agrees.
[[nodiscard]] State read(std::int32_t index);

}  // namespace galaxy::input::mod_actions
