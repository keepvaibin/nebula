// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The mod log's host half (docs/modding/how-tos/reading-the-mod-log.md): the host tells the game module's log what it found about the mods (the
// validator's findings, the loader's and the order's refusals, the cook's failures) as entries, in the played language
// and English. The module keeps them, shows them and writes the harness's facts (luma_modlog.h).
#pragma once

#include "galaxy/mod_import.h"
#include <functional>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace galaxy::mods {
struct ModInfo;
}

namespace galaxy::assets {
class AssetStore;
}

namespace galaxy::modlog {

// Once a session, before the mods' code starts: finds the module's exports (`find_symbol`, as start_plugins takes it)
// and tells the log how many mods are on (0: none; then the log costs nothing) and, in a harness run, the harness's
// fact writer. Nothing happens when the module has no log.
void begin(void* (*find_symbol)(const char*), std::uint32_t mods_on);

// Before the start's plan: each mod's stored permission answers, from the ModInfo list its granted lists come from
// (consent 1.4: the two never differ within one start). add_not_started and declined_at_start read them.
void keep_permission_answers(const std::vector<galaxy::mods::ModInfo>& mods);

// Runs `then` once begin has run (at once when it has; else at begin's end, on its thread): for what needs the module's
// words, as an import's facts do when Open with or --import imports before the game module's log is found. Any thread.
void after_begin(std::function<void()> then);

// After start_plugins: each mod whose code did not start (galaxy::mods::plugins_not_started, Z-10) as a LOADER Error:
// a refusal in the validator's words, a host sentence as the Mods page translates it. An L506 (a required service's
// permission not granted) whose kept answer is Declined is the player's choice, a Note `Consent.OffDeclined`; one whose
// answer is Granted or not asked is the store and the facts disagreeing, an Error `Consent.RefusedAnyway` (consent 2.3).
void add_not_started();

// A placed package for the start's check: its folder name, its folder, whether the player has it on.
struct StartPackage {
    std::string id;
    std::filesystem::path folder;
    bool on = true;
};

// Each start, before the mods' plan (validator 2 "each start", mod-log 7): every placed package through the validator
// (luma_validate, the importer's library), its findings worded in the played language (`language`, a language folder)
// and in English and kept for add_start_findings and package_refused. The other packages are its `installed`, in list
// order; `program` is the player's disc ("RMGE01"). Kept per package in <mods>/.cooked/validate/: a package is
// validated again only when its bytes (names, sizes and times first, then the content's hash), the game (release,
// program, platform, language) or the other packages changed; otherwise its findings are read back. Nothing at all
// with no package.
void check_packages(const std::vector<StartPackage>& packages, std::string_view program, std::string_view language);

// One placement of a class only code makes (references 3, a kept report's after_start row), with its mod.
struct AfterStartRow {
    std::string mod;
    std::string class_name;
    std::string file;
    std::uint32_t line = 0;
};

// The last check_packages's after-start rows: those of each package on that the check did not refuse, in list order
// (a refused or switched-off package's placements are not in the game). Empty with no package or no validator.
std::vector<AfterStartRow> after_start_rows();

// The game's own files for every check after this (the start's and the import's): the rules on game paths, rows and
// folders, as LumaLink's --game checks them. Set where the store is opened, before the first check; the store stays
// open and unchanged while checks run (null: those rules go unchecked).
void set_check_store(const galaxy::assets::AssetStore* store);

// One finding of an import's check, worded in the played language.
struct ImportFinding {
    std::uint32_t code = 0;  // 509 is L509; 0: `text` is a host sentence, in the played language (its S. row)
    bool error = false;      // an Error refuses the import; else a Note
    std::string file;        // the entry inside the mod ("" for the whole mod)
    std::string text;
    std::uint32_t line = 0;  // the place in `file` (0: none)
    std::uint32_t column = 0;
};

// An import's check (validator 2 "at import"): `ran` false when the check did not finish; it then refuses the mod
// (fails closed, M-144: no library, a fault of the check's own, the game's self-description unreadable), with why;
// `refused` when it found an Error or did not finish.
struct ImportCheck {
    bool ran = false;
    bool refused = false;
    std::vector<ImportFinding> findings;
};

// The validator on a package staged for import (`folder`, laid out as a placed mod), once: every rule (no kept report
// of its own), last in the list after `others`, the packages placed now in list order, each by its kept report from
// the last start's check (else one made now, alone), off when it would not start (L800 to L802). The disc and language
// are the last start's check's (before any: the mods folder's game id and the played language, as that check would
// take them). Any thread; it reads the validator's library, the kept reports and the packages it has to check alone.
// The work is mod_check.h's, which the Android launcher's import calls too.
ImportCheck check_import(const std::filesystem::path& folder, const std::vector<StartPackage>& others);
// The check at import of a .lumas modpack (mod_check.h pack_import) against the same game as check_import's, among
// the packages placed when it runs.
[[nodiscard]] galaxy::mods::PackCheck check_pack_import();

// EXPORT AS MODPACK (CONTRACT-M1-M2 6): a .lumas at `out` of the mods on in `mods` (the list as saved, in its order),
// each a member made from its installed folder: on by default and not required, a pack's member with its role. Only a
// .luma can be a member; the rest on (Riivolution, loose files, texture packs) is left out and counted. `name` is the
// pack's name and `id` its id (luma.md 3: lowercase letters, digits, "-" and "."). Not ok: the reason (English) in
// `why`. The work is the importer's library's (mod_check.cpp).
struct PackExport {
    bool ok = false;
    unsigned members = 0;
    unsigned left_out = 0;
    std::vector<std::string> with_errors;  // the ids of mods on left out for their errors (ExportChoice)
    std::string why;
};
// The mods on in `mods` an export makes members of, in order: each .luma on (not mandatory, not built in, each id
// once). Left out: the rest on that is no .luma, counted; and a .luma the start's check refused or that could not be
// read, named (MODQA-051: it went in, and the pack's import refused the whole pack for it).
struct ExportChoice {
    std::vector<const galaxy::mods::ModInfo*> members;
    unsigned left_out = 0;
    std::vector<std::string> with_errors;
};
[[nodiscard]] ExportChoice choose_export(const std::vector<galaxy::mods::ModInfo>& mods);
// The run log's words for an export: "written (6 mods, 1 left out: qa.webp has errors)"; every mod left out is
// counted (MODQA-052: those with errors were named but not counted).
[[nodiscard]] std::string export_summary(const PackExport& made);
[[nodiscard]] PackExport export_pack(const std::vector<galaxy::mods::ModInfo>& mods, const std::filesystem::path& out,
                                     std::string_view name, std::string_view id);

namespace check {
// A post program a mod's code gives while running (draw.post_register), checked as the cook checks a screen pass's
// HLSL (nebula-import luma_post_check): false with the reason (English) in `why`, and false when the importer's
// library did not load (M-162: the path skips none of the cook's checks). What the host installs as the renderers'
// post check (galaxy::render::set_mod_post_checker).
bool check_post_text(std::string_view text, std::string& why);

// What the table at `path` in a layer's merge/ sets, a key a row: luma::set_table_reader's reader. Empty without the
// importer's library, for what is none of the tables, and for one with a fault (the check at import says it).
std::vector<std::string> table_rows(std::string_view path, std::string_view text);
}  // namespace check

// After add_not_started: the start's check's findings, each a VALIDATOR entry (Error or Note as the validator's).
void add_start_findings();

// The device cooker's facts file (`<overlay>.facts`, cook/overlay.rs; mod-log 9's request to G, read by the host's
// half): each `failed` line a COOK Error and each `noted` line a COOK Note, by its code, mod, file and parameters
// (`name=T:<text>` or `name=P:<phrase>`); each `cook.<kind>` line (model, effect, layout, sound, events, movie, font:
// effects 7, models 9, layout, sound, animation 5, movies, fonts) a harness fact of that key: {"table", "file", "mod",
// "other", then each `name=value` parameter, a number as a number and `particles` as a list}. A conflict is left out:
// the start's check says each overlap (L305, L404). After add_start_findings, the overlay attached or the cook failed
// (its refusals are why); no file, nothing. `owners`: each planned file's store path (as the plan has it) and its mod,
// for a line whose mod the cooker leaves empty and whose path is not under Luma/<id>/.
void add_cook_facts(const std::filesystem::path& facts_file,
                    const std::vector<std::pair<std::string, std::string>>& owners = {});

// The start's check found an Error in the package `id`, or could not check it (fails closed, M-144, M-150): it is
// refused (the validator's errors refuse, as at import) and its code does not run.
[[nodiscard]] bool package_refused(std::string_view id);

// The Mods page's sentence for a package refused by the start's check (a host sentence: S. row in 14 languages).
[[nodiscard]] const char* refused_sentence();

// The permission as the player reads it when the mod's code did not start for an L506 and its answer kept at the start
// is Declined (the Mods page then says Consent.OffDeclined, as the log does); "" otherwise. Any thread.
[[nodiscard]] std::string declined_at_start(std::string_view mod_id);

// One host entry (sources 0 VALIDATOR, 1 LOADER, 2 COOK; levels 0 Error, 1 Note): the validator's code and its
// parameters, worded by the validator in the played language and in English. `file` the entry inside the mod, `line`
// and `column` 0 when none.
void add_finding(std::uint32_t source, std::uint32_t level, std::string_view mod, std::uint32_t code, std::string_view file,
                 std::uint32_t line, std::uint32_t column, const std::vector<std::pair<std::string, std::string>>& values);

// One host entry worded by a row of the game's text table (`row`, e.g. Start.PartMissing; luma_modlog.h `row`): its
// {names} from `values`, a value "R:<row>" being that row's words. For the host's own lines that no validator code words.
// `column` tells apart entries of one code at one place (a content entry's name, by its hash); 0 when none.
void add_row(std::uint32_t source, std::uint32_t level, std::string_view mod, std::uint32_t code, std::string_view file,
             std::string_view row, const std::vector<std::pair<std::string, std::string>>& values, std::uint32_t column = 0u);

// What the log holds, for the Mods > Log page and a mod's own page; any thread. Empty when the module
// has no log or nothing was kept.
// PageEntry::source of the cooker's and the start's own lines (luma_modlog.h LUMA_MODLOG_COOK), for code that does not
// include the C header.
inline constexpr std::uint32_t kSourceCook = 2u;

struct PageEntry {
    std::uint32_t source = 0, level = 0, code = 0, line = 0, column = 0, count = 0;
    std::string mod;
    std::string file;       // "" when none
    std::string text;       // the played language
    std::string code_name;  // "L203", "Hook.NoResult", "S0904"; "" for none
};
struct PageMod {
    std::string id;
    std::uint32_t past = 0;  // entries not kept (ModLog.TooMany)
};
[[nodiscard]] std::vector<PageEntry> entries();  // in added order
[[nodiscard]] std::vector<PageMod> mods();       // in the order each mod's first entry came
// The module's row `row` (ModLog.*) in the played language, {mod} and {count} filled; "" when there is none.
[[nodiscard]] std::string words(const char* row, std::string_view mod, std::uint32_t count);
// Any row of the module's text table in the played language, {mod} and `values`' {names} filled (a value "R:<row>"
// is that row's words); "" when there is none. For the host's screens' rows with values (consent 2.2).
[[nodiscard]] std::string row_words(const char* row, std::string_view mod,
                                    const std::vector<std::pair<std::string, std::string>>& values);
// How many entries the log keeps (a walk, nothing copied).
[[nodiscard]] std::uint32_t kept();
// In a harness run, a fact `key` with `json` as its value (the host's screens: consent 2.6); nothing otherwise.
void fact(const std::string& key, const std::string& json);
// Whether this run has the harness, so a screen builds its facts' JSON only then.
[[nodiscard]] bool facts_wanted();
// The bytes of the UTF-8 character at `text`'s start (1 to 4); 0 when it starts with none: a stray or missing byte, a
// longer form than needed, half a surrogate pair, past U+10FFFF.
[[nodiscard]] constexpr std::size_t utf8_length(std::string_view text) noexcept {
    const auto at = [&](std::size_t i) { return i < text.size() ? static_cast<unsigned char>(text[i]) : 0u; };
    const auto next = [&](std::size_t i, unsigned low, unsigned high) { return at(i) >= low && at(i) <= high; };
    const unsigned first = at(0);
    if (text.empty()) return 0;
    if (first < 0x80u) return 1;
    if (first >= 0xC2u && first <= 0xDFu) return next(1, 0x80u, 0xBFu) ? 2 : 0;
    if (first >= 0xE0u && first <= 0xEFu)
        return next(1, first == 0xE0u ? 0xA0u : 0x80u, first == 0xEDu ? 0x9Fu : 0xBFu) && next(2, 0x80u, 0xBFu) ? 3 : 0;
    if (first >= 0xF0u && first <= 0xF4u)
        return next(1, first == 0xF0u ? 0x90u : 0x80u, first == 0xF4u ? 0x8Fu : 0xBFu) && next(2, 0x80u, 0xBFu) && next(3, 0x80u, 0xBFu) ? 4 : 0;
    return 0;
}
// `text` as a JSON string, quoted and escaped, appended to `out`; a byte that is no UTF-8 (a mod can give any) as
// U+FFFD, or a reader stops at it. In the header: the Android launcher's import library (libnebula_mods.so) has
// mod_check.cpp, whose modpack export writes JSON, without the rest of the log.
inline void append_json_text(std::string& out, std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    out += '"';
    for (std::size_t i = 0; i < text.size(); i++) {
        const char c = text[i];
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x80u) {
            const std::size_t length = utf8_length(text.substr(i));
            out += length == 0 ? std::string_view("\xEF\xBF\xBD") : text.substr(i, length);
            i += length == 0 ? 0 : length - 1;
            continue;
        }
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte < 0x20u) {
            out += "\\u00";
            out += kHex[byte >> 4];
            out += kHex[byte & 0xFu];
        } else {
            out += c;
        }
    }
    out += '"';
}
// In a harness run, an entry opened whole (A or Space on its row) as `modlog.entry {"mod", "pages", "text"}`: the
// window's pages and the text they hold, all of it.
void entry_fact(std::string_view mod, std::uint32_t pages, std::string_view text);

// A mod's world clock as the Mods page shows it (docs/modding/reference/services/time.md; the module's luma_time_clock_of,
// found by `begin`); any thread. Empty when the module lacks the export or the mod never asked for time.
struct ModClock {
    std::uint32_t rate = 1000u;  // thousandths of real time
    bool held = false;           // the mod holds the world
};
[[nodiscard]] std::optional<ModClock> mod_clock(std::string_view mod);
// A mod's code time as its page shows it (the module's luma_guard_cost, found by `begin`): its code's
// time per frame over its last 120 frames, the average and the worst, in ns. Any thread. Empty when the module lacks
// the export, the mod ran no code this session, or the clock is not scaled yet (the first quarter second).
struct CodeTime {
    std::uint64_t average_ns = 0;
    std::uint64_t worst_ns = 0;
};
[[nodiscard]] std::optional<CodeTime> code_time(std::string_view mod);
// The faults in a mod's code that turned another mod off (when-a-mod-fails.md, "A library that fails under two mods";
// the module's luma_guard_faults): their count and the first two mods it faulted under ("" when fewer). Any thread.
// Empty when the module lacks the export or the mod's code never ran.
struct FaultsUnder {
    std::uint32_t count = 0;
    std::string first;
    std::string second;
};
[[nodiscard]] std::optional<FaultsUnder> faults_under(std::string_view mod);
// The page's "Let go" (services-time 10): the module clears the mod's rate, hold and owed steps at the next frame's
// start (luma_time_let_go); then the Note Time.LetGo is in the log. False when the module did not take it (the mod
// unknown, or 8 already waiting); any thread.
bool let_go(std::string_view mod);

}  // namespace galaxy::modlog
