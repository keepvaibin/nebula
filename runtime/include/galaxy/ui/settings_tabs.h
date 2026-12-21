// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The settings menu's pages by their numbers (runtime/src/ui/native_settings.cpp keeps their rows): which of them a player
// is shown, in what order. MODS is shown only where the program has mod support (galaxy/mod_support.h), ADVANCED only in a test build or
// in dev mode.
#pragma once

#include <cstddef>

namespace galaxy::ui {

inline constexpr unsigned kSettingsTabMods = 5u;
inline constexpr unsigned kSettingsTabAdvanced = 7u;
inline constexpr unsigned kSettingsTabAccessibility = 8u;
inline constexpr unsigned kSettingsTabCount = 9u;
// The order they are shown in: ACCESSIBILITY after GENERAL.
inline constexpr unsigned kSettingsTabOrder[kSettingsTabCount] = {0u, 1u, 2u, 3u, 4u, kSettingsTabAccessibility, kSettingsTabMods, 6u,
                                                                  kSettingsTabAdvanced};

struct SettingsTabs {
    unsigned tabs[kSettingsTabCount]{};
    unsigned count = 0u;
};

[[nodiscard]] constexpr SettingsTabs settings_tabs(bool advanced, bool mods) noexcept {
    SettingsTabs shown;
    for (const unsigned tab : kSettingsTabOrder) {
        if (tab == kSettingsTabAdvanced && !advanced) continue;
        if (tab == kSettingsTabMods && !mods) continue;
        shown.tabs[shown.count++] = tab;
    }
    return shown;
}

// The page a key turns to: Tab and Page Down the next (+1), Shift+Tab and Page Up the one before (-1); other keys 0.
// Keys are Win32 virtual-key codes (the SDL host gives the same).
inline constexpr std::size_t kKeyTab = 0x09u;     // VK_TAB
inline constexpr std::size_t kKeyPageUp = 0x21u;  // VK_PRIOR
inline constexpr std::size_t kKeyPageDown = 0x22u;  // VK_NEXT
[[nodiscard]] constexpr int settings_tab_key_step(std::size_t key, bool shift) noexcept {
    if (key == kKeyTab) return shift ? -1 : 1;
    if (key == kKeyPageDown) return 1;
    if (key == kKeyPageUp) return -1;
    return 0;
}

[[nodiscard]] constexpr bool settings_tab_shown(unsigned tab, bool advanced, bool mods) noexcept {
    const SettingsTabs shown = settings_tabs(advanced, mods);
    for (unsigned i = 0u; i < shown.count; ++i) {
        if (shown.tabs[i] == tab) return true;
    }
    return false;
}

}  // namespace galaxy::ui
