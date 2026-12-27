// Achievements: the catalogue, unlocking once, keeping them across sessions, and writing them in the background
// (galaxy/achievements.h). Planted faults: a file locked at start is never written over (RC1), a damaged file takes
// its backup's unlocks (RC1), unknown ids are kept apart (RC3), a state file from another write is written again (RC4).
#include "galaxy/achievements.h"
#include "damaged_bytes.h"
#include "galaxy/test_temp.h"
#include "galaxy/test_wait.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#endif

#include <algorithm>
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

std::string read_file(const std::filesystem::path& path) {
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

// The number in the state file's "generation" field, or -1.
long long state_generation(const std::filesystem::path& state) {
    const std::string json = read_file(state);
    const std::size_t at = json.find("\"generation\": ");
    return at == std::string::npos ? -1 : std::stoll(json.substr(at + 14u));
}

long long file_generation(const std::filesystem::path& file) {
    const std::string text = read_file(file);
    return text.starts_with("# generation ") ? std::stoll(text.substr(13u)) : -1;
}

void planted_faults(const std::filesystem::path& path) {
    namespace ach = galaxy::achievements;
    const std::filesystem::path state = path.parent_path() / std::string(ach::kStateFileName);
    // What the cases before this one asked to be written is on the disk first: the files below are planted by hand.
    ach::flush();
    std::filesystem::remove(path);
    std::filesystem::remove(backup_of(path));
    std::filesystem::remove(state);

#if defined(_WIN32)
    // RC1, planted: the file holds earlier unlocks and another program has it open with no sharing at start (a virus
    // scan, a sync client). The store must not take it for a missing file: an unlock made meanwhile is never written
    // over it, and once it can be read the earlier unlocks and the new one are both in it.
    write_text(path, "gateway=2026-01-01T00:00:00Z\nhidden=2026-02-02T00:00:00Z\n");
    {
        HANDLE held = CreateFileW(path.c_str(), GENERIC_READ, 0u, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        expect(held != INVALID_HANDLE_VALUE, "RC1: the file is held with no sharing");
        ach::set_path_for_tests(path);
        expect(!ach::unlocked("gateway"), "RC1: an unreadable file with no backup shows nothing unlocked");
        expect(ach::unlock("comets"), "RC1: an unlock while the file cannot be read");
        ach::flush();
        if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
        expect(read_file(path) == "gateway=2026-01-01T00:00:00Z\nhidden=2026-02-02T00:00:00Z\n",
               "RC1: a file that could not be read is never written over");
        ach::flush();  // it can be read now: read, merged, written
        const std::string text = read_file(path);
        expect(text.find("gateway=2026-01-01T00:00:00Z\n") != std::string::npos &&
                   text.find("hidden=2026-02-02T00:00:00Z\n") != std::string::npos && text.find("comets=") != std::string::npos,
               "RC1: once it can be read, the earlier unlocks and the session's are all written");
        expect(ach::unlocked("gateway") && ach::unlocked("comets"), "RC1: and all are unlocked in memory");
    }
    // Held again at the next start, with a backup now beside it: the backup's unlocks are shown meanwhile.
    ach::set_path_for_tests(path);
    (void)ach::unlocked("gateway");  // a clean read refreshes the backup
    expect(read_file(backup_of(path)).find("comets=") != std::string::npos, "RC1: a clean file is kept as the backup");
    {
        HANDLE held = CreateFileW(path.c_str(), GENERIC_READ, 0u, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        ach::set_path_for_tests(path);
        expect(ach::unlocked("gateway") && ach::unlocked("hidden"), "RC1: an unreadable file shows its backup's unlocks");
        if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
    }
#endif

    // RC1: a damaged file (a torn write's zeros, a line cut short) takes its backup's unlocks back, and a clean file
    // is written. The backup is the last clean file read.
    write_text(path, "gateway=2026-01-01T00:00:00Z\nhidden=2026-02-02T00:00:00Z\ncomets=2026-03-03T00:00:00Z\n");
    std::filesystem::remove(backup_of(path));
    ach::set_path_for_tests(path);
    (void)ach::unlocked("gateway");
    expect(read_file(backup_of(path)) == read_file(path), "the clean file read becomes the backup");
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        const char torn[] = "gateway=2026-01-01T00:00:00Z\n\0\0\0\0\nhidd";
        out.write(torn, sizeof(torn) - 1u);
    }
    ach::set_path_for_tests(path);
    expect(ach::unlocked("gateway") && ach::unlocked("hidden") && ach::unlocked("comets"),
           "RC1: a damaged file's lost unlocks come back from the backup");
    ach::flush();
    {
        const std::string text = read_file(path);
        expect(text.find('\0') == std::string::npos && text.find("hidden=2026-02-02T00:00:00Z\n") != std::string::npos,
               "RC1: a clean file is written in its place");
    }
    expect(read_file(backup_of(path)).find("hidden=") != std::string::npos, "RC1: the damaged file never became the backup");

    // The file left empty, or cut off between two lines (or inside a date): every line it has reads, and it holds less
    // than its backup. It takes the backup's unlocks back, is kept aside and a clean file is written.
    {
        ach::set_path_for_tests({});
        const std::string full = "gateway=2026-01-01T00:00:00Z\nhidden=2026-02-02T00:00:00Z\ncomets=2026-03-03T00:00:00Z\n";
        std::filesystem::path aside = path;
        aside += ".damaged";
        const std::string cuts[] = {"", "gateway=2026-01-01T00:00:00Z\n", "gateway=2026-01-01T00:00:00Z\nhidden=2026-02-0"};
        for (const std::string& cut : cuts) {
            write_text(path, full.c_str());
            std::filesystem::remove(backup_of(path));
            std::filesystem::remove(aside);
            ach::set_path_for_tests(path);
            (void)ach::unlocked("gateway");  // a clean read: the backup is made
            ach::set_path_for_tests({});
            write_text(path, cut.c_str());
            ach::set_path_for_tests(path);
            expect(ach::unlocked("gateway") && ach::unlocked("hidden") && ach::unlocked("comets"),
                   "a file empty or cut between two lines takes its backup's unlocks back");
            ach::flush();
            const std::string text = read_file(path);
            expect(text.find("hidden=2026-02-02T00:00:00Z\n") != std::string::npos &&
                       text.find("comets=2026-03-03T00:00:00Z\n") != std::string::npos,
                   "and a clean file is written with them, each on its own day");
            expect(std::filesystem::exists(aside) && read_file(aside) == cut, "the cut file is kept aside");
            expect(read_file(backup_of(path)).find("comets=") != std::string::npos, "and never becomes the backup");
        }
        std::filesystem::remove(aside);
        std::filesystem::remove(backup_of(path));  // the next cases write smaller files of their own
        ach::set_path_for_tests({});
    }

    // RC3: an id this build does not know (a renamed achievement) is not an unlock; it is kept apart under [kept] and
    // written back, and an id it knows in [kept] is an unlock again.
    write_text(path, "gateway=2026-01-01T00:00:00Z\nold_name=2025-05-05T00:00:00Z\n[kept]\ncomets=2026-04-04T00:00:00Z\n");
    ach::set_path_for_tests(path);
    expect(!ach::unlocked("old_name") && ach::counts().first == 2u, "RC3: an unknown id is not counted");
    expect(ach::unlocked("comets"), "RC3: a known id under [kept] is an unlock");
    expect(ach::text().find("old_name") == std::string::npos, "RC3: an unknown id is not exported");
    expect(ach::unlock("first_star"), "RC3: an unlock beside a kept id");
    ach::flush();
    {
        const std::string text = read_file(path);
        const std::size_t kept = text.find("[kept]\n");
        expect(kept != std::string::npos && text.find("old_name=2025-05-05T00:00:00Z\n") > kept &&
                   text.find("comets=2026-04-04T00:00:00Z\n") < kept,
               "RC3: the unknown id is written back under [kept], the known one with the unlocks");
    }

    // RC4: the file and the state file carry one number; a state file left from another write (a crash between the
    // two writes) is written again at the next start.
    ach::flush();
    const long long generation = file_generation(path);
    expect(generation > 0 && state_generation(state) == generation, "RC4: the file and the state file carry one number");
    {
        // Planted: the state file from the write before.
        std::string json = read_file(state);
        const std::size_t at = json.find("\"generation\": ");
        json = json.substr(0, at) + "\"generation\": " + std::to_string(generation - 1) + "\n}\n";
        write_text(state, json.c_str());
    }
    ach::set_path_for_tests(path);
    ach::load();
    ach::flush();
    const bool repaired = galaxy::test_wait([&] {
        return state_generation(state) == file_generation(path) && file_generation(path) > generation;
    }, std::chrono::milliseconds(20));
    expect(repaired, "RC4: a state file from another write is written again with the file");

    std::filesystem::remove(path);
    std::filesystem::remove(backup_of(path));
    std::filesystem::remove(state);
}
// Who gave an unlock (set_unlocked_by): kept with the file as a line of its own, the first answer stands, nothing for an
// id not unlocked or a text that would break the file, and the unlock's own line is as it was.
void who_gave(const std::filesystem::path& path) {
    namespace ach = galaxy::achievements;
    ach::set_path_for_tests(path);
    std::filesystem::remove(backup_of(path));
    { std::ofstream(path, std::ios::binary | std::ios::trunc) << "gateway=2026-01-01T00:00:00Z\n"; }
    ach::set_path_for_tests(path);
    ach::set_unlocked_by("comets", "my-mod");  // not unlocked
    ach::set_unlocked_by("gateway", "two\nlines");
    ach::set_unlocked_by("gateway", "");
    expect(ach::unlocked_by("gateway").empty() && ach::unlocked_by("comets").empty(), "by: nothing kept yet");
    ach::set_unlocked_by("gateway", "my-mod in room 7");
    ach::set_unlocked_by("gateway", "another");
    expect(ach::unlocked_by("gateway") == "my-mod in room 7", "by: the first answer stands");
    ach::flush();
    const std::string text = read_file(path);
    expect(text.find("gateway=2026-01-01T00:00:00Z\n") != std::string::npos &&
               text.find("#by gateway=my-mod in room 7\n") != std::string::npos,
           "by: a comment line beside the unlock");
    ach::set_path_for_tests(path);
    expect(ach::unlocked("gateway") && ach::unlocked_by("gateway") == "my-mod in room 7", "by: read back");
    expect(!ach::unlocked("comets"), "by: the line unlocks nothing");

    // A damaged file (a bad sector, another program's hand): what it says is read within the limits, and what is kept of it
    // reads back the same.
    const std::string good[] = {text, "gateway=2026-01-01T00:00:00Z\nmod:other/one=2026-02-02T00:00:00Z\n#by gateway=x\n"};
    galaxy::tests::Damage damage(4205u);
    bool within = true;
    bool same = true;
    for (int i = 0; i < 150; ++i) {
        std::filesystem::remove(backup_of(path));
        { std::ofstream(path, std::ios::binary | std::ios::trunc) << damage.of(good); }
        ach::set_path_for_tests(path);
        const bool open = ach::unlocked("gateway");
        const std::string by = ach::unlocked_by("gateway");
        within &= by.find('\n') == std::string::npos && by.find('\0') == std::string::npos && (open || by.empty());
        ach::set_path_for_tests(path);  // what is waiting is written first
        same &= ach::unlocked("gateway") == open && ach::unlocked_by("gateway") == by;
    }
    expect(within, "a damaged file is read within the limits");
    expect(same, "and reads the same again");
}

}  // namespace

int main() {
    namespace ach = galaxy::achievements;
    // A folder of its own: the state file and the handed-over import have one name each, beside the file. Two runs of this test
    // side by side (the two builds' sets) shared them in the temporary folder and wrote over each other's, 12-19.
    const std::filesystem::path folder = galaxy::test_temp_path("nebula_achievements_test");
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / "achievements.ini";
    std::filesystem::remove(path);
    std::filesystem::remove(backup_of(path));
    ach::set_path_for_tests(path);

    expect(ach::list().size() == 35u, "thirty-five achievements");
    for (const ach::Info& info : ach::list()) {
        expect(!ach::unlocked(info.id), "every achievement starts locked");
        expect(ach::find(info.id) == &info, "each id is found, once");
    }
    for (std::size_t i = 1; i < ach::list().size(); ++i) {
        expect(ach::list()[i - 1].group <= ach::list()[i].group, "the catalogue is grouped: story, challenges, extras");
    }
    expect(!ach::unlock("nonsense"), "an unknown id does not unlock");
    expect(ach::unlock("comets"), "first unlock reports new");
    expect(!ach::unlock("comets"), "second unlock reports nothing new");
    expect(ach::unlocked("comets") && !ach::unlocked("hidden"), "only that one is unlocked");
    expect(ach::unlocked_date("hidden") == 0, "a locked one has no date");
    {
        const int date = ach::unlocked_date("comets");
        expect(date >= 20260101 && date % 100 >= 1 && date % 100 <= 31 && date / 100 % 100 >= 1 && date / 100 % 100 <= 12,
               "an unlocked one has its day");
    }

    ach::set_path_for_tests(path);  // a new session reads the file
    expect(ach::unlocked("comets"), "kept across sessions");
    expect(!ach::unlock("comets"), "still not new after a restart");
    expect(ach::unlock("lives") && ach::unlocked("lives"), "a second achievement");

    // The writer saves an unlock by itself, a moment later. The test waits for the file itself (on a loaded machine the
    // writer's moment can come seconds late, and 2 s failed there, 11-18); the deadline only reports that it never came.
    expect(ach::unlock("bank"), "a third achievement");
    const bool written = galaxy::test_wait([&] { return read_file(path).find("bank=") != std::string::npos; },
                                           std::chrono::milliseconds(20));
    expect(written, "written in the background");

    // Every one at once (a save that meets them all), then a flush: all in the file.
    for (const ach::Info& info : ach::list()) (void)ach::unlock(info.id);
    ach::flush();
    {
        const std::string text = read_file(path);
        std::size_t lines = 0;
        for (const char c : text) lines += c == '=' ? 1u : 0u;
        expect(lines == ach::list().size(), "a flush writes every unlock");
        expect(text.starts_with("# generation "), "the file starts with its number");
    }
    ach::set_path_for_tests(path);
    expect(ach::unlocked("no_miss_120") && ach::unlocked("coins999"), "read back after the batch");

    // An entry whose day cannot be read is unlocked all the same.
    // The store is closed first (here and below): what it still has to write would go over the file made by hand. Its
    // backup goes too: a file with fewer unlocks than the backup holds takes them back.
    ach::set_path_for_tests({});
    std::filesystem::remove(backup_of(path));
    {
        std::ofstream out(path, std::ios::trunc);
        out << "comets=yesterday\n";
    }
    ach::set_path_for_tests(path);
    expect(ach::unlocked("comets") && ach::unlocked_date("comets") == 1, "unlocked on an unreadable day: 1");

    // A mod's achievements: keys under "mod:", kept in the same file beside the game's own.
    expect(!ach::unlock("mod:example/first"), "unlock() takes only the game's own ids");
    expect(!ach::unlock_mod("example/first"), "a mod's key needs the mod: prefix");
    expect(!ach::unlock_mod("mod:"), "an empty mod key is refused");
    expect(!ach::unlock_mod("mod:a=b") && !ach::unlock_mod("mod:a\nb") && !ach::unlock_mod("mod:a\rb"),
           "a key that would read back as another line is refused");
    expect(ach::unlock_mod("mod:example/first"), "a mod's achievement unlocks");
    expect(!ach::unlock_mod("mod:example/first"), "and only once");
    expect(ach::unlocked("mod:example/first") && ach::unlocked_date("mod:example/first") >= 20260101, "with its day");
    ach::set_path_for_tests(path);
    expect(ach::unlocked("mod:example/first") && ach::unlocked("comets"), "both kept across sessions");
    expect(!ach::unlocked("mod:example/second"), "another of the mod's is still locked");

    // Save export and import (P-119): another install's unlocks merged in, the earlier time kept.
    ach::set_path_for_tests({});
    std::filesystem::remove(backup_of(path));
    {
        std::ofstream out(path, std::ios::trunc);
        out << "comets=2026-03-01T00:00:00Z\n";
    }
    ach::set_path_for_tests(path);
    const unsigned merged = ach::merge("comets=2025-01-01T00:00:00Z\ncoins999=2026-05-05T00:00:00Z\r\n"
                                       "not_an_id=2026-01-01T00:00:00Z\nmod:other/one=2026-02-02T00:00:00Z\nno equals\n");
    expect(merged == 3u, "three unlocks taken: an earlier time, a new one, a mod's");
    expect(ach::unlocked("coins999") && ach::unlocked("mod:other/one") && !ach::unlocked("not_an_id"), "the catalogue's and mods' only");
    expect(ach::text().find("comets=2025-01-01T00:00:00Z\n") != std::string::npos, "the earlier time kept");
    expect(ach::merge(ach::text()) == 0u, "an install's own unlocks again change nothing");
    ach::flush();
    ach::set_path_for_tests(path);
    expect(ach::unlocked("coins999") && ach::unlocked_date("comets") != 0, "written to the file");

    // Handed over by another process: merged at the first read, then its file removed.
    ach::set_path_for_tests({});
    {
        std::ofstream out(path.parent_path() / std::string(ach::kImportFileName), std::ios::trunc);
        out << "gateway=2026-06-06T00:00:00Z\n";
    }
    ach::set_path_for_tests(path);
    expect(ach::unlocked("gateway"), "a handed-over import is merged");
    expect(!std::filesystem::exists(path.parent_path() / std::string(ach::kImportFileName)), "and its file removed");
    ach::set_path_for_tests(path);
    expect(ach::unlocked("gateway"), "and kept in the file");

    // achievements_state.json beside the file (schema 1): every achievement in the catalogue's order, a locked one's time
    // null, the mods' unlocks after; written with the file, and at the first read when it is missing.
    {
        ach::flush();
        const std::filesystem::path state = path.parent_path() / std::string(ach::kStateFileName);
        std::filesystem::remove(state);
        ach::set_path_for_tests(path);
        ach::load();
        std::string json = read_file(state);
        expect(json.starts_with("{\n  \"schema\": 1,\n"), "the state file names its schema");
        expect(json.find("{\"id\": \"gateway\",\"group\": \"story\",\"name\": \"Welcome Aboard\",\"unlocked\": \"2026-06-06T00:00:00Z\"}") !=
                   std::string::npos,
               "an unlocked achievement with its time");
        expect(json.find("{\"id\": \"first_star\",\"group\": \"story\",\"name\": \"A Star Is Born\",\"unlocked\": null}") != std::string::npos,
               "a locked one: null");
        expect(json.find("\"mods\": [") != std::string::npos && json.find("{\"id\": \"mod:other/one\"") != std::string::npos,
               "the mods' unlocks after");
        expect(json.find("\"total\": 35") != std::string::npos, "its total");
        expect(json.find("first_star") < json.find("gateway") && json.find("gateway") < json.find("coins999"),
               "in the catalogue's order");
        const auto [before, total] = ach::counts();
        expect(total == 35u && before >= 1u, "counts");
        static std::string heard;
        ach::set_unlock_listener([](std::string_view id, std::string_view when) {
            heard = std::string(id) + "@" + std::string(when);
        });
        expect(ach::unlock("first_star"), "an unlock with a listener");
        expect(heard.starts_with("first_star@20") && heard.ends_with("Z"), "the listener hears the id and its time");
        heard.clear();
        expect(!ach::unlock("first_star") && heard.empty(), "nothing heard for an unlock already made");
        ach::set_unlock_listener(nullptr);
        ach::flush();
        json = read_file(state);
        expect(json.find("{\"id\": \"first_star\",\"group\": \"story\",\"name\": \"A Star Is Born\",\"unlocked\": \"20") !=
                   std::string::npos,
               "the state file follows the unlocks");
        expect(ach::counts().first == before + 1u, "one more unlocked");
        const std::string line = ach::state_json(true);
        expect(line.find('\n') == std::string::npos && line.starts_with("{\"schema\":1,\"unlocked\":"), "on one line for the hook");
        std::filesystem::remove(state);
    }

    // Loaded at start (P-283): the game's later reads find memory, not the file, which is not read again.
    ach::set_path_for_tests(path);
    ach::load();
    {
        std::ofstream out(path, std::ios::trunc);
        out << "luigi_play=2026-06-06T00:00:00Z\n";
    }
    expect(ach::unlocked("gateway") && !ach::unlocked("luigi_play"), "after load the unlocks are read from memory");

    planted_faults(path);
    who_gave(path);
    ach::set_path_for_tests({});
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    if (s_failures == 0) std::printf("achievements: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
