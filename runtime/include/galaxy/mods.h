// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Mods are folders in the mods folder (next to the settings). A mod can hold any of:
//   riivolution/*.xml  a Riivolution mod as it sits on an SD card (file, folder, savegame and memory patches; options)
//   files/             files laid out like the game's (/StageData/..., /MovieData/...). The game's own folder names at
//                      the top of the mod (or of its only subfolder) count as files/ too.
//   loose files        files with nothing else beside them (Mario.arc). Each replaces every game file with that name,
//                      like a Riivolution path without a '/'.
//   textures/          a texture pack (tex1_ names or the game's own). Without that folder, a mod holding tex1_ or .dds
//                      files, or a game folder (RMGE01, RMG), is a pack itself, also beside loose files.
//   movies/            HD videos for the game's movies (movie_playback.h).
// If a mod's text lacks the language being played, its text in a near language is shown (the same language from
// another region, else English), unless its TEXT choice keeps the game's text.
// The mods form one ordered list. When two change the same file or texture, the higher one wins (order 1 is the top).
// A newly added mod goes on top. Texture packs and movies apply at once; file changes apply at the next start. The
// order, on/off state and choices are saved in mods.ini next to the settings.
#pragma once


#include "galaxy/mod_identity.h"
#include "galaxy/mod_plugins.h"
#include "galaxy/luma.h"
#include "galaxy/texture_categories.h"
#include "galaxy/ui/commit_token.h"
#include "galaxy/ui/settings_journal.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::assets {
class AssetStore;
}

namespace galaxy::mods {

// True when one part of a path from a mod is a plain name that stays inside its folder: no drive or stream (':'), no
// separator, not only dots and spaces, and not a device name.
[[nodiscard]] bool safe_path_part(std::string_view part);

// A Riivolution option and its choices. `selected` is 0 for off, else the 1-based choice.
struct ModOption {
    std::string key;      // the option's id, else its section and name (Riivolution's config key)
    std::string section;
    std::string name;
    std::vector<std::string> choices;
    std::vector<bool> other_region;  // per choice: made for another region's release
    unsigned selected = 0;
    // For a .luma option: the choice ids, and whether the option has no Off.
    std::vector<std::string> choice_ids;
    bool must_choose = false;
    // A .luma option's kind (luma::Option::kind; empty for Riivolution), and a text option's typed text (mods.ini
    // text.<key>; empty: the manifest's default). Filled by the Mods page.
    std::string kind;
    std::string text;
    // Format 1.2, in the language played: the option's section title, help line and why it is disabled.
    std::string group;
    std::string help;
    std::string reason;
    // A choice the mod no longer offers (set_given_choices) that the player's setting still holds: its 1-based place,
    // the last of `choices`; 0 none.
    unsigned gone = 0;
};

// What two enabled mods both change: game files, textures, and settings (tunables, table cells, lines, constants;
// see luma::setting_keys).
struct ModOverlap {
    std::string other;         // the other mod's id
    bool other_above = false;  // the other mod is higher in the list, so it wins
    unsigned files = 0;
    unsigned textures = 0;
    unsigned settings = 0;
};

// Everything a mod changes, used to find overlaps: game paths ("name:x.arc" for a bare file name), texture names, and
// settings (luma::setting_keys, luma::merge_keys).
struct ModChanges {
    std::set<std::string> paths;
    std::set<std::string> textures;
    std::set<std::string> settings;
};

// One texture in a pack: its name hash (galaxy::textures::pack_file_key) and the category its folder name implies
// (kCategoryCount when none).
struct PackTexture {
    std::uint64_t hash = 0;
    std::uint8_t folder_category = galaxy::textures::kCategoryCount;
    std::string file;  // its path in the mod ("layers/base/textures/Coin/Env2.png"), for the log
};

// The player's stored answer about one permission (docs/modding/concepts/permissions.md): yes or no, for the declaration whose
// digest it was given for.
struct PermissionAnswer {
    bool granted = false;
    std::string digest;
};

struct ModInfo {
    std::string id;  // the folder name
    std::filesystem::path path;
    bool enabled = true;
    unsigned order = 0;  // place in the list from the top (1 wins over 2)
    bool riivolution = false;
    bool files = false;
    bool textures = false;
    bool movies = false;
    bool loose = false;
    bool package = false;  // a .luma: luma.json plus layers of files
    bool switch_extras = false;  // switch_layouts/, switch_messages/, ost/, or languages/
    // Official Dev Mode (set_mandatory_mods): a mandatory mod, first in the list and kept on for the session; or the
    // player's mod of the same id, off for the session with its own choice (`saved_enabled`) kept.
    bool mandatory = false;
    bool shadowed = false;
    // Another copy of its id is used this session: a modpack's member beside it, or it beside a modpack's member
    // (MODQA-037). That copy's id; the mod is then `shadowed`, off for the session with its own choice kept.
    std::string used_instead;
    bool saved_enabled = false;
    // A member of an installed .lumas (mod_import.h import_pack): its pack's id and name, its place and role in the
    // pack, whether the pack needs it, and whether the pack plays from its own saves (<mods>/.saves/packs/<pack-id>).
    // `id` is then "<pack-id>+<member-id>" (pack_member_key); off members follow the pack's default until the player
    // chooses.
    std::string pack_id;
    std::string pack_name;
    unsigned pack_index = 0;
    std::string pack_role;
    std::string pack_note;
    bool pack_required = false;
    bool pack_saves_own = false;
    std::shared_ptr<const galaxy::luma::Manifest> luma;
    bool luma_changes_game = false;  // it or its active layers set something read at game start (luma::manifest_sets_game)
    bool luma_patches = false;       // an active layer patches the game's tables by key (patches/)
    std::vector<std::filesystem::path> luma_textures;  // textures/ of its active layers, in order
    std::vector<std::filesystem::path> luma_movies;    // files/MovieData of its active layers, in order
    std::vector<std::string> languages;       // language folders it changes (UsEnglish, EuFrench, ...)
    bool own_text = true;                     // its text stands in for a language it lacks
    unsigned code_patches = 0;                // patches to the original Wii code; never applied (`problem` says so)
    std::vector<std::string> code_patch_notes;  // one per such patch, for the log: where it writes and what replaces it
    unsigned changed_files = 0;               // game files it changes with its current choices
    unsigned changed_textures = 0;            // textures its packs replace
    std::vector<ModOverlap> overlaps;         // enabled mods changing the same files or textures
    std::vector<ModOption> options;
    // Its input actions (key options, services-input): id, the name in the player's language, its default as given,
    // and that default by device (luma.h KeyOption).
    struct Action {
        std::string id;
        std::string name;
        std::string follows;
        std::string keyboard;
        std::string pad;
    };
    std::vector<Action> actions;
    std::string code_token;     // identifies this device's libraries of a .luma; empty when it has no code
    bool code_allowed = false;  // the player allowed exactly these libraries
    bool code_declined = false; // the player said Not now to exactly these libraries (code_no)
    bool code_changed = false;  // an answer is stored for other libraries than these (asked again)
    bool install_ask_never = false;  // install.ask=no: the player's DON'T ASK AGAIN to its install requests (J-SM4)
    // The player's answers by permission name, as stored (mod_consent.h reads them against the manifest's declarations).
    std::map<std::string, PermissionAnswer> permission_answers;
    // What mods.ini holds of this mod that its reading this start had nothing for (its description could not be read): the
    // lines of its choices and of its answers about code, written back as they were.
    std::string kept_choices;
    std::string kept_answers;
    // The list was read without mods.ini or the blocklist (another program held them): it is not the player's, so no mod of
    // it is on and it is never written over them.
    bool choices_unread = false;
    // The certificate files its permissions name (net.roots), each with its content's SHA-256 when the list was read; empty
    // for one that could not be read. The player's answer covers them (mod_consent.h permission_digest).
    std::map<std::string, std::string> root_hashes;
    // The permissions whose services the mod's entry library imports without LUMA_OPTIONAL, from the validator's kept
    // report (consent 1.3 `required`); empty until a check has read them. `native` is required without being listed.
    std::vector<std::string> required_permissions;
    // Texture pack details: its textures, counts per category and of this game's textures, and the categories turned
    // off (category_bit). A pack's manifest.json gives its title, author and description.
    std::shared_ptr<const std::vector<PackTexture>> pack_textures;
    bool pack_unmatched = false;  // a Dolphin pack with a picture for none of the game's textures (kept in .dolphin/)
    galaxy::textures::CategoryCounts category_textures{};
    unsigned game_textures = 0;
    bool categories_final = false;  // the game's textures were known when these were counted
    std::uint32_t categories_off = 0;
    std::string pack_title;
    std::string pack_author;
    std::string pack_description;
    // Format 1.1's description in the played language: Nebula Rich Text, or a media/*.md file's path in the package
    // (luma::is_about_file). Empty: none, and the Mods page's ABOUT shows pack_description.
    std::string pack_about;
    std::string problem;      // why it does nothing (another game, unreadable XML), or a conflict with the list
    std::string own_problem;  // its own problem, before conflicts with other mods (settle_mods)
    std::shared_ptr<const ModChanges> changes;
    bool unreadable = false;  // a folder in the mod could not be fully read (`problem` says so when nothing else does)
    // The start's check refused this package (the Mods page's mark_refused; validator.md 2): an import would refuse it
    // too, so it is never put in an exported modpack (MODQA-051).
    bool check_refused = false;
};

// The kinds of change a mod makes, as the Mods page lists them ("FILES, SETTINGS, TEXTURES"). Empty when none.
[[nodiscard]] std::string change_kinds(const ModInfo& mod);
// True when a mod changes game files, code patches or saves. Those need a restart.
[[nodiscard]] bool changes_game_files(const ModInfo& mod) noexcept;
// The textures/ and movies/ folders of the enabled mods, lowest in the list first (the last one wins).
[[nodiscard]] std::vector<std::filesystem::path> texture_folders(std::span<const ModInfo> mods);
// The categories turned off for each folder of texture_folders, in the same order.
[[nodiscard]] std::vector<std::uint32_t> texture_folder_categories_off(std::span<const ModInfo> mods);
// Recounts a pack's textures by category once the game's textures are sorted. Returns true when anything changed.
bool update_pack_categories(ModInfo& mod);
// A validator Note that only says which of a mod's change and another's is used (L305 a file, L404 a cell): for a
// mod that is off, nothing to say until it is on (luma_validate::overlap_note).
[[nodiscard]] constexpr bool overlap_note(std::uint32_t code) noexcept { return code == 305u || code == 404u; }
// What says in the mod log each .luma picture left out because the game has no texture of its name (once a run per mod
// and file; those found before it is set are said when it is). Null: none.
void set_unknown_texture_said(void (*said)(const std::string& mod_id, const std::string& file));
// The game store (game.pak) the game's textures are sorted from. Sorting starts once a mod has a pack.
void set_mods_store_file(const std::filesystem::path& store);
[[nodiscard]] std::vector<std::filesystem::path> movie_folders(std::span<const ModInfo> mods);

// Sets the mods folder, the file holding the player's choices, and the game id (boot.bin's six characters).
void set_mods_folder(const std::filesystem::path& folder, const std::filesystem::path& settings_file,
                     const std::string& game_id);
[[nodiscard]] std::filesystem::path mods_folder();
// The file given to set_mods_folder for the player's choices (empty before); its folder is the settings folder.
[[nodiscard]] std::filesystem::path mods_settings_file();
// Every mod's code is off for this run after a crash that named no mod with code on (take_safe_start); the Mods page
// says so on each mod with code. A dev mod's stays on.
void set_code_off_after_crash() noexcept;
[[nodiscard]] bool code_off_after_crash() noexcept;
// Safe start: every mod off for one start, the player's choices kept as they are. kAsked: --safe-start 1, Shift held
// as Nebula starts (Windows), or the mods folder's .safe_start; kAfterCrash: the last run crashed while mods changed
// the game, no mod's code was on and no mod was named (mod_crash.h).
enum class SafeStart : std::uint8_t { kNo, kAsked, kAfterCrash };
// The file whose presence asks for a safe start (in the mods folder; empty before set_mods_folder).
[[nodiscard]] std::filesystem::path safe_start_file();
// The crash record's file (mod_crash.h; in the mods folder, empty before set_mods_folder).
[[nodiscard]] std::filesystem::path crash_file();
// At the start, after set_mods_folder: whether this start is safe, and what the last run's crash left (the crash
// record, taken: crashed_mod, code_off_after_crash). Both files are removed so the start after is neither. Remembered;
// a later call returns the first call's answer.
SafeStart take_safe_start(bool asked);
// This run's safe start (kNo before take_safe_start).
[[nodiscard]] SafeStart safe_start() noexcept;
// The mod the last run's crash named (empty: none): off for this start, the player's choice kept unless `twice`. With
// `twice` its code crashed the game at two of its starts running, and it stays off until the player turns it on (the
// host saves the choice).
struct CrashedMod {
    std::string id;
    bool twice = false;
};
[[nodiscard]] CrashedMod crashed_mod();
// The start went well (the first scene's first frame): these mods, whose code ran at it, leave the list of mods that
// crashed at their last start.
void note_start_done(std::span<const std::string> code_mods);
// The player's blocklist: mod ids that never start, in mods-blocked.txt beside the file of the player's
// choices, kept whether or not the mod is in the folder (it is blocked again when it comes back). A blocked mod scans
// off with the reason, cannot be turned on, and its page offers UNBLOCK. Any thread.
[[nodiscard]] bool mod_blocked(std::string_view id);
// The game id given to set_mods_folder (empty before).
[[nodiscard]] std::string mods_game_id();
// The mods found, with their saved choices (Riivolution defaults when nothing is saved): enabled mods in load order
// (first wins), then disabled mods by name. An empty `game_id` means the one given to set_mods_folder.
[[nodiscard]] std::vector<ModInfo> scan_mods(const std::string& game_id = {});
// The same list for the Mods page's reading beside the running menu: it writes nothing to mods.ini (the start's scan stores
// answers kept in an older form), since a choice of the player's may be on its way to that file at the same moment.
[[nodiscard]] std::vector<ModInfo> scan_mods_beside();
// The folder the next start plays in place of `folder` (a mod's, or a pack member's): the update that waits beside it, else
// `folder` itself.
[[nodiscard]] std::filesystem::path next_start_folder(const std::filesystem::path& folder);
// Whether the mod of that session id ("<pack-id>+<mod-id>" for a pack's member) is in the mods folder now.
[[nodiscard]] bool placed_folder(const std::filesystem::path& mods_folder, const std::string& session_id);
// At the start, before anything reads the mods: a .luma's folder that was copied in or renamed by hand takes its mod's id as
// its name (and mods.ini's section with it). The name is the mod's id everywhere else, so one of another name was not found
// by the mods that need it, found none of its own files and could not keep data.
void name_folders_by_id(const std::filesystem::path& mods_folder, const std::filesystem::path& mods_file);
// The settings' lists after a new scan (`fresh`, scan_mods) while the player's draft (`drafted`) is open: the drafted
// mods still there in the draft's order with its on/off and choices; the new ones on above them in the scan's order (a
// modpack's members as pack.json lists them, MODQA-031); the new ones off at the end; every mod on before every mod
// off; `order` from 1.
[[nodiscard]] std::vector<ModInfo> merge_rescan(const std::vector<ModInfo>& drafted, const std::vector<ModInfo>& fresh);
// The library mods among `mods` (each gives functions to other mods: it ships code/<id>.lumi), by luma id. `idle` are
// the ones whose luma.json says "library": true that no mod that runs needs, directly or through another needed
// library: they are not loaded and their code does not count. A mod that gives functions without saying it is a
// library runs like any other mod.
struct Libraries {
    std::set<std::string> all;
    std::set<std::string> idle;
};
[[nodiscard]] Libraries libraries_of(const std::vector<ModInfo>& mods);
// The ids of the mods that come with the game (install_shipped_mods names them at start). A library among them is
// part of the game: it is always on, loads only while a mod that is on needs it, and is not listed on the Mods page.
void set_shipped_mods(std::set<std::string> ids);
// Dev mode (docs/modding/how-tos/reloading-a-mod-while-playing.md 4): the mods `lumalink run` plays with --mod-dev, on Windows, Linux and
// macOS; Android and iOS have none (the ids are not taken). A dev mod is its maker's own build: its code and every
// permission it declares count as allowed without asking (nothing is saved), a crash in the last run leaves its code
// on, and its code reloads while the game runs (mod_plugins.h dev_frame). Set once at launch, before any scan.
void set_dev_mods(std::vector<std::string> ids);
// Official Dev Mode's mandatory mods (--mandatory-mod, dev_session.h): their folders, imported for the session outside
// the mods folder. Each is listed first, in this order, kept on, its code and every permission it declares allowed for
// the session (as a dev mod's), and never written to the player's choices; a player's mod of the same folder name is off
// for the session, its choices kept. Set once at launch, before any scan.
// The name of a pack's member as the mods list and its settings know it: "<pack-id>+<member-id>" (no mod id holds a
// "+", and it makes no subfolder where files are named by it).
[[nodiscard]] std::string pack_member_key(std::string_view pack_id, std::string_view member_id);
void set_mandatory_mods(std::vector<std::filesystem::path> folders);
[[nodiscard]] bool mandatory_mod(std::string_view id);
// Official Dev Mode's saves (dev_session.h): when not empty, the folder the mods' own save folders go under for this
// start (in place of <mods>/.saves), so a dev session never writes a player's mod save. Set once at launch.
void set_mod_saves_folder(std::filesystem::path folder);
[[nodiscard]] const std::vector<std::string>& dev_mods();
[[nodiscard]] bool dev_mod(std::string_view id);
// The harness's own game half (luma-test, placed by tools/lumacore/luma_test.py in a harness run, which sets
// LUMA_HARNESS_PLAN): the test's instrument, not a player's mod. A start that turns mods or their code off (a safe start,
// a missing part, a crash) leaves it on, or no such start could be run as a test (it gives the steps and ends the run).
[[nodiscard]] bool harness_half(std::string_view id);
[[nodiscard]] bool built_in(const ModInfo& mod);
// A library acts for the mods that need it: each of `libraries` among `plugins` is given the permissions the player
// gave the mods that need it (through a library they need, its own needs get them too), and asks the player for none
// itself. A call it makes for one mod checks that mod's answer at the call (LumaLink's lumart_for_caller), so a mod the
// player said no to gets nothing through it. plan_mod_changes calls it.
void grant_libraries_for_users(std::vector<PluginFile>& plugins, const std::set<std::string>& libraries);
// mods.ini for these mods: order, on/off state, choices and answers.
[[nodiscard]] std::string mod_settings_text(std::span<const ModInfo> mods);
// The same written at once, for the next start: an install, an update or a crash found at the start (the files
// galaxy/ui/commit_token.h names). The Mods page's changes are ModSettings. False when the file could not be written.
bool save_mod_settings(std::span<const ModInfo> mods, ui::EngineCaller = NEBULA_ENGINE_CALLER);

// What the Mods page edits, applied with every other setting (galaxy/ui/settings_transaction.h).
struct ModSettings {
    std::vector<ModInfo> list;
    std::set<std::string> blocked;      // the mods that never start (mods-blocked.txt)
    std::set<std::string> save_copies;  // the packs that take the main save at the next start (main_save_copy_requested)
    std::string own_list;               // a list that matched no profile, kept as profile kOwnList when one takes its place
};
// The blocklist and the save copies asked for of `list`'s packs, as their files have them.
[[nodiscard]] std::set<std::string> blocked_mods();
[[nodiscard]] std::set<std::string> save_copies_of(std::span<const ModInfo> list);
// The files that hold `next`, where they differ from `now`'s. False: there is no mods folder, or a name cannot be kept.
[[nodiscard]] bool mod_settings_files(const ModSettings& next, const ModSettings& now, std::vector<settings::StagedFile>& files);
// Those files are written: `next` is what the next scan and the next start take.
void set_mods(const ModSettings& next, const ui::CommitToken&);
// `settings` made profile `n`'s (or kVanilla's): its mods on in its order with its options, every other mod off with its
// options kept, every answer kept. A list that matches no profile is kept in own_list first, so no choice is lost. False:
// there is no such profile (nothing changes then).
[[nodiscard]] bool take_profile(ModSettings& settings, unsigned n);
// Pack `pack_id`'s members back to the pack author's choices; the player's answers about code and permissions stay.
void reset_pack(ModSettings& settings, std::string_view pack_id);
// A .luma option's value in `mod`'s list line as mods.option reads it (luma::option_value's form), for the rules of
// enabled_when and visible_when; nothing for a key or button option or a key the mod has not.
[[nodiscard]] std::optional<std::string> mod_option_value(const ModInfo& mod, std::string_view key);
// Sets that line to `value`, in that form. False when the mod has no such option.
bool set_mod_option(ModInfo& mod, std::string_view key, std::string_view value);
// The choices a running mod gave one of its choice options (mods.set_option_choices), in place of its luma.json's.
// Kept in mod-choices.ini beside the choices file, so the next start's page and the kept setting know them.
struct GivenChoice {
    std::string id;
    std::string name;
};
// None given: empty (the manifest's own stand). Any thread.
[[nodiscard]] std::vector<GivenChoice> given_choices(std::string_view mod_id, std::string_view key);
// An empty list takes them away. False: the file could not be written (the run still has them). Any thread.
bool set_given_choices(std::string_view mod_id, std::string_view key, std::vector<GivenChoice> choices);
// Every list `mod_id` gave, dropped (the player forgot the removed mod's data).
void forget_given_choices(std::string_view mod_id);
// Counted up at every change by set_given_choices: the Mods page rebuilds its lists then.
[[nodiscard]] std::uint64_t given_choices_count() noexcept;
// `mod`'s choice options rebuilt by given_choices, each keeping the id it has chosen; one the list no longer has stays,
// last and marked (ModOption::gone).
void apply_given_choices(ModInfo& mod);
// Every option of `mod`'s luma.json back to its default (a modpack member's: the pack's).
void reset_mod_options(ModInfo& mod);
// The profile `settings.list` is (matching_mod_profile), an own list not written yet among them.
[[nodiscard]] std::optional<unsigned> profile_of(const ModSettings& settings);
// The mods folder read as if mods.ini held `list` and the blocklist `blocked`.
[[nodiscard]] std::vector<ModInfo> scan_mods_as(std::span<const ModInfo> list, const std::set<std::string>& blocked);

// Mod Profiles: named sets of the player's choices (which mods are on, their order and their options), as mods.ini
// keeps them, without the answers about code and permissions, which stay the player's whatever the profile. Kept in
// <mods>/.profiles/<n>.ini; the Mods page names profile n "Profile n". Profile 0 (kOwnList) is the player's own
// list, kept when a profile first takes its place. kVanilla stands for every mod off.
inline constexpr unsigned kOwnList = 0u;
inline constexpr unsigned kVanilla = 0xFFFFFFFFu;
inline constexpr unsigned kMostProfiles = 32u;
// The profiles there are, by number (kOwnList first when kept).
[[nodiscard]] std::vector<unsigned> mod_profiles();
// `mods` (the list as saved, in its order) as a new profile: its number, 0 when none could be written (kMostProfiles
// there already, or the folder unwritable).
[[nodiscard]] unsigned save_mod_profile(std::span<const ModInfo> mods);
bool delete_mod_profile(unsigned n);
// The profile whose choices `mods` are now: kVanilla when every mod is off, a profile's number, else none.
[[nodiscard]] std::optional<unsigned> matching_mod_profile(std::span<const ModInfo> mods);
// The text of a profile of `mods` (what save_mod_profile writes).
[[nodiscard]] std::string mod_profile_text(std::span<const ModInfo> mods);

// Copy Vanilla Save Here: a pack that plays from its own saves (pack_saves_own) takes the player's main save at the
// next start, in place of its own (kept beside as "<folder>.before-copy"). take_main_save_copy is the start's: true
// once when asked for `save_folder` (ModPlan::save_folder), the request then gone.
[[nodiscard]] bool main_save_copy_requested(std::string_view pack_id);
[[nodiscard]] bool main_save_copy_waits(const std::filesystem::path& save_folder);
[[nodiscard]] bool take_main_save_copy(const std::filesystem::path& save_folder);
// A text option's value as it may be kept (services-mods 8.4): UTF-8, no control character, at most `max_length` code
// points.
[[nodiscard]] bool text_option_fits(std::string_view text, std::uint32_t max_length) noexcept;
// A number option whose kept value (mods.ini) is not one of its values: outside its range or off its steps. scan_mods
// gives it its default and keeps one record for each mod, option and kept value this session; the mod log says each
// once.
struct OptionReset {
    std::string mod_id;
    std::string key;
    std::string kept;
    std::string fallback;
};
[[nodiscard]] std::vector<OptionReset> option_resets();
// Recomputes how the mods relate after a change to the list: order, duplicates, requirements, saves, conflicts (each
// mod's problem) and overlaps. scan_mods calls this last.
void settle_mods(std::vector<ModInfo>& mods);
// The Mods page's draft after settle_mods: a .luma mod on whose need is not in the list, off or not working,
// or outside its range ("THIS MOD NEEDS: ...", "... A NEWER VERSION OF: ..."), or with a conflict on and working
// ("THIS MOD CAN'T RUN WITH: ...") shows it as the player changes the list, before Apply. Not part of scan_mods: at
// a start the validator says these (L801, L802) in the mod log and leaves the mods out.
void mark_needs(std::vector<ModInfo>& mods);
// Turns a mod on (moved to the top of the enabled mods) or off (placed among the disabled mods by name), then
// renumbers the order.
// A pack's required members follow (MODQA-039): turning a member on turns them on, and turning one of them off turns
// every member of its pack off.
// `blocked`: the blocklist that counts (the Mods page's draft), null for the file's.
void set_mod_enabled(std::vector<ModInfo>& mods, std::size_t index, bool enabled,
                     const std::set<std::string>* blocked = nullptr);
// Pack `pack_id`'s members that are on, together in the pack's order (pack.json's, as an import places them) from the
// place of the highest of them (MODQA-046: turned on again from one member, that member was first).
void keep_pack_order(std::vector<ModInfo>& mods, std::string_view pack_id);

// The mods this run started with, as recorded by apply_mods, and what they changed.
struct SessionMods {
    std::vector<ModInfo> started_with;
    std::vector<std::string> active;
    unsigned files_changed = 0;
    unsigned unsupported = 0;
};
[[nodiscard]] SessionMods session_mods();
// A dev mod's luma.json as it was when this session's mods were recorded (plan_mod_changes): what Dev Mode's manifest
// reload compares the file with. Empty for any other mod or before.
[[nodiscard]] std::string session_manifest_text(std::string_view id);
// A mod changed on disk while the game runs (Dev Mode's manifest reload): the Mods page reads the list again at its next
// look, once it holds no choice not yet saved. Any thread.
void mods_changed_on_disk() noexcept;
[[nodiscard]] std::uint64_t mods_disk_generation() noexcept;
// Whether this system plays mods LumaLink has not converted (Riivolution, files, loose files): not Android or iOS, where
// such a mod is converted on a computer first (M-105).
[[nodiscard]] bool plays_unconverted_mods();
// Whether the mod folder `folder` is one such mod: no .luma package in it, and Riivolution, files or loose files.
[[nodiscard]] bool unconverted_mod(const std::filesystem::path& folder);
// What the enabled mods change at this start: each game path and the file that replaces it (the higher mod wins).
// Recording it makes it this run's mods. `language` is the folder of the language played, `store` the game's files.
struct ModPlan {
    struct File {
        std::string disc;
        std::filesystem::path host;
        std::string mod_id;  // the mod it comes from (files and merges; the cook's facts name it, mod-log 9)
    };
    std::vector<File> files;
    // Additions to shared files (a layer's merge/ folder), bottom of the list first. `disc` is the file's path in the
    // store, with ".json" added for table rows.
    std::vector<File> merges;
    // Materials that have a shader written for them. `disc` is the material name.
    std::vector<File> materials;
    // A .luma's patches by key (luma-format 5.1, `layers/<layer>/patches/<game path>.json`): bottom of the list first,
    // then layer order, then file order, as the applier takes them (docs/modding/reference/table-keys.md: the last given wins).
    struct Patch {
        std::string mod_id;
        std::string entry;  // the file in the mod, "layers/<layer>/patches/<game path>.json", to name it
        std::string disc;   // the game path as written ("StageData/AstroGalaxy/jmp/Placement/Common/ObjInfo")
        std::filesystem::path host;
    };
    std::vector<Patch> patches;
    // A .luma's texture pack pictures (`layers/<layer>/textures/**.png`, `.dds`; `disc` empty): the cooker reads each as
    // the pack reader does and names one it will not take.
    std::vector<Patch> textures;
    // Every mod whose content is used, by id, bottom of the list first (the applier's mod order).
    std::vector<std::string> used;
    // The .luma mods in use, bottom of the list first, for their shaders.
    std::vector<std::filesystem::path> luma_folders;
    std::vector<PluginFile> plugins;  // code of the .luma mods, top of the list first (the order they bind in)
    ModRows rows;
    std::vector<std::string> notes;  // what could not be applied, for the log
    unsigned code_patches = 0;
    std::filesystem::path save_folder;
    bool save_clone = true;
    std::filesystem::path save_start;  // files the mod's saves start from
};
// The language folder played (galaxy::game_language_folder: UsEnglish, EuGerman, a language pack's), used to pick a
// .luma's translated text.
void set_played_language(std::string folder);
// The folder set_played_language gave (UsEnglish before it); any thread.
[[nodiscard]] std::string played_language();
// Dev Mode: on only when the host verified a LumaLink dev session at start (--dev-session); set once before the mods
// load, read on any thread (system facts' dev_mode, the title badge, the dev corner panel).
void set_dev_mode(bool on);
[[nodiscard]] bool dev_mode();
// The session's stack fingerprint (mods 1.2's session_hash, the Mods page's STACK pill): FNV-1a 64 over Nebula's version
// and each mod of `list` as "<id>@<version>:<1|0>" (on or off; a mod with no version gives ""), joined by "\n" in list
// order, its top 32 bits as "LUMA-XXXX-XXXX" in upper-case hex. The same list on any machine gives the same text.
[[nodiscard]] std::string stack_fingerprint(const std::vector<ModInfo>& list);
// Builds the plan from the list scan_mods(game_id) returned at start, so the start scans only once. Call
// set_played_language first.
// `record_session` false (Dev Mode's tables and messages reloads): the plan alone; the session's mods, the mods on and the
// manifests a manifest reload compares with stay as the start recorded them.
[[nodiscard]] ModPlan plan_mod_changes(const galaxy::assets::AssetStore& store, const std::string& game_id,
                                         const std::string& language, std::vector<ModInfo> scanned, bool record_session = true);
// The game's placement facts (smg_game.luma-placement.json: what a stage patch's arguments by name mean), as the start
// found them: --luma-facts (Android's app unpacks them), else its package's luma folder. Empty: the cooker reads them
// beside itself (a build's bins). Set once at start, before the cook.
void set_placement_facts(const std::filesystem::path& file);
// plan_text is the plan as the cooker reads it (first line: the game id; `%facts` the placement facts when set).
// plan_signature adds the files' sizes and times, so a changed mod (or other facts) is cooked again.
[[nodiscard]] std::string plan_text(const ModPlan& plan, const std::string& game_id);
[[nodiscard]] std::string plan_signature(const ModPlan& plan, const std::string& game_id);
// Says whether a mod's running code watches its options (watch_options), so a changed option reaches it while the game
// runs. Called with no lock of this file held. Null: no mod's code watches.
void set_options_watched(bool (*watched)(std::string_view mod_id));
// True when `mods` (the current choices) differ from what this run started with; a restart applies them. An option of a
// .luma counts when a layer is chosen by it, or when the mod's code runs and does not watch its options.
[[nodiscard]] bool mods_differ_from_session(std::span<const ModInfo> mods);
// Whether going from `before` to `after` changes anything that takes a restart (which mods are on, their order, a choice
// that waits for a start): what an Apply asks a restart for.
[[nodiscard]] bool mods_restart_differs(std::span<const ModInfo> before, std::span<const ModInfo> after);
// Whether two reads of one mod offer the same things to set: its version and its options with their choices.
[[nodiscard]] bool same_mod_settings_shape(const ModInfo& a, const ModInfo& b);

// The layers with `"code": true` the mods' content is cooked with, by mod id, as their code chose them
// (mods/.cooked/code-layers: one line a mod, its id then each name, tab-separated). The scan and the plan use a code
// layer only when it is listed for its mod; a mod not listed has none on. Empty before set_mods_folder or when the file
// is missing.
using CodeLayers = std::map<std::string, std::vector<std::string>>;
[[nodiscard]] CodeLayers code_layers_record();
// Written whole, atomically. False: not written.
bool write_code_layers_record(const CodeLayers& record);
// The file that says this process was started again because a mod's code chose other layers (beside the record).
// Written before that start-again; the next start reads it once and deletes it, and does not start again for layers.
[[nodiscard]] std::filesystem::path code_layers_restart_file();

}  // namespace galaxy::mods
