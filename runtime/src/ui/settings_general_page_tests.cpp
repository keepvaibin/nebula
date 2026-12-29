#include "galaxy/ui/settings_general_page.h"
#include "galaxy/ui/settings_retro_page.h"

#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error The shared General page must not include Windows.h
#endif

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
class RetroHost final : public galaxy::ui::RetroPageHost {
public:
    galaxy::ui::RetroPageState state;
    mutable std::string did;
    galaxy::ui::RetroPageState query() const override { return state; }
    void set_enabled(bool on) const override { did = on ? "on" : "off"; }
    void type(galaxy::ui::RetroField first) const override {
        did = first == galaxy::ui::RetroField::TokenUser ? "token" : "password";
    }
    void phone() const override { did = "phone"; }
    void ask_sign_out(bool asking) const override { did = asking ? "ask" : "no-ask"; }
    void sign_out(bool drop) const override { did = drop ? "drop" : "keep"; }
};

// A language's column, as a system in France would have it.
std::string_view column_of(std::string_view language) {
    for (const galaxy::TextLanguage& own : galaxy::kTextLanguages) {
        if (language == own.name) return own.column;
    }
    return "EuFrench";
}
class Host final : public galaxy::ui::GeneralPageHost {
public:
    bool empty_languages = false;
    galaxy::GameLanguage saved_language;
    bool focus_offered = false;
    bool discord_offered = true;
    bool saves = false;
    bool screenshots = false;
    bool folders = false;
    std::string screenshot_key = "F2";
    bool choosing_key = false;
    galaxy::ui::SavesStep step = galaxy::ui::SavesStep::Idle;
    bool replace = false;
    std::string status;
    bool by_file = false;
    bool whole_offered = false;
    galaxy::ui::SaveImportFiles imported{};
    galaxy::ui::SaveImportFiles current{};
    mutable galaxy::ui::SaveImportTargets targets{};
    mutable unsigned stepped = 0;
    mutable int action = -1;
    bool of_mod = false;
    std::vector<std::string_view> drawn;  // the columns the disc's fonts draw; empty: all
    galaxy::ui::GeneralPageState query(const galaxy::RuntimeSettings& settings) const override {
        galaxy::ui::GeneralPageState state;
        state.drawn_columns = drawn;
        state.auto_icons = galaxy::ButtonIcons::Keyboard;
        state.column = settings.language.empty() ? std::string_view("EuFrench") : column_of(settings.language);
        state.saved_language = saved_language;
        state.saved_column = saved_language.empty() ? std::string_view("EuFrench") : column_of(saved_language);
        state.language_help = "Story and dialogue: English.";
        state.story_auto = "Auto (English)";
        if (!empty_languages) state.story_languages = {"English", "French", "Portuguese"};
        state.mii_count = 150;
        state.focus_loss_offered = focus_offered;
        state.discord_offered = discord_offered;
        state.saves_offered = saves;
        state.screenshots_offered = screenshots;
        state.folders_open = folders;
        state.screenshot_key = screenshot_key;
        state.choosing_screenshot_key = choosing_key;
        state.saves_of_mod = of_mod;
        state.saves_step = step;
        state.saves_replace = replace;
        state.saves_import_status = status;
        state.saves_by_file = by_file;
        state.saves_whole_offered = whole_offered;
        state.import_files = imported;
        state.current_files = current;
        state.import_targets = targets;
        return state;
    }
    void act(galaxy::ui::GeneralPageAction value) const override { action = static_cast<int>(value); }
    void step_import_target(unsigned file, int delta) const override {
        stepped = file;
        galaxy::ui::save_import_step(targets, file, delta);
    }
};
galaxy::ui::SaveImportFile made(bool luigi, unsigned stars) { return {true, false, luigi, stars}; }
galaxy::ui::SaveImportFile damaged() { return {false, true, false, 0u}; }
bool same(const galaxy::ui::SaveImportTargets& a, std::initializer_list<int> b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](std::uint8_t x, int y) { return x == y; });
}
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
galaxy::ui::SettingsRow& row(std::vector<galaxy::ui::SettingsRow>& rows, const char* label) {
    const auto found = std::find_if(rows.begin(), rows.end(), [label](const auto& r) { return !r.heading && r.label == label; });
    if (found == rows.end()) throw std::runtime_error(label);
    return *found;
}
}

int main() {
    try {
        Host host;
        galaxy::RuntimeSettings runtime;
        galaxy::ui::RenderConfig render;
        auto rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "BUTTON ICONS").value == "AUTO (KEYBOARD AND MOUSE)", "auto icon label");
        check(row(rows, "YOUR MIIS").value == "150", "the Mii count alone, past the Wii's 100 (P-306)");
        row(rows, "TEXT SPEED").change(render, 1);
        check(runtime.text_speed == 2, "text speed action");
        {
            // All 14, each by its own name, whatever the disc has. The row stops at both ends, as every row does.
            const auto shown_now = [&] {
                rows = galaxy::ui::general_page(runtime, runtime, host);
                const auto& language = row(rows, "LANGUAGE");
                check((language.names & 6u) == 6u && language.help == "Story and dialogue: English.", "the name and the help as they are");
                return language.value;
            };
            check(shown_now() == "Fran\xC3\xA7" "ais (France)", "Auto starts from the system's");
            for (std::size_t i = 0; i < std::size(galaxy::kTextLanguages); ++i) row(rows, "LANGUAGE").change(render, -1);
            check(shown_now() == "English (US)" && runtime.language == "EnglishUs", "the first, and no step before it");
            std::vector<std::string> shown{shown_now()};
            for (std::size_t i = 1; i < std::size(galaxy::kTextLanguages); ++i) {
                row(rows, "LANGUAGE").change(render, 1);
                shown.push_back(shown_now());
                check(std::count(shown.begin(), shown.end(), shown.back()) == 1, "each language once");
            }
            check(shown.size() == 14u, "all 14");
            check(std::find(shown.begin(), shown.end(), "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4") != shown.end(), "Korean, which no disc here has");
            row(rows, "LANGUAGE").change(render, 1);
            check(runtime.language == "TradChinese", "the last, and no step past it");
            while (!runtime.language.empty() && runtime.language != "EnglishUs") row(rows, "LANGUAGE").change(render, -1);
            check(runtime.language.empty(), "back on the one Auto plays in: Auto again");
            row(rows, "LANGUAGE").change(render, 1);
            check(runtime.language == "FrenchCanada", "one step: the language by its own name");
            row(rows, "LANGUAGE").change(render, -1);
            check(runtime.language.empty(), "and back");
            host.saved_language = runtime.language = "French";
            row(rows, "LANGUAGE").change(render, 1);
            row(rows, "LANGUAGE").change(render, -1);
            check(runtime.language == "French", "a language whose region the system picks comes back as it was saved");
            host.saved_language.clear();
            runtime.language.clear();
        }
        {
            // A disc whose fonts draw no Hangul and too few Han characters (every release here: Latin, kana and the kanji
            // Nebula's Japanese uses): the row offers the eleven it draws, never a language whose text would be '?'.
            host.drawn = {"UsEnglish", "EuEnglish", "EuGerman", "EuFrench", "UsFrench", "EuSpanish", "UsSpanish", "EuItalian",
                          "EuDutch", "UsPortuguese", "JpJapanese"};
            rows = galaxy::ui::general_page(runtime, runtime, host);
            for (std::size_t i = 0; i < std::size(galaxy::kTextLanguages); ++i) row(rows, "LANGUAGE").change(render, -1);
            std::vector<std::string> shown;
            for (std::size_t i = 0; i < std::size(galaxy::kTextLanguages); ++i) {
                rows = galaxy::ui::general_page(runtime, runtime, host);
                shown.push_back(row(rows, "LANGUAGE").value);
                row(rows, "LANGUAGE").change(render, 1);
            }
            check(std::count(shown.begin(), shown.end(), "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E") == 4u && runtime.language == "Japanese",
                  "the last the fonts draw is Japanese, and no step past it");
            check(std::find(shown.begin(), shown.end(), "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4") == shown.end(),
                  "Korean is not offered where no font draws it");
            host.drawn.clear();
            runtime.language.clear();
        }
        {
            rows = galaxy::ui::general_page(runtime, runtime, host);
            check(row(rows, "STORY LANGUAGE").value == "Auto (English)", "the story's language: Auto says which");
            row(rows, "STORY LANGUAGE").change(render, 1);
            check(runtime.story_language == "English", "then the languages the data has");
            row(rows, "STORY LANGUAGE").change(render, 2);
            check(runtime.story_language == "Portuguese", "a language content adds is offered after the game's (P-234)");
            rows = galaxy::ui::general_page(runtime, runtime, host);
            check(row(rows, "STORY LANGUAGE").value == "Portugu\xC3\xAAs", "by its own name");
            row(rows, "STORY LANGUAGE").change(render, 1);
            check(runtime.story_language == "Portuguese", "the last, and no step past it");
            row(rows, "STORY LANGUAGE").change(render, -3);
            check(runtime.story_language.empty(), "and back to Auto");
            check(galaxy::ui::game_language_name("Portuguese") == "PORTUGUESE" && galaxy::ui::game_language_name("German") == "DEUTSCH",
                  "an added language shows its name; the game's own their own names");
            runtime.story_language = "Russian";
            rows = galaxy::ui::general_page(runtime, runtime, host);
            check(row(rows, "STORY LANGUAGE").value == "Auto (English)", "one this data lacks plays as Auto and says so");
            host.empty_languages = true;
            rows = galaxy::ui::general_page(runtime, runtime, host);
            row(rows, "STORY LANGUAGE").change(render, 1);
            check(runtime.story_language.empty(), "no language known: Auto alone");
            host.empty_languages = false;
        }
        check(!runtime.discord_status && row(rows, "DISCORD STATUS").value == "OFF", "nothing is told to Discord until the player asks");
        row(rows, "DISCORD STATUS").change(render, 1);
        check(runtime.discord_status, "status action");
        host.discord_offered = false;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(std::none_of(rows.begin(), rows.end(), [](const auto& r) { return r.label == "DISCORD STATUS"; }),
              "no Discord row where Discord's desktop app cannot be reached");
        host.discord_offered = true;
        check(std::none_of(rows.begin(), rows.end(), [](const auto& r) { return r.label == "ON LOSING FOCUS"; }), "no focus row where the host does not act on it");
        host.focus_offered = true;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "ON LOSING FOCUS").value == "KEEP RUNNING", "focus row default");
        row(rows, "ON LOSING FOCUS").change(render, 1);
        check(runtime.focus_loss == galaxy::FocusLoss::Pause, "focus row steps to pause");
        row(rows, "ON LOSING FOCUS").change(render, 5);
        check(runtime.focus_loss == galaxy::FocusLoss::Mute, "focus row ends at mute");
        row(rows, "ON LOSING FOCUS").change(render, -9);
        check(runtime.focus_loss == galaxy::FocusLoss::KeepRunning, "focus row ends at keep running");
        check(row(rows, "SHOW FPS").value == "OFF", "the frame counter's row is off by default");
        row(rows, "SHOW FPS").change(render, 1);
        check(runtime.show_fps == galaxy::ShowFps::Rate, "SHOW FPS steps to FPS");
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "SHOW FPS").value == "FPS", "SHOW FPS shows FPS");
        row(rows, "SHOW FPS").change(render, 1);
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(runtime.show_fps == galaxy::ShowFps::RateAndTime && row(rows, "SHOW FPS").value == "FPS + FRAME TIME",
              "SHOW FPS steps to FPS + FRAME TIME");
        row(rows, "SHOW FPS").change(render, 5);
        check(runtime.show_fps == galaxy::ShowFps::RateAndTime, "SHOW FPS ends at FPS + FRAME TIME");
        row(rows, "SHOW FPS").change(render, -9);
        check(runtime.show_fps == galaxy::ShowFps::Off, "SHOW FPS ends at OFF");
        {
            const auto place = [&](const char* label) {
                const auto found = std::find_if(rows.begin(), rows.end(), [label](const auto& r) { return !r.heading && r.label == label; });
                return static_cast<int>(found - rows.begin());
            };
            const auto none = [&](const char* label) { return place(label) == static_cast<int>(rows.size()); };
            check(none("SCREENSHOT KEY") && none("SCREENSHOTS FOLDER"), "no screenshot rows on a phone or a tablet");
            host.screenshots = true;
            rows = galaxy::ui::general_page(runtime, runtime, host);
            check(place("SCREENSHOT KEY") == place("SHOW FPS") + 1, "the key's row right under SHOW FPS");
            check(none("SCREENSHOTS FOLDER"), "no folder row where no folder can be opened");
            host.folders = true;
            rows = galaxy::ui::general_page(runtime, runtime, host);
            check(place("SCREENSHOTS FOLDER") == place("SCREENSHOT KEY") + 1, "and the folder's row under it");
            check(row(rows, "SCREENSHOT KEY").value == "F2" && row(rows, "SCREENSHOT KEY").input && !row(rows, "SCREENSHOT KEY").waiting,
                  "the key, drawn as a key");
            host.action = -1;
            row(rows, "SCREENSHOT KEY").change(render, -1);
            check(host.action == -1, "a step to the left asks for nothing");
            row(rows, "SCREENSHOT KEY").change(render, 1);
            check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::ChooseScreenshotKey), "the row asks for a key");
            host.choosing_key = true;
            rows = galaxy::ui::general_page(runtime, runtime, host);
            check(row(rows, "SCREENSHOT KEY").waiting, "and waits for it");
            check(row(rows, "SCREENSHOTS FOLDER").buttons == std::vector<std::string>{"OPEN"}, "the folder's button");
            row(rows, "SCREENSHOTS FOLDER").press(render, 0);
            check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::OpenScreenshotFolder), "opens the folder");
        }
        row(rows, "IMPORT MIIS").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::ImportMiis), "import action");
        row(rows, "MIIS FOLDER").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::OpenMiiFolder), "folder action");
        check(std::none_of(rows.begin(), rows.end(), [](const auto& r) { return r.label == "IMPORT SAVES"; }),
              "no SAVES rows without a save folder");
        host.saves = true;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "IMPORT SAVES").buttons == std::vector<std::string>{"IMPORT"}, "import button");
        row(rows, "IMPORT SAVES").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::ImportSaves), "import saves action");
        row(rows, "EXPORT SAVES").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::ExportSaves), "export saves action");
        row(rows, "SAVES FOLDER").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::OpenSaveFolder), "saves folder action");
        // A mod that keeps its own saves (row 793): the rows say whose save they act on.
        host.of_mod = true;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        for (const char* label : {"IMPORT SAVES", "EXPORT SAVES"}) {
            check(row(rows, label).help.find(". THIS IS THE SAVE OF THE MOD IN PLAY. YOUR MAIN SAVE IS NOT TOUCHED") != std::string::npos,
                  "the save rows name the mod's save");
        }
        host.of_mod = false;
        host.status = "THIS SAVE IS DAMAGED";
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "IMPORT SAVES").help == "THIS SAVE IS DAMAGED", "an import's result is the row's help");
        host.status.clear();
        host.step = galaxy::ui::SavesStep::Confirm;
        host.replace = true;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check((row(rows, "IMPORT SAVES").buttons == std::vector<std::string>{"REPLACE", "CANCEL"}), "confirm asks Replace");
        row(rows, "IMPORT SAVES").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::ConfirmImport), "replace confirms");
        row(rows, "IMPORT SAVES").press(render, 1);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::CancelImport), "cancel cancels");
        host.replace = false;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "IMPORT SAVES").buttons.front() == "IMPORT", "nothing to replace: the confirm says Import");
        host.step = galaxy::ui::SavesStep::Importing;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "IMPORT SAVES").value == "IMPORTING" && row(rows, "IMPORT SAVES").buttons.empty(), "importing shows its state");
        // P-082: the menu stays open while an import is written, and only then.
        using galaxy::ui::SavesStep;
        check(galaxy::ui::saves_step_holds_menu(SavesStep::Importing) && !galaxy::ui::saves_step_holds_menu(SavesStep::Idle) &&
                  !galaxy::ui::saves_step_holds_menu(SavesStep::Choosing) && !galaxy::ui::saves_step_holds_menu(SavesStep::Reading) &&
                  !galaxy::ui::saves_step_holds_menu(SavesStep::Confirm) && !galaxy::ui::saves_step_holds_menu(SavesStep::Exporting),
              "only an import being written holds the menu open");
        host.step = galaxy::ui::SavesStep::Exporting;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "EXPORT SAVES").value == "EXPORTING", "exporting shows its state");
        host.step = galaxy::ui::SavesStep::Reading;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check((row(rows, "IMPORT SAVES").buttons == std::vector<std::string>{"CANCEL"}) &&
                  row(rows, "IMPORT SAVES").help == "READING THE SAVE",
              "the game's read can be cancelled");
        row(rows, "IMPORT SAVES").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::CancelImport), "reading cancels");
        // MODQA-068: an import that reads, asks or is written is a screen of its own: the SAVES heading and its rows,
        // none of the page's others (no export, no folder to open, no Mii import).
        for (const SavesStep step : {SavesStep::Reading, SavesStep::Confirm, SavesStep::Importing}) {
            host.step = step;
            rows = galaxy::ui::general_page(runtime, runtime, host);
            const bool only_import = !rows.empty() && rows.front().heading && rows.front().label == "SAVES" &&
                                     std::all_of(rows.begin() + 1, rows.end(), [](const auto& r) { return r.label == "IMPORT SAVES"; });
            check(only_import, "an import that reads, asks or is written holds only its rows");
        }
        host.step = SavesStep::Idle;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(std::any_of(rows.begin(), rows.end(), [](const auto& r) { return r.label == "EXPORT SAVES"; }) &&
                  std::any_of(rows.begin(), rows.end(), [](const auto& r) { return r.label == "MIIS FOLDER"; }),
              "the page's other rows are back once the import ends");

        // The first choice: its own number when free, else the first free file; a damaged file left out; none past
        // the free files.
        {
            galaxy::ui::SaveImportFiles imported{made(false, 42u), made(true, 7u), damaged(), {}, made(false, 1u), {}};
            galaxy::ui::SaveImportFiles current{made(true, 1u), {}, {}, made(false, 3u), {}, {}};
            check(same(galaxy::ui::save_import_first_targets(imported, current), {2, 3, 0, 0, 5, 0}), "first choice");
            galaxy::ui::SaveImportFiles full{made(false, 1u), made(false, 2u), damaged(), made(false, 4u), made(false, 5u), made(false, 6u)};
            check(same(galaxy::ui::save_import_first_targets(imported, full), {0, 0, 0, 0, 0, 0}), "full: all left out");
            galaxy::ui::SaveImportFiles one_free{made(false, 1u), made(false, 2u), {}, made(false, 4u), made(false, 5u), made(false, 6u)};
            check(same(galaxy::ui::save_import_first_targets(imported, one_free), {3, 0, 0, 0, 0, 0}), "one free file: the first imported");
            check(same(galaxy::ui::save_import_first_targets(galaxy::ui::SaveImportFiles{}, current), {0, 0, 0, 0, 0, 0}),
                  "an empty save places nothing");
        }
        // A step passes the files the other imported files go to, through left out, and wraps around.
        {
            galaxy::ui::SaveImportTargets targets{2, 3, 0, 0, 5, 0};
            galaxy::ui::save_import_step(targets, 1u, 1);
            check(same(targets, {4, 3, 0, 0, 5, 0}), "a step passes a taken file");
            galaxy::ui::save_import_step(targets, 1u, -1);
            check(same(targets, {2, 3, 0, 0, 5, 0}), "back past the taken file");
            galaxy::ui::save_import_step(targets, 1u, -2);
            check(same(targets, {0, 3, 0, 0, 5, 0}), "down to left out");
            galaxy::ui::save_import_step(targets, 1u, -1);
            check(same(targets, {6, 3, 0, 0, 5, 0}), "left out wraps to the last file");
            galaxy::ui::save_import_step(targets, 5u, 1);
            check(same(targets, {6, 3, 0, 0, 0, 0}), "past the last free file: left out");
            galaxy::ui::save_import_step(targets, 9u, 1);
            galaxy::ui::save_import_step(targets, 2u, 0);
            check(same(targets, {6, 3, 0, 0, 0, 0}), "no file past 6, no step of 0");
            galaxy::ui::SaveImportTargets crowded{1, 2, 3, 4, 5, 0};
            galaxy::ui::save_import_step(crowded, 6u, 1);
            check(same(crowded, {1, 2, 3, 4, 5, 6}), "the one file left");
            galaxy::ui::save_import_step(crowded, 6u, 1);
            check(same(crowded, {1, 2, 3, 4, 5, 0}), "then left out again");
            for (unsigned file = 1u; file <= 6u; ++file) {
                for (int delta : {1, -1, 3, -5, 7}) {
                    galaxy::ui::save_import_step(crowded, file, delta);
                    std::array<int, 7> uses{};
                    for (const std::uint8_t target : crowded) ++uses[target];
                    for (std::size_t n = 1; n < uses.size(); ++n) check(uses[n] <= 1, "never two files to one");
                }
            }
        }
        // The choice's rows: where each file goes, a replaced file named, a damaged one left out, the buttons.
        host.step = galaxy::ui::SavesStep::Confirm;
        host.by_file = true;
        host.imported = {made(false, 42u), {}, damaged(), made(true, 1u), {}, {}};
        host.current = {made(true, 1u), {}, damaged(), {}, {}, {}};
        host.targets = {1, 0, 0, 0, 0, 0};
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(std::none_of(rows.begin(), rows.end(), [](const auto& r) {
                  return r.label == "EXPORT SAVES" || r.label == "SAVES FOLDER" || r.label == "MIIS FOLDER" || r.label == "TEXT SPEED";
              }),
              "the per-file choice holds only its rows (MODQA-068)");
        check(row(rows, "IMPORTED FILE 1").value == "REPLACE FILE 1", "a file that is there is replaced");
        check(row(rows, "IMPORTED FILE 1").help == "MARIO, 42 STARS. IN FILE 1 NOW: LUIGI, 1 STAR", "the replaced file named");
        check(row(rows, "IMPORTED FILE 3").value == "DAMAGED" && !row(rows, "IMPORTED FILE 3").change, "a damaged file is left out");
        check(row(rows, "IMPORTED FILE 4").value == "LEAVE OUT" && row(rows, "IMPORTED FILE 4").help == "LUIGI, 1 STAR",
              "a file left out");
        check(std::none_of(rows.begin(), rows.end(), [](const auto& r) { return r.label == "IMPORTED FILE 2"; }),
              "no row for an empty file");
        check((row(rows, "IMPORT SAVES").buttons == std::vector<std::string>{"IMPORT", "CANCEL"}), "import and cancel");
        check(row(rows, "IMPORT SAVES").help == "ADDS THE CHOSEN FILES AND RESTARTS THE GAME. REPLACED FILES ARE BACKED UP",
              "a replace says the backup");
        check(std::none_of(rows.begin(), rows.end(), [](const auto& r) { return r.label == "WHOLE SAVE"; }),
              "no whole import when the file holds only this save");
        row(rows, "IMPORTED FILE 4").change(render, 1);
        check(host.stepped == 4u && host.targets[3] == 2u, "a step goes to the host");
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "IMPORTED FILE 4").value == "ADD AS FILE 2" && row(rows, "IMPORTED FILE 4").help == "LUIGI, 1 STAR",
              "a free file is added");
        host.targets = {3, 0, 0, 0, 0, 0};
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "IMPORTED FILE 1").help == "MARIO, 42 STARS. IN FILE 3 NOW: A DAMAGED FILE", "a damaged file replaced");
        host.targets = {2, 0, 0, 0, 0, 0};
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check(row(rows, "IMPORT SAVES").help == "ADDS THE CHOSEN FILES AND RESTARTS THE GAME", "adding only: no backup said");
        row(rows, "IMPORT SAVES").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::ConfirmImport), "import confirms");
        row(rows, "IMPORT SAVES").press(render, 1);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::CancelImport), "cancel cancels the choice");
        host.targets = {};
        rows = galaxy::ui::general_page(runtime, runtime, host);
        check((row(rows, "IMPORT SAVES").buttons == std::vector<std::string>{"CANCEL"}) &&
                  row(rows, "IMPORT SAVES").help == "CHOOSE WHERE A FILE GOES",
              "nothing chosen: nothing to import");
        row(rows, "IMPORT SAVES").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::CancelImport), "its one button cancels");
        host.whole_offered = true;
        rows = galaxy::ui::general_page(runtime, runtime, host);
        row(rows, "WHOLE SAVE").press(render, 0);
        check(host.action == static_cast<int>(galaxy::ui::GeneralPageAction::ReplaceAllSaves), "the whole save beside the choice");
        {
            RetroHost retro;
            std::vector<galaxy::ui::SettingsRow> list;
            const auto make = [&] {
                list.clear();
                galaxy::ui::add_retro_rows(list, retro);
            };
            make();
            check(list.size() == 2u && list[1].value == "OFF", "off shows the heading and the switch alone");
            row(list, "RETROACHIEVEMENTS").change(render, 1);
            check(retro.did == "on", "the switch turns it on");
            retro.state.view.enabled = true;
            retro.state.view.connection = galaxy::retro::Connection::SignedOut;
            make();
            check(row(list, "STATUS").value == "NOT SIGNED IN", "signed out is said");
            row(list, "SIGN IN").press(render, 0);
            check(retro.did == "password", "password");
            row(list, "SIGN IN").press(render, 1);
            check(retro.did == "token", "token");
            row(list, "SIGN IN").press(render, 2);
            check(retro.did == "phone", "phone");
            check(std::none_of(list.begin(), list.end(), [](const auto& r) { return r.label == "SIGN OUT"; }),
                  "no sign out without an account");
            retro.state.field = galaxy::ui::RetroField::Password;
            retro.state.typed = "***";
            make();
            check(row(list, "PASSWORD").value == "***_" && !row(list, "PASSWORD").waiting, "the field typed, masked, its text shown");
            retro.state.field = galaxy::ui::RetroField::None;
            retro.state.view.connection = galaxy::retro::Connection::Ready;
            retro.state.view.user = "someone";
            retro.state.view.supported = 3;
            retro.state.view.total = 9;
            retro.state.view.unsent = 2;
            make();
            check(row(list, "ACCOUNT").value == "someone" && row(list, "CAN BE TRACKED").value == "3 OF 9" &&
                      row(list, "WAITING TO BE SENT").value == "2",
                  "the account and its numbers");
            check(std::none_of(list.begin(), list.end(), [](const auto& r) { return r.label == "SIGN IN"; }),
                  "signed in: no sign in");
            row(list, "SIGN OUT").press(render, 0);
            check(retro.did == "ask", "unsent unlocks are asked about first");
            retro.state.asking_sign_out = true;
            make();
            row(list, "SIGN OUT").press(render, 1);
            check(retro.did == "drop", "delete them");
            row(list, "SIGN OUT").press(render, 0);
            check(retro.did == "keep", "keep them");
        }
        std::cout << "General page: passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
