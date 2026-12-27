// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What an invitation or a link started (or called) Nebula with, kept until a mod takes it: `--invite <text>` and a
// nebula:// link, at this start or handed over by a second one (galaxy/one_game.h). system.take_launch_payload reads it.
// The text is another program's: it is only ever handed to a mod that asks, never run or opened here.
#pragma once

#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace galaxy::launch_payload {

// The most bytes of one payload (a longer one is dropped), and the most that wait (the oldest goes first).
inline constexpr std::size_t kBytesMost = 4096u;
inline constexpr std::size_t kWaitingMost = 8u;
// An --invite's text travels to the running game as a link of its own, told apart by this.
inline constexpr std::string_view kInvitePrefix = "nebula:invite/";

// Whether `opened` (a file path or a link as the game was given it) is a link and no file.
inline bool is_link(std::string_view opened) { return opened.rfind("nebula:", 0) == 0; }

namespace detail {
inline std::mutex lock;
inline std::deque<std::string> waiting;  // under lock
}  // namespace detail

// Keeps a link (an --invite's without its prefix). False: not a link, empty, too long or with a NUL. Any thread.
inline bool keep(std::string_view opened) {
    if (!is_link(opened)) return false;
    if (opened.rfind(kInvitePrefix, 0) == 0) opened.remove_prefix(kInvitePrefix.size());
    if (opened.empty() || opened.size() > kBytesMost || opened.find('\0') != std::string_view::npos) return false;
    const std::lock_guard<std::mutex> guard(detail::lock);
    if (detail::waiting.size() >= kWaitingMost) detail::waiting.pop_front();
    detail::waiting.emplace_back(opened);
    return true;
}

// The oldest payload waiting, taken: each is given once. Any thread.
inline std::optional<std::string> take() {
    const std::lock_guard<std::mutex> guard(detail::lock);
    if (detail::waiting.empty()) return std::nullopt;
    std::string payload = std::move(detail::waiting.front());
    detail::waiting.pop_front();
    return payload;
}

}  // namespace galaxy::launch_payload
