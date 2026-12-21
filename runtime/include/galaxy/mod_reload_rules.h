// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The decisions of a mod's reload while the game runs (mod_plugins.cpp), apart so that a test holds them without a game
// module.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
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

enum class Code {
    run,         // what the player allowed, or a Dev Mode mod's new code that passed its check
    unreadable,  // its files could not be read
    changed,     // other code than the player allowed (M-1)
    unchecked,   // a Dev Mode mod's new code, not the code that was checked
};

// Whether the copy about to be loaded may run. `allowed`: the hash the player's answer stands for (or the last code this
// session ran); `now`: the copy's own; `dev`: a Dev Mode mod, whose maker builds new code while the game runs; `checked`: the
// hash of the code its check passed, empty when none did.
[[nodiscard]] constexpr Code code(std::string_view allowed, std::string_view now, bool dev, std::string_view checked) noexcept {
    if (now.empty()) return Code::unreadable;
    if (now == allowed) return Code::run;
    if (!dev) return Code::changed;
    return now == checked ? Code::run : Code::unchecked;
}

// The validator's rules on a mod's code (L500 to L513): what a Dev Mode mod's new code must pass before it is loaded.
[[nodiscard]] constexpr bool code_rule(std::uint32_t rule) noexcept {
    return rule >= 500u && rule <= 513u;
}

// The most reloads that wait for their turn.
inline constexpr std::size_t kMostWaiting = 32u;

// Whose a cook's result is. The game stops waiting for a cook that takes too long and says so; the cook asks right before
// it puts its files in place. One of the two comes first, and the other then finds the turn gone (M-8).
class CookTurn {
public:
    // The cook: true when its files may go in place now.
    [[nodiscard]] bool take() noexcept { return move_to(kTaken); }
    // The game: true when the cook is given up; false when its files are going in place already, so its end is near.
    [[nodiscard]] bool give_up() noexcept { return move_to(kGivenUp); }
    [[nodiscard]] bool given_up() const noexcept { return state_.load(std::memory_order_acquire) == kGivenUp; }

private:
    enum : int { kOpen, kTaken, kGivenUp };
    bool move_to(int to) noexcept {
        int open = kOpen;
        return state_.compare_exchange_strong(open, to, std::memory_order_acq_rel, std::memory_order_acquire) || open == to;
    }
    std::atomic<int> state_{kOpen};
};

}  // namespace galaxy::mods::reload_rules
