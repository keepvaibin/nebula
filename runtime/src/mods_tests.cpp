// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Mods (mods.h, virtual_disc.h, mod_xml.h): the XML reader, the disc's patching and reads, Riivolution mods, files
// mods, load order, saved choices, savegames, main.dol's memory patches, the mods' layouts and languages, and importing.

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#endif

#include "galaxy/asset_store.h"
#include "galaxy/dolphin_pack.h"
#include "galaxy/texture_categories.h"
#include "galaxy/mod_consent.h"
#include "../../crates/nebula-import/include/nebula_switch.h"
#include "galaxy/mod_import.h"
#include "galaxy/luma.h"
#include "galaxy/test_files.h"
#include "galaxy/test_wait.h"
#include "galaxy/test_temp.h"
#include "galaxy/mod_xml.h"
#include "galaxy/mod_crash.h"
#include "galaxy/mod_stack.h"
#include "galaxy/mods.h"
#include "galaxy/path_text.h"
#include "galaxy/game_module.h"
#include "galaxy/mod_reload_rules.h"
#include "galaxy/mod_load_sentence.h"
#include "galaxy/ui/settings_journal.h"
#include "pack_layouts_test.h"
#include "damaged_bytes.h"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <iterator>
#include <cstdint>
#include <cstring>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <system_error>
#include <thread>
#include <limits>
#include <set>
#include <cstdio>
#include <memory>
#include <tuple>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

bool expect(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}
bool expect(bool condition, const std::string& message) { return expect(condition, message.c_str()); }

void write(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::string whole_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// What the Mods page starts from, as its files have it.
galaxy::mods::ModSettings settings_now() {
    galaxy::mods::ModSettings now;
    now.list = galaxy::mods::scan_mods();
    now.blocked = galaxy::mods::blocked_mods();
    now.save_copies = galaxy::mods::save_copies_of(now.list);
    return now;
}

// Its files written as an Apply writes them (galaxy/ui/settings_transaction.h).
bool write_settings(const galaxy::mods::ModSettings& next) {
    std::vector<galaxy::settings::StagedFile> files;
    return galaxy::mods::mod_settings_files(next, settings_now(), files) &&
           galaxy::settings::commit_files(galaxy::mods::mods_settings_file().parent_path(), files) != galaxy::settings::Committed::No;
}

// Profile `n` taken in the draft, and that applied.
bool take_and_write(unsigned n) {
    galaxy::mods::ModSettings next = settings_now();
    return galaxy::mods::take_profile(next, n) && write_settings(next);
}

bool xml() {
    bool ok = true;
    std::string error;
    const auto doc = galaxy::mods::parse_xml(
        "\xEF\xBB\xBF<?xml version=\"1.0\"?><!-- c --><!DOCTYPE x [<!ENTITY y \"z\">]>"
        "<a k=\"1 &amp; &lt;2&gt; &#65;&#x42;\" n='0x1F'><b/><![CDATA[<c/>]]>text<c t=\"Yes\"></c></a>",
        &error);
    ok &= expect(doc.has_value(), "a document");
    if (doc) {
        ok &= expect(doc->attribute("k") == "1 & <2> AB", "entities");
        ok &= expect(doc->attribute_uint("n", 0) == 0x1F, "hex numbers");
        ok &= expect(doc->children.size() == 2u && doc->child("c")->attribute_bool("t", false), "children; CDATA skipped");
    }
    ok &= expect(!galaxy::mods::parse_xml("<a><b></a>", &error) && error.find("line 1") != std::string::npos,
                 "a mismatched tag is refused, its line said");
    // A numeric reference that is no character (zero, past U+10FFFF, half a surrogate pair) gives U+FFFD, valid UTF-8;
    // one that is a character is itself.
    // UTF-16 (both orders, with the mark) and Latin-1 read as LumaLink reads them; a number at the type's end reads.
    const auto wide = galaxy::mods::parse_xml(std::string("\xFF\xFE<\0a\0 \0k\0=\0\"\0\xE9\0\"\0/\0>\0", 22), &error);
    const auto wide_big = galaxy::mods::parse_xml(std::string("\xFE\xFF\0<\0a\0 \0k\0=\0\"\0\xE9\0\"\0/\0>", 22), &error);
    const auto latin = galaxy::mods::parse_xml("<a k=\"\xE9\" n=\"-9223372036854775808\"/>", &error);
    ok &= expect(wide && wide->attribute("k") == "\xC3\xA9" && wide_big && wide_big->attribute("k") == "\xC3\xA9" && latin &&
                     latin->attribute("k") == "\xC3\xA9" && latin->attribute_int("n", 0) == std::numeric_limits<long long>::min(),
                 "UTF-16, Latin-1 and the lowest number");
    const auto refs = galaxy::mods::parse_xml("<a k=\"&#0;|&#x110000;|&#xFFFFFFFF;|&#xD800;|&#x10FFFF;|&#x20AC;\"/>", &error);
    ok &= expect(refs.has_value(), "a document with character references");
    if (refs) {
        ok &= expect(refs->attribute("k") ==
                         "\xEF\xBF\xBD|\xEF\xBF\xBD|\xEF\xBF\xBD|\xEF\xBF\xBD|\xF4\x8F\xBF\xBF|\xE2\x82\xAC",
                     "character references: invalid ones give U+FFFD");
    }
    return ok;
}

// The Switch version's folder, with a converter in the place of the importer's (its own tests: switch_assets.rs).
std::string g_switch_picture = "HD";
std::uint64_t g_switch_needs = 1u;

std::int32_t find_switch(const char* path) {
    return fs::exists(galaxy::text_path(path) / "data" / "texture_replace" / "MarioGalaxy.hix") ? 1 : 0;
}

std::int32_t convert_switch(const char*, const char* folder, std::int32_t with_movies, std::uint64_t room,
                            std::int32_t (*progress)(void*, std::uint64_t, std::uint64_t), void* context, NebulaSwitchReport* report,
                            char* why, std::uint32_t why_size) {
    const auto refuse = [&](const char* words) {
        std::snprintf(why, why_size, "%s", words);
        return 0;
    };
    if (g_switch_needs > room) return refuse("NO ROOM");
    write(galaxy::text_path(folder) / "textures" / "tex1_8x8_0123456789abcdef_1.png", g_switch_picture);
    if (progress(context, 1u, 2u) == 0) return refuse("CANCELLED");
    if (with_movies != 0) write(galaxy::text_path(folder) / "movies" / "PrologueA.webm", "video");
    report->movies = 1u;
    report->movies_written = with_movies != 0 ? 1u : 0u;
    report->pictures = 3u;
    report->matched = 1u;
    report->files = 1u + report->movies_written;
    return report->size == sizeof(NebulaSwitchReport) ? 1 : refuse("the report is another release's");
}

bool switch_folder(const fs::path& root) {
    using galaxy::mods::import_mod;
    bool ok = true;
    const fs::path mods = root / "mods";
    const fs::path romfs = root / "romfs";
    write(romfs / "data" / "texture_replace" / "MarioGalaxy.hix", "HIDX");
#if defined(_WIN32)
    constexpr std::uint32_t kMovies = 1u;
#else
    constexpr std::uint32_t kMovies = 0u;
#endif
    galaxy::mods::g_switch_converter = [] { return galaxy::mods::SwitchConverter{&find_switch, &convert_switch}; };
    std::atomic<bool> stop{true};
    ok &= expect(import_mod(romfs, mods, {}, &stop).message == "CANCELLED", "a stopped Switch import");
    g_switch_needs = ~std::uint64_t{0};
    ok &= expect(import_mod(romfs, mods).message == "THERE IS NOT ENOUGH FREE SPACE FOR THIS MOD", "a Switch import with no room");
    g_switch_needs = 1u;
    const fs::path placed = mods / galaxy::mods::kSwitchModId;
    ok &= expect(!fs::exists(placed), "neither places anything");
    const galaxy::mods::ImportResult first = import_mod(romfs, mods);
    ok &= expect(first.ok && first.id == galaxy::mods::kSwitchModId && first.title == "Switch HD" && first.switch_pictures == 3u &&
                     first.switch_matched == 1u && first.switch_movies == 1u && first.switch_movies_in == kMovies &&
                     first.dolphin_textures == 1u,
                 "the Switch version's folder becomes one mod");
    ok &= expect(!fs::exists(placed / "data"), "only what the converter wrote");
    ok &= expect(fs::exists(placed / "movies" / "PrologueA.webm") == (kMovies == 1u), "its cutscenes where they play");
    ok &= expect(fs::exists(placed / ".dolphin" / "textures" / "tex1_8x8_0123456789abcdef_1.png"), "its pictures under the game's names");
    const galaxy::mods::ImportResult again = import_mod(romfs, mods);
    ok &= expect(again.ok && again.already, "the same folder again: nothing added");
    g_switch_picture = "new";
    const galaxy::mods::ImportResult update = import_mod(romfs, mods);
    ok &= expect(update.ok && update.replaced && update.id == galaxy::mods::kSwitchModId, "a newer conversion replaces it");
    galaxy::mods::g_switch_converter = [] { return galaxy::mods::SwitchConverter{}; };
    const galaxy::mods::ImportResult plain = import_mod(romfs, mods);
    ok &= expect(plain.id != galaxy::mods::kSwitchModId && plain.switch_pictures == 0u, "without the importer's library: a folder as any other");
    galaxy::mods::g_switch_converter = nullptr;
    for (const std::string& id : {std::string(galaxy::mods::kSwitchModId), plain.id}) (void)galaxy::mods::remove_mod(mods, id, nullptr);
    return ok;
}

// Importing: zip and 7z made with libarchive's writer, a top folder lifted, a path that would leave refused, an
// update in place, a file that is no archive.
bool importing() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_import");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "mods");
    const auto make = [&](const fs::path& file, int format,
                          const std::vector<std::pair<std::string, std::string>>& entries) {
        archive* w = archive_write_new();
        archive_write_set_format(w, format);
        archive_write_open_filename(w, file.string().c_str());
        for (const auto& [name, data] : entries) {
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
    };
    make(root / "Cool Mod.zip", ARCHIVE_FORMAT_ZIP,
         {{"Cool Mod v1/riivolution/cool.xml", "<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>"},
          {"Cool Mod v1/Cool/a.arc", "A"},
          {"readme.txt", "hi"},
          {"../evil.txt", "evil"},
          {"Cool Mod v1/C:../C:../evil.dll", "evil"},
          {"Cool Mod v1/D:/evil.dll", "evil"},
          {"D:/evil.dll", "evil"},
          {"/evil.dll", "evil"},
          {"Cool Mod v1/a.arc:evil", "evil"},
          {"Cool Mod v1/.. /evil.dll", "evil"},
          {"Cool Mod v1/NUL.dll", "evil"},
          {"Cool Mod v1/__MACOSX/x", "x"}});
    make(root / "Pack.7z", ARCHIVE_FORMAT_7ZIP, {{"RMG/tex1_8x8_0123456789abcdef_1.png", "png"}});
    write(root / "fake.zip", "not an archive");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    ok &= expect(galaxy::mods::is_mod_archive(root / "Cool Mod.zip") && galaxy::mods::is_mod_archive(root / "Pack.7z") &&
                     !galaxy::mods::is_mod_archive(root / "fake.zip"),
                 "archives by their contents");
    const galaxy::mods::ImportResult zip = galaxy::mods::import_mod(root / "Cool Mod.zip", root / "mods");
    ok &= expect(zip.ok && zip.id == "Cool Mod" && zip.kinds == "RIIVOLUTION", "a zip imported");
    ok &= expect(fs::exists(root / "mods" / "Cool Mod" / "riivolution" / "cool.xml") &&
                     fs::exists(root / "mods" / "Cool Mod" / "readme.txt") &&
                     !fs::exists(root / "mods" / "Cool Mod" / "Cool Mod v1"),
                 "its one top folder lifted, its notes kept");
    ok &= expect(!fs::exists(root / "evil.txt") && !fs::exists(root / "mods" / "evil.txt"),
                 "a path that leaves is refused");
    bool evil = false;
    for (const auto& entry : fs::recursive_directory_iterator(root / "mods", ec)) {
        const std::string name = entry.path().filename().string();
        evil = evil || name.find("evil") != std::string::npos || name.starts_with("NUL");
    }
    ok &= expect(!evil && !fs::exists(root / "evil.dll"), "drive, stream, dot and device paths are refused");
    ok &= expect(zip.skipped == 8u && zip.skipped_names.size() == 8u && zip.skipped_names[0] == "../evil.txt", "and each is named");
    for (const char* unsafe : {"", ".", "..", "...", ".. ", "C:..", "a:b", "a/b", "a\\b", "con", "CON.txt", "Aux.arc", "nul .x",
                               "com1", "LPT9.arc", "lpt\xC2\xB9", "conin$"}) {
        ok &= expect(!galaxy::mods::safe_path_part(unsafe), unsafe);
    }
    for (const char* safe : {"a.arc", ".hidden", "com", "com0", "com10", "console.txt", "auxiliary", "Mario.arc"}) {
        ok &= expect(galaxy::mods::safe_path_part(safe), safe);
    }
    ok &= expect(!fs::exists(root / "mods" / "Cool Mod" / "__MACOSX"), "system clutter skipped");
    const galaxy::mods::ImportResult again = galaxy::mods::import_mod(root / "Cool Mod.zip", root / "mods");
    ok &= expect(again.ok && again.already && !again.replaced && again.id == "Cool Mod",
                 "the same mod again: nothing added");
    fs::copy_file(root / "Cool Mod.zip", root / "Cool Mod (1).zip", ec);
    const galaxy::mods::ImportResult renamed = galaxy::mods::import_mod(root / "Cool Mod (1).zip", root / "mods");
    ok &= expect(renamed.ok && renamed.already && renamed.id == "Cool Mod" && !fs::exists(root / "mods" / "Cool Mod (1)"),
                 "the same mod under another file name: nothing added");
    fs::create_directories(root / "v2");
    make(root / "v2" / "Cool Mod.zip", ARCHIVE_FORMAT_ZIP,
         {{"riivolution/cool.xml", "<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>"}, {"Cool/a.arc", "B"}, {"readme.txt", "hi"}});
    const galaxy::mods::ImportResult update = galaxy::mods::import_mod(root / "v2" / "Cool Mod.zip", root / "mods");
    ok &= expect(update.ok && update.replaced && !update.already, "a changed file of the same size: updated in place");
    const galaxy::mods::ImportResult pack = galaxy::mods::import_mod(root / "Pack.7z", root / "mods");
    ok &= expect(pack.ok && pack.kinds == "TEXTURES", "a 7z texture pack imported");
    ok &= expect(pack.dolphin_files == 1u && pack.dolphin_textures == 1u && pack.dolphin_unmatched == 0u &&
                     fs::exists(root / "mods" / "Pack" / "Pack" / "Grass.png") &&
                     fs::exists(root / "mods" / "Pack" / ".dolphin" / "tex1_8x8_0123456789abcdef_1.png"),
                 "its Dolphin names converted on import (its one top folder lifted first)");
    fs::copy(root / "mods" / "Pack", root / "Pack copy", fs::copy_options::recursive, ec);
    write(root / "Pack copy" / "Thumbs.db", "clutter");
    const galaxy::mods::ImportResult copy = galaxy::mods::import_mod(root / "Pack copy", root / "mods");
    ok &= expect(copy.ok && copy.already && copy.id == "Pack" && !fs::exists(root / "mods" / "Pack copy"),
                 "the same pack as a folder (clutter aside): nothing added");
    write(root / "Pack copy" / "RMG" / "extra.png", "png");
    const galaxy::mods::ImportResult more = galaxy::mods::import_mod(root / "Pack copy", root / "mods");
    ok &= expect(more.ok && !more.already && more.id == "Pack copy", "a pack with one more file: its own mod");
    ok &= expect(galaxy::mods::remove_mod(root / "mods", "Pack copy", nullptr), "the second pack removed");
    ok &= switch_folder(root);
    const galaxy::mods::ImportResult fake = galaxy::mods::import_mod(root / "fake.zip", root / "mods");
    ok &= expect(!fake.ok && !fake.message.empty(), "a file that is no archive is refused with a reason");
    // A .luma is a package by its name (MODQA-005): one holding no luma.json, or one that is no zip, is refused and nothing
    // is placed; a check, when given, says why on the file the player gave.
    make(root / "empty.luma", ARCHIVE_FORMAT_ZIP, {{"readme.txt", "hi"}});
    write(root / "fake.luma", "PNG, not a zip");
    const galaxy::mods::ImportResult empty_luma = galaxy::mods::import_mod(root / "empty.luma", root / "mods");
    ok &= expect(!empty_luma.ok && empty_luma.refused && empty_luma.id.empty() && empty_luma.title == "empty.luma" &&
                     empty_luma.findings.size() == 1u && empty_luma.findings[0].error && empty_luma.findings[0].code == 200u &&
                     !fs::exists(root / "mods" / "empty"),
                 "a .luma with no luma.json is refused, by its file's name, and not placed");
    const galaxy::mods::ImportResult fake_luma = galaxy::mods::import_mod(root / "fake.luma", root / "mods");
    ok &= expect(!fake_luma.ok && fake_luma.refused && fake_luma.title == "fake.luma" && !fs::exists(root / "mods" / "fake"),
                 "a .luma that is no zip is refused as a mod");
    std::string checked;
    const galaxy::mods::ImportCheck says = [&](const fs::path& file, const std::string&, galaxy::mods::ImportResult& r) {
        checked = file.filename().string();
        r.checked = true;
        r.refused = true;
        r.findings.push_back({true, 100u, checked, checked + " is not a .luma", 0u, 0u});
        return false;
    };
    const galaxy::mods::ImportResult said = galaxy::mods::import_mod(root / "fake.luma", root / "mods", {}, nullptr, says);
    ok &= expect(!said.ok && said.refused && checked == "fake.luma" && said.findings.size() == 1u && said.findings[0].code == 100u,
                 "the check's words, on the file the player gave");
    std::vector<std::string> left;
    for (const auto& entry : fs::directory_iterator(root / "mods", ec)) left.push_back(entry.path().filename().string());
    std::sort(left.begin(), left.end());
    ok &= expect(left == std::vector<std::string>{"Cool Mod", "Pack"}, "no staging folders left behind");
    std::string message;
    for (const char* outside : {"../mods", "Pack/../../x", "..", ".cooked", "", "C:x"}) {
        const std::string what = std::string("no remove outside a mod's folder: ") + outside;
        ok &= expect(!galaxy::mods::remove_mod(root / "mods", outside, &message) && fs::exists(root / "mods" / "Pack"),
                     what.c_str());
    }
    ok &= expect(galaxy::mods::remove_mod(root / "mods", "Pack", &message) && !fs::exists(root / "mods" / "Pack"),
                 "a mod removed");
    fs::remove_all(root, ec);
    return ok;
}

// A RAR (its fourth format) with its files stored, for the readers' sake: libarchive writes none.
std::string rar_of(const std::vector<std::pair<std::string, std::string>>& entries) {
    const auto crc32 = [](std::string_view bytes) {
        std::uint32_t crc = 0xFFFFFFFFu;
        for (const char c : bytes) {
            crc ^= static_cast<unsigned char>(c);
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1u) ^ ((crc & 1u) != 0u ? 0xEDB88320u : 0u);
        }
        return ~crc;
    };
    const auto number = [](std::uint32_t value, int bytes) {
        std::string out;
        for (int i = 0; i < bytes; ++i) out += static_cast<char>((value >> (8 * i)) & 0xFFu);
        return out;
    };
    const auto block = [&](char type, std::uint32_t flags, const std::string& rest) {
        const std::string head = std::string(1u, type) + number(flags, 2) + number(static_cast<std::uint32_t>(7u + rest.size()), 2) + rest;
        return number(crc32(head) & 0xFFFFu, 2) + head;
    };
    std::string out = std::string("Rar!\x1A\x07\x00", 7u) + block('\x73', 0u, std::string(6u, '\0'));
    for (const auto& [name, data] : entries) {
        const std::uint32_t size = static_cast<std::uint32_t>(data.size());
        out += block('\x74', 0x8000u,
                     number(size, 4) + number(size, 4) + '\x02' + number(crc32(data), 4) + number(0x5A210000u, 4) + '\x14' + '\x30' +
                         number(static_cast<std::uint32_t>(name.size()), 2) + number(0x20u, 4) + name) +
               data;
    }
    return out + block('\x7B', 0x4000u, {});
}

// The archives mods are shared in: a .luma or an unpacked mod, with the notes, pictures and folders sites and people put
// around it. One mod is imported as if it had been given alone; two, or files that are neither its own nor notes, are refused.
bool archive_shapes() {
    bool ok = true;
    using Entries = std::vector<std::pair<std::string, std::string>>;
    const fs::path root = galaxy::test_temp_path("nebula_mods_archive_shapes");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);
    const auto make = [&](const fs::path& file, int format, const Entries& entries) {
        if (file.extension() == ".rar") {
            write(file, rar_of(entries));
            return;
        }
        archive* w = archive_write_new();
        archive_write_set_format(w, format);
        archive_write_open_filename(w, file.string().c_str());
        for (const auto& [name, data] : entries) {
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
    };
    const std::string manifest = R"({"format":"1.0","id":"free-cam","name":"Free Cam","version":"1.0.0","game":{"id":"RMG"},"layers":[{"name":"layer"}]})";
    const std::string data = R"({"lines":{"Talk_A":"Hi"}})";
    const std::string data_at = "layers/layer/merge/MessageData/messages.json";
    make(root / "made.zip", ARCHIVE_FORMAT_ZIP, {{"luma.json", manifest}, {data_at, data}});
    std::ifstream made(root / "made.zip", std::ios::binary);
    const std::string luma{std::istreambuf_iterator<char>(made), std::istreambuf_iterator<char>()};
    made.close();

    struct Case {
        const char* what;
        Entries entries;
        const char* refused = nullptr;  // the message's beginning; null: Free Cam is imported
    };
    const std::vector<Case> cases = {
        {"a .luma at the root", {{"nebula-free-cam.luma", luma}}},
        {"a .luma in a folder", {{"NebulaFreeCam/nebula-free-cam.luma", luma}}},
        {"a .luma two folders deep", {{"Download/NebulaFreeCam/nebula-free-cam.LUMA", luma}}},
        {"a .luma with notes and pictures beside it",
         {{"README.txt", "hi"}, {"LICENSE", "MIT"}, {"CHANGELOG.md", "# 1.0.0"}, {"preview.png", "png"}, {"shot.jpg", "jpg"}, {"nebula-free-cam.luma", luma}}},
        {"a .luma in a folder with its notes there", {{"NebulaFreeCam/README.txt", "hi"}, {"NebulaFreeCam/LICENSE", "MIT"}, {"NebulaFreeCam/a.luma", luma}}},
        {"a .luma in a folder, its notes outside, its pictures in a folder of their own",
         {{"README.txt", "hi"}, {"Screenshots/1.png", "png"}, {"Mod/a.luma", luma}, {"__MACOSX/._a.luma", "x"}, {".DS_Store", "x"}}},
        {"an unpacked mod at the root", {{"luma.json", manifest}, {data_at, data}}},
        {"an unpacked mod in a folder", {{"FreeCam/luma.json", manifest}, {"FreeCam/" + data_at, data}}},
        {"an unpacked mod in a folder, notes and pictures outside",
         {{"README.txt", "hi"}, {"LICENSE", "MIT"}, {"Images/a.jpg", "jpg"}, {"FreeCam/luma.json", manifest}, {"FreeCam/" + data_at, data}}},
        {"a program beside a .luma", {{"a.luma", luma}, {"setup.exe", "MZ"}}, "THIS ARCHIVE HOLDS FILES THAT DO NOT BELONG TO A MOD: setup.exe"},
        {"a script beside a .luma", {{"Mod/a.luma", luma}, {"Mod/install.bat", "echo"}}, "THIS ARCHIVE HOLDS FILES THAT DO NOT BELONG TO A MOD: install.bat"},
        {"a script in a folder of its own", {{"a.luma", luma}, {"tools/x.ps1", "x"}}, "THIS ARCHIVE HOLDS FILES THAT DO NOT BELONG TO A MOD: x.ps1"},
        {"a library beside a .luma", {{"a.luma", luma}, {"version.dll", "MZ"}}, "THIS ARCHIVE HOLDS FILES THAT DO NOT BELONG TO A MOD: version.dll"},
        {"a file of no known kind beside a .luma", {{"a.luma", luma}, {"data.bin", "x"}}, "THIS ARCHIVE HOLDS FILES THAT DO NOT BELONG TO A MOD: data.bin"},
        {"a program named as a picture", {{"a.luma", luma}, {"preview.png.exe", "MZ"}}, "THIS ARCHIVE HOLDS FILES THAT DO NOT BELONG TO A MOD: preview.png.exe"},
        {"a program beside an unpacked mod", {{"FreeCam/luma.json", manifest}, {"FreeCam/" + data_at, data}, {"run.cmd", "x"}},
         "THIS ARCHIVE HOLDS FILES THAT DO NOT BELONG TO A MOD: run.cmd"},
        {"a program in an unpacked mod", {{"luma.json", manifest}, {data_at, data}, {"setup.exe", "MZ"}},
         "THIS ARCHIVE HOLDS FILES THAT DO NOT BELONG TO A MOD: setup.exe"},
        {"two .luma files", {{"a.luma", luma}, {"b.luma", luma}}, "THIS ARCHIVE HOLDS MORE THAN ONE MOD: "},
        {"two .luma files in folders", {{"A/a.luma", luma}, {"B/b.luma", luma}}, "THIS ARCHIVE HOLDS MORE THAN ONE MOD: "},
        {"a .luma and an unpacked mod", {{"a.luma", luma}, {"B/luma.json", manifest}, {"B/" + data_at, data}}, "THIS ARCHIVE HOLDS MORE THAN ONE MOD: "},
        {"two unpacked mods", {{"A/luma.json", manifest}, {"B/luma.json", manifest}}, "THIS ARCHIVE HOLDS MORE THAN ONE MOD: "},
        {"a modpack", {{"pack.lumas", luma}}, "THIS ARCHIVE HOLDS A MODPACK"},
        {"a program alone", {{"setup.exe", "MZ"}}, "THIS ARCHIVE HOLDS NO MOD"},
        {"a program and its readme", {{"readme.txt", "run me"}, {"Mod/setup.exe", "MZ"}, {"Mod/x.dll", "MZ"}}, "THIS ARCHIVE HOLDS NO MOD"},
        {"notes alone", {{"readme.txt", "hi"}, {"LICENSE", "MIT"}}, "THIS ARCHIVE HOLDS NO MOD"},
        {"a .luma and a path that leaves", {{"a.luma", luma}, {"../evil.txt", "evil"}}, "NOT IMPORTED: "},
    };
    const std::pair<const char*, int> kinds[] = {{".zip", ARCHIVE_FORMAT_ZIP}, {".7z", ARCHIVE_FORMAT_7ZIP}, {".rar", 0}};
    for (const auto& [extension, format] : kinds) {
        for (const Case& one : cases) {
            const std::string what = std::string(one.what) + " (" + extension + "): ";
            fs::remove_all(root / "mods", ec);
            galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
            const fs::path file = root / (std::string("cool_mod_1a2b3") + extension);
            make(file, format, one.entries);
            const galaxy::mods::ImportResult result = galaxy::mods::import_mod(file, root / "mods");
            std::vector<std::string> left;
            for (const auto& entry : fs::directory_iterator(root / "mods", ec)) left.push_back(entry.path().filename().string());
            if (one.refused != nullptr) {
                ok &= expect(!result.ok && result.refused && result.id.empty() && result.message.starts_with(one.refused), (what + "refused, saying why: " + result.message).c_str());
                ok &= expect(left.empty(), (what + "nothing is left in the mods folder").c_str());
                continue;
            }
            ok &= expect(result.ok && result.id == "free-cam" && result.title == "Free Cam", (what + "imported as the mod it is: " + result.message).c_str());
            ok &= expect(left == std::vector<std::string>{"free-cam"} && fs::exists(root / "mods" / "free-cam" / "luma.json") &&
                             fs::exists(root / "mods" / "free-cam" / fs::path(data_at)),
                         (what + "its files in place, and nothing else").c_str());
            for (const char* beside : {"README.txt", "LICENSE", "preview.png", "Images", "Screenshots", "FreeCam"}) {
                ok &= expect(!fs::exists(root / "mods" / "free-cam" / beside), (what + "what lay beside it stays out: " + beside).c_str());
            }
        }
    }
    // The .luma's own check still decides, and it is asked about the .luma and not the archive.
    std::string checked;
    const galaxy::mods::ImportCheck says = [&](const fs::path& file, const std::string&, galaxy::mods::ImportResult& r) {
        checked = file.filename().string();
        r.checked = true;
        r.refused = true;
        return false;
    };
    fs::remove_all(root / "mods", ec);
    make(root / "checked.zip", ARCHIVE_FORMAT_ZIP, {{"README.txt", "hi"}, {"Mod/inner.luma", luma}});
    const galaxy::mods::ImportResult refused = galaxy::mods::import_mod(root / "checked.zip", root / "mods", {}, nullptr, says);
    ok &= expect(!refused.ok && refused.refused && checked == "inner.luma" && fs::is_empty(root / "mods", ec), "a .luma in an archive is checked as any .luma");
    // A loose mod keeps its files; a program among them is left out and named.
    make(root / "Loose.zip", ARCHIVE_FORMAT_ZIP,
         {{"Loose/riivolution/cool.xml", "<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>"}, {"Loose/Cool/a.arc", "A"}, {"Loose/patcher.exe", "MZ"}, {"LICENSE", "MIT"}});
    const galaxy::mods::ImportResult loose = galaxy::mods::import_mod(root / "Loose.zip", root / "mods");
    ok &= expect(loose.ok && loose.kinds == "RIIVOLUTION" && loose.programs == 1u && loose.program_names == std::vector<std::string>{"patcher.exe"} &&
                     fs::exists(root / "mods" / "Loose" / "Cool" / "a.arc") && !fs::exists(root / "mods" / "Loose" / "patcher.exe"),
                 "a loose mod's program is left out");
    fs::remove_all(root, ec);
    return ok;
}

// Memory patches over the game's code: never applied; the mod's problem counts them and each has its own note, its
// address and size, naming LumaLink's tunables and plugins.
bool code_patch_notes() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_code_patches");
    std::error_code ec;
    fs::remove_all(root, ec);
    // A console mod's patches of the game's memory, as its own file (runtime/tests): its addresses are the console's.
    std::ifstream fixture(fs::path(MODS_FIXTURES_DIR) / "riivolution_memory_patches.xml", std::ios::binary);
    const std::string patches{std::istreambuf_iterator<char>(fixture), std::istreambuf_iterator<char>()};
    ok &= expect(!patches.empty(), "the memory patch fixture reads");
    write(root / "mods" / "Rules" / "riivolution" / "rules.xml", patches);
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const auto it = std::find_if(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& m) { return m.id == "Rules"; });
    ok &= expect(it != mods.end() && it->code_patches == 2u && it->code_patch_notes.size() == 2u, "two code patches, two notes");
    if (it != mods.end() && it->code_patch_notes.size() == 2u) {
        const std::string& a = it->code_patch_notes[0];
        const std::string& b = it->code_patch_notes[1];
        ok &= expect(a.find("80451234") != std::string::npos && a.find("4 bytes") != std::string::npos &&
                         a.find("tunables") != std::string::npos && a.find("plugin") != std::string::npos,
                     "a note names its address, size and what replaces it");
        ok &= expect(b.find("80001000") != std::string::npos && b.find("8 bytes, searched") != std::string::npos,
                     "a searched patch says so");
        ok &= expect(it->problem.find("2 CODE CHANGES") != std::string::npos, "the problem counts them");
    }
    fs::remove_all(root, ec);
    // The cooked mods are named with the store's version: another version cooks them again.
    const std::string signature = galaxy::mods::plan_signature(galaxy::mods::ModPlan{}, "RMGE01");
    ok &= expect(signature.find(" store " + std::to_string(galaxy::assets::kStoreVersion) + "\n") != std::string::npos,
                 "the plan's signature holds the store version");
    return ok;
}

// Two .luma mods setting the same things: a tunable, a table row one removes and the other changes a cell of, a line of
// one language against a line of every language. Each counts them against the other, and their own new rows count none.
bool setting_overlaps() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_setting_overlaps");
    std::error_code ec;
    fs::remove_all(root, ec);
    const auto manifest = [](const char* id, const char* tunables) {
        return std::string(R"({"format":"1.0","id":")") + id + R"(","name":"n","version":"1.0.0","game":{"id":"RMG"},"layers":[{"name":"layer"}],)" +
               R"("pre_standard":{"layers":{"layer":{"tunables":)" + tunables + "}}}}";
    };
    write(root / "mods" / "A" / "luma.json", manifest("mod-a", R"({"Kuribo.cWalkSpeed": 2, "Kuribo.cRunSpeed": 3})"));
    write(root / "mods" / "A" / "layers" / "layer" / "merge" / "ObjectData" / "Things.bcsv.json",
          R"({"change":[{"where":{"name":"Kuribo","id":1},"set":{"scale":2.5}}],"rows":[{"name":"New"}]})");
    write(root / "mods" / "A" / "layers" / "layer" / "merge" / "UsEnglish" / "MessageData" / "Message.arc" / "message.bmg.json",
          R"({"lines":{"Talk_A":"Hi"}})");
    write(root / "mods" / "B" / "luma.json", manifest("mod-b", R"({"Kuribo.cWalkSpeed": 4})"));
    write(root / "mods" / "B" / "layers" / "layer" / "merge" / "objectdata" / "things.bcsv.json",
          R"({"remove":[{"id":1,"name":"Kuribo"}],"rows":[{"name":"New"}]})");
    write(root / "mods" / "B" / "layers" / "layer" / "merge" / "MessageData" / "messages.json", R"({"lines":{"Talk_A":"Yo","Talk_B":"Hey"}})");
    // Two tables of lamps with one row in common, read by what set_table_reader gave (the game: the validator's reader).
    write(root / "mods" / "A" / "layers" / "layer" / "merge" / "NebulaData" / "Glow.tsv", "lamp\nfire\n");
    write(root / "mods" / "B" / "layers" / "layer" / "merge" / "nebuladata" / "RtGlow.tsv", "torch\nLAMP\n");
    galaxy::luma::set_table_reader([](std::string_view path, std::string_view text) {
        std::vector<std::string> rows;
        if (path != "nebuladata/glow.tsv" && path != "nebuladata/rtglow.tsv") return rows;
        for (std::size_t at = 0; at < text.size();) {
            const std::size_t end = std::min(text.find('\n', at), text.size());
            std::string row(text.substr(at, end - at));
            for (char& c : row) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            rows.push_back("glow " + row);
            at = end + 1u;
        }
        return rows;
    });
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    ok &= expect(galaxy::luma::merge_keys("NebulaData/Glow.tsv", "lamp\n") == std::vector<std::string>{"row\tglow lamp"}, "a table's row is a key");
    galaxy::luma::set_table_reader(nullptr);
    ok &= expect(galaxy::luma::merge_keys("NebulaData/Glow.tsv", "lamp\n").empty(), "and none without the reader");
    const auto find = [&](const char* id) {
        return std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; });
    };
    const auto a = find("A");
    const auto b = find("B");
    ok &= expect(a != mods.end() && b != mods.end() && a->problem.empty() && b->problem.empty(), "two .luma mods read");
    if (a != mods.end() && b != mods.end()) {
        ok &= expect(a->overlaps.size() == 1u && a->overlaps[0].other == "B" && a->overlaps[0].settings == 4u &&
                         a->overlaps[0].files == 0u,
                     "A shares a tunable, a cell of a removed row, an English line and a lamp with B");
        ok &= expect(b->overlaps.size() == 1u && b->overlaps[0].other == "A" && b->overlaps[0].settings == 4u,
                     "B shares the same four with A");
    }
    const std::vector<std::string> cells = galaxy::luma::merge_keys("ObjectData/Things.bcsv.json",
                                                                    R"({"change":[{"where":{"id":1.5},"set":{"a":1,"b":"x"}}]})");
    ok &= expect(cells == std::vector<std::string>{"cell\tobjectdata/things.bcsv\tid=1.5\ta", "cell\tobjectdata/things.bcsv\tid=1.5\tb"},
                 "a change's cells by table, row and column");
    ok &= expect(galaxy::luma::merge_keys("ObjectData/Things.bcsv.json", "not json").empty() &&
                     galaxy::luma::merge_keys("Effect/Particles.jpc.json", R"({"change":[]})").empty(),
                 "no keys from what isn't JSON or adds particles");
    fs::remove_all(root, ec);
    return ok;
}

// Patches by key (luma.md 5.1) go to the cooker with their mod, file and game path, bottom of the list first, then
// layer and file order, with the mod order; a file that is not <game path>.json is named, not used. A mod of patches
// only changes the game.
bool patches_by_key_in_the_plan() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_patches_by_key");
    std::error_code ec;
    fs::remove_all(root, ec);
    const auto manifest = [](const char* id, const char* layers) {
        return std::string(R"({"format":"1.0","id":")") + id + R"(","name":"n","version":"1.0.0","game":{"id":"RMG"},"layers":[)" + layers + "]}";
    };
    write(root / "mods" / "top" / "luma.json", manifest("top", R"({"name":"base"})"));
    write(root / "mods" / "top" / "layers" / "base" / "patches" / "StageData" / "AstroGalaxy" / "jmp" / "Placement" / "Common" /
              "ObjInfo.json",
          R"({"patch":1,"key":["l_id"],"remove":[{"l_id":3}]})");
    write(root / "mods" / "low" / "luma.json", manifest("low", R"({"name":"one"},{"name":"two"})"));
    write(root / "mods" / "low" / "layers" / "one" / "patches" / "ObjectData" / "Things.bcsv.json", R"({"patch":1,"key":["name"]})");
    write(root / "mods" / "low" / "layers" / "one" / "patches" / "ObjectData" / "Notes.txt", "not a patch");
    write(root / "mods" / "low" / "layers" / "two" / "patches" / "ObjectData" / "Things.bcsv.json", R"({"patch":1,"key":["name"]})");
    write(root / "mods" / "low" / "layers" / "two" / "patches" / "Effect" / "Particles.json", R"({"patch":1,"key":["name"]})");
    // A video named for a game movie is played from the mod's folder; another file there is the game's to read.
    write(root / "mods" / "low" / "layers" / "two" / "files" / "MovieData" / "PrologueA.nmov", "video");
    write(root / "mods" / "low" / "layers" / "two" / "files" / "MovieData" / "PrologueB.webm", "video");
    write(root / "mods" / "low" / "layers" / "two" / "files" / "MovieData" / "EndingA.thp", "movie");
#if !defined(_WIN32)
    // A name with a tab would be other fields of the cooker's line (Windows has no such names).
    write(root / "mods" / "low" / "layers" / "two" / "patches" / "ObjectData" / "Tab\tName.bcsv.json", R"({"patch":1,"key":["name"]})");
#endif
    write(root / "mods.ini", "[top]\nenabled=1\norder=1\n[low]\nenabled=1\norder=2\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const auto changes = [&](const char* id) {
        const auto it = std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; });
        return it != mods.end() && it->enabled && it->problem.empty() && galaxy::mods::changes_game_files(*it);
    };
    ok &= expect(changes("top") && changes("low"), "a .luma of patches only changes the game");
    const galaxy::assets::AssetStore store;
    const galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", mods);
    std::vector<std::string> got;
    for (const galaxy::mods::ModPlan::Patch& p : plan.patches) got.push_back(p.mod_id + " " + p.entry + " " + p.disc);
    ok &= expect(got == std::vector<std::string>{
                            "low layers/one/patches/ObjectData/Things.bcsv.json ObjectData/Things.bcsv",
                            "low layers/two/patches/Effect/Particles.json Effect/Particles",
                            "low layers/two/patches/ObjectData/Things.bcsv.json ObjectData/Things.bcsv",
                            "top layers/base/patches/StageData/AstroGalaxy/jmp/Placement/Common/ObjInfo.json "
                            "StageData/AstroGalaxy/jmp/Placement/Common/ObjInfo"},
                 "the patches, bottom of the list first, then layer and file order");
    ok &= expect(plan.used == std::vector<std::string>{"low", "top"}, "the mod order, bottom of the list first");
    ok &= expect(plan.files.size() == 1u && plan.files[0].disc == "/MovieData/EndingA.thp",
                 "a package's videos stay out of the cook, which would hold them twice");
    ok &= expect(galaxy::mods::movie_folders(mods).size() == 1u, "and are played from its folder");
    ok &= expect(std::any_of(plan.notes.begin(), plan.notes.end(),
                             [](const std::string& n) { return n.find("layers/one/patches/ObjectData/Notes.txt") != std::string::npos; }),
                 "a file that is not a patch is named");
#if !defined(_WIN32)
    ok &= expect(std::any_of(plan.notes.begin(), plan.notes.end(),
                             [](const std::string& n) { return n.find("Tab\tName.bcsv.json is not used: its name holds a tab") != std::string::npos; }),
                 "a patch whose name holds a tab is left out and named");
#endif
    const std::string text = galaxy::mods::plan_text(plan, "RMGE01");
    ok &= expect(text.find("\n%mods\tlow\ttop\n") != std::string::npos &&
                     text.find("\n%patch\ttop\tlayers/base/patches/StageData/AstroGalaxy/jmp/Placement/Common/ObjInfo.json\t"
                               "StageData/AstroGalaxy/jmp/Placement/Common/ObjInfo\t") != std::string::npos,
                 "the cooker's plan has the mod order and each patch");
    const std::string signature = galaxy::mods::plan_signature(plan, "RMGE01");
    ok &= expect(signature.find("\n%mods\tlow\ttop\n") != std::string::npos && signature.find("%patch\tlow\t") != std::string::npos,
                 "the signature has the order and the patches");
    // The placement facts the start found (a package's luma folder, Android's unpacked copy) are the cooker's, by a line
    // of the plan; other facts are another signature. None set: no line, and the cooker reads them beside itself.
    ok &= expect(text.find("%facts") == std::string::npos && signature.find("%facts") == std::string::npos,
                 "no placement facts set: no %facts line");
    write(root / "facts" / "smg_game.luma-placement.json", "{}");
    galaxy::mods::set_placement_facts(root / "facts" / "smg_game.luma-placement.json");
    const std::string with_facts = galaxy::mods::plan_text(plan, "RMGE01");
    const std::string facts_signature = galaxy::mods::plan_signature(plan, "RMGE01");
    galaxy::mods::set_placement_facts({});
    ok &= expect(with_facts.find("\n%facts\t" + galaxy::path_text(root / "facts" / "smg_game.luma-placement.json") + "\n") !=
                         std::string::npos &&
                     with_facts.find("\n%facts\t") > with_facts.find("\n%patch\t"),
                 "the placement facts set: the plan names them after its patches");
    ok &= expect(facts_signature != signature && facts_signature.find("\n%facts\t") != std::string::npos,
                 "the placement facts are part of the signature");
    fs::remove_all(root, ec);
    return ok;
}

// A .luma that only sets the player's numbers, or only adds an object, is in the plan and asks for a restart; one with an
// empty layer folder sets nothing.
bool layer_only_mods() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_layer_only");
    std::error_code ec;
    fs::remove_all(root, ec);
    // A layer's old keys are read from pre_standard.layers.<name> (OLD-ROWS.md).
    const auto manifest = [](const char* id, const char* old) {
        return std::string(R"({"format":"1.0","id":")") + id + R"(","name":"n","version":"1.0.0","game":{"id":"RMG"},"layers":[{"name":"layer"}])" +
               (old[0] != 0 ? std::string(R"(,"pre_standard":{"layers":{"layer":)") + old + "}}" : std::string()) + "}";
    };
    write(root / "mods" / "consts" / "luma.json", manifest("consts", R"({"player_constants":{"both":{"mSpinIntervalTime":0}}})"));
    write(root / "mods" / "classes" / "luma.json", manifest("classes", R"({"object_classes":[{"name":"BigKuribo","like":"Kuribo"}]})"));
    write(root / "mods" / "hollow" / "luma.json", manifest("hollow", ""));
    for (const char* folder : {"consts", "classes", "hollow"}) fs::create_directories(root / "mods" / folder / "layers" / "layer", ec);
    write(root / "mods.ini", "[consts]\nenabled=1\norder=1\n[classes]\nenabled=1\norder=2\n[hollow]\nenabled=1\norder=3\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const auto sets = [&](const char* id) {
        const auto it = std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; });
        return it != mods.end() && it->enabled && it->problem.empty() && galaxy::mods::changes_game_files(*it);
    };
    ok &= expect(sets("consts") && sets("classes") && !sets("hollow"), "the player's numbers and a new object set the game; an empty layer doesn't");
    const galaxy::assets::AssetStore store;
    const galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", mods);
    ok &= expect(plan.rows.player_constants.size() == 2u && plan.rows.object_classes.size() == 1u,
                 "the plan has the number for Mario and Luigi, and the object");
    fs::remove_all(root, ec);
    return ok;
}

// A layer's assets/ is the mod's own store: each file a plan line at /Luma/<id>/<path>, the later layer's same path
// winning; each layer's assets/effects.json a change for the cook, in layer order.
bool layer_assets() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_layer_assets");
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path mod = root / "mods" / "fx-mod";  // an installed mod's folder is named by its id
    write(mod / "luma.json",
          R"({"format":"1.0","id":"fx-mod","name":"n","version":"1.0.0","game":{"id":"RMG"},"layers":[{"name":"base"},{"name":"night"}]})");
    write(mod / "layers" / "base" / "assets" / "spark.png", "base");
    write(mod / "layers" / "base" / "assets" / "effects.json", R"({"effects":[]})");
    write(mod / "layers" / "night" / "assets" / "spark.png", "night");
    write(mod / "layers" / "night" / "assets" / "sub" / "glow.bti", "glow");
    write(mod / "layers" / "night" / "assets" / "effects.json", R"({"effects":[]})");
    write(root / "mods.ini", "[fx-mod]\nenabled=1\norder=1\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const auto it = std::find_if(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& m) { return m.id == "fx-mod"; });
    ok &= expect(it != mods.end() && it->problem.empty() && galaxy::mods::changes_game_files(*it), "assets set the game");
    const galaxy::assets::AssetStore store;
    const galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", mods);
    const auto host_of = [&](const char* disc) {
        for (const galaxy::mods::ModPlan::File& f : plan.files) {
            if (f.disc == disc) return f.host;
        }
        return fs::path();
    };
    ok &= expect(host_of("/Luma/fx-mod/spark.png") == mod / "layers" / "night" / "assets" / "spark.png",
                 "the later layer's file wins its path");
    ok &= expect(host_of("/Luma/fx-mod/sub/glow.bti") == mod / "layers" / "night" / "assets" / "sub" / "glow.bti",
                 "a file in a sub-folder keeps its path");
    ok &= expect(host_of("/Luma/fx-mod/effects.json").empty() && plan.files.size() == 2u, "effects.json is not a file line");
    ok &= expect(plan.merges.size() == 2u && plan.merges[0].disc == "Luma/fx-mod/effects.json" &&
                     plan.merges[0].host == mod / "layers" / "base" / "assets" / "effects.json" &&
                     plan.merges[1].host == mod / "layers" / "night" / "assets" / "effects.json",
                 "each layer's effects.json is a change, in layer order");
    fs::remove_all(root, ec);
    return ok;
}

// A library mod ("library": true, code/<id>.lumi) adds nothing while no mod that is on needs it, directly or through
// another library. A mod that gives functions (code/<id>.lumi) without saying it is a library runs like any other.
bool libraries_load_when_needed() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_libraries");
    std::error_code ec;
    fs::remove_all(root, ec);
    const auto mod = [&](const char* id, const char* needs, bool gives, bool library) {
        const fs::path folder = root / "mods" / id;
        write(folder / "luma.json", std::string(R"({"format":"1.0","id":")") + id +
                                        R"(","name":"n","version":"1.0.0","game":{"id":"RMG"},)" + needs +
                                        (library ? R"("library":true,)" : "") + R"("layers":[{"name":"base"}]})");
        write(folder / "layers" / "base" / "assets" / "a.png", id);
        if (gives) write(folder / "code" / (std::string(id) + ".lumi"), "// declarations\n");
    };
    mod("game-mod", R"("needs":[{"id":"kit"}],)", false, false);
    mod("kit", R"("needs":[{"id":"base-kit"}],)", true, true);
    mod("base-kit", "", true, true);
    mod("lonely-kit", "", true, true);
    mod("giver", "", true, false);
    write(root / "mods.ini",
          "[game-mod]\nenabled=1\norder=1\n[kit]\nenabled=1\norder=2\n[base-kit]\nenabled=1\norder=3\n[lonely-kit]\nenabled=1\norder=4\n"
          "[giver]\nenabled=1\norder=5\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const galaxy::assets::AssetStore store;
    const auto loads = [](const galaxy::mods::ModPlan& plan, const char* id) {
        return std::find(plan.used.begin(), plan.used.end(), id) != plan.used.end();
    };
    galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", mods);
    ok &= expect(loads(plan, "game-mod") && loads(plan, "kit") && loads(plan, "base-kit"),
                 "a needed library loads, and the library it needs");
    ok &= expect(!loads(plan, "lonely-kit"), "a library no mod needs does not load");
    ok &= expect(loads(plan, "giver"), "a mod that gives functions without saying it is a library loads");
    const bool lonely_file = std::any_of(plan.files.begin(), plan.files.end(),
                                         [](const galaxy::mods::ModPlan::File& f) { return f.disc == "/Luma/lonely-kit/a.png"; });
    ok &= expect(!lonely_file, "a library no mod needs adds no file");
    const galaxy::mods::Libraries libraries = galaxy::mods::libraries_of(mods);
    ok &= expect(libraries.all == std::set<std::string>{"base-kit", "giver", "kit", "lonely-kit"} &&
                     libraries.idle == std::set<std::string>{"lonely-kit"},
                 "libraries_of names the libraries and the idle one");
    for (galaxy::mods::ModInfo& m : mods) {
        if (m.id == "game-mod") m.enabled = false;
    }
    plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", mods);
    ok &= expect(!loads(plan, "kit") && !loads(plan, "base-kit"), "with the mod needing them off, neither library loads");
    fs::remove_all(root, ec);
    return ok;
}

// A library is given the permissions the player gave the mods that need it, through other libraries too; a mod that
// needs no library gives nothing, and a mod's own permissions stay its own.
// `pack`: what the running ids start with, "" for mods of their own and "<pack id>+" for a modpack's members. The needs
// stay the luma.json ids in both, and so must every answer.
bool libraries_act_with_their_users_permissions(const std::string& pack) {
    bool ok = true;
    const auto file = [&pack](const char* id, std::vector<std::string> needs, std::vector<std::string> granted) {
        galaxy::mods::PluginFile f;
        f.mod_id = pack + id;
        f.needs = std::move(needs);
        f.granted = std::move(granted);
        return f;
    };
    std::vector<galaxy::mods::PluginFile> plugins{
        file("base-kit", {}, {}),
        file("kit", {"base-kit"}, {}),
        file("racer", {"kit"}, {"net.local"}),
        file("replay", {"kit"}, {"input.inject", "net.local"}),
        file("alone", {}, {"save.game"}),
    };
    galaxy::mods::grant_libraries_for_users(plugins, {"base-kit", "kit"});
    const auto has = [](const galaxy::mods::PluginFile& f, std::vector<std::string> want) {
        std::vector<std::string> got = f.granted;
        std::sort(got.begin(), got.end());
        std::sort(want.begin(), want.end());
        return got == want;
    };
    ok &= expect(has(plugins[1], {"input.inject", "net.local"}), "a library gets its users' permissions, each once");
    ok &= expect(has(plugins[0], {"input.inject", "net.local"}), "and the library it needs gets them through it");
    ok &= expect(has(plugins[2], {"net.local"}) && has(plugins[4], {"save.game"}), "a mod's own permissions stay its own");
    return ok;
}

// One mod, two names (mod_identity.h): the questions asked of a running mod's id, alone and as a modpack's member.
bool a_mod_in_a_pack_is_the_mod() {
    using galaxy::mods::content_id;
    using galaxy::mods::key_names_mod;
    using galaxy::mods::keys_name_mod;
    bool ok = true;
    for (const std::string pack : {std::string(), std::string("some-pack+"), std::string(64, 'p') + "+"}) {
        const std::string running = pack + "kit";
        ok &= expect(content_id(running) == "kit" && std::string_view(nebula_mod_content_id(running.c_str())) == "kit",
                     "its files are under its luma.json id");
        ok &= expect(key_names_mod(running, "kit") && key_names_mod(running, running), "a need and its whole id name it");
        ok &= expect(!key_names_mod(running, "it") && !key_names_mod(running, "kit2") && !key_names_mod(running, "") &&
                         !key_names_mod(running, "other+kit") && !key_names_mod(running, "some-pack"),
                     "a part of an id, another pack's member and the pack itself do not");
        const std::string started[] = {"first", running};
        ok &= expect(keys_name_mod(started, "kit") && !keys_name_mod(started, "some-pack") && !keys_name_mod({}, "kit"),
                     "the mods that started hold the one needed");
    }
    ok &= expect(content_id("").empty() && content_id("pack+").empty() && nebula_mod_content_id(nullptr) == nullptr, "no id: none");
    return ok;
}

// Files of one name in different folders are different files, for the overlaps and the count the Mods page shows (A-19).
bool files_of_one_name_are_apart() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_same_names");
    std::error_code ec;
    fs::remove_all(root, ec);
    write(root / "mods" / "French" / "UsFrench" / "MessageData" / "Message.arc", "a");
    write(root / "mods" / "Spanish" / "UsSpanish" / "MessageData" / "Message.arc", "b");
    write(root / "mods" / "Spanish" / "UsFrench" / "SystemData" / "Message.arc", "b");
    write(root / "mods" / "Other" / "UsFrench" / "messagedata" / "message.arc", "c");
    write(root / "mods.ini", "[French]\nenabled=1\norder=1\n[Spanish]\nenabled=1\norder=2\n[Other]\nenabled=1\norder=3\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const auto of = [&](const char* id) { return std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; }); };
    const auto french = of("French");
    const auto spanish = of("Spanish");
    ok &= expect(french != mods.end() && french->overlaps.size() == 1u && french->overlaps[0].other == "Other" && french->overlaps[0].files == 1u,
                 "the one file both change is the overlap, in any letter case");
    ok &= expect(spanish != mods.end() && spanish->overlaps.empty(), "another language's file of the same name is not");
    fs::remove_all(root, ec);
    return ok;
}

// Two folder mods that each add a galaxy: the saves are the higher one's, as for every other choice of saves.
bool galaxy_saves() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_galaxy_saves");
    std::error_code ec;
    fs::remove_all(root, ec);
    write(root / "mods" / "Top" / "StageData" / "TopGalaxy" / "TopGalaxyScenario.arc", "a");
    write(root / "mods" / "Low" / "StageData" / "LowGalaxy" / "LowGalaxyScenario.arc", "b");
    write(root / "mods.ini", "[Top]\nenabled=1\norder=1\n[Low]\nenabled=1\norder=2\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const galaxy::assets::AssetStore store;
    galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", galaxy::mods::scan_mods());
    ok &= expect(plan.save_folder.filename() == "Top" && plan.files.size() == 2u, "two new galaxies play on the higher mod's saves");
    write(root / "mods.ini", "[Top]\nenabled=1\norder=2\n[Low]\nenabled=1\norder=1\n");
    plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", galaxy::mods::scan_mods());
    ok &= expect(plan.save_folder.filename() == "Low", "and the other's when the order turns");
    fs::remove_all(root, ec);
    return ok;
}

// Importing a .luma: a new one by its id; the same id in a folder of another name is the one updated, with both versions
// named; an older version says it goes back; a folder of its name holding another mod is left alone.
bool luma_import() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_luma_import");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "mods");
    const auto make = [&](const fs::path& file, const char* version) {
        archive* w = archive_write_new();
        archive_write_set_format(w, ARCHIVE_FORMAT_ZIP);
        archive_write_open_filename(w, file.string().c_str());
        const std::string manifest = std::string(R"({"format":"1.0","id":"kaizo","name":"Kaizo","version":")") + version +
                                     R"(","game":{"id":"RMG"},"layers":[{"name":"layer"}]})";
        for (const auto& [name, data] : std::vector<std::pair<std::string, std::string>>{{"luma.json", manifest}, {"layers/layer/files/a.txt", version}}) {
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
    };
    make(root / "Kaizo v1.luma", "1.0.0");
    make(root / "Kaizo v2.luma", "1.1.0");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const galaxy::mods::ImportResult first = galaxy::mods::import_mod(root / "Kaizo v1.luma", root / "mods");
    ok &= expect(first.ok && first.id == "kaizo" && !first.replaced && fs::exists(root / "mods" / "kaizo" / "luma.json"),
                 "a .luma goes to the folder of its id");
    // A file made read-only (as an unpacker or a copy from a disc leaves them) does not stop the update.
    fs::permissions(root / "mods" / "kaizo" / "layers" / "layer" / "files" / "a.txt",
                    fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove, ec);
    fs::rename(root / "mods" / "kaizo", root / "mods" / "My Kaizo", ec);
    write(root / "mods" / "kaizo" / "riivolution" / "other.xml", "<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>");
    {
        // The install screen's read (services/mods.md 9): the archive's id and version, and the installed one of its id
        // found in a folder of another name; nothing installed for an id no folder holds.
        const galaxy::mods::ImportPeek peek = galaxy::mods::peek_import(root / "Kaizo v2.luma", root / "mods");
        ok &= expect(peek.id == "kaizo" && peek.version == "1.1.0" && peek.installed == "1.0.0",
                     "a file's mod and the installed version of its id are read before importing");
        const galaxy::mods::ImportPeek none = galaxy::mods::peek_import(root / "Kaizo v2.luma", root / "empty");
        ok &= expect(none.id == "kaizo" && none.installed.empty(), "no installed version where no mod of its id is");
        const galaxy::mods::ImportPeek bad = galaxy::mods::peek_import(root / "missing.luma", root / "mods");
        ok &= expect(bad.id.empty() && bad.version.empty(), "a file that cannot be read gives nothing");
    }
    const galaxy::mods::ImportResult update = galaxy::mods::import_mod(root / "Kaizo v2.luma", root / "mods");
    ok &= expect(update.ok && update.replaced && update.id == "My Kaizo" && update.old_version == "1.0.0" &&
                     update.new_version == "1.1.0" && update.message == "UPDATED: Kaizo (1.0.0 TO 1.1.0)",
                 "the folder holding its id is updated, and the versions named");
    ok &= expect(fs::exists(root / "mods" / "kaizo" / "riivolution" / "other.xml"), "a folder of its name holding another mod stays");
    {
        // Another run cut off during an update (its mod moved aside, the new one still staged) and during an import: the
        // mod goes back, the staging goes; a moved-aside copy whose mod is in place goes too.
        const fs::path tidy = root / "tidy";
        fs::create_directories(tidy / ".importing-cut-previous-4000000000-0", ec);
        write(tidy / ".importing-cut-previous-4000000000-0" / "luma.json", "{}");
        write(tidy / ".importing-cut-4000000000-1" / "half.txt", "x");
        write(tidy / ".importing-kept-previous-4000000000-2" / "old.txt", "x");
        write(tidy / "kept" / "luma.json", "{}");
        write(tidy / ".importing-odd" / "a.txt", "x");
        galaxy::mods::apply_pending_updates(tidy);
        ok &= expect(fs::exists(tidy / "cut" / "luma.json") && !fs::exists(tidy / ".importing-cut-previous-4000000000-0") &&
                         !fs::exists(tidy / ".importing-cut-4000000000-1") && !fs::exists(tidy / ".importing-kept-previous-4000000000-2") &&
                         fs::exists(tidy / "kept" / "luma.json") && fs::exists(tidy / ".importing-odd" / "a.txt"),
                     "a cut-off update's mod goes back and its staging goes");
#if defined(_WIN32)
        // The same with a file of the moved-aside mod held by another program: it is the player's only copy, and waits whole.
        const fs::path aside = tidy / ".importing-only-previous-4000000000-3";
        write(aside / "a.txt", "a");
        write(aside / "luma.json", "{}");
        {
            galaxy::test::Held held(aside / "luma.json");  // a deletion would have taken a.txt before it stops here
            galaxy::mods::apply_pending_updates(tidy);
            ok &= expect(held.ok() && fs::exists(aside / "a.txt") && fs::exists(aside / "luma.json") && !fs::exists(tidy / "only"),
                         "a cut-off update's mod that is held stays whole");
        }
        galaxy::mods::apply_pending_updates(tidy);
        ok &= expect(fs::exists(tidy / "only" / "a.txt") && fs::exists(tidy / "only" / "luma.json") && !fs::exists(aside),
                     "and goes back at the next start");
#endif
    }
    const auto version_in = [](const fs::path& folder) {
        std::ifstream in(folder / "layers" / "layer" / "files" / "a.txt");
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    // M-106: an older version is not placed until the player chooses it.
    const galaxy::mods::ImportResult back = galaxy::mods::import_mod(root / "Kaizo v1.luma", root / "mods");
    ok &= expect(!back.ok && back.older && !back.replaced && back.id == "My Kaizo" &&
                     back.message == "OLDER VERSION: Kaizo (1.1.0 TO 1.0.0)" && version_in(root / "mods" / "My Kaizo") == "1.1.0",
                 "an older version is not placed unasked, and says so");
    const galaxy::mods::ImportResult chosen = galaxy::mods::import_mod(root / "Kaizo v1.luma", root / "mods", {}, nullptr, {}, true);
    ok &= expect(chosen.ok && !chosen.older && chosen.replaced && chosen.id == "My Kaizo" &&
                     chosen.message == "OLDER VERSION: Kaizo (1.1.0 TO 1.0.0)" && version_in(root / "mods" / "My Kaizo") == "1.0.0",
                 "chosen, the older version takes its place");
    {
        // M-107: an update of a mod this run plays waits in .update-<id> on every system; its folder stays as it was.
        fs::create_directories(root / "playing", ec);
        galaxy::mods::ModInfo playing;
        playing.id = "My Kaizo";
        playing.path = root / "playing";
        playing.enabled = true;
        const galaxy::assets::AssetStore none;
        (void)galaxy::mods::plan_mod_changes(none, "RMGE01", "UsEnglish", {playing});
        const galaxy::mods::ImportResult waits = galaxy::mods::import_mod(root / "Kaizo v2.luma", root / "mods");
        ok &= expect(waits.ok && waits.pending && waits.replaced && version_in(root / "mods" / "My Kaizo") == "1.0.0" &&
                         version_in(root / "mods" / ".update-My Kaizo") == "1.1.0",
                     "an update of a mod this run plays waits for the next start");
        (void)galaxy::mods::plan_mod_changes(none, "RMGE01", "UsEnglish", {});
        galaxy::mods::apply_pending_updates(root / "mods");
        ok &= expect(version_in(root / "mods" / "My Kaizo") == "1.1.0" && !fs::exists(root / "mods" / ".update-My Kaizo"),
                     "at the next start the waiting update takes its place");
    }
    fs::remove_all(root / "mods" / "My Kaizo", ec);
    const galaxy::mods::ImportResult beside = galaxy::mods::import_mod(root / "Kaizo v2.luma", root / "mods");
    ok &= expect(beside.ok && beside.id == "kaizo-2" && !beside.replaced, "with its name taken by another mod, a name of its own");
    ok &= expect(galaxy::mods::import_mod(root / "Kaizo v2.luma", root / "mods").already, "the same .luma again: nothing added");
#if defined(_WIN32)
    // A mod whose folder Windows won't move (a file in it open in another program): the update waits as
    // .update-<name> and takes its place at the next start; removing it leaves it whole.
    const fs::path held = root / "mods" / "kaizo-2" / "layers" / "layer" / "files" / "a.txt";
    const HANDLE open = CreateFileW(held.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    ok &= expect(open != INVALID_HANDLE_VALUE, "a file of the mod held open");
    const galaxy::mods::ImportResult waits = galaxy::mods::import_mod(root / "Kaizo v1.luma", root / "mods", {}, nullptr, {}, true);
    ok &= expect(waits.ok && waits.pending && waits.replaced && waits.id == "kaizo-2" &&
                     fs::exists(root / "mods" / ".update-kaizo-2" / "luma.json"),
                 "an update of a mod in use waits beside it");
    std::string message;
    ok &= expect(!galaxy::mods::remove_mod(root / "mods", "kaizo-2", &message) && fs::exists(root / "mods" / "kaizo-2" / "luma.json") &&
                     fs::exists(held) && message.starts_with("IN USE: kaizo-2"),
                 "a mod in use is not removed, nor half removed");
    galaxy::mods::apply_pending_updates(root / "mods");
    ok &= expect(fs::exists(root / "mods" / ".update-kaizo-2"), "still in use at the start: the update waits on");
    CloseHandle(open);
    galaxy::mods::apply_pending_updates(root / "mods");
    std::ifstream now(held);
    const std::string text((std::istreambuf_iterator<char>(now)), std::istreambuf_iterator<char>());
    now.close();
    ok &= expect(text == "1.0.0" && !fs::exists(root / "mods" / ".update-kaizo-2"), "at the next start the update takes its place");
#endif
    fs::remove_all(root, ec);
    return ok;
}

// What an import places is what was checked and what was written: a .luma is checked as the player gave it before anything of
// it is unpacked (M-7), a package holding an entry no mod may have is refused whole, another archive's is left out and
// named, and a file the disk took short refuses the import (M-18).
void cut_short(const fs::path& file) {
    if (file.filename() != "big.bin") return;
    std::error_code error;
    fs::resize_file(file, fs::file_size(file, error) - 1u, error);
}

std::string read_all(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// The mods folder as hands leave it (A-21, A-23..A-25, A-27): a folder not named by its mod, choices drafted over an update that
// moved them, an update that waits while the player takes the mod out or puts the old one back, a folder that holds the mods.
bool folders_moved_by_hand() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_by_hand");
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path mods = root / "mods";
    const auto luma_json = [](const std::string& id, const std::string& version) {
        return R"({"format":"1.0","id":")" + id + R"(","name":"N","version":")" + version + R"(","authors":["a"],"summary":"s","license":"MIT","nebula":">=2.0.0"})";
    };
    write(mods / "My Mod (1)" / "luma.json", luma_json("my-mod", "1.0.0"));
    write(mods / "twice" / "luma.json", luma_json("twice", "1.0.0"));
    write(mods / "twice - Copy" / "luma.json", luma_json("twice", "1.0.0"));
    write(mods / "Plain files" / "a.arc", "x");
    write(root / "mods.ini", "[My Mod (1)]\nenabled=0\norder=3\noption.x=2\n[twice]\nenabled=1\n");
    galaxy::mods::name_folders_by_id(mods, root / "mods.ini");
    ok &= expect(fs::exists(mods / "my-mod" / "luma.json") && !fs::exists(mods / "My Mod (1)"), "a renamed mod has its id's name again");
    ok &= expect(fs::exists(mods / "twice - Copy") && fs::exists(mods / "twice") && fs::exists(mods / "Plain files"),
                 "a second copy and a folder of files keep theirs");
    ok &= expect(read_all(root / "mods.ini") == "[my-mod]\nenabled=0\norder=3\noption.x=2\n[twice]\nenabled=1\n", "its choices went with it");
    galaxy::mods::name_folders_by_id(mods, root / "mods.ini");
    ok &= expect(fs::exists(mods / "my-mod" / "luma.json"), "and it stays");

    galaxy::mods::ModInfo was;
    was.id = "m";
    was.options = {{"speed", {}, {}, {"Slow", "Fast"}, {}, 2u, {"slow", "fast"}, true}, {"gone", {}, {}, {"A"}, {}, 1u, {"a"}}, {"hud", {}, {}, {"On"}, {}, 0u, {"on"}}};
    galaxy::mods::ModInfo now = was;
    now.options = {{"hud", {}, {}, {"On"}, {}, 1u, {"on"}}, {"speed", {}, {}, {"Fast", "Middle", "Slow"}, {}, 3u, {"fast", "middle", "slow"}, true}, {"new", {}, {}, {"A"}, {}, 1u, {"a"}}};
    const std::vector<galaxy::mods::ModInfo> merged = galaxy::mods::merge_rescan({was}, {now});
    ok &= expect(merged.size() == 1u && merged[0].options[0].selected == 0u && merged[0].options[1].selected == 1u && merged[0].options[2].selected == 1u,
                 "a drafted choice is found by its option's key and its own id");

    const fs::path update = mods / ".update-my-mod";
    ok &= expect(galaxy::mods::next_start_folder(mods / "my-mod") == mods / "my-mod", "no update waits");
    write(update / "luma.json", luma_json("my-mod", "2.0.0"));
    ok &= expect(galaxy::mods::next_start_folder(mods / "my-mod") == update, "the next start plays the update that waits");
    write(mods / "packs" / "p" / "members" / "m" / "luma.json", luma_json("m", "1.0.0"));
    write(mods / "packs" / ".update-p" / "members" / "m" / "luma.json", luma_json("m", "2.0.0"));
    ok &= expect(galaxy::mods::next_start_folder(mods / "packs" / "p" / "members" / "m") == mods / "packs" / ".update-p" / "members" / "m", "and a pack's");
    ok &= expect(galaxy::mods::placed_folder(mods, "p+m") && galaxy::mods::placed_folder(mods, "my-mod") && !galaxy::mods::placed_folder(mods, "p+n") &&
                     !galaxy::mods::placed_folder(mods, "m"),
                 "a pack's member is placed under its pack");

    const fs::path reports = mods / ".cooked" / "validate";
    for (const char* name : {"my-mod.kept", "my-mod.check", "my-mod-2.kept", "p+m.kept"}) write(reports / name, "old");
    write(root / "old" / "my-mod" / "luma.json", luma_json("my-mod", "1.0.0"));
    const galaxy::mods::ImportResult again = galaxy::mods::import_mod(root / "old" / "my-mod", mods);
    ok &= expect(again.ok && again.already && !fs::exists(update), "the old version chosen again: the update that waited is dropped");
    write(update / "luma.json", luma_json("my-mod", "2.0.0"));
    write(root / "new" / "my-mod" / "luma.json", luma_json("my-mod", "1.5.0"));
    const galaxy::mods::ImportResult newer = galaxy::mods::import_mod(root / "new" / "my-mod", mods);
    ok &= expect(newer.ok && newer.replaced && !fs::exists(update) && !fs::exists(reports / "my-mod.kept") && !fs::exists(reports / "my-mod.check") &&
                     fs::exists(reports / "my-mod-2.kept") && fs::exists(reports / "p+m.kept"),
                 "an update's old reports go, the others' stay");
    write(update / "luma.json", luma_json("my-mod", "2.0.0"));
    ok &= expect(galaxy::mods::remove_mod(mods, "my-mod", nullptr) && !fs::exists(update), "a removed mod's update goes with it");
    ok &= expect(galaxy::mods::remove_pack(mods, "p", nullptr) && !fs::exists(mods / "packs" / ".update-p") && !fs::exists(reports / "p+m.kept"),
                 "and a removed pack's, with its members' reports");

    const galaxy::mods::ImportResult above = galaxy::mods::import_mod(root, mods);
    bool staged = false;
    for (const auto& entry : fs::directory_iterator(mods)) staged |= entry.path().filename().string().starts_with(".importing-");
    ok &= expect(!above.ok && above.message == "THIS FOLDER HOLDS THE MODS FOLDER" && !staged, "a folder that holds the mods folder is refused");
    fs::remove_all(root, ec);
    return ok;
}

bool import_is_what_was_checked() {
    using galaxy::mods::ImportResult;
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_import_checked");
    const fs::path mods = root / "mods";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(mods);
    galaxy::mods::set_mods_folder(mods, root / "mods.ini", "RMGE01");
    struct Entry {
        std::string name;
        std::string data;
        bool link = false;
    };
    const auto make = [&](const fs::path& file, const std::vector<Entry>& entries) {
        archive* w = archive_write_new();
        archive_write_set_format(w, ARCHIVE_FORMAT_ZIP);
        archive_write_open_filename(w, file.string().c_str());
        for (const Entry& entry : entries) {
            archive_entry* e = archive_entry_new();
            archive_entry_set_pathname(e, entry.name.c_str());
            archive_entry_set_filetype(e, entry.link ? AE_IFLNK : AE_IFREG);
            if (entry.link) archive_entry_set_symlink(e, entry.data.c_str());
            archive_entry_set_size(e, entry.link ? 0 : static_cast<la_int64_t>(entry.data.size()));
            archive_entry_set_perm(e, 0644);
            archive_write_header(w, e);
            if (!entry.link) archive_write_data(w, entry.data.data(), entry.data.size());
            archive_entry_free(e);
        }
        archive_write_close(w);
        archive_write_free(w);
    };
    const auto left = [&] {
        std::string names;
        for (const auto& entry : fs::directory_iterator(mods, ec)) names += entry.path().filename().string() + " ";
        return names;
    };
    const std::string manifest = R"({"format":"1.0","id":"whole","name":"Whole","version":"1.0.0","game":{"id":"RMG"},"layers":[{"name":"layer"}]})";
    const std::vector<Entry> good = {{"luma.json", manifest}, {"layers/layer/files/big.bin", std::string(70000, 'b')}};

    // The order: the file first, with nothing unpacked; then the folder that is placed.
    make(root / "Whole.luma", good);
    std::vector<std::string> asked;
    bool nothing_unpacked = false;
    bool refuse_file = true;
    const galaxy::mods::ImportCheck check = [&](const fs::path& at, const std::string& id, ImportResult& r) {
        const bool file = fs::is_regular_file(at, ec);
        asked.push_back((file ? "file " : "folder ") + id);
        if (file) nothing_unpacked = left().find(".importing-") == std::string::npos;
        r.checked = true;
        r.findings.push_back({file && refuse_file, file ? 108u : 317u, "Whole.luma", file ? "of the file" : "of the folder", 0u, 0u});
        r.refused = file && refuse_file;
        return !r.refused;
    };
    ImportResult r = galaxy::mods::import_mod(root / "Whole.luma", mods, {}, nullptr, check);
    ok &= expect(!r.ok && r.refused && r.title == "Whole" && r.findings.size() == 1u && r.findings[0].text == "of the file" && left().empty(),
                 "a .luma its check refuses is not imported");
    ok &= expect(asked == std::vector<std::string>{"file whole"} && nothing_unpacked, "it was checked as given, before anything was unpacked");
    refuse_file = false;
    asked.clear();
    r = galaxy::mods::import_mod(root / "Whole.luma", mods, {}, nullptr, check);
    ok &= expect(r.ok && r.id == "whole" && asked == std::vector<std::string>{"file whole", "folder whole"}, "one that passes is checked again as it is placed");
    ok &= expect(r.findings.size() == 2u && r.findings[0].text == "of the file" && r.findings[1].text == "of the folder",
                 "the notes on the file's own form stay beside the folder's");
    fs::rename(mods / "whole", mods / "Other Name", ec);
    asked.clear();
    make(root / "Whole 2.luma", {{"luma.json", manifest}, {"layers/layer/files/big.bin", "new"}});
    r = galaxy::mods::import_mod(root / "Whole 2.luma", mods, {}, nullptr, check);
    ok &= expect(r.ok && r.replaced && asked == std::vector<std::string>{"file Other Name", "folder Other Name"},
                 "an update's check is given the folder it replaces");
    ok &= expect(galaxy::mods::remove_mod(mods, "Other Name", nullptr), "the mod removed");

    // Entries no mod may have.
    const std::vector<Entry> hostile = {{"../up.txt", "x"}, {"C:/drive.txt", "x"}, {"layers/layer/files/NUL.txt", "x"}, {"layers/link", "../../..", true}};
    for (const Entry& one : hostile) {
        std::vector<Entry> entries = good;
        entries.push_back(one);
        make(root / "Bad.luma", entries);
        r = galaxy::mods::import_mod(root / "Bad.luma", mods);
        ok &= expect(!r.ok && r.refused && r.skipped == 1u && r.findings.size() == 1u && r.findings[0].error && left().empty(),
                     ("a .luma holding " + one.name + " is refused whole").c_str());
        make(root / "Bad.zip", entries);
        r = galaxy::mods::import_mod(root / "Bad.zip", mods);
        ok &= expect(!r.ok && r.refused && left().empty(), ("so is a package in a .zip holding " + one.name).c_str());
    }
    make(root / "Plain.zip", {{"riivolution/plain.xml", "<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>"}, {"a/big.bin", std::string(70000, 'b')},
                              {"../up\x01.txt", "x"}, {"a/link", "../../..", true}, {"a/Thumbs.db", "x"}});
    r = galaxy::mods::import_mod(root / "Plain.zip", mods);
    ok &= expect(r.ok && r.skipped == 2u && r.skipped_names == std::vector<std::string>{"../up?.txt", "a/link"},
                 "another archive's are left out and named; what a system leaves behind is not");
    ok &= expect(galaxy::mods::remove_mod(mods, "Plain", nullptr) && left().empty(), "the plain mod removed");

    // A disk that ran full: the last bytes are missing after the close, of an archive's file, a folder's, a pack's member's.
    galaxy::mods::detail::g_import_file_closed = cut_short;
    r = galaxy::mods::import_mod(root / "Plain.zip", mods);
    ok &= expect(!r.ok && r.message == "CANNOT WRITE: big.bin. IS THE DISK FULL?" && left().empty(), "a file cut short in an archive's import refuses it");
    write(root / "Folder" / "a" / "big.bin", std::string(70000, 'b'));
    r = galaxy::mods::import_mod(root / "Folder", mods);
    ok &= expect(!r.ok && r.message == "CANNOT WRITE: big.bin. IS THE DISK FULL?" && left().empty(), "and in a folder's");
    const galaxy::mods::PackCheck passes = [](const fs::path&, galaxy::mods::PackFacts& facts, ImportResult& result) {
        facts.id = "a-pack";
        facts.version = "1.0.0";
        facts.members = {{"whole", "1.0.0", "mods/whole.luma", true, true, "", ""}};
        result.checked = true;
        return true;
    };
    const auto read = [](const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    make(root / "Pack.lumas", {{"pack.json", "{}"}, {"mods/whole.luma", read(root / "Whole.luma")}});
    r = galaxy::mods::import_pack(root / "Pack.lumas", mods, passes);
    const fs::path pack = galaxy::mods::packs_folder(mods) / "a-pack";
    ok &= expect(!r.ok && r.message == "CANNOT WRITE: big.bin. IS THE DISK FULL?" && !fs::exists(pack), "and in a pack's member");
    galaxy::mods::detail::g_import_file_closed = nullptr;
    // A drive that cannot say one file's size (file_size() then gives the largest number there is), and what is never copied: neither
    // is counted against the room.
    write(root / "Folder" / "a" / "Thumbs.db", "x");
    write(root / "Folder" / "__MACOSX" / "a" / "big.bin", "x");
    fs::create_symlink(root / "Folder" / "a" / "big.bin", root / "Folder" / "a" / "link.bin", ec);  // where the system lets a program make one
    galaxy::mods::detail::g_import_file_size = [](const fs::path& file, std::error_code& error) -> std::uintmax_t {
        if (file.filename() == "big.bin" && file.parent_path().parent_path().filename() == "Folder") {
            error = std::make_error_code(std::errc::io_error);
            return static_cast<std::uintmax_t>(-1);
        }
        return static_cast<std::uintmax_t>(1) << 60;
    };
    r = galaxy::mods::import_mod(root / "Folder", mods);
    ok &= expect(r.ok && r.files == 1u, ("a size that cannot be read is no full disk: " + r.message).c_str());
    galaxy::mods::detail::g_import_file_size = nullptr;
    ok &= expect(galaxy::mods::remove_mod(mods, r.id, nullptr) && !fs::exists(mods / r.id), "the folder's mod removed");
    r = galaxy::mods::import_pack(root / "Pack.lumas", mods, passes);
    ok &= expect(r.ok && fs::file_size(pack / "members" / "whole" / "layers" / "layer" / "files" / "big.bin", ec) == 70000u, "whole, the pack is placed");
    fs::remove_all(pack, ec);
    std::vector<Entry> bad = good;
    bad.push_back(hostile.back());
    make(root / "Bad.luma", bad);
    make(root / "Pack.lumas", {{"pack.json", "{}"}, {"mods/whole.luma", read(root / "Bad.luma")}});
    r = galaxy::mods::import_pack(root / "Pack.lumas", mods, passes);
    ok &= expect(!r.ok && r.refused && r.findings.size() == 1u && r.findings[0].file == "mods/whole.luma" && !fs::exists(pack),
                 "a member holding an entry no mod may have refuses its pack");
    fs::remove_all(root, ec);
    return ok;
}

// What the list decides of .luma mods: another copy, a chain of needs that loses its end and two mods that can't run
// together are left to the validator (L800 to L802, each start); damaged manifests, where new mods go, a folder named
// in any script, and a .luma's movies used while it runs.
bool luma_rules() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_luma_rules");
    std::error_code ec;
    fs::remove_all(root, ec);
    const auto manifest = [](const char* id, const char* more) {
        return std::string(R"({"format":"1.0","id":")") + id + R"(","name":"n","version":"1.0.0","game":{"id":"RMG"},)" + more +
               R"("layers":[{"name":"layer"}]})";
    };
    const auto mod = [&](const char* folder, const char* id, const char* more) {
        write(root / "mods" / folder / "luma.json", manifest(id, more));
        fs::create_directories(root / "mods" / folder / "layers" / "layer", ec);
    };
    mod("A", "mod-a", "");
    mod("A copy", "mod-a", "");
    mod("C1", "chain-1", R"("needs":[{"id":"chain-2"}],)");
    mod("C2", "chain-2", R"("needs":[{"id":"chain-3"}],)");
    mod("X", "mod-x", "");
    mod("Y", "mod-y", R"("conflicts":[{"id":"mod-x","why":"Both change the lives."}],)");
    mod("M", "mod-m", "");
    write(root / "mods" / "M" / "layers" / "layer" / "files" / "MovieData" / "opening.mp4", "movie");
    // What the reader refuses in its own words: a cut-off luma.json, a layer folder missing. A later format reads its
    // format and id only, and the second game reads: both are the validator's to refuse (L205, L207).
    write(root / "mods" / "Cut" / "luma.json", R"({"format":"1.0","id":"cut","na)");
    write(root / "mods" / "Later" / "luma.json", R"({"format":"2.0","id":"later","anything":[1,2]})");
    write(root / "mods" / "Hollow" / "luma.json", manifest("hollow", ""));
    // Where new mods ask to go: one loading after P goes above it (the top wins), one loading before P below it.
    mod("P", "mod-p", "");
    mod("Q after P", "mod-q", R"("load":{"after":["mod-p"]},)");
    mod("0 before P", "mod-r", R"("load":{"before":["mod-p"]},)");
    // A folder named in any script, with spaces.
    const std::string unicode = reinterpret_cast<const char*>(u8"Ünïcode ☆ mod");
    write(root / "mods" / fs::path(u8"Ünïcode ☆ mod") / "luma.json", manifest("unicode", ""));
    fs::create_directories(root / "mods" / fs::path(u8"Ünïcode ☆ mod") / "layers" / "layer", ec);
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const auto problem = [&](const char* id) {
        const auto it = std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; });
        return it == mods.end() ? std::string("(missing)") : it->problem;
    };
    // Another copy, needs and conflicts are the validator's at each start (L800 to L802, modlog::check_packages): the
    // list itself leaves them alone.
    ok &= expect(problem("A").empty() && problem("A copy").empty(), "another copy is the validator's (L802)");
    ok &= expect(problem("C2").empty() && problem("C1").empty(), "what a mod needs is the validator's (L800)");
    ok &= expect(problem("X").empty() && problem("Y").empty(), "what a mod can't run with is the validator's (L801)");
    // The Mods page's draft says them as the player changes the list (mark_needs): the chain loses its end
    // and its start with it; the mod naming the conflict is the one off; another copy stays the validator's.
    {
        std::vector<galaxy::mods::ModInfo> draft = mods;
        galaxy::mods::mark_needs(draft);
        const auto drafted = [&](const char* id) {
            const auto it = std::find_if(draft.begin(), draft.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; });
            return it == draft.end() ? std::string("(missing)") : it->problem;
        };
        ok &= expect(drafted("C2") == "THIS MOD NEEDS: chain-3", "the draft: a need not in the list");
        ok &= expect(drafted("C1").starts_with("THIS MOD NEEDS: "), "the draft: a need that is not working");
        ok &= expect(drafted("X").empty() && drafted("Y").starts_with("THIS MOD CAN'T RUN WITH: "),
                     "the draft: the mod naming a conflict is off");
        ok &= expect(drafted("A").empty() && drafted("A copy").empty() && drafted("P").empty(), "the draft: the rest run");
        for (galaxy::mods::ModInfo& m : draft) {
            if (m.id == "X") m.enabled = false;
            m.problem = m.own_problem;
        }
        galaxy::mods::mark_needs(draft);
        ok &= expect(drafted("Y").empty(), "the draft: a conflict turned off lets the mod run");
    }
    ok &= expect(problem("Cut") == "THIS FILE IS DAMAGED", "a cut-off luma.json is damaged");
    ok &= expect(problem("Later") != "THIS FILE IS DAMAGED", "a later format is not called damaged (L205 refuses it)");
    ok &= expect(problem("Hollow") == "THIS FILE IS DAMAGED", "a layer folder missing is damaged");
    ok &= expect(problem(unicode.c_str()).empty(), "a folder named in any script runs");
    const auto place = [&](const char* id) {
        return std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; }) - mods.begin();
    };
    ok &= expect(place("Q after P") < place("P") && place("0 before P") > place("P"), "load_after and load_before place a new mod");
    const std::vector<fs::path> movies = galaxy::mods::movie_folders(mods);
    ok &= expect(movies.size() == 1u && movies[0].filename() == "MovieData" && movies[0].parent_path().filename() == "files",
                 "a .luma's movies at their game path are used");
    fs::remove_all(root, ec);
    return ok;
}

}  // namespace

// A names index whose thread cannot be made (P-287): a waiter there before, and one after, is let go with false, not
// kept for ever; the index is not started, so a later start goes ahead. Runs before any other test starts the index.
bool texture_index_with_no_thread() {
    using namespace galaxy::textures;
    static std::atomic<bool> starting{false};
    static std::atomic<int> waited{0};  // 0: still waiting; 1: let go with false; 2: with true
    std::thread waiter([] {
        while (!starting.load()) std::this_thread::yield();
        waited = wait_for_index() ? 2 : 1;  // the index is started, its thread not yet refused: this waits
    });
    start_index_with("missing-store.pak", [](std::function<void()>) {
        starting = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "no thread");
    });
    for (int i = 0; i < 200 && waited.load() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (waited.load() == 0) {
        expect(false, "a waiter is let go when the index's thread could not be made");
        std::cout << "mods tests FAILED" << '\n';
        std::_Exit(1);  // the waiter is kept for ever: no join
    }
    waiter.join();
    bool ok = expect(waited.load() == 1, "a waiter is let go with false when the index's thread could not be made");
    ok &= expect(!wait_for_index(), "the index is not started: false, at once");
    return ok;
}

// Each kind of game file goes to the category a player would look for it in.
void test_texture_categories() {
    using galaxy::textures::Category;
    using galaxy::textures::category_of_path;
    const auto is = [](std::string_view path, Category category) {
        expect(category_of_path(path) == category, std::string(path).c_str());
    };
    is("ObjectData/Mario/Mario.bdl", Category::MarioLuigi);
    is("ObjectData/BeeMario/BeeMario.bdl", Category::MarioLuigi);
    is("ObjectData/Kuribo/Kuribo.bdl", Category::Enemies);
    is("ObjectData/BasaBasaHang/x.bdl", Category::Enemies);
    is("ObjectData/Rosetta/Rosetta.bdl", Category::Characters);
    is("ObjectData/TicoFat/TicoFat.bdl", Category::Characters);
    is("ObjectData/Dodoryu/Dodoryu.bdl", Category::Bosses);
    is("ObjectData/BossKameck/BossKameck.bdl", Category::Bosses);
    is("ObjectData/KinokoOneUp/x.bdl", Category::Items);
    is("ObjectData/PowerStar/PowerStar.bdl", Category::Items);
    is("ObjectData/Coin/Coin.bdl", Category::Items);
    is("ObjectData/HeavensDoorMiddlePlanet/x.bdl", Category::Planets);
    is("ObjectData/HeavensDoorMiddlePlanetLow/x.bdl", Category::Planets);
    is("ObjectData/GalaxySky/GalaxySky.bdl", Category::Skies);
    is("ObjectData/HomeAir/HomeAir.bdl", Category::Skies);
    is("ObjectData/AstroBaseA/x.bdl", Category::Objects);
    is("ParticleData/Effect/x.jpc", Category::Particles);
    is("LayoutData/Font/x", Category::Fonts);
    is("LayoutData/Icon/x", Category::Icons);
    is("LayoutData/BackButton/x", Category::Icons);
    is("LayoutData/PictureBook/x", Category::Story);
    is("LayoutData/PeachLetter/x", Category::Story);
    is("LayoutData/MapGalaxyBg/x", Category::GalaxyMap);
    is("LayoutData/StarCounter/x", Category::Hud);
    is("LayoutData/TalkBalloonEvent/x", Category::Hud);
    is("LayoutData/PauseMenu/x", Category::Menus);
    is("LayoutData/FileSelect/x", Category::Menus);
    is("UsEnglish/LayoutData/Font/x", Category::Fonts);
    is("StageData/HeavensDoorGalaxy/x", Category::Planets);
    is("opening.bnr", Category::Other);
    using galaxy::textures::category_of_pack_folder;
    expect(category_of_pack_folder("Bighead/Characters/Mario") == Category::MarioLuigi, "a pack's Mario folder");
    expect(category_of_pack_folder("HUD and UI") == Category::Hud, "a pack's HUD folder");
    expect(category_of_pack_folder("Particles Effects") == Category::Particles, "a pack's particles folder");
    expect(!category_of_pack_folder("Bighead/misc").has_value(), "words that say nothing");
    expect(!category_of_pack_folder("Mainstream").has_value(), "no word inside another");
}


// A pack file's name read by the one rule of Nebula and LumaLink: the same list of cases as LumaLink's test.
bool pack_file_names() {
    using namespace galaxy::textures;
    bool ok = true;
    std::ifstream list(fs::path(MODS_FIXTURES_DIR) / "pack-file-names.tsv", std::ios::binary);
    std::string line;
    unsigned cases = 0;
    while (std::getline(list, line)) {
        if (line.empty() || line.front() == '#' || line.starts_with("folder\t")) continue;
        std::vector<std::string> cells(1);
        for (const char c : line) {
            if (c == '\t') cells.emplace_back();
            else cells.back().push_back(c);
        }
        if (!expect(cells.size() == 7u, "seven cells in " + line)) return false;
        std::vector<TextureName> rows;
        for (std::size_t at = 0; cells[2] != "none" && at <= cells[2].size();) {
            const std::size_t end = std::min(cells[2].find('|', at), cells[2].size());
            TextureName row;
            row.name = cells[2].substr(at, end - at);
            row.hash = name_hash(row.name);
            rows.push_back(std::move(row));
            at = end + 1u;
        }
        set_index_for_tests(std::move(rows));
        const auto name = parse_pack_file(cells[0], cells[1]);
        const std::string what = cells[0] + " / " + cells[1] + ": " + cells[6];
        ok &= expect(name && std::to_string(name->level) == cells[4] && std::to_string(int{name->arbitrary}) == cells[5], what + " (endings)");
        if (name) {
            ok &= expect(cells[3] == "-" ? find_name(pack_file_key(*name)) == nullptr : pack_file_key(*name) == name_hash(cells[3]),
                         what + " (the texture it names)");
        }
        ++cases;
    }
    ok &= expect(cases >= 30u, "the list of names is read whole");
    ok &= expect(!parse_pack_file("Kuribo", "_mip2") && !parse_pack_file("Kuribo", "tex1_8x8_0000000000000001_1"), "no name at all");
    set_index_for_tests({});
    return ok;
}

// How players' mods and packs are laid out (pack-layouts.tsv): each, as its archive unpacks, without its own top folder, beside a
// game folder left over, further down and through the import, is what it is at the first start and at the second. A pack's pictures are all
// handed to the renderer, or the player is told why none is: never disc files, never nothing.
bool pack_layouts() {
    using namespace galaxy::tests;
    const std::vector<PackLayout> layouts = read_pack_layouts(fs::path(MODS_FIXTURES_DIR) / "pack-layouts.tsv");
    const auto packs = std::count_if(layouts.begin(), layouts.end(), [](const PackLayout& layout) { return !layout.textures.empty(); });
    bool ok = expect(layouts.size() >= 28u && packs >= 7, "the layouts are read whole");
    const fs::path root = galaxy::test_temp_path("nebula_pack_layouts");
    std::error_code ec;
    fs::remove_all(root, ec);
    enum class How { Whole, Lifted, BesideGameFolder, Below, Imported, OtherGame };
    const auto place = [&root](const PackLayout& layout, How how, const fs::path& mods) {
        const std::string top = layout.top();
        const fs::path to = how == How::Imported ? root / "source" / layout.mod : mods / layout.mod;
        layout.put(how == How::Below ? to / "Load" / "Textures" : to, how == How::Lifted || how == How::BesideGameFolder ? top.size() : 0u);
        if (how == How::BesideGameFolder) write(to / "RMG" / "read me.txt", "notes");
        return how != How::Imported || galaxy::mods::import_mod(to, mods).ok;
    };
    for (const auto& [how, what] : std::initializer_list<std::pair<How, const char*>>{
             {How::Whole, "as its archive has it"}, {How::Lifted, "without its top folder"}, {How::BesideGameFolder, "beside a game folder"},
             {How::Below, "two folders further down"}, {How::Imported, "imported"}, {How::OtherGame, "of another game"}}) {
        std::vector<galaxy::textures::TextureName> game;
        if (how == How::OtherGame) {
            game.emplace_back().name = "Kuribo/KuriboBody";
            game.back().hash = galaxy::textures::name_hash(game.back().name);
        } else {
            game = pack_layout_names(layouts);
        }
        galaxy::textures::set_index_for_tests(std::move(game));
        const fs::path mods = root / what / "mods";
        fs::create_directories(mods);
        galaxy::mods::set_mods_folder(mods, root / what / "mods.ini", "RMGE01");
        for (const PackLayout& layout : layouts) {
            if (layout.textures.empty() && how != How::Whole && how != How::Lifted && how != How::Imported) continue;
            ok &= expect(place(layout, how, mods), layout.mod + " " + what + " is placed");
        }
        for (int start = 1; start <= 2; ++start) {
            const std::vector<galaxy::mods::ModInfo> scan = galaxy::mods::scan_mods();
            const std::vector<fs::path> folders = galaxy::mods::texture_folders(scan);
            for (const PackLayout& layout : layouts) {
                if (layout.textures.empty() && how != How::Whole && how != How::Lifted && how != How::Imported) continue;
                const auto mod = std::find_if(scan.begin(), scan.end(), [&layout](const galaxy::mods::ModInfo& m) { return m.id == layout.mod; });
                const std::string where = layout.mod + ", " + what + ", start " + std::to_string(start) + ": ";
                if (!expect(mod != scan.end(), where + "listed")) {
                    ok = false;
                    continue;
                }
                const bool handed = std::any_of(folders.begin(), folders.end(), [&mod](const fs::path& folder) {
                    return folder == mod->path || folder.lexically_relative(mod->path).generic_string().rfind("..", 0) != 0u;
                });
                bool good = false;
                if (how == How::OtherGame) {
                    good = !mod->files && !mod->loose && mod->changed_files == 0u && mod->problem == "THESE TEXTURES ARE FOR ANOTHER GAME";
                } else if (!layout.textures.empty()) {
                    good = mod->textures && !mod->files && !mod->loose && mod->changed_files == 0u && mod->problem.empty() && handed &&
                           mod->game_textures == layout.textures.size();
                } else {
                    good = !mod->textures && !handed && (mod->changed_files != 0u) == mod->problem.empty();
                }
                ok &= expect(good, where + "textures " + std::to_string(mod->textures) + ", handed over " + std::to_string(handed) + ", the game's " +
                                       std::to_string(mod->game_textures) + " of " + std::to_string(layout.textures.size()) + ", files " +
                                       std::to_string(mod->files) + ", loose " + std::to_string(mod->loose) + ", changed files " +
                                       std::to_string(mod->changed_files) + ", problem '" + mod->problem + "'");
            }
        }
    }
    galaxy::textures::set_index_for_tests({});
    fs::remove_all(root, ec);
    return ok;
}

// The game's texture names (the store's names table), a pack's file names, and Dolphin packs converted to them. Sets the
// names index the rest of the tests see.
bool texture_names() {
    using namespace galaxy::textures;
    bool ok = true;
    // The names table as the importer writes it: a header, then name, image, palette, width, height, format, file.
    const std::vector<TextureName> parsed = parse_names(
        "name\timage\tpalette\twidth\theight\tformat\tfile\r\n"
        "Kuribo/KuriboBody\t1111\t0\t32\t32\t14\tObjectData/Kuribo.arc\n"
        "broken row\t12\n"
        "IconA\t2222\taaaa\t16\t16\t9\tLayoutData/IconA.arc\n");
    ok &= expect(parsed.size() == 2u, "two rows read, the broken one left out");
    ok &= expect(std::is_sorted(parsed.begin(), parsed.end(), [](const TextureName& a, const TextureName& b) { return a.hash < b.hash; }),
                 "rows sorted by name hash");
    for (const TextureName& row : parsed) {
        if (row.name == "Kuribo/KuriboBody") {
            ok &= expect(row.image == 0x1111u && row.width == 32u && row.height == 32u && row.format == 14u &&
                             row.category == category_of_path("ObjectData/Kuribo.arc"),
                         "a row's fields and its file's category");
        }
    }
    ok &= expect(name_hash("Kuribo/KuriboBody") == name_hash("kuribo/kuribobody") && name_hash("a") != name_hash("b"),
                 "names hash without case");

    auto row = [](const char* name, std::uint64_t image, std::uint64_t palette, std::uint32_t size, std::uint8_t format,
                  Category category) {
        TextureName out;
        out.name = name;
        out.hash = name_hash(name);
        out.image = image;
        out.palette = palette;
        out.width = size;
        out.height = size;
        out.format = format;
        out.category = category;
        return out;
    };
    set_index_for_tests({row("Kuribo/KuriboBody", 0x1111u, 0u, 32u, 14u, Category::Enemies),
                         row("KuriboMini/KuriboBody", 0x1111u, 0u, 32u, 14u, Category::Enemies),
                         row("IconA", 0x2222u, 0xAAAAu, 16u, 9u, Category::Icons),
                         row("IconB", 0x2222u, 0xBBBBu, 16u, 9u, Category::Icons),
                         row("Pack/Grass", 0x0123456789abcdefull, 0u, 8u, 1u, Category::Planets)});
    ok &= expect(wait_for_index() && names().size() == 5u && find_name(name_hash("ICONA")) != nullptr &&
                     find_name(name_hash("IconC")) == nullptr,
                 "the index finds names");

    // A pack's file: "<folder>/<texture>" for a model's, "<texture>" for a texture file's, under any folders of its own.
    const auto body = parse_pack_file("Enemies/Kuribo", "KuriboBody");
    ok &= expect(body && body->keys[0] == name_hash("kuribo/kuribobody") && body->level == 0u && !body->arbitrary &&
                     pack_file_key(*body) == name_hash("Kuribo/KuriboBody"),
                 "a model's texture by its folder");
    const auto icon = parse_pack_file("Icons", "IconA_arb_mip2");
    ok &= expect(icon && icon->level == 2u && icon->arbitrary && pack_file_key(*icon) == name_hash("IconA"),
                 "a texture file's, its own folder left out, with its level suffixes");
    const auto loose = parse_pack_file("", "IconB");
    ok &= expect(loose && loose->keys[0] == loose->keys[1] && pack_file_key(*loose) == name_hash("IconB"), "at the pack's root");
    ok &= expect(!parse_pack_file("RMGE01", "tex1_32x32_0000000000001111_14").has_value() &&
                     is_dolphin_pack_name("TEX1_8x8_0000000000000001_1") && !is_dolphin_pack_name("tex1"),
                 "Dolphin names are not pack names");

    // Dolphin names.
    for (const char* stem : {"tex1_256x256_m_123c307fab917b99_1", "tex1_200x40_63f3408997969cd6_9a81ceb434acb873_8",
                             "tex1_48x51_53403146169829a2_$_9", "tex1_36x36_4653193aaa14d048_14_mip2",
                             "tex1_64x64_0123456789abcdef_14_arb", "tex1_128x128_m_02b5073505a48fb4_0_arb_mip1",
                             "tex1_1024x8_ffffffffffffffff_0123456789abcdef_10", "tex1_70000x3_0123456789abcdef_14_mip31"}) {
        const auto name = parse_dolphin_name(stem);
        ok &= expect(name && dolphin_name(*name) == stem, stem);
    }
    const auto slip = parse_dolphin_name("tex1_64x128_d4a37bf6901674f2_14v");
    ok &= expect(slip && slip->format == 14u && dolphin_name(*slip) == "tex1_64x128_d4a37bf6901674f2_14",
                 "a letter after the format number is a slip");
    const auto m = parse_dolphin_name("tex1_256x256_m_123c307fab917b99_1");
    ok &= expect(m && m->width == 256u && m->height == 256u && m->mipmapped && m->format == 1u &&
                     m->hash == 0x123c307fab917b99ull && m->palette == 0u && !m->any_palette,
                 "fields of a mipmapped I8 name");
    const auto c4 = parse_dolphin_name("tex1_200x40_63f3408997969cd6_9a81ceb434acb873_8");
    ok &= expect(c4 && c4->format == 8u && c4->palette == 0x9a81ceb434acb873ull, "palette hash of a C4 name");
    const auto arb = parse_dolphin_name("tex1_128x128_m_02b5073505a48fb4_0_arb_mip7");
    ok &= expect(arb && arb->arbitrary && arb->level == 7u && arb->mipmapped, "arbitrary level suffix");
    for (const char* stem : {"tex1_64x64_0123456789abcde_14", "tex1_64x64_0123456789abcdef_7",
                             "tex1_64x64_0123456789abcdef_1234567890abcdef_14", "target1_n000007_160x120_6",
                             "tex1_0x64_0123456789abcdef_14", "tex1_64x64_0123456789abcdef_14_mip0",
                             "tex1_64x64_0123456789abcdef_14_mip2_arb", "tex1_64x64_0123456789abcdef_14_extra",
                             "tex1_4294967296x1_0123456789abcdef_14", "tex1_64x64_m", "tex1_128x128_cf175626cca47369_142"}) {
        ok &= expect(!parse_dolphin_name(stem).has_value(), stem);
    }
    const auto any_icon = parse_dolphin_name("tex1_16x16_0000000000002222_$_9");
    const auto own_icon = parse_dolphin_name("tex1_16x16_0000000000002222_000000000000aaaa_9");
    const TextureName& icon_b = *find_name(name_hash("IconB"));
    ok &= expect(any_icon && own_icon && dolphin_matches(*any_icon, icon_b) && !dolphin_matches(*own_icon, icon_b),
                 "a palette name matches its palette, $ any");

    // A Dolphin pack converted: each file moves to .dolphin/, linked under every game texture it stands for.
    const fs::path pack = galaxy::test_temp_path("nebula_tex1_pack");
    std::error_code ec;
    fs::remove_all(pack, ec);
    write(pack / "RMGE01" / "a" / "tex1_32x32_m_0000000000001111_14.png", "body");
    write(pack / "RMGE01" / "a" / "tex1_32x32_m_0000000000001111_14_mip1.png", "body1");
    write(pack / "RMGE01" / "tex1_16x16_0000000000002222_000000000000aaaa_9.png", "icon a");
    write(pack / "RMGE01" / "tex1_16x16_0000000000002222_$_9.png", "icon any");
    write(pack / "RMGE01" / "tex1_64x64_0000000000009999_6.png", "other game");
    write(pack / "RMGE01" / "notes.txt", "notes");
    ok &= expect(has_dolphin_files(pack), "a Dolphin pack found");
    const DolphinConversion done = convert_dolphin_pack(pack, names());
    ok &= expect(done.files == 5u && done.textures == 6u && done.taken == 1u && done.failed.empty() &&
                     done.unmatched == std::vector<std::string>{"RMGE01/tex1_64x64_0000000000009999_6.png"},
                 "five files: six names, one taken, one for another game");
    const fs::path game = pack / "RMGE01";
    ok &= expect(read_all(game / "Kuribo" / "KuriboBody.png") == "body" &&
                     read_all(game / "KuriboMini" / "KuriboBody.png") == "body" &&
                     read_all(game / "Kuribo" / "KuriboBody_mip1.png") == "body1" &&
                     read_all(game / "IconA.png") == "icon a" && read_all(game / "IconB.png") == "icon any",
                 "linked under the game's names, in the game folder, a named palette before $");
    ok &= expect(fs::exists(pack / ".dolphin" / "RMGE01" / "a" / "tex1_32x32_m_0000000000001111_14.png") &&
                     !fs::exists(game / "a") && fs::exists(game / "notes.txt") &&
                     read_all(pack / ".dolphin" / "unmatched.txt").find("tex1_64x64_0000000000009999_6.png") != std::string::npos,
                 "originals kept in .dolphin/, emptied folders gone, the unmatched listed");
    ok &= expect(!has_dolphin_files(pack) && convert_dolphin_pack(pack, names()).files == 0u, "converted once");
#if defined(_WIN32)
    // A pack just unpacked: a virus scanner holds one of its files for a moment, and the pack is whole all the same.
    {
        const fs::path fresh = galaxy::test_temp_path("nebula_tex1_scanned");
        fs::remove_all(fresh, ec);
        write(fresh / "RMGE01" / "tex1_16x16_0000000000002222_000000000000aaaa_9.png", "icon a");
        std::optional<galaxy::test::Held> held(std::in_place, fresh / "RMGE01" / "tex1_16x16_0000000000002222_000000000000aaaa_9.png");
        ok &= expect(held->ok(), "a file of the new pack is held");
        std::thread scanner([&held] {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            held.reset();
        });
        const DolphinConversion scanned = convert_dolphin_pack(fresh, names());
        scanner.join();
        ok &= expect(scanned.files == 1u && scanned.textures == 1u && scanned.failed.empty() && !dolphin_pack_waits(fresh, names()) &&
                         read_all(fresh / "RMGE01" / "IconA.png") == "icon a",
                     "a file held for a moment is converted with the rest");
        fs::remove_all(fresh, ec);
    }
#endif

    // C-10: whatever stops a conversion, the next start ends with every picture usable.
    {
        const std::vector<std::pair<std::string, std::string>> files = {
            {"RMGE01/a/tex1_32x32_m_0000000000001111_14.png", "body"}, {"RMGE01/a/tex1_32x32_m_0000000000001111_14_mip1.png", "body1"},
            {"RMGE01/tex1_16x16_0000000000002222_000000000000aaaa_9.png", "icon a"}, {"RMGE01/tex1_16x16_0000000000002222_$_9.png", "icon any"},
            {"RMGE01/tex1_64x64_0000000000009999_6.png", "other game"}};
        const auto usable = [&ec](const fs::path& at, const char* when) {
            const fs::path to = at / "RMGE01";
            const bool good = !has_dolphin_files(at) && !dolphin_pack_waits(at, names()) && read_all(to / "Kuribo" / "KuriboBody.png") == "body" &&
                              read_all(to / "KuriboMini" / "KuriboBody.png") == "body" && read_all(to / "Kuribo" / "KuriboBody_mip1.png") == "body1" &&
                              read_all(to / "IconA.png") == "icon a" && read_all(to / "IconB.png") == "icon any" &&
                              read_all(at / ".dolphin" / "unmatched.txt").find("tex1_64x64_0000000000009999_6.png") != std::string::npos;
            ec.clear();
            return expect(good, when);
        };
        const fs::path again = galaxy::test_temp_path("nebula_tex1_again");
        // As an earlier version, which moved each file first, left it when it was stopped after any of them: moved, not linked, nothing said.
        for (std::size_t stop = 0; stop <= files.size(); ++stop) {
            fs::remove_all(again, ec);
            for (std::size_t i = 0; i < files.size(); ++i) write(i < stop ? again / ".dolphin" / files[i].first : again / files[i].first, files[i].second);
            ok &= expect(dolphin_pack_waits(again, names()), "a conversion cut off waits");
            convert_dolphin_pack(again, names());
            ok &= usable(again, "stopped after a move: every picture is usable at the next start");
        }
        // Stopped after a link of this version: the link is there, the file not moved.
        fs::remove_all(again, ec);
        for (const auto& [file, words] : files) write(again / file, words);
        fs::create_directories(again / "RMGE01" / "Kuribo", ec);
        fs::create_hard_link(again / files[0].first, again / "RMGE01" / "Kuribo" / "KuriboBody.png", ec);
        ok &= expect(convert_dolphin_pack(again, names()).textures == 6u, "a link made before the stop counts as made");
        ok &= usable(again, "stopped after a link");
        // A name that cannot be made (a file where its folder goes): the source stays outside, and the next start makes it.
        fs::remove_all(again, ec);
        for (const auto& [file, words] : files) write(again / file, words);
        write(again / "RMGE01" / "KuriboMini", "in the way");
        ok &= expect(convert_dolphin_pack(again, names()).failed.size() == 2u && fs::exists(again / files[0].first), "what could not be linked stays");
        fs::remove(again / "RMGE01" / "KuriboMini", ec);
        convert_dolphin_pack(again, names());
        ok &= usable(again, "the cause gone, the next start makes it");
        // Another release's names first.
        fs::remove_all(again, ec);
        for (const auto& [file, words] : files) write(again / file, words);
        ok &= expect(convert_dolphin_pack(again, {}).unmatched.size() == 5u && !dolphin_pack_waits(again, {}), "names that hold none of them");
        ok &= expect(dolphin_pack_waits(again, names()), "other names: the pack waits");
        convert_dolphin_pack(again, names());
        ok &= usable(again, "the right names later");
        // A newer pack put over it: its pictures take the old ones' place.
        write(again / files[0].first, "new body");
        convert_dolphin_pack(again, names());
        ok &= expect(read_all(again / "RMGE01" / "Kuribo" / "KuriboBody.png") == "new body" && !dolphin_pack_waits(again, names()),
                     "a file given again replaces the one before");
        fs::remove_all(again, ec);
    }

    // An installed mod's Dolphin pack is converted when the mods are first read.
    const fs::path mods = galaxy::test_temp_path("nebula_tex1_mods");
    fs::remove_all(mods, ec);
    write(mods / "mods" / "Old Pack" / "textures" / "tex1_32x32_0000000000001111_14.png", "old");
    galaxy::mods::set_mods_folder(mods / "mods", mods / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> found = galaxy::mods::scan_mods();
    const auto old = std::find_if(found.begin(), found.end(), [](const galaxy::mods::ModInfo& m) { return m.id == "Old Pack"; });
    ok &= expect(old != found.end() && old->textures && old->game_textures == 2u && old->changed_textures == 2u &&
                     old->category_textures[static_cast<std::size_t>(Category::Enemies)] == 2u &&
                     read_all(mods / "mods" / "Old Pack" / "textures" / "Kuribo" / "KuriboBody.png") == "old",
                 "an installed Dolphin pack converted and sorted");

    // A pack of .dds files as its import leaves it (no textures/ folder, its game folder lifted away): converted at the first
    // start, its files stand at the mod's top. They are the pack's at every start, never loose disc files.
    {
        const fs::path dds = mods / "mods" / "Full DDS";
        write(dds / "info.txt", "notes");
        write(dds / "manifest.json", R"({"name": "Full"})");
        write(dds / "HUD" / "tex1_16x16_0000000000002222_000000000000aaaa_9.dds", "icon a");
        write(dds / "HUD" / "tex1_16x16_0000000000002222_000000000000bbbb_9.dds", "icon b");
        write(dds / "Enemies" / "tex1_32x32_m_0000000000001111_14.dds", "body");
        // The game's own names, no .dolphin/ beside them; and a picture beside a loose file that names nothing of the game.
        write(mods / "mods" / "Named DDS" / "IconA.dds", "icon a");
        write(mods / "mods" / "Loose" / "Kuribo.arc", "x");
        write(mods / "mods" / "Loose" / "screenshot.png", "shot");
        write(mods / "mods" / "Loose Preview" / "Kuribo.arc", "x");
        write(mods / "mods" / "Loose Preview" / "preview.dds", "shot");
        const auto find = [](const std::vector<galaxy::mods::ModInfo>& in, const char* id) {
            const auto it = std::find_if(in.begin(), in.end(), [&id](const galaxy::mods::ModInfo& m) { return m.id == id; });
            return it != in.end() ? *it : galaxy::mods::ModInfo{};
        };
        const auto used = [](const std::vector<galaxy::mods::ModInfo>& in, const fs::path& folder) {
            const std::vector<fs::path> folders = galaxy::mods::texture_folders(in);
            return std::count(folders.begin(), folders.end(), folder) == 1 &&
                   folders.size() == galaxy::mods::texture_folder_categories_off(in).size();
        };
        for (int start = 1; start <= 3; ++start) {
            if (start == 3) write(dds / "Mario.arc", "x");
            const std::vector<galaxy::mods::ModInfo> scan = galaxy::mods::scan_mods();
            const galaxy::mods::ModInfo pack_mod = find(scan, "Full DDS");
            const std::string when = " (start " + std::to_string(start) + ")";
            ok &= expect(fs::exists(dds / "IconA.dds") && fs::exists(dds / "IconB.dds") && fs::exists(dds / "Kuribo" / "KuriboBody.dds"),
                         "the .dds pack's files at the mod's top" + when);
            ok &= expect(pack_mod.textures && !pack_mod.files && pack_mod.loose == (start == 3) && pack_mod.problem.empty() &&
                             pack_mod.game_textures == 4u && pack_mod.changed_files == (start == 3 ? 1u : 0u),
                         start == 3 ? "a loose disc file beside them is placed, and they stay the pack's"
                                    : "a .dds pack is textures, no files" + when);
            ok &= expect(used(scan, dds), "the renderer gets the .dds pack's folder" + when);
            const galaxy::mods::ModInfo named = find(scan, "Named DDS");
            ok &= expect(named.textures && !named.loose && named.game_textures == 1u && used(scan, mods / "mods" / "Named DDS"),
                         "a .dds of the game's own name is a pack" + when);
            const galaxy::mods::ModInfo arc = find(scan, "Loose");
            const galaxy::mods::ModInfo preview = find(scan, "Loose Preview");
            ok &= expect(arc.loose && !arc.textures && arc.problem.empty() && arc.changed_files == 1u,
                         "a picture beside a loose file is no pack" + when);
            ok &= expect(preview.loose && preview.problem.empty() && preview.changed_files == 1u,
                         "a .dds that names nothing never keeps the loose file beside it out" + when);
        }
        for (const char* id : {"Full DDS", "Named DDS", "Loose", "Loose Preview"}) fs::remove_all(mods / "mods" / id, ec);

        // A pack sorted into folders of the disc's names, at its top or one folder down, is a pack at every start; the same
        // folders with a file for the disc in them are disc files.
        write(mods / "mods" / "Sorted" / "LayoutData" / "Icons" / "tex1_16x16_0000000000002222_$_9.png", "icon");
        write(mods / "mods" / "Sorted" / "ObjectData" / "tex1_64x64_0000000000009999_6.png", "other game");
        write(mods / "mods" / "Sorted" / "ObjectData" / "read me.txt", "notes");
        write(mods / "mods" / "Sorted Below" / "Neo" / "LayoutData" / "tex1_16x16_0000000000002222_$_9.png", "icon");
        write(mods / "mods" / "Disc" / "ObjectData" / "Kuribo.arc", "x");
        write(mods / "mods" / "Disc" / "ObjectData" / "preview.png", "shot");
        write(mods / "mods" / "Disc Below" / "Top" / "ObjectData" / "Kuribo.arc", "x");
        for (int start = 1; start <= 2; ++start) {
            const std::vector<galaxy::mods::ModInfo> scan = galaxy::mods::scan_mods();
            const std::string when = " (start " + std::to_string(start) + ")";
            for (const char* id : {"Sorted", "Sorted Below"}) {
                const galaxy::mods::ModInfo sorted = find(scan, id);
                ok &= expect(sorted.textures && !sorted.files && !sorted.loose && sorted.changed_files == 0u && sorted.game_textures == 2u &&
                                 sorted.problem.empty() && used(scan, mods / "mods" / id),
                             std::string(id) + ": a pack in folders of the disc's names is textures" + when);
            }
            for (const char* id : {"Disc", "Disc Below"}) {
                const galaxy::mods::ModInfo disc = find(scan, id);
                ok &= expect(disc.files && !disc.textures && disc.changed_files >= 1u, std::string(id) + ": disc files stay disc files" + when);
            }
        }
        for (const char* id : {"Sorted", "Sorted Below", "Disc", "Disc Below"}) fs::remove_all(mods / "mods" / id, ec);
    }

    // A .luma whose picture names no texture of the game (MODQA-036): that picture is said once in the log, naming the
    // file, and the mod keeps no problem, so its other changes are used. A texture pack of none of the game's textures
    // is still for another game.
    write(mods / "mods" / "tex.mod" / "luma.json",
          R"({"format":"1.0","id":"tex.mod","name":"T","version":"1.0.0","summary":"S","authors":["A"],"game":{"id":"RMG"},)"
          R"("layers":[{"name":"base"}]})");
    write(mods / "mods" / "tex.mod" / "layers" / "base" / "textures" / "Coin" / "CoinBody.png", "coin");
    write(mods / "mods" / "Other Game" / "textures" / "Coin" / "CoinBody.png", "coin");
    write(mods / "mods.ini", "[tex.mod]\nenabled=1\norder=1\n[Other Game]\nenabled=1\norder=2\n");
    static std::vector<std::pair<std::string, std::string>> said;
    said.clear();
    galaxy::mods::set_unknown_texture_said([](const std::string& mod_id, const std::string& file) { said.emplace_back(mod_id, file); });
    for (int round = 0; round < 2; ++round) {
        const std::vector<galaxy::mods::ModInfo> again = galaxy::mods::scan_mods();
        const auto luma = std::find_if(again.begin(), again.end(), [](const galaxy::mods::ModInfo& m) { return m.id == "tex.mod"; });
        const auto other = std::find_if(again.begin(), again.end(), [](const galaxy::mods::ModInfo& m) { return m.id == "Other Game"; });
        ok &= expect(luma != again.end() && luma->enabled && luma->problem.empty() && luma->own_problem.empty() &&
                         luma->game_textures == 0u,
                     "a .luma with a picture the game has no texture for keeps no problem");
        ok &= expect(other != again.end() && other->problem == "THESE TEXTURES ARE FOR ANOTHER GAME",
                     "a texture pack of none of the game's textures is for another game");
    }
    ok &= expect(said.size() == 1u && said[0].first == "tex.mod" && said[0].second == "layers/base/textures/Coin/CoinBody.png",
                 "the picture is said once, by the mod and its file");
    // A new scan with the lists open (MODQA-031): new mods on go above the drafted ones in the scan's order, not
    // turned round; the draft keeps its own order and on/off; new mods off go last.
    {
        const auto made = [](const char* id, bool on) {
            galaxy::mods::ModInfo m;
            m.id = id;
            m.enabled = on;
            return m;
        };
        const std::vector<galaxy::mods::ModInfo> drafted = {made("old.b", true), made("old.a", true), made("gone", true), made("old.c", false)};
        const std::vector<galaxy::mods::ModInfo> fresh = {made("p+coins", true), made("p+text", true), made("p+hud", true),
                                                          made("old.a", true), made("old.b", false), made("old.c", true),
                                                          made("p+size", false)};
        const std::vector<galaxy::mods::ModInfo> merged = galaxy::mods::merge_rescan(drafted, fresh);
        std::string ids;
        for (const galaxy::mods::ModInfo& one : merged) ids += one.id + (one.enabled ? "+" : "-") + std::to_string(one.order) + " ";
        ok &= expect(ids == "p+coins+1 p+text+2 p+hud+3 old.b+4 old.a+5 old.c-6 p+size-7 ",
                     "new mods on above the draft in the scan's order");
        if (ids != "p+coins+1 p+text+2 p+hud+3 old.b+4 old.a+5 old.c-6 p+size-7 ") std::fprintf(stderr, "  merged: %s\n", ids.c_str());
        // A mod page's drafted texture categories and MAY ASK TO INSTALL MODS wait for Apply: a scan keeps them.
        std::vector<galaxy::mods::ModInfo> chose = drafted;
        chose[1].categories_off = 5u;
        chose[1].install_ask_never = true;
        const std::vector<galaxy::mods::ModInfo> kept = galaxy::mods::merge_rescan(chose, fresh);
        const auto old_a = std::find_if(kept.begin(), kept.end(), [](const galaxy::mods::ModInfo& m) { return m.id == "old.a"; });
        ok &= expect(old_a != kept.end() && old_a->categories_off == 5u && old_a->install_ask_never,
                     "a scan keeps the draft's texture categories and its install question's answer");
    }
    // The validator's Notes on which of two mods' changes is used are dropped for a mod that is off (MODQA-033).
    static_assert(galaxy::mods::overlap_note(305u) && galaxy::mods::overlap_note(404u));
    static_assert(!galaxy::mods::overlap_note(801u) && !galaxy::mods::overlap_note(805u) && !galaxy::mods::overlap_note(403u));
    // What it changes, named by kind (MODQA-033): a messages merge is its text, a table merge or patch its tables.
    write(mods / "mods" / "tex.mod" / "layers" / "base" / "merge" / "MessageData" / "messages.json",
          R"({"lines": {"GalaxyName_EggStarGalaxy": "Good Egg"}})");
    write(mods / "mods" / "tex.mod" / "layers" / "base" / "patches" / "StageData" / "x.json", "{}");
    {
        const std::vector<galaxy::mods::ModInfo> kinds = galaxy::mods::scan_mods();
        const auto luma = std::find_if(kinds.begin(), kinds.end(), [](const galaxy::mods::ModInfo& m) { return m.id == "tex.mod"; });
        ok &= expect(luma != kinds.end() && galaxy::mods::change_kinds(*luma) == "TEXT, TABLES, TEXTURES",
                     "a messages merge is text, a patch tables");
        if (luma != kinds.end() && galaxy::mods::change_kinds(*luma) != "TEXT, TABLES, TEXTURES") {
            std::fprintf(stderr, "  kinds: %s\n", galaxy::mods::change_kinds(*luma).c_str());
        }
    }
    galaxy::mods::set_unknown_texture_said(nullptr);
    fs::remove_all(pack, ec);
    fs::remove_all(mods, ec);
    return ok;
}

namespace {

// The crash record (mod_crash.h): its text both ways, every other text refused, write() as a fault handler uses it,
// mc::take() and the next start's reading of it (mods.h take_safe_start, crashed_mod, note_start_done).
std::string read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool crash_record_text() {
    namespace mc = galaxy::mod_crash;
    using mc::kModMax;
    using mc::Phase;
    using mc::Record;
    bool ok = true;
    for (const Phase phase : {Phase::kStart, Phase::kPlay}) {
        for (const bool code : {false, true}) {
            for (const char* mod : {"", "a", "some.mod-id_2", "0123456789012345678901234567890123456789012345678901234567890123",
                                    "some-pack+the.mod-id"}) {
                const Record record{phase, code, mod};
                const std::optional<Record> back = mc::parse(mc::format(record));
                ok &= expect(back && back->phase == phase && back->code_on == code && back->mod == mod, "a record's text reads back");
            }
        }
    }
    ok &= expect(mc::format(Record{Phase::kStart, true, "m.one"}) == "nebula crash 1\nphase start\ncode 1\nmod m.one\n",
                 "the record's text as mod_crash.h gives it");
    const std::string too_long = "nebula crash 1\nphase start\ncode 0\nmod " + std::string(kModMax + 1u, 'q') + "\n";
    static const char kNul[] = "nebula crash 1\nphase start\ncode 0\nmod a\0b\n";  // a NUL in the id
    for (const std::string_view bad : {
             std::string_view(""), std::string_view("\n"), std::string_view("nebula crash 1\n"),
             std::string_view("nebula crash 1\nphase start\n"),
             std::string_view("nebula crash 1\nphase start\ncode 0"),            // the last line not ended
             std::string_view("nebula crash 2\nphase start\ncode 0\n"),          // another form
             std::string_view("nebula crash 1\r\nphase start\r\ncode 0\r\n"),    // other line ends
             std::string_view("nebula crash 1\nphase stop\ncode 0\n"),
             std::string_view("nebula crash 1\nphase start\ncode 2\n"),
             std::string_view("nebula crash 1\ncode 0\nphase start\n"),           // out of order
             std::string_view("nebula crash 1\nphase start\ncode 0\nmod \n"),     // no id
             std::string_view("nebula crash 1\nphase start\ncode 0\nmod Big\n"),  // a character an id cannot hold
             std::string_view("nebula crash 1\nphase start\ncode 0\nmod a b\n"),
             std::string_view("nebula crash 1\nphase start\ncode 0\nmod ../x\n"),
             std::string_view("nebula crash 1\nphase start\ncode 0\nmode x\n"),
             std::string_view("nebula crash 1\nphase start\ncode 0\nmod x\nmod y\n"),
             std::string_view("nebula crash 1\nphase start\ncode 0\nmod x\n\n"),
             std::string_view(" nebula crash 1\nphase start\ncode 0\n"),
             std::string_view(too_long),
             std::string_view(kNul, sizeof(kNul) - 1u)}) {
        ok &= expect(!mc::parse(bad), "a text that is not a record is refused");
    }
    // Fuzz: changed, cut and lengthened records never fault, and what is taken as a record is exactly its own text.
    std::uint32_t seed = 0x6d6f6463u;
    const auto next = [&seed] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    const std::string seeds[] = {mc::format(Record{Phase::kStart, false, ""}), mc::format(Record{Phase::kPlay, true, "m.one"}),
                                 mc::format(Record{Phase::kStart, true, std::string(kModMax, 'z')})};
    const char alphabet[] = "\n\r\0 abcz019.-_/mod phase start play code nebula crash";
    bool canonical = true;
    for (int round = 0; round < 200000; ++round) {
        std::string text = seeds[next() % 3u];
        const int edits = 1 + static_cast<int>(next() % 4u);
        for (int e = 0; e < edits; ++e) {
            const std::size_t at = text.empty() ? 0u : next() % (text.size() + 1u);
            const char c = alphabet[next() % (sizeof(alphabet) - 1u)];
            switch (next() % 4u) {
            case 0: if (at < text.size()) text[at] = c; break;
            case 1: text.insert(at, 1u, c); break;
            case 2: if (at < text.size()) text.erase(at, 1u); break;
            default: text.resize(at); break;
            }
        }
        if (const std::optional<Record> got = mc::parse(text)) canonical = canonical && mc::format(*got) == text;
    }
    ok &= expect(canonical, "fuzz: a text taken as a record is its record's own text");
    return ok;
}

bool crash_record_files() {
    namespace mc = galaxy::mod_crash;
    using mc::kModMax;
    using mc::Phase;
    using mc::Record;
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_crash");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "mods");
    const fs::path file = root / "mods" / ".crash";

    // Not armed: nothing written.
    mc::disarm();
    mc::write("m.one");
    ok &= expect(!fs::exists(file), "a crash before the record is armed writes nothing");

    // Armed: the crash with no mod, then named by the guard; a later write without a mod (the platform's handler after
    // the guard's) keeps the name.
    mc::arm(file, false);
    ok &= expect(mc::armed() && mc::phase() == Phase::kStart, "armed, at the start");
    mc::write(nullptr);
    ok &= expect(read_text(file) == "nebula crash 1\nphase start\ncode 0\n", "a crash naming no mod");
    mc::set_code_on(true);
    mc::write("m.one");
    ok &= expect(read_text(file) == "nebula crash 1\nphase start\ncode 1\nmod m.one\n", "a crash naming its mod");
    mc::set_phase(Phase::kPlay);
    mc::write(nullptr);
    mc::write("");
    mc::write("Big");
    ok &= expect(read_text(file) == "nebula crash 1\nphase start\ncode 1\nmod m.one\n", "a named record stays as written");

    // A modpack's member is named whole: the next start finds it in the mods list by that id.
    mc::arm(file, true);
    mc::write("some-pack+m.one");
    ok &= expect(read_text(file) == "nebula crash 1\nphase start\ncode 1\nmod some-pack+m.one\n", "a modpack's member by its whole id");

    // Armed again: a new record. Characters an id cannot hold end it; an id longer than any is cut to the longest.
    mc::arm(file, false);
    mc::write("m.two\nmod evil");
    ok &= expect(read_text(file) == "nebula crash 1\nphase start\ncode 0\nmod m.two\n", "a name ends at a character an id cannot hold");
    mc::arm(file, false);
    mc::set_phase(Phase::kPlay);
    const std::string long_id(kModMax + 40u, 'q');
    mc::write(long_id.c_str());
    const std::optional<Record> cut = mc::parse(read_text(file));
    ok &= expect(cut && cut->phase == Phase::kPlay && cut->mod == std::string(kModMax, 'q'), "a long name is cut to the longest id");

    // take: read and removed; a file that is no record is removed too; none is none.
    const std::optional<Record> taken = mc::take(file);
    ok &= expect(taken && taken->mod == std::string(kModMax, 'q') && !fs::exists(file), "take reads the record and removes it");
    ok &= expect(!mc::take(file), "no record: none");
    write(root / "mods" / ".crash", std::string(300, 'x'));
    ok &= expect(!mc::take(file) && !fs::exists(file), "a file too long for a record is removed, not read");
    write(root / "mods" / ".crash", "nebula crash 1\nphase start\ncode 0\nmod BAD\n");
    ok &= expect(!mc::take(file) && !fs::exists(file), "a changed record is removed, not used");
    mc::disarm();
    mc::arm(root / std::string(2000, 'p'), false);
    ok &= expect(!mc::armed(), "a path too long for the handler's copy arms nothing");

    // The next start: a crash at a mod's start, which crashed at its last start too, leaves it off until turned on;
    // the mods it named before stay listed until a start of theirs is done.
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    write(root / "mods" / ".crash", "nebula crash 1\nphase start\ncode 1\nmod m.one\n");
    write(root / "mods" / ".crashed_at_start", "m.one\nm.two\npack+m.three\nNot An Id\n");
    const galaxy::mods::SafeStart safe = galaxy::mods::take_safe_start(false);
    const galaxy::mods::CrashedMod crashed = galaxy::mods::crashed_mod();
    ok &= expect(safe == galaxy::mods::SafeStart::kNo && !galaxy::mods::code_off_after_crash(),
                 "a crash that named its mod leaves the rest on");
    ok &= expect(crashed.id == "m.one" && crashed.twice, "the mod, at two of its starts running");
    ok &= expect(!fs::exists(file) && read_text(root / "mods" / ".crashed_at_start") == "m.two\npack+m.three\n",
                 "the record taken; the mod counted once");
    const std::string started[] = {"m.two", "pack+m.three"};
    galaxy::mods::note_start_done(started);
    ok &= expect(!fs::exists(root / "mods" / ".crashed_at_start"), "a start done clears its mods");
    ok &= expect(galaxy::mods::take_safe_start(true) == galaxy::mods::SafeStart::kNo, "taken once a process");

    // A file another program holds for a moment is waited for, not read as empty. The thread that lets it go can come later than
    // the reader's whole patience on a busy machine: such a try says nothing, and the next one is made.
    const auto waited_for = [](const fs::path& file, const std::string& words, const auto& read) {
        return galaxy::test_wait([&] {
            write(file, words);
            std::optional<galaxy::test::Held> held(std::in_place, file);
            if (!held->ok()) return false;
            std::thread release([&held] {
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
                held.reset();
            });
            const bool whole = read();
            release.join();
            return whole;
        });
    };
    const fs::path listed = root / "mods" / ".crashed_at_start";
    ok &= expect(waited_for(listed, "m.two\n",
                            [&listed] {
                                const std::string done[] = {"m.two"};
                                galaxy::mods::note_start_done(done);
                                std::error_code error;
                                return !fs::exists(listed, error) && !error;
                            }),
                 "a held list of crashed mods is waited for");
    ok &= expect(waited_for(root / "mods" / ".crash", "nebula crash 1\nphase start\ncode 0\nmod m.one\n",
                            [&root] {
                                const std::optional<Record> late = mc::take(root / "mods" / ".crash");
                                return late && late->mod == "m.one";
                            }),
                 "a held crash record is waited for");
    // Still held: what could not be read is not written over.
    const fs::path layers = root / "mods" / ".cooked" / "code-layers";
    write(layers, "m.one\that\n");
    galaxy::mods::CodeLayers next;
    {
        galaxy::test::Held held(layers);
        ok &= expect(held.ok(), "the record of code layers is held");
        next = galaxy::mods::code_layers_record();
    }
    next["m.two"] = {"shoes"};
    ok &= expect(!galaxy::mods::write_code_layers_record(next) && galaxy::mods::code_layers_record().count("m.one") == 1u,
                 "a record of code layers not read is not written over");
    ok &= expect(galaxy::mods::write_code_layers_record(next), "once read, it is written again");

    mc::disarm();
    fs::remove_all(root, ec);
    return ok;
}

// A text option's value as mods.ini keeps it (services/mods.md 8.4): UTF-8, no control character, at most max_length
// code points.
bool text_options() {
    using galaxy::mods::text_option_fits;
    bool ok = true;
    ok &= expect(text_option_fits("", 1u), "empty text fits");
    ok &= expect(text_option_fits("Mario 64", 8u), "8 ASCII characters fit 8");
    ok &= expect(!text_option_fits("Mario 64!", 8u), "9 characters do not fit 8");
    ok &= expect(text_option_fits("\xE3\x83\x9E\xE3\x83\xAA\xE3\x82\xAA", 3u), "3 Japanese characters fit 3");
    ok &= expect(text_option_fits("\xF0\x9F\x8D\x84", 1u), "one 4-byte character fits 1");
    ok &= expect(!text_option_fits("a\nb", 8u), "a newline is refused");
    ok &= expect(!text_option_fits("a\x7F", 8u), "DEL is refused");
    ok &= expect(!text_option_fits("\xC2\x85", 8u), "a C1 control is refused");
    ok &= expect(!text_option_fits("\xE3\x83", 8u), "a character cut short is refused");
    ok &= expect(!text_option_fits("\xC0\xAF", 8u), "an overlong form is refused");
    ok &= expect(!text_option_fits("\xED\xA0\x80", 8u), "a surrogate is refused");
    ok &= expect(!text_option_fits("\x80", 8u), "a lone continuation byte is refused");
    return ok;
}

}  // namespace

// The game module the start loads (game_module.h): the rows module only when a mod's code needs it, and never in a build with
// no mod support, with or without the plain module's file and whatever the mods folder holds.
bool module_choice() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_module_choice");
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path rows = root / "bin" / "smg_game.bin";
    const fs::path plain = galaxy::game_module::plain_beside(rows);
    ok &= expect(plain.filename() == "smg_game_plain.bin" && plain.parent_path() == rows.parent_path(), "the plain module is beside the rows one");
    // A mod that is on, with code for this system.
    std::string platforms;
    for (const char* platform : {"windows-x64", "windows-arm64", "linux-x64", "linux-arm64", "macos-arm64", "macos-x64", "android-arm64", "android-x64"}) {
        platforms += std::string(platforms.empty() ? "" : ",") + '"' + platform + '"';
        write(root / "mods" / "code-mod" / "code" / platform / "mod.dll", platform);
        write(root / "mods" / "code-mod" / "code" / platform / "mod.so", platform);
        write(root / "mods" / "code-mod" / "code" / platform / "mod.dylib", platform);
    }
    write(root / "mods" / "code-mod" / "luma.json",
          R"({"format":"1.0","id":"code-mod","name":"n","version":"1.0.0","game":{"id":"RMG"},"code":{"platforms":[)" + platforms +
              R"(]},"layers":[{"name":"base"}]})");
    write(root / "mods.ini", "[code-mod]\nenabled=1\norder=1\n");
    galaxy::mods::set_dev_mods({"code-mod"});  // a dev mod's code needs no answer of the player's
    const auto choose = [&](bool support, bool with_mods) {
        std::string why;
        const fs::path chosen = galaxy::game_module::choose_with(support, rows, with_mods ? root / "mods" : fs::path{}, root / "mods.ini",
                                                                 "RMGE01", false, false, "", &why);
        return std::pair<fs::path, std::string>{chosen, why};
    };
    write(plain, "plain");
    ok &= expect(choose(true, true).first == rows, "a mod with code on: the rows module");
    ok &= expect(choose(true, false).first == plain, "no mods folder: the plain module");
    {
        const auto [chosen, why] = choose(false, true);
        ok &= expect(chosen == plain && why.find("no mod support") != std::string::npos,
                     "no mod support, a mod with code on: the plain module, and the log line says why");
    }
    fs::remove(plain, ec);
    ok &= expect(choose(true, false).first == rows, "mod support, no plain file: the rows module (a development build)");
    ok &= expect(choose(false, true).first == plain && choose(false, false).first == plain,
                 "no mod support, no plain file: still never the rows module");
    galaxy::mods::set_dev_mods({});
    fs::remove_all(root, ec);
    return ok;
}

// Where a Mac app's host looks for its game module, and what it says when the module does not load (game_module.h): the
// beta's app (no mod support) holds libsmg_game_plain.dylib alone in Contents/Frameworks, and its start looked for the plain
// module in Contents/MacOS instead (beta fault: NEB-S03 on a Mac).
bool module_names() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_module_names");
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path frameworks = root / "Nebula.app" / "Contents" / "Frameworks";
    const fs::path program = root / "Nebula.app" / "Contents" / "MacOS";
    fs::create_directories(frameworks, ec);
    fs::create_directories(program, ec);
    // An app with no mod support: the plain module only. Its rows module's name is in Frameworks, and the plain module is beside it.
    write(frameworks / "libsmg_game_plain.dylib", "plain");
    {
        const fs::path named = galaxy::game_module::module_in_app(frameworks, program);
        ok &= expect(named.parent_path() == frameworks, "no mod support: the module is named in Frameworks, not in the program's folder");
        ok &= expect(galaxy::game_module::plain_beside(named) == frameworks / "libsmg_game_plain.dylib" && fs::exists(galaxy::game_module::plain_beside(named), ec),
                     "no mod support: the plain module beside the name is the file in Frameworks");
        ok &= expect(galaxy::game_module::choose_with(false, named, {}, {}, "", false, false, "", nullptr) == frameworks / "libsmg_game_plain.dylib",
                     "no mod support: the start chooses the plain file");
    }
    // An app with both modules: the rows module.
    write(frameworks / "libsmg_game.dylib", "rows");
    ok &= expect(galaxy::game_module::module_in_app(frameworks, program) == frameworks / "libsmg_game.dylib", "both modules: the rows module");
    // No Frameworks folder (a build folder): beside the program.
    ok &= expect(galaxy::game_module::module_in_app(root / "none", program) == program / "libsmg_game.dylib", "no Frameworks folder: beside the program");
    ok &= expect(galaxy::game_module::module_in_app({}, program) == program / "libsmg_game.dylib", "an empty Frameworks name: beside the program");

    // iOS: a framework for each module (smg_game.framework/smg_game, smg_game_plain.framework/smg_game_plain).
    const fs::path flat = root / "iOS" / "Nebula.app";
    const fs::path rows_ios = flat / "Frameworks" / "smg_game.framework" / "smg_game";
    const fs::path plain_ios = flat / "Frameworks" / "smg_game_plain.framework" / "smg_game_plain";
    ok &= expect(galaxy::game_module::plain_beside(rows_ios) == plain_ios, "iOS: the plain module is in a framework of its own");
    write(plain_ios, "plain");
    ok &= expect(galaxy::game_module::module_in_app(flat / "Frameworks", flat) == rows_ios, "iOS, no mod support: the rows module's name in its framework");
    ok &= expect(galaxy::game_module::choose_with(false, galaxy::game_module::module_in_app(flat / "Frameworks", flat), {}, {}, "", false, false, "",
                                                  nullptr) == plain_ios,
                 "iOS, no mod support: the start chooses the plain framework's file");
    write(rows_ios, "rows");
    ok &= expect(galaxy::game_module::module_in_app(flat / "Frameworks", flat) == rows_ios, "iOS, both frameworks: the rows module");
    ok &= expect(galaxy::game_module::choose_with(true, rows_ios, {}, {}, "", false, false, "", nullptr) == plain_ios,
                 "iOS, both frameworks, no mod with code: the plain framework's file");
    ok &= expect(galaxy::game_module::plain_beside(root / "Other.framework" / "smg_game") == root / "Other.framework" / "smg_game_plain",
                 "a folder that is another framework: the file beside it");

    // The line the host stops with.
    const std::string gone = galaxy::game_module::load_failure(program / "libsmg_game_plain.dylib", "dlopen: tried nothing");
    ok &= expect(gone == "cannot load the game module libsmg_game_plain.dylib: the file is not there (Contents/MacOS)",
                 "a module file that is not there: the line says so and names its folder by its last two names");
    const std::string refused = galaxy::game_module::load_failure(frameworks / "libsmg_game_plain.dylib", "dlopen(x): code signature invalid");
    ok &= expect(refused == "cannot load the game module libsmg_game_plain.dylib: the system refused it: dlopen(x): code signature invalid",
                 "a file there that did not load: the system's own reason is in the line");
    ok &= expect(galaxy::game_module::load_failure(frameworks / "libsmg_game_plain.dylib", "").find("it gave no reason") != std::string::npos,
                 "a refusal with no reason says so");
    fs::remove_all(root, ec);
    return ok;
}

// The stored corpus's archives (tests/hostile, N-2044; M-143), as a player adds them: each refused with its reason and
// nothing left of it in the mods folder. `corpus`: the folder, ctest's argument.
// M-101: settle_mods as it was (each mod against each other, each path against each of theirs), kept here as the
// reference the one-walk settle_mods must answer exactly as.
void settle_by_pairs(std::vector<galaxy::mods::ModInfo>& mods) {
    using galaxy::mods::ModChanges;
    using galaxy::mods::ModInfo;
    using galaxy::mods::ModOverlap;
    static const ModChanges kNone;
    const auto changes_of = [](const ModInfo& mod) -> const ModChanges& { return mod.changes ? *mod.changes : kNone; };
    const auto in_use = [](const ModInfo& mod) { return mod.enabled && (!mod.package || mod.problem.empty()); };
    const auto own_saves_tag = [](const ModInfo& mod) {
        return !mod.luma || mod.luma->save_mode == galaxy::luma::SaveMode::Shared ? std::string() : mod.luma->save_tag;
    };
    for (ModInfo& mod : mods) {
        mod.problem = mod.own_problem;
        mod.overlaps.clear();
    }
    const auto title = [](const ModInfo& other) { return other.pack_title.empty() ? other.id : other.pack_title; };
    for (ModInfo& mod : mods) {
        if (!mod.luma || !mod.problem.empty() || !mod.enabled) continue;
        const std::string tag = own_saves_tag(mod);
        if (tag.empty()) continue;
        for (const ModInfo& above : mods) {
            if (&above == &mod) break;
            const std::string theirs = above.enabled && above.problem.empty() ? own_saves_tag(above) : std::string();
            if (!theirs.empty() && theirs != tag) {
                mod.problem = "THIS MOD CAN'T RUN WITH: " + title(above);
                break;
            }
        }
    }
    for (std::size_t i = 0; i < mods.size(); ++i) mods[i].order = static_cast<unsigned>(i + 1u);
    const auto base = [](const std::string& path) {
        if (path.starts_with("name:")) return path.substr(5);
        const std::size_t slash = path.rfind('/');
        return slash == std::string::npos ? path : path.substr(slash + 1u);
    };
    for (std::size_t i = 0; i < mods.size(); ++i) {
        if (!in_use(mods[i])) continue;
        for (std::size_t j = 0; j < mods.size(); ++j) {
            if (i == j || !in_use(mods[j])) continue;
            ModOverlap overlap;
            overlap.other = mods[j].id;
            overlap.other_above = j < i;
            const std::set<std::string>& mine = changes_of(mods[i]).paths;
            const std::set<std::string>& theirs = changes_of(mods[j]).paths;
            for (const std::string& path : mine) {
                if (theirs.count(path) != 0u) {
                    ++overlap.files;
                    continue;
                }
                const bool name_only = path.starts_with("name:");
                const std::string name = base(path);
                for (const std::string& other : theirs) {
                    if ((name_only || other.starts_with("name:")) && base(other) == name) {
                        ++overlap.files;
                        break;
                    }
                }
            }
            const std::set<std::string>& my_textures = changes_of(mods[i]).textures;
            const std::set<std::string>& their_textures = changes_of(mods[j]).textures;
            for (const std::string& name : my_textures) overlap.textures += their_textures.count(name) != 0u ? 1u : 0u;
            const std::set<std::string>& my_settings = changes_of(mods[i]).settings;
            const std::set<std::string>& their_settings = changes_of(mods[j]).settings;
            const auto has_cell_of = [](const std::set<std::string>& keys, const std::string& row) {
                const std::string prefix = "cell" + row.substr(3) + "\t";
                const auto at = keys.lower_bound(prefix);
                return at != keys.end() && at->starts_with(prefix);
            };
            for (const std::string& key : my_settings) {
                bool shared = their_settings.count(key) != 0u;
                if (!shared && key.starts_with("cell\t")) shared = their_settings.count("row" + key.substr(4, key.rfind('\t') - 4)) != 0u;
                if (!shared && key.starts_with("row\t")) shared = has_cell_of(their_settings, key);
                overlap.settings += shared ? 1u : 0u;
            }
            if (overlap.files != 0u || overlap.textures != 0u || overlap.settings != 0u) mods[i].overlaps.push_back(std::move(overlap));
        }
    }
}

// M-101: the Mods list settled in one walk answers as the pairwise reference on lists of 300 mods (each with hundreds of
// paths, file names alone, textures, settings keys and cells, families of saves, mods off and refused .luma mods), and
// the time of each at 300 mods is said.
bool settle_mods_in_one_walk() {
    using galaxy::mods::ModChanges;
    using galaxy::mods::ModInfo;
    bool ok = true;
    std::uint64_t seed = 0x9E3779B97F4A7C15ull;
    const auto next = [&seed](std::uint32_t below) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return static_cast<std::uint32_t>(seed % below);
    };
    const auto make = [&](std::size_t count, std::uint32_t pool, std::uint32_t each) {
        std::vector<ModInfo> mods(count);
        for (std::size_t i = 0; i < count; ++i) {
            ModInfo& m = mods[i];
            m.id = "mod" + std::to_string(i);
            m.pack_title = next(4u) == 0u ? "Pack " + std::to_string(i) : std::string();
            m.enabled = next(8u) != 0u;
            m.package = next(3u) == 0u;
            m.own_problem = m.package && next(10u) == 0u ? "ITS OWN PROBLEM" : std::string();
            if (m.package && next(2u) == 0u) {
                auto luma = std::make_shared<galaxy::luma::Manifest>();
                luma->save_mode = next(3u) == 0u ? galaxy::luma::SaveMode::Shared : galaxy::luma::SaveMode::Own;
                luma->save_tag = "family" + std::to_string(next(3u));
                m.luma = std::move(luma);
            }
            auto changes = std::make_shared<ModChanges>();
            for (std::uint32_t k = 0; k < each; ++k) {
                const std::string file = "f" + std::to_string(next(pool)) + ".arc";
                switch (next(3u)) {
                    case 0: changes->paths.insert("name:" + file); break;
                    case 1: changes->paths.insert("objectdata/" + file); break;
                    default: changes->paths.insert("stagedata/" + std::to_string(next(4u)) + "/" + file); break;
                }
                changes->textures.insert("tex" + std::to_string(next(pool * 4u)));
                const std::string table = "t" + std::to_string(next(pool / 8u + 1u));
                const std::string row = "id=" + std::to_string(next(16u));
                switch (next(4u)) {
                    case 0: changes->settings.insert("row\t" + table + "\t" + row); break;
                    case 1: changes->settings.insert("cell\t" + table + "\t" + row + "\tc" + std::to_string(next(3u))); break;
                    case 2: changes->settings.insert("cell\t" + table + "\t" + row); break;
                    default: changes->settings.insert("tunable\tKuribo.c" + std::to_string(next(pool))); break;
                }
            }
            if (next(20u) != 0u) m.changes = std::move(changes);
        }
        return mods;
    };
    const auto same = [](const std::vector<ModInfo>& a, const std::vector<ModInfo>& b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i].problem != b[i].problem || a[i].order != b[i].order || a[i].overlaps.size() != b[i].overlaps.size()) return false;
            for (std::size_t k = 0; k < a[i].overlaps.size(); ++k) {
                const auto& x = a[i].overlaps[k];
                const auto& y = b[i].overlaps[k];
                if (x.other != y.other || x.other_above != y.other_above || x.files != y.files || x.textures != y.textures || x.settings != y.settings) {
                    return false;
                }
            }
        }
        return true;
    };
    std::size_t overlaps = 0;
    for (const auto& [count, pool, each] : {std::tuple{300u, 64u, 8u}, std::tuple{300u, 4000u, 200u}, std::tuple{40u, 6u, 3u}, std::tuple{2u, 2u, 2u}}) {
        std::vector<ModInfo> walked = make(count, pool, each);
        std::vector<ModInfo> paired = walked;
        const auto began = std::chrono::steady_clock::now();
        galaxy::mods::settle_mods(walked);
        const auto between = std::chrono::steady_clock::now();
        settle_by_pairs(paired);
        const auto ended = std::chrono::steady_clock::now();
        const auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
        // The time of each at 300 mods of 200 changes each.
        if (each == 200u) {
            std::printf("settle_mods, %u mods of %u changes: %.1f ms in one walk, %.1f ms by pairs\n", count, each, ms(between - began),
                        ms(ended - between));
        }
        for (const ModInfo& m : walked) overlaps += m.overlaps.size();
        ok &= expect(same(walked, paired), "the one walk settles a list as the pairs did");
    }
    ok &= expect(overlaps > 1000u, "the lists overlap");
    return ok;
}

// M-102 (withdrawn, proved): a texture-only or movie-only mod turned on or off is no change that needs a restart (the
// restart signature leaves it out), because its folders apply while the game runs (native_settings.cpp apply_live_mods
// hands texture_folders and movie_folders over); a files mod turned on is one.
bool live_mods_need_no_restart() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_live");
    std::error_code ec;
    fs::remove_all(root, ec);
    write(root / "mods" / "tex" / "textures" / "tex1_8x8_0123456789abcdef_0.png", "x");
    write(root / "mods" / "movie" / "movies" / "opening.thp", "x");
    write(root / "mods" / "files" / "files" / "ObjectData" / "Kuribo.arc", "x");
    write(root / "mods.ini", "[tex]\nenabled=0\n[movie]\nenabled=0\n[files]\nenabled=0\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const galaxy::assets::AssetStore none;
    (void)galaxy::mods::plan_mod_changes(none, "RMGE01", "UsEnglish", mods);
    const auto at = [&](const char* id) -> galaxy::mods::ModInfo& {
        return *std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; });
    };
    ok &= expect(mods.size() == 3u && galaxy::mods::texture_folders(mods).empty() && galaxy::mods::movie_folders(mods).empty(),
                 "all three found, off");
    at("tex").enabled = true;
    at("movie").enabled = true;
    ok &= expect(!galaxy::mods::mods_differ_from_session(mods), "texture-only and movie-only mods turned on need no restart");
    ok &= expect(galaxy::mods::texture_folders(mods).size() == 1u && galaxy::mods::movie_folders(mods).size() == 1u,
                 "their folders are what the game takes while it runs");
    at("files").enabled = true;
    ok &= expect(galaxy::mods::mods_differ_from_session(mods), "a files mod turned on needs a restart");
    (void)galaxy::mods::plan_mod_changes(none, "RMGE01", "UsEnglish", {});
    fs::remove_all(root, ec);
    return ok;
}

std::set<std::string, std::less<>> s_watchers;  // the mods live_options_need_no_restart says watch their options

// An option a running mod watches applies at once, so it asks for no restart, unless a layer is chosen by it. One the
// mod's code may have read only at its start does, and so does the choice of a mod's saves.
bool live_options_need_no_restart() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_live_options");
    std::error_code ec;
    fs::remove_all(root, ec);
    const auto option = [](const char* key) {
        return std::string(R"({"key":")") + key + R"(","name":"n","kind":"toggle","default":"off"})";
    };
    const std::string platform(galaxy::luma::plugin_target());
    write(root / "mods" / "cam" / "luma.json",
          R"({"format":"1.0","id":"cam","name":"Cam","version":"1.0.0","game":{"id":"RMG"},)"
          R"("pre_standard":{"save":{"mode":"own","player_can_change":true}},"options":[)" + option("blur") + "," + option("layered") + "," + option("nested") + "," + option("without") +
              R"(,{"key":"speed","name":"n","kind":"number","min":1,"max":9,"default":1},{"key":"say","name":"n","kind":"text"}],)"
              R"("layers":[{"name":"layer","when":{"option":{"layered":true}}}],"code":{"platforms":[")" + platform + R"("]}})");
    write(root / "mods" / "cam" / fs::path(galaxy::luma::code_entry(platform)), "code");
    write(root / "mods" / "cam" / "layer" / "files" / "a.txt", "a");
    write(root / "mods.ini", "[cam]\nenabled=1\norder=1\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    if (!expect(mods.size() == 1u && mods[0].luma && mods[0].luma->layers.size() == 1u && mods[0].options.size() == 7u, "the mod, its layer, its six options and its saves")) return false;
    mods[0].code_allowed = true;
    // The parts of a `when` only older mods have, as the manifest's reader leaves them.
    auto manifest = std::make_shared<galaxy::luma::Manifest>(*mods[0].luma);
    galaxy::luma::When any;
    galaxy::luma::When deep;
    deep.options["nested"] = {"on"};
    any.any_of.push_back(deep);
    galaxy::luma::When none_of;
    none_of.options["without"] = {"on"};
    manifest->layers[0].when.any_of.push_back(any);
    manifest->layers[0].when.not_any.push_back(none_of);
    mods[0].luma = manifest;
    const galaxy::assets::AssetStore none;
    (void)galaxy::mods::plan_mod_changes(none, "RMGE01", "UsEnglish", mods);

    const auto asks = [&mods](const char* key, bool typed = false) {
        std::vector<galaxy::mods::ModInfo> now = mods;
        for (galaxy::mods::ModOption& one : now[0].options) {
            if (one.key != key) continue;
            if (typed) one.text = "7";
            else one.selected = one.selected == 1u ? 2u : 1u;
            return galaxy::mods::mods_differ_from_session(now);
        }
        return expect(false, key);
    };
    galaxy::mods::set_options_watched([](std::string_view id) { return s_watchers.contains(id); });
    s_watchers = {"cam"};
    ok &= expect(!galaxy::mods::mods_differ_from_session(mods), "nothing changed: no restart");
    ok &= expect(!asks("blur") && !asks("speed", true) && !asks("say", true), "a watched option no layer names needs no restart");
    ok &= expect(asks("layered"), "an option a layer's `when` names needs one");
    ok &= expect(asks("nested"), "and one named inside any_of");
    ok &= expect(asks("without"), "and one named inside not");
    ok &= expect(asks("nebula-saves"), "the choice of the mod's saves needs one, watched or not");
    const std::shared_ptr<const galaxy::luma::Manifest> as_it_was = mods[0].luma;
    auto choosing = std::make_shared<galaxy::luma::Manifest>(*mods[0].luma);
    choosing->layers[0].when.code = true;
    mods[0].luma = choosing;
    ok &= expect(asks("blur"), "a mod whose code chooses its layers at the start needs one for every option");
    mods[0].luma = as_it_was;
    s_watchers.clear();
    ok &= expect(asks("blur") && asks("speed", true) && asks("say", true), "without watch_options an option needs one");
    galaxy::mods::set_options_watched(nullptr);
    ok &= expect(asks("blur"), "and so it does when nothing says who watches");
    mods[0].code_allowed = false;
    ok &= expect(galaxy::mods::mods_differ_from_session({}), "the mod turned off needs one");
    (void)galaxy::mods::plan_mod_changes(none, "RMGE01", "UsEnglish", mods);
    ok &= expect(!asks("blur"), "an option of a mod whose code may not run, and no layer names, changes nothing");
    (void)galaxy::mods::plan_mod_changes(none, "RMGE01", "UsEnglish", {});
    fs::remove_all(root, ec);
    return ok;
}

// M-105: the mods only a conversion makes playable where unconverted mods do not play: Riivolution, files, loose files
// without a .luma; a .luma, textures and movies are not.
bool unconverted_mods_known() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_unconverted");
    std::error_code ec;
    fs::remove_all(root, ec);
    write(root / "riiv" / "riivolution" / "mod.xml", "<wiidisc/>");
    write(root / "files" / "files" / "ObjectData" / "Kuribo.arc", "x");
    write(root / "loose" / "Kuribo.arc", "x");
    write(root / "package" / "luma.json", "{}");
    write(root / "package" / "riivolution" / "mod.xml", "<wiidisc/>");
    write(root / "textures" / "textures" / "tex1_8x8_0123456789abcdef_0.png", "x");
    write(root / "dds" / "IconA.dds", "x");
    fs::create_directories(root / "empty", ec);
    namespace mods = galaxy::mods;
    ok &= expect(mods::unconverted_mod(root / "riiv") && mods::unconverted_mod(root / "files") && mods::unconverted_mod(root / "loose"),
                 "Riivolution, files and loose files need LumaLink where unconverted mods do not play");
    ok &= expect(!mods::unconverted_mod(root / "package") && !mods::unconverted_mod(root / "textures") && !mods::unconverted_mod(root / "empty") &&
                     !mods::unconverted_mod(root / "dds"),
                 "a .luma, a texture pack and an empty folder do not");
#if defined(__ANDROID__)
    ok &= expect(!mods::plays_unconverted_mods(), "Android plays converted mods only");
#else
    ok &= expect(mods::plays_unconverted_mods(), "a computer plays unconverted mods");
#endif
    fs::remove_all(root, ec);
    return ok;
}

// A reload of a running mod the game would not take out is refused, and no mod is loaded beside a copy of itself (M-155).
bool reload_rules_hold() {
    using galaxy::mods::reload_rules::Start;
    namespace rules = galaxy::mods::reload_rules;
    bool ok = true;
    ok &= expect(rules::start(false, false) == Start::load_now, "a mod not running is loaded at once");
    ok &= expect(rules::start(true, true) == Start::wait_for_take_out, "a running mod the game took out waits until it is gone");
    ok &= expect(rules::start(true, false) == Start::refused, "a running mod the game did not take out is not reloaded");
    const std::vector<std::string> loaded = {"lt-none", "lt-timer"};
    ok &= expect(!rules::may_load(loaded, "lt-timer"), "a mod still loaded is not loaded again");
    ok &= expect(rules::may_load(loaded, "lt-hold"), "a mod not loaded may be");
    ok &= expect(rules::may_load(std::vector<std::string>{}, "lt-none"), "with none loaded, any may be");
    return ok;
}

bool hostile_archives(const fs::path& corpus) {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_hostile");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "mods");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const auto refused = [&](const char* file, const std::string& words) {
        const galaxy::mods::ImportResult r = galaxy::mods::import_mod(corpus / file, root / "mods");
        const std::string what = std::string(file) + ": refused with \"" + words + "\" (said \"" + r.message + "\")";
        ok &= expect(!r.ok && r.message.rfind(words, 0) == 0, what.c_str());
    };
    ok &= expect(fs::is_regular_file(corpus / "cases.tsv"), "the corpus is there (ctest gives its folder)");
    refused("m143-zip-ratio/Ratio.zip", "THE ARCHIVE UNPACKS TO TOO MUCH DATA");
    refused("m143-zip-twice/Twice.zip", "TWO FILES IN THE ARCHIVE HAVE THE SAME NAME ON THIS SYSTEM");
    // File.arc and file.arc are one file where the disk folds case: asked of the disk itself, as the importer does.
    write(root / "Probe", "p");
    if (fs::exists(root / "probe", ec)) {
        refused("m143-zip-case/Case.zip", "TWO FILES IN THE ARCHIVE HAVE THE SAME NAME ON THIS SYSTEM");
    } else {
        const galaxy::mods::ImportResult r = galaxy::mods::import_mod(corpus / "m143-zip-case/Case.zip", root / "mods");
        ok &= expect(r.ok, "two names one only by case are two files on a disk that keeps case");
        ok &= expect(galaxy::mods::remove_mod(root / "mods", r.id, nullptr), "the two-case mod removed");
    }
    refused("m143-zip-cut/Cut.zip", "CANNOT READ: big.arc");
    // The same archives named .luma are refused whole, the one that holds good files too (M-7): those that do not unpack with
    // the same words (in the game the check names what is wrong first), the one with entries no mod may have by its findings.
    struct Named {
        const char* file;
        const char* words;
        bool by_finding;
    };
    for (const Named& c : {Named{"m143-zip-ratio/Ratio", "THE ARCHIVE UNPACKS TO TOO MUCH DATA", false},
                           Named{"m143-zip-twice/Twice", "TWO FILES IN THE ARCHIVE HAVE THE SAME NAME ON THIS SYSTEM", false},
                           Named{"m143-zip-cut/Cut", "CANNOT READ: big.arc", false}, Named{"m143-zip-case/Case", "", false},
                           Named{"m143-zip-escape/Escape", "NOT IMPORTED", true}}) {
        const fs::path named = root / (fs::path(c.file).filename().string() + ".luma");
        ok &= expect(fs::copy_file(corpus / (std::string(c.file) + ".zip"), named, fs::copy_options::overwrite_existing, ec), "an archive named .luma");
        const galaxy::mods::ImportResult r = galaxy::mods::import_mod(named, root / "mods");
        const bool said = r.message.rfind(c.words, 0) == 0 && !r.message.empty() && r.refused == c.by_finding && r.findings.empty() != c.by_finding;
        ok &= expect(!r.ok && (said || *c.words == '\0'), (std::string(c.file) + " named .luma is refused (said \"" + r.message + "\")").c_str());
        fs::remove(named, ec);
    }
    std::vector<std::string> left;
    for (const auto& entry : fs::directory_iterator(root / "mods", ec)) left.push_back(entry.path().filename().string());
    ok &= expect(left.empty(), "nothing of a refused archive is left in the mods folder");

    // Names that leave the folder (`..`, a root, a drive, a long path, backslashes), name a device or are links: none
    // written, inside the mod or out of it; the mod's own files imported.
    fs::create_directories(root / "deep" / "er" / "mods");
    galaxy::mods::set_mods_folder(root / "deep" / "er" / "mods", root / "mods.ini", "RMGE01");
    const galaxy::mods::ImportResult escape = galaxy::mods::import_mod(corpus / "m143-zip-escape/Escape.zip", root / "deep" / "er" / "mods");
    ok &= expect(escape.ok, ("the escaping zip's own files imported (said \"" + escape.message + "\")").c_str());
    std::vector<std::string> files;
    for (auto it = fs::recursive_directory_iterator(root, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_directory(ec)) files.push_back(fs::relative(it->path(), root, ec).generic_string());
    }
    std::sort(files.begin(), files.end());
    std::string listed;
    for (const std::string& f : files) listed += f + " ";
    const bool only_its_own = std::all_of(files.begin(), files.end(), [](const std::string& f) {
        return f == "Probe" || f == "mods.ini" || f.ends_with("/riivolution/escape.xml") || f.ends_with("/Escape/a.arc");
    });
    ok &= expect(only_its_own && files.size() >= 3u, ("only the mod's own files written: " + listed).c_str());
    const fs::path above = root.parent_path();
    for (const char* name : {"escape-up.txt", "escape-inner.txt", "escape-root.txt", "escape-drive.txt", "escape-long.txt", "escape-back.txt", "escape-link.txt"}) {
        ok &= expect(!fs::exists(above / name, ec) && !fs::exists(fs::path("C:/") / name, ec) && !fs::exists(fs::path("/") / name, ec),
                     (std::string(name) + " written nowhere outside").c_str());
    }
    fs::remove_all(root, ec);
    return ok;
}

// The Mods page's sentence for a library the system refused, from dyld's own words (a Mac and an iPhone).
bool load_sentences() {
    using galaxy::mods::plugin_load_sentence;
    const std::string not_signed = "ITS CODE DID NOT START. IT IS NOT SIGNED";
    const std::string other_computer = "ITS CODE DID NOT START. IT IS NOT FOR THIS KIND OF COMPUTER";
    bool ok = true;
    ok = expect(plugin_load_sentence("dlopen(/m/a.dylib, 0x0001): tried: '/m/a.dylib' (code signature invalid in </m/a.dylib> "
                                     "(errno=1) sliceOffset=0x00000000, codeBlobOffset=0x00004000)") == not_signed,
                "an invalid signature is said as not signed") && ok;
    ok = expect(plugin_load_sentence("dlopen(/m/b.dylib, 0x0001): tried: '/m/b.dylib' (code signature in </m/b.dylib> not valid "
                                     "for use in process: mapped file has no Team ID and is not a platform binary)") == not_signed,
                "a signature library validation refuses is said as not signed") && ok;
    ok = expect(plugin_load_sentence("dlopen(/m/c.dylib, 0x0001): tried: '/m/c.dylib' (missing code signature)") == not_signed,
                "no signature is said as not signed") && ok;
    ok = expect(plugin_load_sentence("library load disallowed by system policy") == not_signed,
                "the system's policy refusal is said as not signed") && ok;
    ok = expect(plugin_load_sentence("dlopen(/m/d.dylib, 0x0001): tried: '/m/d.dylib' (mach-o file, but is an incompatible "
                                     "architecture (have 'x86_64', need 'arm64e' or 'arm64'))") == other_computer,
                "another architecture is said as another kind of computer") && ok;
    ok = expect(plugin_load_sentence("something else") == "ITS CODE DID NOT LOAD", "any other reason is the generic sentence") && ok;
    return ok;
}

// A .lumas installed (mod_import.h import_pack) from the fixture (runtime/tests/make_pack_fixture.py), with a stand-in
// for the validator's pack check: refused without a check and when the check refuses, nothing placed either way; placed
// whole (pack.json, the members as shipped and unpacked); the same pack again is "already"; an update keeps the
// player's choices file; a member whose luma.json names another id refuses the pack and leaves no staging behind; the
// mods' scan never takes the packs folder for a mod, and no mod takes its name.
bool pack_import() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_pack_import");
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path mods = root / "mods";
    fs::create_directories(mods);
    const fs::path fixture = fs::path(MODS_FIXTURES_DIR) / "pack-fixture.lumas";
    const fs::path pack = galaxy::mods::packs_folder(mods) / "test-pack";
    const auto facts_of = [](galaxy::mods::PackFacts& facts) {
        facts.id = "test-pack";
        facts.version = "1.0.0";
        facts.name = "Test Pack";
        facts.saves_own = true;
        facts.members = {{"pack-alpha", "1.0.0", "mods/pack-alpha.luma", true, true, "Base", ""},
                         {"pack-beta", "1.0.0", "mods/pack-beta.luma", false, false, "Optional", ""}};
    };
    const galaxy::mods::PackCheck passes = [&](const fs::path&, galaxy::mods::PackFacts& facts, galaxy::mods::ImportResult& result) {
        facts_of(facts);
        result.checked = true;
        return true;
    };
    const galaxy::mods::PackCheck refuses = [&](const fs::path&, galaxy::mods::PackFacts& facts, galaxy::mods::ImportResult& result) {
        facts_of(facts);
        result.checked = true;
        result.refused = true;
        result.findings.push_back({true, 902u, "mods/pack-beta.luma", "its SHA-256 differs", 0u, 0u});
        return false;
    };
    const auto staging_left = [&] {
        std::error_code walk;
        for (auto it = fs::directory_iterator(galaxy::mods::packs_folder(mods), walk); !walk && it != fs::directory_iterator(); it.increment(walk)) {
            if (it->path().filename().string().starts_with(".importing-")) return true;
        }
        return false;
    };
    ok &= expect(galaxy::mods::is_pack_file("a/B.LUMAS") && !galaxy::mods::is_pack_file("a/b.luma"), "a .lumas by its extension");
    galaxy::mods::ImportResult r = galaxy::mods::import_pack(fixture, mods, {});
    ok &= expect(!r.ok && r.refused && !fs::exists(pack), "no check, no pack");
    r = galaxy::mods::import_pack(fixture, mods, refuses);
    ok &= expect(!r.ok && r.refused && r.findings.size() == 1u && !fs::exists(pack) && !staging_left(), "a refused pack places nothing");
    r = galaxy::mods::import_pack(fixture, mods, passes);
    ok &= expect(r.ok && r.id == "test-pack" && r.title == "Test Pack" && !r.replaced, "the pack is imported");
    ok &= expect(fs::is_regular_file(pack / "pack.json") && fs::is_regular_file(pack / "mods" / "pack-alpha.luma") &&
                     fs::is_regular_file(pack / "mods" / "pack-beta.luma"),
                 "pack.json and the members as shipped");
    const std::optional<galaxy::luma::Manifest> alpha = galaxy::luma::read_manifest(pack / "members" / "pack-alpha");
    const std::optional<galaxy::luma::Manifest> beta = galaxy::luma::read_manifest(pack / "members" / "pack-beta");
    ok &= expect(alpha && alpha->id == "pack-alpha" && beta && beta->id == "pack-beta", "each member unpacked for the game");
    r = galaxy::mods::import_pack(fixture, mods, passes);
    ok &= expect(r.ok && r.already && !r.replaced, "the same pack again is already there");
    write(root / "mods.ini", "[test-pack+pack-beta]\nenabled=1\n");
    write(pack / "pack.json", "{\"an\": \"older pack.json\"}");
    r = galaxy::mods::import_pack(fixture, mods, passes);
    std::ifstream shipped(pack / "pack.json", std::ios::binary);
    const std::string shipped_text{std::istreambuf_iterator<char>(shipped), std::istreambuf_iterator<char>()};
    shipped.close();
    ok &= expect(r.ok && r.replaced && !r.pending && shipped_text.find("\"test-pack\"") != std::string::npos,
                 "an update replaces the pack's folder");
    std::ifstream choices(root / "mods.ini", std::ios::binary);
    const std::string choices_text{std::istreambuf_iterator<char>(choices), std::istreambuf_iterator<char>()};
    choices.close();
    ok &= expect(choices_text == "[test-pack+pack-beta]\nenabled=1\n", "and keeps the player's choices");
    const galaxy::mods::PackCheck wrong_member = [&](const fs::path&, galaxy::mods::PackFacts& facts, galaxy::mods::ImportResult& result) {
        facts_of(facts);
        facts.id = "other-pack";
        facts.members[0].id = "not-alpha";
        result.checked = true;
        return true;
    };
    r = galaxy::mods::import_pack(fixture, mods, wrong_member);
    ok &= expect(!r.ok && !fs::exists(galaxy::mods::packs_folder(mods) / "other-pack") && !staging_left(),
                 "a member that is not what pack.json names refuses the pack, leaving nothing");
    fs::remove(root / "mods.ini", ec);  // the player has chosen nothing yet
    galaxy::mods::set_mods_folder(mods, root / "mods.ini", "RMGE01");
    const std::vector<galaxy::mods::ModInfo> listed = galaxy::mods::scan_mods();
    ok &= expect(std::none_of(listed.begin(), listed.end(), [](const galaxy::mods::ModInfo& m) { return m.id == "packs"; }),
                 "the packs folder is not a mod");
    // The installed pack read as its members: each by "<pack>+<member>", on as pack.json says until the player chooses.
    const auto member = [&listed](const char* key) {
        const auto it = std::find_if(listed.begin(), listed.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == key; });
        return it != listed.end() ? &*it : nullptr;
    };
    const galaxy::mods::ModInfo* const a = member("test-pack+pack-alpha");
    const galaxy::mods::ModInfo* const b = member("test-pack+pack-beta");
    ok &= expect(a != nullptr && a->enabled && a->pack_id == "test-pack" && a->pack_name == "Test Pack" && a->pack_required &&
                     a->pack_role == "Base" && a->pack_index == 0u && a->pack_saves_own && a->path == pack / "members" / "pack-alpha",
                 "the required member is on, with its pack's facts");
    ok &= expect(b != nullptr && !b->enabled && !b->pack_required && b->pack_index == 1u, "the optional member is off by default");
    // The player turns the optional one on: both load at the pack's place in the pack's order, on the pack's saves.
    write(root / "mods.ini", "[test-pack+pack-beta]\nenabled=1\norder=1\n[test-pack+pack-alpha]\nenabled=1\norder=2\n");
    const std::vector<galaxy::mods::ModInfo> chosen = galaxy::mods::scan_mods();
    ok &= expect(chosen.size() >= 2u && chosen[0].id == "test-pack+pack-alpha" && chosen[1].id == "test-pack+pack-beta" &&
                     chosen[1].enabled,
                 "a pack's members on load in the pack's order");
    // A required member is on while its pack is (MODQA-039): a list saved with it off has it on again; turning it off
    // turns the pack off; turning another member on turns it on.
    {
        const auto on = [](const std::vector<galaxy::mods::ModInfo>& mods, const char* key) {
            const auto it = std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == key; });
            return it != mods.end() && it->enabled;
        };
        const auto at = [](const std::vector<galaxy::mods::ModInfo>& mods, const char* key) {
            return static_cast<std::size_t>(
                std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == key; }) - mods.begin());
        };
        write(root / "mods.ini", "[test-pack+pack-beta]\nenabled=1\norder=1\n[test-pack+pack-alpha]\nenabled=0\norder=2\n");
        std::vector<galaxy::mods::ModInfo> listed_now = galaxy::mods::scan_mods();
        ok &= expect(on(listed_now, "test-pack+pack-alpha") && on(listed_now, "test-pack+pack-beta"),
                     "a required member saved off is on while another member of its pack is");
        galaxy::mods::set_mod_enabled(listed_now, at(listed_now, "test-pack+pack-alpha"), false);
        ok &= expect(!on(listed_now, "test-pack+pack-alpha") && !on(listed_now, "test-pack+pack-beta"),
                     "turning a required member off turns its pack off");
        galaxy::mods::set_mod_enabled(listed_now, at(listed_now, "test-pack+pack-beta"), true);
        ok &= expect(on(listed_now, "test-pack+pack-alpha") && on(listed_now, "test-pack+pack-beta"),
                     "turning an optional member on turns the required one on");
        galaxy::mods::set_mod_enabled(listed_now, at(listed_now, "test-pack+pack-beta"), false);
        ok &= expect(on(listed_now, "test-pack+pack-alpha") && !on(listed_now, "test-pack+pack-beta"),
                     "an optional member turns off alone");
        write(root / "mods.ini", "[test-pack+pack-beta]\nenabled=1\norder=1\n[test-pack+pack-alpha]\nenabled=1\norder=2\n");
    }
    // A member's id installed on its own too (MODQA-037: the game's LumaKit beside a pack's): the newer copy is used,
    // the other off for the session with its own choice kept, naming the copy used; imports and needs find a member by
    // its own id.
    {
        const auto find = [](const std::vector<galaxy::mods::ModInfo>& list, const char* key) -> const galaxy::mods::ModInfo* {
            const auto it = std::find_if(list.begin(), list.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == key; });
            return it != list.end() ? &*it : nullptr;
        };
        const auto own_copy = [&](const char* version) {
            write(mods / "pack-alpha" / "luma.json", std::string(R"({"format":"1.0","id":"pack-alpha","version":")") + version +
                                                         R"(","name":"Own Alpha","game":{"id":"RMG"}})");
        };
        own_copy("0.9.0");
        std::vector<galaxy::mods::ModInfo> copies = galaxy::mods::scan_mods();
        const galaxy::mods::ModInfo* solo = find(copies, "pack-alpha");
        const galaxy::mods::ModInfo* in_pack = find(copies, "test-pack+pack-alpha");
        ok &= expect(solo != nullptr && in_pack != nullptr && in_pack->enabled && in_pack->used_instead.empty() && !solo->enabled &&
                         solo->shadowed && solo->saved_enabled && solo->used_instead == "test-pack+pack-alpha",
                     "the pack's newer copy is used; the older one of its own is off for the session, its choice kept");
        own_copy("2.0.0");
        copies = galaxy::mods::scan_mods();
        solo = find(copies, "pack-alpha");
        in_pack = find(copies, "test-pack+pack-alpha");
        ok &= expect(solo != nullptr && in_pack != nullptr && solo->enabled && solo->used_instead.empty() && !in_pack->enabled &&
                         in_pack->used_instead == "pack-alpha",
                     "a newer copy of its own is used over the pack's");
        ok &= expect(galaxy::mods::key_names_mod("test-pack+pack-alpha", "pack-alpha") &&
                         galaxy::mods::key_names_mod("pack-alpha", "pack-alpha") &&
                         !galaxy::mods::key_names_mod("test-pack+pack-alpha", "alpha") &&
                         !galaxy::mods::key_names_mod("pack-alpha-two", "pack-alpha"),
                     "a pack's member answers to its own id, and only to it");
        std::error_code gone;
        fs::remove_all(mods / "pack-alpha", gone);
    }
    const galaxy::assets::AssetStore store;
    const galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", chosen);
    ok &= expect(plan.save_folder == mods / ".saves" / "packs" / "test-pack", "a pack with its own saves plays on them");

    // The pack's values for a member's options (pack.json "options") are where the member starts; a player's own
    // choice still wins over them.
    {
        const fs::path member_dir = pack / "members" / "pack-alpha";
        std::string manifest;
        {
            std::ifstream in(member_dir / "luma.json", std::ios::binary);
            manifest.assign(std::istreambuf_iterator<char>(in), {});
        }
        std::string pack_json;
        {
            std::ifstream in(pack / "pack.json", std::ios::binary);
            pack_json.assign(std::istreambuf_iterator<char>(in), {});
        }
        const std::size_t close = manifest.rfind('}');
        const std::size_t pack_close = pack_json.rfind('}');
        ok &= expect(close != std::string::npos && pack_close != std::string::npos, "the member's luma.json and pack.json read");
        if (close != std::string::npos && pack_close != std::string::npos) {
            write(member_dir / "luma.json", manifest.substr(0, close) +
                                           R"(, "options": [{"key": "lives", "kind": "choice", "name": "Lives", "default": "one", )"
                                           R"("values": ["one", "three"]}]})");
            write(pack / "pack.json", pack_json.substr(0, pack_close) + R"(, "options": {"pack-alpha": {"lives": "three"}}})");
            const auto lives = [](const std::vector<galaxy::mods::ModInfo>& mods) {
                for (const galaxy::mods::ModInfo& mod : mods) {
                    if (mod.id != "test-pack+pack-alpha") continue;
                    for (const galaxy::mods::ModOption& option : mod.options) {
                        if (option.key == "lives" && option.selected != 0u && option.selected <= option.choice_ids.size()) {
                            return option.choice_ids[option.selected - 1u];
                        }
                    }
                }
                return std::string("(none)");
            };
            ok &= expect(lives(galaxy::mods::scan_mods()) == "three", "a member starts on the pack's value for its option");
            write(root / "mods.ini", "[test-pack+pack-alpha]\nenabled=1\norder=1\nchoice.lives=one\n");
            ok &= expect(lives(galaxy::mods::scan_mods()) == "one", "the player's own choice wins over the pack's");
            write(member_dir / "luma.json", manifest);
            write(pack / "pack.json", pack_json);
            write(root / "mods.ini", "[test-pack+pack-beta]\nenabled=1\norder=1\n[test-pack+pack-alpha]\nenabled=1\norder=2\n");
        }
    }

    // Reset Pack Defaults: the player's choices for the members go, the answers stay; each member follows the pack.
    galaxy::mods::ModSettings answered = settings_now();
    answered.list = chosen;
    for (galaxy::mods::ModInfo& mod : answered.list) {
        if (mod.id == "test-pack+pack-beta") mod.install_ask_never = true;
    }
    const std::string before_reset = whole_file(root / "mods.ini");
    galaxy::mods::reset_pack(answered, "test-pack");
    ok &= expect(whole_file(root / "mods.ini") == before_reset, "a reset is a change of the draft: no file is written by it");
    ok &= expect(write_settings(answered), "the pack's choices reset");
    const std::vector<galaxy::mods::ModInfo> reset = galaxy::mods::scan_mods();
    const auto reset_member = [&reset](const char* key) {
        const auto it = std::find_if(reset.begin(), reset.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == key; });
        return it != reset.end() ? &*it : nullptr;
    };
    const galaxy::mods::ModInfo* const reset_beta = reset_member("test-pack+pack-beta");
    const galaxy::mods::ModInfo* const reset_alpha = reset_member("test-pack+pack-alpha");
    ok &= expect(reset_beta != nullptr && !reset_beta->enabled && reset_beta->install_ask_never,
                 "after the reset the optional member is off again, its answers kept");
    ok &= expect(reset_alpha != nullptr && reset_alpha->enabled, "after the reset the required member is on");

    // Copy Vanilla Save Here: asked once, taken once by the start that plays the pack's saves.
    ok &= expect(!galaxy::mods::main_save_copy_requested("test-pack"), "no copy asked at first");
    galaxy::mods::ModSettings copies = settings_now();
    copies.save_copies.insert("test-pack");
    ok &= expect(!galaxy::mods::main_save_copy_requested("test-pack"), "asked in the draft only: the start would take none");
    ok &= expect(write_settings(copies) && galaxy::mods::main_save_copy_requested("test-pack"), "the copy asked");
    ok &= expect(settings_now().save_copies == copies.save_copies, "and read back");
    copies.save_copies.clear();
    ok &= expect(write_settings(copies) && !galaxy::mods::main_save_copy_requested("test-pack"), "the copy taken back");
    copies.save_copies = {"test-pack"};
    ok &= expect(write_settings(copies) && galaxy::mods::main_save_copy_requested("test-pack"), "and asked again");
    copies.save_copies.insert("../outside");
    ok &= expect(!write_settings(copies), "a pack id that is no folder name is refused");
    ok &= expect(galaxy::mods::main_save_copy_waits(plan.save_folder), "the copy waits for the start");
    ok &= expect(galaxy::mods::take_main_save_copy(plan.save_folder), "the start takes the copy");
    ok &= expect(!galaxy::mods::take_main_save_copy(plan.save_folder) && !galaxy::mods::main_save_copy_requested("test-pack"),
                 "taken once");

    // An update of the pack that waited for a running game: placed at the next start.
    fs::create_directories(mods / "packs" / ".update-test-pack", ec);
    write(mods / "packs" / ".update-test-pack" / "updated.txt", "new\n");
    galaxy::mods::apply_pending_updates(mods);
    ok &= expect(fs::is_regular_file(pack / "updated.txt") && !fs::exists(mods / "packs" / ".update-test-pack"),
                 "a waiting pack update is placed at start");

    // Removing the pack takes every member; its saves stay.
    fs::create_directories(plan.save_folder, ec);
    std::string removed;
    ok &= expect(galaxy::mods::remove_pack(mods, "test-pack", &removed) && !fs::exists(pack), "the pack removed");
    ok &= expect(fs::is_directory(plan.save_folder), "the pack's saves stay");
    ok &= expect(!galaxy::mods::remove_pack(mods, "../test-pack", &removed), "only a pack by its id");
    fs::remove_all(root, ec);
    return ok;
}


// Mod Profiles: a profile keeps which mods are on, their order and choices, never the answers; applying one turns its
// mods on in its order and every other off with its choices kept; the player's own list is kept as profile 0; the
// list that matches a profile names it, every mod off is Vanilla.
// A profile saved while the game's own libraries were written in one (drop 14 and 15: LumaKit) still names the list
// it holds: the libraries, on whatever a list says, are left out of the comparison with their order lines (MODQA-006).
bool profile_with_a_shipped_library() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_profile_shipped");
    std::error_code ec;
    fs::remove_all(root, ec);
    write(root / "mods" / "Alpha" / "StageData" / "AlphaGalaxy" / "AlphaGalaxyScenario.arc", "a");
    write(root / "mods" / "Beta" / "StageData" / "BetaGalaxy" / "BetaGalaxyScenario.arc", "b");
    write(root / "mods.ini", "[Alpha]\nenabled=1\norder=1\n[Beta]\nenabled=0\norder=2\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    write(root / "mods" / ".profiles" / "1.ini",
          "; Nebula mod profile: the mods on, in their order (1 is the top and wins), with their choices.\n"
          "[lumakit]\nenabled=1\norder=1\n[Alpha]\nenabled=1\norder=2\n");
    const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    galaxy::mods::set_shipped_mods({"lumakit"});
    ok &= expect(galaxy::mods::matching_mod_profile(mods) == std::optional<unsigned>(1u),
                 "a profile that lists the game's own library names the list without it");
    galaxy::mods::set_shipped_mods({});
    ok &= expect(!galaxy::mods::matching_mod_profile(mods), "a mod of the player's in a profile is no library of the game's");
    fs::remove_all(root, ec);
    return ok;
}

bool mod_profiles_test() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_profiles");
    std::error_code ec;
    fs::remove_all(root, ec);
    // Alpha has code and asks for a permission: the player answered both.
    write(root / "mods" / "alpha" / "luma.json",
          R"({"format":"1.0","id":"alpha","name":"Alpha","version":"1.0.0","game":{"id":"RMG"},"layers":[{"name":"layer"}],"code":{"platforms":[")" +
              std::string(galaxy::luma::plugin_target()) +
              R"("]},"permissions":[{"name":"net.internet","why":"Uploads times.","hosts":["api.example.org"]}]})");
    write(root / "mods" / "alpha" / fs::path(galaxy::luma::code_entry(galaxy::luma::plugin_target())), "code");
    write(root / "mods" / "alpha" / "layer" / "files" / "a.txt", "a");
    write(root / "mods" / "Beta" / "StageData" / "BetaGalaxy" / "BetaGalaxyScenario.arc", "b");
    write(root / "mods" / "Gamma" / "StageData" / "GammaGalaxy" / "GammaGalaxyScenario.arc", "c");
    write(root / "mods.ini", "[alpha]\nenabled=1\norder=1\n[Beta]\nenabled=1\norder=2\ntext=game\n"
                             "[Gamma]\nenabled=0\norder=3\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    const auto read_file = [](const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    };
    const auto ids_on = [](const std::vector<galaxy::mods::ModInfo>& mods) {
        std::string ids;
        for (const galaxy::mods::ModInfo& mod : mods) {
            if (mod.enabled) ids += mod.id + ' ';
        }
        return ids;
    };
    std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const auto alpha = std::find_if(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& m) { return m.id == "alpha"; });
    ok &= expect(alpha != mods.end() && !alpha->code_token.empty(), "a mod with code");
    if (alpha == mods.end()) return false;
    {
        // The scans keep a code hash for the process (A-37), not past a change: the same size written again is new code.
        const fs::path code = root / "mods" / "alpha" / fs::path(galaxy::luma::code_entry(galaxy::luma::plugin_target()));
        const auto token = [] {
            for (const galaxy::mods::ModInfo& mod : galaxy::mods::scan_mods()) {
                if (mod.id == "alpha") return mod.code_token;
            }
            return std::string();
        };
        const fs::file_time_type was = fs::last_write_time(code, ec);
        ok &= expect(token() == alpha->code_token, "scanned again, the same code");
        write(code, "kode");
        fs::last_write_time(code, was + std::chrono::seconds(2), ec);
        const std::string changed = token();
        ok &= expect(!changed.empty() && changed != alpha->code_token, "written again at the same size, new code");
        write(code, "code");
        fs::last_write_time(code, was + std::chrono::seconds(4), ec);
        ok &= expect(token() == alpha->code_token, "and back, the code it was");
    }
    galaxy::mods::record_code_answer(*alpha, true);
    galaxy::mods::record_answer(*alpha, "net.internet", true);
    ok &= expect(galaxy::mods::save_mod_settings(mods), "its answers saved");
    const std::string code_answer = "code_ok=" + alpha->code_token + "\n";
    const std::string net_answer = "permission.net.internet=yes " + galaxy::mods::permission_digest({"net.internet", "", {"api.example.org"}}) + "\n";
    const auto keeps_answers = [&](const std::string& ini) {
        return ini.find(code_answer) != std::string::npos && ini.find(net_answer) != std::string::npos;
    };
    ok &= expect(keeps_answers(read_file(root / "mods.ini")), "both are in mods.ini");
    mods = galaxy::mods::scan_mods();
    ok &= expect(galaxy::mods::mod_profiles().empty() && !galaxy::mods::matching_mod_profile(mods), "no profile at first");
    const unsigned first = galaxy::mods::save_mod_profile(mods);
    ok &= expect(first == 1u && galaxy::mods::matching_mod_profile(mods) == std::optional<unsigned>(1u),
                 "the list saved as profile 1, which it now matches");
    const std::string text = read_file(root / "mods" / ".profiles" / "1.ini");
    ok &= expect(text.find("[alpha]") != std::string::npos && text.find("[Beta]") != std::string::npos &&
                     text.find("text=game") != std::string::npos && text.find("[Gamma]") == std::string::npos &&
                     text.find("code_ok") == std::string::npos && text.find("permission.") == std::string::npos,
                 "a profile holds the mods on and their choices, no answers");
    ok &= expect(std::none_of(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& m) { return m.id == ".profiles"; }),
                 "the profiles' folder is not a mod");
    // Vanilla: every mod off, every answer and choice kept; the own list kept first. Delta, a .luma installed since, has
    // no line in mods.ini and is on by default: Vanilla turns it off too.
    write(root / "mods" / "Delta" / "luma.json",
          R"({"format":"1.0","id":"Delta","name":"D","version":"1.0.0","summary":"S","authors":["A"],"game":{"id":"RMG"},)"
          R"("layers":[{"name":"base"}]})");
    fs::create_directories(root / "mods" / "Delta" / "layers" / "base", ec);
    {
        const std::vector<galaxy::mods::ModInfo> seen = galaxy::mods::scan_mods();
        ok &= expect(ids_on(seen).find("Delta") != std::string::npos, "a .luma with no line in mods.ini is on");
    }
    {
        galaxy::mods::ModSettings next = settings_now();
        const std::string before = whole_file(root / "mods.ini");
        ok &= expect(galaxy::mods::take_profile(next, galaxy::mods::kVanilla) &&
                         galaxy::mods::profile_of(next) == std::optional<unsigned>(galaxy::mods::kVanilla) && !next.own_list.empty(),
                     "Vanilla taken in the draft, the own list kept with it");
        ok &= expect(whole_file(root / "mods.ini") == before && galaxy::mods::mod_profiles() == std::vector<unsigned>{1u},
                     "no file is written by it");
        ok &= expect(galaxy::mods::take_profile(next, galaxy::mods::kOwnList) &&
                         galaxy::mods::mod_settings_text(next.list).find("[alpha]\nenabled=1") != std::string::npos,
                     "and the own list is there to go back to before anything was applied");
        ok &= expect(galaxy::mods::take_profile(next, galaxy::mods::kVanilla) && write_settings(next), "Vanilla applied");
    }
    mods = galaxy::mods::scan_mods();
    const std::string vanilla_ini = read_file(root / "mods.ini");
    ok &= expect(ids_on(mods).empty() && galaxy::mods::matching_mod_profile(mods) == std::optional<unsigned>(galaxy::mods::kVanilla),
                 "Vanilla: every mod off");
    ok &= expect(keeps_answers(vanilla_ini) && vanilla_ini.find("text=game") != std::string::npos,
                 "Vanilla keeps the answers and the choices");
    ok &= expect(galaxy::mods::mod_profiles() == std::vector<unsigned>{galaxy::mods::kOwnList, 1u}, "the own list kept as profile 0");
    // A profile of Gamma alone, then profile 1 again: its mods on in its order, the rest off.
    for (galaxy::mods::ModInfo& mod : mods) mod.enabled = mod.id == "Gamma";
    ok &= expect(galaxy::mods::save_mod_profile(mods) == 2u, "a second profile");
    ok &= expect(take_and_write(1u), "profile 1 applied");
    mods = galaxy::mods::scan_mods();
    ok &= expect(ids_on(mods) == "alpha Beta " && galaxy::mods::matching_mod_profile(mods) == std::optional<unsigned>(1u),
                 "profile 1's mods on in its order");
    // The list in force is profile 1: with that file held it could be taken for the player's own and written over it.
    {
        galaxy::mods::ModSettings next = settings_now();
        const std::string own = next.own_list;
        galaxy::test::Held held(root / "mods" / ".profiles" / "1.ini");
        ok &= expect(held.ok(), "profile 1 is held");
        ok &= expect(!galaxy::mods::take_profile(next, galaxy::mods::kVanilla) && next.own_list == own,
                     "a held profile keeps the player's own list");
    }
    const std::string applied = read_file(root / "mods.ini");
    ok &= expect(keeps_answers(applied),
                 "applying a profile keeps every answer");
    ok &= expect(take_and_write(2u) && ids_on(galaxy::mods::scan_mods()) == "Gamma ", "profile 2: Gamma alone");
    ok &= expect(!take_and_write(9u), "a profile that is not there changes nothing");
    ok &= expect(ids_on(galaxy::mods::scan_mods()) == "Gamma ", "still Gamma alone");
    ok &= expect(galaxy::mods::delete_mod_profile(2u) && galaxy::mods::mod_profiles() == std::vector<unsigned>{galaxy::mods::kOwnList, 1u},
                 "a profile deleted");
    ok &= expect(galaxy::mods::save_mod_profile(galaxy::mods::scan_mods()) == 2u, "its number is free again");
    fs::remove_all(root, ec);
    return ok;
}

// Official Dev Mode's mandatory mods: first and on whatever the player's list says, never written to it; the player's mod
// of the same folder name off for the session with its own choice kept; neither changed by set_mod_enabled; each a dev
// mod (its code and permissions allowed). And the session's folder for the mods' own saves.
bool dev_mode_mandatory() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_mandatory");
    std::error_code ec;
    fs::remove_all(root, ec);
    write(root / "mods" / "Alpha" / "StageData" / "AlphaGalaxy" / "AlphaGalaxyScenario.arc", "a");
    write(root / "mods" / "kit" / "StageData" / "KitGalaxy" / "KitGalaxyScenario.arc", "player");
    write(root / "session" / "kit" / "StageData" / "KitGalaxy" / "KitGalaxyScenario.arc", "session");
    write(root / "mods.ini", "[Alpha]\nenabled=1\norder=1\n[kit]\nenabled=1\norder=2\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    galaxy::mods::set_mandatory_mods({root / "session" / "kit"});
    std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
    const auto index_of = [&mods](bool mandatory) {
        for (std::size_t i = 0; i < mods.size(); ++i) {
            if (mods[i].id == "kit" && mods[i].mandatory == mandatory) return i;
        }
        return mods.size();
    };
    ok &= expect(mods.size() == 3u && mods[0].mandatory && mods[0].enabled && mods[0].path == root / "session" / "kit",
                 "the mandatory mod is first and on, from the session's folder");
    const std::size_t player = index_of(false);
    ok &= expect(player < mods.size() && mods[player].shadowed && !mods[player].enabled && mods[player].saved_enabled,
                 "the player's mod of its name is off for the session, its choice kept");
    ok &= expect(galaxy::mods::mandatory_mod("kit") && !galaxy::mods::mandatory_mod("Alpha") && galaxy::mods::dev_mod("kit"),
                 "a mandatory mod counts as a dev mod");
    galaxy::mods::set_mod_enabled(mods, 0, false);
    ok &= expect(mods[0].mandatory && mods[0].enabled, "a mandatory mod cannot be turned off");
    galaxy::mods::set_mod_enabled(mods, index_of(false), true);
    ok &= expect(index_of(false) < mods.size() && !mods[index_of(false)].enabled, "the mod it stands in for cannot be turned on");
    ok &= expect(galaxy::mods::save_mod_settings(mods), "the choices are written");
    std::ifstream in(root / "mods.ini", std::ios::binary);
    const std::string ini{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    in.close();
    const std::size_t first = ini.find("[kit]");
    ok &= expect(first != std::string::npos && ini.find("[kit]", first + 1) == std::string::npos &&
                     ini.find("enabled=1", first) == first + 6u && ini.find("session") == std::string::npos,
                 "the player's own kit is written once, still on; the mandatory one not at all");
    galaxy::mods::set_mandatory_mods({});
    mods = galaxy::mods::scan_mods();
    ok &= expect(mods.size() == 2u && std::all_of(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& m) { return m.enabled && !m.shadowed; }),
                 "without the session the player's kit is on again");
    // The mods' own saves: the session's folder in place of <mods>/.saves.
    const galaxy::assets::AssetStore store;
    galaxy::mods::set_mod_saves_folder(root / "dev" / "mod-saves");
    galaxy::mods::ModPlan plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", galaxy::mods::scan_mods());
    ok &= expect(plan.save_folder.parent_path() == root / "dev" / "mod-saves", "a dev session's mod saves stay in its folder");
    galaxy::mods::set_mod_saves_folder({});
    plan = galaxy::mods::plan_mod_changes(store, "RMGE01", "UsEnglish", galaxy::mods::scan_mods());
    ok &= expect(plan.save_folder.parent_path() == root / "mods" / ".saves", "and the player's beside the mods");
    fs::remove_all(root, ec);
    return ok;
}


// mods 1.2's session_hash and the Mods page's STACK pill: FNV-1a 64 of the version and each mod, its top 32 bits.
bool stack_fingerprints() {
    using galaxy::mods::ModInfo;
    using galaxy::mods::stack_fingerprint;
    const auto mod = [](const char* id, const char* version, bool enabled) {
        ModInfo m;
        m.id = id;
        m.enabled = enabled;
        if (version != nullptr) {
            auto luma = std::make_shared<galaxy::luma::Manifest>();
            luma->version = version;
            m.luma = luma;
        }
        return m;
    };
    const std::vector<ModInfo> list = {mod("a", "1.0.0", true), mod("b", nullptr, false)};
    // The same sum, spelled out: the version, then "\na@1.0.0:1\nb@:0".
    std::uint64_t hash = 0xCBF29CE484222325ull;
    for (const char c : std::string(NEBULA_VERSION) + "\na@1.0.0:1\nb@:0") {
        hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001B3ull;
    }
    char want[16];
    std::snprintf(want, sizeof(want), "%04X-%04X", static_cast<unsigned>(hash >> 48u), static_cast<unsigned>((hash >> 32u) & 0xFFFFu));
    const std::string text = stack_fingerprint(list);
    bool ok = true;
    ok = expect(text.size() == 14u && text.compare(0, 5, "LUMA-") == 0 && text.substr(5) == want,
                "the fingerprint is LUMA- and the top 32 bits of the sum, upper-case hex") && ok;
    ok = expect(stack_fingerprint(list) == text, "the same list gives the same fingerprint") && ok;
    ok = expect(stack_fingerprint({mod("a", "1.0.0", true), mod("b", nullptr, true)}) != text, "a mod turned on changes it") && ok;
    ok = expect(stack_fingerprint({mod("b", nullptr, false), mod("a", "1.0.0", true)}) != text, "another order changes it") && ok;
    ok = expect(stack_fingerprint({mod("a", "1.0.1", true), mod("b", nullptr, false)}) != text, "another version changes it") && ok;
    return ok;
}

// D-34: a file that begins as a stream of a compression the archive library was built without had it start that compression's own program
// (bzip2 -d and the like), found beside the game, in the current folder or on PATH. This program stands in for all six: started under one
// of their names it leaves a mark. The mark must never be there, whatever asks about the file.
constexpr const char* kStandInMark = "NEBULA_TEST_STAND_IN_MARK";
constexpr std::pair<const char*, std::string_view> kStreams[] = {
    {"bzip2", "BZh91AY&SY"},
    {"lrzip", {"LRZI\0\6", 6u}},
    {"lzop", {"\x89LZO\0\r\n\x1a\n", 9u}},
    {"grzip", {"GRZipII\0\2\4:)", 12u}},
    {"lz4", {"\x04\x22\x4d\x18\x64\x40\xa7", 7u}},
    {"zstd", "\x28\xb5\x2f\xfd"},
};

std::string environment(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t size = 0;
    const std::string text = _dupenv_s(&value, &size, name) == 0 && value != nullptr ? value : "";
    std::free(value);
    return text;
#else
    const char* const value = std::getenv(name);
    return value != nullptr ? value : "";
#endif
}

void set_environment(const char* name, const std::string& value) {
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

// What a stand-in does: the mark, and the stream's end.
bool stand_in(const char* self) {
    const std::string name = fs::path(self).stem().string();
    const std::string mark = environment(kStandInMark);
    for (const auto& [program, magic] : kStreams) {
        if (mark.empty() || name != program) continue;
        std::ofstream(mark, std::ios::app) << name << "\n";
        return true;
    }
    return false;
}

bool no_program_is_started(const char* self) {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_no_program");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "programs");
    fs::create_directories(root / "mods");
#if defined(_WIN32)
    const char* const ending = ".exe";
    const char* const between = ";";
#else
    const char* const ending = "";
    const char* const between = ":";
#endif
    for (const auto& [program, magic] : kStreams) {
        ok &= expect(fs::copy_file(fs::absolute(self), root / "programs" / (std::string(program) + ending), ec), "a stand-in placed");
    }
    const fs::path mark = root / "started.txt";
    const std::string path = environment("PATH");
    set_environment(kStandInMark, mark.string());
    set_environment("PATH", (root / "programs").string() + between + path);
    // The stand-ins are found by name and leave their mark: without this, no mark below would prove nothing.
    (void)std::system("bzip2 -d");
    ok &= expect(fs::exists(mark), "the stand-ins can be started by name");
    fs::remove(mark, ec);
    for (const auto& [program, magic] : kStreams) {
        for (const char* end : {".zip", ".luma"}) {
            const fs::path file = root / (std::string("holiday-") + program + end);
            write(file, std::string(magic) + std::string(8192u, 'x'));
            const std::string what = std::string(program) + end;
            ok &= expect(!galaxy::mods::is_mod_archive(file), (what + ": not an archive").c_str());
            (void)galaxy::mods::peek_import(file, root / "mods");
            ok &= expect(!galaxy::mods::import_mod(file, root / "mods").ok, (what + ": not imported").c_str());
            ok &= expect(!fs::exists(mark), (what + ": no program was started").c_str());
            fs::remove(mark, ec);
        }
    }
    set_environment("PATH", path);
    // Only zip, 7z and rar are read (mod_archive_formats.h, D-33): the same mod as a tar, plain or in a compression libarchive
    // can write, is neither an archive nor imported, and its zip is both (so the refusals are the format's, not the content's).
    const auto pack = [&](const char* name, int (*format)(archive*), int (*filter)(archive*)) {
        archive* w = archive_write_new();
        const bool can = format(w) == ARCHIVE_OK && filter(w) == ARCHIVE_OK &&
                         archive_write_open_filename(w, (root / name).string().c_str()) == ARCHIVE_OK;
        archive_entry* e = archive_entry_new();
        archive_entry_set_pathname(e, "riivolution/a.xml");
        const std::string text = "<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>";
        archive_entry_set_size(e, static_cast<la_int64_t>(text.size()));
        archive_entry_set_filetype(e, AE_IFREG);
        archive_entry_set_perm(e, 0644);
        archive_write_header(w, e);
        archive_write_data(w, text.data(), text.size());
        archive_entry_free(e);
        archive_write_close(w);
        archive_write_free(w);
        ok &= expect(can, (std::string(name) + ": written").c_str());
    };
    // The pointer type said: clang with libstdc++ deduces std::pair{name, function} as holding a function type.
    using Filter = std::pair<const char*, int (*)(archive*)>;
    for (const auto& [name, filter] : {Filter{"plain.tar", archive_write_add_filter_none},
                                       Filter{"packed.tar.gz", archive_write_add_filter_gzip},
                                       Filter{"packed.tar.xz", archive_write_add_filter_xz}}) {
        pack(name, archive_write_set_format_pax_restricted, filter);
        ok &= expect(!galaxy::mods::is_mod_archive(root / name), (std::string(name) + ": not an archive Nebula reads").c_str());
        const galaxy::mods::ImportResult refused = galaxy::mods::import_mod(root / name, root / "mods");
        ok &= expect(!refused.ok && refused.message.starts_with("NOT AN ARCHIVE NEBULA READS (ZIP, 7Z OR RAR)"),
                     (std::string(name) + ": refused: " + refused.message).c_str());
    }
    pack("same.zip", archive_write_set_format_zip, archive_write_add_filter_none);
    const galaxy::mods::ImportResult imported = galaxy::mods::import_mod(root / "same.zip", root / "mods");
    ok &= expect(galaxy::mods::is_mod_archive(root / "same.zip") && imported.ok && imported.files == 1u,
                 ("the same mod as a zip imported: " + imported.message).c_str());
    fs::remove_all(root, ec);
    return ok;
}

namespace {
// "Could not be read now" is not "empty": each of the mod files held as another program holds it (a virus scan, a backup), a
// folder missed by a listing, and the player's choices, answers and list after. Rows 884, 911, 962 and 963.

// The blocklist, read once a process: run before any scan.
bool a_held_blocklist_is_read_again() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_held_blocklist");
    std::error_code ec;
    fs::remove_all(root, ec);
    write(root / "mods" / "Barred" / "StageData" / "a.arc", "b");
    write(root / "mods-blocked.txt", "Barred\n");
    galaxy::mods::set_mods_folder(root / "mods", root / "mods.ini", "RMGE01");
    {
        galaxy::test::Held held(root / "mods-blocked.txt");
        ok &= expect(held.ok(), "the blocklist is held");
        (void)galaxy::mods::blocked_mods();
    }
    ok &= expect(galaxy::mods::mod_blocked("Barred"), "a blocklist held at its first read is read again, not taken as empty");
    fs::remove_all(root, ec);
    return ok;
}

bool held_files_keep_the_choices() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_held");
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path alpha_file = root / "mods" / "alpha" / "luma.json";
    write(alpha_file,
          R"({"format":"1.0","id":"alpha","name":"Alpha","version":"1.0.0","game":{"id":"RMG"},"pre_standard":{"save":{"mode":"own","player_can_change":true}},)"
          R"("options":[{"key":"hat","name":"Hat","kind":"choice","values":["red","blue"],"default":"red"},{"key":"say","name":"Say","kind":"text"},)"
          R"({"key":"count","name":"Count","kind":"number","min":1,"max":9,"default":1}],"layers":[{"name":"layer"}],"code":{"platforms":[")" +
              std::string(galaxy::luma::plugin_target()) + R"("]}})");
    write(root / "mods" / "alpha" / fs::path(galaxy::luma::code_entry(galaxy::luma::plugin_target())), "code");
    write(root / "mods" / "alpha" / "layer" / "files" / "a.txt", "a");
    write(root / "mods" / "Beta" / "StageData" / "BetaGalaxy" / "BetaGalaxyScenario.arc", "b");
    write(root / "mods" / "Gamma" / "StageData" / "GammaGalaxy" / "GammaGalaxyScenario.arc", "c");
    const fs::path ini = root / "mods.ini";
    write(ini, "[alpha]\nenabled=1\norder=1\n[Beta]\nenabled=1\norder=2\n[Gamma]\nenabled=0\norder=3\n");
    galaxy::mods::set_mods_folder(root / "mods", ini, "RMGE01");
    const auto find = [](std::vector<galaxy::mods::ModInfo>& list, std::string_view id) -> galaxy::mods::ModInfo* {
        for (galaxy::mods::ModInfo& mod : list) {
            if (mod.id == id) return &mod;
        }
        return nullptr;
    };
    const auto has = [&ini](std::string_view line) { return whole_file(ini).find(std::string(line) + '\n') != std::string::npos; };

    // The player's choices, typed text, save choice and answer about Alpha's code, made and written.
    {
        galaxy::mods::ModSettings next = settings_now();
        galaxy::mods::ModInfo* const alpha = find(next.list, "alpha");
        if (!expect(alpha != nullptr && alpha->options.size() == 4u && !alpha->code_token.empty(), "Alpha, its three options and its saves"))
            return false;
        alpha->options[0].selected = 2u;
        alpha->options[1].text = "hello";
        alpha->options[2].text = "5";
        alpha->options[3].selected = 2u;
        galaxy::mods::record_code_answer(*alpha, true);
        ok &= expect(write_settings(next), "the choices written");
    }
    const char* const choices[] = {"choice.hat=blue", "text.say=hello", "choice.count=5", "choice.nebula-saves=normal"};
    for (const char* line : choices) ok &= expect(has(line), line);

    // 884: Alpha's description held at a start, and another mod turned off.
    {
        galaxy::test::Held held(alpha_file);
        ok &= expect(held.ok(), "luma.json is held");
        galaxy::mods::ModSettings next = settings_now();
        galaxy::mods::ModInfo* const beta = find(next.list, "Beta");
        if (!expect(beta != nullptr && find(next.list, "alpha") != nullptr, "both listed")) return false;
        beta->enabled = false;
        ok &= expect(write_settings(next), "another mod's change written");
    }
    for (const char* line : choices) ok &= expect(has(line), "884: Alpha's choice kept while its description could not be read");
    ok &= expect(whole_file(ini).find("code_ok=") != std::string::npos, "884: and the answer about its code");
    {
        std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
        const galaxy::mods::ModInfo* const alpha = find(mods, "alpha");
        ok &= expect(alpha != nullptr && alpha->options.size() == 4u && alpha->options[0].selected == 2u && alpha->options[1].text == "hello" &&
                         alpha->options[2].text == "5" && alpha->options[3].selected == 2u && alpha->code_allowed,
                     "884: read again, every choice is as the player left it");
    }

    // 911: mods.ini itself held at the start. The list is not the player's: no mod comes on from it, and it is never written over
    // the file, not even after the file is free again.
    {
        const std::string before = whole_file(ini);
        galaxy::mods::ModSettings next;
        {
            galaxy::test::Held held(ini);
            ok &= expect(held.ok(), "mods.ini is held");
            next = settings_now();
            ok &= expect(!next.list.empty() && std::none_of(next.list.begin(), next.list.end(), [](const auto& m) { return m.enabled; }),
                         "911: with the list unread, no mod is on");
        }
        galaxy::mods::ModInfo* const gamma = find(next.list, "Gamma");
        if (gamma != nullptr) gamma->enabled = true;
        ok &= expect(!write_settings(next), "911: a list made without the player's choices is not written");
        ok &= expect(!galaxy::mods::save_mod_settings(next.list), "911: nor saved");
        ok &= expect(!galaxy::mods::take_profile(next, galaxy::mods::kVanilla) || !write_settings(next), "911: nor as a profile");
        ok &= expect(whole_file(ini) == before, "911: the file is as it was");
        std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
        const galaxy::mods::ModInfo* const alpha = find(mods, "alpha");
        ok &= expect(alpha != nullptr && alpha->enabled && alpha->options[0].selected == 2u, "911: read again, everything is back");
    }

    // 962: a listing that misses a mod's folder (a virus scan, a slow drive), and a change saved.
    {
        galaxy::mods::ModSettings next = settings_now();
        galaxy::mods::ModInfo* const gamma = find(next.list, "Gamma");
        if (gamma != nullptr) gamma->enabled = false;
        ok &= expect(write_settings(next), "Gamma off");
        fs::rename(root / "mods" / "alpha", root / "away", ec);
        ok &= expect(!ec, "Alpha's folder missing for one listing");
        next = settings_now();
        galaxy::mods::ModInfo* const beta = find(next.list, "Beta");
        if (beta != nullptr) beta->enabled = true;
        ok &= expect(find(next.list, "alpha") == nullptr && write_settings(next), "a change saved without it");
        for (const char* line : choices) ok &= expect(has(line), "962: the missed mod's choices are still in the file");
        ok &= expect(whole_file(ini).find("code_ok=") != std::string::npos, "962: and its answer");
        next.list = galaxy::mods::scan_mods();
        ok &= expect(galaxy::mods::save_mod_settings(next.list), "saved the other way too");
        for (const char* line : choices) ok &= expect(has(line), "962: save_mod_settings keeps them as well");
        fs::rename(root / "away", root / "mods" / "alpha", ec);
        std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods();
        const galaxy::mods::ModInfo* const alpha = find(mods, "alpha");
        const galaxy::mods::ModInfo* const gamma_now = find(mods, "Gamma");
        ok &= expect(alpha != nullptr && alpha->enabled && alpha->options[1].text == "hello", "962: found again, as it was");
        ok &= expect(gamma_now != nullptr && !gamma_now->enabled, "962: and the others as the player left them");
    }

    // 963: a profile chosen while its file is held.
    {
        const fs::path profile = root / "mods" / ".profiles" / "1.ini";
        write(profile, "[Gamma]\nenabled=1\norder=1\n");
        galaxy::mods::ModSettings next = settings_now();
        const std::string before = galaxy::mods::mod_settings_text(next.list);
        {
            galaxy::test::Held held(profile);
            ok &= expect(held.ok(), "the profile is held");
            ok &= expect(!galaxy::mods::take_profile(next, 1u), "963: a profile that cannot be read is not taken");
        }
        ok &= expect(galaxy::mods::mod_settings_text(next.list) == before, "963: and nothing changes");
        ok &= expect(galaxy::mods::take_profile(next, 1u) && find(next.list, "Gamma")->enabled, "963: free again, it is taken");
    }
    fs::remove_all(root, ec);
    return ok;
}

}  // namespace

// mods 1.4's set_option_choices: the given list stands for the manifest's at a scan and in a list already read, a kept
// choice it lacks stays and is marked, Off stays where the manifest has it, and forgetting drops the list.
bool given_choices_stand_in() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_given");
    std::error_code ec;
    fs::remove_all(root, ec);
    write(root / "mods" / "given" / "luma.json",
          R"({"format":"1.0","id":"given","name":"Given","version":"1.0.0","game":{"id":"RMG"},)"
          R"("options":[{"key":"track","name":"Track","kind":"choice","values":["a","b"],"value_names":{"a":"First","b":"Second"},"default":"b"},)"
          R"({"key":"extra","name":"Extra","kind":"choice","values":["off","x"],"value_names":{"off":"Off","x":"X"},"default":"off"}]})");
    const fs::path ini = root / "mods.ini";
    write(ini, "[given]\nenabled=1\norder=1\nchoice.track=a\n");
    galaxy::mods::set_mods_folder(root / "mods", ini, "RMGE01");
    std::vector<galaxy::mods::ModInfo> list = settings_now().list;
    if (!expect(list.size() == 1u && list[0].options.size() == 2u, "the mod and its two options")) return false;
    ok &= expect(list[0].options[0].choice_ids == std::vector<std::string>{"a", "b"} && list[0].options[0].selected == 1u &&
                     list[0].options[0].gone == 0u, "the manifest's choices before any are given");

    const std::uint64_t before = galaxy::mods::given_choices_count();
    ok &= expect(galaxy::mods::set_given_choices("given", "track", {{"c", "Third"}, {"d", "Fourth"}}), "a list given and written");
    ok &= expect(galaxy::mods::set_given_choices("given", "extra", {{"y", "Why"}}), "a second list given");
    ok &= expect(galaxy::mods::given_choices_count() == before + 2u, "each change is counted");
    ok &= expect(galaxy::mods::set_given_choices("given", "extra", {{"y", "Why"}}) &&
                     galaxy::mods::given_choices_count() == before + 2u, "the same list again is no change");

    galaxy::mods::apply_given_choices(list[0]);
    const galaxy::mods::ModOption& track = list[0].options[0];
    ok &= expect(track.choice_ids == std::vector<std::string>{"c", "d", "a"} && track.choices.back() == "First" &&
                     track.selected == 3u && track.gone == 3u, "a list already read keeps the vanished choice, marked");
    ok &= expect(list[0].options[1].choice_ids == std::vector<std::string>{"y"} && list[0].options[1].selected == 0u &&
                     !list[0].options[1].must_choose, "Off stays for an option whose manifest has it");

    list = settings_now().list;
    ok &= expect(list[0].options[0].choice_ids == std::vector<std::string>{"c", "d", "a"} && list[0].options[0].selected == 3u &&
                     list[0].options[0].gone == 3u, "a scan reads the given list and keeps the vanished choice");
    ok &= expect(galaxy::mods::mod_option_value(list[0], "track") == std::optional<std::string>("a"), "its value is still read");
    ok &= expect(galaxy::mods::set_mod_option(list[0], "track", "d") && list[0].options[0].selected == 2u, "a new id is taken");
    ok &= expect(galaxy::mods::set_mod_option(list[0], "track", "zz") && list[0].options[0].selected == 1u,
                 "an id the list lacks reads the first where the option has no Off");

    galaxy::mods::forget_given_choices("given");
    ok &= expect(galaxy::mods::given_choices("given", "track").empty() && galaxy::mods::given_choices("given", "extra").empty(),
                 "forgotten");
    list = settings_now().list;
    ok &= expect(list[0].options[0].choice_ids == std::vector<std::string>{"a", "b"}, "the manifest's again");
    fs::remove_all(root, ec);
    return ok;
}

// mods.install 1.1's proposed list: its text, what it changes, the player's own list kept and brought back at the start
// after the next, and not overwritten by a second proposal over an earlier one.
bool proposed_stack() {
    bool ok = true;
    const fs::path root = galaxy::test_temp_path("nebula_mods_stack");
    std::error_code ec;
    fs::remove_all(root, ec);
    for (const char* id : {"one", "two", "three"}) {
        write(root / "mods" / id / "luma.json",
              std::string(R"({"format":"1.0","id":")") + id + R"(","name":")" + id + R"(","version":"1.0.0","game":{"id":"RMG"}})");
    }
    const fs::path ini = root / "mods.ini";
    write(ini, "[one]\nenabled=1\norder=1\n[two]\nenabled=1\norder=2\n[three]\nenabled=0\norder=3\n");
    galaxy::mods::set_mods_folder(root / "mods", ini, "RMGE01");
    const auto state = [] {
        std::string out;
        for (const galaxy::mods::ModInfo& mod : galaxy::mods::scan_mods()) out += (mod.enabled ? "+" : "-") + mod.id + " ";
        return out;
    };
    using galaxy::mods::parse_stack;
    for (const char* bad : {"", "one", "+one\n+one", "+one\n-one", "*one", "+", "+a\tb"}) {
        ok &= expect(!parse_stack(bad), "stack: a text of another form is refused");
    }
    std::string long_list;
    for (int i = 0; i < 257; ++i) long_list += "+m" + std::to_string(i) + "\n";
    ok &= expect(!parse_stack(long_list), "stack: 257 lines are refused");
    {
        const std::string good[] = {"+one\n+two\n-three", "+three\r\n\n+one\n+gone\n", long_list.substr(0, long_list.size() - 6u)};
        galaxy::tests::Damage damage(4203u);
        bool within = true;
        unsigned read = 0u;
        for (int i = 0; i < 20000; ++i) {
            const auto list = parse_stack(damage.of(good));
            if (!list) continue;
            ++read;
            std::set<std::string> ids;
            for (const auto& entry : *list) {
                within &= !entry.id.empty() && entry.id.size() <= 67u && ids.insert(entry.id).second &&
                          std::all_of(entry.id.begin(), entry.id.end(), [](unsigned char c) { return c >= 0x20u && c != 0x7Fu; });
            }
            within &= !list->empty() && list->size() <= galaxy::mods::kStackEntriesMost;
        }
        ok &= expect(within, "stack: a damaged list is refused or within the limits");
        ok &= expect(read > 100u && read < 20000u, "stack: some damaged lists still read, some do not");
    }
    const auto entries = parse_stack("+three\r\n\n+one\n+gone\n");
    ok &= expect(entries && entries->size() == 3u, "stack: lines, blanks passed over");
    if (!entries) return false;

    std::vector<galaxy::mods::ModInfo> now = galaxy::mods::scan_mods();
    ok &= expect(state() == "+one +two -three ", "stack: the list before");
    const galaxy::mods::StackPlan plan = galaxy::mods::plan_stack(now, *entries);
    using Kind = galaxy::mods::StackChange::Kind;
    const auto has = [&plan](Kind kind, std::string_view id) {
        return std::any_of(plan.changes.begin(), plan.changes.end(), [&](const auto& c) { return c.kind == kind && c.id == id; });
    };
    ok &= expect(plan.changes.size() == 3u && has(Kind::kOn, "three") && has(Kind::kOff, "two") && has(Kind::kMissing, "gone"),
                 "stack: one on, one off, one the player lacks");
    ok &= expect(plan.changes_anything(), "stack: something changes");
    const auto same = parse_stack("+one\n+two\n-three");
    ok &= expect(!galaxy::mods::plan_stack(now, *same).changes_anything(), "stack: the list as it is changes nothing");
    const auto moved = parse_stack("+two\n+one");
    const galaxy::mods::StackPlan swap = galaxy::mods::plan_stack(now, *moved);
    ok &= expect(swap.changes.size() == 1u && swap.changes[0].kind == Kind::kMove && swap.changes[0].id == "two",
                 "stack: a swap is one move");
    // Official Dev Mode's mods are kept on: a proposal neither turns one off nor calls it missing.
    std::vector<galaxy::mods::ModInfo> dev = now;
    dev[0].mandatory = true;
    for (const char* text : {"+two", "-one\n+two"}) {
        const galaxy::mods::StackPlan kept = galaxy::mods::plan_stack(dev, *parse_stack(text));
        ok &= expect(kept.changes.empty() && kept.list.size() == 3u &&
                         std::any_of(kept.list.begin(), kept.list.end(), [](const auto& m) { return m.id == "one" && m.enabled; }),
                     "stack: a mod kept on stays on");
    }

    // Applied with the restore asked: the start after it plays the proposal, the one after that the player's list.
    ok &= expect(galaxy::mods::apply_stack(plan, now, true), "stack: written");
    ok &= expect(state() == "+three +one -two ", "stack: the proposal is the list");
    ok &= expect(!galaxy::mods::restore_own_stack() && state() == "+three +one -two ", "stack: the first start plays it");
    ok &= expect(galaxy::mods::restore_own_stack() && state() == "+one +two -three ", "stack: the next brings the own list back");
    ok &= expect(!galaxy::mods::restore_own_stack(), "stack: once");

    // Without a restore, then a second proposal over it: the own list kept is still the player's.
    now = galaxy::mods::scan_mods();
    ok &= expect(galaxy::mods::apply_stack(galaxy::mods::plan_stack(now, *parse_stack("+two")), now, false), "stack: again");
    now = galaxy::mods::scan_mods();
    ok &= expect(galaxy::mods::apply_stack(galaxy::mods::plan_stack(now, *parse_stack("+three")), now, true), "stack: a second");
    ok &= expect(state().find("+three") != std::string::npos, "stack: the second is the list");
    ok &= expect(!galaxy::mods::restore_own_stack(), "stack: its first start");
    ok &= expect(galaxy::mods::restore_own_stack() && state() == "+one +two -three ",
                 "stack: the player's list, not the first proposal");
    fs::remove_all(root, ec);
    return ok;
}

int main(int argc, char** argv) {
    if (stand_in(argv[0])) return 0;
    if (argc != 2) {
        std::cout << "mods tests FAILED: give the hostile files' folder (tests/hostile)\n";
        return 1;
    }
    const bool blocklist = a_held_blocklist_is_read_again();  // first: the blocklist is read once, so it names a mod no other test has
    const bool no_thread = texture_index_with_no_thread();
    test_texture_categories();
    // Every test runs, whichever fail.
    const bool results[] = {pack_file_names(), pack_layouts(), texture_names(), xml(), importing(), archive_shapes(), no_program_is_started(argv[0]), code_patch_notes(), setting_overlaps(), patches_by_key_in_the_plan(), layer_only_mods(), layer_assets(), libraries_load_when_needed(), libraries_act_with_their_users_permissions(""), libraries_act_with_their_users_permissions("some-pack+"), a_mod_in_a_pack_is_the_mod(), files_of_one_name_are_apart(), galaxy_saves(),
                            luma_rules(), luma_import(), folders_moved_by_hand(), import_is_what_was_checked(), text_options(), crash_record_text(),
                            crash_record_files(), module_choice(), module_names(), hostile_archives(argv[1]), reload_rules_hold(), settle_mods_in_one_walk(), unconverted_mods_known(), live_mods_need_no_restart(), live_options_need_no_restart(), load_sentences(),
                            stack_fingerprints(), dev_mode_mandatory(), pack_import(), mod_profiles_test(),
                            profile_with_a_shipped_library(), held_files_keep_the_choices(),
                            given_choices_stand_in(), proposed_stack()};
    bool ok = blocklist && no_thread;
    for (const bool passed : results) ok = ok && passed;
    std::cout << (ok ? "mods tests passed" : "mods tests FAILED") << '\n';
    return ok ? 0 : 1;
}
