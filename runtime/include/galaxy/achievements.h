#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// Nebula's achievements. The game checks them against its save data (NebulaAchievements) and asks the host to unlock
// them; they are kept across save files in achievements.ini next to the settings.
namespace galaxy::achievements {

enum class Group { Story, Challenge, Extra };

struct Info {
    const char* id;
    Group group;
    const char* name;  // English, for the host's log
};

// The catalogue, grouped: story, challenges, extras.
[[nodiscard]] std::span<const Info> list() noexcept;
[[nodiscard]] const Info* find(std::string_view id) noexcept;
// True when `id` is in the catalogue and was not unlocked yet; it is then unlocked, and written to the file in the
// background (several unlocked together, once).
bool unlock(std::string_view id);
// A mod's achievement ("mod:<mod id>/<id>"): as unlock, for any key of that form.
bool unlock_mod(std::string_view key);
[[nodiscard]] bool unlocked(std::string_view id);
// Who or what gave an unlock, for one a mod made itself (svc.achievements unlock): kept as a "#by <id>=<text>" line, a
// comment to any build that does not know it. Ignored for an achievement not unlocked, or that has one already.
void set_unlocked_by(std::string_view id, std::string_view by);
[[nodiscard]] std::string unlocked_by(std::string_view id);
// The day it was unlocked, in the player's time zone: year * 10000 + month * 100 + day; 0 when locked; 1 when
// unlocked on a day that cannot be read.
[[nodiscard]] int unlocked_date(std::string_view id);

// Writes what is not written yet, now (before the process ends).
void flush();

// achievements_state.json beside achievements.ini, for other programs (docs/achievements-hook.md): schema 1, written
// with the file and as atomically (a reader never sees half of it), and at the first read when it is missing. Every
// achievement of the catalogue in its order with its group, English name and unlock time (UTC, ISO 8601; null while
// locked), then the mods' unlocks. `one_line`: the same object on one line (the hook's catalog event).
inline constexpr std::string_view kStateFileName = "achievements_state.json";
inline constexpr int kStateSchema = 1;
[[nodiscard]] std::string state_json(bool one_line = false);
// The catalogue's unlocked count and its size.
[[nodiscard]] std::pair<unsigned, unsigned> counts();
// "story", "challenge" or "extra".
[[nodiscard]] const char* group_name(Group group) noexcept;
// Told of each new unlock (its id and its time as the file keeps it), once, on the unlocking thread after the store's
// lock is let go (achievement_hook.h). Null: none.
using UnlockListener = void (*)(std::string_view id, std::string_view when);
void set_unlock_listener(UnlockListener listener) noexcept;
// Reads the file (and merges a handed-over import) now, if not read yet: the host calls it at start off the game's
// thread, so an unlock or a read from the game's step finds the unlocks in memory (P-283).
void load();

// Save export and import (save_transfer): the unlocks as the file holds them ("<id>=<when>" lines), and another
// install's merged in: each unlock this one lacks is added, and one both hold keeps the earlier time. Lines that are not
// an unlock of the catalogue or of a mod ("mod:...") are passed over. Returns how many unlocks were added or changed.
[[nodiscard]] std::string text();
unsigned merge(std::string_view text);
// An import's unlocks for a run that is not this one (Android's launcher hands them to the game's process): this file
// beside achievements.ini is merged when the unlocks are first read, then removed.
inline constexpr std::string_view kImportFileName = "achievements.ini.import";

// Tests: writes what is waiting, then sets the file (empty: achievements.ini in the settings folder) and drops the
// cache.
void set_path_for_tests(const std::filesystem::path& path);
}  // namespace galaxy::achievements
