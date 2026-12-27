// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Paths no code page holds (INST-02): a Windows account or a mod file named in Japanese, Korean or with an emoji. On
// Windows path.string() converts to the system's code page and throws "No mapping for the Unicode character exists in the
// target multi-byte code page", which ended the game (std::terminate). Every host path is read as UTF-8 text
// (galaxy::path_text, generic_path_text); the mods that come with the game are found, installed and named from such a
// folder.

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#endif

#include "galaxy/asset_store.h"
#include "galaxy/dolphin_pack.h"
#include "galaxy/luma.h"
#include "galaxy/mod_import.h"
#include "galaxy/mods.h"
#include "galaxy/path_text.h"
#include "galaxy/test_temp.h"
#include "galaxy/texture_categories.h"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

bool expect(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

// UTF-8 of the names (u8"" literals are char8_t).
const std::string kFolder = galaxy::path_text(fs::path(u8"山田_한국어_🎮"));
const std::string kFile = galaxy::path_text(fs::path(u8"キット_🎮.luma"));

void pack(const fs::path& file) {
    archive* w = archive_write_new();
    archive_write_set_format(w, ARCHIVE_FORMAT_ZIP);
#if defined(_WIN32)
    archive_write_open_filename_w(w, file.c_str());
#else
    archive_write_open_filename(w, file.c_str());
#endif
    const std::string json = std::string(R"({"format":"1.0","id":"kit","name":"Kit","version":"1.0.0","game":{"id":"RMG"},)") +
                             R"("layers":[{"name":"layer"}],"code":{"platforms":[")" + std::string(galaxy::luma::plugin_target()) +
                             R"("]}})";
    const std::string entry = galaxy::luma::code_entry(galaxy::luma::plugin_target());
    for (const auto& [name, data] : std::vector<std::pair<std::string, std::string>>{
             {"luma.json", json}, {entry, "code"}, {"layer/files/a.txt", "a"}}) {
        archive_entry* e = archive_entry_new();
        archive_entry_set_pathname(e, name.c_str());
        archive_entry_set_size(e, static_cast<la_int64_t>(data.size()));
        archive_entry_set_filetype(e, AE_IFREG);
        archive_entry_set_perm(e, 0644);
        archive_write_header(w, e);
        archive_write_data(w, data.data(), data.size());
        archive_entry_free(e);
    }
    archive_write_close(w);
    archive_write_free(w);
}

bool text_round_trip() {
    bool ok = true;
    const fs::path path = fs::path(u8"C:/Users") / fs::path(u8"山田_한국어_🎮") / fs::path(u8"mods");
    ok &= expect(galaxy::text_path(galaxy::path_text(path)) == path, "a path read as UTF-8 text and back is the same path");
    ok &= expect(galaxy::generic_path_text(path) == "C:/Users/" + kFolder + "/mods", "the generic text has '/' between the parts");
    ok &= expect(galaxy::path_text(fs::path(u8"キット_🎮.luma").extension()) == ".luma", "an emoji name's extension reads");
    return ok;
}

bool shipped_mods_in_a_unicode_folder() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("unicode-paths") / galaxy::text_path(kFolder);
    std::error_code ec;
    fs::remove_all(root.parent_path(), ec);
    fs::create_directories(root / "shipped");
    fs::create_directories(root / "mods");
    pack(root / "shipped" / galaxy::text_path(kFile));
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    // note_shipped_mods and install_shipped_mods read each file's extension and name: both threw on Windows.
    galaxy::mods::note_shipped_mods(root / "shipped", root / "mods");
    const std::vector<galaxy::mods::ShippedMod> done = galaxy::mods::install_shipped_mods(root / "shipped", root / "mods");
    ok &= expect(done.size() == 1u && done[0].ok && done[0].id == "kit", "the shipped mod in the folder is installed");
    ok &= expect(done.size() == 1u && done[0].file == kFile, "it is named by its file's UTF-8 name");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    bool listed = false;
    for (const galaxy::mods::ModInfo& mod : mods) listed |= mod.id == "kit";
    ok &= expect(listed, "the mods folder under the account's name lists it");
    fs::remove_all(root.parent_path(), ec);
    return ok;
}

// A file manager's file address is the path it names (C-18); any other text is left as it is.
bool file_addresses() {
    using galaxy::file_address_path;
    bool ok = true;
    ok &= expect(file_address_path("file:///media/a/my%20mod.luma") == "/media/a/my mod.luma", "a space");
    ok &= expect(file_address_path("file:///media/a/100%25%20kit.luma") == "/media/a/100% kit.luma", "a percent sign");
    ok &= expect(file_address_path("file:///media/a/%E3%82%AD%E3%83%83%E3%83%88.luma") == std::string("/media/a/") + reinterpret_cast<const char*>(u8"キット") + ".luma",
                 "Japanese letters");
    ok &= expect(file_address_path("FILE://localhost/media/a.luma") == "/media/a.luma" && file_address_path("file:/media/a.luma") == "/media/a.luma",
                 "this computer by name, and the short form");
    ok &= expect(file_address_path("file:///C:/mods/a%20b.luma") == "C:/mods/a b.luma", "a drive has no '/' before it");
    for (const char* other : {"", "file:", "file://", "file://other/media/a.luma", "file:///a%2", "file:///a%zz", "file:///a%00b", "nebula://mod/kit",
                              "/media/a/my%20mod.luma", "C:\\mods\\file.luma"}) {
        ok &= expect(file_address_path(other).empty(), "a text that is no file address here is none");
    }
    // The other way (C-32: a folder with a space, a '#', a '?' or a '%' opened another or none): each comes back whole.
    using galaxy::file_address;
    ok &= expect(file_address("/media/a/100% #1?/mods") == "file:///media/a/100%25%20%231%3F/mods", "marks an address reads are escaped");
    ok &= expect(file_address("D:\\Games\\a b\\Nebula") == "file:///D:/Games/a%20b/Nebula", "a Windows path");
    for (const std::string path : {std::string("/media/a/100% #1?/mods"), std::string("/media/a/") + reinterpret_cast<const char*>(u8"キット") + "/x;y=z&w",
                                   std::string("C:/a b/c")}) {
        ok &= expect(file_address_path(file_address(path)) == path, "an address read back is the path");
    }
    return ok;
}

#if defined(_WIN32)
void write(const fs::path& file, const char* text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

// Half a surrogate pair in a name: Windows allows it (an archive's or a damaged disk's), UTF-8 has no form for it, and the
// standard's conversion throws on it. One such file in a mod must cost that file alone, never the mod, the list or the game.
bool names_that_are_no_text() {
    bool ok = true;
    const std::wstring half = L"half\xD800";
    ok &= expect(galaxy::path_text(fs::path(half + L".png")) == std::string("half") + reinterpret_cast<const char*>(u8"\uFFFD.png") &&
                     galaxy::generic_path_text(fs::path(L"a") / (std::wstring(L"\xDC00") + L"b")) == std::string("a/") + reinterpret_cast<const char*>(u8"\uFFFDb"),
                 "a name that is no text is shown with a mark in the place of its half");
    ok &= expect(!galaxy::path_has_text(fs::path(half)) && !galaxy::path_has_text(fs::path(L"\xDFFF\xD800")) &&
                     galaxy::path_has_text(galaxy::text_path(kFolder)) && galaxy::path_has_text(fs::path()),
                 "whether a name is text: a whole pair is");

    const fs::path root = galaxy::test_temp_path("names-no-text");
    std::error_code ec;
    fs::remove_all(root, ec);
    std::vector<galaxy::textures::TextureName> names(1);
    names[0].name = "Kuribo/KuriboBody";
    names[0].hash = galaxy::textures::name_hash(names[0].name);
    names[0].image = 0x1111u;
    names[0].width = names[0].height = 32u;
    names[0].format = 14u;
    galaxy::textures::set_index_for_tests(names);
    const fs::path mods = root / "mods";
    write(mods / "Pack" / "Kuribo" / "KuriboBody.dds", "");
    write(mods / "Pack" / "Kuribo" / (half + L".dds"), "");
    write(mods / "Pack" / (half + L".png"), "");
    write(mods / "Pack" / half / "note.txt", "");
    write(mods / "Dolphin" / half / "tex1_32x32_0000000000001111_14.png", "");
    write(mods / "Files" / "ObjectData" / "Kuribo.arc", "a");
    write(mods / "Files" / "ObjectData" / (half + L".arc"), "a");
    write(mods / "Files" / (half + L".arc"), "a");
    write(mods / "layers" / "luma.json", R"({"format":"1.0","id":"layers","name":"n","version":"1.0.0","game":{"id":"RMG"},"layers":[{"name":"base"}]})");
    for (const char* kind : {"files/ObjectData", "merge", "assets", "patches", "textures"}) {
        write(mods / "layers" / "layers" / "base" / kind / (half + (kind == std::string("textures") ? L".png" : L".json")), "{}");
    }
    write(mods / "layers" / "layers" / "base" / "files" / "ObjectData" / "Coin.arc", "a");
    write(mods / half / "ObjectData" / "Penguin.arc", "a");
    write(root / "mods.ini", "[Pack]\nenabled=1\n[Dolphin]\nenabled=1\n[Files]\nenabled=1\n[layers]\nenabled=1\n");
    galaxy::mods::set_mods_folder(mods, root / "mods.ini", "RMGE01");
    try {
        const std::vector<galaxy::mods::ModInfo> list = galaxy::mods::scan_mods();
        const auto mod = [&list](const char* id) {
            const auto at = std::find_if(list.begin(), list.end(), [id](const galaxy::mods::ModInfo& m) { return m.id == id; });
            return at != list.end() ? &*at : nullptr;
        };
        ok &= expect(list.size() == 5u && mod("Pack") && mod("Dolphin") && mod("Files") && mod("layers") && mod("layers")->problem.empty(), "every mod is in the list");
        ok &= expect(mod("Pack") && mod("Pack")->textures && mod("Pack")->game_textures == 1u && mod("Pack")->problem.empty(), "the pack's texture counts");
        ok &= expect(mod("Dolphin") && mod("Dolphin")->textures && mod("Dolphin")->game_textures == 1u, "a Dolphin pack in such a folder is converted");
        ok &= expect(fs::exists(mods / "Dolphin" / ".dolphin" / half / "tex1_32x32_0000000000001111_14.png"), "and its file is kept under its own name");
        ok &= expect(mod("Files") && mod("Files")->files && mod("Files")->problem.empty(), "the mod's files count");
        const galaxy::assets::AssetStore store;
        const galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", list);
        const auto text = [](const auto& entries) {
            return std::all_of(entries.begin(), entries.end(), [](const auto& entry) { return galaxy::path_has_text(entry.host); });
        };
        const auto planned = [&plan](const char* name) {
            return std::any_of(plan.files.begin(), plan.files.end(), [name](const auto& file) { return file.disc.ends_with(name); });
        };
        ok &= expect(planned("ObjectData/Kuribo.arc") && planned("ObjectData/Coin.arc"), "the good files are planned");
        ok &= expect(text(plan.files) && text(plan.merges) && text(plan.patches) && text(plan.textures) && text(plan.materials),
                     "no file is planned that the cooker could not open by the plan's text");
        ok &= expect(std::count_if(plan.notes.begin(), plan.notes.end(), [](const std::string& n) { return n.find("its name is no valid text") != std::string::npos; }) >= 5,
                     "and each one left out is named");
        (void)galaxy::mods::plan_text(plan, "RMGE01");
        write(root / "source" / "Sent" / "Kuribo" / "KuriboBody.dds", "");
        write(root / "source" / "Sent" / half / (half + L".dds"), "");
        const galaxy::mods::ImportResult sent = galaxy::mods::import_mod(root / "source" / "Sent", mods);
        ok &= expect(sent.ok && fs::exists(mods / "Sent" / half / (half + L".dds")), "a folder with such a file is imported whole");
    } catch (const std::exception& error) {
        std::cerr << "thrown: " << error.what() << '\n';
        ok &= expect(false, "nothing throws");
    }
    galaxy::textures::set_index_for_tests({});
    fs::remove_all(root, ec);
    return ok;
}
#endif

}  // namespace

int main() {
    bool ok = true;
    ok &= file_addresses();
    ok &= text_round_trip();
    ok &= shipped_mods_in_a_unicode_folder();
#if defined(_WIN32)
    ok &= names_that_are_no_text();
#endif
    if (ok) std::cout << "unicode paths: all passed\n";
    return ok ? 0 : 1;
}
