// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/mod_plugins.h"
#include "galaxy/dev_session.h"
#include "galaxy/mod_import.h"
#include "galaxy/mod_load_sentence.h"
#include "galaxy/path_text.h"
#include "galaxy/mods.h"

#include "galaxy/luma.h"
#include "galaxy/host_extension.h"
#include "galaxy/luma_guard_host.h"
#include "galaxy/luma_input_service.h"
#include "galaxy/luma_services_host.h"
#include "galaxy/luma_mods_service.h"
#include "galaxy/mod_log.h"
#include "galaxy/mod_reload_rules.h"
#include "galaxy/mod_worker.h"
#include "../../crates/nebula-import/include/nebula_switch.h"
#include <luma_host.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstring>
#include <deque>
#include <string>
#include <filesystem>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <atomic>
#include <mutex>
#include <thread>
#include <string_view>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include "galaxy/windows_later.h"
#include "galaxy/windows_paths.h"
#else
#include <cerrno>
#include <csignal>
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace galaxy::mods {
namespace {

struct Loaded {
    std::string mod_id;
    std::string library;  // the code's file name (a LumaCore mod's; its Mods page names it once taken out)
    std::string version;
    std::map<std::string, std::string> options;
    void* module = nullptr;
};

std::vector<std::unique_ptr<Loaded>> g_loaded;
NebulaModApi g_api{};
void* (*g_find_symbol)(const char*) = nullptr;
void (*g_log)(const char*) = nullptr;
// The running mods' achievements; those unlocked and not yet shown, in order.
std::vector<AchievementToAdd> g_achievements;
// The achievements mods register as they run (svc.achievements), listed after the manifests'. Game thread. A deque: an
// entry's words stay where they are as others are added.
std::deque<AchievementToAdd> g_registered;
// Each one known to be unlocked (now or in an earlier run): an event that matches it again costs nothing.
std::unique_ptr<std::atomic<bool>[]> g_achievement_done;
// Per event: the achievements whose "when" names it (their indexes), and how many of them are still locked. Its
// callback goes once none is (M-112). Each achievement's event, or -1.
std::vector<std::uint32_t> g_on_event[NEBULA_MOD_EVENT_COUNT];
std::atomic<std::uint32_t> g_locked_on_event[NEBULA_MOD_EVENT_COUNT];
std::vector<int> g_event_of;
bool (*g_achievement_store)(std::string_view key) = nullptr;
std::mutex g_unlocked_mutex;
std::vector<std::int32_t> g_unlocked;
// Each mod whose code did not start, and why; written by start_plugins, read by the Mods page.
std::mutex g_not_started_mutex;
std::vector<NotStarted> g_not_started;

// Reloads (reload.md 4), all on the game thread. The start's list and the ids started, in start order, kept for them.
std::vector<PluginFile> g_plugins;
std::vector<std::string> g_started;
std::uint32_t g_dev_frames = 0;
std::size_t g_copies = 0;  // running copies made for reloads: the next one's number follows the start's
// What a code reload's check found for one mod: `hash` is the code it read, `ok` whether that code may be loaded.
struct CheckedCode {
    std::string id;
    std::string hash;
    bool ok = false;
    std::string why;
};
// A code reload's check on the worker, before anything is taken out: done once `mods` is whole.
struct CodeCheck {
    std::atomic<bool> done{false};
    std::vector<CheckedCode> mods;  // the mod asked for first
};
struct Reload {
    std::string id;
    std::string n = "null";        // the request's number, as JSON
    std::filesystem::path mark;    // the request's .taken file, gone once it is answered
    std::shared_ptr<CodeCheck> check;  // under way
    std::vector<CheckedCode> checked;  // its answer
    std::uint32_t out_at = 0;          // the frame the take-out was asked
    galaxy::dev_session::ReloadKind kind = galaxy::dev_session::ReloadKind::Code;
    std::vector<std::string> out;  // the ids taken out for it, as the game told them
    std::uint32_t frames = 0;      // frames since it was asked
    bool asked = false;            // a take-out was asked (the mod was running)
    std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();  // its time: mods 1.2's stats
};
std::optional<Reload> g_reload;
// A manifest reload's check, on a thread of its own (the validator may take a while): done once its result is set.
struct ManifestCheck {
    std::atomic<bool> done{false};
    bool ok = false;
    bool restart = false;
    bool live = false;  // a part the Mods page shows changed
    std::size_t count = 0;
    std::string why;
};
// A tables, messages or shaders reload's cook (set_overlay_recook), on a thread of its own: done once `result` is set.
struct RecookJob {
    std::atomic<bool> done{false};
    std::atomic<bool> begun{false};
    std::chrono::steady_clock::time_point began{};  // set before `begun`
    reload_rules::CookTurn turn;
    OverlayRecook result;
};
// A content reload under way (8.3: every kind but code), one at a time, and never beside a code reload.
struct ContentReload {
    std::string id;
    galaxy::dev_session::ReloadRequest request;
    std::filesystem::path mark;    // the request's .taken file, gone once it is answered
    std::uint64_t ticket = 0;      // textures: the number asked of the renderer (texture_reload_asked)
    std::size_t count = 0;
    std::string why;               // said with an ok result (what is not in use until a restart)
    bool restart = false;
    std::uint32_t frames = 0;
    std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
    std::shared_ptr<ManifestCheck> check;  // manifest
    std::shared_ptr<RecookJob> recook;     // tables, messages, shaders
    std::uint32_t asked_at = 0;            // tables, messages: the frame the game was asked to read its messages again
};
std::optional<ContentReload> g_content;
// The reloads asked and not begun: reload_later's (any thread) and those asked while another ran (M-154), each with its
// request; dev_frame begins the first once no reload is under way.
struct Later {
    std::string id;
    galaxy::dev_session::ReloadRequest request;
    std::filesystem::path mark;
};
std::mutex g_later_mutex;
std::vector<Later> g_later;  // at most reload_rules::kMostWaiting
// How long a reload waits for a cook and for a check.
std::chrono::milliseconds g_cook_limit{120000};
std::chrono::milliseconds g_check_limit{60000};
galaxy::modlog::ImportCheck (*g_check_code)(const std::filesystem::path&, const std::vector<galaxy::modlog::StartPackage>&) =
    &galaxy::modlog::check_import;
thread_local RecookJob* t_cook = nullptr;  // the cook this thread runs now

std::string seconds_text(std::chrono::milliseconds time) {
    return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(time).count()) + " seconds";
}

// The reloads' worker. Never destroyed: the process may end while a cook runs.
Worker& worker() {
    static Worker& one = *new Worker;
    return one;
}
// The textures reload's handoff (mod_plugins.h texture_reload_asked): the number asked, and the last the renderer served.
std::atomic<std::uint64_t> g_textures_asked{0};
std::atomic<std::uint64_t> g_textures_served{0};
std::atomic<bool> g_textures_packs_on{true};
// Tables, messages and shaders (set_overlay_recook, text_reload_asked).
std::atomic<OverlayRecook (*)(bool)> g_recook{nullptr};
std::atomic<std::uint64_t> g_text_asked{0};
std::atomic<std::uint64_t> g_text_served{0};

// NebulaModEvent's names in lower case, in its order: what an achievement's "when" names.
constexpr const char* kEventNames[] = {
    "frame", "stage_frame", "stage_start", "player_damage", "player_miss", "power_up", "coin", "star_bit", "star_get",
    "cutscene_start", "cutscene_end", "actor_appear", "actor_kill", "player_spin", "player_jump", "player_land", "pause",
    "stage_end", "game_save", "power_star_appear", "talk_line", "talk_choice", "cutscene_part", "camera_change",
    "sound_start", "effect_start", "screen", "actor_message", "player_action", "purple_coin", "star_chip", "checkpoint",
    "launch_star", "grand_star", "hungry_luma", "file_load", "file_new",
};
static_assert(sizeof(kEventNames) / sizeof(kEventNames[0]) == NEBULA_MOD_EVENT_COUNT, "an event without its name");

bool unlock_achievement_at(std::size_t index) {
    if (index >= g_achievements.size() || g_achievement_done[index].exchange(true)) return false;
    if (index < g_event_of.size() && g_event_of[index] >= 0) g_locked_on_event[g_event_of[index]].fetch_sub(1u);
    if (g_achievement_store != nullptr && !g_achievement_store(g_achievements[index].key)) return false;
    const std::lock_guard<std::mutex> lock(g_unlocked_mutex);
    g_unlocked.push_back(static_cast<std::int32_t>(index));
    return true;
}

void say(const std::string& text);

// An event some achievement's "when" names: each locked one on it that it matches is unlocked. What the event carries
// is not changed. Once every achievement on it is unlocked, the callback goes, and the game raises the event for them
// no more.
void achievement_event(const NebulaModEventData* data, void* user) {
    const int event = static_cast<int>(reinterpret_cast<std::intptr_t>(user));
    for (const std::uint32_t i : g_on_event[event]) {
        if (g_achievement_done[i].load(std::memory_order_acquire)) continue;
        const AchievementToAdd& achievement = g_achievements[i];
        if (!achievement.event_name.empty() && (data->name == nullptr || achievement.event_name != data->name)) continue;
        if (achievement.has_value && achievement.event_value != data->value) continue;
        (void)unlock_achievement_at(i);
    }
    if (g_locked_on_event[event].load(std::memory_order_acquire) == 0u && g_api.unsubscribe != nullptr &&
        g_api.unsubscribe(static_cast<NebulaModEvent>(event), achievement_event, user) == 0) {
        say(std::string("achievements: none waits for ") + kEventNames[event] + " now");
    }
}

void say(const std::string& text) {
    if (g_log != nullptr) g_log(text.c_str());
}

void* open_library(const std::filesystem::path& path) {
#if defined(_WIN32)
    // Beside it first, for what it brings; the game module is found already loaded. A path of any length (library_path).
    void* const library = LoadLibraryExW(galaxy::windows::library_path(path.wstring()).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
#else
    void* const library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
    galaxy::luma_guard::add_library(library);  // a fault in its code, called by any mod, is a mod's
    return library;
}

std::uint64_t own_process() {
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

// Whether a process of this number runs now (another game's copies and marks are its own).
bool process_runs(std::uint64_t id) {
#if defined(_WIN32)
    HANDLE const process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(id));
    if (process == nullptr) return GetLastError() == ERROR_ACCESS_DENIED;
    const bool runs = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return runs;
#else
    return kill(static_cast<pid_t>(id), 0) == 0 || errno == EPERM;
#endif
}

// The process number a name of this host's begins with ("1234-5"); nothing for any other name.
std::optional<std::uint64_t> process_of(std::string_view name) {
    const std::size_t end = name.find('-');
    if (end == 0u || end == std::string_view::npos || end > 10u) return std::nullopt;
    std::uint64_t id = 0;
    for (const char c : name.substr(0, end)) {
        if (c < '0' || c > '9') return std::nullopt;
        id = id * 10u + static_cast<std::uint64_t>(c - '0');
    }
    return id;
}

std::filesystem::path copies_folder() {
    return galaxy::mods::mods_folder() / ".cooked" / "code";
}

// The copies (running_copy) of games that have ended.
void clear_old_copies() {
    namespace fs = std::filesystem;
    std::error_code error;
    for (auto it = fs::directory_iterator(copies_folder(), error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::optional<std::uint64_t> owner = process_of(galaxy::path_text(it->path().filename()));
        if (owner && *owner != own_process() && process_runs(*owner)) continue;
        std::error_code remove_error;
        fs::remove_all(it->path(), remove_error);
    }
}

// The library a plugin runs from: a copy of its folder's files (mods/.cooked/code/<process>-<n>). What is hashed is then what
// is loaded, whatever happens to the mod's folder between the two, and that folder stays free to update or remove while the
// game runs. Empty, with why in `problem`: no copy could be made, and the mod does not start (M-20).
std::filesystem::path running_copy(const std::filesystem::path& library, std::size_t index, std::string& problem) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path folder = copies_folder() / (std::to_string(own_process()) + "-" + std::to_string(index));
    fs::remove_all(folder, error);
    error.clear();
    fs::create_directories(folder, error);
    if (!error) {
        for (auto it = fs::directory_iterator(library.parent_path(), error); !error && it != fs::directory_iterator(); it.increment(error)) {
            std::error_code kind_error;
            if (!it->is_regular_file(kind_error)) continue;
            fs::copy_file(it->path(), folder / it->path().filename(), fs::copy_options::overwrite_existing, error);
            if (error) break;
        }
    }
    const fs::path copy = folder / library.filename();
    if (!error && fs::is_regular_file(copy, error)) return copy;
    problem = error ? error.message() : galaxy::path_text(library.filename()) + " is not there";
    return {};
}

void close_library(void* module) {
    galaxy::luma_guard::remove_library(module);
#if defined(_WIN32)
    FreeLibrary(static_cast<HMODULE>(module));
#else
    dlclose(module);
#endif
}

void* symbol_in(void* module, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(module), name));
#else
    return dlsym(module, name);
#endif
}

// The game's loader closes a LumaCore mod's library itself, when none of its code can run any more
// (docs/modding/reference/lumascript/compiled-form.md).
extern "C" void close_luma_library(void* module) {
    close_library(module);
}

// A LumaCore refusal in the validator's own words: luma_validate_message from the importer's
// library (nebula_import.dll beside the game on Windows, libnebula_import.so in the app on Android and Linux; on Apple
// the importer is linked into the program, platform/apple/metal.cmake, and called directly). Without
// it the line gives the code and every parameter as the loader gave them, never nothing, and the log says once why.
// On Windows the library's own dependencies (its C runtime) come from System32: with the application folder alone the
// loader does not find them.
std::string load_error();
using ValidateMessage = const char* (*)(std::uint16_t code, const char* const* names, const char* const* values,
                                        std::uint32_t count, const char* language);
#if defined(__APPLE__)
extern "C" const char* luma_validate_message(std::uint16_t code, const char* const* names, const char* const* values,
                                             std::uint32_t count, const char* language);
#else
// The importer's library, loaded once, whichever thread asks first; one that asks meanwhile waits for it (M-19). `why`
// says what kept it from loading.
struct ImporterLibrary {
    void* module = nullptr;
    std::string why;
};

const ImporterLibrary& importer_library() {
    static const ImporterLibrary found = [] {
        ImporterLibrary library;
#if defined(_WIN32)
        library.module = ::galaxy::win::load_beside_program(L"nebula_import.dll");
        if (library.module == nullptr) library.why = "nebula_import.dll did not load (" + load_error() + ")";
#else
        library.module = dlopen("libnebula_import.so", RTLD_NOW | RTLD_LOCAL);
        if (library.module == nullptr) library.why = "libnebula_import.so did not load (" + load_error() + ")";
#endif
        return library;
    }();
    return found;
}
#endif

ValidateMessage validate_message() {
    static const ValidateMessage found = [] {
        ValidateMessage message = nullptr;
        std::string why;
#if defined(__APPLE__)
        message = &luma_validate_message;
#else
        const ImporterLibrary& importer = importer_library();
        why = importer.why;
        if (importer.module != nullptr) {
            message = reinterpret_cast<ValidateMessage>(symbol_in(importer.module, "luma_validate_message"));
        }
#endif
        if (message == nullptr) {
            say("refusals are given as codes: " + (why.empty() ? std::string("the importer has no luma_validate_message") : why));
        }
        return message;
    }();
    return found;
}

std::string& message_language() {
    static std::string language;
    return language;
}

std::string refusal_text(const LumaRefusal& refusal) {
    const char* values[LUMA_REFUSAL_MOST] = {};
    const std::uint32_t count = refusal.count < LUMA_REFUSAL_MOST ? refusal.count : LUMA_REFUSAL_MOST;
    for (std::uint32_t i = 0; i < count; ++i) values[i] = refusal.values[i];
    if (const ValidateMessage message = validate_message(); message != nullptr) {
        const std::string& language = message_language();
        return message(refusal.code, refusal.names, values, count, language.empty() ? "UsEnglish" : language.c_str());
    }
    std::string text = "L" + std::to_string(refusal.code);
    for (std::uint32_t i = 0; i < count; ++i) {
        text += std::string(" ") + (refusal.names[i] != nullptr ? refusal.names[i] : "?") + "=" + values[i];
    }
    return text;
}

// A record kept for the Mods page, once per mod (the first reason is the one the log said).
void keep_not_started(NotStarted record) {
    const std::lock_guard<std::mutex> lock(g_not_started_mutex);
    for (const NotStarted& kept : g_not_started) {
        if (kept.mod_id == record.mod_id) return;
    }
    g_not_started.push_back(std::move(record));
}

// A LumaCore mod the game module took out while the game runs (reload.md 2; luma_set_taken_out, on the game thread):
// no longer started, so its Mods page reads on and not running, with why. The module closes its library.
void taken_out(const char* mod_id) {
    NotStarted record;
    record.mod_id = mod_id;
    record.sentence = "TAKEN OUT WHILE THE GAME RUNS";
    for (auto it = g_loaded.begin(); it != g_loaded.end(); ++it) {
        if ((*it)->mod_id == record.mod_id) {
            record.library = (*it)->library;
            g_loaded.erase(it);
            break;
        }
    }
    say(record.mod_id + " taken out while the game runs");
    if (g_reload) g_reload->out.push_back(record.mod_id);
    g_started.erase(std::remove(g_started.begin(), g_started.end(), record.mod_id), g_started.end());
    keep_not_started(std::move(record));
}

// A reload's new outcome replaces the one kept for the Mods page.
void forget_not_started(const std::string& mod_id) {
    const std::lock_guard<std::mutex> lock(g_not_started_mutex);
    g_not_started.erase(std::remove_if(g_not_started.begin(), g_not_started.end(), [&](const NotStarted& r) { return r.mod_id == mod_id; }),
                        g_not_started.end());
}

// The reload requests an earlier game took and never answered (below, with the reloads).
void answer_abandoned();

// A mod's code did not start for a reason the host words: `logged` to the log as before, `sentence` (host capitals,
// a row of the text table) for the Mods page.
void not_started(const PluginFile& file, const std::string& logged, std::string sentence) {
    say(logged);
    NotStarted record;
    record.mod_id = file.mod_id;
    record.library = galaxy::path_text(file.path.filename());
    record.sentence = std::move(sentence);
    keep_not_started(std::move(record));
}

// A mod's code was refused by the loader or the order: the refusal said in the played language, and kept whole.
void not_started(const PluginFile& file, const LumaRefusal& refusal) {
    // An L506 for a permission the player declined is their choice, not a fault: the log says so (consent.md 2.3).
    std::string declined;
    if (refusal.code == 506u) {
        const std::uint32_t named = refusal.count < LUMA_REFUSAL_MOST ? refusal.count : LUMA_REFUSAL_MOST;
        for (std::uint32_t i = 0; i < named; ++i) {
            if (refusal.names[i] == nullptr || refusal.values[i] == nullptr || std::string_view(refusal.names[i]) != "permission") continue;
            std::string_view permission(refusal.values[i]);
            if (permission.substr(0, 2) == "T:") permission.remove_prefix(2);
            if (std::find(file.declined.begin(), file.declined.end(), permission) != file.declined.end()) declined = permission;
        }
    }
    say(declined.empty() ? refusal_text(refusal) : file.mod_id + " is off: the player did not allow " + declined);
    NotStarted record;
    record.mod_id = file.mod_id;
    record.library = galaxy::path_text(file.path.filename());
    record.code = refusal.code;
    const std::uint32_t count = refusal.count < LUMA_REFUSAL_MOST ? refusal.count : LUMA_REFUSAL_MOST;
    for (std::uint32_t i = 0; i < count; ++i) {
        record.values.emplace_back(refusal.names[i] != nullptr ? refusal.names[i] : "?", refusal.values[i] != nullptr ? refusal.values[i] : "");
    }
    keep_not_started(std::move(record));
}

std::string load_error() {
#if defined(_WIN32)
    const DWORD code = GetLastError();
    // The two a plugin's author meets: it needs a library that isn't there, or a game function this game doesn't have.
    if (code == ERROR_MOD_NOT_FOUND) return "a library it needs isn't there";
    if (code == ERROR_PROC_NOT_FOUND) return "it was built for another version of the game";
    if (code == ERROR_BAD_EXE_FORMAT) return "it is not for this kind of computer";
    return "error " + std::to_string(code);
#else
    const char* text = dlerror();
    return text != nullptr ? text : "unknown";
#endif
}

}  // namespace

// load_error()'s words as the Mods page says them: plugin_load_sentence (galaxy/mod_load_sentence.h).


std::size_t start_plugins(const std::vector<PluginFile>& plugins, const ModRows& rows, const NebulaModApi* game_api,
                          void* (*find_symbol)(const char*),
                          void (*log)(const char*), void (*choose)(const std::vector<ChosenLayers>& chosen)) {
    g_log = log;
    g_find_symbol = find_symbol;
    answer_abandoned();
    // LumaCore.service: the module asks the host, which asks its extensions (the harness's own service while a test runs).
    // An extension's service (the harness's) needs no permission; the other services name theirs here
    // (compiled-form.md).
    using ServiceFinder = const void* (*)(const char*, std::uint32_t, std::uint32_t, const char**);
    if (const auto give = reinterpret_cast<void (*)(ServiceFinder)>(find_symbol != nullptr ? find_symbol("luma_set_service_finder") : nullptr)) {
        give([](const char* name, std::uint32_t major, std::uint32_t minor, const char** permission) -> const void* {
            if (permission != nullptr) *permission = nullptr;
            return galaxy::extensions::service(name, major, minor);
        });
    }
    // A mod taken out while the game runs (reload.md 2) is told to the host, which forgets it as started.
    if (const auto told = reinterpret_cast<LumaSetTakenOut>(find_symbol != nullptr ? find_symbol("luma_set_taken_out") : nullptr)) {
        told([](const char* mod_id) { taken_out(mod_id); });
    }
    // The guard: its fault handler before any mod's code runs. Off, a fault in a mod's code reaches the crash
    // report, which names the mod.
    if (!plugins.empty() && !galaxy::luma_guard::install(find_symbol)) {
        if (g_log != nullptr) g_log("mods: the guard is off (the game module or the system did not take it); a fault in a mod's code ends the game with its report");
    }
    // LumaCore's services: the module's own, the host's, then the extensions' test ones (services/registry.md 13).
    if (!plugins.empty()) {
        galaxy::luma_services::provide_all(find_symbol, log, {});
    }
    // The mods' key options are the player's to bind on CONTROLS, a mod with code or not (services/input.md).
    galaxy::luma_input::declare_actions(log);
    if (plugins.empty() && rows.empty()) return 0;
    if (game_api == nullptr || game_api->size < sizeof(NebulaModApi)) {
        say("the game module has no plugin interface");
        return 0;
    }
    g_api = *game_api;
    // The rows of the layers in use: after every mod's layers call was answered and the host kept the start going.
    const auto apply_rows = [&] {
        g_achievements = rows.achievements;
        g_achievement_done = std::make_unique<std::atomic<bool>[]>(g_achievements.size());
        {
            g_event_of.assign(g_achievements.size(), -1);
            for (std::vector<std::uint32_t>& on : g_on_event) on.clear();
            for (std::size_t i = 0; i < g_achievements.size(); ++i) {
                const AchievementToAdd& achievement = g_achievements[i];
                if (achievement.event.empty()) continue;
                const int event = mod_event_by_name(achievement.event);
                if (event < 0) {
                    say(achievement.mod_id + ": the achievement " + achievement.key + " waits for an event the game has not: " + achievement.event);
                    continue;
                }
                g_event_of[i] = event;
                g_on_event[event].push_back(static_cast<std::uint32_t>(i));
            }
            for (int event = 0; event < NEBULA_MOD_EVENT_COUNT; ++event) {
                g_locked_on_event[event].store(static_cast<std::uint32_t>(g_on_event[event].size()), std::memory_order_release);
                if (g_on_event[event].empty()) continue;
                if (g_api.subscribe(static_cast<NebulaModEvent>(event), achievement_event, reinterpret_cast<void*>(static_cast<std::intptr_t>(event))) != 0) {
                    const AchievementToAdd& first = g_achievements[g_on_event[event].front()];
                    say(first.mod_id + ": the achievement " + first.key + " cannot wait for " + first.event);
                }
            }
        }
        for (const ModRows::TextToAdd& text : rows.texts) {
            if (text.like.empty()) {
                g_api.add_text(text.id.c_str(), text.words.c_str());
            } else {
                g_api.add_text_like(text.id.c_str(), text.words.c_str(), text.like.c_str());
            }
        }
        for (const GalaxyToAdd& galaxy : rows.galaxies) {
            NebulaGalaxy row{};
            row.size = sizeof(row);
            row.name = galaxy.name.c_str();
            row.map_pane = galaxy.map_pane.empty() ? nullptr : galaxy.map_pane.c_str();
            std::vector<std::string> conditions = galaxy.open_conditions;
            if (galaxy.hungry_slot >= 0 && conditions.size() < 3u) conditions.push_back("StarPiece" + galaxy.name);
            for (std::size_t i = 0; i < conditions.size(); ++i) row.open_condition[i] = conditions[i].c_str();
            row.stars_to_open = galaxy.stars_to_open;
            row.dome = galaxy.dome;
            row.has_map_position = galaxy.has_map_position ? 1 : 0;
            row.map_position[0] = galaxy.map_x;
            row.map_position[1] = galaxy.map_y;
            const int32_t added = g_api.add_galaxy(&row);
            if (added == -2) {
                say(galaxy.mod_id + ": the galaxy " + galaxy.name + " is left out: it has no StageData/" + galaxy.name + "/" + galaxy.name +
                    "Scenario.arc");
                continue;
            }
            if (added != 0) {
                say(galaxy.mod_id + ": the galaxy " + galaxy.name + " can't be added: its name clashes with one the game has");
                continue;
            }
            if (galaxy.hungry_slot >= 0 && g_api.add_hungry_luma(galaxy.name.c_str(), galaxy.hungry_slot, galaxy.hungry_star_bits) != 0) {
                say(galaxy.mod_id + ": the hungry Luma for " + galaxy.name + " can't be added");
            }
        }
        for (const EventFlagToSet& flag : rows.event_flags) {
            if (g_api.set_event_flag(flag.name.c_str(), flag.kind, flag.a, flag.b, flag.first.empty() ? nullptr : flag.first.c_str(), flag.second.empty() ? nullptr : flag.second.c_str()) != 0) {
                say(flag.mod_id + ": the row " + flag.name + " can't be set");
            }
        }
        // By dome number, so a mod's further domes come in the order the game data takes them (the next dome after the last).
        std::vector<const CometsToSet*> comet_domes;
        for (const CometsToSet& dome : rows.comets) comet_domes.push_back(&dome);
        std::stable_sort(comet_domes.begin(), comet_domes.end(), [](const CometsToSet* a, const CometsToSet* b) { return a->dome < b->dome; });
        for (const CometsToSet* dome_row : comet_domes) {
            const CometsToSet& dome = *dome_row;
            std::vector<const char*> galaxies;
            std::vector<std::int32_t> coins;
            for (const auto& [galaxy, coin] : dome.comets) {
                galaxies.push_back(galaxy.c_str());
                coins.push_back(coin);
            }
            if (g_api.set_comet_schedule(dome.dome, galaxies.data(), coins.data(), static_cast<std::int32_t>(galaxies.size())) != 0) {
                say(dome.mod_id + ": the comets of dome " + std::to_string(dome.dome) + " can't be set");
            }
        }
        for (const ObjectChangeToSet& change : rows.object_changes) {
            if (g_api.set_object_change(change.where, change.object.c_str(), change.becomes.empty() ? nullptr : change.becomes.c_str()) != 0) {
                say(change.mod_id + ": the object " + change.object + " can't be changed");
            }
        }
        for (const CometLimitToSet& limit : rows.comet_limits) {
            if (g_api.set_comet_time_limit(limit.galaxy.c_str(), limit.mission, limit.seconds) != 0) {
                say(limit.mod_id + ": the time limit of " + limit.galaxy + " can't be set");
            }
        }
        for (const StageRuleToSet& rule : rows.stage_rules) {
            for (const std::string& name : rule.acts_as) g_api.set_stage_rules(rule.stage.c_str(), rule.scenario, name.c_str(), 1);
            if (!rule.own_rules) g_api.set_stage_rules(rule.stage.c_str(), rule.scenario, nullptr, 0);
        }
        // A number past what a number holds (1e999 in luma.json reads as infinite) changes nothing, and is named as such.
        for (const PlayerConstantToSet& constant : rows.player_constants) {
            if (!std::isfinite(constant.value)) {
                say(constant.mod_id + ": " + constant.name + " is set to a number too large to hold");
            } else if (g_api.set_player_constant(constant.character, constant.name.c_str(), constant.index, constant.value) != 0) {
                say(constant.mod_id + ": the player has no number " + constant.name);
            }
        }
        // The tunables lift is gone: a number is named by LumaCore's number() and set by set_number() from a
        // mod's code. Each old row is said, never dropped unsaid.
        for (const TunableToSet& tunable : rows.tunables) {
            say(tunable.mod_id + ": " + tunable.key + " is not set: tuning numbers are set by a mod's code (LumaCore set_number)");
        }
        for (const auto& [key, value] : rows.story) {
            if (g_api.set_story(key.c_str(), value.c_str()) != 0) say("the story has no " + key);
        }
        for (const SoundEffectToAdd& sound : rows.sound_effects) {
            if (g_api.add_sound_effect(sound.name.c_str(), sound.file.c_str()) != 0) {
                say(sound.mod_id + ": the sound " + sound.name + " can't be added");
            }
        }
        for (const PlayerAnimationToAdd& animation : rows.player_animations) {
            if (g_api.add_player_animation(animation.name.c_str(), animation.file.c_str(), static_cast<float>(animation.rate), animation.blend_frames) != 0) {
                say(animation.mod_id + ": the player animation " + animation.name + " can't be added");
            }
        }
        for (const ObjectClassToSet& object : rows.object_classes) {
            if (!object.like.empty() && g_api.set_object_class(object.name.c_str(), object.like.c_str()) != 0) {
                say(object.mod_id + ": the object " + object.name + " can't be added");
            }
        }
        // Power-ups from data.
        for (const FormToAdd& row : rows.forms) {
            NebulaPowerUpClass form{};
            form.size = sizeof(NebulaPowerUpClass);
            form.name = row.name.c_str();
            form.frames = row.frames;
            form.music = row.music.empty() ? nullptr : row.music.c_str();
            form.color_frame = row.color_frame;
            form.model = row.model.empty() ? nullptr : row.model.c_str();
            form.looks_like = row.looks_like;
            form.acts_like = row.acts_like;
            if (g_api.add_power_up(&form) < 0) {
                say(row.mod_id + ": the form " + row.name + " can't be added");
            }
        }
        for (const MusicToAdd& track : rows.music) {
            if (g_api.add_music(track.name.c_str(), track.file.c_str()) != 0) {
                say(track.mod_id + ": the music " + track.name + " can't be added: its name is the game's");
                continue;
            }
            for (const MusicToAdd::Place& place : track.places) {
                if (place.change_area >= 0) {
                    g_api.set_area_music(place.stage.c_str(), place.change_area, track.name.c_str());
                } else {
                    g_api.set_stage_music(place.stage.c_str(), place.scenario, track.name.c_str());
                }
            }
        }
    };
    {
        const std::lock_guard<std::mutex> lock(g_not_started_mutex);
        g_not_started.clear();
    }
    // The needs order (compiled-form.md): a mod's needed mods start before it; otherwise the list's order. `index`
    // stays the mod's place in the list, its order for hooks and who wins. A cycle starts none of its mods, each named
    // (L800).
    std::vector<std::size_t> sequence;
    std::vector<bool> placed(plugins.size(), false);
    const auto listed = [&plugins](const std::string& id) {
        return std::any_of(plugins.begin(), plugins.end(), [&id](const PluginFile& p) { return galaxy::mods::key_names_mod(p.mod_id, id); });
    };
    const auto ready = [&](std::size_t i) {
        for (const std::string& need : plugins[i].needs) {
            if (!listed(need)) continue;  // the host's own check (mods.cpp) has said it is missing
            for (std::size_t j = 0; j < plugins.size(); ++j) {
                if (galaxy::mods::key_names_mod(plugins[j].mod_id, need) && j != i && !placed[j]) return false;  // a need on itself orders nothing
            }
        }
        return true;
    };
    for (bool more = true; more;) {
        more = false;
        for (std::size_t i = 0; i < plugins.size(); ++i) {
            if (placed[i] || !ready(i)) continue;
            placed[i] = true;
            sequence.push_back(i);
            more = true;
            break;  // again from the top, so the list's order holds wherever the needs allow
        }
    }
    // The shortest cycle of needs from plugins[own] back to it among the listed mods, as the validator's L800 names it
    // (luma-validate need_cycle: breadth first, each mod's needs in its own order): the ids with the mod first and
    // last, or none.
    const auto cycle_through = [&plugins](std::size_t own) {
        const std::string& id = plugins[own].mod_id;
        const auto other_mod = [&plugins, &id](const std::string& want) -> const PluginFile* {
            if (galaxy::mods::key_names_mod(id, want)) return nullptr;
            for (const PluginFile& p : plugins) {
                if (galaxy::mods::key_names_mod(p.mod_id, want)) return &p;
            }
            return nullptr;
        };
        std::vector<std::pair<std::string, std::string>> from;  // each id reached, with the id it was reached from
        const auto reached_from = [&from](const std::string& want) -> const std::string* {
            for (const auto& f : from) {
                if (f.first == want) return &f.second;
            }
            return nullptr;
        };
        std::vector<std::string> queue;
        for (const std::string& n : plugins[own].needs) {
            if (other_mod(n) != nullptr && reached_from(n) == nullptr) {
                from.emplace_back(n, id);
                queue.push_back(n);
            }
        }
        for (std::size_t q = 0; q < queue.size(); ++q) {
            const std::string at = queue[q];
            for (const std::string& n : other_mod(at)->needs) {
                if (galaxy::mods::key_names_mod(id, n)) {
                    std::vector<std::string> chain{id, at};
                    for (std::string walk = at; *reached_from(walk) != id; walk = chain[1]) {
                        chain.insert(chain.begin() + 1, *reached_from(walk));
                    }
                    chain.push_back(id);
                    return chain;
                }
                if (other_mod(n) != nullptr && reached_from(n) == nullptr) {
                    from.emplace_back(n, at);
                    queue.push_back(n);
                }
            }
        }
        return std::vector<std::string>{};
    };
    for (std::size_t i = 0; i < plugins.size(); ++i) {
        if (placed[i]) continue;
        const std::vector<std::string> chain = cycle_through(i);
        if (chain.empty()) {
            // Not in a cycle: it needs a mod that is in one, or that needs one (its own line names that mod).
            std::string other;
            for (const std::string& need : plugins[i].needs) {
                for (std::size_t j = 0; j < plugins.size() && other.empty(); ++j) {
                    if (galaxy::mods::key_names_mod(plugins[j].mod_id, need) && !placed[j]) other = need;
                }
            }
            not_started(plugins[i], plugins[i].mod_id + " (" + galaxy::path_text(plugins[i].path.filename()) + ") not started: it needs " + other +
                ", which did not start", "ITS CODE DID NOT START. IT NEEDS A MOD THAT DID NOT START: " + other);
            continue;
        }
        // Said as the validator says L800 for Validator.Need.Cycle, values "T:" a literal and "P:" a phrase as the
        // loader's: other the next mod in the cycle, expected empty, chain "a -> b -> a".
        std::string joined;
        for (const std::string& id : chain) joined += (joined.empty() ? "" : " -> ") + id;
        LumaRefusal cycle{};
        const std::string mod = "T:" + plugins[i].mod_id;
        const std::string them = "T:" + chain[1];
        const std::string circle = "T:" + joined;
        cycle.code = 800;
        cycle.names[0] = "mod";
        cycle.values[0] = mod.c_str();
        cycle.names[1] = "file";
        cycle.values[1] = "T:luma.json";
        cycle.names[2] = "other";
        cycle.values[2] = them.c_str();
        cycle.names[3] = "expected";
        cycle.values[3] = "T:";
        cycle.names[4] = "found";
        cycle.values[4] = "P:Need.Cycle";
        cycle.names[5] = "chain";
        cycle.values[5] = circle.c_str();
        cycle.count = 6;
        not_started(plugins[i], cycle);
    }
    // Step 1, in the start order: each mod bound and begun, then its layers call asked; none starts yet. A mod waits
    // for its start with its library open; a later mod binds to its exports.
    struct Begun {
        std::size_t index;
        const LumaModInfo* info;
        void* module;
        std::string library;
    };
    const auto begin = reinterpret_cast<LumaBeginMod>(g_find_symbol != nullptr ? g_find_symbol("luma_begin_mod") : nullptr);
    const auto answered = reinterpret_cast<LumaModLayers>(g_find_symbol != nullptr ? g_find_symbol("luma_mod_layers") : nullptr);
    const auto start = reinterpret_cast<LumaStartBegun>(g_find_symbol != nullptr ? g_find_symbol("luma_start_begun") : nullptr);
    const auto drop = reinterpret_cast<LumaDropBegun>(g_find_symbol != nullptr ? g_find_symbol("luma_drop_begun") : nullptr);
    std::vector<Begun> begun;
    clear_old_copies();
    const auto has_begun = [&](const std::string& id) {
        return std::any_of(begun.begin(), begun.end(), [&](const Begun& b) { return galaxy::mods::key_names_mod(plugins[b.index].mod_id, id); });
    };
    for (const std::size_t index : sequence) {
        const PluginFile& file = plugins[index];
        const std::string name = file.mod_id + " (" + galaxy::path_text(file.path.filename()) + ")";
        // A needed mod that did not begin leaves this one off, named (its imports from it could not bind).
        std::string missing;
        for (const std::string& need : file.needs) {
            if (listed(need) && !has_begun(need)) {
                missing = need;
                break;
            }
        }
        if (!missing.empty()) {
            not_started(file, name + " not started: it needs " + missing + ", which did not start",
                        "ITS CODE DID NOT START. IT NEEDS A MOD THAT DID NOT START: " + missing);
            continue;
        }
        std::string problem;
        const std::filesystem::path running = running_copy(file.path, index, problem);
        if (running.empty() || file.code.empty() || code_hash(running) != file.code) {
            if (running.empty()) {
                not_started(file, name + " not started: its code could not be copied to run from: " + problem,
                            "ITS CODE DID NOT START. ITS CODE CAN'T BE READ");
            } else if (file.code.empty()) {
                not_started(file, name + " not started: its code can't be read", "ITS CODE DID NOT START. ITS CODE CAN'T BE READ");
            } else {
                not_started(file, name + " not started: its code changed after it was allowed",
                            "ITS CODE DID NOT START. ITS CODE CHANGED AFTER IT WAS ALLOWED");
            }
            continue;
        }
        void* const module = open_library(running);
        if (module == nullptr) {
            const std::string why = load_error();
            not_started(file, name + " not started: " + why, plugin_load_sentence(why));
            continue;
        }
        // A LumaCore mod (luma.h): the game binds what it lists by name, whole or not at all. `plugins` is top of the
        // list first, so `index` is the mod's order: 0 binds first, holds a replace, runs its befores first and its
        // afters last, and its wrap is outermost (docs/modding/reference/lumascript/compiled-form.md). From the call on, the game
        // closes the library.
        if (const void* const info = symbol_in(module, "luma_mod"); info != nullptr) {
            if (begin == nullptr || answered == nullptr || start == nullptr || drop == nullptr) {
                // The game module is this build's: it always has the loader. Said, never silent.
                not_started(file, name + " not started: the game module has no luma_begin_mod", "ITS CODE DID NOT START");
                close_library(module);
                continue;
            }
            LumaRefusal refusal{};
            const std::string library = galaxy::path_text(file.path.filename());
            // The permissions the player granted, for the declarations as they are now (consent.md 1.4): a permissioned
            // service the mod imports without one is refused by name, never allowed by omission (compiled-form.md).
            std::vector<const char*> granted;
            granted.reserve(file.granted.size());
            for (const std::string& permission : file.granted) granted.push_back(permission.c_str());
            if (begin(static_cast<const LumaModInfo*>(info), file.mod_id.c_str(), library.c_str(), static_cast<std::int32_t>(index), module,
                      close_luma_library, granted.data(), static_cast<std::uint32_t>(granted.size()), &refusal) == 0) {
                if (refusal.code != 0) {
                    not_started(file, refusal);
                } else {
                    not_started(file, name + " not started: the loader gave no reason", "ITS CODE DID NOT START");
                }
                continue;
            }
            begun.push_back({index, static_cast<const LumaModInfo*>(info), module, library});
            continue;
        }
        // Code that is not a LumaCore mod (no luma_mod): the old plugin entry, nebula_plugin_start, is gone.
        not_started(file, name + " not started: it is not a LumaCore mod (no luma_mod); rebuild it with luma.h",
                    "ITS CODE DID NOT START. IT WAS BUILT FOR AN OLDER NEBULA");
        close_library(module);
    }
    // Between the steps: what each begun mod's layers call answered, for the host, which may start the game again here
    // (its content was cooked with other layers). Then the rows.
    if (choose != nullptr) {
        std::vector<ChosenLayers> chosen;
        for (const Begun& b : begun) {
            ChosenLayers one{&plugins[b.index], {}};
            std::uint64_t bytes = 0;
            const char* const names = answered(b.info, &bytes);
            for (std::uint64_t at = 0; names != nullptr && at < bytes;) {
                const std::string_view name(names + at);
                one.names.emplace_back(name);
                at += name.size() + 1u;
            }
            chosen.push_back(std::move(one));
        }
        choose(chosen);
    }
    apply_rows();
    // Step 2, in the same order: each begun mod's start. One whose needed mod did not start is dropped, named, as a
    // refused start is.
    std::vector<std::string> started;
    for (const Begun& b : begun) {
        const PluginFile& file = plugins[b.index];
        const std::string name = file.mod_id + " (" + galaxy::path_text(file.path.filename()) + ")";
        std::string missing;
        for (const std::string& need : file.needs) {
            if (listed(need) && !galaxy::mods::keys_name_mod(started, need)) {
                missing = need;
                break;
            }
        }
        if (!missing.empty()) {
            drop(b.info);
            not_started(file, name + " not started: it needs " + missing + ", which did not start",
                        "ITS CODE DID NOT START. IT NEEDS A MOD THAT DID NOT START: " + missing);
            continue;
        }
        LumaRefusal refusal{};
        if (start(b.info, &refusal) == 0) {
            if (refusal.code != 0) {
                not_started(file, refusal);
            } else {
                not_started(file, name + " not started: the loader gave no reason", "ITS CODE DID NOT START");
            }
            continue;
        }
        auto loaded = std::make_unique<Loaded>();
        loaded->mod_id = file.mod_id;
        loaded->library = b.library;
        loaded->version = file.version;
        loaded->options = file.options;
        loaded->module = b.module;
        g_loaded.push_back(std::move(loaded));
        started.push_back(file.mod_id);
        say(name + " started");
    }
    g_plugins = plugins;
    g_started = started;
    if (!dev_mods().empty()) {
        std::string named;
        for (const std::string& id : dev_mods()) named += (named.empty() ? "" : ", ") + id;
        say("dev mode for " + named + ": allowed unasked, on after a crash, reload requests in " + galaxy::path_text(reload_folder()));
    }
    return g_loaded.size();
}

bool take_out(std::string_view mod_id) {
    const auto request = reinterpret_cast<LumaTakeOutRequest>(g_find_symbol != nullptr ? g_find_symbol("luma_take_out_request") : nullptr);
    if (request == nullptr) {
        say(std::string(mod_id) + " not taken out: the game module has no luma_take_out_request");
        return false;
    }
    const std::string id(mod_id);
    return request(id.c_str()) != 0;
}

bool quit_mods(std::chrono::milliseconds wait) {
    if (g_find_symbol == nullptr || g_loaded.empty()) {
        return true;
    }
    const auto request = reinterpret_cast<LumaQuitRequest>(g_find_symbol("luma_quit_request"));
    if (request == nullptr) {
        say("the mods were not stopped at the game's end: the game module has no luma_quit_request");
        return false;
    }
    const auto until = std::chrono::steady_clock::now() + wait;
    while (request() == 0) {
        if (std::chrono::steady_clock::now() >= until) {
            say("the mods were not stopped at the game's end: the game made no frame in " + std::to_string(wait.count()) + " ms");
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

std::filesystem::path reload_folder() {
    return mods_folder() / ".reload";
}

namespace {

std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20u) {
            char escaped[8];
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += escaped;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string json_list(const std::vector<std::string>& texts) {
    std::string out = "[";
    for (const std::string& text : texts) out += (out.size() > 1 ? ", " : "") + json_string(text);
    return out + "]";
}

// A request's mark while it is worked on: <id>.<process>-<n>.taken, the request file under another name, so a game that ends
// before it answers leaves word of it (answer_abandoned) (M-23).
constexpr std::string_view kTaken = ".taken";
std::uint32_t g_marks = 0;

// The request file taken: renamed to its mark. Empty: it could not be (its writer has it open), and it is looked at again.
std::filesystem::path take_request(const std::filesystem::path& request, const std::string& id) {
    const std::filesystem::path mark =
        reload_folder() / (id + "." + std::to_string(own_process()) + "-" + std::to_string(++g_marks) + std::string(kTaken));
    std::error_code error;
    std::filesystem::rename(request, mark, error);
    return error ? std::filesystem::path() : mark;
}

// Its mark goes once the answer is written.
void answered(const std::filesystem::path& mark) {
    std::error_code error;
    if (!mark.empty()) std::filesystem::remove(mark, error);
}

// A request file's text (at most 1 MiB read), as 8.3 gives it (dev_session::parse_reload_request).
std::optional<galaxy::dev_session::ReloadRequest> read_request(const std::filesystem::path& request, std::string& why) {
    std::ifstream in(request, std::ios::binary);
    std::string text;
    text.resize(1u << 20);
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return galaxy::dev_session::parse_reload_request(text, why);
}

// A file written whole, then renamed into place: a reader sees the old one or the new one.
void write_whole(const std::filesystem::path& file, const std::string& text) {
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::filesystem::path part = file;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out) return;
    }
    std::filesystem::rename(part, file, error);
    if (error) std::filesystem::remove(part, error);
}

// A request's result (8.3), whole: its kind, ok, how long it took, how many it reloaded, the mods taken out and started
// (a code reload's), the frames, why not, the validator's refusal (code, names, values) and whether only a restart
// shows the change.
struct ResultFacts {
    bool ok = false;
    std::uint32_t ms = 0;
    std::size_t count = 0;
    std::vector<std::string> took_out;
    std::vector<std::string> started;
    std::uint32_t frames = 0;
    std::string why;
    const LumaRefusal* refusal = nullptr;
    bool restart = false;
};

// The result's JSON (one line) and its facts' part (the fact reload.<id>).
std::pair<std::string, std::string> result_json(const std::string& n, galaxy::dev_session::ReloadKind kind, const ResultFacts& f) {
    std::string code = "null";
    std::vector<std::string> names;
    std::vector<std::string> values;
    if (f.refusal != nullptr && f.refusal->code != 0u) {
        code = std::to_string(f.refusal->code);
        const std::uint32_t count = f.refusal->count < LUMA_REFUSAL_MOST ? f.refusal->count : LUMA_REFUSAL_MOST;
        for (std::uint32_t i = 0; i < count; ++i) {
            names.emplace_back(f.refusal->names[i] != nullptr ? f.refusal->names[i] : "?");
            values.emplace_back(f.refusal->values[i] != nullptr ? f.refusal->values[i] : "");
        }
    }
    const std::string facts = "\"kind\": " + json_string(galaxy::dev_session::reload_kind_name(kind)) + ", \"ok\": " +
                              std::string(f.ok ? "true" : "false") + ", \"ms\": " + std::to_string(f.ms) +
                              ", \"count\": " + std::to_string(f.count) + ", \"took_out\": " + json_list(f.took_out) +
                              ", \"started\": " + json_list(f.started) + ", \"frames\": " + std::to_string(f.frames) +
                              ", \"why\": " + json_string(f.why);
    const std::string result = "{\"n\": " + n + ", " + facts + ", \"code\": " + code + ", \"names\": " + json_list(names) +
                               ", \"values\": " + json_list(values) + ", \"restart\": " + (f.restart ? "true" : "false") + "}";
    return {result, facts};
}

// The requests a game took and ended before it answered: each gets its answer now, so LumaLink does not wait for ever.
void answer_abandoned() {
    namespace fs = std::filesystem;
    struct Left {
        std::uint64_t n;
        fs::path file;
    };
    std::map<std::string, std::vector<Left>> left;
    std::error_code error;
    for (auto it = fs::directory_iterator(reload_folder(), error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = galaxy::path_text(it->path().filename());
        if (!name.ends_with(kTaken)) continue;
        const std::string_view whole(name.data(), name.size() - kTaken.size());
        const std::size_t dot = whole.rfind('.');
        const std::optional<std::uint64_t> owner = dot == std::string_view::npos ? std::nullopt : process_of(whole.substr(dot + 1u));
        if (!owner || *owner == own_process() || process_runs(*owner)) continue;
        const std::string number(whole.substr(whole.rfind('-') + 1u));
        left[std::string(whole.substr(0, dot))].push_back({std::strtoull(number.c_str(), nullptr, 10), it->path()});
    }
    for (const auto& [id, marks] : left) {
        // One result file a mod: the last request's, which LumaLink waits for.
        const auto last = std::max_element(marks.begin(), marks.end(), [](const Left& a, const Left& b) { return a.n < b.n; });
        std::string unread;
        const galaxy::dev_session::ReloadRequest request =
            read_request(last->file, unread).value_or(galaxy::dev_session::ReloadRequest{});
        ResultFacts f;
        f.why = "the game ended before it answered";
        write_whole(reload_folder() / (id + ".result"), result_json(request.n, request.kind, f).first + "\n");
        say(id + ": a reload asked of a game that ended before it answered is answered now");
        for (const Left& one : marks) answered(one.file);
    }
}

// A request answered at once, with no reload begun: a kind not served yet, or a request not of 8.3's form.
void answer_now(const std::string& id, const std::string& n, galaxy::dev_session::ReloadKind kind, const std::string& why) {
    ResultFacts f;
    f.why = why;
    const auto [result, facts] = result_json(n, kind, f);
    write_whole(reload_folder() / (id + ".result"), result + "\n");
    galaxy::luma_mods::reload_ended(id, result, 0u, false);
    galaxy::modlog::fact("reload." + id, "{" + facts + "}");
    say(id + ": " + std::string(galaxy::dev_session::reload_kind_name(kind)) + " not reloaded: " + why);
}

// A reload that waits for its turn; answered at once when kMostWaiting wait already.
void wait_for_turn(Later later) {
    {
        const std::lock_guard<std::mutex> lock(g_later_mutex);
        if (g_later.size() < reload_rules::kMostWaiting) {
            g_later.push_back(std::move(later));
            return;
        }
    }
    answer_now(later.id, later.request.n, later.request.kind, std::to_string(reload_rules::kMostWaiting) + " reloads wait already");
    answered(later.mark);
}

// The reload's end: reload.result for LumaLink, the fact reload.<id>, one log line.
void end_reload(bool ok, const LumaRefusal* refusal, const std::string& why, const std::vector<std::string>& started) {
    const Reload& r = *g_reload;
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - r.began).count();
    ResultFacts f;
    f.ok = ok;
    f.ms = took < 0 ? 0u : took > 0xFFFFFFFF ? 0xFFFFFFFFu : static_cast<std::uint32_t>(took);
    f.count = started.size();
    f.took_out = r.out;
    f.started = started;
    f.frames = r.frames;
    f.why = why;
    f.refusal = refusal;
    const auto [result, facts] = result_json(r.n, r.kind, f);
    write_whole(reload_folder() / (r.id + ".result"), result + "\n");
    answered(r.mark);
    galaxy::luma_mods::reload_ended(r.id, result, f.ms, ok);
    galaxy::modlog::fact("reload." + r.id, "{" + facts + "}");
    say(r.id + (ok ? " reloaded" : " not reloaded: " + why) + " (" + std::to_string(r.frames) + " frames)");
    g_reload.reset();
}

// The reload's second half: once each mod taken out is gone, each loaded again from its installed folder, the mod
// first, then the mods that use it in their start order. Each runs the code the player allowed and no other; a Dev Mode mod may
// bring new code (the person who asked built it), which passed its check (check_code). The permissions are the ones granted
// at the start.
void load_again() {
    Reload& r = *g_reload;
    const auto load = reinterpret_cast<LumaLoadMod>(g_find_symbol != nullptr ? g_find_symbol("luma_load_mod") : nullptr);
    if (load == nullptr) {
        end_reload(false, nullptr, "the game module has no luma_load_mod", {});
        return;
    }
    std::vector<std::string> ids = r.out;
    if (std::find(ids.begin(), ids.end(), r.id) == ids.end()) ids.insert(ids.begin(), r.id);
    const auto place = [](const std::string& id) {
        for (std::size_t i = 0; i < g_plugins.size(); ++i) {
            if (g_plugins[i].mod_id == id) return i;
        }
        return g_plugins.size();
    };
    // The start order: a mod before the mods that use it.
    std::vector<std::string> order = g_started;
    std::stable_sort(ids.begin(), ids.end(), [&](const std::string& a, const std::string& b) {
        if (a == r.id || b == r.id) return a == r.id && b != r.id;
        return place(a) < place(b);
    });
    // The list's order is the player's, not the needs': each after the mods it needs that start again too.
    for (std::vector<std::string> waiting = std::exchange(ids, {}); !waiting.empty();) {
        const auto ready = std::find_if(waiting.begin(), waiting.end(), [&](const std::string& id) {
            const std::size_t at = place(id);
            return at == g_plugins.size() || std::none_of(g_plugins[at].needs.begin(), g_plugins[at].needs.end(), [&](const std::string& need) {
                return !galaxy::mods::key_names_mod(id, need) && galaxy::mods::keys_name_mod(waiting, need);
            });
        });
        const auto next = ready != waiting.end() ? ready : waiting.begin();  // a ring of needs: as the list has it
        ids.push_back(*next);
        waiting.erase(next);
    }
    std::vector<std::string> started;
    LumaRefusal first_refusal{};
    std::string first_why;
    for (const std::string& id : ids) {
        const std::size_t index = place(id);
        if (index == g_plugins.size()) {
            if (first_why.empty()) first_why = id + " has no code in this start";
            continue;
        }
        // A copy still running is never joined by a second (M-155): the game has not let it go.
        std::vector<std::string_view> loaded_ids;
        for (const std::unique_ptr<Loaded>& l : g_loaded) loaded_ids.emplace_back(l->mod_id);
        if (!reload_rules::may_load(loaded_ids, id)) {
            say(id + " not loaded again: it still runs");
            if (first_why.empty()) first_why = id + " still runs, so it was not loaded again";
            continue;
        }
        PluginFile& file = g_plugins[index];
        const std::string name = file.mod_id + " (" + galaxy::path_text(file.path.filename()) + ")";
        forget_not_started(id);
        std::string missing;
        for (const std::string& need : file.needs) {
            if (galaxy::mods::keys_name_mod(ids, need) && !galaxy::mods::keys_name_mod(started, need)) missing = need;
        }
        if (!missing.empty()) {
            not_started(file, name + " not started: it needs " + missing + ", which did not start",
                        "ITS CODE DID NOT START. IT NEEDS A MOD THAT DID NOT START: " + missing);
            continue;
        }
        std::string problem;
        const std::filesystem::path running = running_copy(file.path, g_plugins.size() + ++g_copies, problem);
        const std::string code = running.empty() ? std::string() : code_hash(running);
        const auto checked = std::find_if(r.checked.begin(), r.checked.end(), [&](const CheckedCode& c) { return c.id == id; });
        const bool passed = checked != r.checked.end() && checked->ok;
        const reload_rules::Code may = reload_rules::code(file.code, code, dev_mod(id), passed ? std::string_view(checked->hash) : std::string_view());
        if (may != reload_rules::Code::run) {
            const bool unreadable = may == reload_rules::Code::unreadable;
            std::string why = "its code changed while it was checked: reload it again";
            if (unreadable) {
                why = "its code can't be read" + (problem.empty() ? std::string() : ": " + problem);
            } else if (may == reload_rules::Code::changed) {
                why = "its code changed after it was allowed";
            } else if (checked != r.checked.end() && !passed) {
                why = checked->why;
            }
            not_started(file, name + " not started: " + why,
                        unreadable ? "ITS CODE DID NOT START. ITS CODE CAN'T BE READ" : "ITS CODE DID NOT START. ITS CODE CHANGED AFTER IT WAS ALLOWED");
            if (first_why.empty()) first_why = name + ": " + why;
            continue;
        }
        file.code = code;
        void* const module = open_library(running);
        if (module == nullptr) {
            const std::string why = load_error();
            not_started(file, name + " not started: " + why, plugin_load_sentence(why));
            if (first_why.empty()) first_why = name + ": " + why;
            continue;
        }
        const void* const info = symbol_in(module, "luma_mod");
        if (info == nullptr) {
            close_library(module);
            not_started(file, name + " not started: it is not a LumaCore mod (no luma_mod)", "ITS CODE DID NOT START. IT WAS BUILT FOR AN OLDER NEBULA");
            if (first_why.empty()) first_why = name + ": no luma_mod";
            continue;
        }
        std::vector<const char*> granted;
        for (const std::string& permission : file.granted) granted.push_back(permission.c_str());
        const std::string library = galaxy::path_text(file.path.filename());
        LumaRefusal refusal{};
        if (load(static_cast<const LumaModInfo*>(info), file.mod_id.c_str(), library.c_str(), static_cast<std::int32_t>(index), module,
                 close_luma_library, granted.data(), static_cast<std::uint32_t>(granted.size()), &refusal) == 0) {
            if (refusal.code != 0) {
                not_started(file, refusal);
                if (first_refusal.code == 0u && first_why.empty()) {
                    first_refusal = refusal;
                    first_why = refusal_text(refusal);
                }
            } else {
                not_started(file, name + " not started: the loader gave no reason", "ITS CODE DID NOT START");
                if (first_why.empty()) first_why = name + ": the loader gave no reason";
            }
            continue;
        }
        auto loaded = std::make_unique<Loaded>();
        loaded->mod_id = file.mod_id;
        loaded->library = library;
        loaded->version = file.version;
        loaded->options = file.options;
        loaded->module = module;
        g_loaded.push_back(std::move(loaded));
        started.push_back(id);
        say(name + " started again");
    }
    // The ids started, in start order again.
    for (const std::string& id : started) g_started.push_back(id);
    std::stable_sort(g_started.begin(), g_started.end(), [&](const std::string& a, const std::string& b) {
        const auto at = [&order](const std::string& id) { return static_cast<std::size_t>(std::find(order.begin(), order.end(), id) - order.begin()); };
        return at(a) < at(b);
    });
    const bool ok = started.size() == ids.size();
    end_reload(ok, first_refusal.code != 0u ? &first_refusal : nullptr, ok ? std::string() : first_why, started);
}

// One mod whose code a reload may load: what its check needs, read on the game thread.
struct ToCheck {
    std::string id;
    std::filesystem::path library;
    std::string allowed;  // the hash it may run without a check
    bool dev = false;
    std::filesystem::path folder;
    std::vector<galaxy::modlog::StartPackage> others;
};

// The session's package of the mod `id`, and the others a check reads beside it. False: the session has none of that name.
bool session_package(const std::string& id, std::filesystem::path& folder, std::vector<galaxy::modlog::StartPackage>& others) {
    bool found = false;
    for (const galaxy::mods::ModInfo& m : galaxy::mods::session_mods().started_with) {
        if (!m.package) continue;
        if (m.id == id) {
            folder = m.path;
            found = true;
        } else {
            others.push_back({m.id, m.path, m.enabled});
        }
    }
    return found;
}

// A finding in one line: "L502 code/windows-x64/mod.dll: ...".
std::string finding_text(const galaxy::modlog::ImportFinding& f) {
    return (f.code != 0u ? "L" + std::to_string(f.code) + " " : std::string()) +
           (f.file.empty() ? std::string() : f.file + (f.line != 0u ? ":" + std::to_string(f.line) : std::string()) + ": ") + f.text;
}

// Whether the code a mod has now may be loaded (on the worker): what the player allowed may, a Dev Mode mod's new code after
// the validator's rules on code, any other may not.
CheckedCode check_code(const ToCheck& mod) {
    CheckedCode out{mod.id, code_hash(mod.library), false, {}};
    switch (reload_rules::code(mod.allowed, out.hash, mod.dev, {})) {
        case reload_rules::Code::run:
            out.ok = true;
            return out;
        case reload_rules::Code::unreadable:
            out.why = "its code can't be read";
            return out;
        case reload_rules::Code::changed:
            out.why = "its code changed after it was allowed";
            return out;
        case reload_rules::Code::unchecked:
            break;
    }
    if (mod.folder.empty()) {
        out.why = "it is not one of this session's .luma mods, so its new code can't be checked";
        return out;
    }
    const galaxy::modlog::ImportCheck found = g_check_code(mod.folder, mod.others);
    for (const galaxy::modlog::ImportFinding& f : found.findings) {
        if (!f.error || (found.ran && !reload_rules::code_rule(f.code))) continue;
        out.why = finding_text(f);
        return out;
    }
    if (!found.ran) {
        out.why = "the validator could not check it";
    } else if (code_hash(mod.library) != out.hash) {
        out.why = "its code changed while it was checked: reload it again";
    } else {
        out.ok = true;
    }
    return out;
}

// The reload's check done and passed: the mod taken out when it runs (with the mods that use it), else loaded at once.
void take_out_for_reload() {
    Reload& r = *g_reload;
    const bool running = std::any_of(g_loaded.begin(), g_loaded.end(), [&](const std::unique_ptr<Loaded>& l) { return l->mod_id == r.id; });
    r.asked = running && take_out(r.id);
    r.out_at = r.frames;
    // Running, and the game did not take the request (M-155): loading it now would run a second copy beside the first.
    if (reload_rules::start(running, r.asked) == reload_rules::Start::refused) {
        end_reload(false, nullptr, r.id + " was not taken out, so it was not loaded again", {});
    }
}

// A reload asked: first the check of its code as it is now, on the worker. The mod plays on until it has passed.
void begin_reload(std::string id, std::string n, std::filesystem::path mark) {
    if (g_reload || g_content) {
        say(id + ": a reload asked while " + (g_reload ? g_reload->id : g_content->id) + "'s runs; asked again after it");
        Later later;
        later.id = std::move(id);
        later.request.n = std::move(n);
        later.mark = std::move(mark);
        wait_for_turn(std::move(later));
        return;
    }
    Reload r;
    r.id = std::move(id);
    r.n = std::move(n);
    r.mark = std::move(mark);
    g_reload = std::move(r);
    say(g_reload->id + ": reload (n " + g_reload->n + ")");
    // The mod asked for, then each other Dev Mode mod: one that uses it is loaded again too and may have been built again.
    std::vector<ToCheck> mods;
    for (const PluginFile& file : g_plugins) {
        const bool asked = file.mod_id == g_reload->id;
        if (!asked && !dev_mod(file.mod_id)) continue;
        ToCheck one{file.mod_id, file.path, file.code, dev_mod(file.mod_id), {}, {}};
        if (one.dev) (void)session_package(one.id, one.folder, one.others);
        mods.insert(asked ? mods.begin() : mods.end(), std::move(one));
    }
    const auto check = std::make_shared<CodeCheck>();
    g_reload->check = check;
    const bool posted = worker().post([check, mods = std::move(mods)] {
        for (const ToCheck& mod : mods) {
            try {
                check->mods.push_back(check_code(mod));
            } catch (const std::exception& e) {
                check->mods.push_back({mod.id, {}, false, std::string("its code could not be checked: ") + e.what()});
            }
        }
        check->done.store(true, std::memory_order_release);
    });
    if (!posted) end_reload(false, nullptr, "its code could not be checked: the system gave no thread", {});
}

// A code reload's next step, each frame: the check's end, the take-out's end, then the load.
void reload_step() {
    Reload& r = *g_reload;
    ++r.frames;
    if (r.check) {
        if (!r.check->done.load(std::memory_order_acquire)) {
            if (std::chrono::steady_clock::now() - r.began > g_check_limit) {
                end_reload(false, nullptr, "the check of its code did not finish within " + seconds_text(g_check_limit), {});
            }
            return;
        }
        r.checked = std::move(r.check->mods);
        r.check.reset();
        if (!r.checked.empty() && r.checked.front().id == r.id && !r.checked.front().ok) {
            // Nothing was taken out: what ran still runs.
            end_reload(false, nullptr, r.checked.front().why, {});
            return;
        }
        take_out_for_reload();
        return;
    }
    if (r.asked) {
        // Each mod taken out must be gone (its grace over, its library closed) before any is loaded again.
        const auto gone = reinterpret_cast<LumaModGone>(g_find_symbol != nullptr ? g_find_symbol("luma_mod_gone") : nullptr);
        if (gone == nullptr) {
            end_reload(false, nullptr, "the game module has no luma_mod_gone", {});
            return;
        }
        const bool out = std::find(r.out.begin(), r.out.end(), r.id) != r.out.end() &&
                         std::all_of(r.out.begin(), r.out.end(), [&](const std::string& id) { return gone(id.c_str()) != 0; });
        if (!out) {
            if (r.frames - r.out_at > 600u) end_reload(false, nullptr, r.id + " was not taken out within 600 frames", {});
            return;
        }
    }
    load_again();
}

// A picture a texture pack reads (texture_pack.h): .png or .dds, in any case.
bool pack_picture(const std::filesystem::path& file) {
    std::string extension = galaxy::path_text(file.extension());
    for (char& c : extension) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return extension == ".png" || extension == ".dds";
}

// A content reload's end: its result, as answer_now's, with what it did.
void end_content(bool ok, const std::string& why) {
    const ContentReload& c = *g_content;
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - c.began).count();
    ResultFacts f;
    f.ok = ok;
    f.ms = took < 0 ? 0u : took > 0xFFFFFFFF ? 0xFFFFFFFFu : static_cast<std::uint32_t>(took);
    f.count = ok ? c.count : 0u;
    f.frames = c.frames;
    f.why = why;
    f.restart = c.restart;
    const auto [result, facts] = result_json(c.request.n, c.request.kind, f);
    write_whole(reload_folder() / (c.id + ".result"), result + "\n");
    answered(c.mark);
    galaxy::luma_mods::reload_ended(c.id, result, f.ms, ok);
    galaxy::modlog::fact("reload." + c.id, "{" + facts + "}");
    say(c.id + ": " + std::string(galaxy::dev_session::reload_kind_name(c.request.kind)) + " reload " + (ok ? "done" : "failed") +
        " in " + std::to_string(f.ms) + " ms" + (why.empty() ? std::string() : ": " + why));
    g_content.reset();
}

// The textures of the mod as this session uses them (its active layers' textures/ folders, mods.h luma_textures): what
// the request names, or all of them. The renderer reads them again (texture_reload_asked); a folder the session does
// not use is named, with restart, as only a start finds it.
void begin_textures(ContentReload& c) {
    namespace fs = std::filesystem;
    const galaxy::mods::SessionMods session = galaxy::mods::session_mods();
    const auto mod = std::find_if(session.started_with.begin(), session.started_with.end(),
                                  [&](const galaxy::mods::ModInfo& m) { return m.id == c.id; });
    if (mod == session.started_with.end()) {
        end_content(false, c.id + " is not one of this session's mods");
        return;
    }
    const auto in_use = [&](const fs::path& folder) {
        std::error_code error;
        return std::any_of(mod->luma_textures.begin(), mod->luma_textures.end(),
                           [&](const fs::path& used) { return used == folder || fs::equivalent(used, folder, error); });
    };
    std::vector<std::string> unused;
    if (c.request.paths.empty()) {
        for (const fs::path& folder : mod->luma_textures) {
            std::error_code error;
            for (fs::recursive_directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
                if (it->is_regular_file(error) && pack_picture(it->path())) ++c.count;
            }
        }
    } else {
        for (const std::string& path : c.request.paths) {
            // layers/<layer>/textures/...: its layer's folder, in use or not.
            const std::size_t layer_end = path.rfind("layers/", 0) == 0 ? path.find('/', 7u) : std::string::npos;
            if (layer_end == std::string::npos || path.compare(layer_end, 10u, "/textures/") != 0 || !pack_picture(path)) continue;
            const std::string folder = path.substr(0, layer_end + 9u);
            if (in_use(mod->path / galaxy::text_path(folder))) {
                ++c.count;
            } else if (std::find(unused.begin(), unused.end(), folder) == unused.end()) {
                unused.push_back(folder);
            }
        }
    }
    if (!unused.empty()) {
        c.restart = true;
        c.why = "not in use this session (a layer that is off, or a folder new since the start): ";
        for (std::size_t i = 0; i < unused.size(); ++i) c.why += (i == 0 ? "" : ", ") + unused[i];
    }
    c.ticket = g_textures_asked.fetch_add(1u, std::memory_order_acq_rel) + 1u;
}

// The manifest reload's check (a thread of its own): luma.json read, the package through the validator as an import
// checks it (against the session's other packages), then compared with its text at the start by top-level key.
void check_manifest(ManifestCheck& out, const std::filesystem::path& folder, const std::vector<galaxy::modlog::StartPackage>& others,
                    const std::string& before) {
    std::string after;
    {
        std::ifstream in(folder / "luma.json", std::ios::binary);
        after.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    if (!galaxy::luma::parse_manifest(after)) {
        out.why = "luma.json does not read: it is not a JSON object, or its format or id is not of the form";
        return;
    }
    const galaxy::modlog::ImportCheck found = g_check_code(folder, others);
    if (!found.ran || found.refused) {
        for (const galaxy::modlog::ImportFinding& f : found.findings) {
            if (!f.error) continue;
            out.why = finding_text(f);
            break;
        }
        if (out.why.empty()) out.why = found.ran ? "the validator refused it" : "the validator could not check it";
        return;
    }
    out.ok = true;
    const std::optional<std::vector<std::string>> changed = before.empty() ? std::nullopt : galaxy::luma::changed_keys(before, after);
    if (!changed) {
        // Its text at the start is not known (the mod was not a .luma then): only a start is sure to take it whole.
        out.restart = true;
        out.live = true;
        out.why = "its luma.json at the start is not known: restart to apply";
        return;
    }
    out.count = changed->size();
    std::string restart;
    for (const std::string& key : *changed) {
        if (galaxy::luma::key_needs_restart(key)) {
            restart += (restart.empty() ? "" : ", ") + key;
        } else {
            out.live = true;
        }
    }
    if (!restart.empty()) {
        out.restart = true;
        out.why = "restart to apply: " + restart;
    }
}

// The mod's luma.json checked again; what the Mods page shows of it is read again, and a change only a start takes
// says restart.
void begin_manifest(ContentReload& c) {
    std::filesystem::path folder;
    std::vector<galaxy::modlog::StartPackage> others;
    if (!session_package(c.id, folder, others)) {
        end_content(false, c.id + " is not one of this session's .luma mods");
        return;
    }
    c.check = std::make_shared<ManifestCheck>();
    const bool posted = worker().post([check = c.check, folder, others = std::move(others), before = galaxy::mods::session_manifest_text(c.id)] {
        try {
            check_manifest(*check, folder, others, before);
        } catch (const std::exception& e) {
            check->ok = false;
            check->why = std::string("luma.json could not be checked: ") + e.what();
        }
        check->done.store(true, std::memory_order_release);
    });
    if (!posted) end_content(false, "luma.json could not be checked: the system gave no thread");
}

// Tables and messages: the session's mods cooked again by the host (set_overlay_recook), on the worker, as the cooker may take
// seconds; a cook given up (overlay_step) before it began is left out. Whatever the request names, every mod is cooked again: the store holds them together.
void begin_overlay(ContentReload& c) {
    const galaxy::mods::SessionMods session = galaxy::mods::session_mods();
    if (std::none_of(session.started_with.begin(), session.started_with.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == c.id; })) {
        end_content(false, c.id + " is not one of this session's mods");
        return;
    }
    OverlayRecook (*const recook)(bool) = g_recook.load(std::memory_order_acquire);
    if (recook == nullptr) {
        end_content(false, "this Nebula cooks no mods");
        return;
    }
    c.recook = std::make_shared<RecookJob>();
    const bool shaders = c.request.kind == galaxy::dev_session::ReloadKind::Shaders;
    const bool posted = worker().post([job = c.recook, recook, shaders] {
        if (job->turn.given_up()) return;
        job->began = std::chrono::steady_clock::now();
        job->begun.store(true, std::memory_order_release);
        t_cook = job.get();
        try {
            job->result = recook(shaders);
        } catch (const std::exception& e) {
            job->result = {};
            job->result.why = std::string("the mods could not be cooked: ") + e.what();
        }
        t_cook = nullptr;
        job->done.store(true, std::memory_order_release);
    });
    if (!posted) end_content(false, "the mods could not be cooked: the system gave no thread");
}

// What a shaders reload says with its ok result: a material takes its program when its model is read, so a model in
// the stage now shows the new one when the stage loads again.
std::string shaders_why(const OverlayRecook& r) {
    return r.programs == 0u ? "no shader's text changed" : "the new shaders show once the stage loads again";
}

// What a tables or messages reload says with its ok result.
std::string overlay_why(const OverlayRecook& r) {
    if (r.changed == 0u) return "nothing the mods cook changed";
    std::string why;
    if (r.messages) why = "a talk the stage set up shows the new text once the stage loads again";
    if (r.stage) why += std::string(why.empty() ? "" : "; ") + "reload the stage to see placement changes";
    return why;
}

// A tables or messages reload's next step: the cook's end, then the game's read of its messages when they changed.
void overlay_step(ContentReload& c) {
    if (c.ticket == 0u) {
        if (!c.recook->done.load(std::memory_order_acquire)) {
            // Its time runs from its own start. A cook whose files are going in place now is not given up (CookTurn).
            const bool begun = c.recook->begun.load(std::memory_order_acquire);
            if (std::chrono::steady_clock::now() - (begun ? c.recook->began : c.began) > g_cook_limit && c.recook->turn.give_up()) {
                const std::string limit = seconds_text(g_cook_limit);
                end_content(false, begun ? "the mods' cook did not finish within " + limit : "an earlier cook of the mods has not ended for " + limit);
            }
            return;
        }
        const OverlayRecook& r = c.recook->result;
        const bool shaders = c.request.kind == galaxy::dev_session::ReloadKind::Shaders;
        c.count = shaders ? r.programs : r.changed;
        c.restart = r.restart;
        if (!r.ok || r.restart) {
            end_content(r.ok, r.why);
        } else if (shaders) {
            end_content(true, shaders_why(r));
        } else if (r.messages) {
            c.ticket = g_text_asked.fetch_add(1u, std::memory_order_acq_rel) + 1u;
            c.asked_at = c.frames;
        } else {
            end_content(true, overlay_why(r));
        }
        return;
    }
    if (g_text_served.load(std::memory_order_acquire) >= c.ticket) {
        end_content(true, overlay_why(c.recook->result));
    } else if (c.frames - c.asked_at > 600u) {
        end_content(false, "the game did not read its messages again within 600 frames");
    }
}

// A request of a served kind: code reloads as 1.0; the others as content reloads, one at a time.
void begin_request(std::string id, galaxy::dev_session::ReloadRequest request, std::filesystem::path mark) {
    using galaxy::dev_session::ReloadKind;
    if (request.kind == ReloadKind::Code) {
        begin_reload(std::move(id), std::move(request.n), std::move(mark));
        return;
    }
    if (g_reload || g_content) {
        say(id + ": a reload asked while " + (g_reload ? g_reload->id : g_content->id) + "'s runs; asked again after it");
        wait_for_turn({std::move(id), std::move(request), std::move(mark)});
        return;
    }
    ContentReload c;
    c.id = std::move(id);
    c.request = std::move(request);
    c.mark = std::move(mark);
    say(c.id + ": " + std::string(galaxy::dev_session::reload_kind_name(c.request.kind)) + " reload (n " + c.request.n + ")");
    g_content = std::move(c);
    switch (g_content->request.kind) {
        case ReloadKind::Textures:
            begin_textures(*g_content);
            break;
        case ReloadKind::Manifest:
            begin_manifest(*g_content);
            break;
        case ReloadKind::Tables:
        case ReloadKind::Messages:
        case ReloadKind::Shaders:
            begin_overlay(*g_content);
            break;
        default:
            end_content(false, "not served yet");
            break;
    }
}

// A content reload's next step (dev_frame, each frame): its end once what it waits for is done.
void content_step() {
    ContentReload& c = *g_content;
    ++c.frames;
    if (c.request.kind == galaxy::dev_session::ReloadKind::Textures) {
        if (g_textures_served.load(std::memory_order_acquire) >= c.ticket) {
            if (!g_textures_packs_on.load(std::memory_order_relaxed)) {
                end_content(false, "texture packs are off in Nebula's graphics settings");
            } else {
                end_content(true, c.why);
            }
        } else if (c.frames > 600u) {
            end_content(false, "the renderer did not read the textures again within 600 frames");
        }
    } else if (c.recook != nullptr) {
        overlay_step(c);
    } else if (c.request.kind == galaxy::dev_session::ReloadKind::Manifest && c.check != nullptr) {
        if (c.check->done.load(std::memory_order_acquire)) {
            const ManifestCheck& check = *c.check;
            c.count = check.count;
            c.restart = check.restart;
            if (check.ok && check.live) galaxy::mods::mods_changed_on_disk();
            end_content(check.ok, check.why);
        } else if (std::chrono::steady_clock::now() - c.began > g_check_limit) {
            end_content(false, "the check of luma.json did not finish within " + seconds_text(g_check_limit));
        }
    }
}

}  // namespace

void reload(std::string_view mod_id) {
    begin_reload(std::string(mod_id), "null", {});
}

void reload_later(std::string_view mod_id) {
    wait_for_turn({std::string(mod_id), {}, {}});
}

bool overlay_recook_turn() noexcept {
    return t_cook == nullptr || t_cook->turn.take();
}

namespace detail {

void set_reload_check_for_tests(galaxy::modlog::ImportCheck (*check)(const std::filesystem::path&, const std::vector<galaxy::modlog::StartPackage>&),
                                std::chrono::milliseconds cook_limit, std::chrono::milliseconds check_limit);
void set_reload_check_for_tests(galaxy::modlog::ImportCheck (*check)(const std::filesystem::path&, const std::vector<galaxy::modlog::StartPackage>&),
                                std::chrono::milliseconds cook_limit, std::chrono::milliseconds check_limit) {
    g_check_code = check;
    g_cook_limit = cook_limit;
    g_check_limit = check_limit;
}

}  // namespace detail

std::uint64_t texture_reload_asked() noexcept {
    return g_textures_asked.load(std::memory_order_acquire);
}

void texture_reload_served(std::uint64_t asked, bool packs_on) noexcept {
    g_textures_packs_on.store(packs_on, std::memory_order_relaxed);
    g_textures_served.store(asked, std::memory_order_release);
}

void set_overlay_recook(OverlayRecook (*recook)(bool shaders)) noexcept {
    g_recook.store(recook, std::memory_order_release);
}

std::uint64_t text_reload_asked() noexcept {
    return g_text_asked.load(std::memory_order_acquire);
}

void text_reload_served(std::uint64_t asked) noexcept {
    // Only forward: a late report of an older number leaves a newer one.
    std::uint64_t seen = g_text_served.load(std::memory_order_relaxed);
    while (asked > seen && !g_text_served.compare_exchange_weak(seen, asked, std::memory_order_release, std::memory_order_relaxed)) {
    }
}

void dev_frame() {
    if (g_content) {
        content_step();
        return;
    }
    if (!g_reload) {
        Later next;
        {
            const std::lock_guard<std::mutex> lock(g_later_mutex);
            if (!g_later.empty()) {
                next = std::move(g_later.front());
                g_later.erase(g_later.begin());
            }
        }
        if (!next.id.empty()) begin_request(std::move(next.id), std::move(next.request), std::move(next.mark));
        if (g_content) return;
    }
    if (g_reload) {
        reload_step();
        return;
    }
    if (dev_mods().empty() || ++g_dev_frames % 30u != 0u) return;
    for (const std::string& id : dev_mods()) {
        const std::filesystem::path request = reload_folder() / (id + ".request");
        std::error_code error;
        if (!std::filesystem::is_regular_file(request, error)) continue;
        const std::filesystem::path mark = take_request(request, id);
        if (mark.empty()) continue;
        std::string why;
        const std::optional<galaxy::dev_session::ReloadRequest> asked = read_request(mark, why);
        if (!asked) {
            answer_now(id, "null", galaxy::dev_session::ReloadKind::Code, "the request is not of its form: " + why);
            answered(mark);
            return;
        }
        if (!galaxy::dev_session::reload_kind_served(asked->kind)) {
            answer_now(id, asked->n, asked->kind, "not served yet");
            answered(mark);
            return;
        }
        begin_request(id, *asked, mark);
        return;
    }
}

std::vector<NotStarted> plugins_not_started() {
    const std::lock_guard<std::mutex> lock(g_not_started_mutex);
    return g_not_started;
}

NotStartedText plugin_not_started_text(std::string_view mod_id) {
    NotStarted record;
    {
        const std::lock_guard<std::mutex> lock(g_not_started_mutex);
        const auto it = std::find_if(g_not_started.begin(), g_not_started.end(), [&](const NotStarted& r) { return r.mod_id == mod_id; });
        if (it == g_not_started.end()) return {};
        record = *it;
    }
    if (record.code == 0) return {record.sentence, false};
    // The refusal as the validator words it, in the played language (set_message_language): already the player's.
    LumaRefusal refusal{};
    refusal.code = static_cast<std::uint16_t>(record.code);
    for (const auto& [name, value] : record.values) {
        if (refusal.count == LUMA_REFUSAL_MOST) break;
        refusal.names[refusal.count] = name.c_str();
        refusal.values[refusal.count++] = value.c_str();
    }
    return {refusal_text(refusal), true};
}

ValidatorText validator_text(std::uint32_t code, const std::vector<std::pair<std::string, std::string>>& values,
                             std::string_view language) {
    const char* names[LUMA_REFUSAL_MOST] = {};
    const char* texts[LUMA_REFUSAL_MOST] = {};
    std::uint32_t count = 0;
    for (const auto& [name, value] : values) {
        if (count == LUMA_REFUSAL_MOST) break;
        names[count] = name.c_str();
        texts[count++] = value.c_str();
    }
    if (const ValidateMessage message = validate_message(); message != nullptr) {
        const std::string folder = !language.empty() ? std::string(language)
                                   : !message_language().empty() ? message_language() : std::string("UsEnglish");
        const char* const words = message(static_cast<std::uint16_t>(code), names, texts, count, folder.c_str());
        if (words != nullptr) return {words, true};
    }
    std::string text = "L" + std::to_string(code);
    for (std::uint32_t i = 0; i < count; ++i) text += std::string(" ") + names[i] + "=" + texts[i];
    return {text, false};
}

void set_achievement_store(bool (*unlock)(std::string_view key)) noexcept {
    g_achievement_store = unlock;
}

std::size_t mod_achievement_count() noexcept {
    return g_achievements.size() + g_registered.size();
}

const AchievementToAdd* mod_achievement(std::size_t index) noexcept {
    if (index < g_achievements.size()) return &g_achievements[index];
    index -= g_achievements.size();
    return index < g_registered.size() ? &g_registered[index] : nullptr;
}

bool register_mod_achievement(std::string_view mod_id, std::string_view id, std::string_view name,
                              std::string_view description, bool hidden) {
    const std::string prefix = "mod:" + std::string(mod_id) + "/";
    const std::string key = prefix + std::string(id);
    std::size_t of_mod = 0;
    std::string mod_name(mod_id);
    AchievementToAdd* known = nullptr;
    for (std::size_t i = 0; i < mod_achievement_count(); ++i) {
        AchievementToAdd& at = i < g_achievements.size() ? g_achievements[i] : g_registered[i - g_achievements.size()];
        if (!at.key.starts_with(prefix)) continue;
        mod_name = at.mod_name;
        of_mod += i < g_achievements.size() ? 0u : 1u;
        if (at.key == key) known = &at;
    }
    if (known == nullptr) {
        if (of_mod >= kRegisteredAchievementsMost) return false;
        known = &g_registered.emplace_back();
        known->mod_id = mod_id;
        known->key = key;
        known->mod_name = std::move(mod_name);
    }
    // A manifest's achievement too: the words the mod says now.
    known->name = name;
    known->description = description;
    known->hidden = hidden;
    return true;
}

int unlock_mod_achievement(std::string_view key) {
    for (std::size_t i = 0; i < mod_achievement_count(); ++i) {
        if (mod_achievement(i)->key != key) continue;
        if (i < g_achievements.size()) return unlock_achievement_at(i) ? 1 : 0;
        if (g_achievement_store == nullptr || !g_achievement_store(key)) return 0;
        const std::lock_guard<std::mutex> lock(g_unlocked_mutex);
        g_unlocked.push_back(static_cast<std::int32_t>(i));
        return 1;
    }
    return -1;
}

std::int32_t next_mod_achievement_unlocked() noexcept {
    const std::lock_guard<std::mutex> lock(g_unlocked_mutex);
    if (g_unlocked.empty()) return -1;
    const std::int32_t index = g_unlocked.front();
    g_unlocked.erase(g_unlocked.begin());
    return index;
}

int mod_event_by_name(std::string_view name) noexcept {
    for (int i = 0; i < NEBULA_MOD_EVENT_COUNT; ++i) {
        if (name == kEventNames[i]) return i;
    }
    return -1;
}

const char* plugin_at(const void* address) noexcept {
#if defined(_WIN32)
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(address), &module)) {
        return nullptr;
    }
    for (const std::unique_ptr<Loaded>& loaded : g_loaded) {
        if (loaded->module == module) return loaded->mod_id.c_str();
    }
#else
    Dl_info info{};
    if (dladdr(address, &info) == 0 || info.dli_fname == nullptr) return nullptr;
    void* const here = dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD);
    if (here == nullptr) return nullptr;
    dlclose(here);
    for (const std::unique_ptr<Loaded>& loaded : g_loaded) {
        if (here == loaded->module) return loaded->mod_id.c_str();
    }
#endif
    return nullptr;
}

void set_message_language(std::string folder) {
    message_language() = std::move(folder);
}

// The importer's converter of the Switch version's files (mod_import.h g_switch_converter).
SwitchConverter switch_converter() {
#if defined(__APPLE__)
    return {&nebula_switch_find, &nebula_switch_convert};
#else
    const ImporterLibrary& importer = importer_library();
    SwitchConverter found;
    if (importer.module != nullptr) {
        found.find = reinterpret_cast<decltype(found.find)>(symbol_in(importer.module, "nebula_switch_find"));
        found.convert = reinterpret_cast<decltype(found.convert)>(symbol_in(importer.module, "nebula_switch_convert"));
    }
    return found;
#endif
}

}  // namespace galaxy::mods
