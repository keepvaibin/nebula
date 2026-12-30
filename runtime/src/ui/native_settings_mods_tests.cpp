// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The MODS page with Official Dev Mode's toolkit (--mandatory-mod): its row says it is the Dev toolkit and always on,
// the player's mod it stands in for says it is off while Dev Mode runs, and the toolkit's page offers neither REMOVE nor
// BLOCK (both shown unavailable), as the menu's view gives them to the game.
#include "galaxy/asset_store.h"
#include "galaxy/launch_args.h"
#include "galaxy/luma_capture_service.h"
#include "galaxy/luma_mods_service.h"
#include "galaxy/mod_import.h"
#include "galaxy/mod_log.h"
#include "galaxy/mod_screens.h"
#include "galaxy/mod_stack.h"
#include "galaxy/mods.h"
#include "galaxy/native_settings_pad.h"
#include "galaxy/picked_files.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render/picture_codecs.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/renderer_check.h"
#include "galaxy/render_api.h"
#include "galaxy/test_temp.h"
#include "galaxy/test_wait.h"
#include "galaxy/ui/device_sign.h"
#include "galaxy/ui/settings_threads.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <functional>
#include <luma_capture.h>
#include <luma_modlog.h>
#include <luma_service_provider.h>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
int s_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

using galaxy::render::NativeSettingsInput;
using galaxy::render::NativeSettingsView;

NativeSettingsView view() { return galaxy::render::native_settings_view(); }

// The first row whose label starts with `label` and that is not a heading; -1 for none.
int row_of(const NativeSettingsView& v, const std::string& label, int after = -1) {
    for (std::size_t i = static_cast<std::size_t>(after + 1); i < v.rows.size(); ++i) {
        if (!v.rows[i].heading && v.rows[i].label.rfind(label, 0) == 0) return static_cast<int>(i);
    }
    return -1;
}

// The buttons row holding `word`, and the word's place among its buttons.
bool button_of(const NativeSettingsView& v, const std::string& word, int& row, int& place) {
    for (std::size_t i = 0; i < v.rows.size(); ++i) {
        if (!v.rows[i].buttons) continue;
        const std::string& all = v.rows[i].value;
        std::size_t from = 0;
        for (int at = 0;; ++at) {
            const std::size_t bar = all.find('|', from);
            if (all.substr(from, bar == std::string::npos ? std::string::npos : bar - from) == word) {
                row = static_cast<int>(i);
                place = at;
                return true;
            }
            if (bar == std::string::npos) break;
            from = bar + 1u;
        }
    }
    return false;
}

void dump(const NativeSettingsView& v) {
    for (const auto& r : v.rows) std::fprintf(stderr, "  [%s] [%s]%s\n", r.label.c_str(), r.value.c_str(), r.buttons ? " buttons" : "");
}
// Selects the list row named `label` and presses `word` (DETAILS, SETTINGS) under the lists. False when either is missing.
bool open_page(const std::string& label, const char* word = "DETAILS") {
    NativeSettingsView v = view();
    const int row = row_of(v, label);
    if (row < 0) return false;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
    v = view();
    int buttons = -1;
    int place = -1;
    if (!button_of(v, word, buttons, place)) return false;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, buttons);
    galaxy::render::native_settings_input(NativeSettingsInput::Press, place);
    return true;
}

// Presses `word` on the page shown; false when no row has it.
bool press(const std::string& word) {
    const NativeSettingsView v = view();
    int row = -1;
    int place = -1;
    if (!button_of(v, word, row, place)) return false;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
    galaxy::render::native_settings_input(NativeSettingsInput::Press, place);
    return true;
}

// Leaves a screen of its own by its footer's one button: Back (the pointer's Close, Escape) on a mod's page or the log,
// Done (the pointer's Apply, Enter) on an import's result. False when the screen shows another footer.
bool leave(galaxy::render::NativeSettingsFooter footer) {
    const NativeSettingsView v = view();
    if (!v.locked || v.footer != footer) {
        std::fprintf(stderr, "  locked %d, footer %u\n", v.locked ? 1 : 0, static_cast<unsigned>(v.footer));
        return false;
    }
    galaxy::render::native_settings_input(
        footer == galaxy::render::NativeSettingsFooter::Done ? NativeSettingsInput::Apply : NativeSettingsInput::Close, 0);
    return true;
}
constexpr galaxy::render::NativeSettingsFooter kBack = galaxy::render::NativeSettingsFooter::Back;
constexpr galaxy::render::NativeSettingsFooter kDone = galaxy::render::NativeSettingsFooter::Done;

std::string value_of(const std::string& label) {
    const NativeSettingsView v = view();
    const int row = row_of(v, label);
    return row < 0 ? std::string("(no row)") : v.rows[static_cast<std::size_t>(row)].value;
}

// The row under the lists (MODQA-006): the mods' buttons, then the profile's, every one in the row the menu draws;
// PROFILE moves on to the next profile and says its name.
// EXPORT AS MODPACK with a change to apply (MODQA-044): the list as shown is exported, not the one saved. Vanilla's
// saved list has no mod on that can go in a modpack; Helper Mod turned on is one, so the export goes on to the checker
// (none beside the tests: it fails there) and does not say that no mod is on. The change is undone after.
void export_with_a_change(int buttons) {
    NativeSettingsView v = view();
    const int helper = row_of(v, "Helper Mod");
    expect(helper >= 0, "Vanilla lists Helper Mod");
    if (helper < 0) return;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, helper);
    galaxy::render::native_settings_input(NativeSettingsInput::MoveMod, 2 << 16);  // dropped at the top of the mods on
    v = view();
    expect(v.status == galaxy::render::NativeSettingsStatus::Pending, "turning a mod on is a change to apply");
    int row = -1;
    int place = -1;
    expect(button_of(v, "EXPORT AS MODPACK", row, place) && row == buttons, "EXPORT AS MODPACK is offered with it");
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
    galaxy::render::native_settings_input(NativeSettingsInput::Press, place);
    std::string said;
    (void)galaxy::test_wait([&] {
        v = view();
        said = v.help;
        return said.find("NOT BE EXPORTED") != std::string::npos || said.find("CAN GO IN A MODPACK") != std::string::npos;
    }, std::chrono::milliseconds(25));
    expect(said == "THE MODPACK COULD NOT BE EXPORTED", "EXPORT with a change to apply exports the list as shown");
    if (said != "THE MODPACK COULD NOT BE EXPORTED") std::fprintf(stderr, "  export said: %s (status %d)\n", said.c_str(), static_cast<int>(v.status));
    galaxy::render::native_settings_input(NativeSettingsInput::Revert, 0);
    expect(view().status != galaxy::render::NativeSettingsStatus::Pending, "and the change is undone");
}

// The rows the player changed are marked, on a page and in the mods' lists, and leaving with them lists each with its
// value before and now, whatever page shows; staying keeps them, undoing takes the marks away.
void changes_marked_and_listed() {
    const auto marked = [] {
        std::string rows;
        for (const auto& r : view().rows) rows += r.changed ? r.label + "=" + r.value + ";" : std::string();
        return rows;
    };
    NativeSettingsView v = view();
    const unsigned mods = v.page;
    expect(marked().empty(), "no mod is marked before a change");
    const int helper = row_of(v, "Helper Mod");
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, helper);
    galaxy::render::native_settings_input(NativeSettingsInput::MoveMod, 2 << 16);
    expect(marked().rfind("Helper Mod", 0) == 0, "a mod turned on is marked in its list");
    int audio = -1;
    for (std::size_t i = 0; i < v.pages.size(); ++i) audio = v.pages[i] == "AUDIO" ? static_cast<int>(i) : audio;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectPage, audio);
    v = view();
    expect(marked().empty(), "nothing on AUDIO is marked yet");
    int row = -1;
    for (std::size_t i = 0; i < v.rows.size() && row < 0; ++i) row = !v.rows[i].heading && v.rows[i].changes && v.rows[i].slider_steps > 1u ? static_cast<int>(i) : -1;
    expect(row >= 0, "AUDIO has a level to change");
    const std::string label = v.rows[static_cast<std::size_t>(row)].label;
    const std::string before = v.rows[static_cast<std::size_t>(row)].value;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
    galaxy::render::native_settings_input(NativeSettingsInput::Change, v.rows[static_cast<std::size_t>(row)].slider_at == 0u ? 1 : -1);
    v = view();
    const std::string now = v.rows[static_cast<std::size_t>(row)].value;
    expect(now != before && marked() == label + "=" + now + ";", "the level changed is the one row marked");
    galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
    v = view();
    expect(v.status == galaxy::render::NativeSettingsStatus::Leave && v.open, "leaving with changes asks");
    expect((v.status_number & 0xffff) >= 2 && (v.status_number >> 16 & 0xff) == 0 && (v.status_number >> 24 & 0x7f) == 1,
           "it counts them and their pages");
    expect(v.long_text.find("0\t" + label + "\t" + before + "\t" + now) != std::string::npos, "it lists the level before and now");
    expect(v.long_text.find("1\tHelper Mod\tOFF\tON") != std::string::npos, "it lists the mod turned on");
    if (v.long_text.empty() || s_failures != 0) std::fprintf(stderr, "  listed: %s\n", v.long_text.c_str());
    galaxy::render::native_settings_input(NativeSettingsInput::Change, 1);
    expect(view().status_number == v.status_number, "one page turns to itself");
    galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
    v = view();
    expect(v.open && v.status != galaxy::render::NativeSettingsStatus::Leave && marked() == label + "=" + now + ";", "staying keeps the changes");
    galaxy::render::native_settings_input(NativeSettingsInput::Revert, 0);
    expect(marked().empty(), "undoing takes the marks away");
    galaxy::render::native_settings_input(NativeSettingsInput::SelectPage, static_cast<int>(mods));
    expect(marked().empty() && view().page == mods, "in the mods' lists too");
}

// EXPORT AS MODPACK's members (MODQA-051): a .luma the start's check refused, or one that could not be read, is left
// out and named; what is no .luma is counted; the rest goes in, in order.
void export_choice() {
    const auto manifest = [](const char* id) {
        auto m = std::make_shared<galaxy::luma::Manifest>();
        m->id = id;
        m->version = "1.0.0";
        return m;
    };
    std::vector<galaxy::mods::ModInfo> mods(5);
    const char* const ids[] = {"qa.fine", "qa.webp", "loose", "qa.cut", "qa.off"};
    for (std::size_t i = 0; i < mods.size(); ++i) {
        mods[i].id = ids[i];
        mods[i].enabled = true;
        mods[i].package = i != 2u;
        if (mods[i].package) mods[i].luma = manifest(ids[i]);
    }
    mods[1].check_refused = true;  // the check refused it at this start
    mods[3].unreadable = true;
    mods[4].enabled = false;
    mods[4].check_refused = true;
    const galaxy::modlog::ExportChoice choice = galaxy::modlog::choose_export(mods);
    expect(choice.members.size() == 1u && choice.members[0] == &mods[0], "only the mod without errors goes in the pack");
    expect(choice.with_errors == std::vector<std::string>{"qa.webp", "qa.cut"}, "the refused and the unreadable are named");
    expect(choice.left_out == 1u, "a mod that is no .luma is counted as before");
    // The run log's line counts every mod left out and names those with errors (MODQA-052).
    galaxy::modlog::PackExport made;
    made.ok = true;
    made.members = 6u;
    made.with_errors = {"qa.webp"};
    expect(galaxy::modlog::export_summary(made) == "written (6 mods, 1 left out: qa.webp has errors)",
           "the export's log line counts the mod with errors it names");
    made.left_out = 2u;
    expect(galaxy::modlog::export_summary(made) == "written (6 mods, 3 left out: 2 are not .luma files; qa.webp has errors)",
           "and those that are no .luma with it");
    if (galaxy::modlog::export_summary(made).find("3 left out") == std::string::npos) {
        std::fprintf(stderr, "  export said: %s\n", galaxy::modlog::export_summary(made).c_str());
    }
}

// The modpack's luma.json head names the pack as the player typed it: a JSON string whatever the name holds. The
// escaper is in mod_log.h, for the Android launcher's import library, which builds the export without the log.
void export_head_text() {
    std::string out;
    galaxy::modlog::append_json_text(out, std::string_view("My \"Pack\" C:\\mods\n\x01\x1f\x7f\xc3\xa9", 23));
    expect(out == "\"My \\\"Pack\\\" C:\\\\mods\\u000a\\u0001\\u001f\x7f\xc3\xa9\"",
           "a pack's name in JSON: quotes and backslashes escaped, control bytes as \\u00xx, the rest as given");
    if (out.find("u000a") == std::string::npos) std::fprintf(stderr, "  JSON text was: %s\n", out.c_str());
    // What is no UTF-8 (a mod's text can hold any byte): half a surrogate pair, a cut character, a long form of '/', a
    // character past U+10FFFF, a stray byte; then two characters that are whole.
    out.clear();
    galaxy::modlog::append_json_text(out, "\xed\xa0\x80|\xe3\x81|\xc0\xaf|\xf4\x90\x80\x80|\x80|\xf0\x9f\x8d\x84|\xe3\x81\x82|\xe3");
    const std::string none = "\xEF\xBF\xBD";
    expect(out == "\"" + none + none + none + "|" + none + none + "|" + none + none + "|" + none + none + none + none + "|" + none +
                      "|\xf0\x9f\x8d\x84|\xe3\x81\x82|" + none + "\"",
           "bytes that are no UTF-8 in JSON: U+FFFD for each, whole characters as given");
}

// A mod with errors is red on the lists (MODQA-051): Not A Mod holds no mod; the toolkit has no error.
void fault_marks(int toolkit) {
    const NativeSettingsView v = view();
    const int faulty = row_of(v, "Not A Mod");
    expect(faulty >= 0 && v.rows[static_cast<std::size_t>(faulty)].shared, "a mod with errors is marked on its list");
    if (faulty < 0) dump(v);
    expect(toolkit >= 0 && !v.rows[static_cast<std::size_t>(toolkit)].shared, "a mod without errors is not");
}

// DELETE PROFILE asks first: its file goes only once the player says yes.
void delete_asks(int row) {
    const auto saved = [] { return galaxy::mods::mod_profiles(); };
    const auto press = [row](const char* word) {
        const NativeSettingsView now = view();
        int at = -1;
        int place = -1;
        if (!button_of(now, word, at, place) || at != row) return false;
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
        galaxy::render::native_settings_input(NativeSettingsInput::Press, place);
        return true;
    };
    const auto before = saved();
    expect(press("SAVE AS PROFILE") && saved().size() == before.size() + 1u, "SAVE AS PROFILE keeps the list");
    const auto kept = saved();
    const auto asking = [] {
        const NativeSettingsView now = view();
        return now.status == galaxy::render::NativeSettingsStatus::ModForgetAsk && now.status_number == 1;
    };
    expect(press("DELETE PROFILE") && asking() && saved() == kept, "DELETE PROFILE asks first and deletes nothing");
    galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
    expect(!asking() && saved() == kept, "no keeps it");
    expect(press("DELETE PROFILE") && asking(), "DELETE PROFILE asks again");
    galaxy::render::native_settings_input(NativeSettingsInput::Apply, 0);
    expect(!asking() && saved() == before, "yes deletes it");
}

void profile_buttons() {
    NativeSettingsView v = view();
    int row = -1;
    int place = -1;
    const bool all = button_of(v, "SAVE AS PROFILE", row, place) && (button_of(v, "DELETE PROFILE", row, place) || button_of(v, "-DELETE PROFILE", row, place)) &&
                     button_of(v, "EXPORT AS MODPACK", row, place) && button_of(v, "RESCAN", row, place);
    expect(all, "the row under the lists has the profile's buttons");
    std::string word;  // "PROFILE: <name>"
    int profile = -1;
    if (all) {
        const std::string& value = v.rows[static_cast<std::size_t>(row)].value;
        const std::size_t at = value.find("PROFILE: ");
        word = at == std::string::npos ? std::string() : value.substr(at, value.find('|', at) - at);
        for (std::size_t from = 0, i = 0;; ++i) {
            if (value.compare(from, 9, "PROFILE: ") == 0) profile = static_cast<int>(i);
            const std::size_t bar = value.find('|', from);
            if (bar == std::string::npos) break;
            from = bar + 1u;
        }
    }
    expect(profile >= 0 && !word.empty(), "with PROFILE and its name");
    if (!all || profile < 0) {
        dump(v);
        return;
    }
    // The profile's name is the game's words (none in a test): what a press does shows in the lists. The first press
    // keeps the player's list and moves on to Vanilla, every mod off but Dev Mode's toolkit; going round comes back to
    // the list. Each switch asks to restart now (Later).
    const auto on = [] {
        const NativeSettingsView now = view();
        return std::count_if(now.rows.begin(), now.rows.end(), [](const auto& r) { return r.mod_list == 2u && !r.heading; });
    };
    const auto next_profile = [row, profile] {
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
        galaxy::render::native_settings_input(NativeSettingsInput::Press, profile);
        if (view().status == galaxy::render::NativeSettingsStatus::ModsRestartAsk) {
            galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
        }
    };
    const auto before = on();
    next_profile();
    const auto vanilla = on();
    expect(before > 3 && vanilla < before, "PROFILE moves on to Vanilla: the mods off");
    if (vanilla >= before) std::fprintf(stderr, "  on before %d, after %d\n", static_cast<int>(before), static_cast<int>(vanilla));
    export_with_a_change(row);
    changes_marked_and_listed();
    for (int turn = 0; turn < 8 && on() != before; ++turn) next_profile();
    expect(on() == before, "and round again to the player's list");
    delete_asks(row);
    expect(view().status != galaxy::render::NativeSettingsStatus::ModsRestartAsk, "with no question left up");
}

// The log's page (MODQA-033): an entry longer than any row has OPEN, which shows it whole.
constexpr const char* kLongEntry =
    "Words and Tables: objinfo row 12, column scale_x is also changed by Object Size; Words and Tables's change is used "
    "(it is higher in the list).";
const void* fake_next(const void* after, LumaModLogView* view) {
    static const int kOne = 0;
    if (after != nullptr) return nullptr;
    if (view != nullptr) {
        view->source = 1u;
        view->level = 1u;
        view->code = 404u;
        view->count = 1u;
        view->mod = "card.mod";
        view->file = "luma.json";
        view->text = kLongEntry;
        view->english = kLongEntry;
        view->code_name = "L404";
    }
    return &kOne;
}
const void* fake_next_mod(const void* after, const char** id, std::uint32_t* past) {
    static const int kOne = 0;
    if (after != nullptr) return nullptr;
    *id = "card.mod";
    *past = 0u;
    return &kOne;
}
void* fake_symbol(const char* name) {
    if (std::strcmp(name, "luma_modlog_next") == 0) return reinterpret_cast<void*>(&fake_next);
    if (std::strcmp(name, "luma_modlog_next_mod") == 0) return reinterpret_cast<void*>(&fake_next_mod);
    return nullptr;
}

void log_open() {
    galaxy::modlog::begin(&fake_symbol, 1u);
    NativeSettingsView v = view();
    int row = -1;
    int place = -1;
    for (std::size_t i = 0; i < v.rows.size() && row < 0; ++i) {
        if (v.rows[i].buttons && v.rows[i].value.find("LOG") != std::string::npos) {
            const std::string& all = v.rows[i].value;
            int at = 0;
            for (std::size_t from = 0;; ++at) {
                const std::size_t bar = all.find('|', from);
                if (all.compare(from, 3, "LOG") == 0) {
                    row = static_cast<int>(i);
                    place = at;
                    break;
                }
                if (bar == std::string::npos) break;
                from = bar + 1u;
            }
        }
    }
    expect(row >= 0, "the lists have LOG");
    if (row < 0) {
        dump(v);
        return;
    }
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
    galaxy::render::native_settings_input(NativeSettingsInput::Press, place);
    v = view();
    const int entry = row_of(v, "Words and Tables: objinfo");
    expect(entry >= 0 && v.rows[static_cast<std::size_t>(entry)].buttons && v.rows[static_cast<std::size_t>(entry)].value == "OPEN",
           "a log entry's row has OPEN");
    if (entry < 0) {
        dump(v);
        return;
    }
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, entry);
    v = view();
    expect(v.help.rfind("luma.json", 0) == 0 && v.help.find("is used") != std::string::npos,
           "its line under the page names the file, then the entry");
    galaxy::render::native_settings_input(NativeSettingsInput::Press, 0);
    v = view();
    expect(v.status == galaxy::render::NativeSettingsStatus::ModAbout && v.long_text.find("(it is higher in the list).") != std::string::npos,
           "OPEN shows the entry whole");
    galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
    v = view();
    expect(v.status != galaxy::render::NativeSettingsStatus::ModAbout, "and closes back to the log");
    expect(leave(kBack), "the log closes");
    galaxy::modlog::begin(nullptr, 0u);
}

// FORGET on the log's REMOVED MODS line (services/mods.md 8) drops a removed mod's kept data only once the player says yes:
// pressing it asks; a held key's repeats and Escape keep everything; Enter on a fresh press forgets, once.
std::vector<std::string> s_forgotten;
void forget_asks_first() {
    galaxy::luma_mods::set_save_half({[](std::vector<std::string>& out) { out = {"gone-mod"}; },
                                      [](std::string_view id) -> std::uint64_t { return id == "gone-mod" ? 4096u : 0u; },
                                      [](std::string_view id) { s_forgotten.emplace_back(id); }});
    // The page reads what removed mods keep once a visit: RESCAN reads it again, as a player's would.
    expect(press("RESCAN"), "the lists offer RESCAN");
    const auto open_log = [] {
        NativeSettingsView v = view();
        bool pressed = false;
        for (std::size_t r = 0; r < v.rows.size() && !pressed; ++r) {
            if (!v.rows[r].buttons) continue;
            int at = 0;
            for (std::size_t from = 0;; ++at) {
                const std::size_t bar = v.rows[r].value.find('|', from);
                if (v.rows[r].value.compare(from, 3, "LOG") == 0) {
                    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, static_cast<int>(r));
                    galaxy::render::native_settings_input(NativeSettingsInput::Press, at);
                    pressed = true;
                    break;
                }
                if (bar == std::string::npos) break;
                from = bar + 1u;
            }
        }
        if (!pressed) return false;
        v = view();
        for (std::size_t r = 0; r < v.rows.size(); ++r) {
            // Its words are the log's table's (none loaded here): the line is the REMOVED MODS line's one FORGET.
            if (v.rows[r].buttons && v.rows[r].value == "FORGET") {
                galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, static_cast<int>(r));
                galaxy::render::native_settings_input(NativeSettingsInput::Press, 0);
                return true;
            }
        }
        dump(v);
        return false;
    };
    const auto asking = [] { return view().status == galaxy::render::NativeSettingsStatus::ModForgetAsk; };
    expect(open_log(), "the log lists the removed mod with FORGET");
    expect(asking() && s_forgotten.empty(), "FORGET asks first and forgets nothing");
    (void)galaxy::render::native_settings_handle_window_key(0x0Du, true);  // Enter held from before: a repeat
    expect(asking() && s_forgotten.empty(), "a held key's repeat answers nothing");
    (void)galaxy::render::native_settings_handle_window_key(0x1Bu, false);  // Escape
    expect(!asking() && s_forgotten.empty(), "Escape keeps what the mod kept");
    (void)galaxy::render::native_settings_handle_window_key(0x08u, false);  // Backspace: off the log
    expect(open_log() && asking(), "FORGET asks again");
    (void)galaxy::render::native_settings_handle_window_key(0x08u, false);  // Backspace
    expect(!asking() && s_forgotten.empty(), "Backspace keeps it too");
    (void)galaxy::render::native_settings_handle_window_key(0x08u, false);
    expect(open_log() && asking(), "and FORGET asks once more");
    (void)galaxy::render::native_settings_handle_window_key(0x0Du, false);  // Enter, pressed now
    expect(!asking() && s_forgotten.size() == 1u && s_forgotten.front() == "gone-mod", "Enter on a fresh press forgets it, once");
    if (view().locked) (void)leave(kBack);
    galaxy::luma_mods::set_save_half({});
}

// What the import told the host of each file handed to it (galaxy::imported_file): iOS lets its copy in Documents/Imported
// go only for a mod the import took.
std::mutex s_ended_mutex;
std::vector<std::pair<std::filesystem::path, bool>> s_ended;  // under s_ended_mutex
void import_ended(const std::filesystem::path& handed, bool imported) {
    const std::lock_guard<std::mutex> lock(s_ended_mutex);
    s_ended.emplace_back(handed, imported);
}

// Whether the renderer has a texture folder of the mod in the folder `name`.
bool pack_in_use(const std::filesystem::path& mods, const char* name) {
    const std::vector<std::filesystem::path> folders = galaxy::render::texture_pack_mod_folders();
    return std::any_of(folders.begin(), folders.end(), [&](const std::filesystem::path& folder) {
        return folder.lexically_relative(mods).begin()->string() == name;
    });
}

// A texture pack of one picture; two alike would be one pack to the import.
void write_pack(const std::filesystem::path& folder, std::uint8_t shade) {
    const std::vector<std::uint8_t> texels(16u * 16u * 4u, shade);
    std::filesystem::create_directories(folder / "Layouts");
    expect(galaxy::render::write_png(folder / "Layouts" / "tex1_440x256_66579db7433db2a9_5.png", 16u, 16u, texels.data()),
           "a pack's picture is written");
}

// A texture pack that comes while the game runs is in use at once, as the page says it is on: one dropped on the window
// before the mods page was ever open, one copied into the mods folder by hand. The renderer has it when the import ends,
// whether or not the player leaves the page open until the folder is read again. One taken away goes. The first test here:
// the list is still the start's own.
void packs_come_and_go(const std::filesystem::path& root) {
    const std::filesystem::path mods = root / "mods";
    // As the host starts: the scan's packs to the renderer, the scan to the page.
    const std::vector<galaxy::mods::ModInfo> start = galaxy::mods::scan_mods("RMGE01");
    galaxy::render::set_texture_pack_mod_folders(galaxy::mods::texture_folders(start), galaxy::mods::texture_folder_categories_off(start));
    galaxy::render::host_window::mods_scanned_at_start(start);
    write_pack(mods / "Hand Pack", 100u);
    write_pack(root / "dropped" / "Drop Pack", 200u);
    {
        const std::lock_guard<std::mutex> lock(s_ended_mutex);
        s_ended.clear();
    }
    galaxy::set_imported_file_hook(&import_ended);
    galaxy::render::native_settings_files_dropped({root / "dropped" / "Drop Pack"});
    // Nothing draws the page here: the import's own end hands the packs over.
    expect(galaxy::test_wait([&] { return pack_in_use(mods, "Drop Pack"); }),
           "a pack dropped on the window is in use when its import ends");
    expect(pack_in_use(mods, "Hand Pack"), "and one copied into the mods folder since the start");
    galaxy::set_imported_file_hook(nullptr);
    {
        const std::lock_guard<std::mutex> lock(s_ended_mutex);
        expect(s_ended.size() == 1u && s_ended.front().second, "the dropped pack was imported");
    }
    expect(galaxy::test_wait([] { return leave(kDone); }), "the import's result closes");
    // Taken away by hand, and the folder read again: off.
    std::error_code error;
    for (const char* name : {"Hand Pack", "Drop Pack"}) std::filesystem::remove_all(mods / name, error);
    galaxy::mods::mods_changed_on_disk();
    expect(galaxy::test_wait([&] {
               (void)view();
               return !pack_in_use(mods, "Drop Pack") && !pack_in_use(mods, "Hand Pack");
           }, std::chrono::milliseconds(20)),
           "packs taken out of the mods folder are no longer in use");
    galaxy::render::native_settings_input(NativeSettingsInput::CloseUnseen, 0);
}

// In a safe start every mod is off, and the list keeps the player's choices: a pack that comes shows on it and stays off
// for this start. The last test here: a process is one start.
void safe_start_leaves_packs_off(const std::filesystem::path& root) {
    expect(galaxy::mods::take_safe_start(true) != galaxy::mods::SafeStart::kNo, "a safe start");
    galaxy::render::set_texture_pack_mod_folders({});
    std::error_code error;
    std::filesystem::remove_all(root / "mods" / "code-q", error);  // it asks its question before the page
    galaxy::render::native_settings_input(NativeSettingsInput::Open, 0);
    NativeSettingsView v = view();
    for (std::size_t i = 0; i < v.pages.size(); ++i) {
        if (v.pages[i] == "MODS") galaxy::render::native_settings_input(NativeSettingsInput::SelectPage, static_cast<int>(i));
    }
    galaxy::render::native_settings_input(NativeSettingsInput::Revert, 0);  // with a choice not saved yet the folder waits
    write_pack(root / "mods" / "Safe Pack", 50u);
    galaxy::mods::mods_changed_on_disk();
    expect(galaxy::test_wait([] { return row_of(view(), "Safe Pack") >= 0; }, std::chrono::milliseconds(20)),
           "a pack that came in a safe start is on the list");
    expect(galaxy::render::texture_pack_mod_folders().empty(), "and not in use in it");
}

// An import's result page (MODQA-012): a finding's row has OPEN, which shows the whole of it, its file first. A mod
// dropped here is refused with a finding (no mod checker beside the tests), on the import's own thread. The host is told
// once, with the path it handed over, that the import did not take it (C-32: iOS keeps such a mod in Imported).
void import_finding_open(const std::filesystem::path& folder) {
    write(folder / "luma.json", R"({"format":"1.0","id":"drop-mod","name":"Drop Mod","version":"1.0.0","game":{"id":"RMG"}})");
    std::filesystem::create_directories(folder / "layers" / "layer");
    {
        const std::lock_guard<std::mutex> lock(s_ended_mutex);
        s_ended.clear();
    }
    galaxy::set_imported_file_hook(&import_ended);
    galaxy::render::native_settings_files_dropped({folder});
    NativeSettingsView v;
    int found = -1;
    (void)galaxy::test_wait([&] {
        v = view();
        for (std::size_t r = 0; r < v.rows.size() && found < 0; ++r) {
            if (v.rows[r].buttons && v.rows[r].value == "OPEN" && !v.rows[r].label.empty()) found = static_cast<int>(r);
        }
        return found >= 0;
    }, std::chrono::milliseconds(25));
    expect(found >= 0, "an import's finding has OPEN");
    {
        const std::lock_guard<std::mutex> lock(s_ended_mutex);
        expect(s_ended.size() == 1u && s_ended.front().first == folder && !s_ended.front().second,
               "the host is told once, with the path it handed, that the refused mod was not imported");
        if (s_ended.size() != 1u) std::fprintf(stderr, "  told %zu times\n", s_ended.size());
    }
    galaxy::set_imported_file_hook(nullptr);
    if (found < 0) {
        dump(v);
        return;
    }
    const std::string text = v.rows[static_cast<std::size_t>(found)].label;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, found);
    galaxy::render::native_settings_input(NativeSettingsInput::Press, 0);
    v = view();
    expect(v.status == galaxy::render::NativeSettingsStatus::ModAbout && v.long_text.find(text) != std::string::npos,
           "OPEN shows the finding whole");
    if (v.long_text.find(text) == std::string::npos) std::fprintf(stderr, "  finding: %s\n  shown: %s\n", text.c_str(), v.long_text.c_str());
    galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
    v = view();
    expect(v.status != galaxy::render::NativeSettingsStatus::ModAbout, "and closes back to the result");
    expect(leave(kDone), "the result page closes");
}

// A mod's page, NEEDS and OVERLAPS: a need that is off is turned on from it, one not installed says so; a mod overridden
// by another is moved above it, and then overrides it.
void needs_and_overlaps() {
    expect(open_page("Needer Mod"), "the needing mod's page opens");
    NativeSettingsView v = view();
    expect(row_of(v, "NEEDS") >= 0 || std::any_of(v.rows.begin(), v.rows.end(), [](const auto& r) { return r.heading && r.label == "NEEDS"; }),
           "its page has NEEDS");
    expect(value_of("absent") == "NOT INSTALLED", "a need not installed says so");
    expect(value_of("Helper Mod") == "TURN ON", "a need that is off offers TURN ON");
    if (value_of("Helper Mod") != "TURN ON") dump(v);
    expect(press("TURN ON") && value_of("Helper Mod") == "ON", "TURN ON puts the need on");
    expect(leave(kBack), "the page closes");

    expect(open_page("Loser Mod"), "the overridden mod's page opens");
    v = view();
    expect(value_of("Winner Mod") == "MOVE ABOVE", "the mod that wins offers MOVE ABOVE");
    if (value_of("Winner Mod") != "MOVE ABOVE") dump(v);
    expect(press("MOVE ABOVE") && value_of("Winner Mod") == "OVERRIDES", "after MOVE ABOVE this mod overrides it");
    expect(leave(kBack), "the page closes");
}
// The heading named `label`; -1 for none.
int heading_of(const NativeSettingsView& v, const std::string& label) {
    for (std::size_t i = 0; i < v.rows.size(); ++i) {
        if (v.rows[i].heading && v.rows[i].label == label) return static_cast<int>(i);
    }
    return -1;
}

// The Settings page's draft: a change waits for Apply, Back asks about it, Discard and Undo drop it.
void settings_draft() {
    using galaxy::render::NativeSettingsFooter;
    using galaxy::render::NativeSettingsStatus;
    const auto turn = [] {
        const int row = row_of(view(), "Show the panel");
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
        // A step stops at the ends: left turns it off, right on.
        (void)galaxy::render::native_settings_handle_window_key(value_of("Show the panel") == "ON" ? 0x25u : 0x27u, false);
    };
    const auto key = [](unsigned vk) { (void)galaxy::render::native_settings_handle_window_key(vk, false); };
    expect(open_page("Card Mod", "SETTINGS"), "the card mod's SETTINGS opens");
    NativeSettingsView v = view();
    expect(value_of("Show the panel") == "ON", "a toggle that is on reads ON");
    expect(v.footer == NativeSettingsFooter::Page && row_of(v, "SOURCE") < 0 && row_of(v, "Ana") < 0,
           "Apply and Back, and nothing of DETAILS");
    turn();
    expect(value_of("Show the panel") == "OFF", "the row shows the draft");
    key(0x1Bu);
    expect(view().status == NativeSettingsStatus::Leave, "Back with a change not applied asks");
    key(0x1Bu);
    expect(view().status != NativeSettingsStatus::Leave && value_of("Show the panel") == "OFF", "Escape stays, the draft kept");
    key(0x1Bu);
    key(0x08u);
    v = view();
    expect(!v.locked && row_of(v, "Card Mod") >= 0, "Discard drops the draft and goes back to the lists");
    expect(open_page("Card Mod", "SETTINGS") && value_of("Show the panel") == "ON", "read again, it is as it was");
    turn();
    key(0x08u);
    expect(view().locked && value_of("Show the panel") == "ON", "Undo drops the draft and stays");
    turn();
    key(0x0Du);
    expect(view().locked && value_of("Show the panel") == "OFF", "Apply keeps the page up");
    expect(galaxy::test_wait([&key] {
               key(0x1Bu);
               return !view().locked || view().status == NativeSettingsStatus::Leave;
           }) && view().status != NativeSettingsStatus::Leave,
           "after Apply, Back goes to the lists without a question");
    expect(open_page("Card Mod", "SETTINGS") && value_of("Show the panel") == "OFF", "the applied value is read again");
    turn();
    key(0x0Du);
    expect(galaxy::test_wait([&key] {
               key(0x1Bu);
               return !view().locked;
           }),
           "back to the lists, the option on again as the rest of the test has it");
}

// A format 1.1 mod's page, its card: source and issues, the Nebula range, categories and tags, then CREDITS, each name
// with what they did.
void card() {
    expect(open_page("Card Mod"), "the card mod's page opens");
    NativeSettingsView v = view();
    expect(value_of("SOURCE") == "https://s.example" && value_of("ISSUES") == "https://i.example", "its source and issues");
    expect(value_of("MADE FOR") == "Nebula >=2.0.0 <3.0.0", "the Nebula versions it is made for");
    expect(value_of("CATEGORIES") == "Gameplay, Quality of Life", "its categories");
    expect(value_of("TAGS") == "speedrun, hard", "its tags");
    expect(row_of(v, "Show the panel") < 0, "DETAILS holds no option: those are on SETTINGS");
    const int credits = heading_of(v, "CREDITS");
    const int ana = row_of(v, "Ana", credits);
    const int bo = row_of(v, "Bo", credits);
    expect(credits >= 0 && ana > credits && bo > ana && v.rows[static_cast<std::size_t>(ana)].value == "Art" &&
               v.rows[static_cast<std::size_t>(bo)].value == "Code",
           "CREDITS: each name with what they did, in order");
    if (credits < 0 || ana < 0) dump(v);
    // ABOUT (MODQA-032): every page fits the window (at most 18 lines of 100 characters, 1100 bytes), nothing of
    // the description is lost, and a picture's page has its caption.
    expect(press("ABOUT"), "its ABOUT opens");
    // Its banner over page 1's text, not on a page of its own; page 1 shorter for it.
    v = view();
    expect(v.picture != nullptr && v.picture_header && v.picture->width == 8u && v.picture->height == 2u &&
               v.picture->rgba.size() == 64u && v.picture->rgba[0] == 200u && v.picture->rgba[3] == 255u,
           "the banner heads page 1");
    std::vector<std::string> pages;
    for (int turn = 0; turn < 40; ++turn) {
        v = view();
        if (v.status != galaxy::render::NativeSettingsStatus::ModAbout) break;
        if (!pages.empty() && v.picture_header) {
            expect(false, "only page 1 has a header");
        }
        // Its number: status_number, or while a picture loads -(number * 4 + state).
        const int number = v.status_number > 0 ? v.status_number : -v.status_number / 4;
        if (static_cast<int>(pages.size()) >= number) break;
        pages.push_back(v.long_text);
        galaxy::render::native_settings_input(NativeSettingsInput::Apply, 0);
    }
    bool fits = pages.size() >= 4u;
    std::string all;
    for (const std::string& page : pages) {
        std::size_t lines = 0;
        std::size_t from = 0;
        for (;;) {
            const std::size_t end = page.find('\n', from);
            const std::size_t length = (end == std::string::npos ? page.size() : end) - from;
            lines += length == 0u ? 1u : (length + 99u) / 100u;
            if (end == std::string::npos) break;
            from = end + 1u;
        }
        fits = fits && lines <= (all.empty() ? 12u : 18u) && page.size() <= 1100u && !page.empty() && page.front() != '\n';
        if (lines > 18u || page.size() > 1100u) std::fprintf(stderr, "  page of %zu lines, %zu bytes\n", lines, page.size());
        all += page + "\n";
    }
    expect(fits, "each ABOUT page fits the window");
    bool heading_last = false;
    for (std::size_t i = 0; i + 1u < pages.size(); ++i) {
        const std::size_t line = pages[i].rfind('\n');
        const std::string last = pages[i].substr(line == std::string::npos ? 0u : line + 1u);
        if (last.size() >= 2u && last[0] == '\x01' && last[1] >= '1' && last[1] <= '3') {
            heading_last = true;
            std::fprintf(stderr, "  page %zu ends with a heading: %s\n", i + 1u, last.c_str() + 2);
        }
    }
    expect(!heading_last, "no ABOUT page ends with a heading: it goes with its text");
    std::string words = all;
    std::replace(words.begin(), words.end(), '\n', ' ');
    bool every = words.find("Item 30 of the list.") != std::string::npos && words.find("word199 end.") != std::string::npos;
    for (std::size_t i = 0, from = 0; i < 200u && every; ++i) {
        const std::size_t at = words.find("word" + std::to_string(i) + " ", from);
        every = at != std::string::npos;
        from = at;
    }
    expect(every, "and the whole description is there, in order");
    // Styled (MODQA-032 part 2): the mod's name and the description's heading as headings, the note as a card's line
    // with its bold and badge, as the window draws them (NebulaRichPage.hpp).
    expect(!pages.empty() && pages[0].rfind("\x01" "1", 0) == 0 && all.find("\n\x01" "1Card\n") != std::string::npos,
           "the ABOUT page's headings are marked");
    expect(all.find("\x01nRead \x02" "bthis\x03 \x02g3NEW\x03.") != std::string::npos, "a note's line is marked, its bold and badge too");
    if (pages.empty() || all.find("\x01nRead") == std::string::npos) std::fprintf(stderr, "  page 1: %s\n", pages.empty() ? "" : pages[0].c_str());
    expect(std::find(pages.begin(), pages.end(), "The first picture") != pages.end() &&
               std::find(pages.begin(), pages.end(), "The inline coin") != pages.end(),
           "a picture's page has its caption");
    if (!fits || std::find(pages.begin(), pages.end(), "The inline coin") == pages.end()) {
        for (const std::string& page : pages) std::fprintf(stderr, "  ---- %s\n", page.substr(0, 80).c_str());
    }
    galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
    expect(leave(kBack), "the card mod's page closes");
}

// A modpack member's page, CONTENTS: every member in the pack's order with its switch; the optional one is turned on
// from it; OPEN shows that member's page, and its DONE comes back to the page it was opened from, on that member's row.
void pack_contents() {
    expect(open_page("Pack Alpha"), "the pack's first member's page opens");
    NativeSettingsView v = view();
    const int contents = heading_of(v, "CONTENTS");
    expect(contents >= 0, "its page has CONTENTS");
    const int alpha = row_of(v, "Pack Alpha", contents);
    const int beta = row_of(v, "Pack Beta", contents);
    expect(contents >= 0 && alpha > contents && beta > alpha, "both members, in the pack's order");
    expect(alpha >= 0 && v.rows[static_cast<std::size_t>(alpha)].value == "ON", "this member: its switch, no OPEN");
    expect(beta >= 0 && v.rows[static_cast<std::size_t>(beta)].value == "OFF|OPEN", "the optional member: OFF, and OPEN");
    if (beta < 0 || v.rows[static_cast<std::size_t>(beta)].value != "OFF|OPEN") dump(v);
    if (alpha >= 0) {
        // Its role from pack.json, as written (whether the pack needs it, with the role set apart, is the game's words,
        // Mods.PackRequiredRole: none in a test) (MODQA-038).
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, alpha);
        const std::string line = view().help;
        expect(line == "Base", "the required member's line gives its role");
        if (line != "Base") std::fprintf(stderr, "  help: %s\n", line.c_str());
    }
    if (beta >= 0) {
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, beta);
        // Its role, "Optional", only says again that it is optional: left out.
        const std::string line = view().help;
        expect(line.empty(), "a role that repeats Optional is left out");
        if (!line.empty()) std::fprintf(stderr, "  help: %s\n", line.c_str());
        galaxy::render::native_settings_input(NativeSettingsInput::Press, 0);
        v = view();
        const int now = row_of(v, "Pack Beta");
        expect(now >= 0 && v.rows[static_cast<std::size_t>(now)].value == "ON|OPEN", "its switch turns it on");
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, now);
        galaxy::render::native_settings_input(NativeSettingsInput::Press, 1);
        v = view();
        const int own = row_of(v, "Pack Beta");
        expect(own >= 0 && v.rows[static_cast<std::size_t>(own)].value == "ON", "OPEN shows the other member's page");
        if (own < 0 || v.rows[static_cast<std::size_t>(own)].value != "ON") dump(v);
        expect(leave(kBack), "its Back");
        v = view();
        const int back = row_of(v, "Pack Beta");
        expect(back >= 0 && v.rows[static_cast<std::size_t>(back)].value == "ON|OPEN" &&
                   v.selected == static_cast<unsigned>(back),
               "comes back to the first member's page, on that member's row");
        if (back < 0 || v.selected != static_cast<unsigned>(back)) dump(v);
    }
    // The pack off from its required member, then on again from the optional one (MODQA-046): the members come back
    // together in the pack's order where they were, which is no change.
    v = view();
    const unsigned changes = v.status == galaxy::render::NativeSettingsStatus::Pending ? static_cast<unsigned>(v.status_number) : 0u;
    const int required = row_of(v, "Pack Alpha", heading_of(v, "CONTENTS"));
    if (required >= 0) {
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, required);
        galaxy::render::native_settings_input(NativeSettingsInput::Press, 0);
        v = view();
        const int optional = row_of(v, "Pack Beta", heading_of(v, "CONTENTS"));
        expect(optional >= 0 && v.rows[static_cast<std::size_t>(optional)].value == "OFF|OPEN", "the required member off turns the pack off");
        if (optional >= 0) {
            galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, optional);
            galaxy::render::native_settings_input(NativeSettingsInput::Press, 0);
        }
        v = view();
        const unsigned after = v.status == galaxy::render::NativeSettingsStatus::Pending ? static_cast<unsigned>(v.status_number) : 0u;
        expect(after == changes, "off and on again counts no change");
        if (after != changes) std::fprintf(stderr, "  changes before %u, after %u\n", changes, after);
    }
    expect(leave(kBack), "the first member's page closes");
    v = view();
    expect(row_of(v, "Pack Alpha") >= 0 && heading_of(v, "CONTENTS") < 0, "to the lists");
    const int alpha_listed = row_of(v, "Pack Alpha");
    const int beta_listed = row_of(v, "Pack Beta");
    expect(alpha_listed >= 0 && beta_listed == alpha_listed + 1 && v.rows[static_cast<std::size_t>(beta_listed)].mod_list == 2u,
           "the pack on again in its order, together");
    if (alpha_listed < 0 || beta_listed != alpha_listed + 1) dump(v);
}
}  // namespace

// The input matrix on a screen of its own: every key the keyboard and a controller send to the menu, one at a time from
// a row of the screen without buttons, and the pointer's page buttons and Apply. A change waits on the page behind it the
// whole time. No key reaches that page: the menu stays open on MODS, the change still waits, and the screen stays up,
// unless the key is its way out (`exits`): then the lists show again, unlocked, with the change still waiting.
struct KeyIn {
    const char* name;
    std::uintptr_t key;
    bool pad;  // from a controller (native_settings_pad: View+Menu F1, LB/RB pages, Y Enter, X Backspace, B Escape, A)
};
const KeyIn kKeys[] = {
    {"F1", 0x70u, false},        {"Tab", 0x09u, false},         {"Page Up", 0x21u, false},    {"Page Down", 0x22u, false},
    {"Enter", 0x0Du, false},     {"Backspace", 0x08u, false},   {"Escape", 0x1Bu, false},     {"Space", 0x20u, false},
    {"Up", 0x26u, false},        {"Down", 0x28u, false},        {"Left", 0x25u, false},       {"Right", 0x27u, false},
    {"View+Menu", 0x70u, true},  {"LB", 0x21u, true},           {"RB", 0x22u, true},          {"Y", 0x0Du, true},
    {"X", 0x08u, true},          {"B", 0x1Bu, true},            {"A", galaxy::input::settings_pad::kKeyAccept, true},
    {"Menu", galaxy::input::settings_pad::kKeyMenu, true},
    {"pointer: page", 0u, false}, {"pointer: Apply", 1u, false}, {"pointer: Undo", 2u, false},
};

void fire(const KeyIn& in) {
    if (std::strncmp(in.name, "pointer: ", 9u) == 0) {
        const NativeSettingsView v = view();
        if (in.key == 0u) galaxy::render::native_settings_input(NativeSettingsInput::SelectPage, v.page == 0u ? 1 : 0);
        if (in.key == 1u) galaxy::render::native_settings_input(NativeSettingsInput::Apply, 0);
        if (in.key == 2u) galaxy::render::native_settings_input(NativeSettingsInput::Revert, 0);
        return;
    }
    if (in.pad) {
        (void)galaxy::render::native_settings_pad_key(in.key);
    } else {
        (void)galaxy::render::native_settings_handle_window_key(in.key, false);
    }
}

int changes_of(const NativeSettingsView& v) {
    return v.pending ? (v.status == galaxy::render::NativeSettingsStatus::Pending ? v.status_number : -1) : 0;
}

// `enter` shows the screen from the lists; `crumbs` and `footer` are what its view says; `exits` names the keys that leave.
void lock_matrix(const char* screen, const std::function<bool()>& enter, const std::vector<std::string>& crumbs,
                 galaxy::render::NativeSettingsFooter footer, const std::string& footer_word,
                 const std::vector<std::string>& exits) {
    // A message of an earlier step stands in the line of the changes for 2.5 seconds: its end during the keys would look like
    // a change of theirs.
    (void)galaxy::test_wait([] { return changes_of(view()) >= 0; });
    NativeSettingsView lists = view();
    const unsigned page = lists.page;
    const int changes = changes_of(lists);
    expect(!lists.locked && lists.crumbs.empty() && lists.footer == galaxy::render::NativeSettingsFooter::Page && lists.pending,
           "the lists: unlocked, the pages shown, a change waiting");
    for (const KeyIn& in : kKeys) {
        if (!view().locked && !enter()) {
            std::fprintf(stderr, "FAIL: %s: the screen does not show (before %s)\n", screen, in.name);
            ++s_failures;
            return;
        }
        NativeSettingsView v = view();
        // On a row that only says something (a mod's VERSION; a press or a switch is the rows' own, tried above).
        for (std::size_t r = 0; r < v.rows.size(); ++r) {
            if (!v.rows[r].buttons && !v.rows[r].heading && (v.rows[r].value.empty() || v.rows[r].label == "VERSION")) {
                galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, static_cast<int>(r));
                break;
            }
        }
        v = view();
        const bool looks = v.locked && v.crumbs == crumbs && v.footer == footer && v.footer_word == footer_word &&
                           v.crumb_last_name == (crumbs.size() == 2u && crumbs[1] != "LOG");
        if (!looks) {
            std::fprintf(stderr, "FAIL: %s: the view (locked %d, footer %u '%s', crumbs", screen, v.locked ? 1 : 0,
                         static_cast<unsigned>(v.footer), v.footer_word.c_str());
            for (const std::string& c : v.crumbs) std::fprintf(stderr, " '%s'", c.c_str());
            std::fprintf(stderr, ")\n");
            ++s_failures;
        }
        const NativeSettingsView shown = v;
        fire(in);
        v = view();
        if (v.status == galaxy::render::NativeSettingsStatus::ModAbout) galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
        v = view();
        const bool exit = std::find(exits.begin(), exits.end(), std::string(in.name)) != exits.end();
        const bool kept = v.open && v.page == page && changes_of(v) == changes;
        const bool where = exit ? (!v.locked && v.crumbs.empty()) : (v.locked && v.crumbs == crumbs);
        if (!kept || !where) {
            std::fprintf(stderr, "FAIL: %s: %s %s (open %d, page %u of %u, changes %d of %d, locked %d)\n", screen, in.name,
                         exit ? "does not go back" : "leaks", v.open ? 1 : 0, v.page, page, changes_of(v), changes,
                         v.locked ? 1 : 0);
            ++s_failures;
            std::fprintf(stderr, "  on row %u of:\n", shown.selected);
            dump(shown);
            if (!v.open) galaxy::render::native_settings_input(NativeSettingsInput::Open, 0);
            if (v.page != page) galaxy::render::native_settings_input(NativeSettingsInput::SelectPage, static_cast<int>(page));
        }
    }
    if (view().locked) galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
}

// A question over the page (`status`): every key but its answers leaves it up and the change waiting; `escape` then
// answers it with its safe no. F1, Tab, the pages' keys and the pad's are no answer (MODQA-063).
void question_keys(const char* question, galaxy::render::NativeSettingsStatus status) {
    const int changes = changes_of(view());
    for (const KeyIn& in : kKeys) {
        const std::string name = in.name;
        if (name == "Escape" || name == "B" || name == "Enter" || name == "Y" || name == "Backspace" || name == "X" ||
            name == "Space" || name == "A" || name.rfind("pointer: ", 0) == 0) {
            continue;  // its answers (and the pointer's buttons, which press them)
        }
        fire(in);
        const NativeSettingsView v = view();
        if (v.status != status || !v.open || !v.locked || changes_of(v) != changes) {
            std::fprintf(stderr, "FAIL: %s: %s answers it (status %u, open %d, locked %d, changes %d of %d)\n", question,
                         in.name, static_cast<unsigned>(v.status), v.open ? 1 : 0, v.locked ? 1 : 0, changes_of(v), changes);
            ++s_failures;
            return;
        }
    }
    (void)galaxy::render::native_settings_handle_window_key(0x1Bu, false);  // Escape: the safe no
    expect(view().status != status, "Escape answers it");
}

// A change waits (Helper Mod on), then a mod's page, the log and an import's result each take every key; the leave
// question and a mod's REMOVE question take none but their answers.
void lock_matrices(const std::filesystem::path& dropped) {
    NativeSettingsView v = view();
    const int helper = row_of(v, "Helper Mod");
    expect(helper >= 0, "the matrix: Helper Mod is listed");
    if (helper < 0) return;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, helper);
    galaxy::render::native_settings_input(NativeSettingsInput::MoveMod, 2 << 16);
    // Escape on the lists with a change waiting: apply it before leaving?
    (void)galaxy::render::native_settings_handle_window_key(0x1Bu, false);
    expect(view().status == galaxy::render::NativeSettingsStatus::Leave, "Escape with a change waiting asks first");
    if (view().status == galaxy::render::NativeSettingsStatus::Leave) {
        question_keys("the leave question", galaxy::render::NativeSettingsStatus::Leave);
    }
    // A mod's REMOVE question.
    if (open_page("Winner Mod") && press("REMOVE")) {
        expect(view().status == galaxy::render::NativeSettingsStatus::ModRemoveAsk, "REMOVE asks");
        if (view().status == galaxy::render::NativeSettingsStatus::ModRemoveAsk) {
            question_keys("the remove question", galaxy::render::NativeSettingsStatus::ModRemoveAsk);
        }
        galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);  // back to the lists
    } else {
        expect(false, "a mod's page offers REMOVE");
    }
    const std::vector<std::string> back = {"F1", "Backspace", "Escape", "View+Menu", "Menu", "X", "B", "pointer: Undo"};
    lock_matrix("a mod's page", [] { return open_page("Winner Mod"); }, {"MODS", "Winner Mod"}, kBack, "", back);
    lock_matrix("the log",
                [] {
                    galaxy::modlog::begin(&fake_symbol, 1u);  // the log's button shows while it has an entry
                    int row = -1;
                    int place = -1;
                    if (!button_of(view(), "LOG (1)", row, place)) {
                        dump(view());  // what it says instead
                        return false;
                    }
                    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
                    galaxy::render::native_settings_input(NativeSettingsInput::Press, place);
                    return true;
                },
                {"MODS", "LOG"}, kBack, "", back);
    galaxy::modlog::begin(nullptr, 0u);
    std::vector<std::string> done = back;
    for (const char* also : {"Enter", "Space", "Y", "A", "pointer: Apply"}) done.emplace_back(also);
    const auto show_result = [&dropped] {
                    // The result page opens before its import's thread has ended (the lists are read again, then the
                    // import is no longer running): each drop waits for the last import to end, and the page for its
                    // own, so no import still running takes a key or a drop.
                    const std::vector<std::string> result{"MODS", "IMPORT", "RESULT"};
                    if (!galaxy::render::finish_background_writes(60000u)) return false;
                    galaxy::render::native_settings_files_dropped({dropped});
                    return galaxy::test_wait([&] { return view().crumbs == result; }, std::chrono::milliseconds(25)) &&
                           galaxy::render::finish_background_writes(60000u) && view().crumbs == result;
                };
    lock_matrix("an import's result", show_result, {"MODS", "IMPORT", "RESULT"}, kDone, "DONE", done);
    // A finding's row with its button focused (MODQA-066): Enter and Y are still Done, as the footer shows; Space and A
    // press the button and the result stays.
    for (const KeyIn& in : kKeys) {
        const std::string name = in.name;
        if (name != "Enter" && name != "Y" && name != "Space" && name != "A") continue;
        if (!show_result()) {
            expect(false, "a finding's row: the result shows");
            break;
        }
        NativeSettingsView rv = view();
        int row = -1;
        for (std::size_t r = 0; r < rv.rows.size(); ++r) {
            if (rv.rows[r].buttons) row = static_cast<int>(r);
        }
        expect(row >= 0, "a finding's row: the result has a row with a button");
        if (row < 0) break;
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
        fire(in);
        rv = view();
        const bool done_key = name == "Enter" || name == "Y";
        expect(done_key ? !rv.locked && rv.crumbs.empty() : rv.locked,
               (std::string("a finding's row: ") + name + (done_key ? " is Done" : " presses its button, the result stays")).c_str());
        for (int tries = 0; tries < 4 && view().locked; ++tries) galaxy::render::native_settings_input(NativeSettingsInput::Close, 0);
        expect(!view().locked, "a finding's row: Close leads back to the lists");
    }
    galaxy::render::native_settings_input(NativeSettingsInput::Revert, 0);
    expect(!view().pending, "the matrix's change is undone");
}

// A mod with code found at a rescan: its code question shows over the lists (MODQA-070). Enter and Y, which no keycap
// on it shows, answer nothing: the question stays and the code is not allowed; Escape is Not now.
void code_question(const std::filesystem::path& root) {
    std::string platforms;
    for (const char* platform : {"windows-x64", "windows-arm64", "linux-x64", "linux-arm64", "macos-arm64", "macos-x64",
                                 "android-arm64", "android-x64"}) {
        platforms += std::string(platforms.empty() ? "" : ",") + '"' + platform + '"';
        for (const char* file : {"mod.dll", "mod.so", "mod.dylib"}) write(root / "mods" / "code-q" / "code" / platform / file, platform);
    }
    write(root / "mods" / "code-q" / "luma.json",
          R"({"format":"1.0","id":"code-q","name":"Code Question Mod","version":"1.0.0","game":{"id":"RMG"},"code":{"platforms":[)" +
              platforms + R"(]},"layers":[{"name":"base"}]})");
    std::filesystem::create_directories(root / "mods" / "code-q" / "layers" / "base");
    expect(press("RESCAN"), "the code question: RESCAN is offered");
    const std::vector<std::string> asked = {"MODS", "PERMISSIONS"};
    // The folder is read behind the page, which shows the list as it was until then.
    (void)galaxy::test_wait([&] { return view().crumbs == asked; });
    NativeSettingsView v = view();
    expect(v.locked && v.crumbs == asked, "the code question: a mod with code found at a rescan is asked about");
    if (!(v.locked && v.crumbs == asked)) {
        dump(v);
        return;
    }
    for (const KeyIn& in : kKeys) {
        const std::string name = in.name;
        if (name != "Enter" && name != "Y") continue;
        // Each of the question's buttons focused in turn (Right moves along a row of them): no key without a keycap
        // presses it.
        v = view();
        for (std::size_t r = 0; r < v.rows.size(); ++r) {
            if (!v.rows[r].buttons) continue;
            const std::size_t count = static_cast<std::size_t>(std::count(v.rows[r].value.begin(), v.rows[r].value.end(), '|')) + 1u;
            galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, static_cast<int>(r));
            for (std::size_t b = 0; b < count; ++b) {
                if (b > 0u) (void)galaxy::render::native_settings_handle_window_key(0x27u, false);
                fire(in);
                const NativeSettingsView after = view();
                expect(after.locked && after.crumbs == asked,
                       (std::string("the code question: ") + name + " answers nothing (button " + std::to_string(b) + ")").c_str());
                if (!(after.locked && after.crumbs == asked)) return;
            }
        }
    }
    // Escape: Not now. The mod goes off, and the restart question that follows a change of mods asks; Escape leaves
    // it for later.
    (void)galaxy::render::native_settings_handle_window_key(0x1Bu, false);
    v = view();
    expect(v.crumbs.empty(), "the code question: Escape is Not now");
    for (int tries = 0; tries < 3 && view().locked; ++tries) (void)galaxy::render::native_settings_handle_window_key(0x1Bu, false);
    expect(!view().locked, "the code question: the restart question after it goes with Escape");
}

// A mod that opens the microphone or the camera has its line over the lists while the device is open, by the mod's own
// title, and the player's selection stays on its mod as lines come and go. The devices are this test's.
namespace devices {
namespace capture = galaxy::luma_capture;

const LumaServiceKernel& kernel() {
    static const LumaServiceKernel k = [] {
        LumaServiceKernel out{};
        out.size = sizeof(out);
        out.mod_id = [](const LumaMod* mod) { return reinterpret_cast<const char*>(mod); };
        out.mod_order = [](const LumaMod*) -> std::int32_t { return 0; };
        out.granted = [](const LumaMod*, const char*) -> std::int32_t { return 1; };
        out.mod_live = [](const LumaMod*) -> std::int32_t { return 1; };
        out.game_thread = []() -> std::int32_t { return 1; };
        out.report = [](const LumaMod*, const char*, std::uint32_t, const char* const*, std::uint32_t) {};
        out.post = [](LumaEventNode* node) -> std::int32_t {
            node->drop(node);  // the mod's events are the capture service's own tests
            return LUMA_OK;
        };
        out.call = [](const LumaMod*, const char*, LumaEventFn, void*, const LumaEvent*) -> std::int32_t { return LUMA_OK; };
        out.unknown_mod = [](const char*) {};
        out.copy_in = [](const LumaMod*, void* dest, const void* source, std::uint64_t size) -> std::int32_t {
            std::memcpy(dest, source, static_cast<std::size_t>(size));
            return LUMA_OK;
        };
        out.copy_out = out.copy_in;
        out.mod_code = [](const LumaMod*, const void*) -> std::int32_t { return 1; };
        return out;
    }();
    return k;
}

int lines_with(const NativeSettingsView& v, const std::string& part) {
    return static_cast<int>(std::count_if(v.rows.begin(), v.rows.end(), [&](const auto& r) { return r.heading && r.label.find(part) != std::string::npos; }));
}

// The log's words of a row: here the row's own name and the mod it was given.
std::uint32_t row_and_mod(const LumaModLogEntry* values, const char* row, char* out, std::uint32_t size) {
    std::string words = row;
    if (values->mod != nullptr && values->mod[0] != '\0') words += std::string(" mod=") + values->mod;  // {mod}, as the game's
    for (std::uint32_t i = 0; i < values->count; ++i) words += std::string(" ") + values->names[i] + "=" + values->values[i];
    const auto bytes = std::min<std::uint32_t>(static_cast<std::uint32_t>(words.size()), size);
    std::memcpy(out, words.data(), bytes);
    return bytes;
}

void shown_on_the_page() {
    galaxy::modlog::begin([](const char* name) -> void* {
        return std::strcmp(name, "luma_modlog_row_words") == 0 ? reinterpret_cast<void*>(&row_and_mod) : nullptr;
    }, 1u);
    const LumaAudioMicrophoneService* microphone = nullptr;
    const LumaCaptureCameraService* camera = nullptr;
    for (const LumaServiceProvider* provider : capture::providers(nullptr)) {
        provider->registered(provider->user, &kernel());
        const std::string name = provider->name;
        if (name == LUMA_AUDIO_MICROPHONE_NAME) microphone = reinterpret_cast<const LumaAudioMicrophoneService*>(provider->table);
        if (name == LUMA_CAPTURE_CAMERA_NAME) camera = reinterpret_cast<const LumaCaptureCameraService*>(provider->table);
    }
    expect(microphone != nullptr && camera != nullptr, "the capture services are there");
    if (microphone == nullptr || camera == nullptr) return;
    capture::set_test_device([](const capture::TestDevice& device) -> std::int32_t {
        device.opened();
        while (!device.leave()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return LUMA_OK;
    });
    // The sign takes the names of the mods this run started with: here the one that listens.
    const galaxy::assets::AssetStore no_game;
    std::vector<galaxy::mods::ModInfo> started = galaxy::mods::scan_mods();
    std::erase_if(started, [](const galaxy::mods::ModInfo& mod) { return mod.id != "Loser"; });
    (void)galaxy::mods::plan_mod_changes(no_game, "RMGE01", "UsEnglish", started);
    const auto who = [](const char* id) { return reinterpret_cast<const LumaMod*>(id); };
    const auto quiet = [](void*, const LumaEvent*) {};
    const auto in_use = [](std::size_t n) {
        return galaxy::test_wait([&] { return capture::devices_in_use().size() == n; });
    };
    NativeSettingsView v = view();
    const int lines = static_cast<int>(v.rows.size());
    const int row = row_of(v, "Winner");
    expect(row >= 0 && lines_with(v, "Mods.Uses") == 0, "nobody listens or watches: no line says so");
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);

    LumaAudioMicrophoneDesc hear{};
    hear.size = sizeof(hear);
    hear.channels = 1u;
    LumaHandle heard = 0;
    expect(microphone->open(who("Loser"), &hear, quiet, nullptr, &heard) == LUMA_OK && in_use(1u), "a mod opens the microphone");
    LumaCaptureCameraDesc see{};
    see.size = sizeof(see);
    LumaHandle seen = 0;
    expect(camera->open(who("test-pack"), &see, quiet, nullptr, &seen) == LUMA_OK && in_use(2u), "another the camera");
    v = view();
    const bool both = static_cast<int>(v.rows.size()) == lines + 2 && v.rows[0].heading && v.rows[0].label == "Mods.UsesMicrophone mod=Loser Mod" &&
                      v.rows[1].heading && v.rows[1].label == "Mods.UsesCamera mod=test-pack";
    expect(both, "each has its line over the lists, with the mod's own name");
    if (!both) dump(v);
    expect(v.selected == static_cast<unsigned>(row + 2) && v.rows[v.selected].label.rfind("Winner", 0) == 0, "the mod that was selected still is");
    // The sign over the picture (M-16): a line for each device, the mod's own name in it, none past the last.
    expect(galaxy::ui::device_sign(0u) == "Mods.UsesMicrophone mod=Loser Mod" && galaxy::ui::device_sign(1u) == "Mods.UsesCamera mod=test-pack" &&
               galaxy::ui::device_sign(2u).empty(),
           "the sign names both");

    expect(microphone->close(who("Loser"), heard) == LUMA_OK && in_use(1u), "the microphone closes");
    v = view();
    expect(static_cast<int>(v.rows.size()) == lines + 1 && v.rows[0].label == "Mods.UsesCamera mod=test-pack", "its line goes and the other's stays");
    expect(galaxy::ui::device_sign(0u) == "Mods.UsesCamera mod=test-pack" && galaxy::ui::device_sign(1u).empty(), "the sign too");
    expect(v.rows[v.selected].label.rfind("Winner", 0) == 0, "with the selection where it was");
    expect(camera->close(who("test-pack"), seen) == LUMA_OK && in_use(0u), "the camera closes");
    v = view();
    expect(static_cast<int>(v.rows.size()) == lines && v.rows[v.selected].label.rfind("Winner", 0) == 0, "and no line is left");
    expect(galaxy::ui::device_sign(0u).empty(), "and no sign");
    capture::set_test_device(nullptr);
    galaxy::modlog::begin([](const char*) -> void* { return nullptr; }, 0u);
}
}  // namespace devices

// A set option waits while mods.ini cannot be written (a folder in its place) and is in the file once it can.
void a_held_mods_ini_keeps_what_a_mod_set(const std::filesystem::path& ini) {
    std::error_code ec;
    std::filesystem::remove_all(ini, ec);
    std::filesystem::create_directories(ini / "held", ec);
    galaxy::luma_mods::queue_option_write({"Card", "show", "0"});
    galaxy::render::save_mod_option_writes();
    std::filesystem::remove_all(ini, ec);
    galaxy::render::save_mod_option_writes();
    std::ifstream in(ini, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t card = text.find("[Card]");
    expect(card != std::string::npos && text.find("option.show=0", card) != std::string::npos,
           "what a mod set while mods.ini was held is written once it is free");
}

// mods.install 1.1's screen: what it shows of a proposed list, its answers, and the list it writes (no window here, so
// the restart is refused after the write).
void proposed_list() {
    std::vector<std::int32_t> answers;
    const auto ask = [&answers](const std::string& list) {
        return galaxy::mods::ask_stack(list, "Loser", [&answers](std::int32_t status) { answers.push_back(status); });
    };
    std::vector<galaxy::mods::ModInfo> now = galaxy::mods::scan_mods();
    std::string same;
    for (const galaxy::mods::ModInfo& mod : now) {
        if (!mod.mandatory && !mod.shadowed) same += (mod.enabled ? "+" : "-") + mod.id + "\n";
    }
    expect(ask("Winner\n") == LUMA_E_ARGUMENT, "the list: another form is refused");
    expect(ask(same) == LUMA_E_EXISTS, "the list: as it is, no screen");
    expect(!view().locked, "the list: nothing opened");
    const std::string proposal = "+Helper\n+Winner\n+nothing-here\n";
    expect(ask(proposal) == LUMA_PENDING, "the list: the screen opens");
    expect(ask(proposal) == LUMA_E_BUSY, "the list: one question at a time");
    NativeSettingsView v = view();
    expect(v.locked, "the list: the screen is up");
    const auto has = [&v](const char* label, const char* value) {
        const int row = row_of(v, label);
        return row >= 0 && v.rows[static_cast<std::size_t>(row)].value == value;
    };
    const bool shown = has("Helper", "TURN ON") && has("Loser", "TURN OFF") && has("nothing-here", "NOT INSTALLED") &&
                       has("BRING MY LIST BACK AFTER", "ON");
    expect(shown, "the list: each change and the mod the player lacks are shown, and the restore is on");
    if (!shown) dump(v);
    expect(press("NOT NOW"), "the list: NOT NOW is offered");
    galaxy::mods::run_screen_answers();
    expect(!view().locked && answers == std::vector<std::int32_t>{LUMA_E_DENIED}, "the list: NOT NOW answers no, once");
    expect(galaxy::mods::scan_mods().size() == now.size() && ask(same) == LUMA_E_EXISTS, "the list: no changes nothing");

    answers.clear();
    expect(ask(proposal) == LUMA_PENDING, "the list: asked again");
    v = view();
    const int restore = row_of(v, "BRING MY LIST BACK AFTER");
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, restore);
    (void)galaxy::render::native_settings_handle_window_key(0x27u, false);
    v = view();
    expect(has("BRING MY LIST BACK AFTER", "OFF"), "the list: the restore switches off");
    expect(press("APPLY AND RESTART"), "the list: APPLY AND RESTART is offered");
    galaxy::mods::run_screen_answers();
    expect(answers == std::vector<std::int32_t>{LUMA_OK}, "the list: applied answers yes, once");
    std::string after;
    for (const galaxy::mods::ModInfo& mod : galaxy::mods::scan_mods()) {
        if (mod.enabled && !mod.mandatory && !mod.shadowed && !galaxy::mods::built_in(mod)) after += mod.id + " ";
    }
    expect(after == "Helper Winner ", "the list: the two named are on, in its order, and no other");
    if (after != "Helper Winner ") std::fprintf(stderr, "  on: %s\n", after.c_str());
    expect(!galaxy::mods::restore_own_stack() && !galaxy::mods::restore_own_stack(), "the list: no restore was asked");
}
int main(int argc, char** argv) {
    // The menu asks which renderers start by starting this program again: no answer here, and no second test.
    if (argc > 1 && std::strcmp(argv[1], galaxy::render::kRendererCheckSwitch) == 0) return 1;
    const std::filesystem::path root = galaxy::test_temp_path("nebula_settings_mods_toolkit");
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    // Its own data folder: the player's holds the data of their own mods, and LOG counts those that are not installed here.
    galaxy::g_launch_args.data = root / "data";
    std::filesystem::create_directories(galaxy::g_launch_args.data, ec);
    write(root / "mods" / "Alpha" / "StageData" / "AlphaGalaxy" / "AlphaGalaxyScenario.arc", "a");
    write(root / "mods" / "kit" / "StageData" / "KitGalaxy" / "KitGalaxyScenario.arc", "player");
    write(root / "session" / "kit" / "StageData" / "KitGalaxy" / "KitGalaxyScenario.arc", "session");
    const auto mod = [&root](const char* folder, const char* id, const char* name, const char* more) {
        write(root / "mods" / folder / "luma.json", std::string(R"({"format":"1.0","id":")") + id + R"(","name":")" + name +
                                                        R"(","version":"1.0.0","game":{"id":"RMG"},)" + more + R"("layers":[{"name":"layer"}]})");
        std::filesystem::create_directories(root / "mods" / folder / "layers" / "layer");
    };
    mod("Needer", "needer", "Needer Mod", R"("needs":[{"id":"helper"},{"id":"absent"}],)");
    mod("Helper", "helper", "Helper Mod", "");
    write(root / "mods" / "Not A Mod" / "notes.txt", "no mod here");  // THIS DOESN'T LOOK LIKE A MOD
    mod("Winner", "winner", "Winner Mod", "");
    mod("Loser", "loser", "Loser Mod", "");
    // A library that comes with the game (as LumaKit): on whatever a list says, so no choice in a profile (MODQA-006).
    mod("shipkit", "shipkit", "Ship Kit", R"("library":true,)");  // the scan names it by its folder
    galaxy::mods::set_shipped_mods({"shipkit"});
    write(root / "mods" / "Card" / "luma.json",
          R"({"format":"1.1","id":"card","name":"Card Mod","version":"1.0.0","summary":"S","authors":["A"],"game":{"id":"RMG"},)"
          R"("credits":[{"name":"Ana","role":"Art"},{"name":"Bo","role":"Code"}],"categories":["Gameplay","Quality of Life"],)"
          R"("tags":["speedrun","hard"],"links":{"source":"https://s.example","issues":"https://i.example"},"nebula":">=2.0.0 <3.0.0",)"
          R"("options":[{"key":"show","kind":"toggle","name":"Show the panel","default":true}],)"
          R"("description":"media/about.md","pictures":[{"path":"media/one.png","caption":"The first picture"}],)"
          R"("banner":"media/banner.png","layers":[{"name":"layer"}]})");
    {
        // Its banner, a PNG of 8 by 2 (red), read as the header over its first ABOUT page.
        static const unsigned char kBanner[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x65, 0x94, 0x9d, 0xed, 0x00, 0x00, 0x00, 0x15, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x3c, 0xa1, 0xa1, 0xf1, 0x9f, 0x01, 0x0f, 0x60, 0xc2, 0x27, 0x09, 0x92, 0x03, 0x00, 0x85, 0x28, 0x02, 0x1b, 0xa3, 0xbd, 0x69, 0xfa, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
        write(root / "mods" / "Card" / "media" / "banner.png", std::string(reinterpret_cast<const char*>(kBanner), sizeof(kBanner)));
    }
    {
        // A description of many short lines and one long paragraph (MODQA-032), and a picture of its own.
        std::string about = "# Card\n\n> [!NOTE]\n> Read **this** [badge:red]NEW[/badge].\n\n";
        for (int i = 1; i <= 30; ++i) about += "- Item " + std::to_string(i) + " of the list.\n";
        about += "\n## Words\n\n";
        for (int i = 0; i < 200; ++i) about += "word" + std::to_string(i) + " ";  // 1290 characters: under kMaxLine
        about += "end.\n\n![The inline coin](media/inline.png)\n";
        write(root / "mods" / "Card" / "media" / "about.md", about);
    }
    std::filesystem::create_directories(root / "mods" / "Card" / "layers" / "layer");
    for (const char* folder : {"Winner", "Loser"}) {
        write(root / "mods" / folder / "layers" / "layer" / "files" / "StageData" / "SameGalaxy" / "SameGalaxyScenario.arc", folder);
    }
    write(root / "mods.ini",
          "[Alpha]\nenabled=1\norder=1\n[kit]\nenabled=1\norder=2\n[Winner]\nenabled=1\norder=3\n[Loser]\nenabled=1\norder=4\n"
          "[Needer]\nenabled=1\norder=5\n[Helper]\nenabled=0\norder=6\n");
    // A .lumas installed as the import places one (its own check stands in for the validator's here).
    const galaxy::mods::ImportResult packed = galaxy::mods::import_pack(
        std::filesystem::path(MODS_FIXTURES_DIR) / "pack-fixture.lumas", root / "mods",
        [](const std::filesystem::path&, galaxy::mods::PackFacts& facts, galaxy::mods::ImportResult& result) {
            facts.id = "test-pack";
            facts.version = "1.0.0";
            facts.name = "Test Pack";
            facts.members = {{"pack-alpha", "1.0.0", "mods/pack-alpha.luma", true, true, "Base", ""},
                             {"pack-beta", "1.0.0", "mods/pack-beta.luma", false, false, "Optional", ""}};
            result.checked = true;
            return true;
        });
    expect(packed.ok, "the test pack installs");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    galaxy::mods::set_mandatory_mods({root / "session" / "kit"});
    packs_come_and_go(root);

    galaxy::render::native_settings_input(NativeSettingsInput::Open, 0);
    NativeSettingsView v = view();
    int mods_page = -1;
    for (std::size_t i = 0; i < v.pages.size(); ++i) {
        if (v.pages[i] == "MODS") mods_page = static_cast<int>(i);
    }
    expect(v.open && mods_page >= 0, "the menu opens with a MODS page");
    galaxy::render::native_settings_input(NativeSettingsInput::SelectPage, mods_page);
    profile_buttons();  // first: a profile is switched only with no change in the draft
    v = view();
    // Both are named kit (the list tells them apart by folder): each told by its line under the page.
    const int first = row_of(v, "kit");
    const int second = first < 0 ? -1 : row_of(v, "kit", first);
    expect(first >= 0 && second > first, "the toolkit and the player's kit are both listed");
    int toolkit = -1;
    int player = -1;
    for (const int row : {first, second}) {
        if (row < 0) continue;
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
        v = view();
        if (v.help.rfind("DEV TOOLKIT. ALWAYS ON IN DEV MODE", 0) == 0) {
            toolkit = row;
        } else if (v.help == "OFF WHILE DEV MODE RUNS") {
            player = row;
        } else {
            std::fprintf(stderr, "  row %d help: %s\n", row, v.help.c_str());
        }
    }
    expect(toolkit >= 0, "the toolkit's line says it is the Dev toolkit, always on");
    expect(player >= 0, "the player's kit says it is off while Dev Mode runs");
    // The toolkit's page: DETAILS with it selected.
    if (toolkit >= 0) {
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, toolkit);
        v = view();
        int row = -1;
        int place = -1;
        expect(button_of(v, "DETAILS", row, place), "the lists' buttons offer DETAILS");
        if (row >= 0) {
            galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, row);
            galaxy::render::native_settings_input(NativeSettingsInput::Press, place);
            v = view();
            int remove_row = -1;
            int remove_place = -1;
            const bool locked = button_of(v, "-REMOVE", remove_row, remove_place) && button_of(v, "-BLOCK", remove_row, remove_place);
            expect(locked, "the toolkit's page shows REMOVE and BLOCK unavailable");
            if (!locked) dump(v);
            int open_row = -1;
            int open_place = -1;
            expect(!button_of(v, "REMOVE", open_row, open_place) && !button_of(v, "BLOCK", open_row, open_place),
                   "and offers neither");
        }
    }
    expect(leave(kBack), "the toolkit's page closes");
    fault_marks(toolkit);
    export_choice();
    export_head_text();
    settings_draft();  // first: its Apply writes the whole list as drafted
    needs_and_overlaps();
    pack_contents();
    card();
    devices::shown_on_the_page();
    log_open();
    forget_asks_first();
    import_finding_open(root / "dropped" / "drop-mod");
    lock_matrices(root / "dropped" / "drop-mod");
    code_question(root);
    proposed_list();
    safe_start_leaves_packs_off(root);
    galaxy::render::native_settings_input(NativeSettingsInput::CloseUnseen, 0);
    a_held_mods_ini_keeps_what_a_mod_set(galaxy::mods::mods_settings_file());
    galaxy::ui::finish_settings_threads(5000);
    galaxy::mods::set_mandatory_mods({});
    galaxy::mods::set_shipped_mods({});
    std::filesystem::remove_all(root, ec);
    if (s_failures != 0) {
        std::fprintf(stderr, "settings mods tests FAILED (%d)\n", s_failures);
        return 1;
    }
    std::puts("settings mods tests passed");
    return 0;
}
