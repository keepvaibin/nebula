// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's side of LumaCore's mods services (docs/modding/reference/services/mods.md): the providers of `mods`, `mods.ids` and
// `mods.install`, and the calls the Mods page and the start make on the numbers' record.
#pragma once

#include <luma_service_provider.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::mods {
struct ModInfo;
}

namespace galaxy::luma_mods {

// A mod's options after the Mods page applied them (services-mods 8; J's 6.3 calls it for each mod whose options
// changed, with the page's line for it). Any thread. When the mod is in this session's list, each option whose text
// changed is the new value at once and, when the mod watches, one OPTION event at the next frame's start.
void options_applied(const galaxy::mods::ModInfo& mod);
// The Mods page's press of a button option (format 1.2): a running mod that watches gets its OPTION event at the next
// frame's start. A button has no value. Any thread.
void option_pressed(std::string_view mod_id, std::string_view key);
// What running mods set with set_option (mods 1.3) since the last take, for the Mods page to keep: the newest value
// of each mod and option, in the form mods.option reads it. `waiting` is one load, for a caller each frame.
struct OptionWrite {
    std::string mod;
    std::string key;
    std::string value;
};
[[nodiscard]] bool option_writes_waiting() noexcept;
void take_option_writes(std::vector<OptionWrite>& out);
// One added to those, in place of an older one of the same option (set_option; a test).
void queue_option_write(OptionWrite write);
// mods.ini written as `mods` has it: an action of its own, outside the settings draft (a button option's press, what a
// mod set). False: mods.ini could not be written.
[[nodiscard]] bool keep_mod_options(std::span<const galaxy::mods::ModInfo> mods);

// The three providers, in catalog order, for luma_services::provide_all (game thread, once, before the first mod).
// `log` says what goes wrong with the record outside any mod's call.
[[nodiscard]] std::span<const LumaServiceProvider* const> providers(void (*log)(const char*)) noexcept;

// A removed mod's kept data, for the Mods page's REMOVED MODS line: a mod is removed when it
// is in no list this session and its folder is gone.
struct KeptMod {
    std::string id;
    std::uint32_t numbers = 0;    // its keys in the record, all spaces
    std::uint64_t save_bytes = 0; // its saved values (services-save 5), from the save half's counter
    std::uint64_t data_bytes = 0; // the files in its fs data folder (services-fs 3)
};
// Any thread. It reads the fs data folders' sizes from the disk (a short walk of the removed mods' folders), so the
// Mods page reads it once a visit, not each frame. The record is read first when this session has not read it yet.
void kept(std::vector<KeptMod>& out);
// Any thread: the player's FORGET. Drops `id`'s keys from the record (written at once on the record's writer thread),
// asks the save half to drop its values and fs to remove its data folder; one Note Mods.Forgotten.
void forget(std::string_view id);
// Game thread, at a renamed mod's first start (services-save 6, J-SM12): `old_id`'s keys become `new_id`'s with the
// same numbers, in every space. Returns how many moved; a key the new id already holds keeps the new id's number.
std::uint32_t take_over_ids(std::string_view old_id, std::string_view new_id);

// The save half (services-save 5): the ids it keeps values for, their bytes and its forget, each callable from any
// thread. kept() walks its ids with the record's, so a removed mod with saved values and no numbers has its line.
// Until it is given, kept() walks the record alone.
struct SaveHalf {
    void (*ids)(std::vector<std::string>& out) = nullptr;
    std::uint64_t (*bytes)(std::string_view id) = nullptr;
    void (*forget)(std::string_view id) = nullptr;
};
void set_save_half(const SaveHalf& half) noexcept;
// The game module's half (luma_service_provider.h luma_save_kept, luma_save_forget): values in the user files in
// memory. Given by luma_services_host at the services' start; null until then (or with a module without them).
void set_chunk_half(LumaSaveKept kept_ids, LumaSaveForget forget) noexcept;

// Any thread, before the process ends (the host's finish): waits, at most `wait_ms`, until the record of mods' numbers
// holds every change (the writer writes off the game thread; an end that does not wait loses the session's numbers,
// and the next session derives them again, in the order they are asked). Logs when the wait runs out.
void flush_ids(unsigned wait_ms) noexcept;

// Game thread, at each hot reload's end (mod_plugins.cpp end_reload): `id` reloaded or not (`ok`) in `ms`
// milliseconds, `result` the .reload result's JSON. Counted for mods 1.2's stats, and told to every running mod that
// watches reloads (watch_reload: one RELOAD event at its next frame).
void reload_ended(std::string_view id, std::string_view result, std::uint32_t ms, bool ok);
// Game thread, at the services' start (luma_services_host): the game module's exports mods 1.2's stats read
// (luma_hook_count, luma_draw_primitives, luma_guard_caught). Without one, its figure reads 0.
void set_game(void* (*find_symbol)(const char*)) noexcept;

}  // namespace galaxy::luma_mods
