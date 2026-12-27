// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// A .luma's code: native libraries the host loads next to the game module. They talk to the game through
// nebula_mod_api.h.

#include <nebula_mod_api.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace galaxy::mods {

struct PluginFile {
    std::filesystem::path path;
    std::string mod_id;
    std::string version;
    std::map<std::string, std::string> options;  // option id -> choice id
    std::string code;  // code_hash taken at start; a library that changed before it loads is not run
    std::vector<std::string> needs;  // the ids of the mods its manifest needs (those start before it)
    // The permissions the player granted it, for its declarations as they are now (mod_consent.h granted_permissions):
    // what luma_load_mod is given. Filled once when the start's plan is made.
    std::vector<std::string> granted;
    // The ones the player declined (mod_consent.h declined_permissions): an L506 for one of them is their choice, logged
    // as that and not as a fault (consent 2.3).
    std::vector<std::string> declined;
    // Its layers with `"code": true`, by name, in the manifest's order: what its layers call may choose.
    std::vector<std::string> code_layers;
};

// The SHA-256 (64 hex digits) of every file in a plugin library's folder (names and contents), so the files it ships with
// count too. Empty when the folder can't be read. The player's permission is tied to this hash.
[[nodiscard]] std::string code_hash(const std::filesystem::path& library);
// The SHA-256 of one file's content; empty when it cannot be read.
[[nodiscard]] std::string file_hash(const std::filesystem::path& file);
// The same files' hash as Nebula took it before v2 (64-bit FNV-1a, 16 hex digits): only to find that an answer stored with
// it was given for these files, which then keep it under code_hash.
[[nodiscard]] std::string old_code_hash(const std::filesystem::path& library);

// A galaxy from a .luma's luma.json.
struct GalaxyToAdd {
    std::string mod_id;
    std::string name;
    std::string map_pane;
    std::vector<std::string> open_conditions;
    int stars_to_open = 0;
    int dome = 0;
    int hungry_slot = -1;
    int hungry_star_bits = 0;
    bool has_map_position = false;
    float map_x = 0.0f;
    float map_y = 0.0f;
};

// A music track from a .luma's luma.json.
struct MusicToAdd {
    struct Place {
        std::string stage;
        int scenario = 0;
        int change_area = -1;
    };
    std::string mod_id;
    std::string name;
    std::string file;
    std::vector<Place> places;
};

// A progression table row, and a dome's comets.
struct EventFlagToSet {
    std::string mod_id;
    std::string name;
    int kind = 0;
    int a = 0;
    int b = 0;
    std::string first;
    std::string second;
};
struct CometsToSet {
    std::string mod_id;
    int dome = 0;
    std::vector<std::pair<std::string, int>> comets;
};
struct ObjectChangeToSet {
    std::string mod_id;
    int where = 0;
    std::string object;
    std::string becomes;  // empty: removed
};
struct CometLimitToSet {
    std::string mod_id;
    std::string galaxy;
    int mission = 0;
    int seconds = 0;
};

struct StageRuleToSet {
    std::string mod_id;
    std::string stage;
    int scenario = 0;
    std::vector<std::string> acts_as;
    bool own_rules = true;
};
struct PlayerConstantToSet {
    std::string mod_id;
    int character = 0;
    std::string name;
    int index = 0;
    float value = 0.0f;
};
struct TunableToSet {
    std::string mod_id;
    std::string key;  // "GameRules.cPlayerHealth"
    double value = 0.0;
};
struct SoundEffectToAdd {
    std::string mod_id;
    std::string name;
    std::string file;
};
struct PlayerAnimationToAdd {
    std::string mod_id;
    std::string name;
    std::string file;
    double rate = 1.0;
    int blend_frames = 0;
};
struct ObjectClassToSet {
    std::string mod_id;
    std::string name;
    std::string like;
};

// A power-up from data (luma::Form), for the mod that adds it.
struct FormToAdd {
    std::string mod_id;
    std::string name;
    int acts_like = 0;
    int looks_like = 0;
    int color_frame = 0;
    int frames = 0;
    std::string model;
    std::string music;
};

// A mod's achievement for this run (luma::Achievement), with text in the language played.
struct AchievementToAdd {
    std::string mod_id;  // the mod's folder name
    std::string key;     // "mod:<.luma id>/<id>", the key in achievements.ini
    std::string name;
    std::string description;
    std::string mod_name;
    bool hidden = false;
    std::string event;
    std::string event_name;
    bool has_value = false;
    std::int64_t event_value = 0;
};

// Everything the .luma mods' luma.json files set, handed to the game before it starts.
struct ModRows {
    std::vector<GalaxyToAdd> galaxies;
    std::vector<MusicToAdd> music;
    struct TextToAdd {
        std::string id;
        std::string words;  // in the language played
        std::string like;   // existing message whose talk settings a new message copies; empty: none
    };
    std::vector<TextToAdd> texts;
    std::vector<EventFlagToSet> event_flags;
    std::vector<CometsToSet> comets;
    std::vector<ObjectChangeToSet> object_changes;
    std::vector<CometLimitToSet> comet_limits;
    std::vector<StageRuleToSet> stage_rules;
    std::vector<PlayerConstantToSet> player_constants;
    std::vector<TunableToSet> tunables;
    std::vector<ObjectClassToSet> object_classes;
    std::vector<FormToAdd> forms;
    std::vector<SoundEffectToAdd> sound_effects;
    std::vector<PlayerAnimationToAdd> player_animations;
    std::vector<AchievementToAdd> achievements;
    std::map<std::string, std::string> story;

    [[nodiscard]] bool empty() const noexcept { return achievements.empty() && story.empty() && sound_effects.empty() && player_animations.empty() && stage_rules.empty() && player_constants.empty() && tunables.empty() && object_classes.empty() && forms.empty() && object_changes.empty() && comet_limits.empty() && galaxies.empty() && music.empty() && texts.empty() && event_flags.empty() && comets.empty(); }
};

// The language refusals are said in: the played language's folder name, as language_folder gives
// it ("EuGerman"); empty or unknown to the validator: UsEnglish. Set before start_plugins.
void set_message_language(std::string folder);
// What one begun mod's layers call answered, every name as it gave it (unknown ones included), in its order.
struct ChosenLayers {
    const PluginFile* plugin;
    std::vector<std::string> names;
};
// Starts the plugins and returns how many started. `game_api` is the game module's nebula_game_mod_api(); `find_symbol`
// looks up a name in the game module (null when absent). A plugin that can't start is logged and skipped.
// In two steps: every mod is bound and begun and its layers call asked (luma_begin_mod), then `choose` is given each
// begun mod's answer (it may start the game again and not return), then the rows are applied, then each begun mod
// starts (luma_start_begun) in the same order; one whose needed mod did not start is dropped (luma_drop_begun).
std::size_t start_plugins(const std::vector<PluginFile>& plugins, const ModRows& rows, const NebulaModApi* game_api,
                          void* (*find_symbol)(const char*),
                          void (*log)(const char*), void (*choose)(const std::vector<ChosenLayers>& chosen) = nullptr);
// Takes a running LumaCore mod out while the game runs (reload.md 2), from any thread: the game module takes out the
// mods that use it, then it, at the next frame's start; each one's Mods page then reads on and not running, "Taken out
// while the game runs". False: not queued (no game module with the call, or it refused the id; said in the log).
bool take_out(std::string_view mod_id);
// The game is ending (N-2020): the game module takes every running LumaCore mod out (its stop may write what it keeps
// in memory), the last started first, and the Mods page is not told. On the game thread at once; from another thread
// the game thread does it at its next frame's start, waited for at most `wait` (it may make no other frame). True: done,
// or no mod code was loaded; false: not done in `wait`, or the game module has no luma_quit_request (said in the log).
bool quit_mods(std::chrono::milliseconds wait);

// Dev mode (docs/modding/how-tos/reloading-a-mod-while-playing.md 4; the dev mods, mods.h dev_mods). Where requests and results are: <mods>/.reload (the scan passes folders whose name starts with a dot).
[[nodiscard]] std::filesystem::path reload_folder();
// A reload of a mod with code from its installed folder, as a request does (the harness's reload step). Game thread.
void reload(std::string_view mod_id);
// The same reload asked from any thread (the Mods page's "Turn them on again"): queued, each begun by dev_frame on the
// game thread once no reload is under way. Its result is the fact reload.<id> and the log line, as for `reload`.
void reload_later(std::string_view mod_id);
// Game thread, once a frame at its start: a reload_later begun, every 30 frames each dev mod's request (<id>.request)
// looked for, and a reload under way takes its next step. Without dev mods and with no reload, two tests.
void dev_frame();
// Dev Mode's textures reload (CONTRACT-M1-M2 8.3), between dev_frame (game thread) and the renderer (render thread).
// The renderer builds its texture packs' index again, from the files as they are now, whenever texture_reload_asked()
// is not the number it last took; once that index is live it says texture_reload_served with that number (at once, and
// packs_on false, when texture packs are off in the settings). Every replacement is then looked up again: a changed
// picture shows from its next upload, a few frames later.
[[nodiscard]] std::uint64_t texture_reload_asked() noexcept;
void texture_reload_served(std::uint64_t asked, bool packs_on) noexcept;
// Dev Mode's tables and messages reloads (CONTRACT-M1-M2 8.3). The host's cook of the session's mods again, run on a
// thread of the reloads' own: the mods planned again on the game's own files and cooked to a new store, which then
// stands for the attached one (AssetStore::replace_overlay). Without it (a host that cooks no mods) both kinds are
// answered not ok.
struct OverlayRecook {
    bool ok = false;
    bool restart = false;     // only a start can use the mods' files (none were attached at this start)
    std::size_t changed = 0;  // files and archives whose bytes differ from what a find gave before
    bool stage = false;       // one of them is a stage's (StageData)
    bool messages = false;    // one of them is a language's messages (<Language>/MessageData)
    std::size_t programs = 0; // shaders: the mods' programs built and loaded (those whose text changed)
    std::string why;          // not ok, or restart: why (a shader's compile error: the compiler's words)
};
// The host's cook of the session's mods again (Dev Mode's tables, messages and shaders reloads), on the reloads' worker, so
// one cook at a time and in the order asked.
// `shaders`: the mods' programs whose text changed are built and loaded before the cooked files are put in place; a
// compile error leaves the last cook and its programs as they were.
void set_overlay_recook(OverlayRecook (*recook)(bool shaders)) noexcept;
// The cook (on its thread) right before it puts its files in place: true when it still may. False: the game stopped waiting
// and has said the reload failed, so nothing may change any more.
[[nodiscard]] bool overlay_recook_turn() noexcept;
// When a recook changed messages, the game reads them again (game thread): whenever text_reload_asked() is not the number
// it last took, it reads its messages from the store as it is now and says text_reload_served with that number.
[[nodiscard]] std::uint64_t text_reload_asked() noexcept;
void text_reload_served(std::uint64_t asked) noexcept;
// Sets where unlocked mod achievements are saved (galaxy::achievements::unlock_mod, which returns true when new). When
// unset (the headless host), unlocks last only for the run.
void set_achievement_store(bool (*unlock)(std::string_view key)) noexcept;
// The running mods' achievements, in the order start_plugins received them.
[[nodiscard]] std::size_t mod_achievement_count() noexcept;
[[nodiscard]] const AchievementToAdd* mod_achievement(std::size_t index) noexcept;
// svc.achievements, game thread. register: the achievement "mod:<mod_id>/<id>" listed with the manifests' from now to the
// run's end; a key already listed takes the new words. False: the mod has its most. unlock: by its key, 1 newly (its
// index is then next_mod_achievement_unlocked's), 0 already, -1 none listed.
inline constexpr std::size_t kRegisteredAchievementsMost = 256;
[[nodiscard]] bool register_mod_achievement(std::string_view mod_id, std::string_view id, std::string_view name,
                                            std::string_view description, bool hidden);
[[nodiscard]] int unlock_mod_achievement(std::string_view key);
// The index of an achievement unlocked since the last call (by a plugin or by its event), for the pop-up; -1 if none.
[[nodiscard]] std::int32_t next_mod_achievement_unlocked() noexcept;
// The NEBULA_MOD_EVENT_* value for an event name ("star_get"), or -1.
[[nodiscard]] int mod_event_by_name(std::string_view name) noexcept;

// Why a mod's code did not start (said once, translated): one record per mod, kept from
// start_plugins for the Mods page and the mod log. Either the loader's or the order's refusal (a LumaRefusal copied,
// its values owned) or a host sentence: capitals in English, which the menu translates as every host text.
struct NotStarted {
    std::string mod_id;
    std::string library;  // the code's file name
    std::uint32_t code = 0;  // the refusal's code (L5xx, L800); 0: a host sentence
    std::vector<std::pair<std::string, std::string>> values;  // the refusal's names and values, in order
    std::string sentence;  // when code is 0
};
// A copy of the records (any thread).
[[nodiscard]] std::vector<NotStarted> plugins_not_started();
// What the Mods page shows for a mod whose code did not start, and whether it is already in the played language (a
// refusal, as the validator words it: shown as is) or a host sentence the menu translates. Empty: its code started, or
// it has none.
struct NotStartedText {
    std::string text;
    bool as_is = false;
};
[[nodiscard]] NotStartedText plugin_not_started_text(std::string_view mod_id);

// A validator code (L203 is 203) and its parameters (names and values, "T:"/"P:" values as the validator gives them)
// as luma_validate_message words them in `language` (a language folder, "UsEnglish"; empty: the played language). When
// the importer's library has no words (missing or old), the code and every parameter as given, and `worded` false.
// The mod log's host entries (J's mod_log.cpp).
struct ValidatorText {
    std::string text;
    bool worded = false;
};
[[nodiscard]] ValidatorText validator_text(std::uint32_t code, const std::vector<std::pair<std::string, std::string>>& values,
                                           std::string_view language = {});

// The mod id of the plugin containing `address`, or null.
[[nodiscard]] const char* plugin_at(const void* address) noexcept;

}  // namespace galaxy::mods
