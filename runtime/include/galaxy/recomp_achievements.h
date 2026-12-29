// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RecompLauncher's achievement channel (docs/using-nebula/recomplauncher.md): Nebula's achievements and the mods' are
// told to the launcher that started the game. Written from the channel's published description
// (github.com/elripalda/RecompAchievements, docs/SPEC.md); none of its library's code is here.
//
// Only a session named by the launcher (RL_SESSION) starts anything: without it there is no thread, no connection and
// no file. One thread of its own owns the connection. Every call here only queues, so the game never waits for the
// launcher. What the launcher sends is read and dropped.
//
// Ranked and Casual: once casual() was called the session stays Casual, and every new connection says so again right
// after hello, before anything else.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::recomp {

// A built-in achievement as the launcher knows it. The number is the launcher's id: it never changes and is never
// given to another achievement (recomp_achievements_tests.cpp pins the table).
struct Builtin {
    std::uint32_t number;
    const char* id;           // achievements.h
    const char* title;        // English
    const char* description;  // English (NebulaText.tsv, AchievementHint.<id>)
    std::uint32_t gamerscore;
};
[[nodiscard]] std::span<const Builtin> builtins() noexcept;

// Mod achievements take numbers from this one up.
inline constexpr std::uint32_t kFirstModNumber = 0x40000000u;

struct ModAchievement {
    std::string key;  // "mod:<mod id>/<id>"
    std::string name;
    std::string description;
    std::string mod_name;
    bool hidden = false;  // its words are kept from the launcher until it is unlocked
};

struct Options {
    std::string session;  // RL_SESSION: a pipe name, a socket path, or tcp:<port>:<key>
    std::string version;
    // Which number each mod achievement has, kept over sessions. Empty: not kept.
    std::filesystem::path mod_numbers;
    // Not empty: the session is Casual from its first line.
    std::string casual;
    std::vector<ModAchievement> mods;
    std::vector<std::string> earlier;  // the keys unlocked before this session
};

// False: the session's name is not one this build connects to, or a session is running.
bool start(Options options);
[[nodiscard]] bool running() noexcept;

// The session is Casual from here on. The first reason counts.
void casual(std::string_view reason) noexcept;
// Mod achievements that exist now; already known ones keep their number.
void define_mods(std::span<const ModAchievement> mods) noexcept;
// An achievement unlocked now: a built-in's id or a mod's key. A mod's makes the session Casual first.
void unlocked(std::string_view key) noexcept;
// Unlocked before (read from the save folder after start, or merged from an imported save).
void unlocked_earlier(std::span<const std::string> keys) noexcept;
void save_loaded(std::uint64_t frame) noexcept;

// Sends what waits, for at most `limit`, and ends the thread. Safe when nothing runs.
void shutdown(std::chrono::milliseconds limit) noexcept;

// The number a mod achievement gets first; a taken one moves to the next free (for the tests).
[[nodiscard]] std::uint32_t mod_number_of(std::string_view key) noexcept;

}  // namespace galaxy::recomp
