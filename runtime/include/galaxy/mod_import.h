// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Imports a mod into the mods folder (mods.h) from a folder or an archive (zip, 7z, RAR 4 and 5, read with libarchive;
// mod_archive_formats.h).
// - Files are written to a hidden staging folder first and renamed into place only when complete, so a failed or
//   cancelled import leaves nothing behind.
// - An archive's single top folder (with only notes beside it) becomes the mod's folder.
// - A mod identical to one already installed, under any name, is not added again.
// - A mod with the same name as an installed one is an update: it replaces it and keeps its settings. If the old
//   folder can't be moved (on Windows, a program has one of its files open), the update waits as .update-<name> and is
//   applied at the next start (apply_pending_updates).
// - Absolute, drive and `..` paths, device names and links are never written: a .luma, a .lumas and any package holding
//   one is refused, another archive's are left out and named (ImportResult::skipped). Archives that unpack past the size
//   limits are refused.
// - A .luma is checked as the player gave it, before anything of it is unpacked, and again as it is placed.
// - Each file is compared with what was written to it and is on the disk before the mod takes its place, so a full disk
//   never leaves a short file that counts as imported.
// - The extracted game folder of the player's own copy of the Switch version (its romfs, or a folder at, around or in it)
//   becomes a mod of its HD pictures and, on Windows, its cutscenes (g_switch_converter).
// - A package (a luma.json) passes the caller's check before it is placed (the validator, as at each start);
//   refused, nothing is added and the findings say why.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

struct NebulaSwitchReport;  // nebula_switch.h

namespace galaxy::mods {

struct ImportProgress {
    std::uint64_t done = 0;   // bytes written
    std::uint64_t total = 0;  // size of the archive or folder (0 while unknown)
    std::string current;      // the file being written
};

struct ImportResult {
    bool ok = false;
    std::string id;             // the mod's folder name
    bool replaced = false;      // a mod with that name was updated
    bool pending = false;       // the update waits for the next start because the mod's folder is in use
    bool already = false;       // an identical mod was already installed (named by id); nothing was added
    bool older = false;         // a .luma older than the installed one: nothing was added (import again with allow_older)
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::string kinds;          // what it holds, as the Mods page lists it ("RIIVOLUTION, TEXTURES")
    std::string title;          // its name on the Mods page (its own name, else the folder name)
    std::string old_version;    // for an updated .luma: the old and new versions
    std::string new_version;
    std::string message;        // shown to the player: what was imported, or why it failed
    // For a Dolphin texture pack converted to Nebula's names: its tex1_ files, how many textures they matched, and how
    // many matched nothing (made for another game or release).
    std::uint64_t dolphin_files = 0;
    std::uint64_t dolphin_textures = 0;
    std::uint64_t dolphin_unmatched = 0;
    // For the Switch version's folder: its HD pictures, those with a texture in this game (imported), its cutscenes, and
    // those imported (0 where Nebula cannot play their format).
    std::uint64_t switch_pictures = 0;
    std::uint64_t switch_matched = 0;
    std::uint32_t switch_movies = 0;
    std::uint32_t switch_movies_in = 0;
    // Entries of an archive left out because their name would leave the mod's folder, names a device, or is a link: how
    // many, and the first kSkippedNamed of them, fit to show.
    std::uint64_t skipped = 0;
    std::vector<std::string> skipped_names;
    // Programs and scripts an archive had among a loose mod's files: left out, the first of them by name.
    std::uint64_t programs = 0;
    std::vector<std::string> program_names;
    // A package's check (ImportCheck): whether it ran, refused it, and what it found, in the played language.
    struct Finding {
        bool error = false;
        std::uint32_t code = 0;  // 509 is L509
        std::string file;
        std::string text;
        std::uint32_t line = 0;  // the place in `file` (0: none)
        std::uint32_t column = 0;
    };
    bool checked = false;
    bool refused = false;
    std::vector<Finding> findings;
};

// The most entries ImportResult::skipped_names gives by name.
inline constexpr std::size_t kSkippedNamed = 20u;

// Checks a package to import under the folder name `id` it will take (an update's: the mod it replaces): a .luma as the
// player gave it, then the package staged (a folder laid out as a placed mod). Sets result.checked, refused and findings;
// true lets the import go on.
using ImportCheck = std::function<bool(const std::filesystem::path& staged, const std::string& id, ImportResult& result)>;

// The importer library's converter of the Switch version's files (crates/nebula-import/include/nebula_switch.h), given by
// the program that has the library; asked for when a folder is imported. Without it, or when it answers
// null functions, such a folder is imported as any other.
struct SwitchConverter {
    std::int32_t (*find)(const char* path) = nullptr;
    std::int32_t (*convert)(const char* path, const char* folder, std::int32_t with_movies, std::uint64_t room,
                            std::int32_t (*progress)(void* context, std::uint64_t done, std::uint64_t total), void* context,
                            NebulaSwitchReport* report, char* why, std::uint32_t why_size) = nullptr;
};
inline SwitchConverter (*g_switch_converter)() = nullptr;
[[nodiscard]] SwitchConverter switch_converter();  // mod_plugins.cpp: the importer's, for g_switch_converter
// The mod's folder name, so the same folder imported again is an update.
inline constexpr const char* kSwitchModId = "switch-hd";

namespace detail {

// Tests: called with each file an import wrote, once it is closed (a disk that ran full leaves it short).
extern void (*g_import_file_closed)(const std::filesystem::path& file);
// Tests: stands in for the size of each file a folder's import counts before it copies (a drive that cannot say one).
extern std::uintmax_t (*g_import_file_size)(const std::filesystem::path& file, std::error_code& error);

}  // namespace detail

// True when `path` is an archive the importer can read. Checked by content, so a fake .zip is refused.
[[nodiscard]] bool is_mod_archive(const std::filesystem::path& path);

// Imports `source` (a folder or an archive) into `mods_folder` on the calling thread. `progress` (optional) is called
// as files are written. Setting `cancel` stops the import and removes the staging folder.
// `check` (optional) is asked about a package before it is placed. A .luma older than the installed mod of its id is
// not placed (result.older) unless `allow_older`: the player is asked first (M-106). An update of a mod this run plays
// waits in .update-<id> for the next start on every system (M-107). Where unconverted mods do not play
// (plays_unconverted_mods), one is refused before it is placed (M-105).
[[nodiscard]] ImportResult import_mod(const std::filesystem::path& source, const std::filesystem::path& mods_folder,
                                      const std::function<void(const ImportProgress&)>& progress = {},
                                      const std::atomic<bool>* cancel = nullptr, const ImportCheck& check = {},
                                      bool allow_older = false);

// A .lumas modpack (CONTRACT-M1-M2 6) as its check read it (modlog::check::pack): what import_pack places.
struct PackFacts {
    struct Member {
        std::string id;
        std::string version;
        std::string file;  // "mods/<name>.luma"; empty for an external member (not bundled: not placed)
        bool required = true;
        bool on_by_default = true;
        std::string role;
        std::string note;
    };
    std::string id;
    std::string version;
    std::string name;
    bool saves_own = false;
    std::vector<Member> members;  // in pack order, the top first
};
// Checks a .lumas before anything is placed: fills `facts` and result.findings, sets result.checked and refused; true
// lets the import go on.
using PackCheck = std::function<bool(const std::filesystem::path& source, PackFacts& facts, ImportResult& result)>;

// True when `path` names a .lumas modpack (by its extension, any case).
[[nodiscard]] bool is_pack_file(const std::filesystem::path& path);
// Where installed packs are: <mods>/packs, each in <pack-id>/. The mods' scan reads each as its members, never the
// folder as a mod.
[[nodiscard]] std::filesystem::path packs_folder(const std::filesystem::path& mods_folder);

// Imports a .lumas into <mods>/packs/<pack-id>/ on the calling thread: pack.json, media/ and mods/*.luma as shipped,
// and each bundled member unpacked under members/<member-id>/ for the game to read. `check` is required: without it, or
// when it refuses (any Error), nothing is placed. The same pack again is "already"; an update replaces the pack's
// folder (a pack this run plays waits in packs/.update-<id> for the next start, as a mod's update); the player's
// choices for its members (their own mods.ini sections) stay. result.id is the pack's id, result.title its name.
[[nodiscard]] ImportResult import_pack(const std::filesystem::path& source, const std::filesystem::path& mods_folder,
                                       const PackCheck& check,
                                       const std::function<void(const ImportProgress&)>& progress = {},
                                       const std::atomic<bool>* cancel = nullptr);

// The mod a folder or archive holds, read before importing it (services-mods 9: the install screen's UPDATE): its
// manifest's id and version, and the version of the installed mod of that id in `mods_folder` (empty: none installed,
// or no manifest). Reads the archive's luma.json only (at its top or in its one top folder, at most 1 MiB). Any thread.
struct ImportPeek {
    std::string id;
    std::string version;
    std::string installed;
    std::string folder;  // the installed one's folder in mods_folder; empty when none is
    std::string name;    // its own name, else its id
};
[[nodiscard]] ImportPeek peek_import(const std::filesystem::path& source, const std::filesystem::path& mods_folder);

// The mods that come with the game: each .luma file in `shipped` is imported into the mods folder set_mods_folder
// named when the player has no mod of its id or an older version of it, and its code is allowed there (it is the
// game's own; a later change to that code asks again, as for any mod). A library among them loads only while a mod
// that is on needs it (libraries_of). Call at start, after set_mods_folder and before the first scan. Says each one
// installed or refused.
struct ShippedMod {
    std::string file;     // the .luma's file name
    std::string id;
    std::string version;
    bool ok = false;
    std::string message;  // the import's, when it failed
};
[[nodiscard]] std::vector<ShippedMod> install_shipped_mods(const std::filesystem::path& shipped,
                                                           const std::filesystem::path& mods_folder);
// The ids of the .luma files in `shipped` named as the mods that come with the game (set_shipped_mods), installing
// nothing: for the mods tool (--list-mods), so the launcher's Mods page leaves out a library that comes with the game
// as the game's own page does.
void note_shipped_mods(const std::filesystem::path& shipped, const std::filesystem::path& mods_folder);

// A new name for a folder in `mods_folder` that something is written to before it is a mod: hidden, and removed by a later
// start when its game closed before it was done (apply_pending_updates). Nothing is made.
[[nodiscard]] std::filesystem::path import_staging_folder(const std::filesystem::path& mods_folder, const std::string& name);

// Removes a mod's folder, to the recycle bin where there is one. Its settings stay until the next save. A folder in
// use is left untouched (IN USE); a mod is never half removed.
bool remove_mod(const std::filesystem::path& mods_folder, const std::string& id, std::string* message);
// Removes an installed .lumas (<mods>/packs/<pack-id>) as remove_mod removes a mod: every member goes with it. Its
// saves (<mods>/.saves/packs/<pack-id>) and the players' choices stay.
bool remove_pack(const std::filesystem::path& mods_folder, const std::string& pack_id, std::string* message);

// Called at start before any mod is read. Applies waiting updates (.update-<name>), of mods and of packs
// (packs_folder); one still in use (another Nebula running) waits again. Cleans up after an import, update or removal
// that a closed game cut short: a mod moved aside for an update that never landed is put back, and staging folders
// are deleted.
void apply_pending_updates(const std::filesystem::path& mods_folder);

}  // namespace galaxy::mods
