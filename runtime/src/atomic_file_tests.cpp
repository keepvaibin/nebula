// Tests for galaxy/atomic_file.h: name collisions, a destination that cannot be replaced (Windows: held open without
// sharing; elsewhere: a folder in its place), an invalid parent. Both branches of atomic_file.cpp. Windows: a
// destination held open for a moment is replaced once it is let go (the retries), one held through every retry is
// not, and the replaced file never keeps the temporary attribute. Both: a dead writer's siblings are cleaned.
#include "galaxy/atomic_file.h"
#include "galaxy/test_files.h"
#include "galaxy/test_temp.h"
#include "galaxy/ui/settings_journal.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#else
#include <unistd.h>
#endif

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <chrono>
#include <new>
#include <string>
#include <thread>

namespace {

// The writer's temporary names hold the process id (atomic_file.cpp make_sibling_temp_path).
std::string process_id_text() {
#if defined(_WIN32)
    return std::to_string(GetCurrentProcessId());
#else
    return std::to_string(getpid());
#endif
}

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {
        std::istreambuf_iterator<char>(file),
        std::istreambuf_iterator<char>()};
}

bool test_collision_exception_preserves_unowned_sibling(
    const std::filesystem::path& root) {
    // This runs before the ordinary writer uses sequence 1 in this process.
    const auto target = root / "collision-settings.ini";
    const auto collided = root / ("collision-settings.ini.tmp." + process_id_text() + ".1");
    std::filesystem::create_directories(root);
    {
        std::ofstream destination(target, std::ios::binary);
        destination << "old destination\n";
        std::ofstream sibling(collided, std::ios::binary);
        sibling << "preexisting sibling\n";
        if (!destination || !sibling) {
            return expect(false, "collision fixture files were created");
        }
    }
    bool collision_observed = false;
    const bool replaced =
        galaxy::io::detail::write_file_atomically_with_collision_hook(
            target,
            "new destination\n",
            [](void* user) {
                *static_cast<bool*>(user) = true;
                throw std::bad_alloc{};
            },
            &collision_observed);
    const bool passed = expect(
        !replaced && collision_observed &&
            read_text(target) == "old destination\n" &&
            read_text(collided) == "preexisting sibling\n",
        "exception after failed temp acquisition preserves both unowned sibling and destination");
    std::filesystem::remove(collided);
    return passed;
}

// A sibling name as the writer makes it, for process id `pid`.
std::filesystem::path sibling_for(const std::filesystem::path& destination, const std::string& pid, int sequence) {
    return destination.parent_path() / (destination.filename().string() + ".tmp." + pid + "." + std::to_string(sequence));
}

bool write_fixture(const std::filesystem::path& path, const char* text) {
    std::ofstream file(path, std::ios::binary);
    file << text;
    return static_cast<bool>(file);
}

bool test_temporary_names() {
    unsigned long long pid = 0u;
    bool passed = expect(galaxy::io::detail::parse_temporary_name("Nebula.sav.tmp.1234.7", pid) && pid == 1234u,
                         "a writer's sibling name gives its process id");
    passed &= expect(!galaxy::io::detail::parse_temporary_name(".tmp.1234.7", pid), "a sibling needs a name before .tmp.");
    passed &= expect(!galaxy::io::detail::parse_temporary_name("a.tmp.12x4.7", pid), "the process id is digits");
    passed &= expect(!galaxy::io::detail::parse_temporary_name("a.tmp.1234.", pid), "a sibling ends in a sequence");
    passed &= expect(!galaxy::io::detail::parse_temporary_name("a.tmp.1234.7.bak", pid), "nothing follows the sequence");
    passed &= expect(!galaxy::io::detail::parse_temporary_name("settings.ini", pid), "an ordinary name is not a sibling");
    passed &= expect(galaxy::io::detail::parse_temporary_name("x.tmp.1.tmp.55.2", pid) && pid == 55u,
                     "the last .tmp. names the writer");
    return passed;
}

// SV6: siblings a gone writer left are deleted; this process's fresh one, an ordinary file and a folder are kept.
bool test_stale_temporaries(const std::filesystem::path& root) {
    const auto folder = root / "stale";
    std::filesystem::create_directories(folder);
    const auto destination = folder / "achievements.ini";
    // No process has this id: Windows ids are multiples of 4 below 2^32, so this one never is; elsewhere it is
    // past every pid_t's range.
    const auto dead = sibling_for(destination, "4294967295", 1);
    const auto own_fresh = sibling_for(destination, process_id_text(), 900001);
    const auto own_before_start = sibling_for(destination, process_id_text(), 900002);
    const auto old = sibling_for(destination, process_id_text(), 900003);
    const auto ordinary = folder / "achievements.ini";
    const auto lookalike = folder / "achievements.ini.tmp.12a.1";
    const auto folder_sibling = sibling_for(destination, "4294967295", 2);
    // A file's time is of a clock that moves in steps of up to 16 ms, a process's start is exact: a file written in this
    // process's first milliseconds can have a time before its start.
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    bool passed = expect(write_fixture(dead, "dead") && write_fixture(own_fresh, "fresh") &&
                             write_fixture(own_before_start, "before") && write_fixture(old, "old") &&
                             write_fixture(ordinary, "keep") && write_fixture(lookalike, "keep"),
                         "stale fixture files were created");
    std::filesystem::create_directories(folder_sibling);
    const auto now = std::filesystem::file_time_type::clock::now();
    // 50 minutes ago: younger than an hour, but before this process started (only that rule deletes it).
    std::filesystem::last_write_time(own_before_start, now - std::chrono::minutes(50));
    std::filesystem::last_write_time(old, now - std::chrono::hours(25));
    const std::size_t removed = galaxy::io::remove_stale_temporaries(folder);
    passed &= expect(!std::filesystem::exists(dead), "a sibling whose process is gone is deleted");
    passed &= expect(!std::filesystem::exists(old), "a sibling older than an hour is deleted, whoever has its id");
    passed &= expect(!std::filesystem::exists(own_before_start),
                     "this process's id on a sibling written before this process started is a gone writer's");
    passed &= expect(std::filesystem::exists(own_fresh), "this process's own fresh sibling is kept (a write in flight)");
    passed &= expect(std::filesystem::exists(ordinary) && std::filesystem::exists(lookalike),
                     "files that are not a writer's siblings are kept");
    passed &= expect(std::filesystem::is_directory(folder_sibling), "a folder with a sibling's name is kept");
    passed &= expect(removed == 3u, "the cleanup counts what it deleted");
    passed &= expect(galaxy::io::remove_stale_temporaries(folder / "missing") == 0u, "a missing folder deletes nothing");
    std::filesystem::remove_all(folder);
    return passed;
}

#if defined(_WIN32)
struct RetryLog {
    unsigned retries = 0u;
    unsigned long last_error = 0u;
    HANDLE let_go_at_second = INVALID_HANDLE_VALUE;
};

HANDLE hold_without_delete_sharing(const std::filesystem::path& path) {
    return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                       nullptr);
}

// SV1, planted: another program holds the destination open until the second retry begins (told by time, it let go before
// the first try on a PC whose drive was busy). The replace is refused (a sharing violation), tried again 50 ms apart, and
// succeeds once the holder lets go; the old text is never half replaced.
bool test_transient_lock_retries(const std::filesystem::path& root) {
    const auto target = root / "transient.ini";
    bool passed = expect(galaxy::io::write_file_atomically(target, "generation=1\n"), "transient fixture written");
    HANDLE held = hold_without_delete_sharing(target);
    passed &= expect(held != INVALID_HANDLE_VALUE, "transient fixture is held open");
    RetryLog log;
    log.let_go_at_second = held;
    galaxy::io::detail::AtomicWriteHooks hooks;
    hooks.user = &log;
    hooks.on_replace_retry = [](void* user, unsigned retry, unsigned long error) {
        auto& entry = *static_cast<RetryLog*>(user);
        entry.retries = retry;
        entry.last_error = error;
        if (retry == 2u) (void)CloseHandle(entry.let_go_at_second);
    };
    const bool replaced = galaxy::io::detail::write_file_atomically_with_hooks(target, "generation=2\n", hooks);
    if (log.retries < 2u) (void)CloseHandle(held);
    passed &= expect(replaced && read_text(target) == "generation=2\n",
                     "a destination held open for a moment is replaced once it is let go");
    passed &= expect(log.retries == 2u, "the refused replace was tried again until the holder let go, and no more");
    passed &= expect(log.last_error == ERROR_SHARING_VIOLATION || log.last_error == ERROR_ACCESS_DENIED,
                     "the refusal retried is a sharing violation or access denied");
    return passed;
}

// SV1, the bound: a holder that never lets go makes the write fail after exactly kReplaceRetries retries, the old
// text intact and no sibling left.
bool test_held_lock_gives_up(const std::filesystem::path& root) {
    const auto target = root / "held.ini";
    bool passed = expect(galaxy::io::write_file_atomically(target, "generation=1\n"), "held fixture written");
    HANDLE held = hold_without_delete_sharing(target);
    passed &= expect(held != INVALID_HANDLE_VALUE, "held fixture is held open");
    RetryLog log;
    galaxy::io::detail::AtomicWriteHooks hooks;
    hooks.user = &log;
    hooks.on_replace_retry = [](void* user, unsigned retry, unsigned long error) {
        auto& entry = *static_cast<RetryLog*>(user);
        entry.retries = retry;
        entry.last_error = error;
    };
    const auto start = std::chrono::steady_clock::now();
    const bool replaced = galaxy::io::detail::write_file_atomically_with_hooks(target, "generation=2\n", hooks);
    const auto took = std::chrono::steady_clock::now() - start;
    if (held != INVALID_HANDLE_VALUE) (void)CloseHandle(held);
    passed &= expect(!replaced && read_text(target) == "generation=1\n",
                     "a destination held through every retry keeps its old text");
    passed &= expect(log.retries == galaxy::io::kReplaceRetries, "exactly kReplaceRetries retries before giving up");
    passed &= expect(took >= std::chrono::milliseconds(galaxy::io::kReplaceRetries * galaxy::io::kReplaceRetryDelayMs - 10u),
                     "the retries are spaced kReplaceRetryDelayMs apart");
    std::size_t siblings = 0u;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        unsigned long long pid = 0u;
        if (entry.path().filename().string().rfind("held.ini.", 0) == 0u &&
            galaxy::io::detail::parse_temporary_name(entry.path().filename(), pid)) {
            ++siblings;
        }
    }
    passed &= expect(siblings == 0u, "the write that gave up left no sibling");
    return passed;
}

// SV5: the replaced file does not keep the sibling's temporary attribute.
bool test_no_temporary_attribute(const std::filesystem::path& root) {
    const auto target = root / "attributes.ini";
    bool passed = expect(galaxy::io::write_file_atomically(target, "a=1\n"), "attribute fixture written");
    const DWORD attributes = GetFileAttributesW(target.c_str());
    passed &= expect(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_TEMPORARY) == 0u,
                     "the replaced file is not marked temporary");
    return passed;
}
#endif

// The four states a read ends in, the file held, cut at every length and damaged by a byte, and the good copy beside it.
bool test_file_states(const std::filesystem::path& root) {
    using galaxy::io::ReadResult;
    const auto folder = root / "states";
    std::filesystem::create_directories(folder);
    const auto file = folder / "store.ini";
    const std::string good = "count=1\nsound=yes\n";
    const auto sound = [&good](std::string_view text) { return text == good; };
    std::string read;
    std::error_code why;
    bool passed = expect(galaxy::io::read_file(file, read, &why) == ReadResult::Missing && !why &&
                             galaxy::io::look_at_file(file) == ReadResult::Missing &&
                             galaxy::io::look_at_file(folder) == ReadResult::Missing &&
                             galaxy::io::look_at_file(file / "below") == ReadResult::Missing,
                         "no file, a folder there and a path below no file are missing");
    galaxy::test::put_bytes(file, good);
    passed &= expect(galaxy::io::read_checked(file, read, sound) == ReadResult::Found && read == good &&
                         galaxy::io::look_at_file(file) == ReadResult::Found,
                     "a sound file is found");
    for (std::size_t length = 0; length < good.size(); ++length) {
        galaxy::test::put_bytes(file, good.substr(0, length));
        passed &= expect(galaxy::io::read_checked(file, read, sound) == ReadResult::Damaged && read == good.substr(0, length),
                         "a file cut at any length is damaged, not missing");
    }
    std::string flipped = good;
    flipped[3] ^= 1;
    galaxy::test::put_bytes(file, flipped);
    passed &= expect(galaxy::io::read_checked(file, read, sound) == ReadResult::Damaged, "a byte changed is damaged");

    const std::filesystem::path first = galaxy::io::keep_damaged(file, flipped);
    passed &= expect(first == folder / "store.ini.damaged" && read_text(first) == flipped, "a damaged file is kept beside it");
    passed &= expect(galaxy::io::keep_damaged(file, flipped) == first, "the same bytes are not kept twice");
    const std::filesystem::path second = galaxy::io::keep_damaged(file, "other");
    passed &= expect(second == folder / "store.ini.damaged-2" && read_text(first) == flipped && read_text(second) == "other",
                     "an earlier damaged file is never written over");

    galaxy::test::put_bytes(file, good);
    {
        galaxy::test::Held held(file);
        if (held.ok()) {
            const auto start = std::chrono::steady_clock::now();
            passed &= expect(galaxy::io::read_checked(file, read, sound, &why) == ReadResult::Held && read.empty() && why &&
                                 !why.message().empty(),
                             "a file another program holds is held, with the system's reason");
            passed &= expect(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(450),
                             "a held file is tried again for a short time first");
            passed &= expect(galaxy::io::look_at_file(file) == ReadResult::Found, "a held file is there");
        } else {
            std::cout << "not run: nothing holds a file from this user\n";
        }
    }
    {
        galaxy::test::Hidden hidden(file);
        if (hidden.ok()) {
            passed &= expect(galaxy::io::look_at_file(file, &why) == ReadResult::Held && why,
                             "a file the system gives no answer about is held, not missing");
            passed &= expect(galaxy::io::read_file(file, read) == ReadResult::Held, "and so is its read");
        } else {
            std::cout << "not run: nothing hides a file from this user\n";
        }
    }
    passed &= expect(galaxy::io::read_file(file, read) == ReadResult::Found && read == good, "it is read once it is let go");

    // A file held at its store's load is not written until the store has read it: by the writer and by the settings' commit.
    galaxy::io::hold_writes(file);
    passed &= expect(galaxy::io::writes_held(folder / "." / "store.ini") && !galaxy::io::write_file_atomically(file, "defaults") &&
                         read_text(file) == good,
                     "a file whose writes are held is not written over");
    const std::vector<galaxy::settings::StagedFile> staged = {{file, "defaults"}, {folder / "other.ini", "new"}};
    passed &= expect(galaxy::settings::commit_files(folder, staged) == galaxy::settings::Committed::No && read_text(file) == good &&
                         !std::filesystem::exists(folder / "other.ini") &&
                         !std::filesystem::exists(folder / galaxy::settings::kJournalName),
                     "a commit that holds such a file changes nothing");
    galaxy::io::allow_writes(file);
    passed &= expect(galaxy::settings::commit_files(folder, staged) == galaxy::settings::Committed::Yes &&
                         read_text(file) == "defaults",
                     "once the store has read it, it is written");

    // A commit's journal that cannot be read is not an empty one: it stays, and is finished at the next try.
    const auto journal = folder / galaxy::settings::kJournalName;
    galaxy::test::put_bytes(folder / "store.ini.new", "committed");
    galaxy::test::put_bytes(journal, "=store.ini\n");
    {
        galaxy::test::Held held(journal);
        if (held.ok()) {
            passed &= expect(!galaxy::settings::finish_commit(folder), "a held journal is not finished");
        }
    }
    passed &= expect(std::filesystem::exists(journal) && galaxy::settings::finish_commit(folder) &&
                         read_text(file) == "committed" && !std::filesystem::exists(journal),
                     "and its commit is finished once it can be read");
    std::filesystem::remove_all(folder);
    return passed;
}

}  // namespace

#if defined(_WIN32)
// What was just written is held for a moment by a virus scanner: a move waits for it, for as long as it was given in all.
bool test_moves_wait(const std::filesystem::path& root) {
    using galaxy::io::Patience;
    using std::chrono::milliseconds;
    bool passed = true;
    std::error_code error;
    const std::filesystem::path pack = root / "moved" / "pack";
    std::filesystem::create_directories(pack);
    galaxy::test::put_bytes(pack / "a.dds", "first");
    galaxy::test::put_bytes(pack / "b.dds", "second");
    for (const bool folder : {false, true}) {
        const std::filesystem::path from = folder ? pack : pack / "a.dds";
        const std::filesystem::path to = folder ? root / "moved" / "placed" : pack / "c.dds";
        const std::filesystem::path scanned = folder ? pack / "b.dds" : from;
        const std::string what = folder ? "a folder with a held file" : "a held file";
        {
            galaxy::test::Held held(scanned);
            Patience little{milliseconds(200)};
            galaxy::io::move_path(from, to, error, little);
            passed &= expect(held.ok() && error && little.left == milliseconds(0) && std::filesystem::exists(from) && !std::filesystem::exists(to),
                             (what + " that stays held is left where it is").c_str());
            galaxy::io::move_path(from, to, error, little);
            passed &= expect(static_cast<bool>(error), (what + ": with the patience used up nothing more is waited for").c_str());
        }
        // Let go only once the first try was refused: no clock decides.
        auto held = std::make_unique<galaxy::test::Held>(scanned);
        Patience patience;
        unsigned tries = 0u;
        galaxy::io::patiently(patience, error, [&](std::error_code& said) {
            std::filesystem::rename(from, to, said);
            if (++tries == 2u) held.reset();
        });
        passed &= expect(!error && tries == 3u && patience.left == Patience{}.left - milliseconds(150) && !std::filesystem::exists(from) &&
                             std::filesystem::exists(to),
                         (what + " is moved once it is let go").c_str());
    }
    passed &= expect(galaxy::test::bytes_of(root / "moved" / "placed" / "c.dds") == "first" &&
                         galaxy::test::bytes_of(root / "moved" / "placed" / "b.dds") == "second",
                     "and whole");
    Patience unused;
    galaxy::io::move_path(root / "moved" / "nothing", root / "moved" / "there", error, unused);
    passed &= expect(error && unused.left == Patience{}.left, "a file that is not there is not waited for");
    return passed;
}
#endif

int main() {
    bool passed = true;
    const std::filesystem::path root = galaxy::test_temp_path("galaxy_atomic_file_tests");
    std::filesystem::remove_all(root);  // left by an earlier run that had this process id
    const std::filesystem::path target = root / "settings.ini";
    if (!std::filesystem::create_directory(root)) {
        std::cerr << "FAILED: fixture directory was not newly created\n";
        return 1;
    }

    passed &= test_collision_exception_preserves_unowned_sibling(root);
    passed &= test_temporary_names();
    passed &= test_stale_temporaries(root);
    passed &= test_file_states(root);
#if defined(_WIN32)
    passed &= test_transient_lock_retries(root);
    passed &= test_held_lock_gives_up(root);
    passed &= test_no_temporary_attribute(root);
    passed &= test_moves_wait(root);
#endif

    passed &= expect(
        galaxy::io::write_file_atomically(target, "version=old\n"),
        "initial atomic write succeeds");

#if defined(_WIN32)
    HANDLE locked = CreateFileW(
        target.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    passed &= expect(locked != INVALID_HANDLE_VALUE, "test target is locked");
    passed &= expect(
        !galaxy::io::write_file_atomically(target, "version=new\n") &&
            read_text(target) == "version=old\n",
        "replace failure preserves the complete old destination");
    if (locked != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(locked);
    }
#else
    // rename over an open file succeeds here; over a folder holding a file it fails, and the folder stays.
    const auto occupied = root / "occupied.ini";
    std::filesystem::create_directories(occupied / "inside");
    passed &= expect(
        !galaxy::io::write_file_atomically(occupied, "version=new\n") &&
            std::filesystem::is_directory(occupied / "inside"),
        "replace failure leaves what is at the destination");
    std::filesystem::remove_all(occupied);
#endif

    std::size_t temporary_count = 0u;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        if (entry.path().filename().wstring().find(L".tmp.") !=
            std::wstring::npos) {
            ++temporary_count;
        }
    }
    passed &= expect(
        temporary_count == 0u,
        "failed replacement removes its sibling temporary file");
    passed &= expect(
        galaxy::io::write_file_atomically(target, "version=new\n") &&
            read_text(target) == "version=new\n",
        "atomic replacement succeeds after the destination unlocks");

    const std::filesystem::path blocking_parent = root / "not-a-directory";
    {
        std::ofstream file(blocking_parent, std::ios::binary);
        file << "block";
    }
    passed &= expect(
        !galaxy::io::write_file_atomically(
            blocking_parent / "settings.ini",
            "unreachable=1\n"),
        "invalid parent fails without replacing another path");

    std::filesystem::remove_all(root);
    if (!passed) {
        return 1;
    }
    std::cout << "Atomic settings file tests passed\n";
    return 0;
}
