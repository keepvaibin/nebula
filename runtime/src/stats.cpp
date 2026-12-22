#include "galaxy/stats.h"

#include "galaxy/atomic_file.h"
#include "galaxy/runtime_settings.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace galaxy::stats {
namespace {
// Counts arriving together (the game hands them over every few seconds) are written once.
constexpr std::chrono::milliseconds kWriteDelay{1500};
// Between tries after a write failed.
constexpr std::chrono::seconds kRetryDelay{5};

// Never destroyed: the writer thread may still wait on it while the process ends.
struct State {
    std::mutex mutex;
    std::mutex io;  // one write at a time, in the order their contents were taken
    std::condition_variable wake;
    std::filesystem::path path;
    bool loaded = false;
    // The file is there but could not be read: nothing is written over it until a read succeeds (the writer tries
    // again before each write); what this session counts meanwhile is added to the file's counts then.
    bool load_failed = false;
    bool dirty = false;
    bool writer = false;
    std::map<std::string, std::uint64_t> counters;
    // Counts this session added since the store was read, by name: added to the file's counts when a read that had
    // failed succeeds.
    std::map<std::string, std::uint64_t> added_unread;
    // Imports merged while the file could not be read: merged again into the file's counts when it is read.
    std::vector<std::string> merged_unread;
    // Lines that could not be read (RC2), written back as they were under [kept]: nothing in the file is ever lost.
    std::vector<std::string> kept;
};

State& state() {
    static State* s = new State;
    return *s;
}

std::filesystem::path file_path_locked(const State& s) {
    if (!s.path.empty()) return s.path;
    const std::filesystem::path folder = runtime_settings_folder();
    if (folder.empty()) {
        return folder;
    }
    return folder / "stats.ini";
}

void writer_main();

constexpr std::string_view kKeptLine = "[kept]";

// A count as the file writes it: 1 to 20 digits; past the largest count, the largest.
bool parse_count(std::string_view digits, std::uint64_t& value) {
    if (digits.empty() || digits.size() > 20u || digits.find_first_not_of("0123456789") != std::string_view::npos) {
        return false;
    }
    value = 0u;
    bool fits = true;
    for (const char c : digits) {
        const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
        fits = fits && value <= (UINT64_MAX - digit) / 10u;
        value = fits ? value * 10u + digit : UINT64_MAX;
    }
    return true;
}

struct Parsed {
    std::map<std::string, std::uint64_t> counters;
    std::vector<std::string> kept;  // lines under [kept], and lines that cannot be read
    unsigned bad_lines = 0u;        // lines outside [kept] that are none of: blank, a comment, name=count
};

Parsed parse_store(std::string_view text, std::string_view file_name) {
    Parsed parsed;
    bool in_kept = false;
    unsigned number = 0u;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1u);
        ++number;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1u);
        if (line.empty()) continue;
        if (line == kKeptLine) {
            in_kept = true;
            continue;
        }
        if (in_kept) {
            parsed.kept.emplace_back(line);
            continue;
        }
        if (line.front() == '#') continue;
        const std::size_t eq = line.find('=');
        std::uint64_t value = 0u;
        if (eq != std::string_view::npos && line.find('\0') == std::string_view::npos && valid_name(line.substr(0, eq)) &&
            parse_count(line.substr(eq + 1u), value)) {
            std::uint64_t& count = parsed.counters[std::string(line.substr(0, eq))];
            if (value > count) count = value;
            continue;
        }
        // RC2: never read as 0 and written back; kept as it was, and the backup's count used for its name.
        ++parsed.bad_lines;
        parsed.kept.emplace_back(line);
        if (!file_name.empty()) {
            std::string shown(line.substr(0, 64u));
            for (char& c : shown) {
                if (static_cast<unsigned char>(c) < 0x20u) c = '?';
            }
            std::cerr << "[stats] line " << number << " of " << file_name << " cannot be read (\"" << shown
                      << "\"): kept as it was\n";
        }
    }
    return parsed;
}

// `text`'s counters into `s` (merge): each the larger; how many changed.
unsigned merge_locked(State& s, std::string_view text) {
    unsigned changed = 0u;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1u);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1u);
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos || !valid_name(line.substr(0, eq))) continue;
        const std::string_view digits = line.substr(eq + 1u);
        if (digits.empty() || digits.size() > 20u || digits.find_first_not_of("0123456789") != std::string_view::npos) continue;
        std::uint64_t value = 0u;
        bool fits = true;
        for (const char c : digits) {
            const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
            fits = fits && value <= (UINT64_MAX - digit) / 10u;
            value = fits ? value * 10u + digit : UINT64_MAX;
        }
        std::uint64_t& count = s.counters[std::string(line.substr(0, eq))];
        if (value > count) {
            count = value;
            ++changed;
        }
    }
    return changed;
}

std::string text_locked(const State& s) {
    std::ostringstream out;
    for (const auto& [name, value] : s.counters) out << name << '=' << value << '\n';
    return out.str();
}

// The file: the counts, then the lines kept as they were.
std::string file_text_locked(const State& s) {
    std::string out = text_locked(s);
    if (!s.kept.empty()) {
        out += kKeptLine;
        out += '\n';
        for (const std::string& line : s.kept) {
            out += line;
            out += '\n';
        }
    }
    return out;
}

std::filesystem::path backup_path_of(const std::filesystem::path& file) {
    std::filesystem::path backup = file;
    backup += ".bak";
    return backup;
}

void start_writer_locked(State& s) {
    s.dirty = true;
    if (!s.writer) {
        s.writer = true;
        std::thread(writer_main).detach();
    }
    s.wake.notify_all();
}

// Reads the file into `s`. Missing: an empty store. Held: the backup's counts are shown, and load_failed holds every
// write back (RC1). Damaged (lines that cannot be read, or less than the backup holds: a file left empty or cut off;
// counts only grow): the unreadable lines are kept, each name's count taken from the backup, the file kept aside and a
// clean one written. A read after a failed one adds the session's counts to the file's.
void read_store_locked(State& s) {
    const std::filesystem::path file = file_path_locked(s);
    if (!file.empty() && !s.loaded) (void)io::remove_stale_temporaries(file.parent_path());
    s.loaded = true;
    std::string text;
    const io::ReadResult result = file.empty() ? io::ReadResult::Missing : io::read_file(file, text);
    const std::string file_name = file.filename().string();
    Parsed parsed;
    bool use_backup = false;
    if (result == io::ReadResult::Held) {
        if (!s.load_failed) {
            std::cerr << "[stats] " << file_name << " is there but cannot be read: nothing is written over it until it can be\n";
        }
        use_backup = true;
    } else if (result == io::ReadResult::Found) {
        parsed = parse_store(text, file_name);
        use_backup = parsed.bad_lines != 0u;
    }
    Parsed backup;
    bool backup_read = false;
    std::string backup_text;
    if (!file.empty() && io::read_file(backup_path_of(file), backup_text) == io::ReadResult::Found) {
        backup = parse_store(backup_text, {});
        backup_read = true;
    }
    // Cut off between two lines, or inside a number: every line it has reads.
    bool cut = false;
    if (result == io::ReadResult::Found && parsed.bad_lines == 0u && backup_read) {
        for (const auto& [name, value] : backup.counters) {
            const auto it = parsed.counters.find(name);
            cut = cut || it == parsed.counters.end() || it->second < value;
        }
        for (const std::string& line : backup.kept) {
            if (std::find(parsed.kept.begin(), parsed.kept.end(), line) == parsed.kept.end()) {
                parsed.kept.push_back(line);
                cut = true;
            }
        }
        if (cut) {
            std::cerr << "[stats] " << file_name
                      << " holds less than its backup: the backup's counts are taken and a clean file written\n";
            use_backup = true;
        }
    }
    if (use_backup && backup_read) {
        for (const auto& [name, value] : backup.counters) {
            std::uint64_t& count = parsed.counters[name];
            if (value > count) count = value;
        }
    }
    if (result == io::ReadResult::Held) {
        // Shown meanwhile: the backup's counts with this session's added.
        if (!s.load_failed) {
            for (auto& [name, value] : s.counters) {
                const std::uint64_t shown = parsed.counters[name];
                value = s.added_unread[name] > UINT64_MAX - shown ? UINT64_MAX : shown + s.added_unread[name];
            }
            for (const auto& [name, value] : parsed.counters) s.counters.emplace(name, value);
        }
        s.load_failed = true;
        return;
    }
    // The file's counts, with what this session added while it could not be read.
    for (auto& [name, value] : parsed.counters) {
        const auto added = s.added_unread.find(name);
        if (added != s.added_unread.end()) value = added->second > UINT64_MAX - value ? UINT64_MAX : value + added->second;
    }
    for (const auto& [name, added] : s.added_unread) parsed.counters.emplace(name, added);
    const bool was_failed = s.load_failed;
    s.counters = std::move(parsed.counters);
    s.kept = std::move(parsed.kept);
    s.added_unread.clear();
    s.load_failed = false;
    for (const std::string& merged : s.merged_unread) (void)merge_locked(s, merged);
    s.merged_unread.clear();
    if (result != io::ReadResult::Found) {
        if (was_failed) start_writer_locked(s);
        return;
    }
    if (parsed.bad_lines != 0u || cut) {
        (void)io::keep_damaged(file, text);
    }
    if (parsed.bad_lines != 0u || cut || was_failed) {
        start_writer_locked(s);
        return;
    }
    // The last good file: refreshed only by a clean file.
    if (!text.empty() && (!backup_read || backup_text != text)) {
        (void)io::write_file_atomically(backup_path_of(file), text);
    }
}

void load_locked(State& s) {
    if (s.loaded) return;
    read_store_locked(s);
    const std::filesystem::path file = file_path_locked(s);
    // An import handed over by another process: merged and written now, then its file goes. Not while the file
    // cannot be read: the import waits for a session that can merge it.
    if (file.empty() || s.load_failed) return;
    const std::filesystem::path import = file.parent_path() / std::string(kImportFileName);
    std::error_code error;
    if (!std::filesystem::is_regular_file(import, error)) return;
    std::string text;
    if (io::read_file(import, text) != io::ReadResult::Found) return;
    if (merge_locked(s, text) == 0u || io::write_file_atomically(file, file_text_locked(s))) {
        std::filesystem::remove(import, error);
    }
}

// Writes what is waiting; false when the write failed (the counts stay waiting for the next try).
bool write_waiting() {
    State& s = state();
    const std::lock_guard<std::mutex> io(s.io);
    std::string contents;
    std::filesystem::path path;
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.dirty) return true;
        // RC1: never over a file that could not be read; read it again first, and wait while it still cannot be.
        if (!s.loaded || s.load_failed) {
            read_store_locked(s);
            if (s.load_failed) return false;
        }
        s.dirty = false;
        contents = file_text_locked(s);
        path = file_path_locked(s);
    }
    if (path.empty() || io::write_file_atomically(path, contents)) return true;
    const std::lock_guard<std::mutex> lock(s.mutex);
    s.dirty = true;
    return false;
}

void writer_main() {
    State& s = state();
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(s.mutex);
            s.wake.wait(lock, [&s] { return s.dirty; });
        }
        std::this_thread::sleep_for(kWriteDelay);
        // A failed write (the folder is locked for a moment) is tried again after a back-off, not in a spin.
        if (!write_waiting()) std::this_thread::sleep_for(kRetryDelay);
    }
}
}  // namespace

bool valid_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 32u) return false;
    for (const char c : name) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return true;
}

void add(std::string_view name, std::uint64_t delta) {
    if (!valid_name(name) || delta == 0u) return;
    State& s = state();
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        load_locked(s);
        std::uint64_t& count = s.counters[std::string(name)];
        count = delta > UINT64_MAX - count ? UINT64_MAX : count + delta;
        if (s.load_failed) {
            std::uint64_t& added = s.added_unread[std::string(name)];
            added = delta > UINT64_MAX - added ? UINT64_MAX : added + delta;
        }
        s.dirty = true;
        if (!s.writer) {
            s.writer = true;
            std::thread(writer_main).detach();
        }
    }
    s.wake.notify_all();
}

std::uint64_t get(std::string_view name) {
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    load_locked(s);
    const auto it = s.counters.find(std::string(name));
    return it == s.counters.end() ? 0u : it->second;
}

void load() {
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    load_locked(s);
}

std::string text() {
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    load_locked(s);
    return text_locked(s);
}

unsigned merge(std::string_view text) {
    State& s = state();
    unsigned changed = 0u;
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        load_locked(s);
        changed = merge_locked(s, text);
        if (changed == 0u) return 0u;
        if (s.load_failed) s.merged_unread.emplace_back(text);
        s.dirty = true;
        if (!s.writer) {
            s.writer = true;
            std::thread(writer_main).detach();
        }
    }
    s.wake.notify_all();
    return changed;
}

void flush() {
    (void)write_waiting();
}

void set_path_for_tests(const std::filesystem::path& path) {
    (void)write_waiting();
    State& s = state();
    const std::lock_guard<std::mutex> io(s.io);
    const std::lock_guard<std::mutex> lock(s.mutex);
    s.path = path;
    s.loaded = false;
    s.load_failed = false;
    s.dirty = false;
    s.counters.clear();
    s.added_unread.clear();
    s.merged_unread.clear();
    s.kept.clear();
}
}  // namespace galaxy::stats
