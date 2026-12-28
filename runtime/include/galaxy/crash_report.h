// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Turns what the crash handler knows (where, which thread was doing what, this session's mods, the last mod file the
// game read) into a code the player can look up (docs/using-nebula/error-codes.md), a sentence and what to do. classify() and
// format_report() take no locks and allocate nothing: they run in a process that just crashed.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <string>
#include <string_view>

namespace galaxy::crash {

// What a thread works on that a crash there should name.
enum class Activity : std::uint8_t { None, TexturePack, Movie };

// For the scope's life the calling thread works on `file` (a texture pack image, an HD movie).
class ScopedActivity {
public:
    ScopedActivity(Activity activity, const std::filesystem::path& file) noexcept;
    ~ScopedActivity();
    ScopedActivity(const ScopedActivity&) = delete;
    ScopedActivity& operator=(const ScopedActivity&) = delete;

private:
    Activity previous_;
};

// The calling thread's activity, its file copied (UTF-8) into `file`. For the crash handler on the failing thread.
Activity current_activity(char* file, std::size_t size) noexcept;

// The game-file reader: the game read `game_path` from mod `mod`. Kept with the time; one thread calls it.
void note_mod_read(std::string_view mod, std::string_view game_path) noexcept;
// The last such read as "<mod>: <game path>" in `out` and seconds since it; false when there was none.
bool last_mod_read(char* out, std::size_t size, double* seconds_ago) noexcept;

// The mods this session started with, one line each ("name (game files, code)"); `change_game`: at least one
// changes the game's files or code (not only textures or movies).
void set_session_mods(std::string_view lines, bool change_game) noexcept;
std::string_view session_mods() noexcept;
bool session_mods_change_game() noexcept;

struct Facts {
    enum class Kind : std::uint8_t {
        Fault,      // an access violation or other hardware exception
        GameFatal,  // the game's own fatal stop (NEBULA_PANIC, a failed assertion)
        Exception,  // an uncaught C++ exception
        Abort,      // abort()
        Startup,    // Nebula could not start or stopped itself (die())
        Hang,       // the game made no picture for the stall watch's time while in sight (the process is still running)
    };
    Kind kind = Kind::Fault;
    bool in_game = false;         // Fault: in the game's code (not Nebula's)
    bool stack_overflow = false;  // Fault
    std::string_view text;        // the fatal text, the exception's what(), the die() message, the fault's location
    Activity activity = Activity::None;
    std::string_view activity_file;
    std::string_view last_mod_read;  // "<mod>: <game path>"
    double last_mod_seconds = -1.0;  // since that read; below 0: none
    bool mods_change_game = false;
    std::string_view plugin_mod;  // Fault: the mod whose code was running (Windows): its plugin, or the game's code it called
    bool in_plugin = false;       // the fault is in the plugin's own code
    bool game_data_unreadable = false;  // Fault: an in-page error reading the mapped game content (a drive gone or failing)
    std::string_view foreign_module;  // Fault: the module of another program's or the graphics driver's it was in, "name.dll+0x12"
};

struct Report {
    char code[16]{};
    char title[96]{};
    char detail[640]{};
    char advice[320]{};
};

// Whose code a module of the process is.
enum class ModuleOwner : std::uint8_t {
    Nebula,   // Nebula's program, a file it brings or keeps in its data folder
    Windows,  // one of Windows' own files: whoever called it may be at fault
    Other,    // an overlay's, a recording program's, the graphics driver's
};
// The folders module_owner tells them apart by, without a separator at the end; an empty one holds nothing.
struct ModuleFolders {
    const wchar_t* nebula = L"";
    const wchar_t* data = L"";
    const wchar_t* windows = L"";
};
// The owner of the module whose file is `path`. No heap and no lock. A graphics driver is in Windows' store of drivers, and
// is not Windows' own.
[[nodiscard]] ModuleOwner module_owner(const wchar_t* path, const ModuleFolders& folders) noexcept;
// Whose fault it is, from the stack's modules: the failing instruction's owner, or, when that is Windows, the first caller's
// that is not. `next(owner)` gives them in that order and false at the end; Windows when there is no other.
template <class Next>
[[nodiscard]] ModuleOwner fault_owner(Next&& next) {
    ModuleOwner owner = ModuleOwner::Windows;
    while (owner == ModuleOwner::Windows && next(owner)) {
    }
    return owner;
}

// The code, title, detail and advice for these facts.
Report classify(const Facts& facts) noexcept;
// A failure's text says the graphics card was reset or lost (NEB-G01).
bool is_gpu_lost(const char* text) noexcept;
// The text of a GPU allocation (`what`) that failed inside a frame: with the device removed, a device loss
// (is_gpu_lost: the renderer is made again and the game goes on); otherwise the memory ran out (NEB-R01).
[[nodiscard]] std::string gpu_allocation_failure(std::string_view what, bool device_removed);

// The report as the text file and dialog show it: "NEB-xxx: title", the detail, the advice, then `technical`
// (the exception line, the dump's path) and the session's mods. Returns the length written (without the terminator).
std::size_t format_report(const Report& report, std::string_view technical, char* out, std::size_t size) noexcept;

// English words in a language folder's spelling (UsFrench, EuGerman, ...) for the dialog, in a healthy process: the
// file keeps English for the team. No row, or no such folder: the words given.
[[nodiscard]] std::string_view translated(std::string_view english, std::string_view language) noexcept;
// A report (format_report, without its technical details) line by line; "CODE: title" keeps its code.
[[nodiscard]] std::string translated_report(std::string_view report, std::string_view language);

// A mod read within this many seconds before the game failed is named as the likely cause.
inline constexpr double kRecentModRead = 15.0;

// ---- A crash path's text in fixed buffers: no heap and no lock (the thread that failed may hold the heap's lock) ----

// A crash path's path buffers: MAX_PATH * 4 characters, room for a long path (a deep profile folder, \\?\ paths).
inline constexpr std::size_t kCrashPathChars = 260u * 4u;

// Appends `text` at *at in `out` (`size` characters), always ending it. False when it did not all fit: the text is then
// cut, and a cut path names another file, so the caller writes nothing to it.
template <class Char>
[[nodiscard]] bool append_whole(Char* out, std::size_t size, std::size_t* at, const Char* text) noexcept {
    if (size == 0u || *at >= size) return false;
    for (; *text != Char{}; ++text) {
        if (*at + 1u >= size) {
            out[*at] = Char{};
            return false;
        }
        out[(*at)++] = *text;
    }
    out[*at] = Char{};
    return true;
}

// Wide text (UTF-16 on Windows, UTF-32 elsewhere) as UTF-8 in `out`, ended. False when it did not all fit: `out` then
// ends after the last whole character that did. A lone surrogate becomes U+FFFD.
[[nodiscard]] bool utf8_of_wide(const wchar_t* text, char* out, std::size_t size) noexcept;

// A dump's or report's time stamp: the local date and time to the millisecond.
struct DumpStamp {
    unsigned year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, millisecond = 0;
};
// "<kind>-YYYYMMDD-HHMMSS-mmm-<process>-<number><extension>" (kind cut at 16 characters). The milliseconds and the
// process's own count of its files keep two in one second, or two in one millisecond, apart: none is written over.
// False when it did not fit (`out` is then empty). Inline: the crash watcher's process uses it with nothing else of this.
[[nodiscard]] inline bool dump_file_name(wchar_t* out, std::size_t size, const wchar_t* kind, const DumpStamp& when,
                                         unsigned long process, unsigned number, const wchar_t* extension) noexcept {
    if (size == 0u) return false;
    const int n = std::swprintf(out, size, L"%.16ls-%04u%02u%02u-%02u%02u%02u-%03u-%lu-%u%ls", kind, when.year, when.month, when.day,
                                when.hour, when.minute, when.second, when.millisecond, process, number, extension);
    if (n < 0 || static_cast<std::size_t>(n) >= size) {
        out[0] = L'\0';
        return false;
    }
    return true;
}

// Who a dump is for (ST5, docs/using-nebula/error-codes.md "What a dump holds"). A test run (an extension loaded: the
// project's own harness) is the developers' own; a player's run keeps the player's data out unless they opted in.
struct DumpPolicy {
    bool test_run = false;
    bool opted_in = false;  // the player asked for full dumps (full-dumps.txt in the crash folder)
};
// The MINIDUMP_TYPE bits a dump is written with, from the caller's: `base` always (the threads, their stacks and what
// they point at). The process's private memory and handles (`private_memory`), which hold whatever the session held,
// only for a fault outside Nebula's code (`foreign`: a driver's heaps explain it) and then only in a test run or when
// the player opted in. A player's dump has its modules' folder paths filtered out (`filter_paths`): the Windows user
// name is in them.
[[nodiscard]] constexpr unsigned dump_type(unsigned base, unsigned private_memory, unsigned filter_paths, bool foreign,
                                           DumpPolicy policy) noexcept {
    const bool keep_private = foreign && (policy.test_run || policy.opted_in);
    return base | (keep_private ? private_memory : 0u) | (policy.test_run ? 0u : filter_paths);
}

// A short text one thread writes and any thread, a crash handler included, reads with no lock and no heap: a sequence
// number odd while a write is under way (a seqlock). The characters are atomics, so a read racing a write is no data
// race; a read that met a write tries again.
class SharedText {
public:
    static constexpr std::size_t kSize = 64u;  // with its end: 63 characters at most

    // One writer thread.
    void write(std::string_view text) noexcept {
        const std::uint32_t at = sequence_.load(std::memory_order_relaxed);
        sequence_.store(at + 1u, std::memory_order_relaxed);  // odd: a write is under way
        std::atomic_thread_fence(std::memory_order_release);
        const std::size_t length = text.size() < kSize - 1u ? text.size() : kSize - 1u;
        for (std::size_t i = 0; i < length; ++i) text_[i].store(text[i], std::memory_order_relaxed);
        text_[length].store('\0', std::memory_order_relaxed);
        sequence_.store(at + 2u, std::memory_order_release);  // even: whole
    }
    // The last whole text in `out` (`size` characters, ended). False when every one of `tries` met a write under way
    // (a writer stopped mid-write, as the crashed thread may be): `out` is then empty.
    bool read(char* out, std::size_t size, unsigned tries = 64u) const noexcept {
        if (size == 0u) return false;
        for (unsigned attempt = 0; attempt < tries; ++attempt) {
            const std::uint32_t before = sequence_.load(std::memory_order_acquire);
            if ((before & 1u) != 0u) continue;
            const std::size_t room = size - 1u < kSize - 1u ? size - 1u : kSize - 1u;
            std::size_t i = 0;
            for (; i < room; ++i) {
                const char c = text_[i].load(std::memory_order_relaxed);
                if (c == '\0') break;
                out[i] = c;
            }
            out[i] = '\0';
            std::atomic_thread_fence(std::memory_order_acquire);
            if (sequence_.load(std::memory_order_relaxed) == before) return true;
        }
        out[0] = '\0';
        return false;
    }

private:
    std::atomic<std::uint32_t> sequence_{0u};
    std::atomic<char> text_[kSize]{};
};

}  // namespace galaxy::crash
