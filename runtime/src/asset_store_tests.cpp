// Tests for galaxy/asset_store.h on a small store: paths in either case, "." and "..", '/' returning to the root, a folder's
// entries in order, 64-bit positions, malformed stores refused.
#include "galaxy/asset_store.h"
#include "galaxy/luma_game_store.h"
#include "galaxy/own_memory.h"
#include "galaxy/test_temp.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// The thread sanitizer writes its shadow on every read (P-302's view check below cannot be made under it).
#if defined(__SANITIZE_THREAD__)
#define NEBULA_THREAD_SANITIZER 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define NEBULA_THREAD_SANITIZER 1
#endif
#endif
#ifndef NEBULA_THREAD_SANITIZER
#define NEBULA_THREAD_SANITIZER 0
#endif

#if defined(__linux__)
#include <chrono>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

template <typename T>
void put(std::vector<std::uint8_t>& out, T value) {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}

std::uint64_t path_hash(const std::string& path) {
    std::uint64_t hash = 0xCBF29CE484222325ull;
    for (const char c : path) {
        const char lower = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        hash = (hash ^ static_cast<std::uint8_t>(lower)) * 0x100000001B3ull;
    }
    return hash;
}

struct Item {
    std::string path;
    std::string name;
    std::uint64_t position;
    std::uint64_t size;
    std::uint32_t parent;
    bool folder;
};

std::vector<std::uint8_t> store_of(const std::vector<Item>& items) {
    std::vector<std::uint8_t> out(64);
    std::string names(1, '\0');
    const std::uint64_t nodes = out.size();
    for (const Item& item : items) {
        put<std::uint64_t>(out, item.folder ? 0u : item.position);
        put<std::uint64_t>(out, item.folder ? 0u : item.size);
        put<std::uint32_t>(out, item.name.empty() ? 0u : static_cast<std::uint32_t>(names.size()));
        put<std::uint32_t>(out, item.parent);
        put<std::uint32_t>(out, item.folder ? 1u : 0u);
        put<std::uint32_t>(out, item.folder ? static_cast<std::uint32_t>(item.position) : 0u);
        put<std::uint32_t>(out, item.folder ? static_cast<std::uint32_t>(item.size) : 0u);
        put<std::uint32_t>(out, 0u);
        if (!item.name.empty()) {
            names += item.name;
            names.push_back('\0');
        }
    }
    std::vector<std::pair<std::uint64_t, std::uint32_t>> hashes;
    for (std::uint32_t i = 0; i < items.size(); i++) {
        hashes.emplace_back(path_hash(items[i].path), i);
    }
    std::sort(hashes.begin(), hashes.end());
    const std::uint64_t hashes_at = out.size();
    for (const auto& [hash, node] : hashes) {
        put<std::uint64_t>(out, hash);
        put<std::uint32_t>(out, node);
        put<std::uint32_t>(out, 0u);
    }
    const std::uint64_t names_at = out.size();
    out.insert(out.end(), names.begin(), names.end());
    std::vector<std::uint8_t> header;
    header.insert(header.end(), galaxy::assets::kStoreMagic, galaxy::assets::kStoreMagic + 8);
    put<std::uint32_t>(header, galaxy::assets::kStoreVersion);
    put<std::uint32_t>(header, static_cast<std::uint32_t>(items.size()));
    put<std::uint64_t>(header, nodes);
    put<std::uint64_t>(header, hashes_at);
    put<std::uint64_t>(header, names_at);
    put<std::uint64_t>(header, names.size());
    const char id[8] = {'R', 'M', 'G', 'E', '0', '1', 0, 2};
    header.insert(header.end(), id, id + 8);
    std::memcpy(out.data(), header.data(), header.size());
    return out;
}

}  // namespace

int main() {
    using galaxy::assets::AssetStore;
    bool passed = true;

    const std::vector<Item> items = {
        {"", "", 1, 3, 0, true},
        {"opening.bnr", "opening.bnr", 0x100, 64, 0, false},
        {"StageData", "StageData", 4, 2, 0, true},
        {"sub", "sub", 6, 1, 0, true},
        {"StageData/EggStarGalaxy", "EggStarGalaxy", 7, 1, 2, true},
        {"StageData/Readme.txt", "Readme.txt", 0x3000, 5, 2, false},
        {"sub/readme.txt", "readme.txt", 0x1'0000'4000ull, 7, 3, false},
        {"StageData/EggStarGalaxy/EggStarGalaxy.arc", "EggStarGalaxy.arc", 0x2000, 1000, 4, false},
    };
    const std::vector<std::uint8_t> bytes = store_of(items);
    std::vector<std::uint8_t> previous = bytes;
    const std::uint32_t previous_version = 3u;
    std::memcpy(previous.data() + 8, &previous_version, sizeof(previous_version));
    AssetStore old_table;
    passed &= expect(!old_table.load(previous.data(), previous.size()) && !old_table.find("/"),
                     "a store with the old model and clip layouts needs importing again");
    AssetStore table;
    passed &= expect(table.load(bytes.data(), bytes.size()), "the store loads");
    passed &= expect(table.game_id() == "RMGE01" && table.revision() == 2, "the game id and revision");

    using galaxy::assets::store_path;
    for (const auto& [disc, store] : {std::pair{"ObjectData/Kuribo.ARC/kuribo.bdl", "ObjectData/Kuribo/kuribo.bdl"},
                                      std::pair{"/StageData/EggStarGalaxy.arc", "/StageData/EggStarGalaxy"},
                                      std::pair{"/StageData/EggStarGalaxy/EggStarGalaxyScenario.arc/x.bcsv",
                                                "/StageData/EggStarGalaxyScenario/x.bcsv"},
                                      std::pair{"stagedata/A/jmp/b", "stagedata/A/jmp/b"}, std::pair{"/AudioRes/SMR.szs", "/AudioRes/SMR"},
                                      std::pair{".arc", ".arc"}, std::pair{"/", "/"}, std::pair{"", ""}}) {
        passed &= expect(store_path(disc) == store && store_path(store) == store, disc);
    }

    auto found = [&table](const char* path) { return table.find(path) ? table.find(path)->index : -1; };
    passed &= expect(found("/StageData/EggStarGalaxy/EggStarGalaxy.arc") == 7, "an absolute path");
    passed &= expect(found("stagedata/eggstargalaxy/EGGSTARGALAXY.ARC") == 7, "letters in either case, from the root");
    passed &= expect(found("/StageData") == 2 && found("/StageData/") == 2, "a folder, with or without its slash");
    passed &= expect(found("") == 0 && found("/") == 0 && found(".") == 0 && found("..") == 0, "the root");
    passed &= expect(found("/StageData/./Readme.txt") == 5 && found("/StageData/EggStarGalaxy/../Readme.txt") == 5,
                     "'.' and '..' steps");
    passed &= expect(found("/StageData//opening.bnr") == 1, "'/' at a name's start returns to the root");
    passed &= expect(found("/sub/readme.txt") == 6 && found("/StageData/readme.txt") == 5,
                     "a name is looked up in its own folder");
    passed &= expect(found("/StageDat") == -1 && found("/StageData/Readme.tx") == -1 && found("/nothing") == -1,
                     "a name matches whole");
    passed &= expect(found("/opening.bnr/x") == -1 && found("/StageData/Readme.txt/") == -1, "a file is no folder");

    const auto file = table.find("/sub/readme.txt");
    passed &= expect(file && !file->folder && file->length == 7 && file->position == 0x100004000ull &&
                         std::strcmp(file->name, "readme.txt") == 0,
                     "a file's length, its position past 4 GB and its name");

    std::string listing;
    for (std::uint32_t i = 0; auto entry = table.child(2, i); i++) {
        listing += entry->name;
        listing += entry->folder ? "/ " : " ";
    }
    passed &= expect(listing == "EggStarGalaxy/ Readme.txt ", "a folder's entries in order");
    passed &= expect(!table.child(1, 0) && !table.child(99, 0) && !table.entry(8) && !table.entry(-1),
                     "a file has no entries; indices past the store have none");

    // Malformed: not a store, a count past the data, an unterminated name table.
    std::vector<std::uint8_t> bad = bytes;
    bad[0] = 'X';
    passed &= expect(!table.load(bad.data(), bad.size()) && !table.find("/"), "another file is refused");
    bad = bytes;
    bad[14] = 0xFF;
    passed &= expect(!table.load(bad.data(), bad.size()), "a count past the data is refused");
    bad = bytes;
    bad.back() = 'x';
    passed &= expect(!table.load(bad.data(), bad.size()), "names without an end are refused");
    passed &= expect(table.load(bytes.data(), bytes.size()) && table.language_folders().empty(), "no language folders");
    std::uint8_t read[4]{};
    passed &= expect(table.read(0, 4, read) && std::memcmp(read, "NBST", 4) == 0 && !table.read(bytes.size(), 1, read),
                     "reads inside the store only");
    const std::uint8_t* mapped = table.map(0, 4);
    passed &= expect(mapped != nullptr && std::memcmp(mapped, "NBST", 4) == 0 && table.map(bytes.size(), 1) == nullptr &&
                         table.map(bytes.size(), 0) != nullptr,
                     "a store in memory maps inside itself only");
    table.read_ahead(0, bytes.size());
    table.read_ahead(bytes.size(), 8);
    passed &= expect(table.map(0, 4) != nullptr && std::memcmp(table.map(0, 4), "NBST", 4) == 0,
                     "read ahead on a store in memory: nothing changes");
    passed &= expect(table.residency(0, bytes.size()).pages == 0u, "a store in memory has no pages to count");
    // From a file: every byte where the store says it is, and the mapping gone with the store.
    const auto path = galaxy::test_temp_path("nebula_asset_store_test.pak");
    {
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        AssetStore from_file;
        passed &= expect(from_file.open(path), "the store opens from a file");
        mapped = from_file.map(0, bytes.size());
        passed &= expect(mapped != nullptr && std::memcmp(mapped, bytes.data(), bytes.size()) == 0, "the file's bytes are mapped");
        passed &= expect(from_file.map(bytes.size() - 1, 2) == nullptr, "a file maps inside itself only");
        // Read ahead (G3.7, N-1083): the whole file, a part, a range over its end and one past it; the bytes every view
        // and read gives stay the file's.
        from_file.read_ahead(0, bytes.size());
        from_file.read_ahead(16, 64);
        from_file.read_ahead(bytes.size() - 1, 2);
        from_file.read_ahead(bytes.size() + 4096, 1);
        from_file.read_ahead(0, 0);
        const std::uint8_t* const again = from_file.map(0, bytes.size());
        std::uint8_t* const own = from_file.map_private(0, bytes.size());
        std::uint8_t head[4] = {};
        passed &= expect(again != nullptr && std::memcmp(again, bytes.data(), bytes.size()) == 0 && own != nullptr &&
                             std::memcmp(own, bytes.data(), bytes.size()) == 0 && from_file.read(0, 4, head) &&
                             std::memcmp(head, bytes.data(), 4) == 0,
                         "read ahead: every view and read gives the file's bytes");
        // ST8: an address in a view of the store's file is known as one (an in-page error there is the drive's, not the
        // game's); a copy of the bytes, the stack and the heap are not.
        const std::vector<std::uint8_t> copied(bytes.begin(), bytes.end());
#if defined(_WIN32)
        passed &= expect(galaxy::assets::in_store_view(reinterpret_cast<std::uintptr_t>(again) + 7u) &&
                             own != nullptr && galaxy::assets::in_store_view(reinterpret_cast<std::uintptr_t>(own)),
                         "the read-only view and a private view are the store's");
#else
        passed &= expect(!galaxy::assets::in_store_view(reinterpret_cast<std::uintptr_t>(again)), "no views are known off Windows");
#endif
        passed &= expect(!galaxy::assets::in_store_view(reinterpret_cast<std::uintptr_t>(copied.data())) &&
                             !galaxy::assets::in_store_view(reinterpret_cast<std::uintptr_t>(head)) &&
                             !galaxy::assets::in_store_view(0u),
                         "a copy, the stack and no address are not the store's");
        if (own != nullptr) {
            from_file.unmap_private(own, bytes.size());
        }
        // ST7: a read the drive refuses once is tried again and gives the bytes; refused twice, it fails.
        std::uint8_t tail[8] = {};
        AssetStore::fail_next_reads(1u);
        passed &= expect(from_file.read(bytes.size() - 8u, 8u, tail) && std::memcmp(tail, bytes.data() + bytes.size() - 8u, 8u) == 0,
                         "a read refused once is tried again");
        AssetStore::fail_next_reads(2u);
        passed &= expect(!from_file.read(0, 4u, tail), "a read refused twice fails");
        AssetStore::fail_next_reads(3u);
        passed &= expect(!from_file.read(0, 4u, tail) && from_file.read(0, 4u, tail) && std::memcmp(tail, "NBST", 4) == 0,
                         "two tries a read: a third refusal is the next read's first");
        AssetStore::fail_next_reads(0u);
        // Residency (--diagnostics file-reads, N-1083): bytes just read are in memory, so none of their pages is cold;
        // a range outside the store, or no bytes, is 0 of 0; so is every range off Linux and Android.
        const AssetStore::Residency whole = from_file.residency(0, bytes.size());
        const AssetStore::Residency outside = from_file.residency(bytes.size(), 8);
        const AssetStore::Residency none = from_file.residency(0, 0);
#if defined(__linux__)
        passed &= expect(whole.pages >= 1u && whole.cold == 0u, "a store's pages just read are not cold");
#else
        passed &= expect(whole.pages == 0u && whole.cold == 0u, "residency is 0 of 0 where it is not counted");
#endif
        passed &= expect(outside.pages == 0u && outside.cold == 0u && none.pages == 0u && none.cold == 0u,
                         "residency outside the store or of no bytes is 0 of 0");
    }
    std::filesystem::remove(path);
#if defined(__linux__)
    // A read ahead larger than the kernel's window of one request (N-1083): the same store with 32 MB between its header
    // and its index, its pages dropped from the file cache, then read ahead whole: every page comes in, not only the first
    // window's (the tablet read 1 MB of each archive asked whole before the advice went in pieces; WSL's disk reads 8 MB).
    {
        constexpr std::size_t kFiller = std::size_t{32} << 20u;
        std::vector<std::uint8_t> big = bytes;
        big.insert(big.begin() + 64, kFiller, std::uint8_t{0x5A});
        for (const std::size_t at : {std::size_t{16}, std::size_t{24}, std::size_t{32}}) {
            std::uint64_t offset = 0;
            std::memcpy(&offset, big.data() + at, sizeof(offset));
            offset += kFiller;
            std::memcpy(big.data() + at, &offset, sizeof(offset));
        }
        const auto big_path = galaxy::test_temp_path("nebula_asset_store_ahead.pak");
        std::ofstream(big_path, std::ios::binary).write(reinterpret_cast<const char*>(big.data()), static_cast<std::streamsize>(big.size()));
        const int file = ::open(big_path.c_str(), O_RDONLY | O_CLOEXEC);
        passed &= expect(file >= 0, "the large store's file opens");
        if (file >= 0) {
            (void)fdatasync(file);
            (void)posix_fadvise(file, 0, 0, POSIX_FADV_DONTNEED);
            ::close(file);
        }
        {
            AssetStore store;
            passed &= expect(store.open(big_path), "the large store opens");
            const AssetStore::Residency dropped = store.residency(64, kFiller);
            if (dropped.cold * 2u < dropped.pages) {
                // tmpfs and the like keep a file's pages whatever is asked: nothing to read ahead here.
                std::cout << "asset_store: the read ahead past one window is not checked here: the file system kept the file's pages ("
                          << dropped.cold << " of " << dropped.pages << " cold)\n";
            } else {
                store.read_ahead(64, kFiller);
                // The reads are queued, not waited for: up to 5 s for the last page.
                AssetStore::Residency ahead = store.residency(64, kFiller);
                for (int wait = 0; wait < 500 && ahead.cold != 0u; ++wait) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    ahead = store.residency(64, kFiller);
                }
                if (ahead.cold != 0u) {
                    std::cerr << "after the read ahead " << ahead.cold << " of " << ahead.pages << " pages are cold\n";
                }
                passed &= expect(ahead.pages == dropped.pages && ahead.cold == 0u,
                                 "a 32 MB read ahead brings in every page, past the kernel's window of one request");
            }
        }
        std::filesystem::remove(big_path);
    }
#endif

    // P-302: what a store's pages cost the process. The game reads its pak through one view of the whole file; each page read
    // comes into the process's resident memory (Activity Monitor's and ps's figure, what the M1 Max lab sampled: 4.0 to 9.3 GB
    // over 15 stages with a 4.0 GB pak) but is the file's, not the process's own (private bytes, Apple's physical footprint,
    // RssAnon: what the soak judges). A store with 96 MB between its header and its index, every page of that read through
    // the view: the resident figure rises by most of it and the process's own memory by none of it. Then a planted leak, 96 MB
    // allocated and written, which the process's own memory shows and the soak's judge (memory_rise) refuses.
    {
        constexpr std::size_t kFiller = std::size_t{96} << 20u;
        constexpr std::uint64_t kMiB = std::uint64_t{1} << 20u;
        // Written a piece at a time: a 96 MB buffer freed here would stay in Apple's allocator's cache of large blocks, still
        // counted in the footprint, and the planted leak below would take that block again and show no rise.
        std::vector<std::uint8_t> head(bytes.begin(), bytes.begin() + 64);
        for (const std::size_t at : {std::size_t{16}, std::size_t{24}, std::size_t{32}}) {
            std::uint64_t offset = 0;
            std::memcpy(&offset, head.data() + at, sizeof(offset));
            offset += kFiller;
            std::memcpy(head.data() + at, &offset, sizeof(offset));
        }
        const auto big_path = galaxy::test_temp_path("nebula_asset_store_memory.pak");
        {
            std::ofstream out(big_path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(head.data()), static_cast<std::streamsize>(head.size()));
            const std::vector<std::uint8_t> piece(std::size_t{1} << 20u, std::uint8_t{0xA5});
            for (std::size_t written = 0; written < kFiller; written += piece.size()) {
                out.write(reinterpret_cast<const char*>(piece.data()), static_cast<std::streamsize>(piece.size()));
            }
            out.write(reinterpret_cast<const char*>(bytes.data() + 64), static_cast<std::streamsize>(bytes.size() - 64u));
        }
        const std::optional<std::uint64_t> own_before = galaxy::own_memory_bytes();
        const std::optional<std::uint64_t> resident_before = galaxy::resident_memory_bytes();
        passed &= expect(own_before.has_value() && resident_before.has_value(), "the process's own and resident memory are read");
        {
            AssetStore store;
            passed &= expect(store.open(big_path), "the 96 MB store opens");
            const std::uint8_t* const view = store.map(64, kFiller);
            passed &= expect(view != nullptr, "the 96 MB store's filler is mapped");
            if (view != nullptr && own_before && resident_before) {
                std::uint64_t sum = 0u;
                for (std::size_t at = 0; at < kFiller; at += 4096u) {
                    sum += *static_cast<const volatile std::uint8_t*>(view + at);
                }
                passed &= expect(sum == std::uint64_t{0xA5} * (kFiller / 4096u), "every page of the view reads the file's byte");
                const std::uint64_t own_after = galaxy::own_memory_bytes().value_or(0u);
                const std::uint64_t resident_after = galaxy::resident_memory_bytes().value_or(0u);
                const std::uint64_t own_rise = own_after > *own_before ? own_after - *own_before : 0u;
                const std::uint64_t resident_rise = resident_after > *resident_before ? resident_after - *resident_before : 0u;
                std::cout << "asset_store: 96 MB read through the view: resident +" << resident_rise / kMiB << " MB, own +"
                          << own_rise / kMiB << " MB\n";
                passed &= expect(resident_rise >= 48u * kMiB, "a store's pages read through the view are resident");
#if NEBULA_THREAD_SANITIZER
                // TSan records each read in its shadow, anonymous memory the process owns: one shadow page for each page
                // read here (measured on Linux: own +96 MB for 96 MB read), so the file's pages cannot be told from it.
                std::cout << "asset_store: under the thread sanitizer the view's own-memory check is not made (its shadow "
                             "of each page read is the process's own)\n";
#else
                passed &= expect(own_rise <= 16u * kMiB, "a store's pages read through the view are not the process's own memory");
#endif
            }
        }
        std::filesystem::remove(big_path);
        // The planted leak: readings of the process's own memory before, during and after 96 MB is allocated and written a
        // page at a time (a value a page, so no page is left untouched or folded with another).
        std::vector<std::uint64_t> readings;
        for (int i = 0; i < 4; ++i) {
            readings.push_back(galaxy::own_memory_bytes().value_or(0u));
        }
        std::vector<std::uint8_t> leak(kFiller);
        for (std::size_t at = 0; at < leak.size(); at += 4096u) {
            leak[at] = static_cast<std::uint8_t>(1u + (at >> 12u) % 251u);
            if (at % (std::size_t{8} << 20u) == 0u) {
                readings.push_back(galaxy::own_memory_bytes().value_or(0u));
            }
        }
        for (int i = 0; i < 4; ++i) {
            readings.push_back(galaxy::own_memory_bytes().value_or(0u));
        }
        const std::uint64_t rise = galaxy::memory_rise(readings);
        std::cout << "asset_store: a planted leak of 96 MB: own memory rose " << rise / kMiB << " MB\n";
        passed &= expect(leak[4096] != 0u && rise >= 64u * kMiB && rise > 32u * kMiB,
                         "a planted leak of 96 MB is refused by the soak's judge (a rise over 32 MB)");
        // The judge itself: a flat series with a passing peak rises 0; a short one is not judged.
        const std::vector<std::uint64_t> flat = {100u, 100u, 101u, 900u, 100u, 99u, 100u, 100u};
        const std::vector<std::uint64_t> short_series = {1u, 2u, 900u};
        passed &= expect(galaxy::memory_rise(flat) <= 1u && galaxy::memory_rise(short_series) == 0u,
                         "the soak's judge passes a passing peak and judges no short series");
    }

    // A language pack: a mod's EuGerman on a US disc is a language the setting offers, and a file the pack leaves out
    // comes from the disc's own English.
    {
        const std::vector<Item> disc = {
            {"", "", 1, 1, 0, true},
            {"UsEnglish", "UsEnglish", 2, 2, 0, true},
            {"UsEnglish/LayoutData", "LayoutData", 4, 1, 1, true},
            {"UsEnglish/MessageData", "MessageData", 5, 1, 1, true},
            {"UsEnglish/LayoutData/Menu.arc", "Menu.arc", 0x2000, 10, 2, false},
            {"UsEnglish/MessageData/Message.arc", "Message.arc", 0x3000, 20, 3, false},
        };
        const std::vector<Item> pack = {
            {"", "", 1, 1, 0, true},
            {"EuGerman", "EuGerman", 2, 1, 0, true},
            {"EuGerman/MessageData", "MessageData", 3, 1, 1, true},
            {"EuGerman/MessageData/Message.arc", "Message.arc", 0x100, 30, 2, false},
        };
        const std::vector<std::uint8_t> disc_bytes = store_of(disc);
        const std::vector<std::uint8_t> pack_bytes = store_of(pack);
        const auto pack_path = galaxy::test_temp_path("nebula_asset_store_pack.pak");
        std::ofstream(pack_path, std::ios::binary)
            .write(reinterpret_cast<const char*>(pack_bytes.data()), static_cast<std::streamsize>(pack_bytes.size()));
        {
            // The store maps the pack's file until it goes.
            AssetStore game;
            passed &= expect(game.load(disc_bytes.data(), disc_bytes.size()) && game.attach_overlay(pack_path), "a disc and a language pack");
            passed &= expect(game.language_folders() == std::vector<std::string>{"UsEnglish", "EuGerman"},
                             "the pack's language is listed after the disc's");
            const auto message = game.find("EuGerman/MessageData/Message.arc");
            passed &= expect(message && message->length == 30, "the pack's own text");
            const auto menu = game.find("/EuGerman/LayoutData/Menu.arc");
            passed &= expect(menu && menu->length == 10, "a file the pack leaves out is the disc's English one");
            passed &= expect(!game.find("EuGerman/LayoutData/None.arc") && !game.find("UsEnglish/None.arc") &&
                                 !game.find("EuFrench/LayoutData/Menu.arc"),
                             "only files the disc has, and only for a language a mod adds");
        }
        std::filesystem::remove(pack_path);
    }

    // Dev Mode's tables or messages reload: the mods cooked again stand for the attached store. A find gives the new
    // files and no longer a file the new cook lacks; what was found before still reads its old bytes.
    {
        const auto image_with = [](const std::vector<Item>& items, std::string_view bytes) {
            std::vector<std::uint8_t> image = store_of(items);
            image.resize(0x1000);
            image.insert(image.end(), bytes.begin(), bytes.end());
            return image;
        };
        const auto write_store = [](const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        };
        const auto text_at = [](const AssetStore& store, const galaxy::assets::Entry& entry) {
            std::string text(static_cast<std::size_t>(entry.length), '\0');
            return store.read(entry.position, text.size(), text.data()) ? text : std::string("unread");
        };
        const std::vector<std::uint8_t> disc = image_with({
            {"", "", 1, 1, 0, true},
            {"UsEnglish", "UsEnglish", 2, 1, 0, true},
            {"UsEnglish/MessageData", "MessageData", 3, 1, 1, true},
            {"UsEnglish/MessageData/Message.arc", "Message.arc", 0x1000, 4, 2, false},
        }, "DISC");
        const auto mods_with = [&image_with](std::string_view message, bool gone) {
            std::vector<Item> items = {
                {"", "", 1, 1, 0, true},
                {"UsEnglish", "UsEnglish", 2, 1, 0, true},
                {"UsEnglish/MessageData", "MessageData", 3, gone ? 2u : 1u, 1, true},
                {"UsEnglish/MessageData/Message.arc", "Message.arc", 0x1000, message.size(), 2, false},
            };
            if (gone) items.push_back({"UsEnglish/MessageData/Gone.arc", "Gone.arc", 0x1000 + message.size(), 4, 2, false});
            return image_with(items, std::string(message) + (gone ? "GONE" : ""));
        };
        const auto first = galaxy::test_temp_path("nebula_asset_store_reload_1.pak");
        const auto second = galaxy::test_temp_path("nebula_asset_store_reload_2.pak");
        const auto third = galaxy::test_temp_path("nebula_asset_store_reload_3.pak");
        write_store(first, mods_with("OLD1", true));
        write_store(second, mods_with("NEW22", false));
        write_store(third, mods_with("NEW333", false));
        {
            AssetStore game;
            passed &= expect(game.load(disc.data(), disc.size()) && game.attach_overlay(first), "a disc and its mods");
            const auto old = game.find("UsEnglish/MessageData/Message.arc");
            const auto added = game.added_child("UsEnglish/MessageData", 0u);
            passed &= expect(old && text_at(game, *old) == "OLD1" && game.find("UsEnglish/MessageData/Gone.arc") && added &&
                                 std::string_view(added->name) == "Gone.arc",
                             "the mods' text and the file they add");
            passed &= expect(!game.replace_overlay(galaxy::test_temp_path("nebula_asset_store_reload_none.pak")) &&
                                 text_at(game, *game.find("UsEnglish/MessageData/Message.arc")) == "OLD1",
                             "a store that cannot be read changes nothing");
            passed &= expect(game.replace_overlay(second), "the mods cooked again replace them");
            const auto fresh = game.find("UsEnglish/MessageData/Message.arc");
            passed &= expect(fresh && text_at(game, *fresh) == "NEW22" && fresh->from_overlay, "a find gives the new text");
            passed &= expect(!game.find("UsEnglish/MessageData/Gone.arc") && !game.added_child("UsEnglish/MessageData", 0u),
                             "a file the new cook lacks is found no more, nor listed");
            const auto held = game.entry(old->index);
            passed &= expect(text_at(game, *old) == "OLD1" && held && held->length == 4u && text_at(game, *held) == "OLD1",
                             "what was found before reads its old bytes, by position and by index");
            const auto own = game.find_game("UsEnglish/MessageData/Message.arc");
            passed &= expect(own && text_at(game, *own) == "DISC" && game.language_folders() == std::vector<std::string>{"UsEnglish"},
                             "the game's own file and languages stand");
            passed &= expect(game.replace_overlay(third), "and again");
            const auto newest = game.find("UsEnglish/MessageData/Message.arc");
            passed &= expect(newest && text_at(game, *newest) == "NEW333" && text_at(game, *fresh) == "NEW22" &&
                                 text_at(game, *old) == "OLD1",
                             "each cook's own bytes, the newest found");
            AssetStore bare;
            passed &= expect(bare.load(disc.data(), disc.size()) && !bare.replace_overlay(second) &&
                                 text_at(bare, *bare.find("UsEnglish/MessageData/Message.arc")) == "DISC",
                             "no mods attached: nothing to replace");
        }
        std::filesystem::remove(first);
        std::filesystem::remove(second);
        std::filesystem::remove(third);
    }

    // The validator's view of the game (luma_game_store.h): the same answers as LumaLink's PakStore.
    {
        const std::vector<Item> game = {
            {"", "", 1, 1, 0, true},
            {"StageData", "StageData", 2, 3, 0, true},
            {"StageData/EggStarGalaxyScenario", "EggStarGalaxyScenario", 5, 2, 1, true},
            {"StageData/Scenario", "Scenario", 0, 0, 1, true},
            {"StageData/HeavensDoorGalaxyScenario", "HeavensDoorGalaxyScenario", 0x4100, 8, 1, false},
            {"StageData/EggStarGalaxyScenario/ScenarioData.bcsv", "ScenarioData.bcsv", 0x4000, 12, 2, false},
            {"StageData/EggStarGalaxyScenario/Readme.txt", "Readme.txt", 0x4100, 8, 2, false},
        };
        std::vector<std::uint8_t> image = store_of(game);
        image.resize(0x4000);
        const std::uint8_t table_bytes[12] = {'N', 'T', 'B', 'L', 1, 2, 3, 4, 5, 6, 7, 8};
        image.insert(image.end(), table_bytes, table_bytes + 12);
        image.resize(0x4100);
        const std::uint8_t other_bytes[8] = {'N', 'T', 'B', 'X', 0, 0, 0, 0};
        image.insert(image.end(), other_bytes, other_bytes + 8);
        AssetStore assets;
        passed &= expect(assets.load(image.data(), image.size()), "the game for the validator's view loads");
        galaxy::LumaGameStoreView view(assets);
        const LumaGameStore* store = view.get();
        passed &= expect(store->size == sizeof(LumaGameStore) && store->context != nullptr && store->path && store->table &&
                             store->folder,
                         "the view gives its size and all three functions");
        const auto path_of = [store](const char* lower) {
            char out[64] = {};
            const std::uint32_t n = store->path(store->context, lower, out, sizeof(out));
            return n == 0 ? std::string("-") : std::string(out, n);
        };
        passed &= expect(path_of("stagedata/eggstargalaxyscenario/scenariodata.bcsv") ==
                             "StageData/EggStarGalaxyScenario/ScenarioData.bcsv",
                         "a lowercase path in the game's case");
        passed &= expect(path_of("stagedata/eggstargalaxy/eggstargalaxyscenario.arc/scenariodata.bcsv") ==
                             "StageData/EggStarGalaxyScenario/ScenarioData.bcsv",
                         "a disc path is the store's path");
        passed &= expect(path_of("/stagedata") == "StageData", "a leading '/' is the root");
        passed &= expect(path_of("") == "-" && path_of("stagedata/") == "-" && path_of("stagedata/./scenario") == "-" &&
                             path_of("stagedata/x/../scenario") == "-" && path_of("stagedata//scenario") == "-" &&
                             path_of("stagedata/none") == "-",
                         "no root, no '.', '..' or empty step, no trailing '/', nothing the game lacks");
        char small[4] = {};
        passed &= expect(store->path(store->context, "stagedata", small, sizeof(small)) == 9 && small[0] == '\0',
                         "a path longer than `out` gives its length and writes nothing");
        const std::uint8_t* got = nullptr;
        std::uint64_t size = 0;
        const char* at = nullptr;
        passed &= expect(store->table(store->context, "StageData/EggStarGalaxyScenario/ScenarioData.bcsv", &got, &size, &at) == 1 &&
                             size == 12 && got != nullptr && std::memcmp(got, "NTBL", 4) == 0 && got[11] == 8 &&
                             at != nullptr && std::strcmp(at, "StageData/EggStarGalaxyScenario/ScenarioData.bcsv") == 0,
                         "a cooked table's bytes and its store path");
        passed &= expect(store->table(store->context, "stagedata/eggstargalaxyscenario/readme.txt", &got, &size, &at) == 0 &&
                             got == nullptr && size == 0 && at == nullptr,
                         "a file that is no NTBL is no table");
        passed &= expect(store->table(store->context, "stagedata/eggstargalaxyscenario", &got, &size, &at) == 0 &&
                             store->table(store->context, "stagedata/none.bcsv", &got, &size, &at) == 0,
                         "a folder and a missing file are no table");
        std::string listed;
        const LumaFolderSink sink = [](void* context, const char* name, std::uint32_t is_folder) {
            *static_cast<std::string*>(context) += std::string(name) + (is_folder != 0 ? "/ " : " ");
        };
        passed &= expect(store->folder(store->context, "stagedata", sink, &listed) == 3 &&
                             listed == "EggStarGalaxyScenario/ Scenario/ HeavensDoorGalaxyScenario ",
                         "a folder's names in the game's case, in the store's order, folders marked");
        listed.clear();
        passed &= expect(store->folder(store->context, "/", sink, &listed) == 1 && listed == "StageData/ ", "the root's names");
        listed.clear();
        passed &= expect(store->folder(store->context, "stagedata/eggstargalaxyscenario/", sink, &listed) == 2 &&
                             listed == "ScenarioData.bcsv Readme.txt ",
                         "a folder with a trailing '/'");
        passed &= expect(store->folder(store->context, "stagedata/heavensdoorgalaxyscenario", sink, &listed) == -1 &&
                             store->folder(store->context, "nothing", sink, &listed) == -1,
                         "a file and a missing path are no folder");
    }

    // Two checks at once on one view (M-26): the path one was given is not the other's.
    {
        std::vector<std::uint8_t> image = store_of({{"", "", 1, 2, 0, true}, {"First.bcsv", "First.bcsv", 0x1000, 8, 0, false},
                                                    {"Second.bcsv", "Second.bcsv", 0x1000, 8, 0, false}});
        image.resize(0x1000);
        const std::uint8_t table_bytes[8] = {'N', 'T', 'B', 'L', 1, 2, 3, 4};
        image.insert(image.end(), table_bytes, table_bytes + 8);
        AssetStore assets;
        passed &= expect(assets.load(image.data(), image.size()), "the store of two tables loads");
        galaxy::LumaGameStoreView view(assets);
        const LumaGameStore* store = view.get();
        const std::uint8_t* its_table = nullptr;
        std::uint64_t its_length = 0;
        const char* first = nullptr;
        passed &= expect(store->table(store->context, "first.bcsv", &its_table, &its_length, &first) == 1, "one check asks for a table");
        const char* const given = first;
        std::string second;
        std::thread([store, &second] {
            const std::uint8_t* its_bytes = nullptr;
            std::uint64_t its_size = 0;
            const char* at = nullptr;
            if (store->table(store->context, "second.bcsv", &its_bytes, &its_size, &at) == 1 && at != nullptr) second = at;
        }).join();
        passed &= expect(second == "Second.bcsv" && given != nullptr && std::string(given) == "First.bcsv",
                         "another check's question leaves the first one's answer");
    }

    if (!passed) {
        return 1;
    }
    std::cout << "Asset store tests passed\n";
    return 0;
}
