#include "galaxy/achievements.h"

#include "galaxy/atomic_file.h"
#include "galaxy/runtime_settings.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

namespace galaxy::achievements {

namespace {
// Their English names (the host's log); the game shows each name and what earned it from NebulaText
// (localization/NebulaText.tsv) in the played language.
constexpr Info kCatalogue[] = {
    {"first_star", Group::Story, "A Star Is Born"},
    {"gateway", Group::Story, "Welcome Aboard"},
    {"robot_reactor", Group::Story, "Mega Takedown"},
    {"star_reactor", Group::Story, "Reactor Overload"},
    {"airship_armada", Group::Story, "Sink the Fleet"},
    {"dark_matter", Group::Story, "Anti-Matter? I Barely Know Her!"},
    {"lava_reactor", Group::Story, "Too Hot to Handle"},
    {"luigi_found", Group::Story, "Found You, Luigi!"},
    {"halfway", Group::Story, "Halfway There"},
    {"ending", Group::Story, "The Universe Reborn"},
    {"storybook", Group::Story, "The Mother of Stars"},
    {"stars120", Group::Challenge, "Super Mario Galaxy"},
    {"luigi120", Group::Challenge, "Super Luigi Galaxy"},
    {"grandfinale", Group::Challenge, "Grand Finale"},
    {"comets", Group::Challenge, "Comet Chaser"},
    {"daredevil", Group::Challenge, "One-Hit Wonder"},
    {"cosmic", Group::Challenge, "Light-Years Ahead"},
    {"speedy", Group::Challenge, "Beat the Clock"},
    {"purplecoins", Group::Challenge, "Purple Reign"},
    {"hidden", Group::Challenge, "Hidden Treasures"},
    {"wayfarer", Group::Challenge, "Galactic Wayfarer"},
    {"greenstars", Group::Challenge, "Going Green"},
    {"trials", Group::Challenge, "Trial Run"},
    {"lumas", Group::Challenge, "All You Can Eat"},
    {"bank", Group::Challenge, "Star Bit Tycoon"},
    {"lives", Group::Challenge, "1UP Hoarder"},
    {"no_miss_ending", Group::Challenge, "One-Life Wonder"},
    {"no_miss_120", Group::Challenge, "Cosmic Immortal"},
    {"first_comet", Group::Extra, "Wish Upon A Star"},
    {"red_star", Group::Extra, "All Aboard Air Mario!"},
    {"first_luma", Group::Extra, "Snack Time"},
    {"luigi_play", Group::Extra, "Green Means Go"},
    {"bits1000", Group::Extra, "Pocketful of Star Bits"},
    {"lives50", Group::Extra, "Life of the Party"},
    {"coins999", Group::Extra, "Coin-noisseur"},
};

// Unlocks arriving together (a save that already meets many goals) are written once.
constexpr std::chrono::milliseconds kWriteDelay{250};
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
    // again before each write); what this session unlocks meanwhile is merged with the file's then.
    bool load_failed = false;
    bool dirty = false;
    bool writer = false;
    // The number written in the file and in the state file with each write: a state file whose number differs was
    // not written with the file (a crash between the two writes) and is written again.
    std::uint64_t generation = 0u;
    std::map<std::string, std::string> unlocked;  // id -> when (UTC, ISO 8601)
    // Lines whose id this build does not know (an achievement renamed or removed, a later build's): kept as they are
    // under [kept] so nothing is lost, never counted, and taken back if a build knows them again.
    std::map<std::string, std::string> kept;
    std::map<std::string, std::string> by;  // id -> who gave it (set_unlocked_by)
};

State& state() {
    static State* s = new State;
    return *s;
}

std::atomic<UnlockListener> g_listener{nullptr};

// A JSON string: quotes, backslashes and control characters escaped; other bytes as they are (UTF-8).
void put_json_string(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte < 0x20u) {
            char escaped[8];
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", byte);
            out += escaped;
        } else {
            out += c;
        }
    }
    out += '"';
}

std::string state_json_locked(const State& s, bool one_line, std::uint64_t generation) {
    const char* const line = one_line ? "" : "\n";
    const char* const indent = one_line ? "" : "  ";
    const char* const item = one_line ? "" : "    ";
    const char* const colon = one_line ? ":" : ": ";
    unsigned unlocked = 0u;
    for (const Info& info : kCatalogue) unlocked += s.unlocked.count(info.id) != 0u ? 1u : 0u;
    std::string out = "{";
    out += line;
    out += indent;
    out += "\"schema\"";
    out += colon;
    out += std::to_string(kStateSchema);
    out += ",";
    out += line;
    out += indent;
    out += "\"unlocked\"";
    out += colon;
    out += std::to_string(unlocked);
    out += ",";
    out += line;
    out += indent;
    out += "\"total\"";
    out += colon;
    out += std::to_string(std::size(kCatalogue));
    out += ",";
    out += line;
    out += indent;
    out += "\"achievements\"";
    out += colon;
    out += "[";
    bool first = true;
    for (const Info& info : kCatalogue) {
        out += first ? "" : ",";
        first = false;
        out += line;
        out += item;
        out += "{\"id\"";
        out += colon;
        put_json_string(out, info.id);
        out += ",\"group\"";
        out += colon;
        put_json_string(out, group_name(info.group));
        out += ",\"name\"";
        out += colon;
        put_json_string(out, info.name);
        out += ",\"unlocked\"";
        out += colon;
        const auto it = s.unlocked.find(info.id);
        if (it == s.unlocked.end()) {
            out += "null";
        } else {
            put_json_string(out, it->second);
        }
        out += "}";
    }
    out += line;
    out += indent;
    out += "],";
    out += line;
    out += indent;
    out += "\"mods\"";
    out += colon;
    out += "[";
    first = true;
    for (const auto& [key, when] : s.unlocked) {
        if (!key.starts_with("mod:")) continue;
        out += first ? "" : ",";
        first = false;
        out += line;
        out += item;
        out += "{\"id\"";
        out += colon;
        put_json_string(out, key);
        out += ",\"unlocked\"";
        out += colon;
        put_json_string(out, when);
        out += "}";
    }
    out += line;
    out += indent;
    out += "]";
    if (!one_line) {
        // The state file only, last (schema 1 only adds fields): the achievements file's number when both were
        // written (RC4). The hook's one-line catalog keeps the shape docs/achievements-hook.md gives it.
        out += ",";
        out += line;
        out += indent;
        out += "\"generation\"";
        out += colon;
        out += std::to_string(generation);
    }
    out += line;
    out += "}";
    out += line;
    return out;
}

std::filesystem::path state_path_of(const std::filesystem::path& file) {
    return file.empty() ? file : file.parent_path() / std::string(kStateFileName);
}

std::filesystem::path file_path_locked(const State& s) {
    if (!s.path.empty()) return s.path;
    const std::filesystem::path folder = runtime_settings_folder();
    if (folder.empty()) {
        return folder;
    }
    return folder / "achievements.ini";
}

// An imported unlock's id: one of the catalogue or a mod's key.
bool importable(std::string_view id) {
    return find(id) != nullptr || (id.starts_with("mod:") && id.size() > 4u && id.size() <= 200u);
}

// An id the file may hold as unlocked: the catalogue's, or any key unlock_mod takes.
bool known_key(std::string_view id) {
    return find(id) != nullptr || (id.starts_with("mod:") && id.size() > 4u);
}

// Keeps the earlier time of two (ISO 8601: the earlier sorts first).
bool put_earliest(std::map<std::string, std::string>& map, std::string_view id, std::string_view when) {
    const auto it = map.find(std::string(id));
    if (it == map.end()) {
        map.emplace(std::string(id), std::string(when));
        return true;
    }
    if (std::string_view(it->second) > when) {
        it->second = std::string(when);
        return true;
    }
    return false;
}

constexpr std::string_view kGenerationLine = "# generation ";
constexpr std::string_view kKeptLine = "[kept]";
constexpr std::string_view kByLine = "#by ";

// Who gave an unlock, as one line of the file can hold it: 1 to 200 bytes, no line break, no NUL.
bool fits_by(std::string_view by) {
    return !by.empty() && by.size() <= 200u && by.find_first_of("\r\n") == std::string_view::npos &&
           by.find('\0') == std::string_view::npos;
}

// What the file holds.
struct Parsed {
    std::map<std::string, std::string> unlocked;
    std::map<std::string, std::string> kept;
    std::map<std::string, std::string> by;
    std::uint64_t generation = 0u;
    unsigned bad_lines = 0u;  // lines that are none of: blank, a comment, [kept], id=when
};

bool parse_digits(std::string_view digits, std::uint64_t& value) {
    if (digits.empty() || digits.size() > 19u || digits.find_first_not_of("0123456789") != std::string_view::npos) {
        return false;
    }
    value = 0u;
    for (const char c : digits) value = value * 10u + static_cast<std::uint64_t>(c - '0');
    return true;
}

Parsed parse_store(std::string_view text) {
    Parsed parsed;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1u);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1u);
        if (line.empty() || line == kKeptLine) continue;
        if (line.find('\0') != std::string_view::npos) {
            ++parsed.bad_lines;  // a torn write's zeros
            continue;
        }
        if (line.starts_with(kGenerationLine)) {
            if (!parse_digits(line.substr(kGenerationLine.size()), parsed.generation)) ++parsed.bad_lines;
            continue;
        }
        if (line.starts_with(kByLine)) {
            const std::string_view rest = line.substr(kByLine.size());
            if (const std::size_t at = rest.find('='); at != std::string_view::npos && at != 0u && fits_by(rest.substr(at + 1u))) {
                parsed.by.emplace(rest.substr(0, at), rest.substr(at + 1u));
            }
            continue;
        }
        if (line.front() == '#') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos || eq == 0u) {
            ++parsed.bad_lines;
            continue;
        }
        const std::string_view id = line.substr(0, eq), when = line.substr(eq + 1u);
        if (when.empty() || when.size() > 32u) {
            ++parsed.bad_lines;
            continue;
        }
        // The catalogue check merge_locked makes (RC3): an id this build does not know is kept apart, whichever
        // section held it, so a renamed achievement is never in the file twice as unlocked.
        (void)put_earliest(known_key(id) ? parsed.unlocked : parsed.kept, id, when);
    }
    return parsed;
}

// `text`'s unlocks into `s` (merge); how many were added or made earlier.
unsigned merge_locked(State& s, std::string_view text) {
    unsigned changed = 0u;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1u);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1u);
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos || eq == 0u) continue;
        const std::string_view id = line.substr(0, eq), when = line.substr(eq + 1u);
        if (!importable(id) || when.empty() || when.size() > 32u) continue;
        const auto it = s.unlocked.find(std::string(id));
        if (it == s.unlocked.end()) {
            s.unlocked.emplace(std::string(id), std::string(when));
        } else if (std::string_view(it->second) > when) {  // ISO 8601: the earlier sorts first
            it->second = std::string(when);
        } else {
            continue;
        }
        ++changed;
    }
    return changed;
}

std::string text_locked(const State& s) {
    std::ostringstream out;
    for (const auto& [key, value] : s.unlocked) out << key << '=' << value << '\n';
    return out.str();
}

// The file: its number, the unlocks, then what this build does not know.
std::string file_text_locked(const State& s, std::uint64_t generation) {
    std::string out(kGenerationLine);
    out += std::to_string(generation);
    out += '\n';
    out += text_locked(s);
    for (const auto& [key, value] : s.by) {
        out += kByLine;
        out += key;
        out += '=';
        out += value;
        out += '\n';
    }
    if (!s.kept.empty()) {
        out += kKeptLine;
        out += '\n';
        for (const auto& [key, value] : s.kept) {
            out += key;
            out += '=';
            out += value;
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

// The state file's number; false when it has none (a file from before RC4) or none can be read.
bool state_generation(const std::filesystem::path& state_file, std::uint64_t& generation) {
    std::string json;
    if (io::read_file(state_file, json) != io::ReadResult::Found) return false;
    const std::size_t at = json.rfind("\"generation\"");
    if (at == std::string::npos) return false;
    std::size_t i = json.find(':', at);
    if (i == std::string::npos) return false;
    ++i;
    while (i < json.size() && (json[i] == ' ' || json[i] == '\t')) ++i;
    std::size_t end = i;
    while (end < json.size() && json[end] >= '0' && json[end] <= '9') ++end;
    return parse_digits(std::string_view(json).substr(i, end - i), generation);
}

void writer_main();

void start_writer_locked(State& s) {
    s.dirty = true;
    if (!s.writer) {
        s.writer = true;
        std::thread(writer_main).detach();
    }
    s.wake.notify_all();
}

// Reads the file into `s`, merged with what `s` holds (unlocks made while the file could not be read). Missing: an
// empty store. Held: the backup's unlocks are shown, and load_failed holds every write back (RC1). Damaged (lines that
// cannot be read, or fewer unlocks than the backup holds: a file left empty or cut off; the game never takes one back):
// the backup's unlocks are merged in, the file is kept aside and a clean one written.
void read_store_locked(State& s) {
    const std::filesystem::path file = file_path_locked(s);
    if (!file.empty() && !s.loaded) (void)io::remove_stale_temporaries(file.parent_path());
    s.loaded = true;
    std::string text;
    const io::ReadResult result = file.empty() ? io::ReadResult::Missing : io::read_file(file, text);
    Parsed parsed;
    bool use_backup = false;
    if (result == io::ReadResult::Held) {
        if (!s.load_failed) {
            std::cerr << "[achievements] " << file.filename().string()
                      << " is there but cannot be read: nothing is written over it until it can be\n";
        }
        s.load_failed = true;
        use_backup = true;
    } else {
        s.load_failed = false;
        if (result == io::ReadResult::Found) {
            parsed = parse_store(text);
            if (parsed.bad_lines != 0u) {
                std::cerr << "[achievements] " << parsed.bad_lines << " line(s) of " << file.filename().string()
                          << " cannot be read: its backup's unlocks are merged in and a clean file written\n";
                use_backup = true;
            }
        }
    }
    Parsed backup;
    bool backup_read = false;
    std::string backup_text;
    if (!file.empty() && io::read_file(backup_path_of(file), backup_text) == io::ReadResult::Found) {
        backup = parse_store(backup_text);
        backup_read = true;
    }
    // Cut off between two lines, or inside a day: every line it has reads.
    bool cut = false;
    if (result == io::ReadResult::Found && parsed.bad_lines == 0u && backup_read) {
        const auto lost = [](const std::map<std::string, std::string>& map, const std::string& id, const std::string& when) {
            const auto it = map.find(id);
            return it == map.end() || (it->second.size() < when.size() && when.starts_with(it->second));
        };
        for (const auto& [id, when] : backup.unlocked) cut = cut || lost(parsed.unlocked, id, when);
        for (const auto& [id, when] : backup.kept) cut = cut || (lost(parsed.kept, id, when) && lost(parsed.unlocked, id, when));
        if (cut) {
            std::cerr << "[achievements] " << file.filename().string()
                      << " holds less than its backup: the backup's unlocks are merged in and a clean file written\n";
            use_backup = true;
        }
    }
    if (use_backup && backup_read) {
        const auto take = [](std::map<std::string, std::string>& map, const std::string& id, const std::string& when) {
            const auto it = map.find(id);
            if (it != map.end() && it->second.size() < when.size() && when.starts_with(it->second)) it->second = when;
            else (void)put_earliest(map, id, when);
        };
        for (const auto& [id, when] : backup.unlocked) take(parsed.unlocked, id, when);
        for (const auto& [id, when] : backup.kept) take(parsed.kept, id, when);
        parsed.by.insert(backup.by.begin(), backup.by.end());
    }
    for (const auto& [id, when] : parsed.unlocked) (void)put_earliest(s.unlocked, id, when);
    for (const auto& [id, when] : parsed.kept) (void)put_earliest(s.kept, id, when);
    s.by.insert(parsed.by.begin(), parsed.by.end());
    // A giver without its unlock (that line was damaged) says nothing of a later one.
    std::erase_if(s.by, [&](const auto& giver) { return s.unlocked.count(giver.first) == 0u; });
    if (result != io::ReadResult::Found) return;
    if (parsed.generation > s.generation) s.generation = parsed.generation;
    if (parsed.bad_lines != 0u || cut) {
        if (backup.generation > s.generation) s.generation = backup.generation;
        (void)io::keep_damaged(file, text);
        start_writer_locked(s);
        return;
    }
    // The last good file, kept beside it: refreshed only by a clean file.
    if (!text.empty() && (!backup_read || backup_text != text)) {
        (void)io::write_file_atomically(backup_path_of(file), text);
    }
    // RC4: a state file written with another file (or before the number) is written again with this one.
    std::uint64_t written = 0u;
    if (!state_generation(state_path_of(file), written) || written != s.generation) start_writer_locked(s);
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
    if (merge_locked(s, text) == 0u) {
        std::filesystem::remove(import, error);
        return;
    }
    const std::uint64_t generation = s.generation + 1u;
    if (io::write_file_atomically(file, file_text_locked(s, generation))) {
        s.generation = generation;
        std::filesystem::remove(import, error);
        start_writer_locked(s);  // the state file follows
    }
}

// Writes what is waiting; false when the write failed (the unlocks stay waiting for the next try).
bool write_waiting() {
    State& s = state();
    const std::lock_guard<std::mutex> io(s.io);
    std::string contents;
    std::string json;
    std::filesystem::path path;
    std::uint64_t generation = 0u;
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.dirty) return true;
        // RC1: never over a file that could not be read; read it again first, and wait while it still cannot be.
        if (!s.loaded || s.load_failed) {
            read_store_locked(s);
            if (s.load_failed) return false;
        }
        s.dirty = false;
        generation = s.generation + 1u;
        contents = file_text_locked(s, generation);
        json = state_json_locked(s, false, generation);
        path = file_path_locked(s);
    }
    if (path.empty()) return true;
    // The state file follows the unlocks' own, with the same number; a failed state write is tried again with the next.
    const bool file_written = io::write_file_atomically(path, contents);
    const bool state_written = file_written && io::write_file_atomically(state_path_of(path), json);
    const std::lock_guard<std::mutex> lock(s.mutex);
    if (file_written && generation > s.generation) s.generation = generation;
    if (state_written) return true;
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

std::span<const Info> list() noexcept {
    return kCatalogue;
}

const Info* find(std::string_view id) noexcept {
    for (const Info& info : kCatalogue) {
        if (id == info.id) return &info;
    }
    return nullptr;
}

namespace {
bool unlock_key(std::string_view id) {
    State& s = state();
    std::string stamp;
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        load_locked(s);
        if (s.unlocked.count(std::string(id)) != 0u) return false;
        const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm utc{};
#if defined(_WIN32)
        gmtime_s(&utc, &now);
#else
        gmtime_r(&now, &utc);
#endif
        char when[32];
        std::strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", &utc);
        s.unlocked[std::string(id)] = when;
        s.dirty = true;
        if (!s.writer) {
            s.writer = true;
            std::thread(writer_main).detach();
        }
        stamp = when;
    }
    s.wake.notify_all();
    if (const UnlockListener listener = g_listener.load(std::memory_order_acquire)) {
        listener(id, stamp);
    }
    return true;
}
}  // namespace

bool unlock(std::string_view id) {
    return find(id) != nullptr && unlock_key(id);
}

bool unlock_mod(std::string_view key) {
    // The file's lines are key=when: a key with '=' or a line break would read back as another.
    if (!key.starts_with("mod:") || key.size() <= 4u || key.find_first_of("=\r\n") != std::string_view::npos) return false;
    return unlock_key(key);
}

bool unlocked(std::string_view id) {
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    load_locked(s);
    return s.unlocked.count(std::string(id)) != 0u;
}

int unlocked_date(std::string_view id) {
    std::string when;
    {
        State& s = state();
        const std::lock_guard<std::mutex> lock(s.mutex);
        load_locked(s);
        const auto it = s.unlocked.find(std::string(id));
        if (it == s.unlocked.end()) return 0;
        when = it->second;
    }
    // Unlocked on a day that cannot be read (an edited file): 1, still unlocked.
    std::tm utc{};
    std::istringstream in(when);
    in >> std::get_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    if (in.fail()) return 1;
#if defined(_WIN32)
    const std::time_t time = _mkgmtime(&utc);
#else
    const std::time_t time = timegm(&utc);
#endif
    std::tm local{};
#if defined(_WIN32)
    if (time == static_cast<std::time_t>(-1) || localtime_s(&local, &time) != 0) return 1;
#else
    if (time == static_cast<std::time_t>(-1) || localtime_r(&time, &local) == nullptr) return 1;
#endif
    return (local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday;
}

void set_unlocked_by(std::string_view id, std::string_view by) {
    if (!fits_by(by)) return;
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    load_locked(s);
    if (s.unlocked.count(std::string(id)) == 0u || !s.by.emplace(std::string(id), std::string(by)).second) return;
    start_writer_locked(s);
}

std::string unlocked_by(std::string_view id) {
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    load_locked(s);
    const auto it = s.by.find(std::string(id));
    return it == s.by.end() ? std::string() : it->second;
}

void flush() {
    (void)write_waiting();
}

void load() {
    State& s = state();
    std::filesystem::path state_file;
    std::string json;
    {
        const std::lock_guard<std::mutex> lock(s.mutex);
        load_locked(s);
        if (s.load_failed) return;
        state_file = state_path_of(file_path_locked(s));
        json = state_json_locked(s, false, s.generation);
    }
    // A store from before the state file (or one removed): written now, so a reader finds it from the start.
    std::error_code error;
    if (!state_file.empty() && !std::filesystem::exists(state_file, error)) {
        const std::lock_guard<std::mutex> io(s.io);
        (void)io::write_file_atomically(state_file, json);
    }
}

std::string state_json(bool one_line) {
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    load_locked(s);
    return state_json_locked(s, one_line, s.generation);
}

std::pair<unsigned, unsigned> counts() {
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    load_locked(s);
    unsigned unlocked = 0u;
    for (const Info& info : kCatalogue) unlocked += s.unlocked.count(info.id) != 0u ? 1u : 0u;
    return {unlocked, static_cast<unsigned>(std::size(kCatalogue))};
}

const char* group_name(Group group) noexcept {
    switch (group) {
    case Group::Story: return "story";
    case Group::Challenge: return "challenge";
    case Group::Extra: return "extra";
    }
    return "extra";
}

void set_unlock_listener(UnlockListener listener) noexcept {
    g_listener.store(listener, std::memory_order_release);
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
        s.dirty = true;
        if (!s.writer) {
            s.writer = true;
            std::thread(writer_main).detach();
        }
    }
    s.wake.notify_all();
    return changed;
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
    s.generation = 0u;
    s.unlocked.clear();
    s.kept.clear();
    s.by.clear();
}
}  // namespace galaxy::achievements
