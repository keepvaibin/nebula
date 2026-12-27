// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Mii import (mii_import.h, mii_formats.h): file formats, merging into the library, its file, the library's files.

#include "galaxy/mii_formats.h"
#include "galaxy/test_temp.h"
#include "galaxy/test_wait.h"
#include "galaxy/mii_import.h"
#include "damaged_bytes.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#endif
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <chrono>
#include <thread>
#include <future>
#include <atomic>
#include <span>
#include <string>
#include <vector>

namespace {

using galaxy::host::MiiRecord;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
    }
    return condition;
}

// A Wii Mii with create ID `id` (its first byte 0x80: a console's own, not temporary), its name the ID's digits.
MiiRecord mii(std::uint32_t id, std::uint8_t flags = 0x80u) {
    MiiRecord record{};
    record[0x03] = std::byte{'M'};
    record[0x05] = static_cast<std::byte>('0' + id % 10u);
    record[0x07] = static_cast<std::byte>('0' + id / 10u % 10u);
    record[0x09] = static_cast<std::byte>('0' + id / 100u % 10u);
    record[0x18] = std::byte{flags};
    record[0x19] = static_cast<std::byte>(id >> 16u);
    record[0x1A] = static_cast<std::byte>(id >> 8u);
    record[0x1B] = static_cast<std::byte>(id);
    record[0x1C] = std::byte{0x12};
    return record;
}

// A Wii field (its bit position and width).
unsigned field(const MiiRecord& r, unsigned pos, unsigned len) {
    const std::size_t unit = (pos >> 4u) * 2u;
    const unsigned word = static_cast<unsigned>(r[unit]) << 8u | static_cast<unsigned>(r[unit + 1u]);
    return (word >> (16u - (pos & 15u) - len)) & ((1u << len) - 1u);
}

// FaceLib's CRC-16 as the Wii computes it: the bits shifted in after the register (a record and two zero bytes).
std::uint16_t facelib_crc(std::span<const std::byte> bytes) {
    std::uint16_t crc = 0;
    for (const std::byte byte : bytes) {
        std::uint8_t data = static_cast<std::uint8_t>(byte);
        for (int bit = 0; bit < 8; ++bit, data <<= 1) {
            crc = static_cast<std::uint16_t>((crc & 0x8000u) != 0 ? (crc << 1) ^ 0x1021u : crc << 1);
            if ((data & 0x80u) != 0) crc ^= 1u;
        }
    }
    return crc;
}

// An empty Wii Mii database: its magic and size.
std::vector<std::byte> console_database() {
    std::vector<std::byte> db(0x1F1E0u);
    db[0] = std::byte{'R'};
    db[1] = std::byte{'N'};
    db[2] = std::byte{'O'};
    db[3] = std::byte{'D'};
    return db;
}

void write_file(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void put16le(std::vector<std::byte>& b, std::size_t at, unsigned v) {
    b[at] = static_cast<std::byte>(v);
    b[at + 1u] = static_cast<std::byte>(v >> 8u);
}

bool wii_formats() {
    using galaxy::host::read_miis;
    bool ok = true;
    std::string error;
    const MiiRecord one = mii(1u);
    ok &= expect(read_miis(one, &error).size() == 1u, "a 74-byte .mii");
    std::vector<std::byte> with_crc(one.begin(), one.end());
    with_crc.push_back(std::byte{0});
    with_crc.push_back(std::byte{0});
    const std::uint16_t crc = facelib_crc(with_crc);
    with_crc[74] = static_cast<std::byte>(crc >> 8u);
    with_crc[75] = static_cast<std::byte>(crc & 0xFFu);
    ok &= expect(read_miis(with_crc, &error).size() == 1u, "a 76-byte .rsd with its CRC");
    ok &= expect(galaxy::host::read_mii_file(with_crc, "rsd").format == "Wii Mii (.rsd)", "its CRC matches");
    with_crc[75] ^= std::byte{1};
    ok &= expect(read_miis(with_crc, &error).size() == 1u, "a wrong CRC: the game's checks decide");
    ok &= expect(galaxy::host::read_mii_file(with_crc, "rsd").format == "Wii Mii (.rsd), CRC mismatch", "told");
    ok &= expect(read_miis(std::vector<std::byte>(100u), &error).empty(), "anything else");
    ok &= expect(read_miis(MiiRecord{}, &error).empty(), "an empty Mii");

    std::vector<std::byte> remote(0x2F0u);
    remote[0] = std::byte{'R'};
    remote[1] = std::byte{'N'};
    remote[2] = std::byte{'C'};
    remote[3] = std::byte{'D'};
    const MiiRecord two = mii(2u);
    const MiiRecord three = mii(3u);
    std::copy(two.begin(), two.end(), remote.begin() + 0x08);
    std::copy(three.begin(), three.end(), remote.begin() + 0x08 + 5 * 0x4A);
    ok &= expect(read_miis(remote, &error).size() == 2u, "a Wii Remote's block, empty slots skipped");

    std::vector<std::byte> database = console_database();
    ok &= expect(read_miis(database, &error).empty(), "an empty database");
    std::copy(two.begin(), two.end(), database.begin() + 4 + 7 * 0x4A);
    ok &= expect(read_miis(database, &error).size() == 1u, "a database's Miis");
    const MiiRecord nine = mii(9u);
    std::copy(nine.begin(), nine.end(), database.begin() + 4 + 3 * 0x4A);
    const auto in_order = galaxy::host::read_wii_mii_database(database);
    ok &= expect(in_order.size() == 2u && in_order[0] == nine && in_order[1] == two, "a database's Miis in its order");

    // A DS Mii: the Wii's 16-bit units and names little-endian.
    MiiRecord wii = mii(7u);
    wii[0x00] = std::byte{0x12};
    wii[0x01] = std::byte{0x34};
    wii[0x22] = std::byte{0xAB};
    wii[0x23] = std::byte{0xC0};
    MiiRecord ds = wii;
    for (const std::size_t unit : {0x00, 0x20, 0x22, 0x24, 0x26, 0x28, 0x2A, 0x2C, 0x2E, 0x30, 0x32, 0x34}) {
        std::swap(ds[unit], ds[unit + 1u]);
    }
    for (std::size_t i = 0; i < 10u; ++i) {
        std::swap(ds[0x02 + 2 * i], ds[0x03 + 2 * i]);
        std::swap(ds[0x36 + 2 * i], ds[0x37 + 2 * i]);
    }
    const auto from_ds = galaxy::host::read_mii_file(ds, "ncd");
    ok &= expect(from_ds.miis.size() == 1u && from_ds.miis[0] == wii, "a DS Mii as the Wii's");

    // encode_wii_mii is decode_wii_mii's inverse: every field, at both ends of what its bits hold.
    for (const bool high : {false, true}) {
        galaxy::host::MiiFields f = galaxy::host::decode_wii_mii(wii);
        if (high) {
            f.sex = 1, f.birth_month = 15, f.birth_day = 31, f.favorite_color = 15, f.favorite = 1, f.local_only = 1;
            f.height = f.build = 255, f.face_type = 7, f.face_color = 7, f.face_texture = 15, f.hair_type = 127;
            f.hair_color = 7, f.hair_flip = 1, f.eye_type = 63, f.eye_color = 7, f.eye_scale = 15, f.eye_rotate = 31;
            f.eye_x = 15, f.eye_y = 31, f.eyebrow_type = 31, f.eyebrow_color = 7, f.eyebrow_scale = 15;
            f.eyebrow_rotate = 31, f.eyebrow_x = 15, f.eyebrow_y = 31, f.nose_type = 15, f.nose_scale = 15;
            f.nose_y = 31, f.mouth_type = 31, f.mouth_color = 3, f.mouth_scale = 15, f.mouth_y = 31, f.mustache = 3;
            f.beard_type = 3, f.beard_color = 7, f.beard_scale = 15, f.beard_y = 31, f.glass_type = 15;
            f.glass_color = 7, f.glass_scale = 15, f.glass_y = 31, f.mole_type = 1, f.mole_scale = 15, f.mole_x = 31;
            f.mole_y = 31;
            f.name.fill(0xFFFEu), f.creator.fill(0x1234u), f.create_id.fill(0xA5u);
        }
        ok &= expect(galaxy::host::decode_wii_mii(galaxy::host::encode_wii_mii(f)) == f, "a record of fields reads back");
    }
    // Any 74 bytes are fields (svc.mii's mii_from_bytes; the game's own check comes after), and the fields a record again.
    {
        const auto text_of = [](const MiiRecord& record) {
            return std::string(reinterpret_cast<const char*>(record.data()), record.size());
        };
        const std::string good[] = {text_of(mii(1u)), text_of(wii)};
        galaxy::tests::Damage damage(4204u);
        bool same = true;
        for (int i = 0; i < 100000; ++i) {
            const std::string bytes = damage.of(good);
            MiiRecord record{};
            std::memcpy(record.data(), bytes.data(), std::min(bytes.size(), record.size()));
            const galaxy::host::MiiFields fields = galaxy::host::decode_wii_mii(record);
            same &= galaxy::host::decode_wii_mii(galaxy::host::encode_wii_mii(fields)) == fields;
        }
        ok &= expect(same, "any bytes read as fields, and the fields as a record of the same");
    }
    return ok;
}

bool newer_formats() {
    bool ok = true;
    // A 3DS Mii (Ver3StoreData, 0x60): name "Al", hair 100 (past the Wii's 71), mouth colour 4 (past its 2), eyebrow
    // height 10, a mustache of the 3DS's (5: none and a beard).
    std::vector<std::byte> ver3(0x60);
    ver3[0] = std::byte{3};
    ver3[0x0C] = std::byte{0x90};
    put16le(ver3, 0x1A, 'A');
    put16le(ver3, 0x1C, 'l');
    ver3[0x2E] = std::byte{70};
    ver3[0x2F] = std::byte{60};
    put16le(ver3, 0x32, 100u | (3u << 8u));
    put16le(ver3, 0x3A, 2u | (4u << 5u) | (10u << 9u));
    put16le(ver3, 0x3E, 30u | (4u << 6u));
    put16le(ver3, 0x40, 9u | (5u << 5u));
    const auto from3ds = galaxy::host::read_mii_file(ver3, "cfsd");
    ok &= expect(from3ds.miis.size() == 1u && from3ds.converted == 1u, "a 3DS Mii");
    if (!from3ds.miis.empty()) {
        const MiiRecord& r = from3ds.miis[0];
        ok &= expect(r[0x03] == std::byte{'A'} && r[0x05] == std::byte{'l'}, "its name, big-endian");
        ok &= expect(r[0x16] == std::byte{70} && r[0x17] == std::byte{60}, "its height and build");
        ok &= expect(field(r, 272, 7) == 14u, "a 3DS hair: the Wii's nearest (MiiJS hairs[28])");
        ok &= expect(field(r, 279, 3) == 3u, "its hair colour");
        ok &= expect(field(r, 368, 5) == 10u, "a 3DS mouth: the Wii's nearest (MiiJS mouths[6])");
        ok &= expect(field(r, 373, 2) == 0u, "a mouth colour past the Wii's: its first");
        ok &= expect(field(r, 311, 5) == 10u && field(r, 316, 4) == 4u, "its eyebrow height and spacing");
        ok &= expect(field(r, 400, 2) == 0u && field(r, 402, 2) == 1u, "mustache 5: none and a beard");
        ok &= expect(galaxy::host::mii_placeholder_id(r), "a placeholder create ID: a fresh one on import");
    }

    // A Switch Mii (CharInfo, 0x58): hair colour 8 (the Switch's first black: the 3DS's 0), glasses 12 (the
    // Switch's: the 3DS's 3).
    std::vector<std::byte> char_info(0x58);
    put16le(char_info, 0x10, 'S');
    char_info[0x29] = std::byte{64};
    char_info[0x2A] = std::byte{64};
    char_info[0x32] = std::byte{8};
    char_info[0x41] = std::byte{6};
    char_info[0x4F] = std::byte{12};
    const auto from_switch = galaxy::host::read_mii_file(char_info, "charinfo");
    ok &= expect(from_switch.miis.size() == 1u, "a Switch Mii");
    if (!from_switch.miis.empty()) {
        const MiiRecord& r = from_switch.miis[0];
        ok &= expect(field(r, 279, 3) == 0u && field(r, 384, 4) == 3u, "the Switch's colours and glasses");
        ok &= expect(field(r, 311, 5) == 6u, "its eyebrow height");
    }

    // A Mii Studio code as a link: no name (the Mii Channel's "no name").
    std::array<std::uint8_t, 46> studio{};
    studio[2] = 64;   // build
    studio[16] = 7;   // eyebrow y
    studio[30] = 64;  // height
    std::array<std::uint8_t, 47> code{};
    code[0] = 0x5A;
    for (std::size_t i = 0; i < 46u; ++i) {
        code[i + 1u] = static_cast<std::uint8_t>(((studio[i] ^ code[i]) + 7u) & 0xFFu);
    }
    std::string link = "https://studio.mii.nintendo.com/miis/image.png?data=";
    static constexpr char kHex[] = "0123456789abcdef";
    for (const std::uint8_t b : code) {
        link.push_back(kHex[b >> 4u]);
        link.push_back(kHex[b & 15u]);
    }
    link += "&type=face";
    const std::vector<std::byte> text(reinterpret_cast<const std::byte*>(link.data()),
                                      reinterpret_cast<const std::byte*>(link.data()) + link.size());
    const auto from_studio = galaxy::host::read_mii_file(text, "txt");
    ok &= expect(from_studio.miis.size() == 1u, "a Mii Studio link");
    if (!from_studio.miis.empty()) {
        const MiiRecord& r = from_studio.miis[0];
        ok &= expect(r[0x03] == std::byte{'n'} && r[0x05] == std::byte{'o'} && r[0x07] == std::byte{' '},
                     "no name: the Mii Channel's \"no name\"");
        ok &= expect(field(r, 311, 5) == 7u, "its eyebrow height");
    }
    return ok;
}

bool merging() {
    using galaxy::host::MiiFields;
    using galaxy::host::merge_miis;
    bool ok = true;
    galaxy::host::MiiCollection db;
    ok &= expect(galaxy::host::count_miis(db) == 0u, "an empty library holds none");
    std::vector<std::pair<unsigned, MiiFields>> placed;
    const std::vector<MiiRecord> miis{mii(1u), mii(2u), mii(1u), mii(4u, 0xA0u)};
    const auto r = merge_miis(db, miis, {}, &placed);
    ok &= expect(r.added == 3u && r.duplicates == 1u && r.invalid == 0u,
                 "three added (a temporary ID given one of the library's), a duplicate");
    ok &= expect(placed.size() == 3u && placed[0].first == 0u && placed[1].first == 1u && placed[2].first == 2u, "in order");
    ok &= expect((placed[2].second.create_id[0] & 0x20u) == 0u && (placed[2].second.create_id[0] & 0x80u) != 0u &&
                     placed[2].second.create_id != galaxy::host::decode_wii_mii(mii(4u, 0xA0u)).create_id,
                 "the temporary one's own create ID: never temporary, not special");
    ok &= expect(galaxy::host::count_miis(db) == 3u, "three held");
    ok &= expect(db.miis.size() == 3u && db.miis[1] == galaxy::host::decode_wii_mii(mii(2u)), "held as its fields");
    const auto again = merge_miis(db, std::vector<MiiRecord>{mii(2u)}, {}, nullptr);
    ok &= expect(again.added == 0u && again.duplicates == 1u, "importing again adds nothing");
    const auto refused = merge_miis(db, std::vector<MiiRecord>{mii(9u)}, [](MiiRecord&) { return false; }, nullptr);
    ok &= expect(refused.invalid == 1u, "the game refuses it");

    // The same Mii changed (its create ID): over its old self.
    MiiRecord changed = mii(2u);
    changed[0x16] = std::byte{99};
    placed.clear();
    const auto update = merge_miis(db, std::vector<MiiRecord>{changed}, {}, &placed);
    ok &= expect(update.updated == 1u && placed.size() == 1u && placed[0].first == 1u, "a changed Mii updated");
    ok &= expect(db.miis[1].height == 99u && db.miis.size() == 3u, "its new fields kept in its place");

    // A special Mii (its create ID's first bit clear) not kept local: taken as it is (owner 11-19), its ID kept.
    MiiRecord special = mii(7u, 0x00u);
    galaxy::host::fix_wii_mii(special);
    placed.clear();
    const auto taken = merge_miis(db, std::vector<MiiRecord>{special}, {}, &placed);
    ok &= expect(taken.added == 1u && placed.size() == 1u && placed[0].second.local_only == 0u &&
                     placed[0].second.create_id == galaxy::host::decode_wii_mii(mii(7u, 0x00u)).create_id,
                 "a special Mii not kept local imports as it is");

    // Placeholder create IDs (tools write 80000000 00000000): fresh ones, each unique; the same Mii again a duplicate.
    MiiRecord a = mii(0u);
    MiiRecord b = mii(0u);
    for (MiiRecord* m : {&a, &b}) {
        for (std::size_t i = 0x19; i < 0x20; ++i) (*m)[i] = std::byte{0};
    }
    b[0x05] = std::byte{'b'};
    placed.clear();
    const auto fresh = merge_miis(db, std::vector<MiiRecord>{a, b, a}, {}, &placed);
    ok &= expect(fresh.added == 2u && fresh.duplicates == 1u, "two placeholder Miis added, the same one skipped");
    ok &= expect(placed.size() == 2u && placed[0].second.create_id != placed[1].second.create_id &&
                     (placed[0].second.create_id[0] & 0xE0u) == 0x80u && placed[0].second.create_id[4] == 'N',
                 "each a fresh create ID of its own");

    // Favourites: as many as are imported.
    std::vector<MiiRecord> favorites;
    for (std::uint32_t i = 20u; i < 45u; ++i) {
        MiiRecord f = mii(i);
        f[1] |= std::byte{1};
        favorites.push_back(f);
    }
    const auto fav = merge_miis(db, favorites, {}, nullptr);
    const auto favorite_count = std::count_if(db.miis.begin(), db.miis.end(),
                                              [](const MiiFields& m) { return m.favorite != 0u; });
    ok &= expect(fav.added == 25u && favorite_count == 25, "every favourite kept");

    // Past the Wii's 100 Miis: the library grows.
    std::vector<MiiRecord> many;
    for (std::uint32_t i = 100u; i < 400u; ++i) many.push_back(mii(i));
    const auto grown = merge_miis(db, many, {}, nullptr);
    ok &= expect(grown.added == 300u && galaxy::host::count_miis(db) == 331u, "no limit on Miis");

    // The library file: every field and place read back as written.
    const std::string text = galaxy::host::write_mii_library(db);
    const auto read = galaxy::host::read_mii_library(text);
    ok &= expect(read.has_value() && *read == db, "the file holds the library");
    ok &= expect(!galaxy::host::read_mii_library("RNOD").has_value(), "anything else is not a library");

    // A file of an earlier build (the Wii's slots, gaps between them): its Miis in their slots' order, gaps closed;
    // a damaged place number is no reason for a huge library.
    const std::size_t first_line = text.find('\n') + 1u;
    const std::size_t after_place = text.find(' ', first_line);
    const std::string fields = text.substr(after_place, text.find('\n', first_line) - after_place);
    const std::string old_file = "nebula-mii-library 1\n99" + fields + "\n4000000000" + fields + "\n7" + fields + "\n";
    const auto old_read = galaxy::host::read_mii_library(old_file);
    ok &= expect(old_read.has_value() && old_read->miis.size() == 3u && old_read->miis[0] == db.miis[0],
                 "gaps closed, in order");
    return ok;
}

bool library() {
    bool ok = true;
    const std::filesystem::path root = galaxy::test_temp_path("nebula_mii_import_tests");
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root / "miis", error);
    const std::filesystem::path file = root / "miis.txt";
    const std::filesystem::path console = root / "wii_miis.dat";
    // The library starts from the console's database (a Mii in slot 5) when its file does not exist.
    std::vector<std::byte> database = console_database();
    const MiiRecord ten = mii(10u);
    std::copy(ten.begin(), ten.end(), database.begin() + 4 + 5 * 0x4A);
    write_file(console, database);
    write_file(root / "miis" / "a.mii", mii(11u));
    write_file(root / "miis" / "notes.txt", std::vector<std::byte>(5u, std::byte{'x'}));
    galaxy::host::set_mii_library(file, console, root / "miis", {});
    ok &= expect(galaxy::host::mii_library_count() == 1u && galaxy::host::mii_library_mii(0u).has_value() &&
                     !galaxy::host::mii_library_mii(1u).has_value(),
                 "the console's Mii first");
    ok &= expect(std::filesystem::exists(file), "the library file written from it");
    std::string message;
    const auto r = galaxy::host::import_mii_folder(&message);
    ok &= expect(r.added == 1u, "the folder's Mii added");
    ok &= expect(message == "ADDED 1, 1 FILE(S) NOT MII DATA", "the message");
    ok &= expect(galaxy::host::mii_library_count() == 2u, "the library holds it");
    const auto installs = galaxy::host::take_mii_installs();
    ok &= expect(installs.size() == 1u && installs[0].first == 1u, "queued for the running game");
    ok &= expect(galaxy::host::take_mii_installs().empty(), "once");
    // The next start reads the library's file, not the console's database.
    std::filesystem::remove(console, error);
    galaxy::host::set_mii_library(file, console, root / "miis", {});
    ok &= expect(galaxy::host::mii_library_count() == 2u, "the next start reads its file");
    const auto again = galaxy::host::import_mii_folder(&message);
    ok &= expect(again.added == 0u && again.duplicates == 1u, "the next start adds nothing");
    ok &= expect(galaxy::host::take_mii_installs().empty(), "nothing queued");

    // Files imported from elsewhere: kept in the library folder (once), a different file of a kept name renamed.
    std::filesystem::create_directories(root / "elsewhere" / "other", error);
    const std::filesystem::path b = root / "elsewhere" / "b.mii";
    write_file(b, mii(12u));
    const auto from_elsewhere = galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&b, 1u), &message);
    ok &= expect(from_elsewhere.added == 1u && message == "ADDED 1", "a file from elsewhere added");
    ok &= expect(std::filesystem::exists(root / "miis" / "b.mii"), "and kept in the library folder");
    (void)galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&b, 1u), &message);
    ok &= expect(!std::filesystem::exists(root / "miis" / "b (2).mii"), "the same file kept once");
    const std::filesystem::path other_b = root / "elsewhere" / "other" / "b.mii";
    write_file(other_b, mii(13u));
    (void)galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&other_b, 1u), &message);
    ok &= expect(std::filesystem::exists(root / "miis" / "b (2).mii"), "another file of that name numbered");
    const std::filesystem::path kept_a = root / "miis" / "a.mii";
    (void)galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&kept_a, 1u), &message);
    ok &= expect(!std::filesystem::exists(root / "miis" / "a (2).mii"), "a file in the folder not copied again");
    (void)galaxy::host::take_mii_installs();

    // N-51: a Mii imported again after a change keeps its new look at the next starts, under the same file name, a tenth time, under another
    // name, and when an earlier look is chosen again; and a start that changes nothing writes nothing.
    {
        const std::filesystem::path own = root / "n51", lib_file = own / "miis.txt";
        std::filesystem::create_directories(own / "in", error);
        unsigned clock = 0u;
        const auto look = [&] {
            const std::string text = galaxy::host::write_mii_library(*galaxy::host::read_mii_library([&] {
                std::ifstream in(lib_file, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(in), {});
            }()));
            return text;
        };
        const auto start = [&] {
            galaxy::host::set_mii_library(lib_file, {}, own / "miis", {});
            (void)galaxy::host::import_mii_folder(&message);
            (void)galaxy::host::take_mii_installs();
        };
        const auto import = [&](const char* name, unsigned height) {
            MiiRecord m = mii(77u);
            m[0x16] = static_cast<std::byte>(height);
            const std::filesystem::path f = own / "in" / name;
            write_file(f, m);
            (void)galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&f, 1u), &message);
            for (const auto& kept : std::filesystem::directory_iterator(own / "miis", error)) {
                // The times of an earlier day, in the order of the imports: a new file has the present time.
                if (std::filesystem::file_time_type::clock::now() - kept.last_write_time() < std::chrono::hours(24))
                    std::filesystem::last_write_time(kept.path(), std::filesystem::file_time_type::clock::now() - std::chrono::hours(1000 - ++clock), error);
            }
        };
        start();
        std::string before;
        unsigned height = 10u;
        for (const char* name : {"mario.mii", "mario.mii", "mario.mii", "Mario.mii", "a.mii", "mario.mii", "mario.mii", "mario.mii", "mario.mii",
                                 "mario.mii", "mario.mii", "mario (2).mii", "z.mii", "b.mii"}) {
            import(name, ++height);
            const std::string now = look();
            ok &= expect(now != before, "N-51: the import changes the Mii");
            start();
            ok &= expect(look() == now, "N-51: and the next start keeps its new look");
            before = now;
        }
        const auto written = std::filesystem::last_write_time(lib_file, error);
        start();
        ok &= expect(std::filesystem::last_write_time(lib_file, error) == written, "N-51: a start that changes nothing writes nothing");
        import("z.mii", 23u);
        const std::string chosen = look();
        start();
        ok &= expect(look() == chosen && chosen != before, "N-51: an earlier look chosen again stays");
        (void)galaxy::host::take_mii_installs();
        galaxy::host::set_mii_library(file, console, root / "miis", {});
        (void)galaxy::host::mii_library_count();
    }

    // A file past the size limit is not read.
    const std::filesystem::path huge = root / "elsewhere" / "huge.mii";
    write_file(huge, mii(14u));
    std::filesystem::resize_file(huge, (std::uintmax_t{64} << 20u) + 1u, error);
    const auto from_huge = galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&huge, 1u), &message);
    ok &= expect(from_huge.added == 0u && message.find("1 FILE(S) NOT MII DATA") != std::string::npos &&
                     !std::filesystem::exists(root / "miis" / "huge.mii"),
                 "a huge file is not read");

    // The launcher's add (Android): the file's Miis counted, kept in the folder under its name, once; not Mii data
    // kept nowhere; the library file's count as the library's.
    {
        const MiiRecord c = mii(15u);
        const std::span<const std::byte> c_bytes(c.data(), c.size());
        const auto add = galaxy::host::add_to_mii_folder(root / "miis", "picked/c.mii", c_bytes);
        ok &= expect(add.miis == 1u && add.kept && add.error.empty() && std::filesystem::exists(root / "miis" / "c.mii"),
                     "the launcher's file kept in the folder");
        const auto again_add = galaxy::host::add_to_mii_folder(root / "miis", "c.mii", c_bytes);
        ok &= expect(again_add.kept && !std::filesystem::exists(root / "miis" / "c (2).mii"), "the same file kept once");
        const std::vector<std::byte> text_file(5u, std::byte{'x'});
        const auto not_mii = galaxy::host::add_to_mii_folder(root / "miis", "notes2.txt", text_file);
        ok &= expect(not_mii.miis == 0u && !not_mii.kept && !not_mii.error.empty() &&
                         !std::filesystem::exists(root / "miis" / "notes2.txt"),
                     "not Mii data kept nowhere");
        const auto count = galaxy::host::mii_library_file_count(file);
        ok &= expect(count && *count == galaxy::host::mii_library_count(), "the library file's count");
        ok &= expect(!galaxy::host::mii_library_file_count(root / "none.txt"), "no file, no count");
    }

    // A damaged library file is left alone.
    write_file(file, std::vector<std::byte>(3u, std::byte{'?'}));
    galaxy::host::set_mii_library(file, console, root / "miis", {});
    (void)galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&b, 1u), &message);
    ok &= expect(message == "THE MII LIBRARY FILE IS DAMAGED" && std::filesystem::file_size(file) == 3u,
                 "a damaged file left alone");

    // A library file whose presence cannot be told is not taken as none (P-285): nothing seeded from the console
    // database, nothing written, nothing loaded, and the import says it cannot read.
    std::filesystem::remove(file, error);
    write_file(console, database);
    galaxy::host::detail::set_mii_library_check_fails(true);
    galaxy::host::set_mii_library(file, console, root / "miis", {});
    const unsigned unknown_count = galaxy::host::mii_library_count();
    message.clear();
    (void)galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&b, 1u), &message);
    galaxy::host::detail::set_mii_library_check_fails(false);
    ok &= expect(unknown_count == 0u && message == "CANNOT READ" && !std::filesystem::exists(file),
                 "a library that cannot be checked: nothing loaded or written, and the import says so");
    ok &= expect(galaxy::host::mii_library_count() != 0u && std::filesystem::exists(file),
                 "once it can be checked, the library seeds itself as before");

#if defined(_WIN32)
    // SV9, planted: the library file is held open with no sharing (a sync client) when it is first read. Not damage:
    // nothing is loaded or written, the import says it cannot read, and once the file is let go the library is read.
    {
        const unsigned held_count = galaxy::host::mii_library_file_count(file).value_or(0u);
        HANDLE held = CreateFileW(file.c_str(), GENERIC_READ, 0u, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        ok &= expect(held != INVALID_HANDLE_VALUE && held_count != 0u, "SV9: the library file is held with no sharing");
        galaxy::host::set_mii_library(file, console, root / "miis", {});
        const unsigned during = galaxy::host::mii_library_count();
        message.clear();
        (void)galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&b, 1u), &message);
        if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
        ok &= expect(during == 0u && message == "CANNOT READ", "SV9: a held library is not read as damaged");
        ok &= expect(galaxy::host::mii_library_count() == held_count,
                     "SV9: once it is let go, the same session reads the library");
        ok &= expect(galaxy::host::mii_library_file_count(file).value_or(0u) == held_count,
                     "SV9: and nothing was written over it");
    }
#endif
    std::filesystem::remove_all(root, error);
    return ok;
}

}  // namespace

// An import does not hold the game's Mii requests while it reads, copies and merges its files (P-085).
bool import_beside_the_game() {
    bool ok = true;
    const std::filesystem::path root = galaxy::test_temp_path("nebula_mii_import_beside");
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root / "miis", error);
    const std::filesystem::path file = root / "miis.txt";
    const std::filesystem::path incoming = root / "c.mii";
    write_file(incoming, mii(21u));
    std::promise<void> entered, release;
    std::shared_future<void> go = release.get_future().share();
    std::atomic<bool> first{true};
    galaxy::host::set_mii_library(file, {}, root / "miis", [&](MiiRecord&) {
        if (first.exchange(false)) {
            entered.set_value();
            go.wait();  // the import stops here, as a slow file read would
        }
        return true;
    });
    const unsigned before = galaxy::host::mii_library_count();
    std::thread import([&] {
        std::string message;
        (void)galaxy::host::import_mii_files(std::span<const std::filesystem::path>(&incoming, 1u), &message);
    });
    entered.get_future().wait();
    std::future<unsigned> count = std::async(std::launch::async, [] { return galaxy::host::mii_library_count(); });
    // The count is held back by nothing but the import, which waits for `release` below: it answers or it never does,
    // so its wait is the test's deadline, not a time.
    ok &= expect(count.wait_for(galaxy::kTestWaitDeadline) == std::future_status::ready, "the game's count answers during an import");
    release.set_value();
    import.join();
    ok &= expect(count.get() == before, "the count before the import ends");
    ok &= expect(galaxy::host::mii_library_count() == before + 1u, "the import's Mii after");
    (void)galaxy::host::take_mii_installs();
    std::filesystem::remove_all(root, error);
    return ok;
}

int main() {
    const bool ok = wii_formats() & newer_formats() & merging() & library() & import_beside_the_game();
    std::cout << (ok ? "mii import tests passed" : "mii import tests FAILED") << '\n';
    return ok ? 0 : 1;
}
