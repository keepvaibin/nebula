// Stats: counting, names, keeping them across sessions, the background write (galaxy/stats.h). Planted faults: a file
// locked at start is never written over and the session's counts are added to it later (RC1); a line that cannot be
// read keeps its text and its backup's count (RC2).
#include "galaxy/stats.h"
#include "galaxy/test_temp.h"
#include "galaxy/test_wait.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#endif

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

namespace {
int s_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

std::string read(const std::filesystem::path& path) {
    std::ifstream in(path);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_text(const std::filesystem::path& path, const char* text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::filesystem::path backup_of(const std::filesystem::path& path) {
    std::filesystem::path backup = path;
    backup += ".bak";
    return backup;
}

void planted_faults(const std::filesystem::path& path) {
    namespace st = galaxy::stats;
    std::filesystem::remove(path);
    std::filesystem::remove(backup_of(path));
#if defined(_WIN32)
    // RC1, planted: lifetime counts in the file, held open with no sharing at start. The session's counts are never
    // written over it; once it can be read they are added to the file's.
    write_text(path, "coins=500\njumps=900\n");
    {
        HANDLE held = CreateFileW(path.c_str(), GENERIC_READ, 0u, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        expect(held != INVALID_HANDLE_VALUE, "RC1: the file is held with no sharing");
        st::set_path_for_tests(path);
        st::add("jumps", 5);
        st::add("spins", 2);
        st::flush();
        if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
        expect(read(path) == "coins=500\njumps=900\n", "RC1: a file that could not be read is never written over");
        st::flush();
        expect(read(path) == "coins=500\njumps=905\nspins=2\n", "RC1: once it can be read, the session's counts are added to it");
        expect(st::get("jumps") == 905u && st::get("coins") == 500u, "RC1: and the counts in memory are the sums");
    }
#endif
    // RC2, planted: one line cut short. Its text is kept under [kept], its name takes the backup's count (not 0), and
    // the other lines are read as they are.
    write_text(path, "coins=500\njumps=905\nspins=2\n");
    std::filesystem::remove(backup_of(path));
    st::set_path_for_tests(path);
    expect(st::get("jumps") == 905u, "the clean file is read");
    expect(read(backup_of(path)) == "coins=500\njumps=905\nspins=2\n", "the clean file read becomes the backup");
    write_text(path, "coins=600\njumps=9x5\nspins=3\n");
    st::set_path_for_tests(path);
    expect(st::get("jumps") == 905u, "RC2: a line that cannot be read takes its backup's count, never 0");
    expect(st::get("coins") == 600u && st::get("spins") == 3u, "RC2: the good lines are read as they are");
    st::flush();
    expect(read(path) == "coins=600\njumps=905\nspins=3\n[kept]\njumps=9x5\n",
           "RC2: a clean file is written and the unreadable line kept as it was");
    expect(read(backup_of(path)) == "coins=500\njumps=905\nspins=2\n", "RC2: the damaged file never became the backup");
    st::set_path_for_tests(path);
    expect(st::get("jumps") == 905u && st::get("coins") == 600u, "RC2: the kept line is read back as kept, not as damage");
    // The file left empty, or cut off between two lines (or inside a number): every line it has reads, and it holds less
    // than its backup. It takes the backup's counts back, is kept aside and a clean file is written.
    {
        const std::string full = "coins=500\njumps=905\nspins=2\n";
        std::filesystem::path aside = path;
        aside += ".damaged";
        for (const char* cut : {"", "coins=500\n", "coins=500\njumps=90"}) {
            st::set_path_for_tests({});
            write_text(path, full.c_str());
            std::filesystem::remove(backup_of(path));
            std::filesystem::remove(aside);
            st::set_path_for_tests(path);
            (void)st::get("jumps");  // a clean read: the backup is made
            st::set_path_for_tests({});
            write_text(path, cut);
            st::set_path_for_tests(path);
            expect(st::get("coins") == 500u && st::get("jumps") == 905u && st::get("spins") == 2u,
                   "a file empty or cut between two lines takes its backup's counts back");
            st::flush();
            expect(read(path) == full, "and a clean file is written with them");
            expect(std::filesystem::exists(aside) && read(aside) == cut, "the cut file is kept aside");
            expect(read(backup_of(path)) == full, "and never becomes the backup");
        }
        std::filesystem::remove(aside);
    }
    st::set_path_for_tests(path);
    std::filesystem::remove(path);
    std::filesystem::remove(backup_of(path));
}
}  // namespace

int main() {
    namespace st = galaxy::stats;
    const std::filesystem::path path = galaxy::test_temp_path("nebula_stats_test.ini");
    std::filesystem::remove(path);
    std::filesystem::remove(backup_of(path));
    st::set_path_for_tests(path);

    expect(st::valid_name("jumps") && st::valid_name("play_seconds") && st::valid_name("a1"), "plain names");
    expect(!st::valid_name("") && !st::valid_name("Jumps") && !st::valid_name("a b") && !st::valid_name("a=b") &&
               !st::valid_name(std::string(33, 'a')),
           "bad names");
    expect(st::get("jumps") == 0u, "a counter starts at zero");
    st::add("jumps", 3);
    st::add("jumps", 4);
    st::add("coins", 10);
    st::add("bad name", 5);
    st::add("spins", 0);
    expect(st::get("jumps") == 7u && st::get("coins") == 10u, "counts add up");
    expect(st::get("bad name") == 0u && st::get("spins") == 0u, "bad names and zero deltas leave nothing");

    // The writer saves it on its own a moment later.
    const bool written = galaxy::test_wait([&] { return read(path) == "coins=10\njumps=7\n"; }, std::chrono::milliseconds(50));
    expect(written, "the background writer saves the counts");

    st::add("jumps", UINT64_MAX);
    expect(st::get("jumps") == UINT64_MAX, "a counter stops at its maximum");
    st::flush();
    expect(read(path) == "coins=10\njumps=18446744073709551615\n", "flush writes at once");

    st::set_path_for_tests(path);  // a new session reads the file
    expect(st::get("coins") == 10u && st::get("jumps") == UINT64_MAX, "kept across sessions");

    {
        std::ofstream out(path, std::ios::trunc);
        out << "coins=12\nnot a line\nBAD=4\nspins=x\ndeaths=2\n";
    }
    st::set_path_for_tests(path);
    expect(st::get("coins") == 12u && st::get("deaths") == 2u && st::get("spins") == 0u, "a damaged file keeps its good lines");

    for (int i = 0; i < 80; ++i) st::add("c" + std::to_string(i), 1);
    expect(st::get("c70") == 1u && st::get("c10") == 1u && st::get("c79") == 1u, "any number of counters");
    st::flush();
    st::set_path_for_tests(path);
    expect(st::get("c70") == 1u && st::get("c79") == 1u && st::get("coins") == 12u, "every counter in the file is kept");

    // Save export and import (P-119): each counter the larger of the two.
    expect(st::merge("coins=40\ndeaths=1\nnew_one=7\r\nBAD=9\nspins=-3\nbig=99999999999999999999999\n") == 2u,
           "two counters grow: a larger one and a new one");
    expect(st::get("coins") == 40u && st::get("deaths") == 2u && st::get("new_one") == 7u && st::get("big") == 0u,
           "the larger kept, a smaller one passed over, a bad line too");
    expect(st::merge(st::text()) == 0u, "an install's own counts again change nothing");
    st::flush();
    {
        std::ofstream out(path.parent_path() / std::string(st::kImportFileName), std::ios::trunc);
        out << "coins=41\n";
    }
    st::set_path_for_tests(path);
    expect(st::get("coins") == 41u && st::get("new_one") == 7u, "a handed-over import is merged at the first read");
    expect(!std::filesystem::exists(path.parent_path() / std::string(st::kImportFileName)), "and its file removed");

    // Loaded at start (P-283): the game's later reads find memory, not the file, which is not read again.
    st::set_path_for_tests(path);
    st::load();
    {
        std::ofstream out(path, std::ios::trunc);
        out << "coins=5\nloaded_late=3\n";
    }
    expect(st::get("coins") == 41u && st::get("loaded_late") == 0u, "after load the counters are read from memory");

    planted_faults(path);
    st::set_path_for_tests(path);
    std::filesystem::remove(path);
    std::filesystem::remove(backup_of(path));
    if (s_failures == 0) std::printf("stats: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
