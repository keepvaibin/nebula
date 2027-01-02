// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Mods (mods.h). Riivolution's patch format follows Dolphin's implementation (DiscIO RiivolutionParser.cpp and
// RiivolutionPatcher.cpp, GPL-2.0-or-later): external paths, filename-only disc paths, option parameters, config
// defaults and patch order are Riivolution's as Dolphin reproduces them.

#include "galaxy/mod_stack.h"
#include "galaxy/mods.h"
#include "galaxy/mod_consent.h"
#include "galaxy/mod_crash.h"

#include <atomic>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#include "galaxy/path_text.h"
#include "galaxy/sha256.h"

#include "galaxy/atomic_file.h"
#include "galaxy/asset_store.h"
#include "galaxy/mod_xml.h"
#include "galaxy/dolphin_pack.h"
#include "galaxy/texture_categories.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <cstdint>
#include <tuple>
#include <unordered_map>

// The crash record's write (mod_crash.h): only the system's own file calls; the harness run's mark (harness_half).
#if defined(_WIN32)
#include "galaxy/windows_api.h"
#else
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace galaxy::mods {
namespace {

namespace fs = std::filesystem;

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool same_name(std::string_view a, std::string_view b) { return lower(a) == lower(b); }

std::string utf8_name(const fs::path& path) {
    return galaxy::path_text(path.filename());
}

fs::path from_utf8(std::string_view s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

// The whole of a text file; empty with no file there, nullopt when there is one and it could not be read in full. One
// another program holds (a backup, a virus scan) is waited for, and one still held is not written over until a later read.
std::optional<std::string> whole_text(const fs::path& path) {
    std::string text;
    if (io::read_file(path, text) == io::ReadResult::Held) {
        io::hold_writes(path);
        return std::nullopt;
    }
    io::allow_writes(path);
    return text;
}

std::string read_text(const fs::path& path) { return whole_text(path).value_or(std::string()); }

// mods.ini's: read as empty it would make every mod a new one, the player's order and choices lost at the next save.
std::optional<std::string> settings_file_text(const fs::path& path) {
    std::optional<std::string> text = whole_text(path);
    if (!text) std::fprintf(stderr, "[mods] %s could not be read\n", galaxy::path_text(path).c_str());
    return text;
}

// The entries of `dir`, empty when it cannot be read. A folder that changes or goes while it is read (the player
// moves a mod in Explorer) ends the list; the range-for form of directory_iterator throws there. `unreadable`, when
// given, is set if the list ended on an error, for the caller to report.
std::vector<fs::directory_entry> entries_of(const fs::path& dir, bool* unreadable = nullptr) {
    std::vector<fs::directory_entry> entries;
    std::error_code error;
    for (auto it = fs::directory_iterator(dir, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        entries.push_back(*it);
    }
    if (error && unreadable != nullptr) *unreadable = true;
    return entries;
}

constexpr const char* kUnreadableMod = "A FOLDER OF THIS MOD COULD NOT BE READ IN FULL";

// Whether what a mod brings is used: it is on, and it is no .luma with a problem (such a mod is used for nothing; another
// kind's problem says what of it can't work, and the rest does).
bool in_use(const ModInfo& mod) noexcept {
    return mod.enabled && (!mod.package || mod.problem.empty());
}

// A child of `dir` named `name` whatever its case (Riivolution assumes an SD card's case-insensitive names).
std::optional<fs::path> child_any_case(const fs::path& dir, std::string_view name, bool want_directory) {
    std::error_code error;
    const fs::path exact = dir / from_utf8(name);
    if (fs::exists(exact, error) && fs::is_directory(exact, error) == want_directory) return exact;
    for (const auto& entry : entries_of(dir)) {
        if (same_name(utf8_name(entry.path()), name) && entry.is_directory(error) == want_directory) return entry.path();
    }
    return std::nullopt;
}

struct FilePatch {
    std::string disc, external;
    bool resize = true, create = false;
    std::uint64_t offset = 0, file_offset = 0, length = 0;
};
struct FolderPatch {
    std::string disc, external;
    bool resize = true, create = false, recursive = true;
    std::uint64_t length = 0;
};
struct SavePatch {
    std::string external;
    bool clone = true;
};
struct MemoryPatch {
    std::uint32_t offset = 0;
    std::vector<std::uint8_t> value;
    bool ocarina = false, search = false;
};
struct Patch {
    std::string id, root;
    std::vector<FilePatch> files;
    std::vector<FolderPatch> folders;
    std::vector<SavePatch> saves;
    std::vector<MemoryPatch> memory;  // patches written for the console's code
};
struct PatchRef {
    std::string id;
    std::map<std::string, std::string> params;
};
struct Choice {
    std::string name;
    std::vector<PatchRef> patches;
};
struct Option {
    std::string id, name;
    std::vector<Choice> choices;
    unsigned selected = 0;
};
struct Section {
    std::string name;
    std::vector<Option> options;
};
struct RiivDisc {
    fs::path xml;
    std::optional<std::string> game, developer;
    std::optional<long long> disc, version;
    std::optional<std::vector<std::string>> regions;
    std::string root;
    std::vector<Section> sections;
    std::vector<Patch> patches;
};

std::map<std::string, std::string> read_params(const XmlNode& node, std::map<std::string, std::string> params = {}) {
    for (const XmlNode& p : node.children) {
        if (p.name == "param") params[p.attribute("name")] = p.attribute("value");
    }
    return params;
}

std::vector<std::uint8_t> hex_bytes(std::string_view s) {
    if (s.starts_with("0x") || s.starts_with("0X")) s.remove_prefix(2);
    if (s.size() % 2u != 0u) return {};
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < s.size(); i += 2) {
        const auto digit = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int hi = digit(s[i]);
        const int lo = digit(s[i + 1]);
        if (hi < 0 || lo < 0) return {};
        out.push_back(static_cast<std::uint8_t>(hi << 4 | lo));
    }
    return out;
}

std::optional<RiivDisc> parse_riivolution(const fs::path& xml, std::string* error) {
    std::optional<XmlNode> doc = parse_xml(read_text(xml), error);
    if (!doc) return std::nullopt;
    if (doc->name != "wiidisc") {
        if (error != nullptr) *error = "not a Riivolution patch (no <wiidisc>)";
        return std::nullopt;
    }
    if (doc->attribute_int("version", -1) != 1) {
        if (error != nullptr) *error = "a Riivolution version other than 1";
        return std::nullopt;
    }
    RiivDisc disc;
    disc.xml = xml;
    disc.root = doc->attribute("root");
    if (const XmlNode* id = doc->child("id")) {
        if (id->has_attribute("game")) disc.game = id->attribute("game");
        if (id->has_attribute("developer")) disc.developer = id->attribute("developer");
        if (id->has_attribute("disc")) disc.disc = id->attribute_int("disc", -1);
        if (id->has_attribute("version")) disc.version = id->attribute_int("version", -1);
        std::vector<std::string> regions;
        for (const XmlNode& r : id->children) {
            if (r.name == "region") regions.push_back(r.attribute("type"));
        }
        if (!regions.empty()) disc.regions = std::move(regions);
    }
    if (const XmlNode* options = doc->child("options")) {
        for (const XmlNode& s : options->children) {
            if (s.name != "section") continue;
            Section& section = disc.sections.emplace_back();
            section.name = s.attribute("name");
            for (const XmlNode& o : s.children) {
                if (o.name != "option") continue;
                Option& option = section.options.emplace_back();
                option.id = o.attribute("id");
                option.name = o.attribute("name");
                option.selected = static_cast<unsigned>(o.attribute_uint("default", 0));
                const auto option_params = read_params(o);
                for (const XmlNode& c : o.children) {
                    if (c.name != "choice") continue;
                    Choice& choice = option.choices.emplace_back();
                    choice.name = c.attribute("name");
                    const auto choice_params = read_params(c, option_params);
                    for (const XmlNode& p : c.children) {
                        if (p.name != "patch") continue;
                        choice.patches.push_back({p.attribute("id"), read_params(p, choice_params)});
                    }
                }
            }
        }
        // Macros: an option cloned under another name with other parameters.
        for (const XmlNode& m : options->children) {
            if (m.name != "macros") continue;
            for (Section& section : disc.sections) {
                auto it = std::find_if(section.options.begin(), section.options.end(),
                                       [&](const Option& o) { return o.id == m.attribute("id"); });
                if (it == section.options.end()) continue;
                Option clone = *it;
                clone.name = m.attribute("name");
                for (Choice& c : clone.choices) {
                    for (PatchRef& p : c.patches) p.params = read_params(m, p.params);
                }
                section.options.push_back(std::move(clone));
            }
        }
    }
    for (const XmlNode& p : doc->children) {
        if (p.name != "patch") continue;
        Patch& patch = disc.patches.emplace_back();
        patch.id = p.attribute("id");
        patch.root = p.attribute("root");
        if (patch.root.empty()) patch.root = disc.root;
        for (const XmlNode& n : p.children) {
            if (n.name == "file") {
                FilePatch& f = patch.files.emplace_back();
                f.disc = n.attribute("disc");
                f.external = n.attribute("external");
                f.resize = n.attribute_bool("resize", true);
                f.create = n.attribute_bool("create", false);
                f.offset = n.attribute_uint("offset", 0);
                f.file_offset = n.attribute_uint("fileoffset", 0);
                f.length = n.attribute_uint("length", 0);
            } else if (n.name == "folder") {
                FolderPatch& f = patch.folders.emplace_back();
                f.disc = n.attribute("disc");
                f.external = n.attribute("external");
                f.resize = n.attribute_bool("resize", true);
                f.create = n.attribute_bool("create", false);
                f.recursive = n.attribute_bool("recursive", true);
                f.length = n.attribute_uint("length", 0);
            } else if (n.name == "savegame") {
                patch.saves.push_back({n.attribute("external"), n.attribute_bool("clone", true)});
            } else if (n.name == "memory") {
                MemoryPatch& m = patch.memory.emplace_back();
                m.offset = static_cast<std::uint32_t>(n.attribute_uint("offset", 0));
                m.value = hex_bytes(n.attribute("value"));
                m.ocarina = n.attribute_bool("ocarina", false);
                m.search = n.attribute_bool("search", false);
            }
        }
    }
    return disc;
}

bool valid_for_game(const RiivDisc& d, const std::string& game_id, int revision, int disc_number) {
    if (game_id.size() != 6u) return false;
    // A mod written with one version in mind works on the others: their files are the same.
    if (d.game && !game_id.starts_with(d.game->substr(0, 3))) return false;
    if (d.disc && *d.disc != disc_number) return false;
    if (d.version && *d.version != revision) return false;
    return true;
}

std::string option_key(const Section& s, const Option& o) { return o.id.empty() ? s.name + o.name : o.id; }

// Riivolution's own defaults (riivolution/config/<RMGE>.xml beside the patches).
void apply_config(RiivDisc& d, const fs::path& riivolution_dir, const std::string& game_id) {
    const std::optional<fs::path> config_dir = child_any_case(riivolution_dir, "config", true);
    if (!config_dir) return;
    const std::optional<fs::path> file = child_any_case(*config_dir, game_id.substr(0, 4) + ".xml", false);
    if (!file) return;
    std::optional<XmlNode> doc = parse_xml(read_text(*file), nullptr);
    if (!doc || doc->name != "riivolution" || doc->attribute_int("version", -1) != 2) return;
    for (const XmlNode& o : doc->children) {
        if (o.name != "option") continue;
        for (Section& s : d.sections) {
            for (Option& option : s.options) {
                if (option_key(s, option) == o.attribute("id")) {
                    option.selected = static_cast<unsigned>(o.attribute_uint("default", 0));
                }
            }
        }
    }
}

// The SD card's and the patch's roots of a Riivolution mod, and its external paths.
struct Loader {
    fs::path sd_root;
    fs::path patch_root;

    std::optional<fs::path> resolve(std::string_view relative) const {
        if (relative.find('\\') != std::string_view::npos) return std::nullopt;
        fs::path result = relative.starts_with('/') ? sd_root : patch_root;
        std::size_t depth = 0;
        while (!relative.empty()) {
            while (relative.starts_with('/')) relative.remove_prefix(1);
            if (relative.empty()) break;
            const std::size_t slash = relative.find('/');
            const std::string_view element = relative.substr(0, slash);
            relative = slash == std::string_view::npos ? std::string_view{} : relative.substr(slash + 1);
            if (element == ".") continue;
            if (element == "..") {
                if (depth == 0) return std::nullopt;
                --depth;
                result = result.parent_path();
                continue;
            }
            if (!safe_path_part(element)) return std::nullopt;
            ++depth;
            std::error_code error;
            const fs::path exact = result / from_utf8(element);
            if (fs::exists(exact, error)) {
                result = exact;
                continue;
            }
            bool found = false;
            for (const auto& entry : entries_of(result)) {
                if (same_name(utf8_name(entry.path()), element)) {
                    result = entry.path();
                    found = true;
                    break;
                }
            }
            if (!found) result = exact;
        }
        return result;
    }
};

Loader make_loader(const fs::path& sd_root, const fs::path& xml, const std::string& patch_root) {
    Loader loader{sd_root, xml.parent_path()};
    if (!patch_root.empty()) {
        if (std::optional<fs::path> r = loader.resolve(patch_root)) loader.patch_root = *r;
    }
    return loader;
}

std::string replace_variables(std::string_view s, const std::vector<std::pair<std::string, std::string>>& with) {
    std::string out;
    while (!s.empty()) {
        bool replaced = false;
        for (const auto& [from, to] : with) {
            if (s.starts_with(from)) {
                out += to;
                s.remove_prefix(from.size());
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            out.push_back(s.front());
            s.remove_prefix(1);
        }
    }
    return out;
}

// The selected choices' patches, their placeholders filled.
std::vector<Patch> generate_patches(const RiivDisc& d, const std::string& game_id) {
    std::vector<Patch> active;
    for (const Section& s : d.sections) {
        for (const Option& o : s.options) {
            if (o.selected == 0u || o.selected > o.choices.size()) continue;
            for (const PatchRef& ref : o.choices[o.selected - 1u].patches) {
                const auto it = std::find_if(d.patches.begin(), d.patches.end(), [&](const Patch& p) { return p.id == ref.id; });
                if (it == d.patches.end()) continue;
                std::vector<std::pair<std::string, std::string>> with{{"{$__gameid}", game_id.substr(0, 3)},
                                                                      {"{$__region}", game_id.substr(3, 1)},
                                                                      {"{$__maker}", game_id.substr(4, 2)}};
                for (const auto& [k, v] : ref.params) with.emplace_back("{$" + k + "}", v);
                Patch p = *it;
                p.root = replace_variables(p.root, with);
                for (FilePatch& f : p.files) {
                    f.disc = replace_variables(f.disc, with);
                    f.external = replace_variables(f.external, with);
                }
                for (FolderPatch& f : p.folders) {
                    f.disc = replace_variables(f.disc, with);
                    f.external = replace_variables(f.external, with);
                }
                for (SavePatch& sp : p.saves) sp.external = replace_variables(sp.external, with);
                active.push_back(std::move(p));
            }
        }
    }
    return active;
}

// The disc's top-level folders of every release: a mod folder holding one of them is files in the disc's layout.
constexpr const char* kDiscFolders[] = {"AudioRes", "LayoutData", "MapPartsData", "MovieData", "ObjectData",
                                         "ParticleData", "StageData", "SystemData", "UsEnglish", "UsFrench",
                                         "UsSpanish", "UsPortuguese", "EuEnglish", "EuFrench", "EuGerman",
                                         "EuItalian", "EuSpanish", "EuDutch", "JpJapanese", "KrKorean",
                                         "CnSimpChinese", "TwTradChinese", "HomeButton2"};

struct ModLayout {
    fs::path package;  // luma.json of a converted mod
    fs::path sd_root;           // Riivolution: where riivolution/ is
    fs::path riivolution_dir;
    std::vector<fs::path> xmls;
    fs::path files_root;        // the disc's layout
    fs::path textures;
    fs::path movies;
    fs::path switch_layouts;
    fs::path switch_messages;
    fs::path ost;
    fs::path languages_dir;
    std::vector<fs::path> loose;  // files placed by their names
    bool unreadable = false;      // a folder of the mod ended its listing on an error
};

constexpr const char* kLanguageFolders[] = {"UsEnglish", "UsFrench", "UsSpanish", "UsPortuguese",
                                            "EuEnglish", "EuFrench", "EuGerman", "EuItalian",
                                            "EuSpanish", "EuDutch", "JpJapanese", "KrKorean",
                                            "CnSimpChinese", "TwTradChinese"};

std::optional<std::string> canonical_language(std::string_view name) {
    for (const char* folder : kLanguageFolders) {
        if (same_name(name, folder)) return std::string(folder);
    }
    return std::nullopt;
}

std::vector<std::pair<std::string, fs::path>> switch_extra_files(const ModLayout& layout, std::set<std::string>* languages,
                                                                 bool* unreadable) {
    std::vector<std::pair<std::string, fs::path>> out;
    std::error_code ec;
    if (!layout.switch_layouts.empty()) {
        for (const auto& entry : entries_of(layout.switch_layouts, unreadable)) {
            if (!entry.is_regular_file(ec)) continue;
            const std::string name = utf8_name(entry.path());
            if (lower(galaxy::path_text(entry.path().extension())) != ".arc") continue;
            out.emplace_back("/LayoutData/" + name, entry.path());
        }
    }
    if (!layout.switch_messages.empty()) {
        for (const auto& entry : entries_of(layout.switch_messages, unreadable)) {
            if (!entry.is_directory(ec)) continue;
            const std::optional<std::string> lang = canonical_language(utf8_name(entry.path()));
            if (!lang) continue;
            if (const std::optional<fs::path> msg = child_any_case(entry.path(), "Message.arc", false)) {
                out.emplace_back("/" + *lang + "/MessageData/SwitchMessage.arc", *msg);
            }
        }
    }
    if (!layout.languages_dir.empty()) {
        for (const auto& entry : entries_of(layout.languages_dir, unreadable)) {
            if (!entry.is_directory(ec)) continue;
            const std::optional<std::string> lang = canonical_language(utf8_name(entry.path()));
            if (!lang) continue;
            if (languages != nullptr) languages->insert(*lang);
            std::error_code walk_error;
            for (auto it = fs::recursive_directory_iterator(entry.path(), fs::directory_options::skip_permission_denied, walk_error);
                 !walk_error && it != fs::recursive_directory_iterator(); it.increment(walk_error)) {
                if (!it->is_regular_file(ec)) continue;
                const std::string rel = galaxy::generic_path_text(it->path().lexically_relative(entry.path()));
                out.emplace_back("/" + *lang + "/" + rel, it->path());
            }
            if (walk_error && unreadable != nullptr) *unreadable = true;
        }
    }
    if (!layout.ost.empty()) {
        std::map<std::string, fs::path> left;
        std::set<std::string> right;
        for (const auto& entry : entries_of(layout.ost, unreadable)) {
            if (!entry.is_regular_file(ec)) continue;
            const std::string name = utf8_name(entry.path());
            const std::string low = lower(name);
            if (low.size() > 6 && low.ends_with("_l.ast")) {
                left.emplace(low.substr(0, low.size() - 6u), entry.path());
            } else if (low.size() > 6 && low.ends_with("_r.ast")) {
                right.insert(low.substr(0, low.size() - 6u));
            }
        }
        for (const auto& [stem_low, l_path] : left) {
            if (!right.contains(stem_low)) continue;
            const std::string l_name = utf8_name(l_path);
            const std::string stem = l_name.substr(0, l_name.size() - 6u);
            out.emplace_back("/OST/" + stem + ".ast", l_path);
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

// The language folder a disc path is in ("/UsEnglish/MessageData/Message.arc" -> UsEnglish), else empty.
std::string language_of(std::string_view disc_path) {
    while (disc_path.starts_with('/')) disc_path.remove_prefix(1);
    const std::string_view first = disc_path.substr(0, disc_path.find('/'));
    for (const char* folder : kLanguageFolders) {
        if (same_name(first, folder)) return folder;
    }
    return {};
}

// A video the movie player opens for one of the game's movies (movie_playback.cpp find), not the game's own .thp.
bool plays_as_movie(const std::string& path) {
    const std::string name = lower(path);
    for (const char* ending : {".nmov", ".mp4", ".m4v", ".mov", ".mkv", ".webm", ".avi", ".wmv"}) {
        if (name.ends_with(ending)) return true;
    }
    return false;
}

// Notes beside a mod's files: never placed on the disc.
bool mod_note(const fs::path& file) {
    const std::string extension = lower(galaxy::path_text(file.extension()));
    // The disc has no .png and no .dds: such a file is a picture of the mod or of its texture pack.
    for (const char* known : {".txt", ".md", ".pdf", ".url", ".htm", ".html", ".rtf", ".png", ".dds", ".jpg", ".jpeg",
                              ".webp", ".gif", ".nfo", ".xml", ".ini", ".db", ".zip", ".7z", ".rar"}) {
        if (extension == known) return true;
    }
    return lower(utf8_name(file)) == "manifest.json";  // a texture pack's (read_pack)
}

// A folder the game has at its root, or one language's.
bool is_disc_folder(std::string_view name) {
    const std::string wanted = lower(name);
    for (const char* folder : kDiscFolders) {
        if (lower(folder) == wanted) return true;
    }
    for (const char* folder : kLanguageFolders) {
        if (lower(folder) == wanted) return true;
    }
    return false;
}

bool has_disc_folder(const fs::path& dir) {
    for (const char* folder : kDiscFolders) {
        if (child_any_case(dir, folder, true)) return true;
    }
    return false;
}

// Whether `dir` holds files for the disc in the disc's folders. Pictures and notes alone are none: a texture pack is often
// sorted into folders of the disc's names (LayoutData/Buttons/tex1_...png).
bool holds_disc_files(const fs::path& dir) {
    if (!has_disc_folder(dir)) return false;
    bool pictures = false;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code kind;
        if (it->is_directory(kind)) {
            if (utf8_name(it->path()) == ".dolphin") it.disable_recursion_pending();  // a converted pack's own files
            continue;
        }
        if (!it->is_regular_file(kind)) continue;
        if (!mod_note(it->path())) return true;
        const std::string extension = lower(utf8_name(it->path().extension()));
        pictures = pictures || extension == ".png" || extension == ".dds";
    }
    return !pictures;
}

// Every file below `dir`, as paths relative to it ("/StageData/A.arc", lower case).
void list_files(const fs::path& dir, const std::string& prefix, std::set<std::string>& out) {
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        if (!it->is_regular_file(error)) continue;
        // The whole path, not its last name (A-19): Message.arc of two languages is two files.
        const std::string relative = lower(generic_path_text(it->path().lexically_relative(dir)));
        out.insert(prefix + "/" + relative);
    }
}

// A pack's texture file (texture_pack.h): its name's key and its folder in the pack; nullopt for anything else (a
// Dolphin pack's tex1_ file, a custom lower level, not an image).
struct PackFile {
    std::uint64_t key = 0;
    std::string folder;
    fs::path path;
};
std::optional<PackFile> pack_file(const fs::path& file, const fs::path& root) {
    const std::string extension = lower(utf8_name(file.extension()));
    if (extension != ".png" && extension != ".dds") return std::nullopt;
    PackFile out;
    out.path = file;
    out.folder = galaxy::path_text(file.parent_path().lexically_relative(root));
    const std::optional<galaxy::textures::PackFileName> name =
        galaxy::textures::parse_pack_file(out.folder, utf8_name(file.stem()));
    if (!name || name->level != 0u) return std::nullopt;
    out.key = galaxy::textures::pack_file_key(*name);
    return out;
}

// Each texture file of a pack folder, its converted Dolphin files (.dolphin/) left out.
template <typename Visit>
void each_pack_file(const fs::path& dir, Visit&& visit) {
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code kind;
        if (it->is_directory(kind)) {
            if (utf8_name(it->path()) == ".dolphin") it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(kind)) continue;
        if (const std::optional<PackFile> file = pack_file(it->path(), dir)) visit(*file);
    }
}

// The texture names of a pack folder, by key (mip levels left out).
void list_textures(const fs::path& dir, std::set<std::string>& out) {
    each_pack_file(dir, [&out](const PackFile& file) {
        char key[17]{};
        std::snprintf(key, sizeof(key), "%016llx", static_cast<unsigned long long>(file.key));
        out.insert(key);
    });
}

// A Dolphin pack in `textures` converted to the game's names, once (dolphin_pack.h): needs the game's names.
void convert_dolphin_textures(const fs::path& textures, const std::string& id) {
    std::error_code kept_error;
    const bool converted = fs::is_directory(textures / ".dolphin", kept_error);
    if (!converted && !galaxy::textures::has_dolphin_files(textures)) return;
    if (!galaxy::textures::wait_for_index()) {
        std::fprintf(stderr, "[mods] %s: a Dolphin texture pack; the game's texture names are not known yet, so it stays as it is\n",
                     id.c_str());
        return;
    }
    // One reading at a time: an import's and the page's own may meet the same new pack.
    static std::mutex converting;
    const std::lock_guard<std::mutex> lock(converting);
    if (!galaxy::textures::dolphin_pack_waits(textures, galaxy::textures::names())) return;
    const galaxy::textures::DolphinConversion done = galaxy::textures::convert_dolphin_pack(textures, galaxy::textures::names());
    std::fprintf(stderr, "[mods] %s: Dolphin pack converted: %llu files, %llu textures named, %llu taken, %zu for none of "
                         "the game's textures, %zu failed\n",
                 id.c_str(), static_cast<unsigned long long>(done.files), static_cast<unsigned long long>(done.textures),
                 static_cast<unsigned long long>(done.taken), done.unmatched.size(), done.failed.size());
    for (const std::string& file : done.failed) std::fprintf(stderr, "[mods] %s: not converted: %s\n", id.c_str(), file.c_str());
}

// A texture pack without a textures/ folder, within a few folders of `dir`: a tex1_ file, any .dds, a game folder (RMGE01,
// RMG) or a converted pack's .dolphin/ folder.
bool has_pack_textures(const fs::path& dir) {
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        if (it.depth() > 8) {
            it.disable_recursion_pending();
            continue;
        }
        const std::string name = lower(utf8_name(it->path()));
        std::error_code kind;
        if (it->is_directory(kind)) {
            if (name == ".dolphin" || name == "rmg" || (name.size() == 6u && name.starts_with("rmg"))) return true;
            continue;
        }
        if (name.ends_with(".dds") || (name.starts_with("tex1_") && name.ends_with(".png"))) return true;
    }
    return false;
}

// A string field of a resource pack's manifest.json ("name": "..."); a small reading, enough for its flat fields.
std::string json_string(const std::string& text, std::string_view field) {
    const std::string key = "\"" + std::string(field) + "\"";
    std::size_t at = text.find(key);
    if (at == std::string::npos) return {};
    at = text.find(':', at + key.size());
    if (at == std::string::npos) return {};
    at = text.find_first_not_of(" \t\r\n[", at + 1u);
    if (at == std::string::npos || text[at] != '"') return {};
    std::string value;
    for (++at; at < text.size() && text[at] != '"'; ++at) {
        if (text[at] == '\\' && at + 1u < text.size()) ++at;
        value.push_back(text[at]);
    }
    return value;
}

void read_pack(ModInfo& mod, const fs::path& textures) {
    auto list = std::make_shared<std::vector<PackTexture>>();
    std::error_code error;
    each_pack_file(textures, [&list, &mod](const PackFile& file) {
        PackTexture texture;
        texture.hash = file.key;
        texture.file = galaxy::generic_path_text(file.path.lexically_relative(mod.path));
        if (const auto named = galaxy::textures::category_of_pack_folder(file.folder)) {
            texture.folder_category = static_cast<std::uint8_t>(*named);
        }
        list->push_back(texture);
    });
    mod.pack_textures = std::move(list);
    mod.pack_unmatched = fs::exists(textures / ".dolphin" / "unmatched.txt", error);
    // A resource pack's manifest, in the mod or one folder down.
    std::vector<fs::path> places{mod.path, textures};
    for (const auto& entry : entries_of(mod.path)) {
        if (entry.is_directory(error)) places.push_back(entry.path());
    }
    for (const fs::path& place : places) {
        const std::optional<fs::path> manifest = child_any_case(place, "manifest.json", false);
        if (!manifest) continue;
        const std::string text = read_text(*manifest);
        mod.pack_title = json_string(text, "name");
        mod.pack_author = json_string(text, "authors");
        mod.pack_description = json_string(text, "description");
        break;
    }
}

// The language folder played (the host says; UsEnglish until it does), under s_played_lock.
std::mutex s_played_lock;
std::string s_played_language = "UsEnglish";

// The option a .luma's author may offer: its saves or the player's.
constexpr const char* kSavesOption = "nebula-saves";

// The family of saves a .luma plays on, as things stand; empty: the player's normal saves.
std::string own_saves_tag(const ModInfo& mod) {
    // A pack that plays from its own saves: every member on its saves (<mods>/.saves/packs/<pack-id>).
    if (mod.pack_saves_own) return "packs/" + mod.pack_id;
    if (!mod.luma || mod.luma->save_mode == luma::SaveMode::Shared) return {};
    for (const ModOption& option : mod.options) {
        if (option.key == kSavesOption && option.selected == 2u) return {};
    }
    return mod.luma->save_tag;
}

// The length of a digest stored before v2 (64-bit FNV-1a in hex). SHA-256's is 64.
constexpr std::size_t kOldDigest = 16u;

std::string scan_code_hash(const fs::path& library);

// A mod's libraries for this device as they are, each with the files beside it (code_hash): changed files ask the
// player again.
std::string plugin_token(const fs::path& mod, const luma::Manifest& manifest) {
    Sha256 hash;
    bool any = false;
    for (const luma::Plugin& plugin : manifest.plugins) {
        const auto binary = plugin.binaries.find(std::string(luma::plugin_target()));
        if (binary == plugin.binaries.end()) continue;
        const std::string code = scan_code_hash(mod / fs::path(from_utf8(binary->second)));
        hash.part(code.empty() ? std::string_view("unreadable") : std::string_view(code));
        any = true;
    }
    return any ? hash.hex() : std::string();
}

// The token as it was stored before v2 (old_code_hash).
std::string old_plugin_token(const fs::path& mod, const luma::Manifest& manifest) {
    std::uint64_t hash = 14695981039346656037ull;
    bool any = false;
    for (const luma::Plugin& plugin : manifest.plugins) {
        const auto binary = plugin.binaries.find(std::string(luma::plugin_target()));
        if (binary == plugin.binaries.end()) continue;
        const std::string code = old_code_hash(mod / fs::path(from_utf8(binary->second)));
        for (const char c : code.empty() ? std::string("unreadable") : code) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        any = true;
    }
    if (!any) return {};
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

// What a .luma's layers are used under, as things stand.
// The mods on, for a layer's `when`, as the plan goes through them.
std::vector<std::string> g_mods_on;

bool has_code_layer(const luma::Manifest& manifest) {
    return std::any_of(manifest.layers.begin(), manifest.layers.end(), [](const luma::Layer& layer) { return layer.when.code; });
}

// Whether the mod's code may run on this system. A dev mod's code runs unasked (code_plan), so its layers are used too.
bool code_runs_here(const ModInfo& mod) {
    return (mod.code_allowed || dev_mod(mod.id)) && mod.luma && std::any_of(mod.luma->plugins.begin(), mod.luma->plugins.end(), [](const luma::Plugin& plugin) {
               return plugin.binaries.count(std::string(luma::plugin_target())) != 0u;
           });
}

luma::Situation situation_of(const ModInfo& mod, const std::string& game_id, const std::string& language) {
    luma::Situation situation;
    // Only a mod with a code layer reads the record: the others cost nothing.
    if (mod.luma && has_code_layer(*mod.luma)) {
        const CodeLayers record = code_layers_record();
        if (const auto chosen = record.find(mod.id); chosen != record.end()) situation.code_layers = chosen->second;
    }
    situation.mods = g_mods_on;
    situation.region = game_id;
    situation.version = game_id.size() >= 4u ? game_id.substr(3, 1) : std::string("E");
    situation.language = language;
    situation.platform = std::string(luma::plugin_target());
    situation.code = code_runs_here(mod);
    for (const ModOption& option : mod.options) {
        if (option.kind == "number" || option.kind == "color" || option.kind == "mii") {
            situation.options[option.key] = option.text;  // number_text's, as a layer's `when` writes a number
            continue;
        }
        if (option.kind == "button") continue;  // it has no value
        situation.options[option.key] =
            option.selected != 0u && option.selected <= option.choice_ids.size() ? option.choice_ids[option.selected - 1u] : std::string("off");
    }
    return situation;
}

std::mutex g_resets_lock;
std::vector<OptionReset> g_resets;

// A number option's kept value that is not one of its values: one record a mod, option and kept value this session.
// Each .luma picture whose texture name the game has none of, said once a run (mod, file), and what says them in the
// mod log (set_unknown_texture_said).
std::mutex g_unknown_lock;
std::set<std::pair<std::string, std::string>> g_unknown;
void (*g_unknown_said)(const std::string& mod_id, const std::string& file) = nullptr;

void unknown_texture_once(const std::string& mod_id, const std::string& file) {
    void (*said)(const std::string&, const std::string&) = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_unknown_lock);
        if (!g_unknown.emplace(mod_id, file).second) return;
        said = g_unknown_said;
    }
    std::fprintf(stderr, "[mods] %s: %s is left out: the game has no texture of that name\n", mod_id.c_str(), file.c_str());
    if (said != nullptr) said(mod_id, file);
}

void number_reset_once(const std::string& mod_id, const luma::Option& entry, const std::string& kept) {
    const std::lock_guard<std::mutex> lock(g_resets_lock);
    for (const OptionReset& reset : g_resets) {
        if (reset.mod_id == mod_id && reset.key == entry.id && reset.kept == kept) return;
    }
    g_resets.push_back({mod_id, entry.id, kept, entry.fallback});
    std::fprintf(stderr, "[mods] %s: the value kept for its option %s (%s) is not one of its values; it reads %s\n", mod_id.c_str(),
                 entry.id.c_str(), kept.c_str(), entry.fallback.c_str());
}

ModLayout layout_of(const fs::path& mod) {
    ModLayout layout;
    std::error_code error;
    if (std::optional<fs::path> manifest = child_any_case(mod, "luma.json", false)) {
        // A .luma: its layers say where everything is.
        layout.package = *manifest;
        return layout;
    }
    // riivolution/ in the mod, or one folder down (an archive's own top folder).
    std::vector<fs::path> roots{mod};
    for (const auto& entry : entries_of(mod, &layout.unreadable)) {
        if (entry.is_directory(error) && utf8_name(entry.path()) != ".dolphin") roots.push_back(entry.path());
    }
    for (const fs::path& root : roots) {
        if (std::optional<fs::path> riiv = child_any_case(root, "riivolution", true)) {
            layout.sd_root = root;
            layout.riivolution_dir = *riiv;
            for (const auto& entry : entries_of(*riiv, &layout.unreadable)) {
                if (entry.is_regular_file(error) && lower(galaxy::path_text(entry.path().extension())) == ".xml") {
                    layout.xmls.push_back(entry.path());
                }
            }
            std::sort(layout.xmls.begin(), layout.xmls.end());
            break;
        }
    }
    if (std::optional<fs::path> files = child_any_case(mod, "files", true)) {
        layout.files_root = *files;
    } else if (holds_disc_files(mod)) {
        layout.files_root = mod;
    } else if (layout.xmls.empty()) {
        // The disc's folders one folder down (an archive's own top folder): that folder, when only one has them. Never a
        // converted Dolphin pack's own files (.dolphin/) or Switch extra staging folders, whatever their subfolders are.
        std::vector<fs::path> with;
        for (const auto& entry : entries_of(mod, &layout.unreadable)) {
            if (!entry.is_directory(error)) continue;
            const std::string low_dir = lower(utf8_name(entry.path()));
            if (low_dir != ".dolphin" && low_dir != "switch_layouts" && low_dir != "switch_messages" &&
                low_dir != "ost" && low_dir != "languages" && holds_disc_files(entry.path())) {
                with.push_back(entry.path());
            }
        }
        if (with.size() == 1u) layout.files_root = with.front();
    }
    if (std::optional<fs::path> textures = child_any_case(mod, "textures", true)) layout.textures = *textures;
    if (std::optional<fs::path> movies = child_any_case(mod, "movies", true)) layout.movies = *movies;
    if (std::optional<fs::path> sw_layouts = child_any_case(mod, "switch_layouts", true)) layout.switch_layouts = *sw_layouts;
    if (std::optional<fs::path> sw_messages = child_any_case(mod, "switch_messages", true)) layout.switch_messages = *sw_messages;
    if (std::optional<fs::path> ost = child_any_case(mod, "ost", true)) layout.ost = *ost;
    if (std::optional<fs::path> languages_dir = child_any_case(mod, "languages", true)) layout.languages_dir = *languages_dir;
    if (layout.xmls.empty() && layout.files_root.empty()) {
        // Loose files beside nothing else: each goes where the disc has a file of its name.
        for (const auto& entry : entries_of(mod, &layout.unreadable)) {
            if (entry.is_regular_file(error) && !mod_note(entry.path()) &&
                !lower(utf8_name(entry.path())).starts_with("tex1_")) {
                layout.loose.push_back(entry.path());
            }
        }
        std::sort(layout.loose.begin(), layout.loose.end());
        // A texture pack without a textures/ folder (its RMGE01 or RMG folder, or its files themselves), alone or with loose
        // files beside it.
        if (layout.textures.empty() && has_pack_textures(mod)) layout.textures = mod;
    }
    return layout;
}

struct SavedMod {
    std::uint32_t categories_off = 0;
    bool enabled = true;
    bool has_enabled = false;  // the player chose (a pack's member without one follows the pack's default)
    unsigned order = 0;
    bool has_order = false;
    bool own_text = true;
    std::map<std::string, unsigned> options;
    std::map<std::string, std::string> choice_ids;  // a .luma's choices, by option
    std::map<std::string, std::string> texts;       // a .luma's text options, by option (text.<key>=<value>)
    std::string code_ok;  // the libraries the player allowed
    std::string code_no;  // the libraries the player said Not now to
    bool install_ask_never = false;  // install.ask=no
    std::map<std::string, PermissionAnswer> permissions;  // permission.<name>=yes|no <digest>
};

std::string escape_key(std::string_view s) {
    std::string out;
    for (const char c : s) {
        if (c == '%' || c == '=' || c == '\n' || c == '\r' || c == '[' || c == ']') {
            static constexpr char kHex[] = "0123456789ABCDEF";
            out.push_back('%');
            out.push_back(kHex[(static_cast<unsigned char>(c) >> 4) & 15]);
            out.push_back(kHex[static_cast<unsigned char>(c) & 15]);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string unescape_key(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const std::vector<std::uint8_t> b = hex_bytes(s.substr(i + 1, 2));
            if (b.size() == 1u) {
                out.push_back(static_cast<char>(b[0]));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

struct Settings {
    fs::path store;
    std::mutex mutex;
    fs::path folder;
    fs::path file;
    std::string game_id;
};

void start_texture_sorting();

Settings& settings() {
    static Settings s;
    return s;
}

// Official Dev Mode's folder for the mods' own saves (set_mod_saves_folder); empty: beside the mods.
fs::path s_mod_saves_folder;
// Official Dev Mode's mandatory mods' folders (set_mandatory_mods), in their order; set once at launch.
std::vector<fs::path> s_mandatory_folders;
std::vector<std::string> s_mandatory_ids;

// Where a family's saves are kept: beside the mods and not in one, so updating or removing a mod keeps them.
fs::path saves_of(const std::string& tag) {
    if (!s_mod_saves_folder.empty()) return s_mod_saves_folder / from_utf8(tag);
    Settings& s = settings();
    const std::lock_guard<std::mutex> lock(s.mutex);
    return s.folder / ".saves" / from_utf8(tag);
}

struct Session {
    std::mutex mutex;
    SessionMods mods;
    std::map<std::string, std::string, std::less<>> dev_manifests;  // by dev mod id: its luma.json's text
};
std::atomic<std::uint64_t> g_mods_disk_generation{0};

void start_texture_sorting() {
    Settings& s = settings();
    const std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.store.empty() && !s.file.empty()) {
        galaxy::textures::start_index(s.store);
    }
}

Session& session() {
    static Session s;
    return s;
}

std::atomic<bool (*)(std::string_view)> g_options_watched{nullptr};

// Whether a layer's `when` asks for this option's value, in any of its parts.
bool when_names_option(const luma::When& when, const std::string& key) {
    const auto names = [&key](const luma::When& one) { return when_names_option(one, key); };
    return when.options.contains(key) || std::any_of(when.not_any.begin(), when.not_any.end(), names) ||
           std::any_of(when.any_of.begin(), when.any_of.end(), names);
}

// The mods whose code may run here and does not watch its options: it may have read one only at its start.
std::set<std::string, std::less<>> option_readers(std::span<const ModInfo> mods) {
    bool (*const watched)(std::string_view) = g_options_watched.load(std::memory_order_acquire);
    std::set<std::string, std::less<>> readers;
    for (const ModInfo& m : mods) {
        if (!m.enabled || !m.luma || m.luma->options.empty() || !code_runs_here(m)) continue;
        if (watched == nullptr || !watched(m.id)) readers.insert(m.id);
    }
    return readers;
}

// Whether a changed option waits for a restart. The options of a .luma's own list apply at once, unless they choose a
// layer or the mod's code reads them unwatched; the others (Riivolution's, and the choice of the saves) always wait.
bool option_waits(const ModInfo& mod, const ModOption& option, const std::set<std::string, std::less<>>& readers) {
    // A color, mii or button option chooses no layer: the mod reads it, and it applies at once.
    if (option.kind == "color" || option.kind == "mii" || option.kind == "button") return false;
    if (!mod.luma || std::none_of(mod.luma->options.begin(), mod.luma->options.end(),
                                  [&option](const luma::Option& entry) { return entry.id == option.key; })) {
        return true;
    }
    // A mod with a code layer chooses it from its options once, at its start (code_layers).
    return readers.contains(mod.id) || has_code_layer(*mod.luma) || std::any_of(mod.luma->layers.begin(), mod.luma->layers.end(), [&option](const luma::Layer& layer) {
               return when_names_option(layer.when, option.key);
           });
}

// What a restart would change: the enabled mods, their order, their choices and whether their code may run.
std::string mods_signature(std::span<const ModInfo> mods, const std::set<std::string, std::less<>>& readers) {
    std::vector<const ModInfo*> sorted;
    for (const ModInfo& m : mods) sorted.push_back(&m);
    std::stable_sort(sorted.begin(), sorted.end(), [](const ModInfo* a, const ModInfo* b) { return a->order < b->order; });
    std::string out;
    for (const ModInfo* m : sorted) {
        if (!m->enabled || !changes_game_files(*m)) continue;
        out += m->id + (m->own_text ? "" : " text=game") + (m->code_allowed ? " code" : "") + '\n';
        for (const ModOption& o : m->options) {
            if (!option_waits(*m, o, readers)) continue;
            out += o.key + '=' + (o.kind == "number" || o.kind == "text" ? o.text : std::to_string(o.selected)) + '\n';
        }
    }
    return out;
}

std::map<std::string, SavedMod> saved_of(const std::string& text) {
    std::map<std::string, SavedMod> saved;
    std::istringstream in(text);
    std::string line;
    SavedMod* current = nullptr;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            current = &saved[unescape_key(std::string_view(line).substr(1, line.size() - 2))];
            continue;
        }
        const std::size_t eq = line.find('=');
        if (current == nullptr || eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "enabled") {
            current->enabled = value == "1";
            current->has_enabled = true;
        } else if (key == "order") {
            current->order = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
            current->has_order = true;
        } else if (key == "text") {
            current->own_text = value != "game";
        } else if (key == "textures_off") {
            current->categories_off = static_cast<std::uint32_t>(std::strtoul(value.c_str(), nullptr, 10));
        } else if (key == "code_ok") {
            current->code_ok = value;
        } else if (key == "code_no") {
            current->code_no = value;
        } else if (key == "install.ask") {
            current->install_ask_never = value == "no";
        } else if (key.starts_with("permission.")) {
            // "yes <digest>" or "no <digest>"; anything else is not an answer, so the player is asked again.
            const std::size_t space = value.find(' ');
            const std::string said = value.substr(0, space);
            if (space != std::string::npos && (said == "yes" || said == "no") && space + 1u < value.size()) {
                current->permissions[unescape_key(std::string_view(key).substr(11))] = {said == "yes", value.substr(space + 1u)};
            }
        } else if (key.starts_with("choice.")) {
            current->choice_ids[unescape_key(std::string_view(key).substr(7))] = value;
        } else if (key.starts_with("text.")) {
            current->texts[unescape_key(std::string_view(key).substr(5))] = unescape_key(value);
        } else if (key.starts_with("option.")) {
            current->options[unescape_key(std::string_view(key).substr(7))] =
                static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
        }
    }
    return saved;
}

// The saved choices that are of no option in `options`, as mods.ini lines.
std::string choices_not_given(const SavedMod& saved, const std::vector<ModOption>& options) {
    const auto given = [&options](const std::string& key) {
        return std::any_of(options.begin(), options.end(), [&key](const ModOption& o) { return o.key == key; });
    };
    std::ostringstream out;
    for (const auto& [key, value] : saved.texts) {
        if (!given(key)) out << "text." << escape_key(key) << '=' << escape_key(value) << '\n';
    }
    for (const auto& [key, number] : saved.options) {
        if (!given(key)) out << "option." << escape_key(key) << '=' << number << '\n';
    }
    for (const auto& [key, id] : saved.choice_ids) {
        if (!given(key)) out << "choice." << escape_key(key) << '=' << id << '\n';
    }
    return out.str();
}

std::map<std::string, SavedMod> read_saved(const fs::path& file) { return saved_of(settings_file_text(file).value_or(std::string())); }

// The region a choice's name stands for ('E', 'P', 'J', 'K'), else 0: NTSC/USA, PAL/EUR, JP/NTSC-J, KOR.
char choice_region(std::string_view name) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : lower(name)) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            word.push_back(c);
        } else if (!word.empty()) {
            words.push_back(std::move(word));
            word.clear();
        }
    }
    if (!word.empty()) words.push_back(std::move(word));
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string& w = words[i];
        const std::string next = i + 1u < words.size() ? words[i + 1u] : std::string();
        if (w == "ntscj" || (w == "ntsc" && next == "j") || w == "jp" || w == "jpn" || w == "japan" || w == "jap") {
            return 'J';
        }
        if (w == "ntscu" || w == "ntsc" || w == "usa" || w == "us" || w == "na" || w == "america" || w == "americas") {
            return 'E';
        }
        if (w == "pal" || w == "eur" || w == "eu" || w == "europe" || w == "uk") return 'P';
        if (w == "kor" || w == "korea" || w == "kr" || w == "ntsck") return 'K';
    }
    return 0;
}

// An option whose every choice names a region: the choice for this disc (1-based), else 0.
unsigned region_choice(const Option& o, const std::string& game_id) {
    if (o.choices.size() < 2u || game_id.size() < 4u) return 0u;
    unsigned match = 0u;
    for (std::size_t i = 0; i < o.choices.size(); ++i) {
        const char region = choice_region(o.choices[i].name);
        if (region == 0) return 0u;
        if (region == game_id[3] && match == 0u) match = static_cast<unsigned>(i + 1u);
    }
    return match;
}

// A mod's Riivolution discs with its choices (saved, else its config's, else its XML's defaults).
std::vector<RiivDisc> mod_discs(const ModLayout& layout, const SavedMod* saved, const std::string& game_id,
                                std::string* problem) {
    std::vector<RiivDisc> discs;
    unsigned other_game = 0;
    std::string other_game_id;
    for (const fs::path& xml : layout.xmls) {
        std::string error;
        std::optional<RiivDisc> d = parse_riivolution(xml, &error);
        if (!d) {
            if (problem != nullptr && problem->empty()) *problem = utf8_name(xml) + ": " + error;
            continue;
        }
        if (!game_id.empty() && !valid_for_game(*d, game_id, -1, -1)) {
            ++other_game;
            if (d->game) other_game_id = *d->game;
            continue;
        }
        apply_config(*d, layout.riivolution_dir, game_id.empty() ? std::string("RMGE01") : game_id);
        std::size_t option_count = 0;
        for (const Section& s : d->sections) option_count += s.options.size();
        for (Section& s : d->sections) {
            for (Option& o : s.options) {
                const auto it = saved != nullptr ? saved->options.find(option_key(s, o)) : std::map<std::string, unsigned>::const_iterator{};
                if (saved != nullptr && it != saved->options.end()) {
                    o.selected = std::min<unsigned>(it->second, static_cast<unsigned>(o.choices.size()));
                } else if (const unsigned region = region_choice(o, game_id.empty() ? std::string("RMGE01") : game_id);
                           region != 0u) {
                    // Never chosen: a region option takes this disc's region (another region's code patches would
                    // not fit this disc).
                    o.selected = region;
                } else if (option_count == 1u && o.choices.size() == 1u && o.selected == 0u) {
                    // Never chosen: a mod's only option with one choice ("Enabled") is its own switch, which the
                    // mod's ON already is (several such options are extras, off as their mod made them).
                    o.selected = 1u;
                }
            }
        }
        discs.push_back(std::move(*d));
    }
    if (discs.empty() && other_game != 0u && problem != nullptr && problem->empty()) {
        *problem = other_game_id.starts_with("SB4")   ? "THIS MOD IS FOR SUPER MARIO GALAXY 2"
                   : other_game_id.starts_with("RMG") ? "THIS MOD IS FOR ANOTHER VERSION OF THE GAME"
                                                      : "THIS MOD IS FOR ANOTHER GAME";
    }
    return discs;
}

}  // namespace

std::vector<ModInfo> merge_rescan(const std::vector<ModInfo>& drafted, const std::vector<ModInfo>& fresh) {
    std::vector<ModInfo> merged;
    merged.reserve(fresh.size());
    for (const ModInfo& draft : drafted) {
        const auto it = std::find_if(fresh.begin(), fresh.end(), [&](const ModInfo& m) { return m.id == draft.id; });
        if (it == fresh.end()) continue;
        ModInfo mod = *it;
        mod.enabled = draft.enabled;
        mod.own_text = draft.own_text;
        mod.install_ask_never = draft.install_ask_never;
        mod.categories_off = draft.categories_off;
        // The draft's choices by what they are, not where they stood: an update may move options and choices.
        for (ModOption& option : mod.options) {
            const auto was = std::find_if(draft.options.begin(), draft.options.end(), [&](const ModOption& o) { return o.key == option.key; });
            if (was == draft.options.end() || was->kind != option.kind) continue;
            option.text = was->text;
            const std::vector<std::string>& names = option.choice_ids.empty() ? option.choices : option.choice_ids;
            const std::vector<std::string>& were = was->choice_ids.empty() ? was->choices : was->choice_ids;
            if (names == were) {
                option.selected = was->selected;
                continue;
            }
            if (was->selected == 0u) {  // Off
                if (!option.must_choose) option.selected = 0u;
            } else if (was->selected <= were.size()) {
                const auto now = std::find(names.begin(), names.end(), were[was->selected - 1u]);
                if (now != names.end()) option.selected = static_cast<unsigned>(now - names.begin()) + 1u;
            }
        }
        merged.push_back(std::move(mod));
    }
    // The new ones on go on top, one after another in the scan's order (each at the very top would turn them round).
    std::size_t top = 0;
    for (const ModInfo& mod : fresh) {
        if (std::any_of(merged.begin(), merged.end(), [&](const ModInfo& m) { return m.id == mod.id; })) continue;
        if (mod.enabled) {
            merged.insert(merged.begin() + static_cast<std::ptrdiff_t>(top++), mod);
        } else {
            merged.push_back(mod);
        }
    }
    std::stable_partition(merged.begin(), merged.end(), [](const ModInfo& m) { return m.enabled; });
    for (std::size_t i = 0; i < merged.size(); ++i) merged[i].order = static_cast<unsigned>(i + 1u);
    return merged;
}

std::string change_kinds(const ModInfo& mod) {
    const bool files = mod.files || mod.loose || (mod.changes != nullptr && !mod.changes->paths.empty());
    // What it sets, by its keys (luma::setting_keys, merge_keys): a message's lines and flows are its text, a table's
    // rows and cells (and patches by key) its tables, the rest its settings.
    bool settings = false;
    bool text = false;
    bool tables = mod.luma_patches;
    if (mod.changes != nullptr) {
        for (const std::string& key : mod.changes->settings) {
            if (key.starts_with("line\t") || key.starts_with("flow\t")) {
                text = true;
            } else if (key.starts_with("row\t") || key.starts_with("cell\t")) {
                tables = true;
            } else {
                settings = true;
            }
        }
    }
    std::string kinds;
    for (const auto& [on, name] : {std::pair{mod.riivolution, "RIIVOLUTION"}, std::pair{files, "FILES"},
                                   std::pair{settings, "SETTINGS"}, std::pair{text, "TEXT"}, std::pair{tables, "TABLES"},
                                   std::pair{mod.textures, "TEXTURES"}, std::pair{mod.movies, "MOVIES"},
                                   std::pair{!mod.code_token.empty(), "CODE"}}) {
        if (on) kinds += kinds.empty() ? name : std::string(", ") + name;
    }
    return kinds;
}

namespace {

// The files of a library's folder, in order; empty when it cannot be read.
std::vector<fs::path> code_files(const fs::path& library) {
    std::error_code error;
    std::vector<fs::path> files;
    for (auto it = fs::directory_iterator(library.parent_path(), error); !error && it != fs::directory_iterator(); it.increment(error)) {
        std::error_code status_error;
        if (it->is_regular_file(status_error)) files.push_back(it->path());
    }
    if (error) return {};
    std::sort(files.begin(), files.end());
    return files;
}

}  // namespace

std::string file_hash(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    Sha256 hash;
    char buffer[65536];
    while (in.read(buffer, sizeof(buffer)) || in.gcount() > 0) hash.update(buffer, static_cast<std::size_t>(in.gcount()));
    return in.bad() ? std::string() : hash.hex();
}

std::string code_hash(const fs::path& library) {
    const std::vector<fs::path> files = code_files(library);
    if (files.empty()) return {};
    Sha256 hash;
    for (const fs::path& file : files) {
        hash.part(utf8_name(file));
        const std::string content = file_hash(file);
        if (content.empty()) return {};
        hash.part(content);
    }
    return hash.hex();
}

namespace {

// The scans' code hashes (A-37): a start scans the mods more than once (the game module's choice, then the host), and
// each scan hashed every mod's code again. A hash is kept for this process beside each file's size and time; a file
// added, removed or written since is hashed again. The check before a library loads (mod_plugins.cpp) always hashes.
using CodeStamps = std::vector<std::tuple<fs::path, std::uintmax_t, fs::file_time_type>>;
struct KeptCode {
    CodeStamps stamps;
    std::string hash;
};
std::mutex g_kept_code_lock;
std::map<fs::path, KeptCode> g_kept_code;

std::string scan_code_hash(const fs::path& library) {
    CodeStamps stamps;
    for (const fs::path& file : code_files(library)) {
        std::error_code error;
        const std::uintmax_t size = fs::file_size(file, error);
        const fs::file_time_type time = error ? fs::file_time_type{} : fs::last_write_time(file, error);
        if (error) return code_hash(library);
        stamps.emplace_back(file, size, time);
    }
    if (stamps.empty()) return {};
    {
        const std::lock_guard<std::mutex> hold(g_kept_code_lock);
        const auto kept = g_kept_code.find(library);
        if (kept != g_kept_code.end() && kept->second.stamps == stamps) return kept->second.hash;
    }
    // Stamped before the hash: a file written during it is stamped as before and hashed again at the next scan.
    std::string hash = code_hash(library);
    const std::lock_guard<std::mutex> hold(g_kept_code_lock);
    if (hash.empty()) {
        g_kept_code.erase(library);
    } else {
        g_kept_code[library] = {std::move(stamps), hash};
    }
    return hash;
}

}  // namespace

std::string old_code_hash(const fs::path& library) {
    const std::vector<fs::path> files = code_files(library);
    if (files.empty()) return {};
    std::uint64_t hash = 14695981039346656037ull;
    const auto add = [&hash](const char* bytes, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) hash = (hash ^ static_cast<unsigned char>(bytes[i])) * 1099511628211ull;
    };
    for (const fs::path& file : files) {
        const std::string name = utf8_name(file);
        add(name.c_str(), name.size() + 1u);
        std::ifstream in(file, std::ios::binary);
        if (!in) return {};
        char buffer[65536];
        while (in.read(buffer, sizeof(buffer)) || in.gcount() > 0) add(buffer, static_cast<std::size_t>(in.gcount()));
        const char end = 0;
        add(&end, 1u);
    }
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

bool safe_path_part(std::string_view part) {
    if (part.empty() || part.find_first_of(":/\\") != std::string_view::npos ||
        part.find_first_not_of(". ") == std::string_view::npos) {
        return false;
    }
    // A device whatever follows its name's first dot, on every platform: a mod is the same mod on all of them.
    std::string stem = lower(part.substr(0, part.find('.')));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || stem == "conin$" || stem == "conout$") return false;
    if (!stem.starts_with("com") && !stem.starts_with("lpt")) return true;
    const std::string_view number = std::string_view(stem).substr(3);
    const bool digit = number.size() == 1u && number[0] >= '1' && number[0] <= '9';
    return !digit && number != "\xC2\xB9" && number != "\xC2\xB2" && number != "\xC2\xB3";
}

void set_mods_folder(const std::filesystem::path& folder, const std::filesystem::path& settings_file,
                     const std::string& game_id) {
    Settings& s = settings();
    const std::lock_guard<std::mutex> lock(s.mutex);
    s.folder = folder;
    s.file = settings_file;
    s.game_id = game_id;
}

namespace {

std::mutex g_given_lock;
std::atomic<std::uint64_t> g_given_count{0};
// By "<mod id>\t<key>"; read from the file once for each file (tests move it).
std::map<std::string, std::vector<GivenChoice>> g_given;  // under g_given_lock
fs::path g_given_from;                                     // under g_given_lock

fs::path given_file() {
    Settings& s = settings();
    const std::lock_guard<std::mutex> lock(s.mutex);
    return s.file.empty() ? fs::path() : s.file.parent_path() / "mod-choices.ini";
}

// With g_given_lock. A line: mod, key, id, name, apart by tabs.
void read_given_locked() {
    const fs::path file = given_file();
    if (file == g_given_from) return;
    g_given_from = file;
    g_given.clear();
    std::istringstream in(file.empty() ? std::string() : read_text(file));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t a = line.find('\t');
        const std::size_t b = a == std::string::npos ? a : line.find('\t', a + 1);
        const std::size_t c = b == std::string::npos ? b : line.find('\t', b + 1);
        if (c == std::string::npos || b == a + 1 || c == b + 1) continue;
        g_given[line.substr(0, b)].push_back({line.substr(b + 1, c - b - 1), line.substr(c + 1)});
    }
}

}  // namespace

std::vector<GivenChoice> given_choices(std::string_view mod_id, std::string_view key) {
    const std::lock_guard<std::mutex> lock(g_given_lock);
    read_given_locked();
    const auto it = g_given.find(std::string(mod_id) + "\t" + std::string(key));
    return it == g_given.end() ? std::vector<GivenChoice>() : it->second;
}

bool set_given_choices(std::string_view mod_id, std::string_view key, std::vector<GivenChoice> choices) {
    const std::lock_guard<std::mutex> lock(g_given_lock);
    read_given_locked();
    const std::string at = std::string(mod_id) + "\t" + std::string(key);
    if (choices.empty()) {
        if (g_given.erase(at) == 0u) return true;
    } else {
        std::vector<GivenChoice>& now = g_given[at];
        const auto same = [](const GivenChoice& x, const GivenChoice& y) { return x.id == y.id && x.name == y.name; };
        if (std::equal(now.begin(), now.end(), choices.begin(), choices.end(), same)) return true;
        now = std::move(choices);
    }
    g_given_count.fetch_add(1, std::memory_order_release);
    if (g_given_from.empty()) return false;
    std::string text;
    for (const auto& [name, list] : g_given) {
        for (const GivenChoice& choice : list) text += name + "\t" + choice.id + "\t" + choice.name + "\n";
    }
    return io::write_file_atomically(g_given_from, text);
}

std::uint64_t given_choices_count() noexcept { return g_given_count.load(std::memory_order_acquire); }

void forget_given_choices(std::string_view mod_id) {
    std::vector<std::string> keys;
    {
        const std::lock_guard<std::mutex> lock(g_given_lock);
        read_given_locked();
        const std::string prefix = std::string(mod_id) + "\t";
        for (const auto& [name, list] : g_given) {
            if (name.starts_with(prefix)) keys.push_back(name.substr(prefix.size()));
        }
    }
    for (const std::string& key : keys) (void)set_given_choices(mod_id, key, {});
}

void apply_given_choices(ModInfo& mod) {
    for (ModOption& option : mod.options) {
        if (option.kind != "choice") continue;
        std::vector<GivenChoice> given = given_choices(mod.id, option.key);
        if (given.empty()) continue;
        const bool chosen = option.selected != 0u && option.selected <= option.choice_ids.size();
        const std::string id = chosen ? option.choice_ids[option.selected - 1u] : std::string();
        const std::string name = chosen ? option.choices[option.selected - 1u] : std::string();
        option.choices.clear();
        option.choice_ids.clear();
        option.selected = option.must_choose ? 1u : 0u;  // an option with Off keeps it
        option.gone = 0u;
        bool found = false;
        for (GivenChoice& choice : given) {
            if (choice.id == id) {
                found = true;
                option.selected = static_cast<unsigned>(option.choice_ids.size()) + 1u;
            }
            option.choices.push_back(std::move(choice.name));
            option.choice_ids.push_back(std::move(choice.id));
        }
        if (chosen && !found) {
            option.choices.push_back(name);
            option.choice_ids.push_back(id);
            option.selected = option.gone = static_cast<unsigned>(option.choice_ids.size());
        }
        option.other_region.assign(option.choices.size(), false);
    }
}

std::string mods_game_id() {
    Settings& s = settings();
    const std::lock_guard<std::mutex> lock(s.mutex);
    return s.game_id;
}

namespace {
std::atomic<bool> s_code_off_after_crash{false};
std::atomic<SafeStart> s_safe_start{SafeStart::kNo};
std::atomic<bool> s_safe_start_taken{false};
// The mod the last run's crash named (take_safe_start), and whether it crashed at two of its starts running. Written
// once, before any reader.
std::string s_crashed_id;
bool s_crashed_twice = false;

// The mods whose code crashed the game at their last start (mods folder's .crashed_at_start, one id a line).
fs::path crashed_at_start_file() {
    const fs::path folder = mods_folder();
    if (folder.empty()) {
        return folder;
    }
    return folder / ".crashed_at_start";
}

std::set<std::string> read_crashed_at_start() {
    std::set<std::string> ids;
    std::istringstream in(read_text(crashed_at_start_file()));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // Only what a mod's id can be, as the crash record reads it: a line with anything else is not one.
        if (mod_crash::names_mod(line)) ids.insert(line);
    }
    return ids;
}

void write_crashed_at_start(const std::set<std::string>& ids) {
    const fs::path file = crashed_at_start_file();
    if (file.empty()) return;
    std::error_code error;
    if (ids.empty()) {
        fs::remove(file, error);
        return;
    }
    std::string text;
    for (const std::string& id : ids) text += id + "\n";
    (void)io::write_file_atomically(file, text);
}
}  // namespace

void set_code_off_after_crash() noexcept {
    s_code_off_after_crash.store(true, std::memory_order_relaxed);
}

bool code_off_after_crash() noexcept {
    return s_code_off_after_crash.load(std::memory_order_relaxed);
}

std::filesystem::path safe_start_file() {
    const std::filesystem::path folder = mods_folder();
    if (folder.empty()) {
        return folder;
    }
    return folder / ".safe_start";
}

std::filesystem::path crash_file() {
    const std::filesystem::path folder = mods_folder();
    if (folder.empty()) {
        return folder;
    }
    return folder / ".crash";
}

SafeStart take_safe_start(bool asked) {
    // Once a process: the host takes it before it chooses the game module, and its mods start reads the same answer.
    if (s_safe_start_taken.exchange(true, std::memory_order_relaxed)) {
        return s_safe_start.load(std::memory_order_relaxed);
    }
    SafeStart safe = asked ? SafeStart::kAsked : SafeStart::kNo;
    const std::filesystem::path file = safe_start_file();
    std::error_code error;
    if (!file.empty() && std::filesystem::exists(file, error)) {
        safe = SafeStart::kAsked;
        std::filesystem::remove(file, error);
    }
    // The last run's crash, taken whatever this start is: an asked safe start has every mod off already.
    const std::optional<mod_crash::Record> crash = crash_file().empty() ? std::nullopt : mod_crash::take(crash_file());
    if (crash && safe == SafeStart::kNo) {
        if (!crash->mod.empty()) {
            // The named mod is off for this start. At its start twice running: off until the player turns it on. A dev
            // mod stays on: its maker is working on that crash (mods.h dev_mods).
            if (dev_mod(crash->mod) || harness_half(crash->mod)) {
                s_safe_start.store(safe, std::memory_order_relaxed);
                return safe;
            }
            s_crashed_id = crash->mod;
            if (crash->phase == mod_crash::Phase::kStart) {
                std::set<std::string> ids = read_crashed_at_start();
                s_crashed_twice = ids.erase(crash->mod) != 0u;
                if (!s_crashed_twice) ids.insert(crash->mod);
                write_crashed_at_start(ids);
            }
        } else if (crash->code_on) {
            s_code_off_after_crash.store(true, std::memory_order_relaxed);  // every mod's code, but the dev mods'
        } else {
            safe = SafeStart::kAfterCrash;
        }
    }
    s_safe_start.store(safe, std::memory_order_relaxed);
    return safe;
}

SafeStart safe_start() noexcept {
    return s_safe_start.load(std::memory_order_relaxed);
}

CrashedMod crashed_mod() {
    return CrashedMod{s_crashed_id, s_crashed_twice};
}

void note_start_done(std::span<const std::string> code_mods) {
    std::set<std::string> ids = read_crashed_at_start();
    std::size_t erased = 0;
    for (const std::string& id : code_mods) erased += ids.erase(id);
    if (erased != 0u) write_crashed_at_start(ids);
}

namespace {
// The blocklist as read from its file (once, then as written). Under s_blocked_mutex.
std::mutex s_blocked_mutex;
std::set<std::string> s_blocked;
bool s_blocked_read = false;

fs::path blocked_file() {
    const fs::path settings_file = mods_settings_file();
    if (settings_file.empty()) {
        return settings_file;
    }
    return settings_file.parent_path() / "mods-blocked.txt";
}

// With s_blocked_mutex held. False: the file is there and cannot be read now; it is read again at the next ask, and not
// written until then.
bool read_blocked_locked() {
    if (s_blocked_read) return true;
    const fs::path file = blocked_file();
    if (file.empty()) return true;  // before set_mods_folder: read when there is a file to read
    const std::optional<std::string> text = settings_file_text(file);
    if (!text) return false;
    s_blocked_read = true;
    std::istringstream in(*text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == ';') continue;
        s_blocked.insert(line);
    }
    return true;
}

bool blocklist_readable() {
    const std::lock_guard<std::mutex> lock(s_blocked_mutex);
    return read_blocked_locked();
}
}  // namespace

bool mod_blocked(std::string_view id) {
    const std::lock_guard<std::mutex> lock(s_blocked_mutex);
    read_blocked_locked();
    return s_blocked.find(std::string(id)) != s_blocked.end();
}

std::set<std::string> blocked_mods() {
    const std::lock_guard<std::mutex> lock(s_blocked_mutex);
    read_blocked_locked();
    return s_blocked;
}

namespace {
std::string blocked_text(const std::set<std::string>& blocked) {
    std::string text = "; Nebula: mods the player blocked (one id a line): they never start, even when on or imported again.\n";
    for (const std::string& entry : blocked) text += entry + '\n';
    return text;
}
}  // namespace

std::filesystem::path mods_folder() {
    Settings& s = settings();
    const std::lock_guard<std::mutex> lock(s.mutex);
    return s.folder;
}

std::filesystem::path mods_settings_file() {
    Settings& s = settings();
    const std::lock_guard<std::mutex> lock(s.mutex);
    return s.file;
}

void set_played_language(std::string folder) {
    const std::lock_guard lock(s_played_lock);
    s_played_language = std::move(folder);
}

std::string played_language() {
    const std::lock_guard lock(s_played_lock);
    return s_played_language;
}

namespace {
std::atomic<bool> s_dev_mode{false};
}

void set_mod_saves_folder(fs::path folder) {
    s_mod_saves_folder = std::move(folder);
}

void set_dev_mode(bool on) {
    s_dev_mode.store(on, std::memory_order_release);
}

bool dev_mode() {
    return s_dev_mode.load(std::memory_order_acquire);
}

std::string stack_fingerprint(const std::vector<ModInfo>& list) {
    std::uint64_t hash = 0xCBF29CE484222325ull;
    const auto add = [&](std::string_view text) {
        for (const char c : text) {
            hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001B3ull;
        }
    };
    add(NEBULA_VERSION);
    for (const ModInfo& mod : list) {
        add("\n");
        add(mod.id);
        add("@");
        add(mod.luma ? std::string_view(mod.luma->version) : std::string_view());
        add(mod.enabled ? ":1" : ":0");
    }
    // "LUMA-XXXX-XXXX": a fixed head and hex digits, the same in every language (no text the menu translates).
    static constexpr char kDigits[] = "0123456789ABCDEF";
    const auto top = static_cast<std::uint32_t>(hash >> 32u);
    std::string text = {'L', 'U', 'M', 'A', '-'};
    for (int nibble = 7; nibble >= 0; --nibble) {
        text += kDigits[(top >> (static_cast<unsigned>(nibble) * 4u)) & 0xFu];
        if (nibble == 4) text += '-';
    }
    return text;
}

namespace {

// An answer of a Nebula before v2, found to stand for what the mod still is: its digest then and now.
struct RenewedAnswer {
    std::string mod;
    std::string before;
    std::string now;
};

// Puts the new digests into mods.ini in place of the old ones, nothing else of it changed, so the old form is asked about
// once. A file that cannot be written keeps the old form, and the next start tries again.
void store_renewed(const fs::path& file, const std::vector<RenewedAnswer>& renewed) {
    const std::lock_guard<std::mutex> writing(settings::files_mutex());
    const std::optional<std::string> now = settings_file_text(file);
    if (!now) return;  // nothing is written over a file that could not be read: the next start stores them
    std::istringstream in(*now);
    std::string out;
    std::string line;
    std::string mod;
    while (std::getline(in, line)) {
        const bool returned = !line.empty() && line.back() == '\r';
        if (returned) line.pop_back();
        if (line.size() >= 2u && line.front() == '[' && line.back() == ']') {
            mod = unescape_key(std::string_view(line).substr(1, line.size() - 2u));
        } else if (line.starts_with("code_ok=") || line.starts_with("code_no=") || line.starts_with("permission.")) {
            const std::size_t at = line.find_last_of("= ") + 1u;
            for (const RenewedAnswer& one : renewed) {
                if (one.mod != mod || std::string_view(line).substr(at) != one.before) continue;
                line.replace(at, std::string::npos, one.now);
                break;
            }
        }
        out += line;
        out += returned ? "\r\n" : "\n";
    }
    if (!io::write_file_atomically(file, out)) {
        std::fprintf(stderr, "[mods] the answers could not be stored in their new form: %s\n", galaxy::path_text(file).c_str());
    }
}

}  // namespace

namespace {
// What a scan takes in place of the files' (the Mods page's draft): mods.ini's text and the blocklist.
struct DraftFiles {
    std::string mods_ini;
    const std::set<std::string>* blocked;
    bool own_list = true;  // false: the files' own list, and nothing is written (scan_mods_beside)
};
std::vector<ModInfo> scan(const std::string& requested_game_id, const DraftFiles* draft);
}  // namespace

std::vector<ModInfo> scan_mods(const std::string& requested_game_id) { return scan(requested_game_id, nullptr); }

fs::path next_start_folder(const fs::path& folder) {
    // ".update-<name>": where mod_import.cpp leaves an update of a folder in use.
    const auto waiting = [](const fs::path& of) { return of.parent_path() / galaxy::text_path(".update-" + utf8_name(of)); };
    std::error_code error;
    if (utf8_name(folder.parent_path()) == "members") {
        const fs::path pack = waiting(folder.parent_path().parent_path());
        return fs::is_directory(pack, error) ? pack / "members" / folder.filename() : folder;
    }
    const fs::path update = waiting(folder);
    return fs::is_directory(update, error) ? update : folder;
}

bool placed_folder(const fs::path& mods_folder, const std::string& session_id) {
    std::error_code error;
    const std::size_t at = session_id.find('+');
    if (at == std::string::npos) return fs::exists(mods_folder / galaxy::text_path(session_id), error);
    return fs::exists(mods_folder / "packs" / galaxy::text_path(session_id.substr(0u, at)) / "members" / galaxy::text_path(session_id.substr(at + 1u)),
                      error);
}

void name_folders_by_id(const fs::path& folder, const fs::path& file) {
    std::map<std::string, std::string> renamed;  // the old name -> the id
    for (const fs::directory_entry& entry : entries_of(folder)) {
        std::error_code error;
        const std::string name = utf8_name(entry.path());
        if (!entry.is_directory(error) || name.starts_with('.') || lower(name) == "packs") continue;
        const std::optional<luma::Manifest> manifest = luma::read_manifest(entry.path());
        if (!manifest || manifest->id == name || !luma::valid_mod_id(manifest->id)) continue;
        const fs::path named = folder / manifest->id;
        // Another folder holds that name: two copies of one mod (the validator's L802), or another's. Left as it is.
        if (fs::exists(named, error) && !fs::equivalent(named, entry.path(), error)) continue;
        fs::rename(entry.path(), named, error);
        if (error) {
            std::fprintf(stderr, "[mods] the folder %s of the mod %s could not take its name: %s\n", name.c_str(), manifest->id.c_str(),
                         error.message().c_str());
            continue;
        }
        std::fprintf(stderr, "[mods] the folder %s is now %s, its mod's id\n", name.c_str(), manifest->id.c_str());
        renamed.emplace(name, manifest->id);
    }
    if (renamed.empty()) return;
    // The player's choices go with it, unless the id has its own.
    const std::lock_guard<std::mutex> writing(settings::files_mutex());
    const std::optional<std::string> now = settings_file_text(file);
    if (!now || now->empty()) return;
    const std::map<std::string, SavedMod> saved = saved_of(*now);
    std::istringstream in(*now);
    std::string out;
    for (std::string line; std::getline(in, line);) {
        const bool returned = !line.empty() && line.back() == '\r';
        if (returned) line.pop_back();
        if (line.size() >= 2u && line.front() == '[' && line.back() == ']') {
            const auto to = renamed.find(unescape_key(std::string_view(line).substr(1, line.size() - 2u)));
            if (to != renamed.end() && saved.count(to->second) == 0u) line = '[' + escape_key(to->second) + ']';
        }
        out += line;
        out += returned ? "\r\n" : "\n";
    }
    if (!io::write_file_atomically(file, out)) {
        std::fprintf(stderr, "[mods] the choices of a mod whose folder was renamed could not be moved: %s\n", galaxy::path_text(file).c_str());
    }
}

std::vector<ModInfo> scan_mods_beside() {
    const DraftFiles files{{}, nullptr, false};
    return scan({}, &files);
}

std::vector<ModInfo> scan_mods_as(std::span<const ModInfo> list, const std::set<std::string>& blocked) {
    const DraftFiles draft{mod_settings_text(list), &blocked};
    std::vector<ModInfo> mods = scan({}, &draft);
    if (std::any_of(list.begin(), list.end(), [](const ModInfo& mod) { return mod.choices_unread; })) {
        for (ModInfo& mod : mods) mod.choices_unread = true;
    }
    return mods;
}

namespace {
std::vector<ModInfo> scan(const std::string& requested_game_id, const DraftFiles* given) {
    const DraftFiles* const draft = given != nullptr && given->own_list ? given : nullptr;
    const auto mod_blocked = [draft](const std::string& id) {
        return draft != nullptr ? draft->blocked->contains(id) : galaxy::mods::mod_blocked(id);
    };
    // (The packs' categories wait for start_texture_sorting's index and are counted again when it is ready.)
    fs::path folder;
    fs::path file;
    std::string game_id = requested_game_id;
    {
        Settings& s = settings();
        const std::lock_guard<std::mutex> lock(s.mutex);
        folder = s.folder;
        file = s.file;
        if (game_id.empty()) game_id = s.game_id;
    }
    std::vector<ModInfo> mods;
    std::error_code error;
    if (folder.empty() || !fs::is_directory(folder, error)) return mods;
    // mods.ini or the blocklist held by another program is not an empty one (rows: the player's order, choices, answers).
    const std::optional<std::string> ini = draft != nullptr ? std::optional<std::string>(draft->mods_ini) : settings_file_text(file);
    const bool unread = !ini || (draft == nullptr && !blocklist_readable());
    if (unread) std::fprintf(stderr, "[mods] the player's list could not be read: every mod stays off, and the list is not written\n");
    const std::map<std::string, SavedMod> saved = saved_of(ini.value_or(std::string()));
    std::vector<RenewedAnswer> renewed;
    std::vector<fs::path> dirs;
    bool folder_unreadable = false;
    for (const auto& entry : entries_of(folder, &folder_unreadable)) {
        // Hidden folders: imports in progress (mod_import.cpp) and the system's own. The installed packs' folder
        // (mod_import.h packs_folder) is read as packs, never as a mod.
        const std::string name = utf8_name(entry.path());
        if (entry.is_directory(error) && !name.starts_with('.') && lower(name) != "packs") dirs.push_back(entry.path());
    }
    if (folder_unreadable) {
        std::fprintf(stderr, "[mods] the mods folder could not be read in full: %s\n", galaxy::path_text(folder).c_str());
    }
    std::sort(dirs.begin(), dirs.end());
    // Dev Mode's mandatory mods come first; the player's mod of one's folder name is off for the session.
    dirs.insert(dirs.begin(), s_mandatory_folders.begin(), s_mandatory_folders.end());
    // The installed packs' members (mod_import.h import_pack), each by its folder under the pack, after the mods.
    struct PackPlace {
        const luma::PackManifest* pack;
        std::size_t member;
    };
    std::vector<luma::PackManifest> packs;
    std::map<fs::path, PackPlace> pack_places;
    {
        std::vector<fs::path> pack_dirs;
        for (const auto& entry : entries_of(folder / "packs", nullptr)) {
            const std::string name = utf8_name(entry.path());
            if (entry.is_directory(error) && !name.starts_with('.')) pack_dirs.push_back(entry.path());
        }
        std::sort(pack_dirs.begin(), pack_dirs.end());
        packs.reserve(pack_dirs.size());
        for (const fs::path& pack_dir : pack_dirs) {
            std::optional<luma::PackManifest> pack = luma::read_pack_manifest(pack_dir);
            if (!pack || utf8_name(pack_dir) != pack->id) continue;
            packs.push_back(std::move(*pack));
            const luma::PackManifest& placed = packs.back();
            for (std::size_t m = 0; m < placed.members.size(); ++m) {
                const fs::path member_dir = pack_dir / "members" / from_utf8(placed.members[m].id);
                if (placed.members[m].file.empty() || !fs::is_directory(member_dir, error)) continue;
                dirs.push_back(member_dir);
                pack_places.emplace(member_dir, PackPlace{&placed, m});
            }
        }
    }
    const std::string region_id = game_id.empty() ? std::string("RMGE01") : game_id;
    // What each mod changes, by its id: disc paths ("name:x.arc" for a file name alone) and texture names.
    std::map<std::string, std::set<std::string>> changed_paths;
    std::map<std::string, std::set<std::string>> changed_textures;
    // And what its rows and merges set (luma::setting_keys, luma::merge_keys).
    std::map<std::string, std::set<std::string>> changed_settings;
    std::set<std::string> new_mods;
    for (std::size_t dir_at = 0; dir_at < dirs.size(); ++dir_at) {
        const fs::path& dir = dirs[dir_at];
        ModInfo mod;
        mod.id = utf8_name(dir);
        mod.path = dir;
        mod.mandatory = dir_at < s_mandatory_folders.size();
        mod.shadowed = !mod.mandatory && mandatory_mod(mod.id);
        const luma::PackManifest::Member* pack_member = nullptr;
        if (const auto place = pack_places.find(dir); place != pack_places.end()) {
            const luma::PackManifest& pack = *place->second.pack;
            pack_member = &pack.members[place->second.member];
            mod.id = pack_member_key(pack.id, pack_member->id);
            mod.pack_id = pack.id;
            mod.pack_name = pack.name.empty() ? pack.id : pack.name;
            mod.pack_index = static_cast<unsigned>(place->second.member);
            mod.pack_role = pack_member->role;
            mod.pack_note = pack_member->note;
            mod.pack_required = pack_member->required;
            mod.pack_saves_own = pack.saves_own;
        }
        const ModLayout layout = layout_of(dir);
        mod.riivolution = !layout.xmls.empty();
        mod.files = !layout.files_root.empty();
        mod.textures = !layout.textures.empty();
        mod.movies = !layout.movies.empty();
        mod.loose = !layout.loose.empty();
        mod.package = !layout.package.empty();
        const auto it = mod.mandatory ? saved.end() : saved.find(mod.id);
        const SavedMod* s = it != saved.end() ? &it->second : nullptr;
        mod.enabled = s == nullptr || !s->has_enabled ? (pack_member == nullptr || pack_member->on_by_default) : s->enabled;
        mod.saved_enabled = mod.enabled;
        if (mod.mandatory) mod.enabled = true;
        if (mod.shadowed) mod.enabled = false;
        mod.own_text = s == nullptr || s->own_text;
        mod.categories_off = s != nullptr ? s->categories_off : 0u;
        mod.install_ask_never = s != nullptr && s->install_ask_never;
        if (mod.textures) {
            // The game's names, read once from the store: a pack's files are named by them.
            start_texture_sorting();
            convert_dolphin_textures(layout.textures, mod.id);
            (void)galaxy::textures::wait_for_index();
            read_pack(mod, layout.textures);
            start_texture_sorting();
            update_pack_categories(mod);
        }
        const bool first_time = s == nullptr;
        std::set<std::string> languages;
        if (!layout.files_root.empty()) {
            for (const char* language : kLanguageFolders) {
                if (child_any_case(layout.files_root, language, true)) languages.insert(language);
            }
        }
        // A mod new to the list goes on top (above every saved place), new ones by name.
        mod.order = mod.mandatory ? static_cast<unsigned>(dir_at)
                    : s != nullptr && s->has_order ? s->order + 1000000u : static_cast<unsigned>(mods.size());
        if (mod.riivolution) {
            for (const RiivDisc& d : mod_discs(layout, s, game_id, &mod.problem)) {
                for (const Section& sec : d.sections) {
                    for (const Option& o : sec.options) {
                        ModOption option;
                        option.key = option_key(sec, o);
                        option.section = sec.name;
                        option.name = o.name;
                        for (const Choice& c : o.choices) {
                            option.choices.push_back(c.name);
                            const char region = choice_region(c.name);
                            option.other_region.push_back(region != 0 && region_choice(o, region_id) != 0u &&
                                                          region != region_id[3]);
                        }
                        option.selected = o.selected;
                        mod.options.push_back(std::move(option));
                    }
                }
                // What the chosen patches change: files, language folders, and memory patches over the game's code.
                for (const Patch& p : generate_patches(d, region_id)) {
                    const Loader loader = make_loader(layout.sd_root, d.xml, p.root);
                    std::error_code ec;
                    std::set<std::string>& paths = changed_paths[mod.id];
                    for (const FilePatch& f : p.files) {
                        if (const std::optional<fs::path> host = loader.resolve(f.external); host && fs::is_regular_file(*host, ec)) {
                            const std::string disc = lower(f.disc);
                            paths.insert(disc.starts_with('/') ? disc : "name:" + disc);
                        }
                    }
                    for (const FolderPatch& f : p.folders) {
                        if (const std::optional<fs::path> host = loader.resolve(f.external); host && fs::is_directory(*host, ec)) {
                            std::string disc = lower(f.disc);
                            while (disc.ends_with('/')) disc.pop_back();
                            list_files(*host, disc, paths);
                        }
                    }
                    for (const FilePatch& f : p.files) {
                        if (const std::string file_language = language_of(f.disc); !file_language.empty()) {
                            languages.insert(file_language);
                        }
                    }
                    for (const FolderPatch& f : p.folders) {
                        const std::optional<fs::path> patch_dir = loader.resolve(f.external);
                        if (!patch_dir || !fs::is_directory(*patch_dir, ec)) continue;
                        if (const std::string folder_language = language_of(f.disc); !folder_language.empty()) {
                            languages.insert(folder_language);
                        } else if (f.disc == "/" || f.disc.empty()) {
                            for (const char* candidate : kLanguageFolders) {
                                if (child_any_case(*patch_dir, candidate, true)) languages.insert(candidate);
                            }
                        }
                    }
                    mod.code_patches += static_cast<unsigned>(p.memory.size());
                    for (const MemoryPatch& m : p.memory) {
                        char where[16];
                        std::snprintf(where, sizeof(where), "%08X", static_cast<unsigned>(m.offset));
                        mod.code_patch_notes.push_back("the code change at " + std::string(where) + " (" + std::to_string(m.value.size()) +
                                                       (m.ocarina || m.search ? " bytes, searched" : " bytes") +
                                                       ") is not applied: Nebula has no Wii program. LumaLink turns the known ones "
                                                       "into tunables; the rest need a plugin");
                    }
                }
            }
        }
        if (mod.package) {
            // The answers as read, whatever the manifest does this start: one not read keeps them (consent.md 1.2).
            if (s != nullptr) mod.permission_answers = s->permissions;
            std::optional<luma::Manifest> manifest = luma::read_manifest(dir);
            // A modpack's member starts its options at the pack's values (pack.json "options"), the player's own
            // choices kept over them.
            if (manifest && pack_member != nullptr) luma::apply_pack_options(*manifest, pack_member->options);
            // What refuses a mod is the validator's (its report at the start check); this reads what the game uses.
            if (!manifest) {
                mod.problem = "THIS FILE IS DAMAGED";
            } else {
                const std::string playing = played_language();
                const std::string words = luma::language_code(playing);
                mod.pack_title = manifest->name.in(words);
                mod.pack_description = manifest->description.in(words);
                mod.pack_about = manifest->about.in(words);
                // Each permission's reason as the consent page shows it: the played language's, else the manifest's.
                for (luma::Permission& permission : manifest->permissions) permission.why = permission.why_text.in(words);
                for (const std::string& author : manifest->authors) {
                    mod.pack_author += (mod.pack_author.empty() ? "" : ", ") + author;
                }
                // Code for other devices only: not started here, and the Mods page says why. This is the device's own
                // answer, not a check of the mod: the validator checks a mod once for every device (one form removed
                // the old refusal() with this line in it; test 2282).
                if (!manifest->plugins.empty() &&
                    !manifest->plugins.front().binaries.contains(std::string(luma::plugin_target()))) {
                    mod.problem = "THIS MOD HAS NO VERSION FOR THIS DEVICE";
                    std::fprintf(stderr, "[mods] %s: %s\n", mod.id.c_str(), mod.problem.c_str());
                }
                // Scripts for the removed interpreter: none of them runs, so the mod does not, and says why.
                // LumaLink builds a mod's scripts into its code now.
                if (mod.problem.empty() &&
                    std::any_of(manifest->layers.begin(), manifest->layers.end(), [](const luma::Layer& layer) { return layer.old_scripts; })) {
                    mod.problem = "ITS CODE DID NOT START. IT WAS BUILT FOR AN OLDER NEBULA";
                    std::fprintf(stderr, "[mods] %s: %s (its luma.json has scripts for the removed interpreter)\n", mod.id.c_str(),
                                 mod.problem.c_str());
                }
                mod.code_token = plugin_token(dir, *manifest);
                // An answer stored before v2 stands for the same files, and is stored again for the files' SHA-256 (M-6).
                const auto given_for_it = [&](const std::string& stored) {
                    if (mod.code_token.empty() || stored.empty()) return false;
                    if (stored == mod.code_token) return true;
                    if (stored.size() != kOldDigest || stored != old_plugin_token(dir, *manifest)) return false;
                    renewed.push_back({mod.id, stored, mod.code_token});
                    return true;
                };
                mod.code_allowed = s != nullptr && given_for_it(s->code_ok);
                mod.code_declined = !mod.code_allowed && s != nullptr && given_for_it(s->code_no);
                for (const luma::Permission& permission : manifest->permissions) {
                    for (const std::string& root : permission.roots) mod.root_hashes[root] = file_hash(dir / fs::path(from_utf8(root)));
                    const auto answer = mod.permission_answers.find(permission.name);
                    if (answer == mod.permission_answers.end() || answer->second.digest.size() != kOldDigest ||
                        answer->second.digest != old_permission_digest(permission)) {
                        continue;
                    }
                    std::string now = permission_digest(permission, mod.root_hashes);
                    renewed.push_back({mod.id, std::move(answer->second.digest), now});
                    answer->second.digest = std::move(now);
                }
                mod.code_changed = !mod.code_token.empty() && !mod.code_allowed && !mod.code_declined && s != nullptr &&
                                   (!s->code_ok.empty() || !s->code_no.empty());
                // Every mod's code is off after a crash that named none, but a dev mod's and the harness's own.
                if (mod.problem.empty() && !mod.code_token.empty() && s_code_off_after_crash.load(std::memory_order_relaxed) &&
                    !dev_mod(mod.id) && !harness_half(mod.id)) {
                    mod.problem = "THIS MOD'S CODE IS OFF AFTER A CRASH. RESTART TO TRY IT AGAIN";
                }
                for (const luma::KeyOption& key : manifest->keys) {
                    mod.actions.push_back({key.id, key.name.in(words), key.fallback, key.keyboard, key.pad});
                }
                for (const luma::Option& entry : manifest->options) {
                    ModOption option;
                    option.key = entry.id;
                    option.kind = entry.kind;
                    if (entry.kind == "text" || entry.kind == "key") {
                        // Typed or bound, not chosen: no choices, nothing selected (the page's side fills .text, J 6.3).
                        option.name = entry.name.in(words);
                        option.section = entry.description.in(words);
                        mod.options.push_back(std::move(option));
                        continue;
                    }
                    if (entry.kind == "color" || entry.kind == "mii" || entry.kind == "button") {
                        // Picked in their own screens, or pressed: the value in .text (mods.ini choice.<key>), a button's
                        // none. A kept value the option no longer takes starts on the default.
                        option.name = entry.name.in(words);
                        option.section = entry.description.in(words);
                        option.text = entry.fallback;
                        if (s != nullptr && entry.kind != "button") {
                            if (const auto it_id = s->choice_ids.find(entry.id); it_id != s->choice_ids.end()) {
                                option.text = luma::option_value(entry, it_id->second).value_or(entry.fallback);
                            }
                        }
                        mod.options.push_back(std::move(option));
                        continue;
                    }
                    if (entry.kind == "number") {
                        // A range, stepped on the Mods page: its value in .text (mods.ini choice.<key>), no choices.
                        option.name = entry.name.in(words);
                        option.section = entry.description.in(words);
                        option.text = entry.fallback;
                        if (s != nullptr) {
                            if (const auto it_id = s->choice_ids.find(entry.id); it_id != s->choice_ids.end()) {
                                if (const std::optional<std::string> kept = luma::number_value(entry, it_id->second)) {
                                    option.text = *kept;
                                } else {
                                    number_reset_once(mod.id, entry, it_id->second);
                                }
                            }
                        }
                        mod.options.push_back(std::move(option));
                        continue;
                    }
                    option.name = entry.name.in(words);
                    option.section = entry.description.in(words);
                    unsigned start = 0u;
                    const std::vector<GivenChoice> own =
                        entry.kind == "choice" ? given_choices(mod.id, entry.id) : std::vector<GivenChoice>();
                    for (const GivenChoice& choice : own) {
                        option.choices.push_back(choice.name);
                        option.choice_ids.push_back(choice.id);
                        if (choice.id == entry.fallback) start = static_cast<unsigned>(option.choices.size());
                    }
                    if (!own.empty()) start = std::max(start, 1u);
                    for (const luma::Choice& choice : own.empty() ? entry.choices : std::vector<luma::Choice>()) {
                        if (choice.id == "off") continue;
                        option.choices.push_back(choice.name.in(words));
                        option.choice_ids.push_back(choice.id);
                        if (choice.id == entry.fallback) start = static_cast<unsigned>(option.choices.size());
                    }
                    option.other_region.assign(option.choices.size(), false);
                    option.must_choose = std::none_of(entry.choices.begin(), entry.choices.end(),
                                                      [](const luma::Choice& c) { return c.id == "off"; });
                    if (option.must_choose && start == 0u) start = 1u;
                    option.selected = start;
                    // A choice is kept by its id, so an update that adds choices doesn't move anyone's.
                    if (s != nullptr) {
                        if (const auto it_id = s->choice_ids.find(entry.id); it_id != s->choice_ids.end()) {
                            if (it_id->second == "off" && !option.must_choose) option.selected = 0u;
                            bool found = false;
                            for (std::size_t c = 0; c < option.choice_ids.size(); ++c) {
                                if (option.choice_ids[c] == it_id->second) {
                                    option.selected = static_cast<unsigned>(c + 1u);
                                    found = true;
                                }
                            }
                            // A given choice that is gone stays the player's (set_given_choices).
                            if (!found && !own.empty()) {
                                option.choices.push_back(it_id->second);
                                option.choice_ids.push_back(it_id->second);
                                option.other_region.push_back(false);
                                option.selected = option.gone = static_cast<unsigned>(option.choice_ids.size());
                            }
                        } else if (const auto it_old = s->options.find(entry.id); it_old != s->options.end()) {
                            option.selected = std::min(it_old->second, static_cast<unsigned>(option.choices.size()));
                            if (option.must_choose && option.selected == 0u) option.selected = 1u;
                        }
                    }
                    mod.options.push_back(std::move(option));
                }
                // Text options' typed values (mods.ini text.<key>, services/mods.md 8.4). One that no longer fits (an
                // update shortened max_length) is dropped: the manifest's default stands.
                if (s != nullptr && !s->texts.empty()) {
                    for (const luma::Option& entry : manifest->options) {
                        const auto typed = s->texts.find(entry.id);
                        if (entry.kind != "text" || typed == s->texts.end() || !text_option_fits(typed->second, entry.max_length)) continue;
                        for (ModOption& option : mod.options) {
                            if (option.key == entry.id && option.kind == "text") option.text = typed->second;
                        }
                    }
                }
                for (ModOption& option : mod.options) {
                    for (const luma::Option& entry : manifest->options) {
                        if (entry.id != option.key) continue;
                        option.group = entry.section.in(words);
                        option.help = entry.help.in(words);
                        option.reason = entry.disabled_reason.in(words);
                    }
                }
                if (manifest->save_player_can_change && manifest->save_mode != luma::SaveMode::Shared) {
                    ModOption option;
                    option.key = kSavesOption;
                    option.name = "SAVES";
                    option.choices = {"THIS MOD'S SAVES", "YOUR NORMAL SAVES"};
                    option.choice_ids = {"own", "normal"};
                    option.other_region.assign(2u, false);
                    option.must_choose = true;
                    option.selected = 1u;
                    if (s != nullptr) {
                        if (const auto it_id = s->choice_ids.find(option.key); it_id != s->choice_ids.end() && it_id->second == "normal") option.selected = 2u;
                    }
                    mod.options.push_back(std::move(option));
                }
                const luma::Situation situation = situation_of(mod, region_id, playing);
                std::set<std::string>& settings_set = changed_settings[mod.id];
                for (std::string& key : luma::setting_keys(static_cast<const luma::Rows&>(*manifest))) settings_set.insert(std::move(key));
                for (const luma::Layer& layer : manifest->layers) {
                    if (!luma::layer_used(layer, situation)) continue;
                    for (std::string& key : luma::setting_keys(layer)) settings_set.insert(std::move(key));
                    mod.luma_changes_game = mod.luma_changes_game || luma::layer_sets_game(layer);
                    if (layer.path.empty()) continue;
                    const fs::path place = dir / fs::path(from_utf8(layer.path));
                    std::error_code place_error;
                    if (!fs::is_directory(place, place_error)) {
                        mod.problem = "THIS FILE IS DAMAGED";
                        continue;
                    }
                    if (const std::optional<fs::path> merge = child_any_case(place, "merge", true)) {
                        mod.luma_changes_game = true;
                        std::error_code walk_error;
                        std::error_code status_error;
                        for (auto walk = fs::recursive_directory_iterator(*merge, walk_error);
                             !walk_error && walk != fs::recursive_directory_iterator(); walk.increment(walk_error)) {
                            if (!walk->is_regular_file(status_error)) continue;
                            const std::string under = galaxy::generic_path_text(walk->path().lexically_relative(*merge));
                            for (std::string& key : luma::merge_keys(under, read_text(walk->path()))) settings_set.insert(std::move(key));
                        }
                    }
                    // assets/ is the mod's own store (Luma/<id>/...): it changes what the cook writes, never another
                    // mod's paths.
                    if (child_any_case(place, "assets", true)) mod.luma_changes_game = true;
                    // Patches by key change the game's tables; what two mods' patches share the applier names at the cook.
                    if (child_any_case(place, "patches", true)) {
                        mod.luma_changes_game = true;
                        mod.luma_patches = true;
                    }
                    if (std::optional<fs::path> files = child_any_case(place, "files", true)) {
                        mod.luma_changes_game = true;
                        list_files(*files, std::string(), changed_paths[mod.id]);
                        // A movie is a file at its game path (the one form, luma.md 5): the
                        // movie player looks in files/MovieData for <name>.<video kind> (movie_playback.cpp find).
                        if (std::optional<fs::path> movie_data = child_any_case(*files, "MovieData", true)) {
                            mod.luma_movies.push_back(*movie_data);
                        }
                        for (const char* language : kLanguageFolders) {
                            if (child_any_case(*files, language, true)) languages.insert(language);
                        }
                    }
                    if (std::optional<fs::path> textures = child_any_case(place, "textures", true)) {
                        start_texture_sorting();
                        convert_dolphin_textures(*textures, mod.id);
                        (void)galaxy::textures::wait_for_index();
                        mod.luma_textures.push_back(*textures);
                        list_textures(*textures, changed_textures[mod.id]);
                    }
                }
                mod.luma_changes_game = mod.luma_changes_game || luma::manifest_sets_game(*manifest);
                if (!mod.luma_textures.empty()) {
                    const std::string title = mod.pack_title;
                    const std::string author = mod.pack_author;
                    const std::string description = mod.pack_description;
                    mod.textures = true;
                    read_pack(mod, mod.luma_textures.front());
                    start_texture_sorting();
                    update_pack_categories(mod);
                    mod.pack_title = title;
                    mod.pack_author = author;
                    mod.pack_description = description;
                }
                mod.movies = !mod.luma_movies.empty();
                mod.luma = std::make_shared<const luma::Manifest>(std::move(*manifest));
            }
        }
        const std::vector<std::pair<std::string, fs::path>> extras = switch_extra_files(layout, nullptr, &mod.unreadable);
        mod.switch_extras = !extras.empty();
        for (const auto& [disc_path, _host_path] : extras) {
            changed_paths[mod.id].insert(lower(disc_path));
        }
        mod.languages.assign(languages.begin(), languages.end());
        if (!layout.files_root.empty()) list_files(layout.files_root, std::string(), changed_paths[mod.id]);
        for (const fs::path& loose_file : layout.loose) changed_paths[mod.id].insert("name:" + lower(utf8_name(loose_file)));
        if (!layout.textures.empty()) list_textures(layout.textures, changed_textures[mod.id]);
        mod.changed_files = static_cast<unsigned>(changed_paths[mod.id].size());
        mod.changed_textures = static_cast<unsigned>(changed_textures[mod.id].size());
        if (mod.code_patches != 0u) {
            // Its files apply; its code patches never do (code_patch_notes, one per patch, go to the log). LumaLink turns
            // the known ones into tunables when it converts the mod.
            mod.problem = "MOST OF THIS MOD WORKS. " + std::to_string(mod.code_patches) + " CODE CHANGES NEED A NEBULA UPDATE OR A PLUGIN";
        }
        mod.unreadable = mod.unreadable || layout.unreadable;
        if (!mod.package && !mod.riivolution && !mod.files && !mod.textures && !mod.movies && !mod.loose && !mod.switch_extras) {
            mod.problem = mod.unreadable ? kUnreadableMod : "THIS DOESN'T LOOK LIKE A MOD";
        } else if (mod.unreadable && mod.problem.empty()) {
            mod.problem = kUnreadableMod;
        }
        if (!plays_unconverted_mods() && !mod.package && (mod.riivolution || mod.files || mod.loose || mod.switch_extras)) {
            mod.problem = "CONVERT THIS MOD WITH LUMALINK ON A COMPUTER, THEN OPEN THE FILE HERE";
        }
        // A description that could not be read gave no options and no code: what the player chose for them is kept.
        if (s != nullptr && !mod.problem.empty()) {
            mod.kept_choices = choices_not_given(*s, mod.options);
            if (mod.package && mod.luma == nullptr) {
                if (!s->code_ok.empty()) mod.kept_answers += "code_ok=" + s->code_ok + '\n';
                if (!s->code_no.empty()) mod.kept_answers += "code_no=" + s->code_no + '\n';
            }
        }
        if (unread) {
            mod.choices_unread = true;
            if (!mod.mandatory) mod.enabled = mod.saved_enabled = false;
        }
        // A library that comes with the game is part of it: on whatever mods.ini says (it loads only when needed).
        if (built_in(mod)) mod.enabled = true;
        // The player blocked it: off whatever mods.ini says, and why; its page unblocks it.
        if (mod_blocked(mod.id)) {
            mod.enabled = false;
            mod.problem = "YOU BLOCKED THIS MOD. UNBLOCK IT ON ITS PAGE TO USE IT";
        }
        if (first_time && mod.luma) new_mods.insert(mod.id);
        mods.push_back(std::move(mod));
    }
    // A pack's required members are on whenever any of its members is (MODQA-039): a list saved with one off has it
    // on again, at the pack's place (below).
    {
        std::set<std::string> packs_on;
        for (const ModInfo& m : mods) {
            if (!m.pack_id.empty() && m.enabled) packs_on.insert(m.pack_id);
        }
        for (ModInfo& m : mods) {
            if (m.pack_required && !m.enabled && !m.mandatory && !m.shadowed && packs_on.contains(m.pack_id) && !mod_blocked(m.id)) {
                m.enabled = true;
                m.saved_enabled = true;
            }
        }
    }
    // Disabled mods have no place: they follow the enabled ones by name.
    std::stable_sort(mods.begin(), mods.end(), [](const ModInfo& a, const ModInfo& b) {
        if (a.enabled != b.enabled) return a.enabled;
        return a.enabled ? a.order < b.order : lower(a.id) < lower(b.id);
    });
    // Where a mod new to the list asks to go; the player's own order then wins. The top of the list wins, so a mod that loads
    // after another goes above it.
    const auto place_of = [&mods](const std::string& luma_id) {
        return std::find_if(mods.begin(), mods.end(), [&](const ModInfo& m) { return m.enabled && m.luma && m.luma->id == luma_id; });
    };
    for (const std::string& id : new_mods) {
        const auto find_self = [&mods, &id]() { return std::find_if(mods.begin(), mods.end(), [&](const ModInfo& m) { return m.id == id; }); };
        if (find_self() == mods.end() || !find_self()->enabled) continue;
        const std::vector<std::string> after = find_self()->luma->load_after;
        const std::vector<std::string> before = find_self()->luma->load_before;
        for (const std::string& other : after) {
            const auto them = place_of(other);
            const auto self = find_self();
            if (them != mods.end() && self > them) std::rotate(them, self, self + 1);
        }
        for (const std::string& other : before) {
            const auto them = place_of(other);
            const auto self = find_self();
            if (them != mods.end() && self < them) std::rotate(self, self + 1, them + 1);
        }
    }
    // A pack's members that are on load together at the pack's place (its highest member's), in the pack's order
    // (CONTRACT-M1-M2 6: the pack is one row of the list).
    for (std::size_t i = 0; i < mods.size(); ++i) {
        if (mods[i].pack_id.empty() || !mods[i].enabled) continue;
        const std::string pack = mods[i].pack_id;
        const auto member_of_pack = [&pack](const ModInfo& m) { return m.enabled && m.pack_id == pack; };
        const auto rest = std::stable_partition(mods.begin() + static_cast<std::ptrdiff_t>(i), mods.end(), member_of_pack);
        std::stable_sort(mods.begin() + static_cast<std::ptrdiff_t>(i), rest,
                         [](const ModInfo& a, const ModInfo& b) { return a.pack_index < b.pack_index; });
        i = static_cast<std::size_t>(rest - mods.begin()) - 1u;
    }
    // Two copies of one mod on, one of them a modpack's member (MODQA-037: a pack that carries the LumaKit the game has
    // installed): the newer is used, else the higher in the list; the other is off for the session with its own choice
    // kept (`used_instead`), so neither refuses the other. Two copies outside any pack stay the validator's (L802).
    bool set_aside = false;
    for (std::size_t i = 0; i < mods.size(); ++i) {
        if (!mods[i].enabled || mods[i].mandatory || mods[i].shadowed || !mods[i].luma) continue;
        for (std::size_t j = i + 1u; j < mods.size(); ++j) {
            ModInfo& a = mods[i];
            ModInfo& b = mods[j];
            if (!b.enabled || b.mandatory || b.shadowed || !b.luma || b.luma->id != a.luma->id) continue;
            if (a.pack_id.empty() && b.pack_id.empty()) continue;
            const bool b_newer = galaxy::luma::compare_versions(b.luma->version, a.luma->version) > 0;
            ModInfo& unused = b_newer ? a : b;
            unused.used_instead = b_newer ? b.id : a.id;
            unused.shadowed = true;
            unused.enabled = false;
            set_aside = true;
            if (b_newer) break;
        }
    }
    if (set_aside) {
        // The copies set aside join the mods off, by name.
        const auto off = std::stable_partition(mods.begin(), mods.end(), [](const ModInfo& m) { return m.enabled; });
        std::stable_sort(off, mods.end(), [](const ModInfo& a, const ModInfo& b) { return lower(a.id) < lower(b.id); });
    }
    // Dev Mode's mandatory mods stay first, in their order, whatever a new mod's load_after asked.
    std::stable_partition(mods.begin(), mods.end(), [](const ModInfo& m) { return m.mandatory; });
    // What each mod changes, kept with it: the list settles again whenever the player changes it (settle_mods).
    for (ModInfo& mod : mods) {
        mod.own_problem = mod.problem;
        auto changes = std::make_shared<ModChanges>();
        changes->paths = std::move(changed_paths[mod.id]);
        changes->textures = std::move(changed_textures[mod.id]);
        changes->settings = std::move(changed_settings[mod.id]);
        mod.changes = std::move(changes);
    }
    settle_mods(mods);
    if (!renewed.empty() && given == nullptr) store_renewed(file, renewed);
    return mods;
}
}  // namespace

void mark_needs(std::vector<ModInfo>& mods) {
    const auto title = [](const ModInfo& other) { return other.pack_title.empty() ? other.id : other.pack_title; };
    // Again until nothing changes: a mod off for its need takes the mods needing it along.
    const auto find_luma = [&mods](const std::string& luma_id) -> const ModInfo* {
        for (const ModInfo& other : mods) {
            if (other.luma && other.luma->id == luma_id) return &other;
        }
        return nullptr;
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (ModInfo& mod : mods) {
            if (!mod.luma || !mod.problem.empty() || !mod.enabled) continue;
            for (const luma::Dependency& need : mod.luma->needs) {
                const ModInfo* const them = find_luma(need.id);
                if (them == nullptr || !them->enabled || !them->problem.empty()) {
                    mod.problem = "THIS MOD NEEDS: " + (them != nullptr ? title(*them) : need.id);
                } else if (const int where = luma::version_in_range(them->luma->version, need.version); where < 0) {
                    mod.problem = "THIS MOD NEEDS A NEWER VERSION OF: " + title(*them);
                } else if (where > 0) {
                    mod.problem = "THIS MOD NEEDS: " + title(*them) + " " + need.version;
                }
                if (!mod.problem.empty()) break;
            }
            if (mod.problem.empty()) {
                for (const luma::Dependency& conflict : mod.luma->conflicts) {
                    const ModInfo* const them = find_luma(conflict.id);
                    if (them != nullptr && them != &mod && them->enabled && them->problem.empty()) {
                        mod.problem = "THIS MOD CAN'T RUN WITH: " + title(*them);
                        break;
                    }
                }
            }
            changed = changed || !mod.problem.empty();
        }
    }
}

void settle_mods(std::vector<ModInfo>& mods) {
    static const ModChanges kNone;
    const auto changes_of = [](const ModInfo& mod) -> const ModChanges& { return mod.changes ? *mod.changes : kNone; };
    for (ModInfo& mod : mods) {
        mod.problem = mod.own_problem;
        mod.overlaps.clear();
    }
    const auto title = [](const ModInfo& other) { return other.pack_title.empty() ? other.id : other.pack_title; };
    // Another copy of a mod on, what a mod needs and what it can't run with are the validator's (L800 to L802, each
    // start: modlog::check_packages, which leaves out every mod refused, and the mods needing it, as the host's
    // own pass did). Here only what the validator does not know: one family of saves at a time, the higher on the list
    // has them. In one walk (M-101): a mod is refused by the first mod above it, on and with no problem, whose family
    // differs from its own: the first such mod above, or else the first one above whose family differs from that one's.
    const ModInfo* first = nullptr;   // the highest mod on, with no problem and a family of its own
    std::string first_tag;
    const ModInfo* second = nullptr;  // the highest such mod of another family than `first`'s
    for (ModInfo& mod : mods) {
        const std::string tag = mod.enabled ? own_saves_tag(mod) : std::string();
        if (mod.luma && mod.problem.empty() && mod.enabled && !tag.empty()) {
            const ModInfo* above = first != nullptr && first_tag != tag ? first : second;
            if (above != nullptr) mod.problem = "THIS MOD CAN'T RUN WITH: " + title(*above);
        }
        if (!mod.enabled || !mod.problem.empty() || tag.empty()) continue;
        if (first == nullptr) {
            first = &mod;
            first_tag = tag;
        } else if (second == nullptr && tag != first_tag) {
            second = &mod;
        }
    }
    for (std::size_t i = 0; i < mods.size(); ++i) mods[i].order = static_cast<unsigned>(i + 1u);
    // Overlaps between enabled mods: the same disc file (a file name alone matches any path ending in it), texture or
    // setting. Each thing a mod changes is looked up once among every mod's (M-101): the work grows with what the mods
    // change and with the overlaps found, not with the square of the list.
    const auto base = [](std::string_view path) {
        if (path.starts_with("name:")) return path.substr(5);
        const std::size_t slash = path.rfind('/');
        return slash == std::string_view::npos ? path : path.substr(slash + 1u);
    };
    using Index = std::unordered_map<std::string_view, std::vector<std::uint32_t>>;
    Index paths;       // a path, as written: the mods changing it
    Index any_named;   // a file name: the mods changing a path that ends in it, or naming it alone
    Index named;       // a file name: the mods naming it alone ("name:x")
    Index textures;
    Index settings;
    Index cells_of;    // "cell\t<row>\t": the mods changing a cell of that row
    const auto add = [](Index& index, std::string_view key, std::uint32_t mod) {
        std::vector<std::uint32_t>& list = index[key];
        if (list.empty() || list.back() != mod) list.push_back(mod);
    };
    for (std::uint32_t j = 0; j < mods.size(); ++j) {
        if (!in_use(mods[j])) continue;
        const ModChanges& c = changes_of(mods[j]);
        for (const std::string& path : c.paths) {
            add(paths, path, j);
            add(any_named, base(path), j);
            if (path.starts_with("name:")) add(named, base(path), j);
        }
        for (const std::string& name : c.textures) add(textures, name, j);
        for (const std::string& key : c.settings) {
            add(settings, key, j);
            if (!key.starts_with("cell\t")) continue;
            for (std::size_t tab = key.find('\t', 5u); tab != std::string::npos; tab = key.find('\t', tab + 1u)) {
                add(cells_of, std::string_view(key).substr(0, tab + 1u), j);
            }
        }
    }
    static const std::vector<std::uint32_t> kNobody;
    const auto of = [](const Index& index, std::string_view key) -> const std::vector<std::uint32_t>& {
        const auto at = index.find(key);
        return at != index.end() ? at->second : kNobody;
    };
    // One mod's counts against each other mod: what it was counted for last (a mod counts once for each thing).
    struct Count {
        unsigned files = 0, textures = 0, settings = 0;
        std::size_t last = SIZE_MAX;
    };
    std::vector<Count> counts(mods.size());
    std::vector<std::uint32_t> touched;
    for (std::uint32_t i = 0; i < mods.size(); ++i) {
        if (!in_use(mods[i])) continue;
        const ModChanges& c = changes_of(mods[i]);
        std::size_t thing = 0;
        const auto count = [&](const std::vector<std::uint32_t>& list, unsigned Count::*field) {
            for (const std::uint32_t j : list) {
                if (j == i || counts[j].last == thing) continue;
                if (counts[j].files == 0u && counts[j].textures == 0u && counts[j].settings == 0u) touched.push_back(j);
                counts[j].last = thing;
                ++(counts[j].*field);
            }
        };
        for (const std::string& path : c.paths) {
            ++thing;
            count(of(paths, path), &Count::files);
            // A file name alone against a full path.
            count(path.starts_with("name:") ? of(any_named, base(path)) : of(named, base(path)), &Count::files);
        }
        for (const std::string& name : c.textures) {
            ++thing;
            count(of(textures, name), &Count::textures);
        }
        // Settings: the same key, or a row one of them removes and the other changes a cell of.
        for (const std::string& key : c.settings) {
            ++thing;
            count(of(settings, key), &Count::settings);
            if (key.starts_with("cell\t")) count(of(settings, "row" + key.substr(4, key.rfind('\t') - 4)), &Count::settings);
            if (key.starts_with("row\t")) count(of(cells_of, "cell" + key.substr(3) + "\t"), &Count::settings);
        }
        std::sort(touched.begin(), touched.end());
        for (const std::uint32_t j : touched) {
            ModOverlap overlap;
            overlap.other = mods[j].id;
            overlap.other_above = j < i;
            overlap.files = counts[j].files;
            overlap.textures = counts[j].textures;
            overlap.settings = counts[j].settings;
            mods[i].overlaps.push_back(std::move(overlap));
            counts[j] = Count{};
        }
        touched.clear();
    }
}

namespace {

// One mod on or off: on at the top, off among the others off by name.
void set_one_enabled(std::vector<ModInfo>& mods, std::size_t index, bool enabled) {
    ModInfo mod = std::move(mods[index]);
    mods.erase(mods.begin() + static_cast<std::ptrdiff_t>(index));
    mod.enabled = enabled;
    auto at = mods.begin();
    if (!enabled) {
        const std::string name = lower(mod.id);
        at = std::find_if(mods.begin(), mods.end(), [&](const ModInfo& m) { return !m.enabled && name < lower(m.id); });
    }
    mods.insert(at, std::move(mod));
    for (std::size_t i = 0; i < mods.size(); ++i) mods[i].order = static_cast<unsigned>(i + 1u);
}

}  // namespace

void set_mod_enabled(std::vector<ModInfo>& mods, std::size_t index, bool enabled, const std::set<std::string>* blocked) {
    const auto mod_blocked = [blocked](const std::string& id) {
        return blocked != nullptr ? blocked->contains(id) : galaxy::mods::mod_blocked(id);
    };
    if (index >= mods.size() || mods[index].enabled == enabled) return;
    if (mods[index].mandatory || mods[index].shadowed) return;  // Dev Mode's: on, and off, for the session
    const std::string id = mods[index].id;
    const std::string pack = mods[index].pack_id;
    const bool required = mods[index].pack_required;
    set_one_enabled(mods, index, enabled);
    // A pack's required members are on whenever any of its members is (pack.json "required", MODQA-039): one turned on
    // turns them on; a required one turned off turns the whole pack off.
    if (pack.empty() || !(enabled || required)) return;
    for (bool more = true; more;) {
        more = false;
        for (std::size_t i = 0; i < mods.size(); ++i) {
            const ModInfo& m = mods[i];
            if (m.pack_id != pack || m.id == id || m.mandatory || m.shadowed) continue;
            if (enabled ? (m.pack_required && !m.enabled && !mod_blocked(m.id)) : m.enabled) {
                set_one_enabled(mods, i, enabled);
                more = true;
                break;
            }
        }
    }
    if (enabled) keep_pack_order(mods, pack);
}

void keep_pack_order(std::vector<ModInfo>& mods, std::string_view pack_id) {
    if (pack_id.empty()) return;
    const auto member = [pack_id](const ModInfo& m) { return m.enabled && !m.mandatory && !m.shadowed && m.pack_id == pack_id; };
    const auto first = std::find_if(mods.begin(), mods.end(), member);
    if (first == mods.end()) return;
    const auto place = first - mods.begin();
    std::vector<ModInfo> members;
    for (auto it = first; it != mods.end();) {
        if (member(*it)) {
            members.push_back(std::move(*it));
            it = mods.erase(it);
        } else {
            ++it;
        }
    }
    std::stable_sort(members.begin(), members.end(), [](const ModInfo& a, const ModInfo& b) { return a.pack_index < b.pack_index; });
    mods.insert(mods.begin() + place, std::make_move_iterator(members.begin()), std::make_move_iterator(members.end()));
    for (std::size_t i = 0; i < mods.size(); ++i) mods[i].order = static_cast<unsigned>(i + 1u);
}

std::vector<OptionReset> option_resets() {
    const std::lock_guard<std::mutex> lock(g_resets_lock);
    return g_resets;
}

bool text_option_fits(std::string_view text, std::uint32_t max_length) noexcept {
    std::uint32_t points = 0u;
    for (std::size_t i = 0; i < text.size();) {
        const auto b = static_cast<unsigned char>(text[i]);
        std::size_t more = 0u;
        std::uint32_t point = 0u;
        if (b < 0x80u) {
            point = b;
        } else if ((b & 0xE0u) == 0xC0u) {
            more = 1u;
            point = b & 0x1Fu;
        } else if ((b & 0xF0u) == 0xE0u) {
            more = 2u;
            point = b & 0x0Fu;
        } else if ((b & 0xF8u) == 0xF0u) {
            more = 3u;
            point = b & 0x07u;
        } else {
            return false;
        }
        if (i + more >= text.size()) return false;  // cut short
        for (std::size_t k = 1; k <= more; ++k) {
            const auto c = static_cast<unsigned char>(text[i + k]);
            if ((c & 0xC0u) != 0x80u) return false;
            point = (point << 6u) | (c & 0x3Fu);
        }
        // Shortest form only, no surrogates, nothing past U+10FFFF; no control characters (C0, DEL, C1).
        static constexpr std::uint32_t kLeast[4] = {0u, 0x80u, 0x800u, 0x10000u};
        if (point < kLeast[more] || (point >= 0xD800u && point <= 0xDFFFu) || point > 0x10FFFFu) return false;
        if (point < 0x20u || (point >= 0x7Fu && point <= 0x9Fu)) return false;
        if (++points > max_length) return false;
        i += more + 1u;
    }
    return true;
}

namespace {

// mods.ini's text; the members of `reset_pack` (when not empty) keep only the answers.
std::string settings_text(std::span<const ModInfo> mods, std::string_view reset_pack);
// A mod's choices (text, texture categories, options) and its answers (code, permissions, install), as mods.ini lines.
void write_choices(std::ostream& out, const ModInfo& mod);
void write_answers(std::ostream& out, const ModInfo& mod);

// The profiles' folder, beside mods.ini.
fs::path profiles_folder() {
    Settings& s = settings();
    const std::lock_guard<std::mutex> lock(s.mutex);
    return s.folder.empty() ? fs::path() : s.folder / ".profiles";
}

fs::path profile_file(unsigned n) {
    const fs::path folder = profiles_folder();
    return folder.empty() ? fs::path() : folder / (std::to_string(n) + ".ini");
}

// A mods.ini as its sections in order: the section's line as written ("[<escaped id>]") and its lines.
struct IniSection {
    std::string head;
    std::vector<std::string> lines;
};

std::vector<IniSection> ini_sections(const std::string& text) {
    std::vector<IniSection> sections;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() >= 2u && line.front() == '[' && line.back() == ']') {
            sections.push_back({line, {}});
        } else if (!sections.empty() && !line.empty() && line[0] != ';' && line[0] != '#') {
            sections.back().lines.push_back(line);
        }
    }
    return sections;
}

// An answer's line (kept whatever the profile): code_ok, code_no, install.ask, permission.<name>.
bool answer_line(std::string_view line) {
    return line.starts_with("code_ok=") || line.starts_with("code_no=") || line.starts_with("install.ask=") ||
           line.starts_with("permission.");
}

bool choice_order_line(std::string_view line) {
    return line.starts_with("enabled=") || line.starts_with("order=");
}

// `text` with the sections `file` has of mods it has none for: a listing that missed a mod's folder (a virus scan, a slow
// drive) never drops the player's place, choices and answers for it. Nullopt: the file is there and cannot be read now.
std::optional<std::string> with_mods_not_listed(std::string text, const fs::path& file) {
    const std::optional<std::string> now = settings_file_text(file);
    if (!now) return std::nullopt;
    std::set<std::string> listed;
    for (const IniSection& section : ini_sections(text)) listed.insert(section.head);
    for (const IniSection& section : ini_sections(*now)) {
        if (!listed.insert(section.head).second) continue;
        text += section.head + '\n';
        for (const std::string& line : section.lines) text += line + '\n';
    }
    return text;
}

// A list made without the player's mods.ini or blocklist (ModInfo::choices_unread).
bool made_unread(std::span<const ModInfo> list) {
    return std::any_of(list.begin(), list.end(), [](const ModInfo& mod) { return mod.choices_unread; });
}

// The marker of a pack's Copy Vanilla Save Here in its save folder.
constexpr std::string_view kMainSaveCopy = ".copy-main-save";

}  // namespace

std::string mod_settings_text(std::span<const ModInfo> mods) { return settings_text(mods, {}); }

namespace {
// mods.ini written now: save_mod_settings, and the proposed list's own two writes (mod_stack.h).
bool write_mod_list(std::span<const ModInfo> mods) {
    const fs::path file = mods_settings_file();
    if (file.empty() || made_unread(mods)) return false;
    const std::lock_guard<std::mutex> writing(settings::files_mutex());
    const std::optional<std::string> text = with_mods_not_listed(mod_settings_text(mods), file);
    return text && io::write_file_atomically(file, *text);
}
}  // namespace

bool save_mod_settings(std::span<const ModInfo> mods, ui::EngineCaller) { return write_mod_list(mods); }

std::string mod_profile_text(std::span<const ModInfo> mods) {
    std::ostringstream out;
    out << "; Nebula mod profile: the mods on, in their order (1 is the top and wins), with their choices.\n";
    unsigned order = 0;
    for (const ModInfo& mod : mods) {
        // A library that comes with the game is on whatever a list says (built_in): no choice of the player's. Written
        // here it was on in Vanilla too, so Vanilla matched no profile and PROFILE stuck on the own list it then kept
        // (MODQA-006).
        if (mod.mandatory || built_in(mod) || !(mod.shadowed ? mod.saved_enabled : mod.enabled)) continue;
        out << '[' << escape_key(mod.id) << "]\nenabled=1\norder=" << ++order << '\n';
        write_choices(out, mod);
    }
    return out.str();
}

std::vector<unsigned> mod_profiles() {
    std::vector<unsigned> found;
    const fs::path folder = profiles_folder();
    std::error_code error;
    if (folder.empty()) return found;
    for (auto it = fs::directory_iterator(folder, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = galaxy::path_text(it->path().filename());
        if (!name.ends_with(".ini") || name.size() < 5u || name.size() > 6u) continue;
        const std::string number = name.substr(0, name.size() - 4u);
        if (number.find_first_not_of("0123456789") != std::string::npos || (number.size() > 1u && number[0] == '0')) continue;
        const unsigned n = static_cast<unsigned>(std::stoul(number));
        if (n <= kMostProfiles) found.push_back(n);
    }
    std::sort(found.begin(), found.end());
    return found;
}

unsigned save_mod_profile(std::span<const ModInfo> mods) {
    const std::vector<unsigned> taken = mod_profiles();
    for (unsigned n = 1; n <= kMostProfiles; ++n) {
        if (std::find(taken.begin(), taken.end(), n) != taken.end()) continue;
        std::error_code error;
        fs::create_directories(profiles_folder(), error);
        return io::write_file_atomically(profile_file(n), mod_profile_text(mods)) ? n : 0u;
    }
    return 0u;
}

bool delete_mod_profile(unsigned n) {
    const fs::path file = n <= kMostProfiles ? profile_file(n) : fs::path();
    std::error_code error;
    return !file.empty() && fs::remove(file, error) && !error;
}

namespace {
std::set<std::string> shipped_ids();

// A profile's text as matching compares it: its mods in order with their choices, the libraries that come with the game
// left out with the order lines that counted them. A profile saved by drop 14 or 15 lists LumaKit (MODQA-006).
std::string profile_compared(const std::string& text) {
    std::set<std::string> shipped;
    for (const std::string& id : shipped_ids()) shipped.insert('[' + escape_key(id) + ']');
    std::string out;
    for (const IniSection& section : ini_sections(text)) {
        if (shipped.count(section.head) != 0u) continue;
        out += section.head;
        out += '\n';
        for (const std::string& line : section.lines) {
            if (line.starts_with("order=")) continue;
            out += line;
            out += '\n';
        }
    }
    return out;
}
}  // namespace

std::optional<unsigned> matching_mod_profile(std::span<const ModInfo> mods) {
    const std::string text = mod_profile_text(mods);
    if (text.find('[') == std::string::npos) return kVanilla;
    const std::string compared = profile_compared(text);
    // A numbered profile before the own list kept (the same choices are named by the profile the player saved).
    std::vector<unsigned> profiles = mod_profiles();
    std::stable_partition(profiles.begin(), profiles.end(), [](unsigned n) { return n != kOwnList; });
    for (const unsigned n : profiles) {
        if (profile_compared(read_text(profile_file(n))) == compared) return n;
    }
    return std::nullopt;
}

std::optional<unsigned> profile_of(const ModSettings& settings) {
    const std::optional<unsigned> found = matching_mod_profile(settings.list);
    if (found || settings.own_list.empty()) return found;
    if (profile_compared(settings.own_list) == profile_compared(mod_profile_text(settings.list))) return kOwnList;
    return std::nullopt;
}

bool take_profile(ModSettings& settings, unsigned n) {
    if (made_unread(settings.list)) return false;  // the list is not the player's: no profile is laid over it
    std::vector<IniSection> profile;
    if (n == kOwnList && !settings.own_list.empty()) {
        profile = ini_sections(settings.own_list);
    } else if (n != kVanilla) {
        const fs::path source = n <= kMostProfiles ? profile_file(n) : fs::path();
        std::error_code error;
        if (source.empty() || !fs::is_regular_file(source, error)) return false;
        const std::optional<std::string> text = settings_file_text(source);
        if (!text) return false;  // held: not an empty profile, which would turn every mod off
        profile = ini_sections(*text);
    }
    if (!profile_of(settings)) {
        // A held profile reads as matching nothing: the list may be that profile, and the player's kept list stays.
        for (const unsigned at : mod_profiles()) {
            if (!settings_file_text(profile_file(at))) return false;
        }
        settings.own_list = mod_profile_text(settings.list);
    }
    const std::vector<IniSection> current = ini_sections(mod_settings_text(settings.list));
    std::ostringstream out;
    out << "; Nebula mods: their place in the list (order 1 is the top and wins), on/off and choices.\n";
    unsigned order = 0;
    std::set<std::string> written;
    // The profile's mods first, in its order, with its choices and the player's answers.
    for (const IniSection& section : profile) {
        if (!written.insert(section.head).second) continue;
        out << section.head << "\nenabled=1\norder=" << ++order << '\n';
        for (const std::string& line : section.lines) {
            if (!answer_line(line) && !choice_order_line(line)) out << line << '\n';
        }
        const auto was = std::find_if(current.begin(), current.end(), [&](const IniSection& c) { return c.head == section.head; });
        if (was == current.end()) continue;
        for (const std::string& line : was->lines) {
            if (answer_line(line)) out << line << '\n';
        }
    }
    // Every other mod off, in its place after them, its choices and answers as they were.
    for (const IniSection& section : current) {
        if (!written.insert(section.head).second) continue;
        out << section.head << "\nenabled=0\norder=" << ++order << '\n';
        for (const std::string& line : section.lines) {
            if (!choice_order_line(line)) out << line << '\n';
        }
    }
    // And every installed mod mods.ini has no line for yet: one with none is on by default (a .luma, a pack's member on
    // by default), so it stayed on in Vanilla and in every profile without it (Dev Mode's toolkit is never written).
    for (const ModInfo& mod : settings.list) {
        if (mod.mandatory) continue;
        const std::string head = "[" + escape_key(mod.id) + "]";
        if (!written.insert(head).second) continue;
        out << head << "\nenabled=0\norder=" << ++order << '\n';
    }
    const DraftFiles draft{out.str(), &settings.blocked};
    settings.list = scan({}, &draft);
    return true;
}

namespace {

const luma::Option* manifest_option(const ModInfo& mod, std::string_view key) {
    if (!mod.luma) return nullptr;
    for (const luma::Option& entry : mod.luma->options) {
        if (entry.id == key) return &entry;
    }
    return nullptr;
}

}  // namespace

std::optional<std::string> mod_option_value(const ModInfo& mod, std::string_view key) {
    const luma::Option* const entry = manifest_option(mod, key);
    if (entry == nullptr || entry->kind == "key" || entry->kind == "button") return std::nullopt;
    for (const ModOption& option : mod.options) {
        if (option.key != key) continue;
        if (entry->kind == "choice" || entry->kind == "toggle") {
            const std::string id = option.selected != 0u && option.selected <= option.choice_ids.size()
                                       ? option.choice_ids[option.selected - 1u]
                                       : std::string("off");
            if (entry->kind == "toggle") return std::string(id == "on" ? "1" : "0");
            return id;
        }
        if (entry->kind == "text" && option.text.empty()) return entry->fallback;
        return option.text;
    }
    return std::nullopt;
}

bool set_mod_option(ModInfo& mod, std::string_view key, std::string_view value) {
    const luma::Option* const entry = manifest_option(mod, key);
    if (entry == nullptr) return false;
    for (ModOption& option : mod.options) {
        if (option.key != key) continue;
        if (entry->kind == "choice" || entry->kind == "toggle") {
            const std::string_view id = entry->kind == "toggle" ? std::string_view(value == "1" ? "on" : "off") : value;
            const auto found = std::find(option.choice_ids.begin(), option.choice_ids.end(), id);
            option.selected = found == option.choice_ids.end() ? 0u : static_cast<unsigned>(found - option.choice_ids.begin()) + 1u;
            // A given list may not have the manifest's default: its first stands then.
            if (option.selected == 0u && option.must_choose && !option.choice_ids.empty()) option.selected = 1u;
        } else {
            option.text = value;
        }
        return true;
    }
    return false;
}

void reset_mod_options(ModInfo& mod) {
    if (!mod.luma) return;
    for (const luma::Option& entry : mod.luma->options) {
        if (entry.kind == "key" || entry.kind == "button") continue;
        if (entry.kind == "text") {
            (void)set_mod_option(mod, entry.id, {});
        } else if (entry.kind == "toggle") {
            (void)set_mod_option(mod, entry.id, entry.fallback == "on" ? "1" : "0");
        } else {
            (void)set_mod_option(mod, entry.id, entry.fallback);
        }
    }
}

void reset_pack(ModSettings& settings, std::string_view pack_id) {
    if (pack_id.empty()) return;
    const DraftFiles draft{settings_text(settings.list, pack_id), &settings.blocked};
    const std::vector<ModInfo> fresh = scan({}, &draft);
    for (ModInfo& mod : settings.list) {
        if (mod.pack_id != pack_id) continue;
        const auto it = std::find_if(fresh.begin(), fresh.end(), [&](const ModInfo& m) { return m.id == mod.id; });
        if (it == fresh.end()) continue;
        mod.enabled = it->enabled;
        mod.own_text = it->own_text;
        mod.categories_off = it->categories_off;
        mod.options = it->options;
    }
}

std::set<std::string> save_copies_of(std::span<const ModInfo> list) {
    std::set<std::string> asked;
    for (const ModInfo& mod : list) {
        if (!mod.pack_id.empty() && !asked.contains(mod.pack_id) && main_save_copy_requested(mod.pack_id)) asked.insert(mod.pack_id);
    }
    return asked;
}

bool mod_settings_files(const ModSettings& next, const ModSettings& now, std::vector<settings::StagedFile>& files) {
    const fs::path file = mods_settings_file();
    if (file.empty()) return false;
    const bool unread = made_unread(next.list) || made_unread(now.list);
    if (std::string text = mod_settings_text(next.list); text != mod_settings_text(now.list)) {
        std::optional<std::string> kept = unread ? std::nullopt : with_mods_not_listed(std::move(text), file);
        if (!kept) return false;
        files.push_back({file, std::move(*kept)});
    }
    if (unread && next.blocked != now.blocked) return false;
    if (next.blocked != now.blocked) {
        for (const std::string& id : next.blocked) {
            if (id.empty() || id.find_first_of("\r\n") != std::string::npos) return false;
        }
        files.push_back({blocked_file(), blocked_text(next.blocked)});
    }
    if (!next.own_list.empty() && next.own_list != now.own_list) {
        const fs::path own = profile_file(kOwnList);
        std::error_code error;
        fs::create_directories(own.parent_path(), error);
        if (own.empty() || error) return false;
        files.push_back({own, next.own_list});
    }
    const auto marker = [](const std::string& pack) { return saves_of("packs/" + pack) / kMainSaveCopy; };
    for (const std::string& pack : next.save_copies) {
        if (now.save_copies.contains(pack)) continue;
        if (!safe_path_part(pack)) return false;
        std::error_code error;
        fs::create_directories(marker(pack).parent_path(), error);
        if (error) return false;
        files.push_back({marker(pack), "copy the main save here at the next start\n"});
    }
    for (const std::string& pack : now.save_copies) {
        if (!next.save_copies.contains(pack) && safe_path_part(pack)) files.push_back({marker(pack), {}, true});
    }
    return true;
}

void set_mods(const ModSettings& next, const ui::CommitToken&) {
    const std::lock_guard<std::mutex> lock(s_blocked_mutex);
    s_blocked = next.blocked;
    s_blocked_read = true;
}

bool main_save_copy_requested(std::string_view pack_id) {
    if (pack_id.empty() || !safe_path_part(pack_id)) return false;
    std::error_code error;
    return fs::is_regular_file(saves_of("packs/" + std::string(pack_id)) / kMainSaveCopy, error);
}

bool main_save_copy_waits(const fs::path& save_folder) {
    std::error_code error;
    return !save_folder.empty() && fs::is_regular_file(save_folder / kMainSaveCopy, error);
}

bool take_main_save_copy(const fs::path& save_folder) {
    std::error_code error;
    const fs::path marker = save_folder / kMainSaveCopy;
    if (save_folder.empty() || !fs::is_regular_file(marker, error)) return false;
    return fs::remove(marker, error) && !error;
}

namespace {

std::string settings_text(std::span<const ModInfo> mods, std::string_view reset_pack) {
    std::ostringstream out;
    out << "; Nebula mods: their place in the list (order 1 is the top and wins), on/off and choices.\n";
    for (const ModInfo& mod : mods) {
        if (mod.mandatory) continue;  // Dev Mode's, for the session only
        const bool reset = !reset_pack.empty() && mod.pack_id == reset_pack;
        out << '[' << escape_key(mod.id) << "]\n";
        if (!reset) {
            out << "enabled=" << ((mod.shadowed ? mod.saved_enabled : mod.enabled) ? 1 : 0) << '\n';
            out << "order=" << mod.order << '\n';
        }
        write_answers(out, mod);
        if (!reset) write_choices(out, mod);
    }
    return out.str();
}

void write_answers(std::ostream& out, const ModInfo& mod) {
    if (mod.code_allowed) out << "code_ok=" << mod.code_token << '\n';
    if (mod.code_declined) out << "code_no=" << mod.code_token << '\n';
    if (mod.install_ask_never) out << "install.ask=no\n";
    out << mod.kept_answers;
    // Answers for the permissions it declares now, with the digest each was given for (a stale one is asked again);
    // an answer for a permission it no longer declares is dropped here. A mod whose manifest was not read this start
    // keeps every answer as read (consent.md 1.2).
    const auto write_answer = [&out](const std::string& name, const PermissionAnswer& answer) {
        out << "permission." << escape_key(name) << '=' << (answer.granted ? "yes " : "no ") << answer.digest << '\n';
    };
    if (mod.luma != nullptr) {
        for (const luma::Permission& permission : mod.luma->permissions) {
            const auto answer = mod.permission_answers.find(permission.name);
            if (answer == mod.permission_answers.end()) continue;
            write_answer(permission.name, answer->second);
        }
        // And the servers the player allowed it (net.internet's request_host), which no manifest declares.
        for (const auto& [name, answer] : mod.permission_answers) {
            if (name.starts_with("net.host:")) write_answer(name, answer);
        }
    } else {
        for (const auto& [name, answer] : mod.permission_answers) {
            write_answer(name, answer);
        }
    }
}

void write_choices(std::ostream& out, const ModInfo& mod) {
    if (!mod.own_text) out << "text=game\n";
    if (mod.categories_off != 0u) out << "textures_off=" << mod.categories_off << '\n';
    out << mod.kept_choices;
    for (const ModOption& o : mod.options) {
        if (o.kind == "text" || o.kind == "key") {
            // A key option is bound in input's store, not here; an empty text is the default's.
            if (o.kind == "text" && !o.text.empty()) out << "text." << escape_key(o.key) << '=' << escape_key(o.text) << '\n';
            continue;
        }
        if (o.kind == "button") continue;
        if (o.kind == "number" || o.kind == "color" || o.kind == "mii") {
            // The value itself (a range has no choice to number); no Mii is the default's.
            if (!o.text.empty()) out << "choice." << escape_key(o.key) << '=' << o.text << '\n';
            continue;
        }
        out << "option." << escape_key(o.key) << '=' << o.selected << '\n';
        if (!o.choice_ids.empty()) {
            out << "choice." << escape_key(o.key) << '=' << (o.selected != 0u && o.selected <= o.choice_ids.size() ? o.choice_ids[o.selected - 1u] : std::string("off")) << '\n';
        }
    }
}

}  // namespace

bool changes_game_files(const ModInfo& mod) noexcept {
    return mod.riivolution || mod.files || mod.loose || mod.luma_changes_game || mod.switch_extras;
}

std::vector<std::filesystem::path> texture_folders(std::span<const ModInfo> mods) {
    std::vector<std::filesystem::path> out;
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) {
        if (!in_use(*it) || !it->textures) continue;
        out.insert(out.end(), it->luma_textures.begin(), it->luma_textures.end());
        const ModLayout layout = layout_of(it->path);
        if (!layout.textures.empty()) out.push_back(layout.textures);
    }
    return out;
}

std::vector<std::uint32_t> texture_folder_categories_off(std::span<const ModInfo> mods) {
    std::vector<std::uint32_t> out;
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) {
        if (!in_use(*it) || !it->textures) continue;
        out.insert(out.end(), it->luma_textures.size(), it->categories_off);
        if (!layout_of(it->path).textures.empty()) out.push_back(it->categories_off);
    }
    return out;
}

void set_unknown_texture_said(void (*said)(const std::string& mod_id, const std::string& file)) {
    std::vector<std::pair<std::string, std::string>> before;
    {
        const std::lock_guard<std::mutex> lock(g_unknown_lock);
        g_unknown_said = said;
        before.assign(g_unknown.begin(), g_unknown.end());
    }
    if (said == nullptr) return;
    for (const auto& [mod_id, file] : before) said(mod_id, file);
}

bool update_pack_categories(ModInfo& mod) {
    if (mod.pack_textures == nullptr || mod.categories_final) return false;
    const bool sorted = galaxy::textures::index_ready();
    galaxy::textures::CategoryCounts counts{};
    unsigned game_textures = 0;
    for (const PackTexture& texture : *mod.pack_textures) {
        std::optional<galaxy::textures::Category> category;
        if (const galaxy::textures::TextureName* const known = galaxy::textures::find_name(texture.hash)) {
            category = known->category;
            ++game_textures;
        } else {
            if (texture.folder_category < galaxy::textures::kCategoryCount) {
                category = static_cast<galaxy::textures::Category>(texture.folder_category);
            }
            // A .luma's picture for a texture the game has no texture of that name for: that picture is left out, said
            // once a run in the mod log naming the mod and the file (MODQA-036). The rest of the mod is used as it is.
            if (sorted && mod.package) unknown_texture_once(mod.id, texture.file);
        }
        ++counts[static_cast<std::size_t>(category.value_or(galaxy::textures::Category::Other))];
    }
    const bool changed = counts != mod.category_textures || game_textures != mod.game_textures;
    mod.category_textures = counts;
    mod.game_textures = game_textures;
    mod.categories_final = sorted;
    // A texture pack (not a .luma) with none of this game's textures is for another game (or another release's other
    // art); a Dolphin pack's are in its .dolphin/ then, not among its pictures. A .luma's own pictures are each said in the
    // log instead, and never keep its other changes out; nor do pictures beside loose files.
    if (sorted && !mod.package && !mod.loose && game_textures == 0u && (!mod.pack_textures->empty() || mod.pack_unmatched) &&
        mod.own_problem.empty()) {
        mod.own_problem = "THESE TEXTURES ARE FOR ANOTHER GAME";
        if (mod.problem.empty()) mod.problem = mod.own_problem;
    }
    return changed || sorted;
}

void set_mods_store_file(const std::filesystem::path& store) {
    Settings& s = settings();
    const std::lock_guard<std::mutex> lock(s.mutex);
    s.store = store;
}

std::vector<std::filesystem::path> movie_folders(std::span<const ModInfo> mods) {
    std::vector<std::filesystem::path> out;
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) {
        if (!in_use(*it) || !it->movies) continue;
        // A .luma's layers' files/MovieData in its order (the last wins), then a folder's own movies/.
        out.insert(out.end(), it->luma_movies.begin(), it->luma_movies.end());
        const ModLayout layout = layout_of(it->path);
        if (!layout.movies.empty()) out.push_back(layout.movies);
    }
    return out;
}

namespace {

// Where a disc file name (`name`: "Mario.arc"; `stored`, its store name in lower case) is in a store, archives as files:
// each place's folder in the store with `name` after it, a disc path as plans take.
void find_names(const galaxy::assets::AssetStore& store, std::int32_t folder, const std::string& path,
                const std::string& name, const std::string& stored, std::vector<std::string>& out) {
    const std::optional<galaxy::assets::Entry> self = store.entry(folder);
    if (!self) return;
    for (std::uint32_t c = 0; c < self->children; ++c) {
        const std::optional<galaxy::assets::Entry> child = store.child(folder, c);
        if (!child || child->name == nullptr) continue;
        const std::string child_name(child->name);
        if (lower(child_name) == stored) out.push_back(path + "/" + name);
        if (child->folder && !child->archive) {
            find_names(store, child->index, path + "/" + child_name, name, stored, out);
        }
    }
}

// A layer's (or the manifest's own) rows into the plan.
void add_layer_rows(ModPlan& plan, const ModInfo& mod, const std::string& language, const luma::Rows& rows) {
    for (const auto& [key, value] : rows.story) {
        plan.rows.story[key] = value;
    }
    for (const auto& [id, words] : rows.text) {
        const auto like = rows.text_like.find(id);
        plan.rows.texts.push_back({id, words.in(luma::language_code(language)), like != rows.text_like.end() ? like->second : std::string()});
    }
    for (const luma::Galaxy& galaxy : rows.galaxies) {
        plan.rows.galaxies.push_back({mod.id, galaxy.name, galaxy.map_pane, galaxy.open_conditions, galaxy.stars_to_open, galaxy.dome, galaxy.hungry_slot, galaxy.hungry_star_bits, galaxy.has_map_position, galaxy.map_x, galaxy.map_y});
    }
    for (const luma::Music& track : rows.music) {
        MusicToAdd row{mod.id, track.name, track.file, {}};
        for (const luma::MusicPlace& place : track.places) row.places.push_back({place.stage, place.scenario, place.change_area});
        plan.rows.music.push_back(std::move(row));
    }
    for (const luma::EventFlag& flag : rows.event_flags) {
        plan.rows.event_flags.push_back({mod.id, flag.name, flag.kind, flag.a, flag.b, flag.first, flag.second});
    }
    for (const luma::CometSchedule& dome : rows.comet_schedule) {
        plan.rows.comets.push_back({mod.id, dome.dome, dome.comets});
    }
}

}  // namespace

namespace {
std::mutex g_shipped_mutex;
std::set<std::string> g_shipped;

std::set<std::string> shipped_ids() {
    const std::lock_guard<std::mutex> lock(g_shipped_mutex);
    return g_shipped;
}
}  // namespace

namespace {
std::vector<std::string> g_dev_mods;
}  // namespace

void set_dev_mods(std::vector<std::string> ids) {
#if defined(__ANDROID__) || defined(__APPLE__) && TARGET_OS_IPHONE
    ids.clear();  // no dev mode on a phone or tablet
#endif
    g_dev_mods = std::move(ids);
}

const std::vector<std::string>& dev_mods() {
    return g_dev_mods;
}

bool dev_mod(std::string_view id) {
    return std::find(g_dev_mods.begin(), g_dev_mods.end(), id) != g_dev_mods.end() || mandatory_mod(id);
}

std::string pack_member_key(std::string_view pack_id, std::string_view member_id) {
    return std::string(pack_id) + "+" + std::string(member_id);
}

void set_mandatory_mods(std::vector<fs::path> folders) {
    s_mandatory_ids.clear();
    for (const fs::path& folder : folders) s_mandatory_ids.push_back(utf8_name(folder));
    s_mandatory_folders = std::move(folders);
}

bool mandatory_mod(std::string_view id) {
    return std::find(s_mandatory_ids.begin(), s_mandatory_ids.end(), id) != s_mandatory_ids.end();
}

bool harness_half(std::string_view id) {
#if defined(_WIN32)
    const bool harness_run = GetEnvironmentVariableA("LUMA_HARNESS_PLAN", nullptr, 0) != 0;
#else
    const bool harness_run = std::getenv("LUMA_HARNESS_PLAN") != nullptr;
#endif
    return harness_run && id == "luma-test";
}

void set_shipped_mods(std::set<std::string> ids) {
    const std::lock_guard<std::mutex> lock(g_shipped_mutex);
    g_shipped = std::move(ids);
}

bool built_in(const ModInfo& mod) {
    if (!mod.luma || !mod.luma->library) return false;
    const std::lock_guard<std::mutex> lock(g_shipped_mutex);
    return g_shipped.count(mod.id) != 0u;
}

Libraries libraries_of(const std::vector<ModInfo>& mods) {
    const auto runs = [](const ModInfo& mod) { return mod.enabled && mod.luma && (!mod.package || mod.problem.empty()); };
    Libraries out;
    for (const ModInfo& mod : mods) {
        std::error_code error;
        if (!mod.package || !runs(mod)) {
            continue;
        }
        const fs::path interface_file = mod.path / "code" / fs::path(from_utf8(mod.luma->id + ".lumi"));
        if (fs::is_regular_file(interface_file, error)) {
            out.all.insert(mod.luma->id);
        }
    }
    // A mod that says it is a library runs only for the mods that need it; every other mod that runs needs its needs.
    const auto waits = [&](const ModInfo& mod) { return mod.luma->library && out.all.count(mod.luma->id) != 0u; };
    std::set<std::string> needed;
    for (const ModInfo& mod : mods) {
        if (!runs(mod) || waits(mod)) continue;
        for (const luma::Dependency& need : mod.luma->needs) needed.insert(need.id);
    }
    for (bool grew = true; grew;) {
        grew = false;
        for (const ModInfo& mod : mods) {
            if (!runs(mod) || !waits(mod) || needed.count(mod.luma->id) == 0u) continue;
            for (const luma::Dependency& need : mod.luma->needs) grew = needed.insert(need.id).second || grew;
        }
    }
    for (const ModInfo& mod : mods) {
        if (runs(mod) && waits(mod) && needed.count(mod.luma->id) == 0u) out.idle.insert(mod.luma->id);
    }
    return out;
}

void grant_libraries_for_users(std::vector<PluginFile>& plugins, const std::set<std::string>& libraries) {
    for (bool grew = true; grew;) {
        grew = false;
        for (PluginFile& library : plugins) {
            if (libraries.count(std::string(content_id(library.mod_id))) == 0u) continue;
            for (const PluginFile& user : plugins) {
                if (&user == &library || std::none_of(user.needs.begin(), user.needs.end(), [&](const std::string& need) { return key_names_mod(library.mod_id, need); })) continue;
                for (const std::string& permission : user.granted) {
                    if (std::find(library.granted.begin(), library.granted.end(), permission) != library.granted.end()) continue;
                    library.granted.push_back(permission);
                    grew = true;
                }
            }
        }
    }
}

ModPlan plan_mod_changes(const galaxy::assets::AssetStore& store, const std::string& game_id,
                           const std::string& language, std::vector<ModInfo> mods, bool record_session) {
    if (record_session) g_mods_on.clear();
    for (const ModInfo& mod : mods) {
        if (mod.enabled && record_session) g_mods_on.push_back(mod.id);
    }
    ModPlan plan;
    std::vector<std::string> active;
    // Saves a mod gets for adding a galaxy give way to a higher mod's, and to saves a mod asks for.
    bool saves_for_galaxy = false;
    std::map<std::string, ModPlan::File> chosen;  // by the lower-case store path, the last set winning
    struct Placed {
        std::string disc;
        fs::path host;
    };
    // A library mod runs only while a mod that runs needs it. Until then it adds nothing and costs nothing.
    const Libraries libraries = libraries_of(mods);
    // From the bottom of the list up: the mod on top sets a file last and wins it.
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) {
        const ModInfo& mod = *it;
        if (!mod.enabled) continue;
        if (mod.luma && libraries.idle.count(mod.luma->id) != 0u) {
            plan.notes.push_back(mod.id + ": not loaded: no mod that is on needs it");
            continue;
        }
        active.push_back(mod.id);
        plan.code_patches += mod.code_patches;
        for (const std::string& patch_note : mod.code_patch_notes) plan.notes.push_back(mod.id + ": " + patch_note);
        if (mod.package && !mod.problem.empty()) {
            plan.notes.push_back(mod.id + ": " + mod.problem);
            continue;
        }
        plan.used.push_back(mod.id);
        bool own_saves = false;
        if (const std::string tag = own_saves_tag(mod); !tag.empty()) {
            own_saves = true;
            saves_for_galaxy = false;
            plan.save_folder = saves_of(tag);
            plan.save_clone = mod.luma->save_mode == luma::SaveMode::Copy;
            plan.save_start = mod.luma->save_path.empty() ? fs::path() : mod.path / fs::path(from_utf8(mod.luma->save_path));
        }
        if (mod.package) plan.luma_folders.push_back(mod.path);
        if (mod.package && mod.luma) {
            add_layer_rows(plan, mod, language, *mod.luma);
            const std::string words = luma::language_code(language);
            for (const luma::Achievement& achievement : mod.luma->achievements) {
                plan.rows.achievements.push_back({mod.id, "mod:" + mod.luma->id + "/" + achievement.id, achievement.name.in(words),
                                                  achievement.description.in(words), mod.luma->name.in(words), achievement.hidden,
                                                  achievement.event, achievement.event_name, achievement.has_value,
                                                  achievement.event_value});
            }
            const luma::Situation situation = situation_of(mod, game_id, language);
            // The mods' code binds from the top of the list down (docs/modding/reference/lumascript/compiled-form.md): this loop
            // goes bottom up, so each mod's libraries go in front of the lower mods' already listed, in the mod's own
            // order.
            const std::size_t lower_mods = plan.plugins.size();
            for (const luma::Plugin& plugin : mod.luma->plugins) {
                const auto binary = plugin.binaries.find(std::string(luma::plugin_target()));
                if (binary == plugin.binaries.end()) continue;
#if defined(__APPLE__) && TARGET_OS_IPHONE && !TARGET_OS_SIMULATOR
                // An iPhone or iPad runs no code but what was signed with the app (its code signing refuses any other
                // library): a mod's code is never offered, nor asked about (mod_consent.cpp); its files and layers play.
                plan.notes.push_back(mod.id + ": its code isn't run: iOS runs only code signed with the app");
                break;
#endif
                if (!mod.code_allowed && !dev_mod(mod.id)) {
                    plan.notes.push_back(mod.id + ": its code isn't run: the player hasn't allowed it");
                    break;
                }
                const fs::path library = mod.path / fs::path(from_utf8(binary->second));
                plan.plugins.push_back({library, mod.id, mod.luma->version, situation.options, code_hash(library), {}, granted_permissions(mod),
                                        declined_permissions(mod)});
                for (const luma::Dependency& need : mod.luma->needs) plan.plugins.back().needs.push_back(need.id);
                for (const luma::Layer& layer : mod.luma->layers) {
                    if (layer.when.code) plan.plugins.back().code_layers.push_back(luma::layer_name(layer));
                }
            }
            std::rotate(plan.plugins.begin(), plan.plugins.begin() + static_cast<std::ptrdiff_t>(lower_mods), plan.plugins.end());
        }
        // A package of texture pack pictures alone changes no game file, but its pictures are planned for the cooker to
        // read as the pack reader does (the layer walk below).
        if (!changes_game_files(mod) && !(mod.package && !mod.luma_textures.empty())) continue;
#if defined(__ANDROID__) || defined(__APPLE__) && TARGET_OS_IPHONE
        // The converter runs on computers: the page has told the player.
        if (!mod.package) continue;
#endif
        const ModLayout layout = layout_of(mod.path);
        std::vector<Placed> placed;
        const auto note = [&plan, &mod](const std::string& text) { plan.notes.push_back(mod.id + ": " + text); };
        if (layout.unreadable) note("its folder could not be read in full");
        const auto set_file = [&placed](std::string disc, const fs::path& host) {
            if (!disc.starts_with('/')) disc.insert(disc.begin(), '/');
            placed.push_back({std::move(disc), host});
        };
        const auto patch_file = [&](const Loader& loader, const FilePatch& f) {
            const std::optional<fs::path> host = loader.resolve(f.external);
            std::error_code ec;
            if (!host || !fs::is_regular_file(*host, ec)) {
                note(f.external + ": not in the mod");
                return;
            }
            if ((f.offset & ~std::uint64_t{3}) != 0u || f.file_offset != 0u || f.length != 0u || !f.resize) {
                // The game's files are cooked: the disc file's offsets are not theirs.
                note(f.disc + ": patched in part by the disc file's offsets, which the game's files do not have");
                return;
            }
            if (lower(f.disc).ends_with(".dol")) {
                note(f.disc + ": the native game has no such file");
                return;
            }
            if (!f.disc.empty() && f.disc[0] == '/') {
                if (!f.create && !store.find(galaxy::assets::store_path(f.disc))) {
                    note(f.disc + ": the game has no such file and the patch does not create it");
                    return;
                }
                set_file(f.disc, *host);
                return;
            }
            std::vector<std::string> paths;
            find_names(store, 0, {}, f.disc, lower(galaxy::assets::store_path(f.disc)), paths);
            if (paths.empty()) note(f.disc + ": no file of that name in the game");
            for (const std::string& path : paths) set_file(path, *host);
        };
        const auto join = [](std::string a, std::string_view b) {
            if (a.empty()) return std::string(b);
            if (b.empty()) return a;
            if (a.back() == '/') a.pop_back();
            while (b.starts_with('/')) b.remove_prefix(1);
            return a + "/" + std::string(b);
        };
        const auto patch_folder = [&](auto&& self, const Loader& loader, const FolderPatch& folder,
                                      const std::string& disc, const std::string& external) -> void {
            const std::optional<fs::path> dir = loader.resolve(external);
            std::error_code ec;
            if (!dir || !fs::is_directory(*dir, ec)) {
                note(external + ": no such folder in the mod");
                return;
            }
            bool unreadable = false;
            std::vector<fs::directory_entry> entries = entries_of(*dir, &unreadable);
            if (unreadable) note(external + ": the folder could not be read in full");
            std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.path() < b.path(); });
            for (const auto& entry : entries) {
                const std::string name = utf8_name(entry.path());
                if (entry.is_directory(ec)) {
                    if (folder.recursive) self(self, loader, folder, join(disc, name), join(external, name));
                    continue;
                }
                FilePatch f;
                f.disc = join(disc, name);
                f.external = join(external, name);
                f.resize = folder.resize;
                f.create = true;  // a folder's files add to the game's
                f.length = folder.length;
                patch_file(loader, f);
            }
        };
        if (mod.package && mod.luma) {
            const luma::Situation situation = situation_of(mod, game_id, language);
            for (const luma::Layer& layer : mod.luma->layers) {
                if (!luma::layer_used(layer, situation)) continue;
                add_layer_rows(plan, mod, language, layer.rows);
                for (const luma::ObjectChange& change : layer.object_changes) {
                    plan.rows.object_changes.push_back({mod.id, change.where, change.object, change.becomes});
                }
                for (const luma::CometLimit& limit : layer.comet_time_limits) {
                    plan.rows.comet_limits.push_back({mod.id, limit.galaxy, limit.mission, limit.seconds});
                }
                for (const luma::StageRule& rule : layer.stages) {
                    plan.rows.stage_rules.push_back({mod.id, rule.stage, rule.scenario, rule.acts_as, rule.own_rules});
                }
                for (const luma::PlayerConstant& constant : layer.player_constants) {
                    float value = constant.value;
                    if (!constant.option.empty()) {
                        const auto choice = situation.options.find(constant.option);
                        if (choice == situation.options.end()) continue;
                        value = std::strtof(choice->second.c_str(), nullptr);
                    }
                    plan.rows.player_constants.push_back({mod.id, constant.character, constant.name, constant.index, value});
                }
                for (const luma::Tunable& tunable : layer.tunables) {
                    double value = tunable.value;
                    if (!tunable.option.empty()) {
                        const auto choice = situation.options.find(tunable.option);
                        if (choice == situation.options.end()) continue;
                        value = std::strtod(choice->second.c_str(), nullptr);
                    }
                    plan.rows.tunables.push_back({mod.id, tunable.key, value});
                }
                for (const luma::SoundEffect& sound : layer.sound_effects) {
                    plan.rows.sound_effects.push_back({mod.id, sound.name, sound.file});
                }
                for (const luma::PlayerAnimation& animation : layer.player_animations) {
                    plan.rows.player_animations.push_back({mod.id, animation.name, animation.file, animation.rate, animation.blend_frames});
                }
                for (const luma::ObjectClass& object : layer.object_classes) {
                    plan.rows.object_classes.push_back({mod.id, object.name, object.like});
                }
                for (const luma::Form& form : layer.forms) {
                    plan.rows.forms.push_back({mod.id, form.name, form.acts_like, form.looks_like, form.color_frame, form.frames, form.model,
                                               form.music});
                }
                for (const auto& [material, file] : layer.materials) {
                    plan.materials.push_back({material, mod.path / fs::path(from_utf8(file))});
                }
                if (layer.path.empty()) continue;
                if (const std::optional<fs::path> merge = child_any_case(mod.path / fs::path(from_utf8(layer.path)), "merge", true)) {
                    std::error_code walk_error;
                    std::vector<fs::path> found;
                    std::error_code status_error;
                    for (auto walk = fs::recursive_directory_iterator(*merge, walk_error);
                         !walk_error && walk != fs::recursive_directory_iterator(); walk.increment(walk_error)) {
                        if (walk->is_regular_file(status_error)) found.push_back(walk->path());
                    }
                    if (walk_error) note(layer.path + "/merge: the folder could not be read in full");
                    std::sort(found.begin(), found.end());
                    for (const fs::path& file : found) {
                        plan.merges.push_back({galaxy::generic_path_text(file.lexically_relative(*merge)), file, mod.id});
                    }
                }
                // A layer's assets/ goes into the mod's own store at Luma/<id>/<path> (luma.md 5): one plan line a
                // file, a later layer's same path winning as files/ does. assets/effects.json is each layer's change
                // instead, merged by the cook in layer order (docs/modding/how-tos/adding-particle-effects.md).
                if (const std::optional<fs::path> assets = child_any_case(mod.path / fs::path(from_utf8(layer.path)), "assets", true)) {
                    std::error_code walk_error;
                    std::error_code status_error;
                    std::vector<fs::path> found;
                    for (auto walk = fs::recursive_directory_iterator(*assets, walk_error);
                         !walk_error && walk != fs::recursive_directory_iterator(); walk.increment(walk_error)) {
                        if (walk->is_regular_file(status_error)) found.push_back(walk->path());
                    }
                    if (walk_error) note(layer.path + "/assets: the folder could not be read in full");
                    std::sort(found.begin(), found.end());
                    const std::string own = "Luma/" + mod.luma->id + "/";
                    for (const fs::path& file : found) {
                        const std::string under = galaxy::generic_path_text(file.lexically_relative(*assets));
                        if (under == "effects.json") {
                            plan.merges.push_back({own + under, file, mod.id});
                        } else {
                            set_file(own + under, file);
                        }
                    }
                }
                // Patches by key: the cooker applies them to the game's tables (docs/modding/reference/table-keys.md).
                if (const std::optional<fs::path> patches = child_any_case(mod.path / fs::path(from_utf8(layer.path)), "patches", true)) {
                    std::error_code walk_error;
                    std::error_code status_error;
                    std::vector<fs::path> found;
                    for (auto walk = fs::recursive_directory_iterator(*patches, walk_error);
                         !walk_error && walk != fs::recursive_directory_iterator(); walk.increment(walk_error)) {
                        if (walk->is_regular_file(status_error)) found.push_back(walk->path());
                    }
                    if (walk_error) note(layer.path + "/patches: the folder could not be read in full");
                    std::sort(found.begin(), found.end());
                    for (const fs::path& file : found) {
                        const std::string relative = galaxy::generic_path_text(file.lexically_relative(*patches));
                        const std::string entry = layer.path + "/" + utf8_name(*patches) + "/" + relative;
                        if (relative.size() <= 5u || lower(relative.substr(relative.size() - 5u)) != ".json") {
                            // The validator refuses it (L306's place); a mod that got here anyway is named, not misread.
                            note(entry + ": a patch is <game path>.json; this file is not used");
                            continue;
                        }
                        plan.patches.push_back({mod.id, entry, relative.substr(0, relative.size() - 5u), file});
                    }
                }
                // Texture pack pictures, for the cooker to read as the pack reader does. A Dolphin pack's file (tex1_)
                // is converted first, and a converted pack's own folder holds no pictures of the mod's.
                if (const std::optional<fs::path> textures = child_any_case(mod.path / fs::path(from_utf8(layer.path)), "textures", true)) {
                    std::error_code walk_error;
                    std::error_code status_error;
                    std::vector<fs::path> found;
                    for (auto walk = fs::recursive_directory_iterator(*textures, walk_error);
                         !walk_error && walk != fs::recursive_directory_iterator(); walk.increment(walk_error)) {
                        if (walk->is_directory(status_error) && lower(utf8_name(walk->path())) == ".dolphin") {
                            walk.disable_recursion_pending();
                        } else if (walk->is_regular_file(status_error)) {
                            found.push_back(walk->path());
                        }
                    }
                    if (walk_error) note(layer.path + "/textures: the folder could not be read in full");
                    std::sort(found.begin(), found.end());
                    for (const fs::path& file : found) {
                        const std::string ending = lower(utf8_name(file.extension()));
                        if ((ending != ".png" && ending != ".dds") || galaxy::textures::is_dolphin_pack_name(utf8_name(file.stem()))) continue;
                        const std::string relative = galaxy::generic_path_text(file.lexically_relative(*textures));
                        plan.textures.push_back({mod.id, layer.path + "/" + utf8_name(*textures) + "/" + relative, std::string(), file});
                    }
                }
                const std::optional<fs::path> files = child_any_case(mod.path / fs::path(from_utf8(layer.path)), "files", true);
                if (!files) continue;
                const Loader loader{*files, *files};
                const FolderPatch whole{"/", "/", true, true, true, 0};
                std::error_code ec;
                bool files_unreadable = false;
                const std::vector<fs::directory_entry> top = entries_of(*files, &files_unreadable);
                if (files_unreadable) note(layer.path + "/files: the folder could not be read in full");
                for (const auto& entry : top) {
                    const std::string name = utf8_name(entry.path());
                    if (entry.is_directory(ec)) {
                        patch_folder(patch_folder, loader, whole, "/" + name, "/" + name);
                    } else {
                        FilePatch f;
                        f.disc = "/" + name;
                        f.external = "/" + name;
                        f.create = true;
                        patch_file(loader, f);
                    }
                }
            }
        }
        if (!layout.xmls.empty()) {
            const std::map<std::string, SavedMod> saved = read_saved(settings().file);
            const auto saved_it = saved.find(mod.id);
            for (const RiivDisc& d : mod_discs(layout, saved_it != saved.end() ? &saved_it->second : nullptr, game_id,
                                               nullptr)) {
                for (const Patch& p : generate_patches(d, game_id)) {
                    const Loader loader = make_loader(layout.sd_root, d.xml, p.root);
                    for (const FilePatch& f : p.files) patch_file(loader, f);
                    for (const FolderPatch& f : p.folders) {
                        patch_folder(patch_folder, loader, f, f.disc.empty() ? std::string("/") : f.disc, f.external);
                    }
                    for (const SavePatch& save : p.saves) {
                        // One save folder for the game: the mod higher in the list has it.
                        if (const std::optional<fs::path> folder = loader.resolve(save.external)) {
                            own_saves = true;
                            saves_for_galaxy = false;
                            plan.save_folder = *folder;
                            plan.save_clone = save.clone;
                            plan.save_start.clear();
                        }
                    }
                }
            }
        }
        if (!layout.files_root.empty()) {
            const Loader loader{layout.files_root, layout.files_root};
            const FolderPatch whole{"/", "/", true, true, true, 0};
            std::error_code ec;
            bool root_unreadable = false;
            const std::vector<fs::directory_entry> top = entries_of(layout.files_root, &root_unreadable);
            if (root_unreadable) note(utf8_name(layout.files_root) + ": the folder could not be read in full");
            for (const auto& entry : top) {
                const std::string name = utf8_name(entry.path());
                if (entry.is_directory(ec)) {
                    // Beside the game's folders a mod keeps its notes and pictures: only what the game has counts.
                    if (layout.files_root != mod.path || is_disc_folder(name)) {
                        patch_folder(patch_folder, loader, whole, "/" + name, "/" + name);
                    }
                } else if (!mod_note(entry.path())) {
                    FilePatch f;
                    f.disc = "/" + name;
                    f.external = "/" + name;
                    f.create = true;
                    patch_file(loader, f);
                }
            }
        }
        for (const fs::path& file : layout.loose) {
            std::vector<std::string> paths;
            find_names(store, 0, {}, utf8_name(file), lower(galaxy::assets::store_path(utf8_name(file))), paths);
            if (paths.empty()) note(utf8_name(file) + ": no file of that name in the game");
            for (const std::string& path : paths) set_file(path, file);
        }
        // Text in the language played: a mod with text for other languages only shows its own (the same language of
        // another region first, else English, else what it has) unless its TEXT choice keeps the game's.
        if (!language.empty() && mod.own_text) {
            std::set<std::string> covered;
            for (const Placed& p : placed) {
                if (const std::string l = language_of(p.disc); !l.empty()) covered.insert(l);
            }
            if (!covered.empty() && covered.count(language) == 0u) {
                const std::string twin = language.starts_with("Us")   ? "Eu" + language.substr(2)
                                         : language.starts_with("Eu") ? "Us" + language.substr(2)
                                                                      : std::string();
                std::string source;
                for (const std::string& candidate : {twin, std::string("UsEnglish"), std::string("EuEnglish")}) {
                    if (!candidate.empty() && covered.count(candidate) != 0u) {
                        source = candidate;
                        break;
                    }
                }
                if (source.empty()) source = *covered.begin();
                for (const Placed& p : std::vector<Placed>(placed)) {
                    if (language_of(p.disc) == source) {
                        set_file("/" + language + p.disc.substr(source.size() + 1u), p.host);
                    }
                }
            }
        }
        std::set<std::string> mod_overridden;
        for (const Placed& p : placed) {
            // The game's own tables, but for the one that says where each galaxy is and what opens it.
            if (lower(p.disc).starts_with("/nebuladata/") && lower(p.disc) != "/nebuladata/galaxyinfotable.bcsv") continue;
            // A package's video at a movie's path is played from the mod's folder (movie_folders), never cooked: the
            // overlay would hold a second copy of it.
            if (mod.package && lower(p.disc).starts_with("/moviedata/") && plays_as_movie(p.disc)) continue;
            // A save's shape follows the galaxy list: a mod that adds a galaxy never plays on normal saves.
            if (!own_saves && (plan.save_folder.empty() || saves_for_galaxy) && lower(p.disc).starts_with("/stagedata/") && lower(p.disc).ends_with("scenario.arc") && !store.find(galaxy::assets::store_path(p.disc))) {
                plan.save_folder = saves_of(mod.luma ? mod.luma->save_tag : mod.id);
                plan.save_clone = false;
                plan.save_start.clear();
                own_saves = true;
                saves_for_galaxy = true;
                note("it adds a galaxy, so it keeps its own saves");
            }
            const std::string key = lower(galaxy::assets::store_path(p.disc));
            mod_overridden.insert(key);
            chosen[key] = {p.disc, p.host, mod.id};
        }
        if (mod.switch_extras) {
            bool extras_unreadable = false;
            std::vector<std::pair<std::string, fs::path>> pending_switch_messages;
            for (const auto& [disc, host] : switch_extra_files(layout, nullptr, &extras_unreadable)) {
                const std::string low_disc = lower(disc);
                if (low_disc.ends_with("/messagedata/switchmessage.arc")) {
                    pending_switch_messages.emplace_back(disc, host);
                    continue;
                }
                const std::string key = lower(galaxy::assets::store_path(disc));
                if (!mod_overridden.contains(key)) {
                    chosen[key] = {disc, host, mod.id};
                }
            }
            for (const auto& [disc, host] : pending_switch_messages) {
                const std::string lang = language_of(disc);
                if (lang.empty()) {
                    continue;
                }
                const std::string base_disc = "/" + lang + "/MessageData/Message.arc";
                const std::string base_key = lower(galaxy::assets::store_path(base_disc));
                if (!store.find(galaxy::assets::store_path(base_disc)) && !chosen.contains(base_key)) {
                    continue;
                }
                const std::string key = lower(galaxy::assets::store_path(disc));
                if (!mod_overridden.contains(key)) {
                    chosen[key] = {disc, host, mod.id};
                }
            }
            if (extras_unreadable) note("a Switch asset folder could not be read in full");
        }
    }
    for (auto& [key, file] : chosen) plan.files.push_back(std::move(file));
    grant_libraries_for_users(plan.plugins, libraries.all);
    // The plan is lines of tab-separated fields: a name holding a tab or a line end would be read as other fields or
    // another line by the cooker, and one that is no text (path_has_text) names no file there, so such a file is left out
    // and named.
    const auto plain = [](const std::string& text) { return text.find_first_of("\t\r\n") == std::string::npos; };
    const auto why = [](const fs::path& host) {
        return galaxy::path_has_text(host) ? "its name holds a tab or a line end" : "its name is no valid text";
    };
    const auto plain_host = [&plain](const fs::path& host) { return galaxy::path_has_text(host) && plain(galaxy::path_text(host)); };
    const auto keep_files = [&](std::vector<ModPlan::File>& list, const char* what) {
        std::erase_if(list, [&](const ModPlan::File& file) {
            if (plain(file.disc) && plain_host(file.host)) return false;
            plan.notes.push_back(std::string(what) + " " + galaxy::path_text(file.host) + " is not used: " + why(file.host));
            return true;
        });
    };
    keep_files(plan.files, "the file");
    keep_files(plan.merges, "the merge file");
    keep_files(plan.materials, "the material file");
    std::erase_if(plan.patches, [&](const ModPlan::Patch& patch) {
        if (plain(patch.entry) && plain(patch.disc) && plain_host(patch.host)) return false;
        plan.notes.push_back(patch.mod_id + ": " + galaxy::path_text(patch.host) + " is not used: " + why(patch.host));
        return true;
    });
    std::erase_if(plan.textures, [&](const ModPlan::Patch& texture) {
        if (plain(texture.entry) && plain_host(texture.host)) return false;
        plan.notes.push_back(texture.mod_id + ": " + galaxy::path_text(texture.host) + " is not checked: " + why(texture.host));
        return true;
    });
    if (!record_session) return plan;
    std::map<std::string, std::string, std::less<>> dev_manifests;
    for (const ModInfo& mod : mods) {
        if (!mod.package || std::find(dev_mods().begin(), dev_mods().end(), mod.id) == dev_mods().end()) continue;
        std::ifstream in(mod.path / "luma.json", std::ios::binary);
        dev_manifests[mod.id].assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    {
        Session& s = session();
        const std::lock_guard<std::mutex> lock(s.mutex);
        s.mods = SessionMods{mods, active, static_cast<unsigned>(plan.files.size()), plan.code_patches};
        s.dev_manifests = std::move(dev_manifests);
    }
    return plan;
}

namespace {
std::mutex g_placement_facts_mutex;
fs::path g_placement_facts;

fs::path placement_facts() {
    const std::lock_guard<std::mutex> lock(g_placement_facts_mutex);
    return g_placement_facts;
}
}  // namespace

void set_placement_facts(const fs::path& file) {
    const std::lock_guard<std::mutex> lock(g_placement_facts_mutex);
    g_placement_facts = file;
}

std::string plan_text(const ModPlan& plan, const std::string& game_id) {
    std::string text = game_id + "\n";
    {
        Settings& s = settings();
        const std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.store.empty()) text += "base\t" + galaxy::path_text(s.store) + "\n";
    }
    for (const ModPlan::File& file : plan.files) {
        text += file.disc + "\t" + galaxy::path_text(file.host) + "\n";
    }
    for (const ModPlan::File& file : plan.merges) {
        text += "+" + file.disc + "\t" + galaxy::path_text(file.host) + "\n";
    }
    for (const ModPlan::File& file : plan.materials) {
        text += "=material\t" + file.disc + "\t" + galaxy::path_text(file.host) + "\n";
    }
    // Patches by key and the mod order they apply in (the cooker gives both to the applier).
    if (!plan.patches.empty()) {
        text += "%mods";
        for (const std::string& id : plan.used) text += "\t" + id;
        text += "\n";
    }
    for (const ModPlan::Patch& patch : plan.patches) {
        text += "%patch\t" + patch.mod_id + "\t" + patch.entry + "\t" + patch.disc + "\t" + galaxy::path_text(patch.host) + "\n";
    }
    for (const ModPlan::Patch& texture : plan.textures) {
        text += "%texture\t" + texture.mod_id + "\t" + texture.entry + "\t" + galaxy::path_text(texture.host) + "\n";
    }
    if (const fs::path facts = placement_facts(); !facts.empty()) text += "%facts\t" + galaxy::path_text(facts) + "\n";
    return text;
}

std::string plan_signature(const ModPlan& plan, const std::string& game_id) {
    // The store's version too: a mods.pak of another version is not opened (asset_store.cpp), so it is cooked again.
    std::string text = "1 " + game_id + " store " + std::to_string(galaxy::assets::kStoreVersion) + "\n";
    for (const ModPlan::File& file : plan.files) {
        std::error_code ec;
        const auto size = fs::file_size(file.host, ec);
        const auto time = fs::last_write_time(file.host, ec).time_since_epoch().count();
        text += file.disc + "\t" + galaxy::path_text(file.host) + "\t" + std::to_string(size) + "\t" +
                std::to_string(static_cast<long long>(time)) + "\n";
    }
    for (const ModPlan::File& file : plan.materials) {
        std::error_code ec;
        const auto size = fs::file_size(file.host, ec);
        const auto time = fs::last_write_time(file.host, ec).time_since_epoch().count();
        text += "=material\t" + file.disc + "\t" + galaxy::path_text(file.host) + "\t" + std::to_string(size) + "\t" +
                std::to_string(static_cast<long long>(time)) + "\n";
    }
    for (const ModPlan::File& file : plan.merges) {
        std::error_code ec;
        const auto size = fs::file_size(file.host, ec);
        const auto time = fs::last_write_time(file.host, ec).time_since_epoch().count();
        text += "+" + file.disc + "\t" + galaxy::path_text(file.host) + "\t" + std::to_string(size) + "\t" +
                std::to_string(static_cast<long long>(time)) + "\n";
    }
    // A patch's mod order matters too: the same files in another order cook another store.
    if (!plan.patches.empty()) {
        text += "%mods";
        for (const std::string& id : plan.used) text += "\t" + id;
        text += "\n";
    }
    for (const ModPlan::Patch& patch : plan.patches) {
        std::error_code ec;
        const auto size = fs::file_size(patch.host, ec);
        const auto time = fs::last_write_time(patch.host, ec).time_since_epoch().count();
        text += "%patch\t" + patch.mod_id + "\t" + patch.entry + "\t" + patch.disc + "\t" + galaxy::path_text(patch.host) + "\t" +
                std::to_string(size) + "\t" + std::to_string(static_cast<long long>(time)) + "\n";
    }
    for (const ModPlan::Patch& texture : plan.textures) {
        std::error_code ec;
        const auto size = fs::file_size(texture.host, ec);
        const auto time = fs::last_write_time(texture.host, ec).time_since_epoch().count();
        text += "%texture\t" + texture.mod_id + "\t" + texture.entry + "\t" + galaxy::path_text(texture.host) + "\t" +
                std::to_string(size) + "\t" + std::to_string(static_cast<long long>(time)) + "\n";
    }
    // Other placement facts (a game updated, or found where it was not before) cook the stage patches again.
    if (const fs::path facts = placement_facts(); !facts.empty()) {
        std::error_code ec;
        const auto size = fs::file_size(facts, ec);
        const auto time = fs::last_write_time(facts, ec).time_since_epoch().count();
        text += "%facts\t" + galaxy::path_text(facts) + "\t" + std::to_string(size) + "\t" + std::to_string(static_cast<long long>(time)) + "\n";
    }
    return text;
}

bool plays_unconverted_mods() {
#if defined(__ANDROID__) || defined(__APPLE__) && TARGET_OS_IPHONE
    return false;
#else
    return true;
#endif
}

bool unconverted_mod(const fs::path& folder) {
    const ModLayout layout = layout_of(folder);
    return layout.package.empty() && (!layout.xmls.empty() || !layout.files_root.empty() || !layout.loose.empty() ||
                                      !layout.switch_layouts.empty() || !layout.switch_messages.empty() ||
                                      !layout.ost.empty() || !layout.languages_dir.empty());
}

SessionMods session_mods() {
    Session& s = session();
    const std::lock_guard<std::mutex> lock(s.mutex);
    return s.mods;
}

std::string session_manifest_text(std::string_view id) {
    Session& s = session();
    const std::lock_guard<std::mutex> lock(s.mutex);
    const auto found = s.dev_manifests.find(id);
    return found != s.dev_manifests.end() ? found->second : std::string();
}

void mods_changed_on_disk() noexcept {
    g_mods_disk_generation.fetch_add(1u, std::memory_order_acq_rel);
}

std::uint64_t mods_disk_generation() noexcept {
    return g_mods_disk_generation.load(std::memory_order_acquire);
}

void set_options_watched(bool (*watched)(std::string_view mod_id)) {
    g_options_watched.store(watched, std::memory_order_release);
}

bool mods_restart_differs(std::span<const ModInfo> before, std::span<const ModInfo> after) {
    const std::set<std::string, std::less<>> readers = option_readers(after);
    return mods_signature(before, readers) != mods_signature(after, readers);
}

bool same_mod_settings_shape(const ModInfo& a, const ModInfo& b) {
    if ((a.luma != nullptr) != (b.luma != nullptr) || (a.luma != nullptr && a.luma->version != b.luma->version)) return false;
    return std::equal(a.options.begin(), a.options.end(), b.options.begin(), b.options.end(),
                      [](const ModOption& x, const ModOption& y) {
                          return x.key == y.key && x.kind == y.kind && x.choices == y.choices && x.choice_ids == y.choice_ids;
                      });
}

bool mods_differ_from_session(std::span<const ModInfo> mods) {
    // Asked before the session's lock: the options' own lock is held while the session's mods are read.
    const std::set<std::string, std::less<>> readers = option_readers(mods);
    Session& s = session();
    const std::lock_guard<std::mutex> lock(s.mutex);
    return mods_signature(mods, readers) != mods_signature(s.mods.started_with, readers);
}

namespace {
fs::path code_layers_file() {
    const fs::path folder = mods_folder();
    if (folder.empty()) {
        return fs::path();
    }
    return folder / ".cooked" / "code-layers";
}
}  // namespace

CodeLayers code_layers_record() {
    CodeLayers record;
    const fs::path file = code_layers_file();
    if (file.empty()) return record;
    const std::string text = read_text(file);
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string_view line(text.data() + at, end - at);
        at = end + 1u;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        std::vector<std::string> parts;
        for (std::size_t from = 0;;) {
            const std::size_t tab = line.find('\t', from);
            parts.emplace_back(line.substr(from, tab == std::string_view::npos ? std::string_view::npos : tab - from));
            if (tab == std::string_view::npos) break;
            from = tab + 1u;
        }
        std::vector<std::string>& names = record[parts[0]];
        names.assign(parts.begin() + 1, parts.end());
    }
    return record;
}

bool write_code_layers_record(const CodeLayers& record) {
    const fs::path file = code_layers_file();
    if (file.empty()) return false;
    std::string text;
    for (const auto& [mod, names] : record) {
        text += mod;
        for (const std::string& name : names) text += "\t" + name;
        text += "\n";
    }
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    return io::write_file_atomically(file, text);
}

std::filesystem::path code_layers_restart_file() {
    const fs::path file = code_layers_file();
    return file.empty() ? fs::path() : fs::path(file).replace_filename("code-layers.started-again");
}

// ---- A proposed mod list (galaxy/mod_stack.h) ----

namespace {

// <mods>/.stack-proposal: "restore <0|1|2>" (0 none asked, 1 asked, 2 the proposal has had its start), then the list the
// proposal left, as a profile's text.
fs::path proposal_file() {
    const fs::path folder = mods_folder();
    return folder.empty() ? folder : folder / ".stack-proposal";
}

struct Proposal {
    int restore = 0;
    std::string applied;
};

std::optional<Proposal> read_proposal() {
    const fs::path file = proposal_file();
    std::error_code error;
    if (file.empty() || !fs::is_regular_file(file, error)) return std::nullopt;
    const std::string text = read_text(file);
    const std::size_t end = text.find('\n');
    if (end == std::string::npos || !text.starts_with("restore ") || end < 9u) return std::nullopt;
    Proposal proposal;
    proposal.restore = text[8] == '2' ? 2 : text[8] == '1' ? 1 : 0;
    proposal.applied = text.substr(end + 1u);
    return proposal;
}

bool write_proposal(const Proposal& proposal) {
    const fs::path file = proposal_file();
    return !file.empty() && io::write_file_atomically(file, "restore " + std::to_string(proposal.restore) + "\n" + proposal.applied);
}

}  // namespace

std::optional<std::vector<StackEntry>> parse_stack(std::string_view text) {
    std::vector<StackEntry> entries;
    std::set<std::string> ids;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1u);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        if ((line.front() != '+' && line.front() != '-') || line.size() < 2u || line.size() > 68u) return std::nullopt;
        const std::string_view id = line.substr(1);
        if (std::any_of(id.begin(), id.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20u || c == 0x7f; })) {
            return std::nullopt;
        }
        if (!ids.insert(std::string(id)).second || entries.size() >= kStackEntriesMost) return std::nullopt;
        entries.push_back({std::string(id), line.front() == '+'});
    }
    if (entries.empty()) return std::nullopt;
    return entries;
}

bool StackPlan::changes_anything() const {
    return std::any_of(changes.begin(), changes.end(), [](const StackChange& c) { return c.kind != StackChange::Kind::kMissing; });
}

namespace {
// The name the Mods page shows a mod by.
const std::string& stack_title(const ModInfo& mod) { return mod.pack_title.empty() ? mod.id : mod.pack_title; }
}  // namespace

StackPlan plan_stack(std::span<const ModInfo> now, std::span<const StackEntry> entries) {
    StackPlan plan;
    const auto fixed = [](const ModInfo& mod) { return mod.mandatory || mod.shadowed; };
    std::vector<bool> taken(now.size(), false);
    std::vector<std::size_t> from;  // the place each mod of the new list had
    for (const StackEntry& entry : entries) {
        std::size_t i = 0;
        while (i < now.size() && (taken[i] || fixed(now[i]) || now[i].id != entry.id)) ++i;
        if (i == now.size()) {
            // One the player cannot turn (Official Dev Mode's) is there and stays as it is.
            if (std::none_of(now.begin(), now.end(), [&](const ModInfo& mod) { return fixed(mod) && mod.id == entry.id; })) {
                plan.changes.push_back({StackChange::Kind::kMissing, entry.id, entry.id});
            }
            continue;
        }
        taken[i] = true;
        from.push_back(i);
        plan.list.push_back(now[i]);
        ModInfo& mod = plan.list.back();
        if (mod.enabled != entry.on) {
            plan.changes.push_back({entry.on ? StackChange::Kind::kOn : StackChange::Kind::kOff, mod.id, stack_title(mod)});
            mod.enabled = entry.on;
        }
    }
    const std::size_t named = plan.list.size();
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (taken[i]) continue;
        from.push_back(i);
        plan.list.push_back(now[i]);
        ModInfo& mod = plan.list.back();
        if (!fixed(mod) && mod.enabled) {
            plan.changes.push_back({StackChange::Kind::kOff, mod.id, stack_title(mod)});
            mod.enabled = false;
        }
    }
    // A move is told for a mod that stays on and now loads before one of those it loaded after.
    for (std::size_t a = 0; a < named; ++a) {
        const ModInfo& mod = plan.list[a];
        if (!mod.enabled || !now[from[a]].enabled) continue;
        for (std::size_t b = a + 1u; b < named; ++b) {
            if (plan.list[b].enabled && now[from[b]].enabled && from[b] < from[a]) {
                plan.changes.push_back({StackChange::Kind::kMove, mod.id, stack_title(mod)});
                break;
            }
        }
    }
    for (std::size_t i = 0; i < plan.list.size(); ++i) plan.list[i].order = static_cast<unsigned>(i + 1u);
    return plan;
}

bool apply_stack(const StackPlan& plan, std::span<const ModInfo> now, bool restore) {
    const std::optional<Proposal> last = read_proposal();
    const std::string current = mod_profile_text(now);
    const bool own = !last || profile_compared(last->applied) != profile_compared(current);
    if (own) {
        const fs::path file = profile_file(kOwnList);
        std::error_code error;
        if (file.empty()) return false;
        fs::create_directories(file.parent_path(), error);
        if (error || !io::write_file_atomically(file, current)) return false;
    }
    // Written first: a game that ends between the two leaves a note about a list that never took, which the next
    // proposal sees is not the one playing.
    if (!write_proposal({restore ? 1 : 0, mod_profile_text(plan.list)})) return false;
    return write_mod_list(plan.list);
}

bool restore_own_stack() {
    std::optional<Proposal> proposal = read_proposal();
    if (!proposal || proposal->restore == 0) return false;
    if (proposal->restore == 1) {
        proposal->restore = 2;
        (void)write_proposal(*proposal);
        return false;
    }
    ModSettings settings;
    settings.list = scan_mods();
    settings.blocked = blocked_mods();
    if (!take_profile(settings, kOwnList) || !write_mod_list(settings.list)) return false;  // asked again next start
    proposal->restore = 0;
    (void)write_proposal(*proposal);
    return true;
}

}  // namespace galaxy::mods

// ---- The crash record (mod_crash.h) ------------------------------------------------------------------------------

namespace galaxy::mod_crash {
namespace {
// What write() needs, made by arm(): the file as the system names it, and the record's state. A fault handler reads
// these; arm() runs before any code it guards.
#if defined(_WIN32)
using PathUnit = wchar_t;
#else
using PathUnit = char;
#endif
constexpr std::size_t kPathMax = 1024;
PathUnit g_path[kPathMax];
std::atomic<bool> g_armed{false};
std::atomic<bool> g_code_on{false};
std::atomic<Phase> g_phase{Phase::kStart};
std::atomic<bool> g_named{false};  // this crash's record names a mod: a later write without one leaves it

// '+' too: a modpack's member runs as "<pack id>+<mod id>" (A-17: without it a record named only the pack, no mod).
bool id_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '+';
}

const char* phase_word(Phase phase) {
    return phase == Phase::kPlay ? "play" : "start";
}

// `word` and its end into `out` at `*at`, no further than `size`.
void put(char* out, std::size_t size, std::size_t* at, const char* word) {
    while (*word != '\0' && *at < size) out[(*at)++] = *word++;
}
}  // namespace

bool names_mod(std::string_view id) noexcept {
    return !id.empty() && id.size() <= kModMax && std::all_of(id.begin(), id.end(), id_char);
}

std::string format(const Record& record) {
    std::string text = "nebula crash 1\nphase ";
    text += phase_word(record.phase);
    text += record.code_on ? "\ncode 1\n" : "\ncode 0\n";
    if (!record.mod.empty()) text += "mod " + record.mod + "\n";
    return text;
}

std::optional<Record> parse(std::string_view text) {
    // Lines, each ended by \n: the first "nebula crash 1", then phase, code and an optional mod, in that order.
    std::string_view lines[5];
    std::size_t count = 0;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        if (end == std::string_view::npos || count == 5u) return std::nullopt;
        lines[count++] = text.substr(0, end);
        text.remove_prefix(end + 1u);
    }
    if (count < 3u || count > 4u || lines[0] != "nebula crash 1") return std::nullopt;
    Record record;
    if (lines[1] == "phase start") {
        record.phase = Phase::kStart;
    } else if (lines[1] == "phase play") {
        record.phase = Phase::kPlay;
    } else {
        return std::nullopt;
    }
    if (lines[2] != "code 0" && lines[2] != "code 1") return std::nullopt;
    record.code_on = lines[2] == "code 1";
    if (count == 4u) {
        const std::string_view mod = lines[3].substr(0, 4);
        const std::string_view id = lines[3].size() > 4u ? lines[3].substr(4) : std::string_view();
        if (mod != "mod " || !names_mod(id)) return std::nullopt;
        record.mod = std::string(id);
    }
    return record;
}

void arm(const std::filesystem::path& file, bool code_on) noexcept {
    g_armed.store(false, std::memory_order_release);
    const auto& native = file.native();
    if (native.empty() || native.size() >= kPathMax) return;
    std::copy(native.begin(), native.end(), g_path);
    g_path[native.size()] = 0;
    g_code_on.store(code_on, std::memory_order_relaxed);
    g_phase.store(Phase::kStart, std::memory_order_relaxed);
    g_named.store(false, std::memory_order_relaxed);
    g_armed.store(true, std::memory_order_release);
}

void set_code_on(bool code_on) noexcept {
    g_code_on.store(code_on, std::memory_order_relaxed);
}

void set_phase(Phase phase) noexcept {
    g_phase.store(phase, std::memory_order_relaxed);
}

Phase phase() noexcept {
    return g_phase.load(std::memory_order_relaxed);
}

bool armed() noexcept {
    return g_armed.load(std::memory_order_acquire);
}

void disarm() noexcept {
    g_armed.store(false, std::memory_order_release);
}

void write(const char* mod) noexcept {
    if (!g_armed.load(std::memory_order_acquire)) return;
    const bool named = mod != nullptr && id_char(*mod);
    if (!named && g_named.load(std::memory_order_acquire)) return;
    if (named) g_named.store(true, std::memory_order_release);
    char text[64 + kModMax];  // the lines before the id are 39 bytes
    std::size_t at = 0;
    put(text, sizeof(text), &at, "nebula crash 1\nphase ");
    put(text, sizeof(text), &at, phase_word(g_phase.load(std::memory_order_relaxed)));
    put(text, sizeof(text), &at, g_code_on.load(std::memory_order_relaxed) ? "\ncode 1\n" : "\ncode 0\n");
    if (named) {
        put(text, sizeof(text), &at, "mod ");
        for (std::size_t i = 0; i < kModMax && id_char(mod[i]); ++i) text[at++] = mod[i];
        text[at++] = '\n';
    }
#if defined(_WIN32)
    // The system's calls, not the C runtime's: a fault inside the runtime may hold its locks.
    const HANDLE out = CreateFileW(g_path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    (void)WriteFile(out, text, static_cast<DWORD>(at), &wrote, nullptr);
    (void)CloseHandle(out);
#else
    const int out = open(g_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (out < 0) return;
    (void)!::write(out, text, at);
    (void)close(out);
#endif
}

std::optional<Record> take(const std::filesystem::path& file) {
    std::string text;
    // One another program holds is waited for; one still held is left for the next start.
    if (io::read_file(file, text) != io::ReadResult::Found) return std::nullopt;
    std::error_code error;
    std::filesystem::remove(file, error);
    // A record is short: a longer file is not one.
    return text.size() < 256u ? parse(text) : std::nullopt;
}

}  // namespace galaxy::mod_crash
