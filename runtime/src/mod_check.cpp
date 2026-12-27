// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The validator as the game calls it (mod_check.h).

#include "mod_check.h"
#include "galaxy/path_text.h"

#include "galaxy/asset_store.h"
#include "galaxy/windows_later.h"
#include "galaxy/luma_game_store.h"
#include "galaxy/mods.h"
#include "galaxy/platform_paths.h"
#include "galaxy/sha256.h"

#include <luma.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(__APPLE__)
#include <dlfcn.h>
#endif

namespace galaxy::modlog::check {

namespace {

std::optional<Validator> load_validator() {
    Validator found;
#if defined(__APPLE__)
    found = {&luma_validate, &luma_report_state, &luma_report_invalid, &luma_report_count, &luma_report_at,
             &luma_report_kept, &luma_report_free, &luma_report_read_kept, &luma_report_id, &luma_report_after_start,
             &luma_post_check, &luma_cross_plan, &luma_cross_of, &luma_cross_free, &luma_validate_pack,
             &luma_report_version, &luma_pack_member_count, &luma_pack_member_at, &luma_pack_name,
             &luma_pack_saves_own, &luma_export_pack, &luma_export_error, &luma_table_rows};
#else
#if defined(_WIN32)
    void* const library =
        ::galaxy::win::load_beside_program(L"nebula_import.dll");
    const auto symbol = [library](const char* name) {
        return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name));
    };
#else
    void* const library = dlopen("libnebula_import.so", RTLD_NOW | RTLD_LOCAL);
    const auto symbol = [library](const char* name) { return dlsym(library, name); };
#endif
    if (library == nullptr) {
        std::fprintf(stderr, "[modlog] the check did not run: the importer's library did not load\n");
        return std::nullopt;
    }
    found.validate = reinterpret_cast<decltype(found.validate)>(symbol("luma_validate"));
    found.state = reinterpret_cast<decltype(found.state)>(symbol("luma_report_state"));
    found.invalid = reinterpret_cast<decltype(found.invalid)>(symbol("luma_report_invalid"));
    found.count = reinterpret_cast<decltype(found.count)>(symbol("luma_report_count"));
    found.at = reinterpret_cast<decltype(found.at)>(symbol("luma_report_at"));
    found.kept = reinterpret_cast<decltype(found.kept)>(symbol("luma_report_kept"));
    found.release = reinterpret_cast<decltype(found.release)>(symbol("luma_report_free"));
    found.read_kept = reinterpret_cast<decltype(found.read_kept)>(symbol("luma_report_read_kept"));
    found.id = reinterpret_cast<decltype(found.id)>(symbol("luma_report_id"));
    found.after_start = reinterpret_cast<decltype(found.after_start)>(symbol("luma_report_after_start"));
    found.post_check = reinterpret_cast<decltype(found.post_check)>(symbol("luma_post_check"));
    found.cross_plan = reinterpret_cast<decltype(found.cross_plan)>(symbol("luma_cross_plan"));
    found.cross_of = reinterpret_cast<decltype(found.cross_of)>(symbol("luma_cross_of"));
    found.cross_free = reinterpret_cast<decltype(found.cross_free)>(symbol("luma_cross_free"));
    found.validate_pack = reinterpret_cast<decltype(found.validate_pack)>(symbol("luma_validate_pack"));
    found.version = reinterpret_cast<decltype(found.version)>(symbol("luma_report_version"));
    found.pack_member_count = reinterpret_cast<decltype(found.pack_member_count)>(symbol("luma_pack_member_count"));
    found.pack_member_at = reinterpret_cast<decltype(found.pack_member_at)>(symbol("luma_pack_member_at"));
    found.pack_name = reinterpret_cast<decltype(found.pack_name)>(symbol("luma_pack_name"));
    found.pack_saves_own = reinterpret_cast<decltype(found.pack_saves_own)>(symbol("luma_pack_saves_own"));
    found.export_pack = reinterpret_cast<decltype(found.export_pack)>(symbol("luma_export_pack"));
    found.export_error = reinterpret_cast<decltype(found.export_error)>(symbol("luma_export_error"));
    found.table_rows = reinterpret_cast<decltype(found.table_rows)>(symbol("luma_table_rows"));
#endif
    const bool ok = found.validate != nullptr && found.state != nullptr && found.invalid != nullptr && found.count != nullptr &&
         found.at != nullptr && found.kept != nullptr && found.release != nullptr;
    if (!ok) std::fprintf(stderr, "[modlog] the check did not run: the importer's library lacks luma_validate\n");
    return ok ? std::optional<Validator>(found) : std::nullopt;
}

}  // namespace

const Validator* validator() {
    // Once, whichever thread asks first; one that asks meanwhile waits for the library to load (M-19).
    static const std::optional<Validator> found = load_validator();
    return found ? &*found : nullptr;
}

std::string store_key(const galaxy::assets::AssetStore& store) {
    return "store " + std::to_string(galaxy::assets::kStoreVersion) + " " + std::string(store.game_id());
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

namespace {

// One of the host's sentences in the played language: its S. row (spaces as _) through the game's words, else as
// written. What an import finding of the host's says (code 0), as the validator's own findings come in the player's words.
std::string host_sentence(const Game& game, const char* sentence) {
    if (game.words == nullptr) return sentence;
    std::string row = "S.";
    for (const char* c = sentence; *c != '\0'; ++c) row += *c == ' ' ? '_' : *c;
    std::string words = game.words(row.c_str());
    return words.empty() ? std::string(sentence) : words;
}

// The self-description folder read as luma-validate's Names::from_rows_folder reads it (LumaLink's --names): false,
// with why, when it holds a second types file or services catalog, or a file it names does not read.
bool read_description(const std::filesystem::path& folder, Description& out, std::string& why) {
    std::error_code error;
    std::vector<std::filesystem::path> rows;
    std::filesystem::path types;
    std::filesystem::path services;
    for (std::filesystem::recursive_directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error)) continue;
        const std::filesystem::path& path = it->path();
        const std::filesystem::path name = path.filename();
        if (path.extension() == ".rows") {
            rows.push_back(path);
        } else if (name == "luma_types.json" || name == "luma_services.json") {
            std::filesystem::path& one = name == "luma_types.json" ? types : services;
            if (!one.empty()) {
                why = "a second " + galaxy::path_text(name) + " under " + galaxy::path_text(folder);
                return false;
            }
            one = path;
        }
    }
    if (error) {
        why = galaxy::path_text(folder) + ": " + error.message();
        return false;
    }
    std::sort(rows.begin(), rows.end(),
              [](const std::filesystem::path& a, const std::filesystem::path& b) { return galaxy::generic_path_text(a) < galaxy::generic_path_text(b); });
    const auto read = [&why](const std::filesystem::path& path, std::string& into) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            why = galaxy::path_text(path) + " cannot be read";
            return false;
        }
        std::ostringstream text;
        text << in.rdbuf();
        into = text.str();
        return true;
    };
    for (const std::filesystem::path& path : rows) {
        std::string lines;
        if (!read(path, lines)) return false;
        if (!lines.empty() && lines.back() != '\n') lines.push_back('\n');
        out.names += lines;
    }
    if (!types.empty() && !read(types, out.types)) return false;
    if (!services.empty() && !read(services, out.services)) return false;
    const std::filesystem::path placement = folder / "smg_game.luma-placement.json";
    if (std::filesystem::is_regular_file(placement, error) && !read(placement, out.placement)) return false;
    return true;
}

// A report's findings, in English and the played language.
void read_findings(const Validator* v, const LumaReport* report, const Game& game, std::vector<Kept>& out) {
    out.clear();
    const std::uint32_t count = v->count(report);
    for (std::uint32_t i = 0; i < count; ++i) {
        Kept k;
        const LumaFinding* f = v->at(report, i, "UsEnglish");
        if (f == nullptr) break;
        k.code = f->code;
        k.level = f->level;
        k.line = f->line;
        k.column = f->column;
        k.file = f->file != nullptr ? f->file : "";
        k.english = f->text != nullptr ? f->text : "";
        f = v->at(report, i, game.played.c_str());
        k.played = f != nullptr && f->text != nullptr ? f->text : k.english;
        out.push_back(std::move(k));
    }
}

}  // namespace

bool check_post_text(std::string_view text, std::string& why) {
    const Validator* const v = validator();
    if (v == nullptr || v->post_check == nullptr) {
        // Fails closed (M-144): a program no check read is never compiled.
        why = "no check for post programs: the importer's library did not load";
        return false;
    }
    char reason[512] = {};
    if (v->post_check(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(), reason,
                      static_cast<std::uint32_t>(sizeof(reason))) == 0)
        return true;
    why = reason;
    return false;
}

std::vector<std::string> table_rows(std::string_view path, std::string_view text) {
    std::vector<std::string> rows;
    if (const Validator* const v = validator(); v != nullptr && v->table_rows != nullptr) {
        (void)v->table_rows(std::string(path).c_str(), reinterpret_cast<const std::uint8_t*>(text.data()), text.size(),
                            [](void* into, const char* key) { static_cast<std::vector<std::string>*>(into)->emplace_back(key); }, &rows);
    }
    return rows;
}

Description read_tables(const std::filesystem::path& package) {
    Description d;
    const std::filesystem::path folder = package.empty() ? std::filesystem::path{} : package / "luma";
    std::error_code error;
    // A package's luma folder holds the tables beside the mods it ships; LumaLink's target.json is written from them. An
    // installed game runs from versions/<version>.
    bool holds_tables = false;
    if (!folder.empty() && std::filesystem::is_directory(folder, error)) {
        for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            holds_tables = holds_tables || it->path().filename() != "mods";
        }
    }
    const bool installed = !package.empty() && (std::filesystem::is_regular_file(folder / "target.json", error) ||
                                                package.parent_path().filename() == "versions");
    std::string why;
    if (holds_tables) {
        if (!read_description(folder, d, why)) {
            if (why.empty()) why = galaxy::path_text(folder) + " cannot be read";
        } else if (d.names.empty()) {
            why = "no function rows under " + galaxy::path_text(folder);
        } else if (installed && (d.types.empty() || d.services.empty() || d.placement.empty())) {
            why = std::string(d.types.empty() ? "luma_types.json" : d.services.empty() ? "luma_services.json" : "smg_game.luma-placement.json") +
                  " is missing under " + galaxy::path_text(folder);
        }
    } else if (installed) {
        why = "the game's tables are missing under " + galaxy::path_text(folder);
    }
    // Neither: a development build's folder or a device whose package is no folder. Those rules then go unchecked, said once.
    if (!why.empty()) {
        std::fprintf(stderr, "[modlog] no mod can be checked: the game's self-description is not whole: %s\n", why.c_str());
        d = Description{};
        d.problem = std::move(why);
    } else if (d.names.empty()) {
        std::fprintf(stderr, "[modlog] this build has no self-description: the rules on names and types are not checked\n");
    }
    // Over each part and its length: a game of other rows, types, services or facts checks every rule again.
    Sha256 hash;
    for (const std::string* part : {&d.names, &d.types, &d.services, &d.placement}) hash.part(*part);
    d.key = d.names.empty() ? std::string("-") : hash.hex();
    return d;
}

const Description& description() {
    static const Description found = read_tables(galaxy::package_directory());
    return found;
}

namespace {

// What a LumaValidateInput points at that must outlive the call: the path's text, the store's view and its key.
struct CallInput {
    std::string path;
    std::optional<galaxy::LumaGameStoreView> view;
    std::string key;
    LumaValidateInput input{};
};

// The input every check gives: the package or pack at `file`, the game (platform, release, disc), the game's
// self-description as LumaLink's check reads it, and the game's own files through a view for this call alone.
void fill_input(CallInput& call, const std::filesystem::path& file, const Game& game) {
    call.path = galaxy::path_text(file);
    LumaValidateInput& input = call.input;
    input.size = sizeof(input);
    input.path = call.path.c_str();
    input.platform = game.platform.c_str();
    input.nebula = NEBULA_VERSION;
    input.region = game.region.empty() ? nullptr : game.region.c_str();
    input.luma_api = LUMA_API;
    input.position = UINT32_MAX;
    // The code's names and types, the services catalog, and the factory's classes, so only a placement of a class no
    // list names waits for the check after the mods' start. The validator takes the others only with the names.
    const Description& self = game.self != nullptr ? *game.self : description();
    if (!self.problem.empty()) {
        // Tables that should be here and are not (M-19): given as a line that is no row, which the validator answers with
        // L807 in the player's words, as for tables it cannot read. Never checked without them.
        input.names = self.problem.data();
        input.names_size = self.problem.size();
    } else if (!self.names.empty()) {
        input.names = self.names.data();
        input.names_size = self.names.size();
        if (!self.types.empty()) {
            input.types = self.types.data();
            input.types_size = self.types.size();
        }
        if (!self.services.empty()) {
            input.services = self.services.data();
            input.services_size = self.services.size();
        }
        if (!self.placement.empty()) {
            input.placement = self.placement.data();
            input.placement_size = self.placement.size();
        }
    }
    if (game.store != nullptr) {
        call.view.emplace(*game.store);
        call.key = store_key(*game.store);
        input.store = call.view->get();
        input.store_key = call.key.c_str();
    }
}

}  // namespace

bool validate_package(const Validator* v, std::string_view id, const std::filesystem::path& folder, const Game& game,
                      const std::vector<LumaInstalledMod>& installed, std::uint32_t position, const std::string& kept_in,
                      std::string& kept_out, std::vector<Kept>* findings) {
    if (v == nullptr) return false;
    CallInput call;
    fill_input(call, folder, game);
    LumaValidateInput& input = call.input;
    input.installed = installed.empty() ? nullptr : installed.data();
    input.installed_count = static_cast<std::uint32_t>(installed.size());
    input.position = position;
    input.kept = kept_in.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(kept_in.data());
    input.kept_size = kept_in.size();
    LumaReport* const report = v->validate(&input);
    const std::int32_t state = v->state(report);
    if (state < 0) {
        // Fails closed (M-144, M-150, M-161): -2, the check could not finish (a fault of its own, or the game's
        // self-description did not read), gives its one L807 Error, which refuses the mod; the mod is never checked
        // again without the self-description. -1 (an input of the caller's) leaves `findings` empty: the caller refuses.
        const char* why = v->invalid(report);
        std::fprintf(stderr, "[modlog] %.*s: not checked, so it is off: %s\n", static_cast<int>(id.size()), id.data(),
                     why != nullptr ? why : "?");
        if (findings != nullptr) {
            if (state == -2) {
                read_findings(v, report, game, *findings);
            } else {
                findings->clear();
            }
        }
        v->release(report);
        return false;
    }
    std::uint64_t size = 0;
    const std::uint8_t* bytes = v->kept(report, &size);
    kept_out.assign(reinterpret_cast<const char*>(bytes), bytes != nullptr ? static_cast<std::size_t>(size) : 0u);
    if (findings != nullptr) read_findings(v, report, game, *findings);
    v->release(report);
    return true;
}

namespace {

// The packages placed now as luma_validate's `installed`: their ids and kept reports, which `installed` points into.
struct Placed {
    std::vector<std::string> ids;
    std::vector<std::string> reports;
    std::vector<LumaInstalledMod> installed;
};

// Each of `others` by its kept report: the last start's, else (placed since, or before any start's check) one made
// now, alone. On as the list has it, but off when it would not start: refused at the last start, a report made now with
// an Error, or a report naming no id (the validator takes those only off).
void read_placed(const Validator* v, const std::vector<StartPackage>& others, const Game& game,
                 const std::function<bool(std::string_view)>& refused_at_start, Placed& out) {
    const std::filesystem::path validate = galaxy::mods::mods_folder() / ".cooked" / "validate";
    std::vector<bool> on;
    for (const StartPackage& p : others) {
        // As the next start has it: an update that waits stands for the mod, and one placed since the last start has no
        // report (mod_import.cpp forget_checks), so what that start refused is not held against it.
        const std::filesystem::path folder = galaxy::mods::next_start_folder(p.folder);
        std::string report = folder == p.folder ? read_file(validate / (p.id + ".kept")) : std::string();
        bool starts = p.on && (report.empty() || !(refused_at_start && refused_at_start(p.id)));
        if (report.empty()) {
            std::vector<Kept> alone;
            if (!validate_package(v, p.id, folder, game, {}, UINT32_MAX, {}, report, &alone) || report.empty()) continue;
            starts = starts && std::none_of(alone.begin(), alone.end(), [](const Kept& k) { return k.level == 0; });
        }
        if (starts && v->read_kept != nullptr && v->id != nullptr) {
            LumaReport* const read = v->read_kept(reinterpret_cast<const std::uint8_t*>(report.data()), report.size());
            const char* const named = v->state(read) == 2 ? v->id(read) : "";
            starts = named != nullptr && named[0] != 0;
            v->release(read);
        }
        out.ids.push_back(p.id);
        out.reports.push_back(std::move(report));
        on.push_back(starts);
    }
    out.installed.assign(out.ids.size(), LumaInstalledMod{});
    for (std::size_t i = 0; i < out.ids.size(); ++i) {
        out.installed[i].file = out.ids[i].c_str();
        out.installed[i].on = on[i] ? 1u : 0u;
        out.installed[i].kept = reinterpret_cast<const std::uint8_t*>(out.reports[i].data());
        out.installed[i].kept_size = out.reports[i].size();
    }
}

}  // namespace

std::vector<StartPackage> placed_packages() {
    std::vector<StartPackage> placed;
    for (const galaxy::mods::ModInfo& mod : galaxy::mods::scan_mods()) {
        if (mod.package) placed.push_back({mod.id, mod.path, mod.enabled});
    }
    return placed;
}

ImportCheck import(const std::filesystem::path& folder, const std::vector<StartPackage>& others, const Game& game,
                   const std::function<bool(std::string_view)>& refused_at_start) {
    ImportCheck out;
    const Validator* const v = validator();
    if (v == nullptr) {
        // No validator, no import (M-144): the mod's code would otherwise run unchecked.
        out.refused = true;
        out.findings.push_back({0u, true, {}, host_sentence(game, "THE MOD CHECKER DID NOT LOAD: REINSTALL NEBULA"), 0u, 0u});
        return out;
    }
    Placed placed;
    read_placed(v, others, game, refused_at_start, placed);
    // One call at import (validator.md 2: no kept report of its own, every rule), last in the list, against them all.
    std::string kept;
    std::vector<Kept> findings;
    if (!validate_package(v, "import", folder, game, placed.installed, UINT32_MAX, {}, kept, &findings)) {
        // Not checked, not imported (M-144): the validator's L807 in the player's words, else the host's sentence.
        out.refused = true;
        if (findings.empty()) {
            out.findings.push_back({0u, true, {}, host_sentence(game, "THIS MOD COULD NOT BE CHECKED, SO IT WAS NOT IMPORTED"), 0u, 0u});
        }
        for (const Kept& k : findings) out.findings.push_back({k.code, k.level == 0, k.file, k.played, k.line, k.column});
        return out;
    }
    out.ran = true;
    for (const Kept& k : findings) {
        out.findings.push_back({k.code, k.level == 0, k.file, k.played, k.line, k.column});
        out.refused = out.refused || k.level == 0;
    }
    return out;
}

galaxy::mods::PackCheck pack_import(const Game& game, std::function<std::vector<StartPackage>()> placed_now,
                                    std::function<bool(std::string_view)> refused_at_start) {
    return [game, placed_now = std::move(placed_now), refused_at_start = std::move(refused_at_start)](
               const std::filesystem::path& source, galaxy::mods::PackFacts& facts, galaxy::mods::ImportResult& result) {
        const Validator* const v = validator();
        if (v == nullptr || v->validate_pack == nullptr || v->pack_member_count == nullptr || v->pack_member_at == nullptr ||
            v->id == nullptr) {
            // No check, no pack (M-144): its members' code would otherwise run unchecked.
            result.refused = true;
            result.findings.push_back({true, 0u, {}, host_sentence(game, "THE MOD CHECKER DID NOT LOAD: REINSTALL NEBULA"), 0u, 0u});
            return false;
        }
        // Against the packages placed now, as a single mod's import (MODQA-042): a member's needs are met by the player's
        // mods and the game's own (LumaKit), and its overlaps with them are noted. The validator leaves out a placed
        // mod of a member's id, so the pack's own copy stands for it.
        std::vector<StartPackage> others = placed_now ? placed_now() : std::vector<StartPackage>{};
        const auto check_against = [&](const std::vector<StartPackage>& list) {
            Placed placed;
            read_placed(v, list, game, refused_at_start, placed);
            CallInput call;
            fill_input(call, source, game);
            call.input.installed = placed.installed.empty() ? nullptr : placed.installed.data();
            call.input.installed_count = static_cast<std::uint32_t>(placed.installed.size());
            return v->validate_pack(&call.input);
        };
        LumaReport* report = check_against(others);
        // The pack installed already (an update): its members now are not the player's other mods, and one the new
        // version drops must not meet a need. Checked again without them, once its id is known.
        if (v->state(report) >= 0) {
            const char* const read_id = v->id(report);
            const std::string prefix = std::string(read_id != nullptr ? read_id : "") + "+";
            const auto own = [&](const StartPackage& p) { return prefix.size() > 1 && p.id.starts_with(prefix); };
            if (std::any_of(others.begin(), others.end(), own)) {
                std::erase_if(others, own);
                v->release(report);
                report = check_against(others);
            }
        }
        struct Release {
            const Validator* v;
            LumaReport* r;
            ~Release() { v->release(r); }
        } release{v, report};
        std::vector<Kept> findings;
        const std::int32_t state = v->state(report);
        if (state == -1) {
            const char* why = v->invalid(report);
            std::fprintf(stderr, "[modlog] %s: the pack was not checked: %s\n", galaxy::path_text(source.filename()).c_str(),
                         why != nullptr ? why : "?");
            result.refused = true;
            result.findings.push_back({true, 0u, {}, host_sentence(game, "THIS MOD COULD NOT BE CHECKED, SO IT WAS NOT IMPORTED"), 0u, 0u});
            return false;
        }
        read_findings(v, report, game, findings);
        result.checked = state >= 0;
        for (const Kept& k : findings) {
            result.findings.push_back({k.level == 0, k.code, k.file, k.played, k.line, k.column});
            result.refused = result.refused || k.level == 0;
        }
        if (state < 0) result.refused = true;
        const char* const id = v->id(report);
        const char* const version = v->version != nullptr ? v->version(report) : nullptr;
        const char* const name = v->pack_name != nullptr ? v->pack_name(report) : nullptr;
        facts.id = id != nullptr ? id : "";
        facts.version = version != nullptr ? version : "";
        facts.name = name != nullptr ? name : "";
        facts.saves_own = v->pack_saves_own != nullptr && v->pack_saves_own(report) != 0u;
        const auto text = [](const char* t) { return t != nullptr ? std::string(t) : std::string(); };
        for (std::uint32_t i = 0, count = v->pack_member_count(report); i < count; ++i) {
            LumaPackMember m{};
            m.size = sizeof(m);
            if (v->pack_member_at(report, i, &m) != 0) break;
            facts.members.push_back({text(m.id), text(m.version), text(m.file), m.required != 0u, m.enabled_by_default != 0u,
                                     text(m.role), text(m.note)});
        }
        return !result.refused;
    };
}

}  // namespace galaxy::modlog::check

namespace galaxy::modlog {

ExportChoice choose_export(const std::vector<galaxy::mods::ModInfo>& mods) {
    ExportChoice choice;
    std::set<std::string> ids;
    for (const galaxy::mods::ModInfo& mod : mods) {
        if (!(mod.shadowed ? mod.saved_enabled : mod.enabled) || mod.mandatory || galaxy::mods::built_in(mod)) continue;
        if (!mod.package || mod.luma == nullptr || mod.luma->id.empty() || mod.luma->version.empty() ||
            !ids.insert(mod.luma->id).second) {
            ++choice.left_out;
            continue;
        }
        if (mod.check_refused || mod.unreadable) {
            choice.with_errors.push_back(mod.luma->id);
            continue;
        }
        choice.members.push_back(&mod);
    }
    return choice;
}

std::string export_summary(const PackExport& made) {
    std::string line = (made.ok ? std::string("written") : made.why) + " (" + std::to_string(made.members) + " mods, " +
                       std::to_string(made.left_out + made.with_errors.size()) + " left out";
    const char* joiner = ": ";
    if (made.left_out != 0u) {
        line += joiner + std::to_string(made.left_out) + (made.left_out == 1u ? " is not a .luma" : " are not .luma files");
        joiner = "; ";
    }
    for (const std::string& faulty : made.with_errors) {
        line += joiner + faulty + " has errors";
        joiner = "; ";
    }
    return line + ")";
}

PackExport export_pack(const std::vector<galaxy::mods::ModInfo>& mods, const std::filesystem::path& out,
                       std::string_view name, std::string_view id) {
    using check::validator;
    using check::Validator;
    PackExport result;
    struct Member {
        std::string id;
        std::string version;
        std::string source;
        std::string role;
    };
    ExportChoice choice = choose_export(mods);
    result.left_out = choice.left_out;
    result.with_errors = std::move(choice.with_errors);
    std::vector<Member> chosen;
    for (const galaxy::mods::ModInfo* mod : choice.members) {
        chosen.push_back({mod->luma->id, mod->luma->version, galaxy::path_text(mod->path), mod->pack_role});
    }
    if (chosen.empty()) {
        result.why = "no mod on can go in a modpack";
        return result;
    }
    // The mods chosen before the library is asked for: "no mod on" is said without it.
    const Validator* const v = validator();
    if (v == nullptr || v->export_pack == nullptr || v->export_error == nullptr) {
        result.why = "the importer's library cannot export";
        return result;
    }
    std::string head = "{\"format\":\"1.0\",\"id\":";
    galaxy::modlog::append_json_text(head, id);
    head += ",\"version\":\"1.0.0\",\"name\":";
    galaxy::modlog::append_json_text(head, name);
    head += ",\"summary\":\"Mods exported from Nebula.\",\"authors\":[\"Nebula player\"],\"game\":{\"id\":\"RMG\"},"
            "\"saves\":\"shared\"}";
    std::vector<LumaExportMember> members;
    members.reserve(chosen.size());
    for (const Member& m : chosen) {
        LumaExportMember member{};
        member.size = sizeof(LumaExportMember);
        member.id = m.id.c_str();
        member.version = m.version.c_str();
        member.source = m.source.c_str();
        member.folder = 1u;
        member.required = 0u;
        member.enabled_by_default = 1u;
        member.role = m.role.empty() ? nullptr : m.role.c_str();
        members.push_back(member);
    }
    const std::string target = galaxy::path_text(out);
    if (v->export_pack(target.c_str(), head.c_str(), members.data(), static_cast<std::uint32_t>(members.size())) != 0) {
        const char* const why = v->export_error();
        result.why = why != nullptr ? why : "the export failed";
        return result;
    }
    result.ok = true;
    result.members = static_cast<unsigned>(members.size());
    return result;
}

}  // namespace galaxy::modlog
