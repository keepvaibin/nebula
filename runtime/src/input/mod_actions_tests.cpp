// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Mods' input actions (mod_actions.h): a key option's defaults by device. A keyboard key or mouse button, a game control
// or a chord of them, both, and the player's binding taking over from them.
#include "galaxy/input/mod_actions.h"
#include "galaxy/input/window_keys.h"
#include "galaxy/virtual_keys.h"

#include <cstdio>
#include <span>
#include <string>
#include <vector>

namespace {
int s_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

using namespace galaxy::input;
namespace actions = galaxy::input::mod_actions;

bool is(std::optional<InputSource> got, SourceKind kind, int code) {
    return got.has_value() && got->kind == kind && got->code == static_cast<std::uint8_t>(code);
}

// One controls sample with the keyboard read and no pad; the state of action `index` after it.
actions::State step(std::int32_t index, const KeyboardMouseLevels& levels, std::uint32_t game_held) {
    (void)actions::sample(false, true, levels, std::span<const actions::PadLevels>(), game_held);
    return actions::read(index);
}

// One sample: the game controls the game gets of `held` (GameGate).
std::uint32_t game_gets(std::uint32_t held) {
    const actions::GameGate gate = actions::sample(false, true, KeyboardMouseLevels{}, std::span<const actions::PadLevels>(), held);
    return (held & ~gate.hide) | gate.tap;
}

// A chord with Minus (the dev toolkit's Warper, Minus + Left): the game never sees it pause (MODQA-053).
void modifier_chords() {
    const std::uint32_t minus = game_input_bit(GameInput::Minus);
    const std::uint32_t left = game_input_bit(GameInput::DpadLeft);
    const std::uint32_t a = game_input_bit(GameInput::A);
    actions::Declared warper{"lumakit.dev", "warper", "Warper"};
    warper.chord = actions::parse_chord("minus+dpad_left", &warper.follows, &warper.chord_order);
    actions::declare({warper}, nullptr);
    const std::int32_t index = actions::find("lumakit.dev", "warper");
    (void)game_gets(0u);
    expect(game_gets(minus) == 0u, "Minus pressed for a chord: the game does not get it yet");
    expect(game_gets(minus | left) == 0u && actions::read(index).down, "the chord made: the Warper opens, the game gets neither");
    expect(game_gets(minus | left | a) == a, "a button of no chord goes to the game as always");
    expect(game_gets(minus) == 0u && game_gets(0u) == 0u && game_gets(0u) == 0u, "let go after the chord: the game never sees Minus");
    // Minus alone: a press for the game when let go, held kTapSamples samples.
    expect(game_gets(minus) == 0u, "Minus pressed alone: held back");
    std::uint32_t seen = 0u;
    unsigned down = 0u;
    for (int i = 0; i < 4; ++i) {
        const std::uint32_t got = game_gets(0u);
        seen |= got;
        down += (got & minus) != 0u ? 1u : 0u;
    }
    expect(seen == minus && down == actions::kTapSamples, "let go with no chord: the game gets Minus, a press of two samples");
    // Left alone is the game's.
    expect(game_gets(left) == left && game_gets(0u) == 0u, "Left without Minus is the game's");
    // The player bound the action: its chord is not in effect, and Minus is the game's at once.
    expect(actions::bind(ControlScheme::Keyboard, "lumakit.dev", "warper", TargetBindings{*parse_input_source(ControlScheme::Keyboard, "F7")}),
           "the Warper bound to F7");
    expect(game_gets(minus) == minus && game_gets(0u) == 0u, "with the action bound, Minus is the game's as it is pressed");
    expect(actions::bind(ControlScheme::Keyboard, "lumakit.dev", "warper", TargetBindings{}), "unbound");
}

// A default of one control (the Dev Toolkit's "z" and "dpad_up") reaches its action and stays the game's: with it kept back,
// Mario could not crouch while the Dev Toolkit was on. A chord of two beside it is still kept from the game.
void one_control_stays_the_games() {
    const std::uint32_t z = game_input_bit(GameInput::Z), up = game_input_bit(GameInput::DpadUp), minus = game_input_bit(GameInput::Minus),
                        left = game_input_bit(GameInput::DpadLeft);
    const auto of = [](const char* id, const char* chord) {
        actions::Declared one{"lumakit.dev", id, id};
        one.chord = actions::parse_chord(chord, &one.follows, &one.chord_order);
        return one;
    };
    actions::declare({of("bm_modifier", "z"), of("fc_forward", "dpad_up"), of("warper", "minus+dpad_left")}, nullptr);
    const std::int32_t modifier = actions::find("lumakit.dev", "bm_modifier"), forward = actions::find("lumakit.dev", "fc_forward"),
                       warper = actions::find("lumakit.dev", "warper");
    (void)game_gets(0u);
    for (int i = 0; i < 4; ++i) {
        expect(game_gets(z) == z && actions::read(modifier).down, "Z held for a mod's one-button default: the game has it at every sample (crouch)");
    }
    expect(game_gets(0u) == 0u && game_gets(0u) == 0u, "Z let go: no press comes after it");
    expect(game_gets(z | up) == (z | up) && actions::read(modifier).down && actions::read(forward).down, "two one-button defaults held together are no chord");
    (void)game_gets(0u);
    expect(game_gets(z | minus) == z, "beside them Minus is still held back for its chord");
    expect(game_gets(z | minus | left) == z && actions::read(warper).down, "and the chord made is kept from the game, Z is not");
    (void)game_gets(0u);
    (void)game_gets(0u);
}
}  // namespace

int main() {
    modifier_chords();
    one_control_stays_the_games();
    // The keyboard's names in luma.json, as the validator takes them.
    expect(is(actions::parse_key_default("key:f5"), SourceKind::Key, VK_F5), "key:f5 is F5");
    expect(is(actions::parse_key_default("key:f12"), SourceKind::Key, VK_F1 + 11), "key:f12 is F12");
    expect(is(actions::parse_key_default("key:kp_0"), SourceKind::Key, VK_NUMPAD0), "key:kp_0 is the keypad's 0");
    expect(is(actions::parse_key_default("key:w"), SourceKind::KeyPosition, 'W'), "key:w is the W place");
    expect(is(actions::parse_key_default("key:4"), SourceKind::Key, '4'), "key:4 is the 4 key");
    expect(is(actions::parse_key_default("mouse:middle"), SourceKind::Mouse, 2), "mouse:middle is the middle button");
    expect(actions::parse_key_default("key:bracket_left").has_value(), "key:bracket_left is a key");
    expect(actions::parse_key_default("key:apostrophe").has_value(), "key:apostrophe is a key");
    for (const char* bad : {"key:f13", "key:f0", "key:ctrl", "key:F5", "key:", "mouse:wheel", "f5", "a", "key:vk74", "key:num1"}) {
        expect(!actions::parse_key_default(bad).has_value(), bad);
    }

    // Game controls and chords.
    GameInput first = GameInput::Home;
    expect(actions::parse_chord("minus+dpad_up", &first) ==
               (game_input_bit(GameInput::Minus) | game_input_bit(GameInput::DpadUp)) && first == GameInput::Minus,
           "minus+dpad_up is a chord of two, Minus first");
    expect(actions::parse_chord("z", &first) == game_input_bit(GameInput::Z) && first == GameInput::Z, "z is one control");
    std::vector<GameInput> order;
    expect(actions::parse_chord("minus+plus", nullptr, &order) != 0u && order == std::vector<GameInput>{GameInput::Minus, GameInput::Plus},
           "a chord's controls are kept in the order given");
    expect(actions::chord_controls(game_input_bit(GameInput::Minus) | game_input_bit(GameInput::Plus), order) == order,
           "and shown in it");
    expect(actions::chord_controls(game_input_bit(GameInput::Minus) | game_input_bit(GameInput::Plus), {}) ==
               std::vector<GameInput>{GameInput::Plus, GameInput::Minus},
           "a chord without its order: GameInput's");
    expect(std::string(actions::chord_control_name(GameInput::Plus)) == "Plus" &&
               std::string(actions::chord_control_name(GameInput::Minus)) == "Minus" &&
               std::string(actions::chord_control_name(GameInput::Z)) == "Z",
           "Plus and Minus are named, not signs");
    expect(actions::parse_chord("a+b+z", nullptr) != 0u, "a chord of three");
    for (const char* bad : {"a+a", "a+b+c+z", "a+", "+a", "", "key:f5", "f5", "a+b+c+z+one"}) {
        expect(actions::parse_chord(bad, nullptr) == 0u, bad);
    }

    // One action with both defaults (F5 on the keyboard, Minus + Plus held anywhere), one with a key only.
    actions::Declared both{"freecam.kit", "freecam", "Freecam"};
    both.key = *actions::parse_key_default("key:f5");
    both.chord = actions::parse_chord("minus+plus", &both.follows, &both.chord_order);
    actions::Declared key_only{"freecam.kit", "fly-up", "Up"};
    key_only.key = *actions::parse_key_default("key:space");
    std::vector<actions::Declared> list{both, key_only};
    actions::declare(std::move(list), nullptr);
    const std::int32_t freecam = actions::find("freecam.kit", "freecam");
    const std::int32_t up = actions::find("freecam.kit", "fly-up");
    expect(freecam == 0 && up == 1, "both are declared");

    KeyboardMouseLevels none;
    KeyboardMouseLevels f5;
    f5.set_key(VK_F5, true);
    KeyboardMouseLevels space;
    space.set_key(VK_SPACE, true);
    const std::uint32_t minus = game_input_bit(GameInput::Minus);
    const std::uint32_t chord = minus | game_input_bit(GameInput::Plus);

    actions::State s = step(freecam, none, 0u);
    expect(!s.down && !s.bound, "nothing held: up");
    s = step(freecam, f5, 0u);
    expect(s.down && s.pressed && !s.bound, "F5 presses it by default");
    s = step(freecam, none, 0u);
    expect(!s.down && s.released, "F5 let go releases it");
    s = step(freecam, none, minus);
    expect(!s.down, "half the chord does nothing");
    s = step(freecam, none, chord);
    expect(s.down && s.pressed, "Minus + Plus held press it by default");
    s = step(freecam, none, 0u);
    expect(actions::read(up).down == false, "the key-only action is up");
    (void)step(up, none, chord);
    expect(!actions::read(up).down, "game controls never press a key-only action");
    expect(step(up, space, 0u).down, "Space presses the key-only action");

    // The player binds G on the keyboard: F5 and the chord are its defaults no more, G is.
    TargetBindings g{};
    g[0] = InputSource{SourceKind::Key, static_cast<std::uint8_t>('G')};
    expect(actions::bind(ControlScheme::Keyboard, "freecam.kit", "freecam", g), "G binds");
    (void)step(freecam, none, 0u);
    s = step(freecam, f5, 0u);
    expect(!s.down && s.bound, "bound to G, F5 does nothing");
    s = step(freecam, none, chord);
    expect(!s.down, "bound, the chord does nothing");
    KeyboardMouseLevels gk;
    gk.set_key('G', true);
    expect(step(freecam, gk, 0u).down, "G presses it");
    // Back to its defaults.
    expect(actions::bind(ControlScheme::Keyboard, "freecam.kit", "freecam", TargetBindings{}), "unbinds");
    (void)step(freecam, none, 0u);
    expect(step(freecam, f5, 0u).down, "unbound, F5 again");

    // Controls lists the defaults.
    const std::vector<actions::Listed> listed = actions::list(ControlScheme::Keyboard);
    expect(listed.size() == 2u && listed[0].chord == chord && listed[0].key == both.key && listed[1].chord == 0u,
           "Controls sees each default");

    // A panel's keycap for an action (MODQA-023): the keyboard's key on the keyboard, the pad's chord on a pad, and on a
    // pad with no chord the keyboard's key, never nothing (the id would show).
    expect(actions::shown_keys(ControlScheme::Xbox, "freecam.kit", "fly-up") ==
               format_input_source(ControlScheme::Keyboard, key_only.key),
           "a keyboard-only action on a pad shows its keyboard key");
    expect(!actions::shown_keys(ControlScheme::Xbox, "freecam.kit", "freecam").empty() &&
               actions::shown_keys(ControlScheme::Xbox, "freecam.kit", "freecam") !=
                   format_input_source(ControlScheme::Keyboard, both.key),
           "an action with a pad chord shows the chord on a pad");
    expect(actions::shown_keys(ControlScheme::Xbox, "freecam.kit", "freecam") == "Minus+Plus",
           "a pad chord's keycap names its controls in luma.json's order (MODQA-007: it was \"++-\")");
    expect(actions::shown_keys(ControlScheme::Keyboard, "freecam.kit", "nothing").empty(), "an unknown action shows nothing");

    // A mod action on F10 (or any key after a lone Alt): the menu bar's mode never takes the next key (MODQA-025).
    expect(window_keeps_key_menu(0xF100u, 0), "F10 or a lone Alt stays the game's");
    expect(window_keeps_key_menu(0xF102u, 'k'), "Alt with a letter stays the game's");
    expect(!window_keeps_key_menu(0xF100u, ' '), "Alt+Space opens the system menu");
    expect(!window_keeps_key_menu(0xF060u, 0), "Alt+F4 still closes the window");

    // A modpack member's actions, under its "<pack>+<member>" id (MODQA-034); an id of two '+' is none.
    actions::Declared member{"qa.pack+qa.hud", "wave", "Wave"};
    member.key = *actions::parse_key_default("key:g");
    actions::Declared odd{"a.b+c.d+e.f", "wave", "Wave"};
    odd.key = member.key;
    std::vector<actions::Declared> members{member, odd};
    actions::declare(std::move(members), nullptr);
    expect(actions::find("qa.pack+qa.hud", "wave") == 0 && actions::find("a.b+c.d+e.f", "wave") < 0,
           "a modpack member's action is declared under its pack's id and its own");
    expect(actions::apply_setting("modbind.keyboard.qa.pack+qa.hud/wave", "H") &&
               actions::shown_keys(ControlScheme::Keyboard, "qa.pack+qa.hud", "wave") == "H",
           "a binding saved for a modpack member's action is read back");

    if (s_failures != 0) {
        std::fprintf(stderr, "mod actions tests FAILED (%d)\n", s_failures);
        return 1;
    }
    std::puts("mod actions tests passed");
    return 0;
}
