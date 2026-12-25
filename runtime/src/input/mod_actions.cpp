// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Mods' input actions (mod_actions.h, docs/modding/reference/services/input.md).
#include "galaxy/input/mod_actions.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace galaxy::input::mod_actions {
namespace {

constexpr std::string_view kPrefix = "modbind.";

struct Action {
    Declared declared;
    // What the sampler last saw, and what happened since the game thread last took it.
    bool down = false;
    float value = 0.0f;
    std::uint32_t presses = 0;
    std::uint32_t releases = 0;
    std::uint64_t frames = 0;  // samples (game frames) it has been down
    // The game thread's view (take).
    State seen;
};

std::mutex g_lock;  // the actions, the bindings and the samples
std::vector<Action> g_actions;
std::atomic<bool> g_any{false};  // g_actions is not empty
std::uint64_t g_sampled = 0;       // samples taken (0: none)
// The game's view of the chords' controls (GameGate), GameInput bits: modifiers held and hidden, those of them a chord
// was made with while held, other controls of a made chord hidden until let go, the last sample's controls, and the
// samples each modifier's press still has.
struct Gate {
    std::uint32_t pending = 0u;
    std::uint32_t made = 0u;
    std::uint32_t latched = 0u;
    std::uint32_t before = 0u;
    std::array<std::uint8_t, kGameInputCount> taps{};
};
Gate g_gate;
std::uint64_t g_taken = 0;         // g_sampled when the game thread's view was taken
// Bindings by "<scheme id>|<mod id>/<action id>", kept for actions not declared this session (a mod off or gone).
std::map<std::string, TargetBindings> g_bindings;

std::string binding_key(ControlScheme scheme, std::string_view mod_id, std::string_view id) {
    std::string key = control_scheme_id(scheme);
    key += '|';
    key += mod_id;
    key += '/';
    key += id;
    return key;
}

const TargetBindings* bindings_of(ControlScheme scheme, const Declared& action) {
    const auto it = g_bindings.find(binding_key(scheme, action.mod_id, action.id));
    if (it == g_bindings.end()) return nullptr;
    for (const InputSource& source : it->second) {
        if (!source.empty()) return &it->second;
    }
    return nullptr;
}

// An action id or a mod id as a settings key holds: the id rules (a-z 0-9 . _ -) keep '=' '/' '|' and spaces out.
bool plain(std::string_view text) {
    if (text.empty() || text.size() > 64u) return false;
    for (const char c : text) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

// A mod's id as a settings key holds it: plain, or a modpack member's "<pack>+<member>" of two plain parts ('+' is
// neither '=' nor '/', which the key splits at).
bool plain_mod(std::string_view text) {
    const std::size_t plus = text.find('+');
    return plus == std::string_view::npos ? plain(text) : plain(text.substr(0, plus)) && plain(text.substr(plus + 1u));
}

}  // namespace

std::optional<InputSource> parse_key_default(std::string_view text) {
    if (text.starts_with("mouse:")) {
        static constexpr std::string_view kButtons[] = {"left", "right", "middle", "x1", "x2"};
        for (std::size_t i = 0; i < std::size(kButtons); ++i) {
            if (text.substr(6u) == kButtons[i]) return InputSource{SourceKind::Mouse, static_cast<std::uint8_t>(i)};
        }
        return std::nullopt;
    }
    if (!text.starts_with("key:")) return std::nullopt;
    const std::string_view name = text.substr(4u);
    if (name.size() == 1u && name[0] >= 'a' && name[0] <= 'z') {
        return InputSource{SourceKind::KeyPosition, static_cast<std::uint8_t>(name[0] - 'a' + 'A')};
    }
    // luma.json's names (luma-validate DESKTOP_KEYS) and the host's (input_bindings.cpp kNamedKeys) where they differ.
    static constexpr std::pair<std::string_view, std::string_view> kNames[] = {
        {"space", "Space"}, {"lshift", "LShift"}, {"rshift", "RShift"}, {"lctrl", "LCtrl"}, {"rctrl", "RCtrl"},
        {"lalt", "LAlt"}, {"ralt", "RAlt"}, {"tab", "Tab"}, {"grave", "Grave"}, {"enter", "Enter"},
        {"backspace", "Backspace"}, {"escape", "Escape"}, {"bracket_left", "LBracket"}, {"bracket_right", "RBracket"},
        {"period", "Period"}, {"comma", "Comma"}, {"minus", "Minus"}, {"equals", "Equals"}, {"slash", "Slash"},
        {"backslash", "Backslash"}, {"semicolon", "Semicolon"}, {"apostrophe", "Quote"}, {"up", "Up"}, {"down", "Down"},
        {"left", "Left"}, {"right", "Right"}, {"home", "Home"}, {"end", "End"}, {"page_up", "PageUp"},
        {"page_down", "PageDown"}, {"insert", "Insert"}, {"delete", "Delete"}, {"kp_0", "Num0"}, {"kp_1", "Num1"},
        {"kp_2", "Num2"}, {"kp_3", "Num3"}, {"kp_4", "Num4"}, {"kp_5", "Num5"}, {"kp_6", "Num6"}, {"kp_7", "Num7"},
        {"kp_8", "Num8"}, {"kp_9", "Num9"}, {"kp_plus", "NumAdd"}, {"kp_minus", "NumSub"}, {"kp_enter", "Enter"},
        {"kp_period", "NumDecimal"},
        {"0", "0"}, {"1", "1"}, {"2", "2"}, {"3", "3"}, {"4", "4"}, {"5", "5"}, {"6", "6"}, {"7", "7"}, {"8", "8"},
        {"9", "9"}, {"f1", "F1"}, {"f2", "F2"}, {"f3", "F3"}, {"f4", "F4"}, {"f5", "F5"}, {"f6", "F6"}, {"f7", "F7"},
        {"f8", "F8"}, {"f9", "F9"}, {"f10", "F10"}, {"f11", "F11"}, {"f12", "F12"},
    };
    for (const auto& [given, host] : kNames) {
        if (name == given) return parse_input_source(ControlScheme::Keyboard, host);
    }
    return std::nullopt;
}

std::uint32_t parse_chord(std::string_view text, GameInput* first, std::vector<GameInput>* order) {
    std::uint32_t bits = 0u;
    std::vector<GameInput> given;
    while (given.size() < 4u) {
        const std::size_t plus = text.find('+');
        const std::optional<GameInput> control = parse_game_input(text.substr(0u, plus));
        if (!control || (bits & game_input_bit(*control)) != 0u) return 0u;
        bits |= game_input_bit(*control);
        given.push_back(*control);
        if (plus == std::string_view::npos) break;
        text.remove_prefix(plus + 1u);
    }
    if (given.size() > 3u) return 0u;
    if (first != nullptr) *first = given.front();
    if (order != nullptr) *order = std::move(given);
    return bits;
}

std::vector<GameInput> chord_controls(std::uint32_t chord, const std::vector<GameInput>& order) {
    std::uint32_t named = 0u;
    for (const GameInput control : order) named |= game_input_bit(control);
    if (named == chord && order.size() == static_cast<std::size_t>(std::popcount(chord))) return order;
    std::vector<GameInput> controls;
    for (std::size_t i = 0; i < kGameInputCount; ++i) {
        const auto control = static_cast<GameInput>(i);
        if ((chord & game_input_bit(control)) != 0u) controls.push_back(control);
    }
    return controls;
}

const char* chord_control_name(GameInput control) noexcept {
    if (control == GameInput::Plus) return "Plus";
    if (control == GameInput::Minus) return "Minus";
    return game_input_label(control);
}

void declare(std::vector<Declared> actions, void (*log)(const char*)) {
    const std::lock_guard<std::mutex> lock(g_lock);
    g_actions.clear();
    g_gate = Gate{};
    std::map<std::string, std::size_t> per_mod;
    for (Declared& declared : actions) {
        std::size_t& count = per_mod[declared.mod_id];
        const bool twice = std::any_of(g_actions.begin(), g_actions.end(), [&](const Action& a) {
            return a.declared.mod_id == declared.mod_id && a.declared.id == declared.id;
        });
        if (twice || count >= kPerModMost || g_actions.size() >= kMost || !plain_mod(declared.mod_id) || !plain(declared.id)) {
            if (log != nullptr) {
                const std::string line = "input: " + declared.mod_id + "'s action " + declared.id + " is left out (" +
                                         (twice ? std::string("a second key option of that key")
                                          : count >= kPerModMost ? "more than 64 for one mod"
                                          : g_actions.size() >= kMost ? "more than 1024 in all" : "not an id") + ")";
                log(line.c_str());
            }
            continue;
        }
        count++;
        Action action;
        action.declared = std::move(declared);
        g_actions.push_back(std::move(action));
    }
    g_any.store(!g_actions.empty(), std::memory_order_release);
}

bool any() noexcept {
    return g_any.load(std::memory_order_acquire);
}

std::vector<Listed> list(ControlScheme scheme) {
    const std::lock_guard<std::mutex> lock(g_lock);
    std::vector<Listed> out;
    out.reserve(g_actions.size());
    for (const Action& action : g_actions) {
        Listed listed{action.declared.mod_id, action.declared.id, action.declared.name, action.declared.follows, {},
                      action.declared.chord, action.declared.key, action.declared.chord_order};
        if (const TargetBindings* bound = bindings_of(scheme, action.declared)) listed.bindings = *bound;
        out.push_back(std::move(listed));
    }
    return out;
}

std::string shown_keys(ControlScheme scheme, std::string_view mod_id, std::string_view id) {
    const auto shown_on = [mod_id, id](ControlScheme on) {
        std::string shown;
        for (const Listed& listed : list(on)) {
            if (listed.mod_id != mod_id || listed.id != id) continue;
            const auto bound = std::find_if(listed.bindings.begin(), listed.bindings.end(), [](const InputSource& s) { return !s.empty(); });
            if (bound != listed.bindings.end()) {
                shown = format_input_source(on, *bound);
            } else if (on == ControlScheme::Keyboard) {
                if (!listed.key.empty()) shown = format_input_source(on, listed.key);
            } else {
                for (const GameInput control : chord_controls(listed.chord, listed.chord_order)) {
                    if (!shown.empty()) shown += '+';
                    shown += chord_control_name(control);
                }
            }
            break;
        }
        constexpr std::string_view kPosition = "Position.";
        if (std::string_view(shown).starts_with(kPosition)) shown.erase(0u, kPosition.size());
        return shown;
    };
    std::string shown = shown_on(scheme);
    if (shown.empty() && scheme != ControlScheme::Keyboard) shown = shown_on(ControlScheme::Keyboard);
    return shown;
}

bool bind(ControlScheme scheme, std::string_view mod_id, std::string_view id, const TargetBindings& bindings) {
    const std::lock_guard<std::mutex> lock(g_lock);
    const auto it = std::find_if(g_actions.begin(), g_actions.end(), [&](const Action& a) {
        return a.declared.mod_id == mod_id && a.declared.id == id;
    });
    if (it == g_actions.end()) return false;
    for (const InputSource& source : bindings) {
        if (!source.empty() && !binding_source_allowed(scheme, it->declared.follows, source)) return false;
    }
    g_bindings[binding_key(scheme, mod_id, id)] = bindings;
    return true;
}

bool apply_setting(std::string_view key, std::string_view value) {
    if (!key.starts_with(kPrefix)) return false;
    // modbind.<scheme>.<mod id>/<action id>
    const std::string_view rest = key.substr(kPrefix.size());
    const std::size_t dot = rest.find('.');
    const std::size_t slash = rest.find('/');
    if (dot == std::string_view::npos || slash == std::string_view::npos || slash < dot) return true;
    const std::optional<ControlScheme> scheme = parse_control_scheme(rest.substr(0u, dot));
    const std::string_view mod_id = rest.substr(dot + 1u, slash - dot - 1u);
    const std::string_view id = rest.substr(slash + 1u);
    if (!scheme || !plain_mod(mod_id) || !plain(id)) return true;
    TargetBindings bindings{};
    // The game's own reader of a target's sources: an action's sources are a target's (any target allows the keys and
    // buttons; binding_source_allowed is checked again when the action is declared and bound).
    if (!parse_target_bindings(*scheme, value, bindings)) return true;
    const std::lock_guard<std::mutex> lock(g_lock);
    g_bindings[binding_key(*scheme, mod_id, id)] = bindings;
    return true;
}

std::string format_settings() {
    const std::lock_guard<std::mutex> lock(g_lock);
    std::string text;
    for (const auto& [key, bindings] : g_bindings) {
        const std::size_t bar = key.find('|');
        const std::optional<ControlScheme> scheme = parse_control_scheme(std::string_view(key).substr(0u, bar));
        if (!scheme) continue;
        const std::string sources = format_target_bindings(*scheme, bindings);
        text += std::string(kPrefix) + key.substr(0u, bar) + "." + key.substr(bar + 1u) + "=" + sources + "\n";
    }
    return text;
}

GameGate sample(bool host_menu, bool keyboard, const KeyboardMouseLevels& levels,
                std::span<const PadLevels> pads, std::uint32_t game_held) {
    const std::lock_guard<std::mutex> lock(g_lock);
    std::uint32_t members = 0u;
    std::array<std::uint32_t, kMost> chords{};
    std::size_t chord_count = 0;
    for (Action& action : g_actions) {
        float value = 0.0f;
        bool any_bound = false;
        if (keyboard) {
            if (const TargetBindings* bound = bindings_of(ControlScheme::Keyboard, action.declared)) {
                any_bound = true;
                for (const InputSource& source : *bound) value = std::max(value, keyboard_source_value(source, levels));
            } else if (!action.declared.key.empty()) {
                // Its keyboard default while the player has bound it no key.
                value = std::max(value, keyboard_source_value(action.declared.key, levels));
            }
        }
        for (const PadLevels& pad : pads) {
            if (!pad.sample.connected) continue;
            if (const TargetBindings* bound = bindings_of(pad.scheme, action.declared)) {
                any_bound = true;
                for (const InputSource& source : *bound) value = std::max(value, pad_source_value(source, pad.sample));
            }
        }
        // With no binding of the player's the action has its game-control default too (every scheme reaches the game's
        // controls): down while every control of its chord is held.
        if (!any_bound && action.declared.chord != 0u) {
            if ((game_held & action.declared.chord) == action.declared.chord) value = 1.0f;
            // Only a chord of two or more is kept from the game: one control alone (the Dev Toolkit's "z") stays the game's
            // too, or Mario could not crouch while a mod that names it is on.
            if (std::popcount(action.declared.chord) >= 2) {
                members |= action.declared.chord;
                if (chord_count < chords.size()) chords[chord_count++] = action.declared.chord;
            }
        }
        if (host_menu) value = 0.0f;
        const bool down = value >= 0.5f;
        if (down && !action.down) action.presses++;
        if (!down && action.down) action.releases++;
        action.frames = down ? action.frames + 1u : 0u;
        action.down = down;
        action.value = value;
        action.seen.bound = any_bound;
    }
    g_sampled++;
    GameGate gate;
    Gate& g = g_gate;
    if (host_menu) {
        g = Gate{};
        g.before = game_held;
        return gate;
    }
    const std::uint32_t modifiers = members & modifier_controls();
    g.pending |= game_held & ~g.before & modifiers;
    for (std::size_t i = 0; i < chord_count; ++i) {
        if ((game_held & chords[i]) != chords[i]) continue;
        g.made |= chords[i] & modifiers;
        g.latched |= chords[i] & ~modifiers;
    }
    const std::uint32_t let_go = g.pending & ~game_held;
    for (std::size_t i = 0; i < kGameInputCount; ++i) {
        const std::uint32_t bit = game_input_bit(static_cast<GameInput>(i));
        if ((let_go & bit) != 0u && (g.made & bit) == 0u) g.taps[i] = kTapSamples;
        if (g.taps[i] != 0u) {
            gate.tap |= bit;
            g.taps[i]--;
        }
    }
    g.pending &= game_held;
    g.made &= game_held;
    g.latched &= game_held;
    g.before = game_held;
    gate.hide = (g.pending | g.latched) & ~gate.tap;
    return gate;
}

std::int32_t find(std::string_view mod_id, std::string_view id) {
    const std::lock_guard<std::mutex> lock(g_lock);
    for (std::size_t i = 0; i < g_actions.size(); ++i) {
        if (g_actions[i].declared.mod_id == mod_id && g_actions[i].declared.id == id) return static_cast<std::int32_t>(i);
    }
    return -1;
}

std::string_view owner(std::int32_t index) {
    const std::lock_guard<std::mutex> lock(g_lock);
    // Declared once before the first mod starts and never changed after: the view stays valid.
    return index >= 0 && static_cast<std::size_t>(index) < g_actions.size() ? std::string_view(g_actions[index].declared.mod_id)
                                                                             : std::string_view();
}

namespace {

// g_lock held: the game thread's view from the newest sample.
void take() {
    g_taken = g_sampled;
    for (Action& action : g_actions) {
        State& seen = action.seen;
        seen.pressed = action.presses != 0u;
        seen.released = action.releases != 0u;
        seen.down = action.down;
        seen.value = action.value;
        seen.frames = action.frames;
        action.presses = 0u;
        action.releases = 0u;
    }
}

}  // namespace

State read(std::int32_t index) {
    const std::lock_guard<std::mutex> lock(g_lock);
    if (g_sampled != g_taken) take();
    return index >= 0 && static_cast<std::size_t>(index) < g_actions.size() ? g_actions[index].seen : State{};
}

}  // namespace galaxy::input::mod_actions
