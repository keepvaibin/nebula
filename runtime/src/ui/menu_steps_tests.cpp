// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The steps a mod UI test is written in (galaxy/ui/menu_steps.h), on the menu itself with the mods those tests use: each
// screen the tests walk is reached and answered by name. A step that cannot be done changes nothing and says what shows.
#include "galaxy/achievements.h"
#include "galaxy/mod_log.h"
#include "galaxy/mods.h"
#include "galaxy/render_api.h"
#include "galaxy/save_transfer.h"
#include "galaxy/stats.h"
#include "galaxy/test_temp.h"
#include "galaxy/ui/menu_steps.h"
#include "galaxy/ui/settings_tabs.h"
#include "galaxy/ui/settings_threads.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <luma_modlog.h>
#include <nebula_save_import.h>
#include <set>
#include <string>
#include <thread>

namespace {
using galaxy::render::NativeSettingsInput;
using galaxy::ui::menu_step;
using galaxy::ui::MenuStepAnswer;
using galaxy::ui::MenuStepResult;

int s_failures = 0;
void expect(bool ok, const std::string& what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++s_failures;
}

std::string at(std::string step) {
    for (char& c : step) {
        if (c == '|') c = '\t';
    }
    return step;
}

// The step, asked as the harness asks, a frame at a time; '|' between its words.
void does(const std::string& step, const char* why) {
    MenuStepAnswer answer;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    do {
        answer = menu_step(at(step));
        if (answer.result != MenuStepResult::NotYet) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now() < end);
    expect(answer.result == MenuStepResult::Done, std::string(why) + ": " + step + ": " + answer.shown);
}

// The step is not done now, and says `shown`.
void not_yet(const std::string& step, const std::string& shown, const char* why) {
    const MenuStepAnswer answer = menu_step(at(step));
    expect(answer.result == MenuStepResult::NotYet && answer.shown.find(shown) != std::string::npos,
           std::string(why) + ": " + step + " says: " + answer.shown);
}

void wrong(const std::string& step) {
    expect(menu_step(at(step)).result == MenuStepResult::Wrong, "refused as no step: " + step);
}

void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

// One entry for the log, as a mod's repeated line makes it.
const void* one_entry(const void* after, LumaModLogView* view) {
    static const int kOne = 0;
    if (after != nullptr) return nullptr;
    if (view != nullptr) {
        view->source = 1u;
        view->level = 1u;
        view->count = 1000u;
        view->mod = "jc-none";
        view->file = "jl_repeat.lumi";
        view->text = "said a thousand times";
        view->english = view->text;
    }
    return &kOne;
}
const void* one_mod(const void* after, const char** id, std::uint32_t* past) {
    static const int kOne = 0;
    if (after != nullptr) return nullptr;
    *id = "jc-none";
    *past = 0u;
    return &kOne;
}
// The game's words, in no language of the table's: a Mods. row reads "<its id>" between angle quotes.
std::uint32_t words(const LumaModLogEntry*, const char* row, char* out, std::uint32_t size) {
    const std::string text = "\xC2\xAB" + std::string(row) + "\xC2\xBB";
    const auto bytes = std::min<std::uint32_t>(static_cast<std::uint32_t>(text.size()), size);
    std::memcpy(out, text.data(), bytes);
    return bytes;
}
void* log_symbol(const char* name) {
    if (std::strcmp(name, "luma_modlog_next") == 0) return reinterpret_cast<void*>(&one_entry);
    if (std::strcmp(name, "luma_modlog_next_mod") == 0) return reinterpret_cast<void*>(&one_mod);
    if (std::strcmp(name, "luma_modlog_row_words") == 0) return reinterpret_cast<void*>(&words);
    return nullptr;
}

void ids() {
    using galaxy::ui::host_word_id;
    expect(host_word_id("KEEP IT OFF") == "S.KEEP_IT_OFF" && host_word_id("LOG (2)") == "S.LOG_(#)" &&
               host_word_id("WI-FI 6.5 GHZ") == "S.WI-FI_#_GHZ" && host_word_id("3.") == "S.#.",
           "a host word's text id: a space is _, a number #");
    // The words the mod UI tests press and look for are rows of the table, under the ids this makes of them.
    std::set<std::string> table;
    std::ifstream in(TEXT_TABLE, std::ios::binary);
    for (std::string line; std::getline(in, line);) table.insert(line.substr(0, line.find('\t')));
    for (const char* word : {"DETAILS", "BLOCK", "UNBLOCK", "REMOVE", "ABOUT", "DONE", "NOT NOW", "ALLOW", "KEEP IT OFF", "LOG", "RESCAN"}) {
        expect(table.count(host_word_id(word)) == 1u, "the table has " + host_word_id(word));
    }
    for (const char* id : {"SettingsApply", "SettingsBack", "SettingsHintUndo"}) expect(table.count(id) == 1u, std::string("the table has ") + id);
}

void places() {
    using namespace galaxy::ui;
    std::set<std::string_view> names;
    for (unsigned w = 1u; w < static_cast<unsigned>(SettingsWindow::Count); ++w) names.insert(menu_place({static_cast<SettingsWindow>(w)}, true, 0u));
    for (unsigned s = 1u; s < static_cast<unsigned>(SettingsScreen::Count); ++s) {
        names.insert(menu_place({SettingsWindow::None, static_cast<SettingsScreen>(s)}, true, 0u));
    }
    for (unsigned tab = 0u; tab < kSettingsTabCount; ++tab) names.insert(menu_place({}, true, tab));
    names.insert(menu_place({}, false, 0u));
    expect(names.count("page") == 0u && menu_place({}, true, kSettingsTabAccessibility) == "accessibility", "every page by its name");
    expect(names.size() == 11u + 11u + kSettingsTabCount + 1u && names.count("") == 0u && names.count("none") == 0u, "every place has a name of its own");
    expect(menu_place({SettingsWindow::ModQuestion, SettingsScreen::ModPage}, true, 5u) == "mod_question", "a question hides its screen");
}
}  // namespace

// A Nebula.sav of format 5 with one user's game data and config, its bytes from `seed`.
std::vector<std::uint8_t> native_save(std::uint8_t seed) {
    const std::pair<const char*, std::size_t> rows[] = {{"mario1", 24}, {"config1", 8}};
    std::vector<std::uint8_t> out(16 + 2 * 20, 0u);
    const auto put = [&out](std::size_t at, std::uint32_t value) {
        for (unsigned i = 0; i < 4u; ++i) out[at + i] = static_cast<std::uint8_t>(value >> (8u * i));
    };
    put(0, 0x5653424Eu);
    put(4, 5u);
    put(12, 2u);
    for (std::size_t i = 0; i < 2u; ++i) {
        std::memcpy(out.data() + 16 + i * 20, rows[i].first, std::strlen(rows[i].first));
        put(16 + i * 20 + 16, static_cast<std::uint32_t>(rows[i].second));
        for (std::size_t j = 0; j < rows[i].second; ++j) out.push_back(static_cast<std::uint8_t>(seed + i * 31 + j));
    }
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 16; i < out.size(); ++i) {
        crc ^= out[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1u) != 0u ? 0xEDB88320u : 0u);
    }
    put(8, crc ^ 0xFFFFFFFFu);
    return out;
}

// The game's half of the file by file import: the test answers each read as the game thread would.
std::atomic<int> s_reads{0};
NebulaSaveImportDone s_read_done = nullptr;
void* s_read_context = nullptr;
std::int32_t game_read(const std::uint8_t*, std::uint32_t, NebulaSaveImportDone done, void* context) {
    s_read_done = done;
    s_read_context = context;
    ++s_reads;
    return NEBULA_SAVE_IMPORT_OK;
}

void answer_read(int which) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (s_reads.load() < which && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    expect(s_reads.load() == which, "the game was asked to read the save, time " + std::to_string(which));
    if (s_reads.load() != which) return;
    const std::vector<std::uint8_t> imported = native_save(9u), current = native_save(7u);
    NebulaSaveImportFile theirs[NEBULA_SAVE_IMPORT_FILES] = {}, mine[NEBULA_SAVE_IMPORT_FILES] = {};
    theirs[0].exists = mine[0].exists = 1u;
    theirs[0].stars = 3u;
    s_read_done(s_read_context, NEBULA_SAVE_IMPORT_OK, imported.data(), static_cast<std::uint32_t>(imported.size()), theirs,
                current.data(), static_cast<std::uint32_t>(current.size()), mine);
}

// An archive brought over file by file takes its achievements and statistics with it, as the whole import does.
void saves_by_file(const std::filesystem::path& root) {
    namespace st = galaxy::save_transfer;
    const std::filesystem::path theirs = root / "their-saves", mine = root / "my-saves";
    for (const auto& [folder, seed] : {std::pair{theirs, std::uint8_t{9}}, std::pair{mine, std::uint8_t{7}}}) {
        std::filesystem::create_directories(folder / "RMGE");
        const std::vector<std::uint8_t> bytes = native_save(seed);
        std::ofstream(folder / "RMGE" / "Nebula.sav", std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    std::vector<std::byte> zip;
    expect(st::make_export(theirs, "2.0.0", &zip, {"gateway=2026-01-01T00:00:00Z\n", "coins=5\n"}) == st::Error::kNone,
           "the other device's export");
    const std::filesystem::path archive = root / "their-saves.zip";
    std::ofstream(archive, std::ios::binary).write(reinterpret_cast<const char*>(zip.data()), static_cast<std::streamsize>(zip.size()));
    galaxy::achievements::set_path_for_tests(root / "mine" / "achievements.ini");
    galaxy::stats::set_path_for_tests(root / "mine" / "stats.ini");
    std::filesystem::create_directories(root / "mine");
    st::set_game_saves(mine, "RMGE");
    st::set_game_reader(&game_read);

    galaxy::render::native_settings_files_dropped({archive});
    answer_read(1);  // the choice file by file
    (void)galaxy::render::native_settings_view();
    does("wait|button|S.IMPORT", "the choice, with its IMPORT");
    expect(!galaxy::achievements::unlocked("gateway"), "nothing merged before the player says so");
    does("press|S.IMPORT", "imported");
    answer_read(2);  // the write
    expect(galaxy::render::finish_background_writes(10000u), "the import has ended");
    expect(galaxy::achievements::unlocked("gateway"), "the archive's achievement came with the file");
    expect(galaxy::stats::get("coins") == 5u, "and its statistics");
    st::set_game_reader(nullptr);
    galaxy::achievements::set_path_for_tests({});
    galaxy::stats::set_path_for_tests({});
}

int main(int argc, char** argv) {
    // The menu asks which renderers start by starting this program again: no answer here, and no second test.
    if (argc > 1 && std::strcmp(argv[1], "--check-renderers") == 0) return 1;
    const std::filesystem::path root = galaxy::test_temp_path("nebula_menu_steps");
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    for (const char* mod : {"consent/mods/jc-none", "startval/mods/jv-good"}) {
        const std::filesystem::path from = std::filesystem::path(MODS_TESTS_DIR) / mod;
        std::filesystem::create_directories(root / "mods");
        std::filesystem::copy(from, root / "mods" / from.filename(), std::filesystem::copy_options::recursive);
    }
    write(root / "mods.ini", "[jc-none]\nenabled=1\norder=1\n[jv-good]\nenabled=1\norder=2\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    // The last run's crash, in jv-good: its question comes with the MODS page.
    write(root / "mods" / ".crash", "nebula crash 1\nphase play\ncode 1\nmod jv-good\n");
    (void)galaxy::mods::take_safe_start(false);
    galaxy::modlog::begin(&log_symbol, 1u);

    ids();
    places();
    for (const char* step : {"", "menu", "menu|9", "menu|mods", "select|jc-none", "select|mod|", "press", "press|", "answer|maybe",
                             "wait", "wait|screen", "wait|screen|mod page", "wait|closed|now", "shown|all", "key|space"}) {
        wrong(step);
    }

    // Closed, then open and not drawn yet: nothing is done, and asking does not take the drawing from the game.
    does("wait|closed", "the menu starts closed");
    not_yet("press|S.DETAILS", "closed", "a closed menu has no button");
    expect(menu_step(at("menu|5")).result == MenuStepResult::NotYet && galaxy::render::native_settings_overlay_visible(), "menu opens it");
    not_yet("menu|5", "does not draw it yet", "open, the game has not drawn it");
    not_yet("press|S.DETAILS", "does not draw it yet", "and takes no step");
    expect(!galaxy::ui::menu_state().drawn, "asking has not taken the drawing from the game");
    (void)galaxy::render::native_settings_view();  // the game's first view of it
    does("menu|5", "drawn, it is open at MODS");
    // tests/mods/aftercrash: a text of the game's words by its id, in whatever language it is, and the footer's word.
    does("wait|screen|mod_crash", "the crash's question");
    does("wait|row|Mods.CrashedAskOnce", "a row of the game's words");
    not_yet("wait|row|Mods.CrashedAskTwice", "Mods.CrashedAskOnce", "and not another");
    does("press|S.NOT_NOW", "closed with nothing changed");
    does("wait|screen|mods", "the lists");

    // tests/mods/blocklist: a mod's page by the mod, BLOCK and UNBLOCK by their words.
    not_yet("select|mod|jc-gone", "mod:jc-none", "a mod not there: the lists as they are");
    not_yet("press|S.BLOCK", "DETAILS", "a button of another page");
    does("select|mod|jc-none", "the mod's line");
    does("press|S.DETAILS", "its page");
    does("wait|screen|mod_page", "its page");
    does("wait|row|S.STATUS", "a row by its label's id");
    does("press|S.BLOCK", "blocked");
    does("wait|button|S.UNBLOCK", "its button says so");
    not_yet("wait|button|S.BLOCK", "UNBLOCK", "in place of BLOCK");
    does("press|S.UNBLOCK", "let in again");
    does("wait|button|S.BLOCK", "as before");
    // A question over it: only its answer is taken.
    does("press|S.REMOVE", "REMOVE asks");
    does("wait|screen|mod_question", "its question");
    not_yet("press|S.BLOCK", "mod_question", "no button under a question is pressed");
    not_yet("select|row|S.STATUS", "mod_question", "no row under it is selected");
    does("answer|no", "kept");
    does("wait|screen|mod_page", "back on the page");
    not_yet("answer|yes", "mod_page", "no question, no answer");
    does("press|SettingsBack", "the footer's Back");
    does("wait|screen|mods", "the lists again");
    expect(std::filesystem::exists(root / "mods" / "jc-none" / "luma.json"), "the mod is still there");

    // A button shown unavailable is not pressed: DELETE PROFILE with no profile.
    not_yet("wait|button|S.DELETE_PROFILE", "-DELETE PROFILE", "unavailable");
    not_yet("press|S.DELETE_PROFILE", "-DELETE PROFILE", "unavailable");

    // tests/mods/modlog: the log by its word, whatever it counts.
    does("press|S.LOG", "LOG (1)");
    does("wait|screen|mod_log", "the log");
    does("press|SettingsBack", "back");

    // tests/mods/import: the result shows until its Done, here after a file dropped on the window.
    const std::filesystem::path dropped = root / "dropped" / "jv-bad";
    std::filesystem::create_directories(dropped.parent_path());
    std::filesystem::copy(std::filesystem::path(MODS_TESTS_DIR) / "startval" / "mods" / "jv-bad", dropped, std::filesystem::copy_options::recursive);
    galaxy::render::native_settings_files_dropped({dropped});
    does("wait|screen|import_result", "what the import did");
    expect(galaxy::render::finish_background_writes(10000u), "the import has ended");
    not_yet("press|SettingsBack", "DONE", "its one way out is Done");
    does("press|S.DONE", "Done");
    does("wait|screen|mods", "the lists");

    // tests/mods/consent: a mod with code asks; ALLOW by its word, then the restart question's no.
    std::string platforms;
    for (const char* platform : {"windows-x64", "windows-arm64", "linux-x64", "linux-arm64", "macos-arm64", "macos-x64", "android-arm64", "android-x64"}) {
        platforms += std::string(platforms.empty() ? "" : ",") + '"' + platform + '"';
        for (const char* file : {"mod.dll", "mod.so", "mod.dylib"}) write(root / "mods" / "asks" / "code" / platform / file, platform);
    }
    write(root / "mods" / "asks" / "luma.json",
          R"({"format":"1.0","id":"asks","name":"Asks","version":"1.0.0","game":{"id":"RMG"},"code":{"platforms":[)" + platforms +
              R"(]},"permissions":[{"name":"system.clipboard","why":"Copies a time to share."}],"layers":[{"name":"base"}]})");
    std::filesystem::create_directories(root / "mods" / "asks" / "layers" / "base");
    does("press|SettingsHintUndo", "the block's change undone: a change waiting holds the question back");
    does("press|S.RESCAN", "read again");
    does("wait|screen|consent", "its question");
    does("menu|5", "the page is open, its question on it");
    not_yet("menu|6", "consent", "menu does not open another page past a question");
    // CHOOSE: a permission turned by its row's and its value's ids, until it shows it.
    does("press|S.CHOOSE", "its permissions one by one");
    does("wait|row|Permission.system.clipboard", "the clipboard's row");
    does("choose|Permission.system.clipboard|Consent.Denied", "turned to no");
    does("choose|Permission.system.clipboard|Consent.Denied", "it shows it already: not turned again");
    does("choose|Permission.system.clipboard|Consent.Allowed", "and back");
    for (int tries = 0; tries < 8; ++tries) not_yet("choose|Permission.system.clipboard|S.ALLOW", "consent", "a value the row does not have");
    does("choose|Permission.system.clipboard|Consent.Allowed", "as the player would find it");
    not_yet("choose|Permission.net.internet|Consent.Denied", "consent", "a permission it did not ask for has no row");
    does("press|S.DONE", "answered by choice");
    not_yet("wait|screen|consent", "", "answered");
    if (galaxy::ui::menu_state().flow.window != galaxy::ui::SettingsWindow::None) does("answer|no", "restart later");

    does("wait|screen|mods", "the lists");
    does("menu|8", "the last page by its number");
    does("wait|screen|accessibility", "and its name");
    galaxy::render::native_settings_input(NativeSettingsInput::Revert, 0);
    galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
    for (int tries = 0; tries < 3 && galaxy::render::native_settings_overlay_visible(); ++tries) {
        if (galaxy::ui::menu_state().flow.window != galaxy::ui::SettingsWindow::None) (void)menu_step(at("answer|other"));
        else galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
    }
    does("wait|closed", "closed again");
    saves_by_file(root);
    galaxy::modlog::begin(nullptr, 0u);

    galaxy::ui::finish_settings_threads(5000);
    std::filesystem::remove_all(root, ec);
    if (s_failures != 0) {
        std::fprintf(stderr, "menu steps tests FAILED (%d)\n", s_failures);
        return 1;
    }
    std::puts("menu steps tests passed");
    return 0;
}
