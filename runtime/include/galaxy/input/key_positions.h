// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/input_bindings.h"

#include <string>
#include <string_view>

namespace galaxy::input {
// The key ID published by the device adapter at each US letter position.
struct KeyPositionMap {
    std::array<std::uint8_t, 26> keys{};
    constexpr KeyPositionMap() {
        for (std::size_t i = 0; i < keys.size(); ++i) keys[i] = static_cast<std::uint8_t>('A' + i);
    }
    [[nodiscard]] constexpr std::uint8_t source(std::uint8_t position) const noexcept {
        return position >= 'A' && position <= 'Z' ? keys[position - 'A'] : 0;
    }
};

// The name a key prints, for the menus: a capital, as UTF-8. Empty for none, a control character, or a letter past
// Latin-1, which the menus' fonts may not hold (the key is then named as the bindings file names it).
[[nodiscard]] inline std::string printed_key_name(char16_t c) {
    if (c <= 0x20 || (c >= 0x7F && c <= 0xA0) || c > 0xFF) return {};
    if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) c = static_cast<char16_t>(c - 0x20);
    if (c < 0x80) return std::string(1, static_cast<char>(c));
    return {static_cast<char>(0xC0 | (c >> 6)), static_cast<char>(0x80 | (c & 0x3F))};
}

// A binding's list as the controls page shows it: a key by what the keyboard in use prints on it (`character`: the host's
// answer for a Key or KeyPosition source, 0 where the key has a name of its own), every other source as the bindings file
// names it, without its "Position.".
template <class Character>
[[nodiscard]] std::string menu_binding_names(ControlScheme scheme, const TargetBindings& bindings, Character&& character) {
    std::string text;
    for (const InputSource& source : bindings) {
        if (source.empty()) continue;
        std::string name;
        if (source.kind == SourceKind::Key || source.kind == SourceKind::KeyPosition) name = printed_key_name(character(source));
        if (name.empty()) {
            name = format_input_source(scheme, source);
            constexpr std::string_view prefix = "Position.";
            if (name.starts_with(prefix)) name.erase(0, prefix.size());
        }
        if (!text.empty()) text += ", ";
        text += name;
    }
    return text.empty() ? std::string("None") : text;
}

[[nodiscard]] inline KeyboardMouseLevels project_key_positions(KeyboardMouseLevels levels,
                                                               const KeyPositionMap& map) noexcept {
    levels.letter_positions = 0;
    for (unsigned position = 'A'; position <= 'Z'; ++position) {
        const auto key = map.source(static_cast<std::uint8_t>(position));
        levels.set_position(static_cast<std::uint8_t>(position), key != 0 && levels.key(key));
    }
    return levels;
}

[[nodiscard]] inline BindingTable key_position_labels(BindingTable table, const KeyPositionMap& map) noexcept {
    for (auto& bindings : table.targets) {
        for (auto& source : bindings) {
            if (source.kind == SourceKind::KeyPosition) {
                const auto key = map.source(source.code);
                source = key != 0 ? InputSource{SourceKind::Key, key} : InputSource{};
            }
        }
    }
    return table;
}

// A key event of a host whose keys are physical places (SDL's scancodes): the level of the key as a virtual key and, for a letter
// key, of the letter's place. The default keyboard layout binds movement, Z, C, the shake and the pointer keys to places
// (KeyPosition), so an event that sets the key alone moves nothing. `position`: the letter at the key's place on a US keyboard,
// 0 for a key that is not a letter. The generic modifier keys follow the left and right ones, as the bindings name them.
inline void apply_key_event(KeyboardMouseLevels& levels, int vk, int position, bool down) noexcept {
    // The virtual-key numbers of the shift, control and alt keys (input/key_codes.h names them; that file is not included here, as
    // a Windows host includes this one after windows.h, whose DELETE it cannot take).
    constexpr int kShift = 0x10, kControl = 0x11, kMenu = 0x12;
    constexpr int kLeftShift = 0xA0, kRightShift = 0xA1, kLeftControl = 0xA2, kRightControl = 0xA3, kLeftMenu = 0xA4, kRightMenu = 0xA5;
    if (position >= 'A' && position <= 'Z') levels.set_position(static_cast<std::uint8_t>(position), down);
    if (vk <= 0 || vk > 0xFF) return;
    levels.set_key(static_cast<std::uint8_t>(vk), down);
    // Held while either side is: letting one Shift go keeps the other's.
    if (vk == kLeftShift || vk == kRightShift) levels.set_key(kShift, levels.key(kLeftShift) || levels.key(kRightShift));
    if (vk == kLeftControl || vk == kRightControl) levels.set_key(kControl, levels.key(kLeftControl) || levels.key(kRightControl));
    if (vk == kLeftMenu || vk == kRightMenu) levels.set_key(kMenu, levels.key(kLeftMenu) || levels.key(kRightMenu));
}


// The same for a host whose virtual keys are themselves the physical places (SDL: a scancode names the place, and its letter
// is the letter at that place on a US keyboard): the position of a letter key is its own letter.
inline void apply_physical_key_event(KeyboardMouseLevels& levels, int vk, bool down) noexcept {
    apply_key_event(levels, vk, vk >= 'A' && vk <= 'Z' ? vk : 0, down);
}

// The virtual key of a key on a host that tells a key's place and the character its layout prints apart (SDL: the
// scancode and the keycode), as Windows' virtual keys name it (P-355): a key that prints a Latin letter is that letter,
// a key at a letter's place that prints a mark Windows names (, . ; / - = [ ] \ ' `) is that mark's key, and any
// other key (one that prints no Latin letter, as on a Cyrillic or Greek layout) keeps `place_vk`, the virtual key of
// its place on a US keyboard. A custom binding to Key.Z is then the key printed Z on a French or German keyboard on
// every host; the default layout binds places (KeyPosition) and is unaffected.
inline int logical_key_of(int place_vk, std::uint32_t printed) noexcept {
    if (printed >= 'a' && printed <= 'z') return static_cast<int>(printed - 'a') + 'A';
    if (printed >= 'A' && printed <= 'Z') return static_cast<int>(printed);
    if (place_vk < 'A' || place_vk > 'Z') return place_vk;
    // VK_OEM_1, VK_OEM_PLUS, VK_OEM_COMMA, VK_OEM_MINUS, VK_OEM_PERIOD, VK_OEM_2, VK_OEM_3, VK_OEM_4, VK_OEM_5, VK_OEM_6,
    // VK_OEM_7 (input/key_codes.h; not included here, as above).
    switch (printed) {
    case ';': return 0xBA;
    case '=': return 0xBB;
    case ',': return 0xBC;
    case '-': return 0xBD;
    case '.': return 0xBE;
    case '/': return 0xBF;
    case '`': return 0xC0;
    case '[': return 0xDB;
    case '\\': return 0xDC;
    case ']': return 0xDD;
    case '\'': return 0xDE;
    default: return place_vk;
    }
}

}  // namespace galaxy::input
