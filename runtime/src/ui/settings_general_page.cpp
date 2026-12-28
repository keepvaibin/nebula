// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_general_page.h"
#include <algorithm>
#include <cstdio>

namespace galaxy::ui {
namespace {

bool holds_file(const SaveImportFile& file) { return file.exists || file.damaged; }

// "MARIO, 12 STARS": the character last played and that character's power stars.
std::string save_file_words(const SaveImportFile& file) {
    char stars[32]{};
    std::snprintf(stars, sizeof(stars), file.stars == 1u ? "%u STAR" : "%u STARS", file.stars);
    return std::string(file.luigi ? "LUIGI" : "MARIO") + ", " + stars;
}

// The per-file import's rows: each file of the picked save that holds one, where it goes, then the buttons.
void add_import_rows(std::vector<SettingsRow>& rows, const GeneralPageState& state, const GeneralPageHost& host) {
    bool any = false;
    bool replaces = false;
    for (unsigned file = 1u; file <= kSaveImportFiles; ++file) {
        const SaveImportFile& imported = state.import_files[file - 1u];
        if (!holds_file(imported)) continue;
        char label[32]{};
        std::snprintf(label, sizeof(label), "IMPORTED FILE %u", file);
        if (imported.damaged) {
            rows.push_back({label, "DAMAGED", nullptr, "THIS FILE DOES NOT LOAD. IT IS LEFT OUT"});
            continue;
        }
        const unsigned target = state.import_targets[file - 1u];
        std::string value = "LEAVE OUT";
        std::string help = save_file_words(imported);
        if (target >= 1u && target <= kSaveImportFiles) {
            any = true;
            const SaveImportFile& there = state.current_files[target - 1u];
            char text[32]{};
            if (holds_file(there)) {
                replaces = true;
                std::snprintf(text, sizeof(text), "REPLACE FILE %u", target);
                char now[32]{};
                std::snprintf(now, sizeof(now), "IN FILE %u NOW", target);
                help += std::string(". ") + now + ": " + (there.damaged ? std::string("A DAMAGED FILE") : save_file_words(there));
            } else {
                std::snprintf(text, sizeof(text), "ADD AS FILE %u", target);
            }
            value = text;
        }
        rows.push_back({label, value, [&host, file](RenderConfig&, int delta) {
                            if (delta != 0) host.step_import_target(file, delta);
                        },
                        help});
    }
    if (any) {
        rows.push_back(button_row("IMPORT SAVES", {"IMPORT", "CANCEL"},
                                  [&host](RenderConfig&, unsigned index) {
                                      host.act(index == 0u ? GeneralPageAction::ConfirmImport : GeneralPageAction::CancelImport);
                                  },
                                  replaces ? "ADDS THE CHOSEN FILES AND RESTARTS THE GAME. REPLACED FILES ARE BACKED UP"
                                           : "ADDS THE CHOSEN FILES AND RESTARTS THE GAME"));
    } else {
        rows.push_back(button_row("IMPORT SAVES", {"CANCEL"}, [&host](RenderConfig&, unsigned) { host.act(GeneralPageAction::CancelImport); },
                                  "CHOOSE WHERE A FILE GOES"));
    }
    if (state.saves_whole_offered) {
        rows.push_back(button_row("WHOLE SAVE", {"REPLACE"}, [&host](RenderConfig&, unsigned) { host.act(GeneralPageAction::ReplaceAllSaves); },
                                  "REPLACES YOUR SAVE AND RESTARTS THE GAME. THE CURRENT SAVE IS BACKED UP"));
    }
}

}  // namespace

SaveImportTargets save_import_first_targets(const SaveImportFiles& imported, const SaveImportFiles& current) {
    SaveImportTargets targets{};
    std::array<bool, kSaveImportFiles> taken{};
    for (std::size_t i = 0; i < kSaveImportFiles; ++i) taken[i] = holds_file(current[i]);
    for (std::size_t i = 0; i < kSaveImportFiles; ++i) {
        if (!imported[i].exists || imported[i].damaged) continue;
        std::size_t place = kSaveImportFiles;
        if (!taken[i]) {
            place = i;
        } else {
            for (std::size_t j = 0; j < kSaveImportFiles && place == kSaveImportFiles; ++j) {
                if (!taken[j]) place = j;
            }
        }
        if (place == kSaveImportFiles) continue;  // no free file left
        taken[place] = true;
        targets[i] = static_cast<std::uint8_t>(place + 1u);
    }
    return targets;
}

void save_import_step(SaveImportTargets& targets, unsigned file, int delta) {
    if (file < 1u || file > kSaveImportFiles || delta == 0) return;
    std::array<bool, kSaveImportFiles + 1u> other{};  // the user files the other imported files go to
    for (std::size_t i = 0; i < kSaveImportFiles; ++i) {
        if (i + 1u != file && targets[i] >= 1u && targets[i] <= kSaveImportFiles) other[targets[i]] = true;
    }
    // 0 (left out), then 1 to 6: a step at a time, past the taken ones.
    constexpr int kChoices = static_cast<int>(kSaveImportFiles) + 1;
    int at = targets[file - 1u] <= kSaveImportFiles ? targets[file - 1u] : 0;
    const int direction = delta > 0 ? 1 : -1;
    for (int steps = delta > 0 ? delta : -delta; steps > 0; --steps) {
        do {
            at = (at + direction + kChoices) % kChoices;
        } while (at != 0 && other[static_cast<std::size_t>(at)]);
    }
    targets[file - 1u] = static_cast<std::uint8_t>(at);
}
namespace {
// A SAVES row's help, naming whose save it acts on when that is not the player's main one.
std::string saves_help(const GeneralPageState& state, std::string help) {
    if (state.saves_of_mod) help += ". THIS IS THE SAVE OF THE MOD IN PLAY. YOUR MAIN SAVE IS NOT TOUCHED";
    return help;
}

// The SAVES rows' import row, or the per-file import's rows, by the import's step.
void add_saves_import_rows(std::vector<SettingsRow>& rows, const GeneralPageState& state, const GeneralPageHost& host) {
    switch (state.saves_step) {
    case SavesStep::Confirm:
        if (state.saves_by_file) {
            add_import_rows(rows, state, host);
            break;
        }
        rows.push_back(button_row("IMPORT SAVES", {state.saves_replace ? "REPLACE" : "IMPORT", "CANCEL"},
                                  [&host](RenderConfig&, unsigned index) {
                                      host.act(index == 0u ? GeneralPageAction::ConfirmImport : GeneralPageAction::CancelImport);
                                  },
                                  saves_help(state, state.saves_replace
                                                        ? "REPLACES YOUR SAVE AND RESTARTS THE GAME. THE CURRENT SAVE IS BACKED UP"
                                                        : "ADDS THE SAVE AND RESTARTS THE GAME")));
        break;
    case SavesStep::Reading:
        rows.push_back(button_row("IMPORT SAVES", {"CANCEL"}, [&host](RenderConfig&, unsigned) { host.act(GeneralPageAction::CancelImport); },
                                  "READING THE SAVE"));
        break;
    case SavesStep::Importing: rows.push_back({"IMPORT SAVES", "IMPORTING", nullptr, {}}); break;
    default:
        rows.push_back(button_row("IMPORT SAVES", {"IMPORT"}, [&host](RenderConfig&, unsigned) { host.act(GeneralPageAction::ImportSaves); },
                                  state.saves_step == SavesStep::Choosing ? std::string("CHOOSING A FILE")
                                  : state.saves_import_status.empty()
                                      ? saves_help(state, "A WII, DOLPHIN OR SWITCH SAVE, OR A NEBULA BACKUP")
                                      : state.saves_import_status));
        break;
    }
}
}  // namespace

std::vector<SettingsRow> general_page(const RuntimeSettings& runtime, RuntimeSettings& draft_runtime, const GeneralPageHost& host) {
    const GeneralPageState state = host.query(runtime);
    std::vector<SettingsRow> rows;
    // A save import that asks (the save being read, the choice) or is written: a screen of its own, which holds only
    // its rows (MODQA-068). The page's other rows (an export, a folder to open) come back when it ends.
    const bool import_screen = state.saves_offered && (state.saves_step == SavesStep::Reading ||
                                                       state.saves_step == SavesStep::Confirm ||
                                                       state.saves_step == SavesStep::Importing);
    if (import_screen) {
        rows.push_back({"SAVES", {}, nullptr, {}, true});
        add_saves_import_rows(rows, state, host);
        return rows;
    }
    char text[32]{};
    std::snprintf(text, sizeof(text), "%uX", std::clamp(runtime.text_speed, 1u, 4u));
    rows.push_back({"TEXT SPEED", runtime.text_speed >= 4u ? std::string("INSTANT") : std::string(text),
                    [&draft_runtime](RenderConfig&, int delta) {
                        draft_runtime.text_speed = settings_step(std::clamp(draft_runtime.text_speed, 1u, 4u) - 1u, 4u, delta) + 1u;
                    },
                    "HOW FAST DIALOGUE TEXT APPEARS. INSTANT: EACH PAGE AT ONCE"});
    {
        static constexpr const char* kIcons[] = {"AUTO", "WII", "XBOX", "NINTENDO SWITCH", "PLAYSTATION",
                                                 "KEYBOARD AND MOUSE"};
        // Auto names the icons it shows now.
        std::string icons = kIcons[std::min<std::size_t>(static_cast<std::size_t>(runtime.button_icons), 5u)];
        if (runtime.button_icons == ButtonIcons::Auto) {
            const ButtonIcons shown = state.auto_icons;
            icons += shown == ButtonIcons::Xbox          ? " (XBOX)"
                     : shown == ButtonIcons::Nintendo    ? " (NINTENDO SWITCH)"
                     : shown == ButtonIcons::PlayStation ? " (PLAYSTATION)"
                     : shown == ButtonIcons::Keyboard    ? " (KEYBOARD AND MOUSE)"
                                                             : " (WII)";
        }
        rows.push_back({"BUTTON ICONS", icons,
                        [&draft_runtime](RenderConfig&, int delta) {
                            draft_runtime.button_icons = static_cast<ButtonIcons>(
                                settings_step(static_cast<unsigned>(draft_runtime.button_icons), 6u, delta));
                        },
                        "WHICH BUTTON ICONS THE GAME SHOWS. AUTO MATCHES THE CONTROLLER IN USE"});
    }
    {
        // In steps the eye can tell apart; Auto: as large as this screen calls for.
        static constexpr unsigned kSizes[] = {0u, 80u, 90u, 100u, 110u, 120u, 130u, 140u, 150u, 160u, 180u, 200u};
        std::string size = "AUTO";
        if (runtime.menu_text_size != 0u) {
            size = std::to_string(runtime.menu_text_size) + "%";
        }
        rows.push_back({"MENU TEXT SIZE", size,
                        [&draft_runtime](RenderConfig&, int delta) {
                            unsigned index = 0u;
                            for (unsigned i = 0u; i < std::size(kSizes); ++i) {
                                if (kSizes[i] == draft_runtime.menu_text_size) index = i;
                            }
                            draft_runtime.menu_text_size = kSizes[settings_step(index, static_cast<unsigned>(std::size(kSizes)), delta)];
                        },
                        "THE SIZE OF MENU TEXT. AUTO SIZES IT FOR THIS SCREEN"});
    }
    {
        // Nebula's own language, any of the table's the disc's fonts draw (GeneralPageState::drawn_columns). Both rows apply
        // at the next start (game_language_for_boot); every language is named in itself, shown as it is.
        std::vector<const TextLanguage*> offered;
        for (const TextLanguage& own : kTextLanguages) {
            const auto& drawn = state.drawn_columns;
            if (drawn.empty() || std::find(drawn.begin(), drawn.end(), own.column) != drawn.end()) offered.push_back(&own);
        }
        const auto place = [offered](std::string_view column) {
            unsigned at = 0u;
            for (unsigned i = 0u; i < offered.size(); ++i) {
                if (offered[i]->column == column) at = i;
            }
            return at;
        };
        SettingsRow language{"LANGUAGE", std::string(offered[place(state.column)]->shown),
                             [&draft_runtime, &host, place, offered](RenderConfig&, int delta) {
                                 if (delta == 0) return;
                                 const GeneralPageState live = host.query(draft_runtime);
                                 const TextLanguage& chosen =
                                     *offered[settings_step(place(live.column), static_cast<unsigned>(offered.size()), delta)];
                                 // Back on the one that runs: as it was saved (Auto, or French where the region picks which), so
                                 // nothing is left to apply.
                                 draft_runtime.language = chosen.column == live.saved_column ? live.saved_language : GameLanguage(chosen.name);
                             },
                             state.language_help};
        language.names = 2u | 4u;
        rows.push_back(std::move(language));
        const auto& stories = state.story_languages;
        const bool held = std::find(stories.begin(), stories.end(), runtime.story_language) != stories.end();
        SettingsRow story{"STORY LANGUAGE", held ? std::string(language_shown(runtime.story_language)) : state.story_auto,
                          [&draft_runtime, stories](RenderConfig&, int delta) {
                              // Auto, then the data's languages.
                              const auto at = std::find(stories.begin(), stories.end(), draft_runtime.story_language);
                              const unsigned now = at == stories.end() ? 0u : static_cast<unsigned>(at - stories.begin()) + 1u;
                              const unsigned next = settings_step(now, static_cast<unsigned>(stories.size()) + 1u, delta);
                              draft_runtime.story_language = next == 0u ? GameLanguage() : stories[next - 1u];
                          },
                          "THE LANGUAGE OF THE STORY AND DIALOGUE, FROM THOSE ON YOUR DISC. AUTO FOLLOWS THE MENU LANGUAGE"};
        story.names = 2u;
        rows.push_back(std::move(story));
    }
    if (state.focus_loss_offered) {
        static constexpr const char* kFocus[] = {"KEEP RUNNING", "PAUSE", "MUTE"};
        rows.push_back({"ON LOSING FOCUS", kFocus[std::min<std::size_t>(static_cast<std::size_t>(runtime.focus_loss), 2u)],
                        [&draft_runtime](RenderConfig&, int delta) {
                            draft_runtime.focus_loss = static_cast<FocusLoss>(
                                settings_step(static_cast<unsigned>(draft_runtime.focus_loss), 3u, delta));
                        },
                        "WHAT HAPPENS WHEN ANOTHER WINDOW IS IN FRONT. PAUSE OPENS THE PAUSE MENU. MINIMIZING ALWAYS PAUSES THE GAME"});
    }
    {
        static constexpr const char* kShown[] = {"OFF", "FPS", "FPS + FRAME TIME"};
        rows.push_back({"SHOW FPS", kShown[std::min<std::size_t>(static_cast<std::size_t>(runtime.show_fps), 2u)],
                        [&draft_runtime](RenderConfig&, int delta) {
                            draft_runtime.show_fps = static_cast<ShowFps>(
                                settings_step(static_cast<unsigned>(draft_runtime.show_fps), 3u, delta));
                        },
                        "SHOWS THE FRAME RATE IN THE TOP-RIGHT CORNER. FRAME TIME ALSO SHOWS HOW LONG EACH FRAME TAKES"});
    }
    if (state.screenshots_offered) {
        SettingsRow key{"SCREENSHOT KEY", state.screenshot_key,
                        [&host](RenderConfig&, int delta) {
                            if (delta > 0) host.act(GeneralPageAction::ChooseScreenshotKey);
                        },
                        "TAKES A PICTURE OF THE GAME. IF A CONTROL OR A MOD USES THE SAME KEY, NO PICTURE IS TAKEN"};
        key.input = true;
        key.waiting = state.choosing_screenshot_key;
        rows.push_back(std::move(key));
        if (state.folders_open) {
            rows.push_back(button_row("SCREENSHOTS FOLDER", {"OPEN"},
                                      [&host](RenderConfig&, unsigned) { host.act(GeneralPageAction::OpenScreenshotFolder); },
                                      "YOUR SCREENSHOTS ARE SAVED HERE AS PNG FILES"));
        }
    }
    if (state.discord_offered) {
        rows.push_back({"DISCORD STATUS", runtime.discord_status ? std::string("ON") : std::string("OFF"),
                        [&draft_runtime](RenderConfig&, int delta) {
                            if (delta == 0) return;
                            draft_runtime.discord_status = !draft_runtime.discord_status;
                        },
                        "SHOWS YOUR CURRENT GALAXY AND MISSION IN DISCORD"});
    }
    {
        rows.push_back({"MIIS", {}, nullptr, {}, true});
        std::string status = state.choosing_miis ? "CHOOSING FILES" : state.mii_status;
        rows.push_back(button_row("IMPORT MIIS", {"IMPORT"}, [&host](RenderConfig&, unsigned) { host.act(GeneralPageAction::ImportMiis); },
                                  status.empty() ? std::string("MIIS FROM A WII, DS, 3DS, WII U, SWITCH, MII STUDIO OR MII "
                                                               "CREATOR, FOR THE MII ICONS")
                                                 : status));
        const int count = state.mii_count;
        // The library's count alone: it holds any number (mii_import.h), the picker shows them all (P-306).
        char mii_text[32]{};
        std::snprintf(mii_text, sizeof(mii_text), "%d", count);
        rows.push_back({"YOUR MIIS", mii_text, nullptr, "THE MII ICON PICKER ON THE FILE SELECT SHOWS THEM"});
        if (state.folders_open) {
            rows.push_back(button_row("MIIS FOLDER", {"OPEN"}, [&host](RenderConfig&, unsigned) { host.act(GeneralPageAction::OpenMiiFolder); },
                                      "FILES PUT HERE ARE IMPORTED AT EVERY START"));
        }
    }
    if (state.saves_offered) {
        rows.push_back({"SAVES", {}, nullptr, {}, true});
        add_saves_import_rows(rows, state, host);
        if (state.saves_step == SavesStep::Exporting) {
            rows.push_back({"EXPORT SAVES", "EXPORTING", nullptr, {}});
        } else {
            rows.push_back(button_row("EXPORT SAVES", {"EXPORT"}, [&host](RenderConfig&, unsigned) { host.act(GeneralPageAction::ExportSaves); },
                                      state.saves_export_status.empty() ? saves_help(state, "ALL YOUR SAVES IN ONE ZIP FILE")
                                                                        : state.saves_export_status));
        }
        if (state.folders_open) {
            rows.push_back(button_row("SAVES FOLDER", {"OPEN"}, [&host](RenderConfig&, unsigned) { host.act(GeneralPageAction::OpenSaveFolder); },
                                      "REPLACED SAVES ARE KEPT IN A BACKUP FOLDER BESIDE IT"));
        }
    }
    return rows;
}


}  // namespace galaxy::ui
