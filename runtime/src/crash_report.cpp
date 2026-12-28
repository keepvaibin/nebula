// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/crash_report.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace galaxy::crash {
namespace {

thread_local Activity t_activity = Activity::None;
thread_local char t_activity_file[512];

// The last mod file read: written by the game-file reader thread, read by the crash handler (a sequence count: odd while written).
std::atomic<std::uint32_t> s_mod_read_sequence{0u};
std::atomic<std::int64_t> s_mod_read_ms{-1};
char s_mod_read[640];

char s_session_mods[2048];
std::atomic<bool> s_session_change_game{false};

std::int64_t now_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void copy(char* out, std::size_t size, std::string_view text) noexcept {
    if (size == 0u) return;
    const std::size_t n = std::min(size - 1u, text.size());
    if (n != 0u) std::memcpy(out, text.data(), n);  // an empty view's data() may be null, which memcpy may not take
    out[n] = '\0';
}

// snprintf into a field, cut where it ends.
void put(char* out, std::size_t size, const char* format, ...) noexcept {
    va_list args;
    va_start(args, format);
    std::vsnprintf(out, size, format, args);
    va_end(args);
}

bool has(std::string_view text, std::string_view part) noexcept { return text.find(part) != std::string_view::npos; }

bool gpu_lost(std::string_view text) noexcept {
    // DXGI_ERROR_DEVICE_REMOVED, _HUNG, _RESET, _DRIVER_INTERNAL_ERROR; Vulkan's device loss.
    return has(text, "887A0005") || has(text, "887A0006") || has(text, "887A0007") || has(text, "887A0020") ||
           has(text, "DEVICE REMOVED") || has(text, "DEVICE_REMOVED") || has(text, "DEVICE_HUNG") ||
           has(text, "DEVICE_LOST") || has(text, "device lost") || has(text, "device was lost") || has(text, "device removed") || has(text, "VkResult -4");
}

bool renderer_error(std::string_view text) noexcept {
    return text.starts_with("renderer:") || has(text, "[Renderer") || has(text, "Renderer]") || has(text, "[render");
}

// "VkResult <code>" with that code whole (vk_context.cpp's text): -1 is not -1000001004.
bool vk_result(std::string_view text, std::string_view code) noexcept {
    for (std::size_t at = text.find("VkResult "); at != std::string_view::npos; at = text.find("VkResult ", at + 1u)) {
        const std::string_view rest = text.substr(at + 9u);
        if (rest.substr(0, code.size()) == code && (rest.size() == code.size() || rest[code.size()] < '0' || rest[code.size()] > '9')) {
            return true;
        }
    }
    return false;
}

// Host or video memory refused: std::bad_alloc; E_OUTOFMEMORY; VK_ERROR_OUT_OF_HOST_MEMORY (-1), _DEVICE_MEMORY (-2) and
// _POOL_MEMORY by name or code; the renderers' own texts (gpu::OutOfVideoMemory's "out of memory", an upload ring's "out of
// upload memory", "no memory for" a registry).
bool out_of_memory(std::string_view text) noexcept {
    return has(text, "bad_alloc") || has(text, "out of memory") || has(text, "E_OUTOFMEMORY") || has(text, "8007000E") ||
           has(text, "OUT_OF_MEMORY") || has(text, "OUT_OF_HOST_MEMORY") || has(text, "OUT_OF_DEVICE_MEMORY") ||
           has(text, "OUT_OF_POOL_MEMORY") || has(text, "out of upload memory") || has(text, "no memory for") ||
           vk_result(text, "-1") || vk_result(text, "-2") || vk_result(text, "-1000069000");
}

void set(Report& r, const char* code, const char* title, const char* advice) noexcept {
    copy(r.code, sizeof(r.code), code);
    copy(r.title, sizeof(r.title), title);
    copy(r.advice, sizeof(r.advice), advice);
}

// A character of a Windows path as paths are compared: small, with one kind of separator.
wchar_t path_character(wchar_t c) noexcept {
    return c == L'/' ? L'\\' : c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c;
}

// Whether `path` goes on with `part` from its start.
bool path_starts(const wchar_t* path, const wchar_t* part) noexcept {
    for (; *part != L'\0'; ++path, ++part) {
        if (path_character(*path) != path_character(*part)) return false;
    }
    return true;
}

bool path_inside(const wchar_t* path, const wchar_t* folder) noexcept {
    if (*folder == L'\0' || !path_starts(path, folder)) return false;
    return path_character(path[std::wcslen(folder)]) == L'\\';
}

constexpr const char* kReportIt =
    "Start the game again. If it happens again, report it to the Nebula team with the report file.";

}  // namespace

ScopedActivity::ScopedActivity(Activity activity, const std::filesystem::path& file) noexcept : previous_(t_activity) {
    try {
        // The name alone: a report goes to the team, and the folder can hold the player's user name.
        const std::u8string name = file.filename().u8string();
        copy(t_activity_file, sizeof(t_activity_file),
             std::string_view(reinterpret_cast<const char*>(name.data()), name.size()));
    } catch (...) {
        t_activity_file[0] = '\0';
    }
    t_activity = activity;
}

ScopedActivity::~ScopedActivity() {
    t_activity = previous_;
    if (previous_ == Activity::None) t_activity_file[0] = '\0';
}

Activity current_activity(char* file, std::size_t size) noexcept {
    copy(file, size, t_activity == Activity::None ? std::string_view() : std::string_view(t_activity_file));
    return t_activity;
}

void note_mod_read(std::string_view mod, std::string_view game_path) noexcept {
    s_mod_read_sequence.fetch_add(1u, std::memory_order_acq_rel);
    char line[sizeof(s_mod_read)];
    put(line, sizeof(line), "%.*s: %.*s", static_cast<int>(std::min<std::size_t>(mod.size(), 200u)), mod.data(),
        static_cast<int>(std::min<std::size_t>(game_path.size(), 400u)), game_path.data());
    copy(s_mod_read, sizeof(s_mod_read), std::string_view(line));
    s_mod_read_ms.store(now_ms(), std::memory_order_relaxed);
    s_mod_read_sequence.fetch_add(1u, std::memory_order_acq_rel);
}

bool last_mod_read(char* out, std::size_t size, double* seconds_ago) noexcept {
    for (int attempt = 0; attempt < 4; ++attempt) {
        const std::uint32_t before = s_mod_read_sequence.load(std::memory_order_acquire);
        if ((before & 1u) != 0u) continue;
        const std::int64_t at = s_mod_read_ms.load(std::memory_order_relaxed);
        if (at < 0) return false;
        copy(out, size, std::string_view(s_mod_read, strnlen(s_mod_read, sizeof(s_mod_read))));
        if (s_mod_read_sequence.load(std::memory_order_acquire) != before) continue;
        if (seconds_ago != nullptr) *seconds_ago = static_cast<double>(now_ms() - at) / 1000.0;
        return true;
    }
    return false;
}

void set_session_mods(std::string_view lines, bool change_game) noexcept {
    copy(s_session_mods, sizeof(s_session_mods), lines);
    s_session_change_game.store(change_game, std::memory_order_release);
}

std::string_view session_mods() noexcept { return std::string_view(s_session_mods, strnlen(s_session_mods, sizeof(s_session_mods))); }

bool session_mods_change_game() noexcept { return s_session_change_game.load(std::memory_order_acquire); }

bool is_gpu_lost(const char* text) noexcept {
    return text != nullptr && gpu_lost(text);
}

std::string gpu_allocation_failure(std::string_view what, bool device_removed) {
    return device_removed ? "the graphics device was lost while making " + std::string(what)
                          : std::string(what) + " could not be made: out of memory";
}

ModuleOwner module_owner(const wchar_t* path, const ModuleFolders& folders) noexcept {
    if (path_starts(path, L"\\\\?\\")) path += 4;
    if (path_inside(path, folders.nebula) || path_inside(path, folders.data)) return ModuleOwner::Nebula;
    if (!path_inside(path, folders.windows)) return ModuleOwner::Other;
    for (const wchar_t* at = path; *at != L'\0'; ++at) {
        if (path_starts(at, L"\\DriverStore\\")) return ModuleOwner::Other;
    }
    return ModuleOwner::Windows;
}

Report classify(const Facts& facts) noexcept {
    Report r;
    const std::string_view text = facts.text;
    const int text_len = static_cast<int>(std::min<std::size_t>(text.size(), 400u));
    const bool running = facts.kind != Facts::Kind::Startup || text.starts_with("renderer:");

    // The game content's drive could not be read (an in-page error in its mapped view): not a fault of the game's.
    if (facts.kind == Facts::Kind::Fault && facts.game_data_unreadable) {
        set(r, "NEB-S08", "The game content could not be read",
            "Check the drive the game content is on: it may have been disconnected, gone to sleep or be failing. Then start "
            "Nebula again. If it happens again, open Nebula Setup and choose Repair.");
        put(r.detail, sizeof(r.detail), "Windows could not read game.pak from its drive while the game was running.");
        return r;
    }
    // The game made no picture for the stall watch's time: the dump holds every thread's stack.
    if (facts.kind == Facts::Kind::Hang) {
        set(r, "NEB-N05", "Nebula stopped responding",
            "Start Nebula again. If it happens again at the same place, report it with the report files.");
        put(r.detail, sizeof(r.detail), "%.*s", text_len, text.data());
        return r;
    }
    // A thread loading a texture pack image or decoding an HD movie: that file.
    if (running && facts.activity == Activity::TexturePack) {
        set(r, "NEB-T01", "A texture pack image stopped Nebula",
            "Remove this image from its texture pack or save it again as a PNG, then start the game again.");
        put(r.detail, sizeof(r.detail), "Nebula stopped while it read %.*s.", static_cast<int>(facts.activity_file.size()),
            facts.activity_file.data());
        return r;
    }
    if (running && facts.activity == Activity::Movie) {
        set(r, "NEB-V01", "A replacement movie stopped Nebula",
            "Remove this video, or convert it to an H.264 MP4, then start the game again.");
        put(r.detail, sizeof(r.detail), "Nebula stopped while it played %.*s.", static_cast<int>(facts.activity_file.size()),
            facts.activity_file.data());
        return r;
    }
    if (running && gpu_lost(text)) {
        set(r, "NEB-G01", "The graphics card stopped responding",
            "Update the graphics driver. If it happens again, turn off frame generation or lower the internal "
            "resolution.");
        put(r.detail, sizeof(r.detail), "The graphics driver reset the graphics card while the game was running.");
        return r;
    }
    if (out_of_memory(text)) {
        set(r, "NEB-R01", "Nebula ran out of memory",
            "Close other programs, set texture packs to ON instead of PRELOAD, or lower the internal resolution.");
        put(r.detail, sizeof(r.detail), "Nebula ran out of available system memory.");
        return r;
    }
    if (running && (facts.kind == Facts::Kind::Exception || facts.kind == Facts::Kind::Startup) && renderer_error(text)) {
        set(r, "NEB-G02", "The graphics renderer stopped on an error",
            "Update the graphics driver and start the game again. If it happens again, report it with the report "
            "file.");
        put(r.detail, sizeof(r.detail), "The renderer reported: %.*s", text_len, text.data());
        return r;
    }

    // A mod's code: the fault in its plugin, or in the game's code a call of its plugin reached.
    if (facts.kind == Facts::Kind::Fault && !facts.plugin_mod.empty()) {
        set(r, "NEB-M03", "A mod's code crashed the game",
            "Turn this mod off in Settings > Mods, and send its author the report file.");
        put(r.detail, sizeof(r.detail),
            facts.in_plugin ? "The game crashed in the code of the mod %.*s." : "The game crashed in a call the code of the mod %.*s made.",
            static_cast<int>(facts.plugin_mod.size()), facts.plugin_mod.data());
        return r;
    }

    // Another program's code in this process, or the graphics driver's. Two lines: the first is one of the table's, the
    // module's name stands under it in every language.
    if (facts.kind == Facts::Kind::Fault && !facts.foreign_module.empty()) {
        set(r, "NEB-G03", "An overlay, a recording program or the graphics driver crashed",
            "Turn off overlays and recording programs, update the graphics driver, then start the game again. If it happens "
            "again, report it to the Nebula team with the report file.");
        put(r.detail, sizeof(r.detail), "%s\n%.*s", "The crash happened in this file, which belongs to neither Nebula nor the game:",
            static_cast<int>(std::min<std::size_t>(facts.foreign_module.size(), 400u)), facts.foreign_module.data());
        return r;
    }

    // The game's own code: the mods that change it come first.
    const bool game = (facts.kind == Facts::Kind::Fault && facts.in_game) || facts.kind == Facts::Kind::GameFatal;
    if (game) {
        const bool fatal = facts.kind == Facts::Kind::GameFatal;
        const char* what = fatal ? "stopped with an error" : facts.stack_overflow ? "ran out of stack space" : "crashed";
        // The game's own words, where it said any (a fault's location is in the technical details).
        char said[480] = "";
        if (fatal && !text.empty()) put(said, sizeof(said), " The game reported: %.*s", text_len, text.data());
        if (!facts.last_mod_read.empty() && facts.last_mod_seconds >= 0.0 && facts.last_mod_seconds <= kRecentModRead) {
            set(r, "NEB-M02", "A mod's file crashed the game",
                "Turn this mod off in Settings > Mods, or check that it is made for this game's "
                "region and version.");
            put(r.detail, sizeof(r.detail), "The game %s %.0f s after it read a file from a mod (%.*s).%s", what,
                facts.last_mod_seconds, static_cast<int>(facts.last_mod_read.size()), facts.last_mod_read.data(), said);
            return r;
        }
        if (facts.mods_change_game) {
            set(r, "NEB-M01", "The game crashed with mods that change it",
                "Turn off the mods in Settings > Mods. If that fixes it, turn them back on one at a "
                "time to find which one.");
            put(r.detail, sizeof(r.detail), "The game %s while mods changed its files or code.%s", what, said);
            return r;
        }
        if (fatal) {
            set(r, "NEB-C02", "The game stopped with an error", kReportIt);
        } else if (facts.stack_overflow) {
            set(r, "NEB-C03", "The game ran out of stack space", kReportIt);
        } else {
            set(r, "NEB-C01", "The game crashed", kReportIt);
        }
        put(r.detail, sizeof(r.detail), "The game %s.%s", what, said);
        return r;
    }

    switch (facts.kind) {
    case Facts::Kind::Fault:
        set(r, "NEB-N01", "Nebula crashed", kReportIt);
        put(r.detail, sizeof(r.detail), "Nebula's own code failed, not the game's.");
        return r;
    case Facts::Kind::Exception:
        set(r, "NEB-N02", "Nebula stopped on an unexpected error", kReportIt);
        break;
    case Facts::Kind::Abort:
        set(r, "NEB-N03", "Nebula stopped itself", kReportIt);
        break;
    case Facts::Kind::Startup:
        if (text.starts_with("cannot load the game module") || text.starts_with("the game module")) {
            // The host says which (game_module.h load_failure): the file is not there, or the system refused it.
            if (has(text, ": the file is not there")) {
                set(r, "NEB-S03", "A part of Nebula is missing", "Install Nebula again, so that all of its files are there.");
            } else if (has(text, ": the system refused it") && has(text, "(error 4551)")) {
                // ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION: Smart App Control (or an organisation's App Control policy)
                // blocked a file that has no Authenticode signature. Installing again gives the same file, so the
                // same answer: the advice says so instead of sending the player round that loop.
                set(r, "NEB-S03", "Windows Smart App Control blocked a part of Nebula",
                    "Smart App Control, or an App Control policy, does not let this unsigned file load. Installing Nebula "
                    "again does not change that. See NEB-S03 on Nebula's error codes page for what you can do.");
            } else if (has(text, ": the system refused it")) {
                set(r, "NEB-S03", "The system refused a part of Nebula",
                    "Install Nebula again from the original download. If it happens again, report it with the report file.");
            } else {
                set(r, "NEB-S03", "Nebula's files do not match",
                    "Install Nebula again, or update it, so that all of its files come from one version.");
            }
        } else if (text.starts_with("cannot open") || text.starts_with("cannot map")) {
            set(r, "NEB-S01", "The game content was not found",
                "Open Nebula Setup and choose Repair.");
        } else if (has(text, "too short for a game partition") || has(text, "points past the partition") ||
                   has(text, "runs past the partition")) {
            set(r, "NEB-S02", "The game content is damaged", "Run Nebula Setup again to rebuild it from your disc image.");
        } else if (has(text, "the window did not open")) {
            // The renderer's start names it (window_owner.h WindowNotOpened): before NEB-S04, which its line also begins.
            set(r, "NEB-S07", "The game window did not open",
                "Update the graphics driver, close programs that draw over games (overlays, screen recorders), then start "
                "Nebula again.");
        } else if (text.starts_with("the renderer did not start")) {
            set(r, "NEB-S04", "The graphics card could not start the game",
                "Update the graphics driver. On a computer with two graphics cards, choose the other one in "
                "Settings > System > Graphics card.");
        } else if (text.starts_with("the settings did not load")) {
            set(r, "NEB-S05", "Nebula's settings could not be read",
                "Rename config.ini in Nebula's settings folder to start with the default settings.");
        } else if (text.starts_with("usage:") || text.starts_with("unknown option")) {
            set(r, "NEB-S06", "Nebula was started the wrong way", "Start Nebula from its shortcut or app menu entry.");
        } else {
            set(r, "NEB-N04", "Nebula stopped on an internal error", kReportIt);
        }
        break;
    case Facts::Kind::GameFatal:
    case Facts::Kind::Hang:
        break;
    }
    put(r.detail, sizeof(r.detail), "%.*s", text_len, text.data());
    return r;
}

namespace {
#include "crash_text_table.inc"
}  // namespace

std::string_view translated(std::string_view english, std::string_view language) noexcept {
    std::size_t column = std::size(kLanguages);
    for (std::size_t i = 0; i < std::size(kLanguages); ++i) {
        if (language == kLanguages[i]) column = i;
    }
    if (column == std::size(kLanguages)) return english;
    for (const auto& row : kRows) {
        if (english == row[0]) return row[column][0] != '\0' ? std::string_view(row[column]) : english;
    }
    return english;
}

std::string translated_report(std::string_view report, std::string_view language) {
    std::string out;
    while (!report.empty()) {
        const std::size_t end = std::min(report.find('\n'), report.size());
        std::string_view line = report.substr(0, end);
        report.remove_prefix(std::min(end + 1u, report.size()));
        const std::size_t code = line.starts_with("NEB-") ? line.find(": ") : std::string_view::npos;
        if (code != std::string_view::npos) {
            out += line.substr(0, code + 2u);
            line.remove_prefix(code + 2u);
        }
        out += translated(line, language);
        if (end < std::string_view::npos && !report.empty()) out += '\n';
    }
    return out;
}

bool utf8_of_wide(const wchar_t* text, char* out, std::size_t size) noexcept {
    if (size == 0u) return false;
    std::size_t at = 0u;
    while (*text != L'\0') {
        std::uint32_t code = static_cast<std::uint32_t>(*text++);
        if constexpr (sizeof(wchar_t) == 2u) {
            if (code >= 0xD800u && code < 0xDC00u && static_cast<std::uint32_t>(*text) >= 0xDC00u &&
                static_cast<std::uint32_t>(*text) < 0xE000u) {
                code = 0x10000u + ((code - 0xD800u) << 10u) + (static_cast<std::uint32_t>(*text++) - 0xDC00u);
            }
        }
        if ((code >= 0xD800u && code < 0xE000u) || code > 0x10FFFFu) code = 0xFFFDu;
        char bytes[4];
        std::size_t count = 0u;
        if (code < 0x80u) {
            bytes[count++] = static_cast<char>(code);
        } else if (code < 0x800u) {
            bytes[count++] = static_cast<char>(0xC0u | (code >> 6u));
            bytes[count++] = static_cast<char>(0x80u | (code & 0x3Fu));
        } else if (code < 0x10000u) {
            bytes[count++] = static_cast<char>(0xE0u | (code >> 12u));
            bytes[count++] = static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu));
            bytes[count++] = static_cast<char>(0x80u | (code & 0x3Fu));
        } else {
            bytes[count++] = static_cast<char>(0xF0u | (code >> 18u));
            bytes[count++] = static_cast<char>(0x80u | ((code >> 12u) & 0x3Fu));
            bytes[count++] = static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu));
            bytes[count++] = static_cast<char>(0x80u | (code & 0x3Fu));
        }
        if (at + count >= size) {
            out[at] = '\0';
            return false;
        }
        for (std::size_t i = 0; i < count; ++i) out[at++] = bytes[i];
    }
    out[at] = '\0';
    return true;
}

std::size_t format_report(const Report& report, std::string_view technical, char* out, std::size_t size) noexcept {
    if (size == 0u) return 0u;
    const std::string_view mods = session_mods();
    const int n = std::snprintf(out, size, "%s: %s\n\n%s\n\n%s\n%s%.*s\nTechnical details:\n%.*s\n", report.code,
                                report.title, report.detail, report.advice, mods.empty() ? "" : "\nMods this session:\n",
                                static_cast<int>(mods.size()), mods.data(), static_cast<int>(technical.size()),
                                technical.data());
    if (n < 0) {
        out[0] = '\0';
        return 0u;
    }
    return std::min(static_cast<std::size_t>(n), size - 1u);
}

}  // namespace galaxy::crash
