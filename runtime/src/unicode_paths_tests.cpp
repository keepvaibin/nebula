// SPDX-License-Identifier: GPL-3.0-only
// Paths no code page holds (INST-02): a Windows account or a mod file named in Japanese, Korean or with an emoji. On
// Windows path.string() converts to the system's code page and throws "No mapping for the Unicode character exists in the
// target multi-byte code page", which ended the game (std::terminate). Every host path is read as UTF-8 text
// (galaxy::path_text, generic_path_text); the mods that come with the game are found, installed and named from such a
// folder.

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#endif

#include "galaxy/luma.h"
#include "galaxy/mod_import.h"
#include "galaxy/mods.h"
#include "galaxy/path_text.h"
#include "galaxy/test_temp.h"

#include <archive.h>
#include <archive_entry.h>

#include <filesystem>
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

}  // namespace

int main() {
    bool ok = true;
    ok &= text_round_trip();
    ok &= shipped_mods_in_a_unicode_folder();
    if (ok) std::cout << "unicode paths: all passed\n";
    return ok ? 0 : 1;
}
