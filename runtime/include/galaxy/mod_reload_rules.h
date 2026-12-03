// SPDX-License-Identifier: GPL-3.0-only
// The two decisions of a mod's reload while the game runs (mod_plugins.cpp begin_reload and load_again), apart so that a
// test holds them without a game module.
#pragma once

#include <algorithm>
#include <string_view>

namespace galaxy::mods::reload_rules {

enum class Start {
    load_now,           // not running: loaded at once
    wait_for_take_out,  // running, and the game took the request: loaded again once it is gone
    refused,            // running, and the game did not take the request: not reloaded
};

// A reload's first step. `taken`: the game took the take-out request (asked only of a running mod). A running mod the
// game did not take out is never loaded again: the copy would run beside the first (M-155).
[[nodiscard]] constexpr Start start(bool running, bool taken) noexcept {
    if (!running) return Start::load_now;
    return taken ? Start::wait_for_take_out : Start::refused;
}

// Whether `id` may be loaded again: never while a copy of it is loaded (M-155). `loaded`: the ids loaded now.
template <class Ids>
[[nodiscard]] bool may_load(const Ids& loaded, std::string_view id) {
    return std::none_of(std::begin(loaded), std::end(loaded), [id](const auto& one) { return std::string_view(one) == id; });
}

}  // namespace galaxy::mods::reload_rules
