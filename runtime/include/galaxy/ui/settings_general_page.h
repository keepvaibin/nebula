// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/ui/settings_model.h"

#include <array>
#include <cstdint>

namespace galaxy::ui {

// The SAVES rows' step: a picker open, the game reading the picked save (the per-file import), the player's choice
// asked, an import being written (the game restarts after it), an export being made or saved.
enum class SavesStep : unsigned { Idle, Choosing, Reading, Confirm, Importing, Exporting };

// While a save import is written and the game starts again to read it (Importing), the menu stays open: its frozen
// scene starts no save of the game's own between the write and the restart (P-082). Back, Escape, F1 and the game's
// own close leave it open.
[[nodiscard]] constexpr bool saves_step_holds_menu(SavesStep step) noexcept { return step == SavesStep::Importing; }

// One user file of a save in the per-file import, as the game reads it (nebula_save_import.h).
struct SaveImportFile {
    bool exists = false;   // created
    bool damaged = false;  // does not load
    bool luigi = false;    // its last character Luigi
    unsigned stars = 0;    // that character's power stars
};
inline constexpr std::size_t kSaveImportFiles = 6;
using SaveImportFiles = std::array<SaveImportFile, kSaveImportFiles>;
// Where each imported file goes: a user file, 1 to 6, or 0, left out.
using SaveImportTargets = std::array<std::uint8_t, kSaveImportFiles>;

// The first choice: each imported file that loads in a free user file of the save (its own number when that one is
// free, else the first free one), in order, and left out once none is free.
[[nodiscard]] SaveImportTargets save_import_first_targets(const SaveImportFiles& imported, const SaveImportFiles& current);
// File `file`'s (1 to 6) target `delta` steps on, through "left out" and the user files no other imported file goes
// to, wrapping around.
void save_import_step(SaveImportTargets& targets, unsigned file, int delta);

struct GeneralPageState {
    ButtonIcons auto_icons = ButtonIcons::Game;
    // LANGUAGE: the column Nebula's texts would be in with these settings, and what the settings that run say.
    std::string_view column = "UsEnglish";
    GameLanguage saved_language;  // empty: Auto
    std::string_view saved_column = "UsEnglish";
    // The columns the row offers, in kTextLanguages' order: those the disc's fonts draw (text_language_drawn). Empty: all.
    std::vector<std::string_view> drawn_columns;
    std::string language_help;  // which language the story is in, in the played language already
    // STORY LANGUAGE: the languages the game's data has, and "Auto (English)" in the played language.
    std::vector<GameLanguage> story_languages;
    std::string story_auto;
    std::string mii_status;
    bool choosing_miis = false;
    int mii_count = 0;
    bool folders_open = true;  // the platform shows a folder's files (host_window::folders_open)
    bool focus_loss_offered = false;  // the host acts on a window that loses focus (the desktop hosts)
    bool discord_offered = false;     // Discord's desktop IPC exists here (galaxy::discord::supported)
    // SCREENSHOT KEY: where a key takes screenshots (render/screenshot.h), the set one's name as the keyboard in use prints
    // it, and whether the row waits for another.
    bool screenshots_offered = false;
    std::string screenshot_key;
    bool choosing_screenshot_key = false;
    // SAVES: where the game has a save folder (save_transfer).
    bool saves_offered = false;
    bool saves_of_mod = false;  // the save in play is a mod's own: export and import act on it, and say so
    SavesStep saves_step = SavesStep::Idle;
    bool saves_replace = false;      // Confirm: the import replaces a save that is there
    std::string saves_import_status;  // the last import's result, shown as the row's help
    std::string saves_export_status;  // the last export's
    // Confirm, file by file: the picked save's files, the save's now, and where each imported one goes. A whole import
    // (REPLACE ALL SAVES) is offered beside it when the picked file holds more than this release's save.
    bool saves_by_file = false;
    bool saves_whole_offered = false;
    SaveImportFiles import_files{};
    SaveImportFiles current_files{};
    SaveImportTargets import_targets{};
};

// ConfirmImport writes the choice (file by file, or the whole save); ReplaceAllSaves the whole save beside a choice
// file by file.
enum class GeneralPageAction {
    ImportMiis,
    OpenMiiFolder,
    ImportSaves,
    ConfirmImport,
    ReplaceAllSaves,
    CancelImport,
    ExportSaves,
    OpenSaveFolder,
    ChooseScreenshotKey,
    OpenScreenshotFolder
};
class GeneralPageHost {
public:
    virtual ~GeneralPageHost() = default;
    virtual GeneralPageState query(const RuntimeSettings& settings) const = 0;
    virtual void act(GeneralPageAction action) const = 0;
    // The per-file import's choice for imported file `file` (1 to 6), `delta` steps on (save_import_step).
    virtual void step_import_target(unsigned file, int delta) const = 0;
};

// The host and draft outlive the rows that refer to them.
std::vector<SettingsRow> general_page(const RuntimeSettings& runtime, RuntimeSettings& draft,
                                      const GeneralPageHost& host);

}  // namespace galaxy::ui
