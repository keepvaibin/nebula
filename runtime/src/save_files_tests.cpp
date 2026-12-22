// Tests for galaxy/save_files.h: a save written and read back whole, replaced by a shorter one, a buffer too small,
// missing files, deletes, and names that would leave the save folder. The backups spaced in time (SV4) and a crashed
// write's sibling cleaned at the folder's first use (SV6).
#include "galaxy/save_files.h"
#include "galaxy/test_files.h"
#include "galaxy/test_temp.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <time.h>
#endif

namespace {

// The calling thread's processor time so far.
std::chrono::nanoseconds thread_cpu_time() {
#if defined(_WIN32)
    FILETIME created, exited, kernel, user;
    GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user);
    const auto ticks = [](FILETIME t) { return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return std::chrono::nanoseconds((ticks(kernel) + ticks(user)) * 100u);
#else
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return std::chrono::seconds(t.tv_sec) + std::chrono::nanoseconds(t.tv_nsec);
#endif
}

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

}  // namespace

int main() {
    using namespace galaxy::saves;
    namespace fs = std::filesystem;
    bool passed = true;
    const fs::path root = galaxy::test_temp_path("galaxy_save_files_tests");
    fs::remove_all(root);  // left by an earlier run that had this process id
    // The save folder does not exist until the first save.
    const fs::path folder = root / "title" / "data";

    constexpr std::uint32_t kSaveSize = 4096;
    std::array<unsigned char, kSaveSize> save{};
    for (std::uint32_t i = 0; i < kSaveSize; i++) {
        save[i] = static_cast<unsigned char>(i * 37u);  // zero bytes and every value, as a binary save holds
    }
    constexpr std::uint32_t kBufferSize = 8192;
    std::array<unsigned char, kBufferSize> buffer{};
    std::uint32_t length = 0;

    passed &= expect(read(folder, "GameData.bin", buffer.data(), kBufferSize, &length) == kNoFile,
                     "reading before the first save finds no file");
    passed &= expect(write(folder, "GameData.bin", save.data(), kSaveSize) == kDone,
                     "the first save creates the folder and the file");
    passed &= expect(read(folder, "GameData.bin", buffer.data(), kBufferSize, &length) == kDone &&
                         length == kSaveSize && std::memcmp(buffer.data(), save.data(), kSaveSize) == 0,
                     "the save reads back whole");

    passed &= expect(write(folder, "GameData.bin", save.data(), 100) == kDone &&
                         read(folder, "GameData.bin", buffer.data(), kBufferSize, &length) == kDone && length == 100,
                     "a shorter save replaces the whole file");
    std::size_t files = 0;
    for (const auto& entry : fs::directory_iterator(folder)) {
        // The game's own copies of its last saves (GameData.bin.1, .2) are kept on purpose.
        const std::string name = entry.path().filename().string();
        files += name == "GameData.bin.1" || name == "GameData.bin.2" ? 0u : 1u;
    }
    passed &= expect(files == 1, "a save leaves no temporary file beside it");

    length = 0;
    passed &= expect(read(folder, "GameData.bin", buffer.data(), 99, &length) == kTooLarge && length == 100,
                     "a buffer too small is refused with the file's length");

    for (const char* name : {"", ".", "..", "../GameData.bin", "a/b", "a\\b", "C:GameData.bin"}) {
        passed &= expect(write(folder, name, save.data(), 16) == kFailed && read(folder, name, buffer.data(),
                         kBufferSize, &length) == kFailed && remove(folder, name) == kFailed,
                         "a name that is not a plain file name is refused");
    }
    passed &= expect(!fs::exists(root / "title" / "GameData.bin"), "nothing is written outside the save folder");

    passed &= expect(remove(folder, "GameData.bin") == kDone, "a save is deleted");
    passed &= expect(remove(folder, "GameData.bin") == kNoFile &&
                         read(folder, "GameData.bin", buffer.data(), kBufferSize, &length) == kNoFile,
                     "a deleted save is gone");

    // Mods' global files (services/save.md 7): "luma/<plain name>" only, and written without backups.
    passed &= expect(mod_file_name("luma/gold-flower.bin") == "gold-flower.bin", "a mod's file name is its plain name");
    for (const char* name : {"luma/", "luma", "luma/../Nebula.sav", "luma/a/b.bin", "Luma/a.bin", "lumax/a.bin",
                             "GameData.bin", "luma/.."}) {
        passed &= expect(mod_file_name(name).empty(), name);
    }
    // save.game's offer (services/save.md 8): the replaced file's copy, "luma/replaced/<plain name>" only.
    passed &= expect(replaced_file_name("luma/replaced/2026-11-12-031500-file2.bin") == "2026-11-12-031500-file2.bin",
                     "a replaced file's name is its plain name");
    passed &= expect(mod_file_name("luma/replaced/a.bin").empty(), "a replaced file is not a mod's global file");
    for (const char* name : {"luma/replaced/", "luma/replaced", "luma/replaced/../a.bin", "luma/replaced/a/b.bin",
                             "luma/replacedx/a.bin", "luma/Replaced/a.bin", "luma/a.bin", "replaced/a.bin",
                             "luma/replaced/.."}) {
        passed &= expect(replaced_file_name(name).empty(), name);
    }
    const fs::path mods = folder / std::string(kModFolder);
    fs::create_directories(mods);
    passed &= expect(write(mods, "m.bin", save.data(), 16, Backups::kNone) == kDone &&
                         write(mods, "m.bin", save.data() + 16, 8, Backups::kNone) == kDone,
                     "a mod's file is written twice");
    passed &= expect(read(mods, "m.bin", buffer.data(), kBufferSize, &length) == kDone && length == 8 &&
                         std::memcmp(buffer.data(), save.data() + 16, 8) == 0,
                     "the second write is read back whole");
    passed &= expect(!fs::exists(mods / "m.bin.1") && !fs::exists(mods / "m.bin.2"), "no backups beside a mod's file");

    // A newer build's file (P-079): the same tag, a higher format word. Kept as <name>.v<format> before the first
    // write over it, and kept as it was through every later write (the two backups would rotate it out after two).
    const auto header = [](std::uint32_t format, unsigned char fill) {
        std::array<unsigned char, 32> bytes{};
        std::memcpy(bytes.data(), "NBSV", 4);
        for (int i = 0; i < 4; i++) bytes[4 + i] = static_cast<unsigned char>(format >> (8 * i));
        for (std::size_t i = 8; i < bytes.size(); i++) bytes[i] = fill;
        return bytes;
    };
    const auto newer = header(6, 0x66);
    const auto ours = header(5, 0x55);
    const auto older = header(4, 0x44);
    const fs::path newerFolder = root / "newer";
    passed &= expect(write(newerFolder, "Nebula.sav", newer.data(), 32) == kDone, "a newer build's save is on the drive");
    for (int i = 0; i < 3; i++) {
        passed &= expect(write(newerFolder, "Nebula.sav", ours.data(), 32) == kDone, "this build saves three times");
    }
    passed &= expect(read(newerFolder, "Nebula.sav.v6", buffer.data(), kBufferSize, &length) == kDone && length == 32 &&
                         std::memcmp(buffer.data(), newer.data(), 32) == 0,
                     "the newer save is kept whole as Nebula.sav.v6");
    passed &= expect(read(newerFolder, "Nebula.sav.1", buffer.data(), kBufferSize, &length) == kDone &&
                         std::memcmp(buffer.data(), newer.data(), 32) == 0,
                     "the session backup is the file from before this session's first write over it");
    passed &= expect(!fs::exists(newerFolder / "Nebula.sav.2"), "no day backup from a first session");

    // An older format the game converted (G8.1b: Nebula.sav version 4, its files in the console's chunk layout): kept as
    // Nebula.sav.v4 at the game's first write over it, and kept as it was through every later write.
    const fs::path olderFolder = root / "older";
    passed &= expect(write(olderFolder, "Nebula.sav", older.data(), 32) == kDone, "a version 4 save is on the drive");
    for (int i = 0; i < 3; i++) {
        passed &= expect(write(olderFolder, "Nebula.sav", ours.data(), 32) == kDone, "the converted save is written three times");
    }
    passed &= expect(read(olderFolder, "Nebula.sav.v4", buffer.data(), kBufferSize, &length) == kDone && length == 32 &&
                         std::memcmp(buffer.data(), older.data(), 32) == 0,
                     "the version 4 save is kept whole as Nebula.sav.v4");
    passed &= expect(read(olderFolder, "Nebula.sav", buffer.data(), kBufferSize, &length) == kDone && length == 32 &&
                         std::memcmp(buffer.data(), ours.data(), 32) == 0,
                     "Nebula.sav is the converted save");

    // The same format, and another tag, are written over with nothing kept aside.
    const fs::path sameFolder = root / "same";
    passed &= expect(write(sameFolder, "Nebula.sav", ours.data(), 32) == kDone &&
                         write(sameFolder, "Nebula.sav", ours.data(), 32) == kDone &&
                         write(sameFolder, "GameData.bin", newer.data(), 32) == kDone &&
                         write(sameFolder, "GameData.bin", save.data(), 32) == kDone,
                     "the same format, and another tag, are written over");
    passed &= expect(!fs::exists(sameFolder / "Nebula.sav.v5") && !fs::exists(sameFolder / "GameData.bin.v6"),
                     "only another format of the same tag is kept aside");

    // libc++ without atomic_ref: the compiler's builtin, the same acquire load (async_read_tests.cpp).
    const auto acquire_status = [](std::int32_t& word) {
#if defined(__cpp_lib_atomic_ref)
        return std::atomic_ref<std::int32_t>(word).load(std::memory_order_acquire);
#else
        return __atomic_load_n(&word, __ATOMIC_ACQUIRE);
#endif
    };
    // A request's result reaches the game's thread through the status word (store_status, a release store): a reader
    // that sees the result sees the buffer the worker wrote before it. The game never waits on the word (G8.2); it
    // reads it each step.
    {
        constexpr std::int32_t kPending = 1;
        std::int32_t status = kPending;
        std::array<std::uint8_t, 64> written{};
        std::atomic<bool> seen_whole{false};
        std::thread reader([&] {
            while (acquire_status(status) == kPending) std::this_thread::yield();
            bool whole = true;
            for (const std::uint8_t b : written) whole &= b == 0x5A;
            seen_whole.store(whole);
        });
        written.fill(0x5A);
        store_status(&status, kDone);
        reader.join();
        passed &= expect(status == kDone && seen_whole.load(), "the result is stored after the buffer it describes");
    }

    // The exit's wait (P-272): bounded by slices; past each, the player waits on or quits; with no one to ask, it ends at
    // the unasked bound. A save that never ends (a drive that stopped answering) holds the exit no longer than that.
    {
        using std::chrono::milliseconds;
        const milliseconds slice{5000};
        const milliseconds unasked{30000};
        int slices = 0;
        int asked = 0;
        const auto never = [&](milliseconds) { ++slices; return false; };
        const auto after = [&](int n) { return [&slices, n](milliseconds) { return ++slices >= n; }; };
        passed &= expect(wait_at_exit(after(1), [&] { ++asked; return ExitAnswer::kWait; }, slice, unasked) && slices == 1 &&
                             asked == 0,
                         "exit: a save that ends within the first slice is not asked about");
        slices = asked = 0;
        passed &= expect(!wait_at_exit(never, [&] { ++asked; return ExitAnswer::kQuit; }, slice, unasked) && slices == 1 &&
                             asked == 1,
                         "exit: a stuck save; the player quits after one slice");
        slices = asked = 0;
        int answers = 0;
        passed &= expect(wait_at_exit(after(3), [&] { ++asked; return ++answers < 9 ? ExitAnswer::kWait : ExitAnswer::kQuit; },
                                      slice, unasked) &&
                             slices == 3 && asked == 2,
                         "exit: the player waits on and the save ends");
        slices = asked = 0;
        passed &= expect(!wait_at_exit(never, [&] { ++asked; return ExitAnswer::kCannotAsk; }, slice, unasked) &&
                             slices == 6 && asked == 6,
                         "exit: with no one to ask, the wait ends at the unasked bound (6 slices of 5 s)");
    }

    // SV4: the backups are spaced in time. A save's text: one byte, its number.
    {
        const fs::path spaced = root / "spaced";
        const auto save_number = [&](unsigned char n) {
            const unsigned char bytes[1] = {n};
            return write(spaced, "Nebula.sav", bytes, 1) == kDone;
        };
        const auto holds = [&](const char* name, unsigned char n) {
            std::uint32_t got = 0;
            return read(spaced, name, buffer.data(), kBufferSize, &got) == kDone && got == 1 && buffer[0] == n;
        };
        detail::forget_session_backups_for_tests();
        passed &= expect(save_number(1) && !fs::exists(spaced / "Nebula.sav.1"), "SV4: a first save has nothing to back up");
        passed &= expect(save_number(2) && holds("Nebula.sav.1", 1) && !fs::exists(spaced / "Nebula.sav.2"),
                         "SV4: the session's first write over the file backs it up");
        passed &= expect(save_number(3) && save_number(4) && holds("Nebula.sav.1", 1),
                         "SV4: quick saves in one session leave the session backup as it was");
        detail::forget_session_backups_for_tests();  // the next session
        passed &= expect(save_number(5) && holds("Nebula.sav.1", 4) && holds("Nebula.sav.2", 1),
                         "SV4: the next session backs up its first file; the earlier backup becomes the day backup");
        detail::forget_session_backups_for_tests();
        passed &= expect(save_number(6) && holds("Nebula.sav.1", 5) && holds("Nebula.sav.2", 1),
                         "SV4: a session the same day leaves the day backup as it was");
        // The day backup made two days ago: the next session's first write moves the session backup into it.
        fs::last_write_time(spaced / "Nebula.sav.2", fs::file_time_type::clock::now() - std::chrono::hours(48));
        detail::forget_session_backups_for_tests();
        passed &= expect(save_number(7) && holds("Nebula.sav.1", 6) && holds("Nebula.sav.2", 5),
                         "SV4: a day backup a day older than the session backup takes it");
        passed &= expect(holds("Nebula.sav", 7), "SV4: the file is the last save");
        std::size_t siblings = 0;
        for (const auto& entry : fs::directory_iterator(spaced)) {
            siblings += entry.path().filename().string().find(".tmp.") != std::string::npos ? 1u : 0u;
        }
        passed &= expect(siblings == 0u, "SV4: the backups leave no temporary file");
    }

    // N-03: a damaged save is never a backup. A save as the game writes it: tag, format 5, CRC of the rest, count, then `n`.
    {
        const fs::path folder_of = root / "damaged";
        const auto whole_save = [](unsigned char n) {
            std::string s("NBSV\x05\0\0\0\0\0\0\0\0\0\0\0", 16);
            s += std::string(40, static_cast<char>(n));
            std::uint32_t crc = 0xFFFFFFFFu;
            for (std::size_t i = 16; i < s.size(); ++i) {
                crc ^= static_cast<unsigned char>(s[i]);
                for (int bit = 0; bit < 8; ++bit) crc = (crc & 1u) != 0u ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
            }
            crc = ~crc;
            for (std::size_t i = 0; i < 4; ++i) s[8 + i] = static_cast<char>(crc >> (8 * i));
            return s;
        };
        const auto put = [&](const std::string& s) {
            return write(folder_of, "Nebula.sav", s.data(), static_cast<std::uint32_t>(s.size())) == kDone;
        };
        const auto text = [&](const char* name) {
            std::ifstream in(folder_of / name, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {});
        };
        const auto damage = [&](const std::string& s) { std::ofstream(folder_of / "Nebula.sav", std::ios::binary) << s; };
        detail::forget_session_backups_for_tests();
        passed &= expect(put(whole_save(1)) && put(whole_save(2)) && text("Nebula.sav.1") == whole_save(1), "N-03: a whole save is backed up");
        std::string bad = whole_save(3);
        bad[30] = static_cast<char>(bad[30] ^ 1);
        for (const std::string& broken : {bad, whole_save(3).substr(0, 40), std::string("NB"), std::string(60, '\0')}) {
            damage(broken);
            detail::forget_session_backups_for_tests();
            passed &= expect(put(whole_save(4)) && put(whole_save(5)) && text("Nebula.sav.1") == whole_save(1) && text("Nebula.sav.damaged") == broken &&
                                 text("Nebula.sav") == whole_save(5),
                             "N-03: a damaged save is kept beside the backups, and the newest whole backup stays for the session");
        }
        std::string later = whole_save(6);
        later[4] = 6;
        damage(later);
        detail::forget_session_backups_for_tests();
        passed &= expect(put(whole_save(7)) && text("Nebula.sav.1") == later, "N-03: a later format's save is not called damaged");
    }

    // N-28: a save that is a link: the file it names is written and backed up, and the link stays. (Windows makes links only for
    // accounts allowed to; the case is played where it can be.)
    {
        const fs::path linked = root / "linked", away = root / "synced";
        fs::create_directories(linked);
        fs::create_directories(away);
        std::ofstream(away / "Nebula.sav", std::ios::binary) << "old";
        std::error_code refused;
        fs::create_symlink(fs::path("..") / "synced" / "Nebula.sav", linked / "Nebula.sav", refused);
        if (!refused) {
            detail::forget_session_backups_for_tests();
            const auto text = [](const fs::path& p) {
                std::ifstream in(p, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(in), {});
            };
            passed &= expect(write(linked, "Nebula.sav", "newer", 5) == kDone && fs::is_symlink(linked / "Nebula.sav") &&
                                 text(away / "Nebula.sav") == "newer" && text(linked / "Nebula.sav.1") == "old",
                             "N-28: a linked save is written through its link and backed up");
            passed &= expect(write(linked, "Nebula.sav", "mod", 3, Backups::kNone) == kDone && !fs::is_symlink(linked / "Nebula.sav") &&
                                 text(away / "Nebula.sav") == "newer",
                             "N-28: a file without backups is not followed");
        }
    }

    // A save another program holds (a sync client, a virus scanner), or that the system gives no answer about (a
    // network drive), is not missing and not damaged (-4, NEBULA_SAVE_HELD), and it is not written over.
    {
        const fs::path busy = root / "busy";
        passed &= expect(write(busy, "Nebula.sav", save.data(), kSaveSize) == kDone, "held: the save is made");
        const std::string whole = galaxy::test::bytes_of(busy / "Nebula.sav");
        {
            galaxy::test::Held held(busy / "Nebula.sav");
            if (held.ok()) {
                const int got = read(busy, "Nebula.sav", buffer.data(), kBufferSize, &length);
                std::cout << "a held save reads as " << got << '\n';
                passed &= expect(got == -4, "a save another program holds is held, not damaged");
                passed &= expect(write(busy, "Nebula.sav", save.data(), 100) != kDone, "and it is not written over");
            } else {
                std::cout << "not run: nothing holds a file from this user\n";
            }
        }
        {
            galaxy::test::Hidden hidden(busy / "Nebula.sav");
            if (hidden.ok()) {
                const int got = read(busy, "Nebula.sav", buffer.data(), kBufferSize, &length);
                std::cout << "a save the system gives no answer about reads as " << got << '\n';
                passed &= expect(got == -4, "a save the system gives no answer about is held, not missing");
                passed &= expect(write(busy, "Nebula.sav", save.data(), 100) != kDone, "and it is not written over");
            } else {
                std::cout << "not run: nothing hides a file from this user\n";
            }
        }
        passed &= expect(galaxy::test::bytes_of(busy / "Nebula.sav") == whole &&
                             read(busy, "Nebula.sav", buffer.data(), kBufferSize, &length) == kDone && length == kSaveSize,
                         "once let go it reads back whole");
    }

    // SV6: a crashed write's sibling (its process gone) is deleted at the folder's first use in a session.
    {
        const fs::path crashed = root / "crashed";
        fs::create_directories(crashed);
        const fs::path stale = crashed / "Nebula.sav.tmp.4294967295.3";
        {
            std::ofstream out(stale, std::ios::binary);
            out << "half";
        }
        detail::forget_session_backups_for_tests();
        passed &= expect(read(crashed, "Nebula.sav", buffer.data(), kBufferSize, &length) == kNoFile && !fs::exists(stale),
                         "SV6: the first read in a folder deletes a crashed write's sibling");
    }

    std::error_code error;
    fs::remove_all(root, error);
    if (!passed) {
        return 1;
    }
    std::cout << "Save file tests passed\n";
    return 0;
}
