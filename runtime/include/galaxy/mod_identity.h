// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's reading of a mod's names (nebula_mod_id.h): every comparison of a running mod with an id a luma.json, a path
// or an import gives goes through here, so a mod works in a modpack as it does alone.
#pragma once

#include "nebula_mod_id.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

namespace galaxy::mods {

// Whether the mod listed as `key` is the one a mod's needs and imports call `id`: its own id, or a pack's member
// "<pack-id>+<id>" (a pack that carries LumaKit gives LumaKit; MODQA-037).
[[nodiscard]] inline bool key_names_mod(std::string_view key, std::string_view id) noexcept {
    return nebula_mod_is(key.data(), key.size(), id.data(), id.size()) != 0;
}

// Whether one of `keys` is that mod: every test of "did the mod it needs start" is this one.
[[nodiscard]] inline bool keys_name_mod(std::span<const std::string> keys, std::string_view id) noexcept {
    return std::any_of(keys.begin(), keys.end(), [id](const std::string& key) { return key_names_mod(key, id); });
}

// The mod's own luma.json id in `key`: the folder its cooked files are under, Luma/<id>/.
[[nodiscard]] inline std::string_view content_id(std::string_view key) noexcept {
    return key.substr(nebula_mod_content_at(key.data(), key.size()));
}

}  // namespace galaxy::mods
